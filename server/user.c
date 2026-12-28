/*
 * Server-side USER handles
 *
 * Copyright (C) 2001 Alexandre Julliard
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#include "ntstatus.h"
#include "windef.h"
#include "winternl.h"

#include "thread.h"
#include "file.h"
#include "user.h"
#include "file.h"
#include "process.h"
#include "request.h"

typedef volatile struct user_entry user_entry_t;

static void *server_objects[MAX_USER_HANDLES];
static mem_size_t freelist = -1;
static int nb_handles;

static void *get_server_object( const user_entry_t *entry )
{
    const user_entry_t *handles = shared_session->user_entries;
    return server_objects[entry - handles];
}

static void *set_server_object( const user_entry_t *entry, void *ptr )
{
    const user_entry_t *handles = shared_session->user_entries;
    void *prev = server_objects[entry - handles];
    server_objects[entry - handles] = ptr;
    return prev;
}

static user_entry_t *handle_to_entry( user_handle_t handle )
{
    user_entry_t *entry, *handles = shared_session->user_entries;
    unsigned short generation = handle >> 16;
    int index;

    index = ((handle & 0xffff) - FIRST_USER_HANDLE) >> 1;
    if (index < 0 || index >= nb_handles) return NULL;
    entry = handles + index;

    if (!entry->type) return NULL;
    if (!generation || generation == 0xffff) return entry;
    if (generation == entry->generation) return entry;
    return NULL;
}

static user_handle_t entry_to_handle( const user_entry_t *entry )
{
    const user_entry_t *handles = shared_session->user_entries;
    unsigned int index = entry - handles;
    return (index << 1) + FIRST_USER_HANDLE + (entry->generation << 16);
}

static void user_handle_inc( struct process *process )
{
    if (!process) return;
    process->user_handles++;
    if (process->user_handles > process->user_handles_peak)
        process->user_handles_peak = process->user_handles;
}

static void user_handle_dec( unsigned int pid )
{
    unsigned int saved_error = get_error();
    struct process *process = get_process_from_id( pid );

    /* Do not let a missing/exited owner clobber the caller's request status with STATUS_INVALID_CID. */
    set_error( saved_error );
    if (!process) return;
    if (process->user_handles) process->user_handles--;
    release_object( process );
}

static const user_entry_t *alloc_user_entry( struct obj_locator locator, unsigned short type )
{
    user_entry_t *entry, *handles = shared_session->user_entries;
    unsigned short generation;

    if (freelist != -1)
    {
        entry = handles + freelist;
        generation = entry->generation + 1;
        freelist = entry->offset;
    }
    else
    {
        entry = handles + nb_handles;
        generation = 1;
        nb_handles++;
    }

    if (generation == 0 || generation == 0xffff) generation = 1;

    entry->offset = locator.offset;
    entry->tid = get_thread_id( current );
    entry->pid = get_process_id( current->process );
    entry->id = locator.id;
    WriteRelease64( &entry->uniq, MAKELONG(type, generation) );
    user_handle_inc( current->process );
    return entry;
}

static void free_user_entry( user_entry_t *entry )
{
    user_entry_t *handles = shared_session->user_entries;
    unsigned int pid = entry->pid;
    size_t index = entry - handles;

    user_handle_dec( pid );
    WriteRelease64( &entry->uniq, MAKELONG(0, entry->generation) );
    entry->offset = freelist;
    freelist = index;
}

/* what other processes can read of an icon: its picture. The server object of an icon is this, or ICON_NO_COPY. */
struct icon_copy
{
    int           is_icon;
    int           hotspot_x;
    int           hotspot_y;
    unsigned int  width;
    unsigned int  height;
    unsigned int  flags;    /* ICON_COPY_* */
    data_size_t   size;     /* of the data */
    char          data[1];
};

#define ICON_NO_COPY          ((void *)-1)          /* not 0: set_cursor looks whether there is an object */
#define MAX_PROCESS_ICONS     (16 * 1024 * 1024)    /* pictures of one process */

static void free_icon_copy( const user_entry_t *entry, struct process *process )
{
    struct icon_copy *copy;

    if (entry->type != NTUSER_OBJ_ICON) return;
    copy = set_server_object( entry, NULL );
    if (!copy || copy == ICON_NO_COPY) return;
    if (process) process->icon_copies -= copy->size;
    free( copy );
}

/* allocate a user handle for a given object */
user_handle_t alloc_user_handle( void *ptr, volatile void *shared, unsigned short type )
{
    struct obj_locator locator = {0};
    const user_entry_t *entry;

    if (shared) locator = get_shared_object_locator( shared );
    if (!(entry = alloc_user_entry( locator, type ))) return 0;
    set_server_object( entry, ptr );
    return entry_to_handle( entry );
}

/* the user object keeps its handle and moves to another thread (a desktop window whose manager was replaced, B120):
 * the entry names the owner thread and process, which the clients check */
void set_user_handle_owner( user_handle_t handle, struct thread *thread )
{
    user_entry_t *entry = handle_to_entry( handle );
    unsigned int new_pid = get_process_id( thread->process );

    if (!entry) return;
    if (entry->pid != new_pid)
    {
        user_handle_dec( entry->pid );
        user_handle_inc( thread->process );
    }
    entry->tid = get_thread_id( thread );
    entry->pid = new_pid;
}

/* return a pointer to a user object from its handle */
void *get_user_object( user_handle_t handle, unsigned short type )
{
    const user_entry_t *entry;

    if (!(entry = handle_to_entry( handle )) || entry->type != type) return NULL;
    return get_server_object( entry );
}

/* get the full handle for a possibly truncated handle */
user_handle_t get_user_full_handle( user_handle_t handle )
{
    const user_entry_t *entry;

    if (handle >> 16) return handle;
    if (!(entry = handle_to_entry( handle ))) return handle;
    return entry_to_handle( entry );
}

/* same as get_user_object plus set the handle to the full 32-bit value */
void *get_user_object_handle( user_handle_t *handle, unsigned short type )
{
    const user_entry_t *entry;

    if (!(entry = handle_to_entry( *handle )) || entry->type != type) return NULL;
    *handle = entry_to_handle( entry );
    return get_server_object( entry );
}

/* free a user handle and return a pointer to the object */
void *free_user_handle( user_handle_t handle )
{
    user_entry_t *entry;
    void *ret;

    if (!(entry = handle_to_entry( handle )))
    {
        set_error( STATUS_INVALID_HANDLE );
        return NULL;
    }

    ret = set_server_object( entry, NULL );
    free_user_entry( entry );
    return ret;
}

/* return the next user handle after 'handle' that is of a given type */
void *next_user_handle( user_handle_t *handle, unsigned short type )
{
    const user_entry_t *entry, *handles = shared_session->user_entries;

    if (!*handle) entry = handles;
    else
    {
        int index = ((*handle & 0xffff) - FIRST_USER_HANDLE) >> 1;
        if (index < 0 || index >= nb_handles) return NULL;
        entry = handles + index + 1;  /* start from the next one */
    }
    while (entry < handles + nb_handles)
    {
        if (!type || entry->type == type)
        {
            *handle = entry_to_handle( entry );
            return get_server_object( entry );
        }
        entry++;
    }
    return NULL;
}

/* free client-side user handles managed by the process */
void free_process_user_handles( struct process *process )
{
    user_entry_t *handles = shared_session->user_entries;
    unsigned int i, pid = get_process_id( process );

    for (i = 0; i < nb_handles; i++)
    {
        user_entry_t *entry = handles + i;
        switch (entry->type)
        {
        case NTUSER_OBJ_MENU:
        case NTUSER_OBJ_ICON:
        case NTUSER_OBJ_WINPOS:
        case NTUSER_OBJ_ACCEL:
        case NTUSER_OBJ_IMC:
            if (entry->pid != pid) break;
            free_icon_copy( entry, process );
            free_user_entry( entry );
            break;
        case NTUSER_OBJ_HOOK:
        case NTUSER_OBJ_WINDOW:
        default:
            continue;
        }
    }
}

/* allocate an arbitrary user handle */
DECL_HANDLER(alloc_user_handle)
{
    reply->handle = alloc_user_handle( ICON_NO_COPY /* only used for icons */, NULL, req->type );
}


/* free an arbitrary user handle */
DECL_HANDLER(free_user_handle)
{
    user_entry_t *entry;

    if ((entry = handle_to_entry( req->handle )) && entry->type == req->type)
    {
        if (entry->type == NTUSER_OBJ_ICON)
        {
            struct process *process = get_process_from_id( entry->pid );

            free_icon_copy( entry, process );
            if (process) release_object( process );
            clear_error();
        }
        free_user_entry( entry );
    }
    else
        set_error( STATUS_INVALID_HANDLE );
}

/* keep the picture of an icon of the current process for the others */
DECL_HANDLER(set_icon_copy)
{
    const user_entry_t *entry = handle_to_entry( req->handle );
    struct process *process = current->process;
    data_size_t size;
    struct icon_copy *copy;

    if (!entry || entry->type != NTUSER_OBJ_ICON || entry->pid != get_process_id( process ))
    {
        set_error( STATUS_INVALID_HANDLE );
        return;
    }
    if (get_server_object( entry ) != ICON_NO_COPY)
    {
        set_error( STATUS_OBJECT_NAME_EXISTS );
        return;
    }
    if (!req->width || !req->height || req->width > ICON_COPY_MAX_SIZE || req->height > ICON_COPY_MAX_SIZE ||
        (req->flags & ~(ICON_COPY_COLOR | ICON_COPY_ALPHA)) || req->flags == ICON_COPY_ALPHA)
    {
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }
    size = (req->width + 15) / 16 * 2 * req->height;
    if (!(req->flags & ICON_COPY_COLOR)) size *= 2;
    if (req->flags & ICON_COPY_COLOR) size += req->width * req->height * 4;
    if (req->flags & ICON_COPY_ALPHA) size += req->width * req->height * 4;
    if (size != get_req_data_size())
    {
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }
    if (size > MAX_PROCESS_ICONS - process->icon_copies)
    {
        set_error( STATUS_QUOTA_EXCEEDED );
        return;
    }
    if (!(copy = mem_alloc( offsetof( struct icon_copy, data[size] )))) return;
    copy->is_icon   = !!req->is_icon;
    copy->hotspot_x = req->hotspot_x;
    copy->hotspot_y = req->hotspot_y;
    copy->width     = req->width;
    copy->height    = req->height;
    copy->flags     = req->flags;
    copy->size      = size;
    memcpy( copy->data, get_req_data(), size );
    process->icon_copies += size;
    set_server_object( entry, copy );
}

/* read the picture of an icon */
DECL_HANDLER(get_icon_copy)
{
    struct icon_copy *copy = get_user_object( req->handle, NTUSER_OBJ_ICON );

    if (!copy || copy == ICON_NO_COPY)
    {
        set_error( STATUS_INVALID_HANDLE );
        return;
    }
    reply->is_icon   = copy->is_icon;
    reply->hotspot_x = copy->hotspot_x;
    reply->hotspot_y = copy->hotspot_y;
    reply->width     = copy->width;
    reply->height    = copy->height;
    reply->flags     = copy->flags;
    reply->total     = copy->size;
    if (get_reply_max_size() >= copy->size) set_reply_data( copy->data, copy->size );
}

/* query a process's GUI object counts and peaks (GetGuiResources) */
DECL_HANDLER(get_gui_resources)
{
    struct process *process;

    if (!(process = get_process_from_handle( req->handle, PROCESS_QUERY_LIMITED_INFORMATION )))
        return;
    switch (req->flags)
    {
    case 0: /* GR_GDIOBJECTS */
    case 2: /* GR_GDIOBJECTS_PEAK */
        reply->count = 0;
        if (process->gdi_handles_addr && process->running_threads && !process->is_terminating)
        {
            unsigned int counts[2] = { 0, 0 };

            if (read_process_memory_vm_only( process, process->gdi_handles_addr, sizeof(counts), (char *)counts ))
            {
                if (counts[0] > counts[1]) counts[1] = counts[0];
                reply->count = (req->flags == 0) ? counts[0] : counts[1];
            }
        }
        break;
    case 1: /* GR_USEROBJECTS */      reply->count = process->user_handles; break;
    case 4: /* GR_USEROBJECTS_PEAK */ reply->count = process->user_handles_peak; break;
    default: set_error( STATUS_INVALID_PARAMETER ); break;
    }
    release_object( process );
}

/* register the calling process's GDI object count/peak address once (from win32u) */
DECL_HANDLER(set_gdi_handles_addr)
{
    if (current->process->gdi_handles_addr) return;
    if (!req->addr || (req->addr & (sizeof(unsigned int) - 1)) ||
        req->addr + 2 * sizeof(unsigned int) <= req->addr)
    {
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }
    current->process->gdi_handles_addr = req->addr;
}

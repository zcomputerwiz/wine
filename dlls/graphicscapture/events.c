/* TypedEventHandler lists for Windows.Graphics.Capture
 *
 * Copyright (C) 2026 WineExplorer contributors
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

#include "private.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(capture);

/* TypedEventHandler<Direct3D11CaptureFramePool, IInspectable> and TypedEventHandler<GraphicsCaptureItem, IInspectable>
 * are both IUnknown plus Invoke( sender, args ) */
typedef struct typed_handler typed_handler;
struct typed_handler_vtbl
{
    HRESULT (WINAPI *QueryInterface)( typed_handler *iface, REFIID iid, void **out );
    ULONG (WINAPI *AddRef)( typed_handler *iface );
    ULONG (WINAPI *Release)( typed_handler *iface );
    HRESULT (WINAPI *Invoke)( typed_handler *iface, IInspectable *sender, IInspectable *args );
};
struct typed_handler
{
    const struct typed_handler_vtbl *lpVtbl;
};

struct handler_entry
{
    struct list entry;
    INT64 token;
    typed_handler *handler;
};

static LONG64 next_token;

void event_list_init( struct event_list *list )
{
    InitializeSRWLock( &list->lock );
    list_init( &list->handlers );
}

void event_list_clear( struct event_list *list )
{
    struct handler_entry *entry, *next;
    struct list removed = LIST_INIT( removed );

    AcquireSRWLockExclusive( &list->lock );
    list_move_tail( &removed, &list->handlers );
    ReleaseSRWLockExclusive( &list->lock );

    LIST_FOR_EACH_ENTRY_SAFE( entry, next, &removed, struct handler_entry, entry )
    {
        entry->handler->lpVtbl->Release( entry->handler );
        free( entry );
    }
}

HRESULT event_list_add( struct event_list *list, IUnknown *handler, EventRegistrationToken *token )
{
    struct handler_entry *entry;

    if (!handler) return E_INVALIDARG;
    if (!token) return E_POINTER;
    if (!(entry = calloc( 1, sizeof(*entry) ))) return E_OUTOFMEMORY;
    entry->handler = (typed_handler *)handler;
    entry->handler->lpVtbl->AddRef( entry->handler );
    entry->token = InterlockedIncrement64( &next_token );

    AcquireSRWLockExclusive( &list->lock );
    list_add_tail( &list->handlers, &entry->entry );
    ReleaseSRWLockExclusive( &list->lock );

    token->value = entry->token;
    return S_OK;
}

/* an unknown token is not an error (host probe) */
HRESULT event_list_remove( struct event_list *list, EventRegistrationToken token )
{
    struct handler_entry *entry, *found = NULL;

    AcquireSRWLockExclusive( &list->lock );
    LIST_FOR_EACH_ENTRY( entry, &list->handlers, struct handler_entry, entry )
    {
        if (entry->token != token.value) continue;
        list_remove( &entry->entry );
        found = entry;
        break;
    }
    ReleaseSRWLockExclusive( &list->lock );

    if (found)
    {
        found->handler->lpVtbl->Release( found->handler );
        free( found );
    }
    return S_OK;
}

BOOL event_list_empty( struct event_list *list )
{
    BOOL empty;

    AcquireSRWLockShared( &list->lock );
    empty = list_empty( &list->handlers );
    ReleaseSRWLockShared( &list->lock );
    return empty;
}

void event_list_invoke( struct event_list *list, IInspectable *sender )
{
    typed_handler **handlers = NULL;
    struct handler_entry *entry;
    UINT count, i = 0;

    AcquireSRWLockShared( &list->lock );
    if ((count = list_count( &list->handlers )) && (handlers = malloc( count * sizeof(*handlers) )))
    {
        LIST_FOR_EACH_ENTRY( entry, &list->handlers, struct handler_entry, entry )
        {
            handlers[i] = entry->handler;
            handlers[i]->lpVtbl->AddRef( handlers[i] );
            i++;
        }
    }
    ReleaseSRWLockShared( &list->lock );

    for (i = 0; handlers && i < count; i++)
    {
        HRESULT hr = handlers[i]->lpVtbl->Invoke( handlers[i], sender, NULL );
        if (FAILED(hr)) WARN( "handler %p returned %#lx.\n", handlers[i], hr );
        handlers[i]->lpVtbl->Release( handlers[i] );
    }
    free( handlers );
}

/*
 * Shared WinRT event handler list helpers (EventRegistrationToken, struct list, snapshot, invoke without lock).
 *
 * Copyright 2026 WineExplorer contributors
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

#ifndef __WINE_WINE_WINRT_EVENTS_H
#define __WINE_WINE_WINRT_EVENTS_H

/*
 * Include after windows.foundation.h (or roapi.h for agile references) with COBJMACROS defined.
 * All locking is performed by the caller (via the *_cs / *_srw convenience wrappers or directly
 * around the *_unlocked helpers).
 *
 * No handler is called or released, and no agile reference resolved, under the lock: each may run
 * code of the program, or wait for a thread that waits for the lock.
 *
 * With WINRT_EVENTS_AGILE: handlers registered with winrt_event_add_agile_cs are stored directly when
 * they implement IAgileObject, or as an agile reference otherwise, so that they can be invoked from
 * thread-pool threads. Such a list is read with winrt_event_snapshot_agile_cs.
 */

#include "wine/list.h"
#ifdef WINRT_EVENTS_AGILE
#include "roapi.h"
#endif

struct winrt_event_entry
{
    struct list entry;
    EventRegistrationToken token;
    UINT32 tag;
    IUnknown *handler;
#ifdef WINRT_EVENTS_AGILE
    IAgileReference *reference;
    const GUID *iid;
#endif
};

static inline void winrt_event_entry_free( struct winrt_event_entry *entry )
{
    if (entry->handler) IUnknown_Release( entry->handler );
#ifdef WINRT_EVENTS_AGILE
    if (entry->reference) IAgileReference_Release( entry->reference );
#endif
    free( entry );
}

static inline LONG64 winrt_event_next_token( void )
{
    static LONG64 next_token;
    return InterlockedIncrement64( &next_token );
}

static inline void winrt_event_ensure_init( struct list *list )
{
    if (!list->next) list_init( list );
}

static inline HRESULT winrt_event_entry_alloc( UINT32 tag, IUnknown *handler, EventRegistrationToken *token,
                                               struct winrt_event_entry **out )
{
    struct winrt_event_entry *entry;

    if (!token) return E_POINTER;
    token->value = 0;
    if (!handler) return E_INVALIDARG;
    if (!(entry = calloc( 1, sizeof(*entry) ))) return E_OUTOFMEMORY;
    entry->tag = tag;
    entry->handler = handler;
    IUnknown_AddRef( handler );
    entry->token.value = winrt_event_next_token();
    *out = entry;
    return S_OK;
}

static inline HRESULT winrt_event_add_unlocked( struct list *list, UINT32 tag, IUnknown *handler,
                                                EventRegistrationToken *token )
{
    struct winrt_event_entry *entry;
    HRESULT hr;

    if (FAILED(hr = winrt_event_entry_alloc( tag, handler, token, &entry ))) return hr;
    *token = entry->token;
    winrt_event_ensure_init( list );
    list_add_tail( list, &entry->entry );
    return S_OK;
}

static inline struct winrt_event_entry *winrt_event_take_unlocked( struct list *list, UINT32 tag,
                                                                   EventRegistrationToken token )
{
    struct winrt_event_entry *entry;

    if (!list->next) return NULL;
    LIST_FOR_EACH_ENTRY( entry, list, struct winrt_event_entry, entry )
    {
        if (entry->tag != tag || entry->token.value != token.value) continue;
        list_remove( &entry->entry );
        return entry;
    }
    return NULL;
}

static inline IUnknown **winrt_event_snapshot_unlocked( struct list *list, UINT32 tag, BOOL match_tag,
                                                        unsigned int *count )
{
    struct winrt_event_entry *entry;
    IUnknown **handlers = NULL;
    unsigned int n;

    *count = 0;
    if (!list->next) return NULL;
    n = list_count( list );
    if (!n || !(handlers = calloc( n, sizeof(*handlers) ))) return NULL;
    LIST_FOR_EACH_ENTRY( entry, list, struct winrt_event_entry, entry )
    {
        if (match_tag && entry->tag != tag) continue;
        if (!entry->handler) continue;
        IUnknown_AddRef( entry->handler );
        handlers[(*count)++] = entry->handler;
    }
    return handlers;
}

static inline void winrt_event_snapshot_free( IUnknown **handlers, unsigned int count )
{
    unsigned int i;

    for (i = 0; i < count; i++) IUnknown_Release( handlers[i] );
    free( handlers );
}

static inline void winrt_event_clear( struct list *list )
{
    struct winrt_event_entry *entry, *next;

    if (!list->next) return;
    LIST_FOR_EACH_ENTRY_SAFE( entry, next, list, struct winrt_event_entry, entry )
    {
        list_remove( &entry->entry );
        winrt_event_entry_free( entry );
    }
}

/* CRITICAL_SECTION helpers */

static inline HRESULT winrt_event_add_cs( struct list *list, CRITICAL_SECTION *cs, UINT32 tag,
                                          IUnknown *handler, EventRegistrationToken *token )
{
    struct winrt_event_entry *entry;
    HRESULT hr;

    if (FAILED(hr = winrt_event_entry_alloc( tag, handler, token, &entry ))) return hr;
    *token = entry->token;  /* the entry may be gone once the lock is released */
    EnterCriticalSection( cs );
    winrt_event_ensure_init( list );
    list_add_tail( list, &entry->entry );
    LeaveCriticalSection( cs );
    return S_OK;
}

#ifdef WINRT_EVENTS_AGILE
static inline HRESULT winrt_event_add_agile_cs( struct list *list, CRITICAL_SECTION *cs, UINT32 tag,
                                                IUnknown *handler, const GUID *iid, EventRegistrationToken *token )
{
    struct winrt_event_entry *entry;
    IAgileObject *agile;
    HRESULT hr;

    if (!token) return E_POINTER;
    token->value = 0;
    if (!handler) return E_INVALIDARG;
    if (!(entry = calloc( 1, sizeof(*entry) ))) return E_OUTOFMEMORY;
    entry->tag = tag;
    entry->iid = iid;
    if (SUCCEEDED(IUnknown_QueryInterface( handler, &IID_IAgileObject, (void **)&agile )))
    {
        IAgileObject_Release( agile );
        entry->handler = handler;
        IUnknown_AddRef( handler );
    }
    else if (FAILED(hr = RoGetAgileReference( AGILEREFERENCE_DEFAULT, iid, handler, &entry->reference )))
    {
        free( entry );
        return hr;
    }
    entry->token.value = winrt_event_next_token();
    *token = entry->token;  /* the entry may be gone once the lock is released */
    EnterCriticalSection( cs );
    winrt_event_ensure_init( list );
    list_add_tail( list, &entry->entry );
    LeaveCriticalSection( cs );
    return S_OK;
}
#endif

static inline HRESULT winrt_event_remove_cs( struct list *list, CRITICAL_SECTION *cs, UINT32 tag,
                                             EventRegistrationToken token )
{
    struct winrt_event_entry *entry;

    EnterCriticalSection( cs );
    entry = winrt_event_take_unlocked( list, tag, token );
    LeaveCriticalSection( cs );
    if (entry) winrt_event_entry_free( entry );
    return S_OK;
}

static inline IUnknown **winrt_event_snapshot_cs( struct list *list, CRITICAL_SECTION *cs, UINT32 tag,
                                                  BOOL match_tag, unsigned int *count )
{
    IUnknown **handlers;

    EnterCriticalSection( cs );
    handlers = winrt_event_snapshot_unlocked( list, tag, match_tag, count );
    LeaveCriticalSection( cs );
    return handlers;
}

#ifdef WINRT_EVENTS_AGILE
/* the handlers of a list filled with winrt_event_add_agile_cs, for the calling thread */
static inline IUnknown **winrt_event_snapshot_agile_cs( struct list *list, CRITICAL_SECTION *cs, unsigned int *count )
{
    struct
    {
        IUnknown *handler;
        IAgileReference *reference;
        const GUID *iid;
    } *items = NULL;
    struct winrt_event_entry *entry;
    unsigned int i, n = 0;
    IUnknown **handlers;

    *count = 0;
    EnterCriticalSection( cs );
    if (list->next && (n = list_count( list )) && (items = calloc( n, sizeof(*items) )))
    {
        i = 0;
        LIST_FOR_EACH_ENTRY( entry, list, struct winrt_event_entry, entry )
        {
            if ((items[i].handler = entry->handler)) IUnknown_AddRef( entry->handler );
            if ((items[i].reference = entry->reference)) IAgileReference_AddRef( entry->reference );
            items[i++].iid = entry->iid;
        }
    }
    LeaveCriticalSection( cs );
    if (!items) return NULL;

    /* resolving may call the thread the handler belongs to, which may be waiting for the lock */
    handlers = calloc( n, sizeof(*handlers) );
    for (i = 0; i < n; i++)
    {
        IUnknown *handler = items[i].handler;

        if (items[i].reference)
        {
            if (!handlers || FAILED(IAgileReference_Resolve( items[i].reference, items[i].iid, (void **)&handler )))
                handler = NULL;
            IAgileReference_Release( items[i].reference );
        }
        if (!handler) continue;
        if (handlers) handlers[(*count)++] = handler;
        else IUnknown_Release( handler );
    }
    free( items );
    return handlers;
}
#endif

/* SRWLOCK helpers */

static inline HRESULT winrt_event_add_srw( struct list *list, SRWLOCK *lock, UINT32 tag,
                                           IUnknown *handler, EventRegistrationToken *token )
{
    struct winrt_event_entry *entry;
    HRESULT hr;

    if (FAILED(hr = winrt_event_entry_alloc( tag, handler, token, &entry ))) return hr;
    *token = entry->token;
    AcquireSRWLockExclusive( lock );
    winrt_event_ensure_init( list );
    list_add_tail( list, &entry->entry );
    ReleaseSRWLockExclusive( lock );
    return S_OK;
}

static inline HRESULT winrt_event_remove_srw( struct list *list, SRWLOCK *lock, UINT32 tag,
                                              EventRegistrationToken token )
{
    struct winrt_event_entry *entry;

    AcquireSRWLockExclusive( lock );
    entry = winrt_event_take_unlocked( list, tag, token );
    ReleaseSRWLockExclusive( lock );
    if (entry) winrt_event_entry_free( entry );
    return S_OK;
}

static inline IUnknown **winrt_event_snapshot_srw( struct list *list, SRWLOCK *lock, UINT32 tag,
                                                   BOOL match_tag, unsigned int *count )
{
    IUnknown **handlers;

    AcquireSRWLockShared( lock );
    handlers = winrt_event_snapshot_unlocked( list, tag, match_tag, count );
    ReleaseSRWLockShared( lock );
    return handlers;
}

/* every ITypedEventHandler<TSender, TArgs> has this vtable layout */
struct winrt_typed_handler;
struct winrt_typed_handler_vtbl
{
    HRESULT (WINAPI *QueryInterface)( struct winrt_typed_handler *iface, REFIID iid, void **out );
    ULONG (WINAPI *AddRef)( struct winrt_typed_handler *iface );
    ULONG (WINAPI *Release)( struct winrt_typed_handler *iface );
    HRESULT (WINAPI *Invoke)( struct winrt_typed_handler *iface, IInspectable *sender, IInspectable *args );
};
struct winrt_typed_handler
{
    const struct winrt_typed_handler_vtbl *lpVtbl;
};

static inline void winrt_event_invoke_snapshot( IUnknown **handlers, unsigned int count,
                                                IInspectable *sender, IInspectable *args )
{
    unsigned int i;

    if (!handlers) return;
    for (i = 0; i < count; i++)
    {
        struct winrt_typed_handler *handler = (struct winrt_typed_handler *)handlers[i];
        handler->lpVtbl->Invoke( handler, sender, args );
        IUnknown_Release( handlers[i] );
    }
    free( handlers );
}

#endif /* __WINE_WINE_WINRT_EVENTS_H */

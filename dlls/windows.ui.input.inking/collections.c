/* WinRT Windows.UI.Input.Inking collections and event handlers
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

WINE_DEFAULT_DEBUG_CHANNEL(inking);

#define WINRT_VECTOR_INSPECTABLE
#include "wine/winrt_vector.h"

const struct vector_iids stroke_vector_iids =
{
    .view = &IID_IVectorView_InkStroke,
    .iterable = &IID_IIterable_InkStroke,
    .iterator = &IID_IIterator_InkStroke,
};

const struct vector_iids recognition_vector_iids =
{
    .view = &IID_IVectorView_InkRecognitionResult,
    .iterable = &IID_IIterable_InkRecognitionResult,
    .iterator = &IID_IIterator_InkRecognitionResult,
};

HRESULT vector_view_create( const struct vector_iids *iids, IInspectable **elements, UINT32 count, void **out )
{
    struct winrt_vector_iids wiids = { iids->iterable, iids->iterator, NULL, iids->view };
    return winrt_vector_view_inspectable_create( &wiids, elements, count, out );
}

HRESULT vector_create( const GUID *iid, const struct vector_iids *iids, IInspectable **elements, UINT32 count, void **out )
{
    struct winrt_vector_iids wiids = { iids->iterable, iids->iterator, iid, iids->view };
    return winrt_vector_inspectable_create_init( &wiids, elements, count, (IVector_IInspectable **)out );
}

HRESULT vector_get_elements( void *vector, IInspectable ***elements, UINT32 *count )
{
    return winrt_vector_inspectable_get_elements( vector, elements, count );
}

/* event handlers */

struct event_entry
{
    struct list entry;
    EventRegistrationToken token;
    IUnknown *handler;
};

static LONG64 next_token;

void event_handlers_init( struct event_handlers *handlers )
{
    list_init( &handlers->entries );
}

HRESULT event_handlers_add( struct event_handlers *handlers, IUnknown *handler, EventRegistrationToken *token )
{
    struct event_entry *entry;

    if (!handler) return E_INVALIDARG;
    if (!(entry = calloc( 1, sizeof(*entry) ))) return E_OUTOFMEMORY;
    entry->token.value = InterlockedIncrement64( &next_token );
    entry->handler = handler;
    IUnknown_AddRef( handler );
    list_add_tail( &handlers->entries, &entry->entry );
    *token = entry->token;
    return S_OK;
}

/* a token that is not registered (removed twice) is accepted, as on Windows */
HRESULT event_handlers_remove( struct event_handlers *handlers, EventRegistrationToken token )
{
    struct event_entry *entry;

    LIST_FOR_EACH_ENTRY( entry, &handlers->entries, struct event_entry, entry )
    {
        if (entry->token.value != token.value) continue;
        list_remove( &entry->entry );
        IUnknown_Release( entry->handler );
        free( entry );
        break;
    }
    return S_OK;
}

/* every ITypedEventHandler<TSender, TResult> has this layout */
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

void event_handlers_invoke( struct event_handlers *handlers, CRITICAL_SECTION *cs, IInspectable *sender, IInspectable *args )
{
    struct event_entry *entry;
    IUnknown **snapshot = NULL;
    UINT32 i, count = 0;
    HRESULT hr;

    EnterCriticalSection( cs );
    count = list_count( &handlers->entries );
    if (count && (snapshot = calloc( count, sizeof(*snapshot) )))
    {
        i = 0;
        LIST_FOR_EACH_ENTRY( entry, &handlers->entries, struct event_entry, entry )
        {
            snapshot[i] = entry->handler;
            IUnknown_AddRef( snapshot[i] );
            i++;
        }
    }
    LeaveCriticalSection( cs );
    if (!snapshot) return;

    for (i = 0; i < count; i++)
    {
        typed_handler *handler = (typed_handler *)snapshot[i];
        if (FAILED(hr = handler->lpVtbl->Invoke( handler, sender, args ))) WARN( "handler %p failed, hr %#lx.\n", handler, hr );
        IUnknown_Release( snapshot[i] );
    }
    free( snapshot );
}

void event_handlers_clear( struct event_handlers *handlers )
{
    struct event_entry *entry, *next;

    LIST_FOR_EACH_ENTRY_SAFE( entry, next, &handlers->entries, struct event_entry, entry )
    {
        list_remove( &entry->entry );
        IUnknown_Release( entry->handler );
        free( entry );
    }
}

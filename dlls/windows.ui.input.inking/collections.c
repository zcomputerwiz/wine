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

/* event handlers (backed by wine/winrt_events.h) */

#include "wine/winrt_events.h"

void event_handlers_init( struct event_handlers *handlers )
{
    list_init( &handlers->entries );
}

HRESULT event_handlers_add( struct event_handlers *handlers, IUnknown *handler, EventRegistrationToken *token )
{
    return winrt_event_add_unlocked( &handlers->entries, 0, handler, token );
}

/* a token that is not registered (removed twice) is accepted, as on Windows */
HRESULT event_handlers_remove( struct event_handlers *handlers, EventRegistrationToken token )
{
    struct winrt_event_entry *entry = winrt_event_take_unlocked( &handlers->entries, 0, token );
    if (entry) winrt_event_entry_free( entry );
    return S_OK;
}

void event_handlers_invoke( struct event_handlers *handlers, CRITICAL_SECTION *cs, IInspectable *sender, IInspectable *args )
{
    unsigned int count = 0;
    IUnknown **snapshot = winrt_event_snapshot_cs( &handlers->entries, cs, 0, FALSE, &count );
    winrt_event_invoke_snapshot( snapshot, count, sender, args );
}

void event_handlers_clear( struct event_handlers *handlers )
{
    winrt_event_clear( &handlers->entries );
}

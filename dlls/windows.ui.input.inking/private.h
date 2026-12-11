/* WinRT Windows.UI.Input.Inking Implementation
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

#ifndef __WINE_WINDOWS_UI_INPUT_INKING_PRIVATE_H
#define __WINE_WINDOWS_UI_INPUT_INKING_PRIVATE_H

#include <stdarg.h>
#include <stddef.h>

#define COBJMACROS
#include "windef.h"
#include "winbase.h"
#include "winstring.h"
#include "activation.h"

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#define WIDL_using_Windows_Foundation_Numerics
#define WIDL_using_Windows_Storage_Streams
#define WIDL_using_Windows_UI
#define WIDL_using_Windows_UI_Core
#define WIDL_using_Windows_UI_Input_Inking
#define WIDL_using_Windows_UI_Input_Inking_Core
#include "windows.foundation.h"
#include "windows.ui.input.inking.h"
#include "inkrenderer.h"

#include "wine/list.h"

extern IActivationFactory *drawing_attributes_factory;
extern IActivationFactory *stroke_container_factory;
extern IActivationFactory *wet_stroke_source_factory;
extern IActivationFactory *independent_input_source_factory;

HRESULT renderer_get_class_object( REFIID iid, void **out );
extern IActivationFactory *ruler_factory;

HRESULT presenter_add_ruler( IInkPresenter *ink_presenter );

HRESULT drawing_attributes_copy( IInkDrawingAttributes *src, IInkDrawingAttributes **out );
HRESULT stroke_container_create( IInkStrokeContainer **out );

/* a read-only vector of objects (IVectorView<T *> and IIterable<T *> of the given IIDs) */
struct vector_iids
{
    const GUID *view;
    const GUID *iterable;
    const GUID *iterator;
};
extern const struct vector_iids stroke_vector_iids;
extern const struct vector_iids recognition_vector_iids;
HRESULT vector_view_create( const struct vector_iids *iids, IInspectable **elements, UINT32 count, void **out );

/* the handlers of one event: added with a token, removed by it; never raised (there is no ink input) */
struct event_handlers
{
    struct list entries;
};
void event_handlers_init( struct event_handlers *handlers );
HRESULT event_handlers_add( struct event_handlers *handlers, IUnknown *handler, EventRegistrationToken *token );
HRESULT event_handlers_remove( struct event_handlers *handlers, EventRegistrationToken token );
void event_handlers_clear( struct event_handlers *handlers );

#define DEFINE_IINSPECTABLE_( pfx, iface_type, impl_type, impl_from, iface_mem, expr )        \
    static inline impl_type *impl_from( iface_type *iface )                                   \
    {                                                                                         \
        return CONTAINING_RECORD( iface, impl_type, iface_mem );                              \
    }                                                                                         \
    static HRESULT WINAPI pfx##_QueryInterface( iface_type *iface, REFIID iid, void **out )   \
    {                                                                                         \
        impl_type *impl = impl_from( iface );                                                 \
        return IInspectable_QueryInterface( (IInspectable *)(expr), iid, out );               \
    }                                                                                         \
    static ULONG WINAPI pfx##_AddRef( iface_type *iface )                                     \
    {                                                                                         \
        impl_type *impl = impl_from( iface );                                                 \
        return IInspectable_AddRef( (IInspectable *)(expr) );                                 \
    }                                                                                         \
    static ULONG WINAPI pfx##_Release( iface_type *iface )                                    \
    {                                                                                         \
        impl_type *impl = impl_from( iface );                                                 \
        return IInspectable_Release( (IInspectable *)(expr) );                                \
    }                                                                                         \
    static HRESULT WINAPI pfx##_GetIids( iface_type *iface, ULONG *iid_count, IID **iids )    \
    {                                                                                         \
        impl_type *impl = impl_from( iface );                                                 \
        return IInspectable_GetIids( (IInspectable *)(expr), iid_count, iids );               \
    }                                                                                         \
    static HRESULT WINAPI pfx##_GetRuntimeClassName( iface_type *iface, HSTRING *class_name ) \
    {                                                                                         \
        impl_type *impl = impl_from( iface );                                                 \
        return IInspectable_GetRuntimeClassName( (IInspectable *)(expr), class_name );        \
    }                                                                                         \
    static HRESULT WINAPI pfx##_GetTrustLevel( iface_type *iface, TrustLevel *trust_level )   \
    {                                                                                         \
        impl_type *impl = impl_from( iface );                                                 \
        return IInspectable_GetTrustLevel( (IInspectable *)(expr), trust_level );             \
    }
#define DEFINE_IINSPECTABLE( pfx, iface_type, impl_type, base_iface ) \
    DEFINE_IINSPECTABLE_( pfx, iface_type, impl_type, impl_from_##iface_type, iface_type##_iface, &impl->base_iface )

#endif

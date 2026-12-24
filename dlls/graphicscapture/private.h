/* WinRT GraphicsCapture Implementation
 *
 * Copyright (C) 2023 Mohamad Al-Jaf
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

#ifndef __WINE_WINDOWS_GRAPHICSCAPTURE_PRIVATE_H
#define __WINE_WINDOWS_GRAPHICSCAPTURE_PRIVATE_H

#include <stdarg.h>

#define COBJMACROS
#include "windef.h"
#include "winbase.h"
#include "winuser.h"
#include "winstring.h"
#include "objbase.h"

#include "activation.h"
#include "roapi.h"
#include "d3d11.h"
#include "dxgi.h"

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#include "windows.foundation.h"
#define WIDL_using_Windows_Graphics
#define WIDL_using_Windows_Graphics_DirectX
#define WIDL_using_Windows_Graphics_DirectX_Direct3D11
#define WIDL_using_Windows_System
#define WIDL_using_Windows_Security_Authorization_AppCapabilityAccess
#define WIDL_using_Windows_Graphics_Capture
#include "windows.graphics.capture.h"
#include "windows.graphics.capture.interop.h"
#include "windows.graphics.directx.direct3d11.interop.h"

#include "wine/list.h"
#include "wine/weakref.h"

typedef __x_Windows_CGraphics_CDirectX_CDirect3D11_CIDirect3DDxgiInterfaceAccess IDxgiAccess;
#define IID_IDxgiAccess IID___x_Windows_CGraphics_CDirectX_CDirect3D11_CIDirect3DDxgiInterfaceAccess
#define IDxgiAccess_GetInterface __x_Windows_CGraphics_CDirectX_CDirect3D11_CIDirect3DDxgiInterfaceAccess_GetInterface
#define IDxgiAccess_Release __x_Windows_CGraphics_CDirectX_CDirect3D11_CIDirect3DDxgiInterfaceAccess_Release

extern IActivationFactory *access_factory;
extern IActivationFactory *item_factory;
extern IActivationFactory *pool_factory;
extern IActivationFactory *session_factory;

/* events.c: TypedEventHandler<X, IInspectable> lists; every such delegate has the same layout */
struct event_list
{
    SRWLOCK lock;
    struct list handlers;
};
void event_list_init( struct event_list *list );
void event_list_clear( struct event_list *list );
HRESULT event_list_add( struct event_list *list, IUnknown *handler, EventRegistrationToken *token );
HRESULT event_list_remove( struct event_list *list, EventRegistrationToken token );
BOOL event_list_empty( struct event_list *list );
void event_list_invoke( struct event_list *list, IInspectable *sender );

HRESULT create_hstring( const WCHAR *str, HSTRING *out );
HRESULT async_access_status_completed( AppCapabilityAccessStatus value, IAsyncOperation_AppCapabilityAccessStatus **out );

/* item.c */
struct capture_item;
struct capture_item *capture_item_from_iface( IGraphicsCaptureItem *iface );
HWND capture_item_window( struct capture_item *item );
HMONITOR capture_item_monitor( struct capture_item *item );
BOOL capture_item_area( struct capture_item *item, RECT *rect );

/* pool.c: a buffer is a texture of the pool's size and format, counted until the pool gets it back */
struct frame_pool;
struct frame_pool *frame_pool_from_iface( IDirect3D11CaptureFramePool *iface );
void frame_pool_add_ref( struct frame_pool *pool );
void frame_pool_release( struct frame_pool *pool );
HRESULT frame_pool_get_buffer( struct frame_pool *pool, ID3D11Device **device, D3D11_TEXTURE2D_DESC *desc );
void frame_pool_return_buffer( struct frame_pool *pool, ID3D11Texture2D *texture );
void frame_pool_queue_frame( struct frame_pool *pool, ID3D11Texture2D *texture, SizeInt32 content_size, TimeSpan time );
HRESULT create_capture_session( struct frame_pool *pool, IGraphicsCaptureItem *item, IGraphicsCaptureSession **out );

/* source.c: what fills the buffers */
struct capture_source;
BOOL capture_source_supported(void);
HRESULT capture_source_start( struct frame_pool *pool, struct capture_item *item, BOOL cursor, struct capture_source **out );
void capture_source_stop( struct capture_source *source );

#define DEFINE_IINSPECTABLE_( pfx, iface_type, impl_type, impl_from, iface_mem, expr )             \
    static inline impl_type *impl_from( iface_type *iface )                                        \
    {                                                                                              \
        return CONTAINING_RECORD( iface, impl_type, iface_mem );                                   \
    }                                                                                              \
    static HRESULT WINAPI pfx##_QueryInterface( iface_type *iface, REFIID iid, void **out )        \
    {                                                                                              \
        impl_type *impl = impl_from( iface );                                                      \
        return IInspectable_QueryInterface( (IInspectable *)(expr), iid, out );                    \
    }                                                                                              \
    static ULONG WINAPI pfx##_AddRef( iface_type *iface )                                          \
    {                                                                                              \
        impl_type *impl = impl_from( iface );                                                      \
        return IInspectable_AddRef( (IInspectable *)(expr) );                                      \
    }                                                                                              \
    static ULONG WINAPI pfx##_Release( iface_type *iface )                                         \
    {                                                                                              \
        impl_type *impl = impl_from( iface );                                                      \
        return IInspectable_Release( (IInspectable *)(expr) );                                     \
    }                                                                                              \
    static HRESULT WINAPI pfx##_GetIids( iface_type *iface, ULONG *iid_count, IID **iids )         \
    {                                                                                              \
        impl_type *impl = impl_from( iface );                                                      \
        return IInspectable_GetIids( (IInspectable *)(expr), iid_count, iids );                    \
    }                                                                                              \
    static HRESULT WINAPI pfx##_GetRuntimeClassName( iface_type *iface, HSTRING *class_name )      \
    {                                                                                              \
        impl_type *impl = impl_from( iface );                                                      \
        return IInspectable_GetRuntimeClassName( (IInspectable *)(expr), class_name );             \
    }                                                                                              \
    static HRESULT WINAPI pfx##_GetTrustLevel( iface_type *iface, TrustLevel *trust_level )        \
    {                                                                                              \
        impl_type *impl = impl_from( iface );                                                      \
        return IInspectable_GetTrustLevel( (IInspectable *)(expr), trust_level );                  \
    }
#define DEFINE_IINSPECTABLE( pfx, iface_type, impl_type, base_iface )                              \
    DEFINE_IINSPECTABLE_( pfx, iface_type, impl_type, impl_from_##iface_type, iface_type##_iface, &impl->base_iface )

/* a static factory: IActivationFactory plus one statics interface, never freed */
#define DEFINE_STATIC_FACTORY_IINSPECTABLE( pfx, impl_type, class_name )                           \
    static ULONG WINAPI pfx##_AddRef( IActivationFactory *iface ) { return 2; }                    \
    static ULONG WINAPI pfx##_Release( IActivationFactory *iface ) { return 1; }                   \
    static HRESULT WINAPI pfx##_GetIids( IActivationFactory *iface, ULONG *count, IID **iids )     \
    {                                                                                              \
        *count = 0;                                                                                \
        *iids = NULL;                                                                              \
        return S_OK;                                                                               \
    }                                                                                              \
    static HRESULT WINAPI pfx##_GetRuntimeClassName( IActivationFactory *iface, HSTRING *name )    \
    {                                                                                              \
        return create_hstring( class_name, name );                                                 \
    }                                                                                              \
    static HRESULT WINAPI pfx##_GetTrustLevel( IActivationFactory *iface, TrustLevel *level )      \
    {                                                                                              \
        *level = BaseTrust;                                                                        \
        return S_OK;                                                                               \
    }                                                                                              \
    static HRESULT WINAPI pfx##_ActivateInstance( IActivationFactory *iface, IInspectable **out )  \
    {                                                                                              \
        *out = NULL;                                                                               \
        return E_NOTIMPL;                                                                          \
    }

#endif

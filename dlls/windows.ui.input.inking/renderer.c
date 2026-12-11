/*
 * InkD2DRenderer: draws ink strokes into a Direct2D device context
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

/* Wine's strokes come only from an InkStrokeContainer, which has no way to add one yet; a stroke that is given is
 * not drawn */

struct renderer
{
    IInkD2DRenderer IInkD2DRenderer_iface;
    IInkD2DRenderer2 IInkD2DRenderer2_iface;
    LONG ref;
};

static inline struct renderer *impl_from_IInkD2DRenderer( IInkD2DRenderer *iface )
{
    return CONTAINING_RECORD( iface, struct renderer, IInkD2DRenderer_iface );
}

static inline struct renderer *impl_from_IInkD2DRenderer2( IInkD2DRenderer2 *iface )
{
    return CONTAINING_RECORD( iface, struct renderer, IInkD2DRenderer2_iface );
}

static HRESULT draw_strokes( IUnknown *context, IUnknown *strokes )
{
    IIterable_InkStroke *iterable;
    IIterator_InkStroke *iterator;
    boolean has_current = FALSE;
    HRESULT hr;

    if (!context || !strokes) return E_POINTER;
    if (FAILED(hr = IUnknown_QueryInterface( strokes, &IID_IIterable_InkStroke, (void **)&iterable ))) return E_INVALIDARG;
    hr = IIterable_InkStroke_First( iterable, &iterator );
    IIterable_InkStroke_Release( iterable );
    if (FAILED(hr)) return hr;
    hr = IIterator_InkStroke_get_HasCurrent( iterator, &has_current );
    IIterator_InkStroke_Release( iterator );
    if (SUCCEEDED(hr) && has_current) FIXME( "strokes are not drawn.\n" );
    return hr;
}

static HRESULT WINAPI renderer_QueryInterface( IInkD2DRenderer *iface, REFIID iid, void **out )
{
    struct renderer *impl = impl_from_IInkD2DRenderer( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IInkD2DRenderer ))
        *out = &impl->IInkD2DRenderer_iface;
    else if (IsEqualGUID( iid, &IID_IInkD2DRenderer2 ))
        *out = &impl->IInkD2DRenderer2_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IUnknown_AddRef( (IUnknown *)*out );
    return S_OK;
}

static ULONG WINAPI renderer_AddRef( IInkD2DRenderer *iface )
{
    struct renderer *impl = impl_from_IInkD2DRenderer( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI renderer_Release( IInkD2DRenderer *iface )
{
    struct renderer *impl = impl_from_IInkD2DRenderer( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );
    if (!ref) free( impl );
    return ref;
}

static HRESULT WINAPI renderer_Draw( IInkD2DRenderer *iface, IUnknown *context, IUnknown *strokes, BOOL high_contrast )
{
    TRACE( "iface %p, context %p, strokes %p, high_contrast %d.\n", iface, context, strokes, high_contrast );
    return draw_strokes( context, strokes );
}

static const struct IInkD2DRendererVtbl renderer_vtbl =
{
    renderer_QueryInterface,
    renderer_AddRef,
    renderer_Release,
    renderer_Draw,
};

static HRESULT WINAPI renderer2_QueryInterface( IInkD2DRenderer2 *iface, REFIID iid, void **out )
{
    struct renderer *impl = impl_from_IInkD2DRenderer2( iface );
    return IInkD2DRenderer_QueryInterface( &impl->IInkD2DRenderer_iface, iid, out );
}

static ULONG WINAPI renderer2_AddRef( IInkD2DRenderer2 *iface )
{
    struct renderer *impl = impl_from_IInkD2DRenderer2( iface );
    return IInkD2DRenderer_AddRef( &impl->IInkD2DRenderer_iface );
}

static ULONG WINAPI renderer2_Release( IInkD2DRenderer2 *iface )
{
    struct renderer *impl = impl_from_IInkD2DRenderer2( iface );
    return IInkD2DRenderer_Release( &impl->IInkD2DRenderer_iface );
}

static HRESULT WINAPI renderer2_Draw( IInkD2DRenderer2 *iface, IUnknown *context, IUnknown *strokes,
                                      INK_HIGH_CONTRAST_ADJUSTMENT adjustment )
{
    TRACE( "iface %p, context %p, strokes %p, adjustment %d.\n", iface, context, strokes, adjustment );
    return draw_strokes( context, strokes );
}

static const struct IInkD2DRenderer2Vtbl renderer2_vtbl =
{
    renderer2_QueryInterface,
    renderer2_AddRef,
    renderer2_Release,
    renderer2_Draw,
};

static HRESULT WINAPI factory_QueryInterface( IClassFactory *iface, REFIID iid, void **out )
{
    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IClassFactory ))
    {
        *out = iface;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

/* a static object */
static ULONG WINAPI factory_AddRef( IClassFactory *iface ) { return 2; }
static ULONG WINAPI factory_Release( IClassFactory *iface ) { return 1; }

static HRESULT WINAPI factory_CreateInstance( IClassFactory *iface, IUnknown *outer, REFIID iid, void **out )
{
    struct renderer *impl;
    HRESULT hr;

    TRACE( "iface %p, outer %p, iid %s, out %p.\n", iface, outer, debugstr_guid( iid ), out );

    *out = NULL;
    if (outer) return CLASS_E_NOAGGREGATION;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IInkD2DRenderer_iface.lpVtbl = &renderer_vtbl;
    impl->IInkD2DRenderer2_iface.lpVtbl = &renderer2_vtbl;
    impl->ref = 1;
    hr = IInkD2DRenderer_QueryInterface( &impl->IInkD2DRenderer_iface, iid, out );
    IInkD2DRenderer_Release( &impl->IInkD2DRenderer_iface );
    return hr;
}

static HRESULT WINAPI factory_LockServer( IClassFactory *iface, BOOL lock )
{
    TRACE( "iface %p, lock %d.\n", iface, lock );
    return S_OK;
}

static const struct IClassFactoryVtbl factory_vtbl =
{
    factory_QueryInterface,
    factory_AddRef,
    factory_Release,
    factory_CreateInstance,
    factory_LockServer,
};

static IClassFactory renderer_factory = { &factory_vtbl };

HRESULT renderer_get_class_object( REFIID iid, void **out )
{
    return IClassFactory_QueryInterface( &renderer_factory, iid, out );
}

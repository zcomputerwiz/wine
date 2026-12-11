/* WinRT GraphicsCaptureSession Implementation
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

#include "private.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(capture);

struct session
{
    IActivationFactory IActivationFactory_iface;
    IGraphicsCaptureSessionStatics IGraphicsCaptureSessionStatics_iface;
    LONG ref;
};

static inline struct session *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct session, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct session *impl = impl_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IActivationFactory ))
    {
        *out = &impl->IActivationFactory_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    if (IsEqualGUID( iid, &IID_IGraphicsCaptureSessionStatics ))
    {
        *out = &impl->IGraphicsCaptureSessionStatics_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    struct session *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    struct session *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );
    return ref;
}

static HRESULT WINAPI factory_GetIids( IActivationFactory *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    FIXME( "iface %p, instance %p stub!\n", iface, instance );
    return E_NOTIMPL;
}

static const struct IActivationFactoryVtbl factory_vtbl =
{
    factory_QueryInterface,
    factory_AddRef,
    factory_Release,
    /* IInspectable methods */
    factory_GetIids,
    factory_GetRuntimeClassName,
    factory_GetTrustLevel,
    /* IActivationFactory methods */
    factory_ActivateInstance,
};

DEFINE_IINSPECTABLE( session_statics, IGraphicsCaptureSessionStatics, struct session, IActivationFactory_iface )

static HRESULT WINAPI session_statics_IsSupported( IGraphicsCaptureSessionStatics *iface, boolean *result )
{
    TRACE( "iface %p, result %p\n", iface, result );

    *result = capture_source_supported();
    return S_OK;
}

static const struct IGraphicsCaptureSessionStaticsVtbl session_statics_vtbl =
{
    session_statics_QueryInterface,
    session_statics_AddRef,
    session_statics_Release,
    /* IInspectable methods */
    session_statics_GetIids,
    session_statics_GetRuntimeClassName,
    session_statics_GetTrustLevel,
    /* IGraphicsCaptureSessionStatics methods */
    session_statics_IsSupported,
};

static struct session session_statics =
{
    {&factory_vtbl},
    {&session_statics_vtbl},
    0,
};

IActivationFactory *session_factory = &session_statics.IActivationFactory_iface;

/* A capture session (WineExplorer contributors, 2026). Windows (host probes): the cursor is captured and the border
 * required until the program says otherwise; StartCapture may be called again; after Close, StartCapture returns
 * RO_E_CLOSED; a session whose pool was closed still starts. No border is drawn here (IsBorderRequired is kept for
 * the program to read) and the cursor is not drawn into the frames. */

struct capture_session
{
    IGraphicsCaptureSession IGraphicsCaptureSession_iface;
    IGraphicsCaptureSession2 IGraphicsCaptureSession2_iface;
    IGraphicsCaptureSession3 IGraphicsCaptureSession3_iface;
    IClosable IClosable_iface;
    IUnknown *marshal;
    struct weak_reference_source weak_reference_source;   /* holds the strong count */

    SRWLOCK lock;
    struct frame_pool *pool;
    IGraphicsCaptureItem *item;
    boolean cursor;
    boolean border;
    BOOL closed;
    struct capture_source *source;
};

static inline struct capture_session *impl_from_IGraphicsCaptureSession( IGraphicsCaptureSession *iface )
{
    return CONTAINING_RECORD( iface, struct capture_session, IGraphicsCaptureSession_iface );
}

static HRESULT WINAPI capture_session_QueryInterface( IGraphicsCaptureSession *iface, REFIID iid, void **out )
{
    struct capture_session *impl = impl_from_IGraphicsCaptureSession( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IGraphicsCaptureSession ))
        *out = &impl->IGraphicsCaptureSession_iface;
    else if (IsEqualGUID( iid, &IID_IGraphicsCaptureSession2 ))
        *out = &impl->IGraphicsCaptureSession2_iface;
    else if (IsEqualGUID( iid, &IID_IGraphicsCaptureSession3 ))
        *out = &impl->IGraphicsCaptureSession3_iface;
    else if (IsEqualGUID( iid, &IID_IClosable ))
        *out = &impl->IClosable_iface;
    else if (IsEqualGUID( iid, &IID_IWeakReferenceSource ))
        *out = &impl->weak_reference_source.IWeakReferenceSource_iface;
    else if (IsEqualGUID( iid, &IID_IMarshal ))
        return IUnknown_QueryInterface( impl->marshal, iid, out );
    else
    {
        *out = NULL;
        return E_NOINTERFACE;
    }
    IInspectable_AddRef( (IInspectable *)*out );
    return S_OK;
}

static ULONG WINAPI capture_session_AddRef( IGraphicsCaptureSession *iface )
{
    struct capture_session *impl = impl_from_IGraphicsCaptureSession( iface );
    ULONG ref = weak_reference_strong_add_ref( &impl->weak_reference_source );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static void capture_session_close( struct capture_session *impl )
{
    struct capture_source *source;

    AcquireSRWLockExclusive( &impl->lock );
    impl->closed = TRUE;
    source = impl->source;
    impl->source = NULL;
    ReleaseSRWLockExclusive( &impl->lock );

    if (source) capture_source_stop( source );
}

static ULONG WINAPI capture_session_Release( IGraphicsCaptureSession *iface )
{
    struct capture_session *impl = impl_from_IGraphicsCaptureSession( iface );
    ULONG ref = weak_reference_strong_release( &impl->weak_reference_source );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        capture_session_close( impl );
        IGraphicsCaptureItem_Release( impl->item );
        frame_pool_release( impl->pool );
        IUnknown_Release( impl->marshal );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI capture_session_GetIids( IGraphicsCaptureSession *iface, ULONG *count, IID **iids )
{
    IID *list;

    if (!(list = CoTaskMemAlloc( 4 * sizeof(*list) ))) return E_OUTOFMEMORY;
    list[0] = IID_IGraphicsCaptureSession;
    list[1] = IID_IGraphicsCaptureSession2;
    list[2] = IID_IGraphicsCaptureSession3;
    list[3] = IID_IClosable;
    *count = 4;
    *iids = list;
    return S_OK;
}

static HRESULT WINAPI capture_session_GetRuntimeClassName( IGraphicsCaptureSession *iface, HSTRING *name )
{
    return create_hstring( RuntimeClass_Windows_Graphics_Capture_GraphicsCaptureSession, name );
}

static HRESULT WINAPI capture_session_GetTrustLevel( IGraphicsCaptureSession *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI capture_session_StartCapture( IGraphicsCaptureSession *iface )
{
    struct capture_session *impl = impl_from_IGraphicsCaptureSession( iface );
    struct capture_source *source = NULL;
    HRESULT hr = S_OK;

    TRACE( "iface %p.\n", iface );

    AcquireSRWLockExclusive( &impl->lock );
    if (impl->closed) hr = RO_E_CLOSED;
    else if (!impl->source)
    {
        hr = capture_source_start( impl->pool, capture_item_from_iface( impl->item ), impl->cursor, &source );
        if (SUCCEEDED(hr)) impl->source = source;
    }
    ReleaseSRWLockExclusive( &impl->lock );
    return hr;
}

static const struct IGraphicsCaptureSessionVtbl capture_session_vtbl =
{
    capture_session_QueryInterface,
    capture_session_AddRef,
    capture_session_Release,
    /* IInspectable methods */
    capture_session_GetIids,
    capture_session_GetRuntimeClassName,
    capture_session_GetTrustLevel,
    /* IGraphicsCaptureSession methods */
    capture_session_StartCapture,
};

DEFINE_IINSPECTABLE( capture_session2, IGraphicsCaptureSession2, struct capture_session, IGraphicsCaptureSession_iface )

static HRESULT WINAPI capture_session2_get_IsCursorCaptureEnabled( IGraphicsCaptureSession2 *iface, boolean *value )
{
    struct capture_session *impl = impl_from_IGraphicsCaptureSession2( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    *value = impl->cursor;
    return S_OK;
}

static HRESULT WINAPI capture_session2_put_IsCursorCaptureEnabled( IGraphicsCaptureSession2 *iface, boolean value )
{
    struct capture_session *impl = impl_from_IGraphicsCaptureSession2( iface );

    TRACE( "iface %p, value %d.\n", iface, value );

    impl->cursor = !!value;
    return S_OK;
}

static const struct IGraphicsCaptureSession2Vtbl capture_session2_vtbl =
{
    capture_session2_QueryInterface,
    capture_session2_AddRef,
    capture_session2_Release,
    /* IInspectable methods */
    capture_session2_GetIids,
    capture_session2_GetRuntimeClassName,
    capture_session2_GetTrustLevel,
    /* IGraphicsCaptureSession2 methods */
    capture_session2_get_IsCursorCaptureEnabled,
    capture_session2_put_IsCursorCaptureEnabled,
};

DEFINE_IINSPECTABLE( capture_session3, IGraphicsCaptureSession3, struct capture_session, IGraphicsCaptureSession_iface )

static HRESULT WINAPI capture_session3_get_IsBorderRequired( IGraphicsCaptureSession3 *iface, boolean *value )
{
    struct capture_session *impl = impl_from_IGraphicsCaptureSession3( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    *value = impl->border;
    return S_OK;
}

static HRESULT WINAPI capture_session3_put_IsBorderRequired( IGraphicsCaptureSession3 *iface, boolean value )
{
    struct capture_session *impl = impl_from_IGraphicsCaptureSession3( iface );

    TRACE( "iface %p, value %d.\n", iface, value );

    impl->border = !!value;
    return S_OK;
}

static const struct IGraphicsCaptureSession3Vtbl capture_session3_vtbl =
{
    capture_session3_QueryInterface,
    capture_session3_AddRef,
    capture_session3_Release,
    /* IInspectable methods */
    capture_session3_GetIids,
    capture_session3_GetRuntimeClassName,
    capture_session3_GetTrustLevel,
    /* IGraphicsCaptureSession3 methods */
    capture_session3_get_IsBorderRequired,
    capture_session3_put_IsBorderRequired,
};

DEFINE_IINSPECTABLE( capture_session_closable, IClosable, struct capture_session, IGraphicsCaptureSession_iface )

static HRESULT WINAPI capture_session_closable_Close( IClosable *iface )
{
    struct capture_session *impl = impl_from_IClosable( iface );

    TRACE( "iface %p.\n", iface );

    capture_session_close( impl );
    return S_OK;
}

static const struct IClosableVtbl capture_session_closable_vtbl =
{
    capture_session_closable_QueryInterface,
    capture_session_closable_AddRef,
    capture_session_closable_Release,
    /* IInspectable methods */
    capture_session_closable_GetIids,
    capture_session_closable_GetRuntimeClassName,
    capture_session_closable_GetTrustLevel,
    /* IClosable methods */
    capture_session_closable_Close,
};

HRESULT create_capture_session( struct frame_pool *pool, IGraphicsCaptureItem *item, IGraphicsCaptureSession **out )
{
    struct capture_session *impl;
    HRESULT hr;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IGraphicsCaptureSession_iface.lpVtbl = &capture_session_vtbl;
    impl->IGraphicsCaptureSession2_iface.lpVtbl = &capture_session2_vtbl;
    impl->IGraphicsCaptureSession3_iface.lpVtbl = &capture_session3_vtbl;
    impl->IClosable_iface.lpVtbl = &capture_session_closable_vtbl;
    InitializeSRWLock( &impl->lock );
    impl->cursor = TRUE;
    impl->border = TRUE;
    if (FAILED(hr = weak_reference_source_init( &impl->weak_reference_source,
                                                (IUnknown *)&impl->IGraphicsCaptureSession_iface )))
    {
        free( impl );
        return hr;
    }
    if (FAILED(hr = CoCreateFreeThreadedMarshaler( (IUnknown *)&impl->IGraphicsCaptureSession_iface, &impl->marshal )))
    {
        weak_reference_strong_release( &impl->weak_reference_source );
        free( impl );
        return hr;
    }
    impl->pool = pool;
    frame_pool_add_ref( pool );
    IGraphicsCaptureItem_AddRef( (impl->item = item) );

    TRACE( "created session %p for pool %p, item %p.\n", impl, pool, item );
    *out = &impl->IGraphicsCaptureSession_iface;
    return S_OK;
}

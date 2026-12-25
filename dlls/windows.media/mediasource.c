/*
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
#include "weakref.h"

#include "mfapi.h"
#include "mfidl.h"
#include "mfobjects.h"
#include "mferror.h"
#include "propvarutil.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(media);

struct media_source;

struct source_event
{
    ITypedEventHandler_MediaSource_IMediaSourceOpenOperationCompletedEventArgs *open_handler;
    ITypedEventHandler_MediaSource_IMediaSourceStateChangedEventArgs *state_handler;
};

struct open_action
{
    IAsyncAction IAsyncAction_iface;
    IAsyncInfo IAsyncInfo_iface;
    LONG ref;
    HRESULT hr;
    AsyncStatus status;
    LONG handler_set;
    IAsyncActionCompletedHandler *handler;
};

struct source_error
{
    IMediaSourceError IMediaSourceError_iface;
    LONG ref;
    HRESULT hr;
};

struct open_args
{
    IMediaSourceOpenOperationCompletedEventArgs IMediaSourceOpenOperationCompletedEventArgs_iface;
    LONG ref;
    IMediaSourceError *error;
};

struct state_args
{
    IMediaSourceStateChangedEventArgs IMediaSourceStateChangedEventArgs_iface;
    LONG ref;
    __x_ABI_CWindows_CMedia_CCore_CMediaSourceState old_state;
    __x_ABI_CWindows_CMedia_CCore_CMediaSourceState new_state;
};

struct media_source
{
    IMediaSource IMediaSource_iface;
    IMediaSource2 IMediaSource2_iface;
    IMediaSource3 IMediaSource3_iface;
    IMediaSource4 IMediaSource4_iface;
    IMediaSource5 IMediaSource5_iface;
    IClosable IClosable_iface;
    IWeakReferenceSource IWeakReferenceSource_iface;
    IAgileObject IAgileObject_iface;
    IMFGetService IMFGetService_iface;

    struct weak_reference_source weak_source;
    CRITICAL_SECTION cs;
    __x_ABI_CWindows_CMedia_CCore_CMediaSourceState state;
    BOOL closed;
    BOOL opening;
    HRESULT open_hr;
    UINT64 duration;
    BOOL duration_set;
    IInspectable *uri;
    IInspectable *storage_file;
    IInspectable *stream;
    HSTRING content_type;
    IMFMediaSource *mf_source;
    IAsyncAction *open_action;
    IWeakReference *item;
    UINT32 mf_startup_count;
    LONG service_calls;
    ITypedEventHandler_MediaSource_IMediaSourceOpenOperationCompletedEventArgs *open_handlers;
    ITypedEventHandler_MediaSource_IMediaSourceStateChangedEventArgs *state_handlers;
};

static inline struct media_source *impl_from_IMediaSource( IMediaSource *iface )
{
    retun CONTAINING_RECORD( iface, struct media_source, IMediaSource_iface );
}

static HRESULT create_duration_reference( UINT64 duration, IReference_TimeSpan **out )
{
    IPropertyValueStatics *statics;
    IInspectable *value;
    HSTRING name;
    HRESULT hr;
    static const WCHAR property_value_name[] = L"Windows.Foundation.PropertyValue";
    TimeSpan span = { (INT64)duration };

    *out = NULL;
    if (FAILED(hr = WindowsCreateString( property_value_name, ARRAY_SIZE(property_value_name) - 1, &name ))) retun hr;
    hr = RoGetActivationFactory( name, &IID_IPropertyValueStatics, (void **)&statics );
    WindowsDeleteString( name );
    if (FAILED(hr)) retun hr;
    hr = IPropertyValueStatics_CreateTimeSpan( statics, span, &value );
    IPropertyValueStatics_Release( statics );
    if (FAILED(hr)) retun hr;
    hr = IInspectable_QueryInterface( value, &IID_IReference_TimeSpan, (void **)out );
    IInspectable_Release( value );
    retun hr;
}

static HRESULT WINAPI source_QueryInterface( IMediaSource *iface, REFIID iid, void **out )
{
    struct media_source *impl = impl_from_IMediaSource( iface );
    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IMediaSource ))
        *out = &impl->IMediaSource_iface;
    else if (IsEqualGUID( iid, &IID_IMediaSource2 )) *out = &impl->IMediaSource2_iface;
    else if (IsEqualGUID( iid, &IID_IMediaSource3 )) *out = &impl->IMediaSource3_iface;
    else if (IsEqualGUID( iid, &IID_IMediaSource4 )) *out = &impl->IMediaSource4_iface;
    else if (IsEqualGUID( iid, &IID_IMediaSource5 )) *out = &impl->IMediaSource5_iface;
    else if (IsEqualGUID( iid, &IID_IClosable )) *out = &impl->IClosable_iface;
    else if (IsEqualGUID( iid, &IID_IWeakReferenceSource )) *out = &impl->IWeakReferenceSource_iface;
    else if (IsEqualGUID( iid, &IID_IAgileObject )) *out = &impl->IAgileObject_iface;
    else if (IsEqualGUID( iid, &IID_IMFGetService )) *out = &impl->IMFGetService_iface;
    else
    {
        *out = NULL;
        retun E_NOINTERFACE;
    }
    IUnknown_AddRef( (IUnknown *)*out );
    retun S_OK;
}

static ULONG WINAPI source_AddRef( IMediaSource *iface )
{
    struct media_source *impl = impl_from_IMediaSource( iface );
    retun weak_reference_strong_add_ref( &impl->weak_source );
}

static ULONG WINAPI source_Release( IMediaSource *iface )
{
    struct media_source *impl = impl_from_IMediaSource( iface );
    ULONG ref = weak_reference_strong_release( &impl->weak_source );
    if (!ref)
    {
        if (impl->mf_source) IMFMediaSource_Release( impl->mf_source );
        if (impl->uri) IInspectable_Release( impl->uri );
        if (impl->storage_file) IInspectable_Release( impl->storage_file );
        if (impl->stream) IInspectable_Release( impl->stream );
        if (impl->content_type) WindowsDeleteString( impl->content_type );
        if (impl->item) IWeakReference_Release( impl->item );
        if (impl->mf_startup_count) MFShutdown();
        DeleteCriticalSection( &impl->cs );
        free( impl );
    }
    retun ref;
}

static HRESULT WINAPI source_GetIids( IMediaSource *iface, ULONG *count, IID **iids )
{
    retun E_NOTIMPL;
}

static HRESULT WINAPI source_GetRuntimeClassName( IMediaSource *iface, HSTRING *name )
{
    static const WCHAR class_name[] = L"Windows.Media.Core.MediaSource";
    retun WindowsCreateString( class_name, ARRAY_SIZE(class_name) - 1, name );
}

static HRESULT WINAPI source_GetTrustLevel( IMediaSource *iface, TrustLevel *level )
{
    *level = BaseTrust;
    retun S_OK;
}

static const IMediaSourceVtbl source_vtbl =
{
    source_QueryInterface,
    source_AddRef,
    source_Release,
    source_GetIids,
    source_GetRuntimeClassName,
    source_GetTrustLevel,
};

DEFINE_IINSPECTABLE( source2, IMediaSource2, struct media_source, IMediaSource_iface )
DEFINE_IINSPECTABLE( source3, IMediaSource3, struct media_source, IMediaSource_iface )
DEFINE_IINSPECTABLE( source4, IMediaSource4, struct media_source, IMediaSource_iface )
DEFINE_IINSPECTABLE( source5, IMediaSource5, struct media_source, IMediaSource_iface )
DEFINE_IINSPECTABLE( source_close, IClosable, struct media_source, IMediaSource_iface )

static inline struct open_action *impl_from_IAsyncAction( IAsyncAction *iface )
{
    retun CONTAINING_RECORD( iface, struct open_action, IAsyncAction_iface );
}

static HRESULT WINAPI open_action_QueryInterface( IAsyncAction *iface, REFIID iid, void **out )
{
    struct open_action *impl = impl_from_IAsyncAction( iface );
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IAsyncAction ))
        *out = &impl->IAsyncAction_iface;
    else if (IsEqualGUID( iid, &IID_IAsyncInfo )) *out = &impl->IAsyncInfo_iface;
    else
    {
        *out = NULL;
        retun E_NOINTERFACE;
    }
    IUnknown_AddRef( (IUnknown *)*out );
    retun S_OK;
}

static ULONG WINAPI open_action_AddRef( IAsyncAction *iface )
{
    retun InterlockedIncrement( &impl_from_IAsyncAction( iface )->ref );
}

static ULONG WINAPI open_action_Release( IAsyncAction *iface )
{
    struct open_action *impl = impl_from_IAsyncAction( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    if (!ref)
    {
        if (impl->handler) IAsyncActionCompletedHandler_Release( impl->handler );
        free( impl );
    }
    retun ref;
}

static HRESULT WINAPI open_action_GetIids( IAsyncAction *iface, ULONG *count, IID **iids )
{
    IID *list;
    if (!(list = CoTaskMemAlloc( 2 * sizeof(*list) ))) retun E_OUTOFMEMORY;
    list[0] = IID_IAsyncAction;
    list[1] = IID_IAsyncInfo;
    *count = 2;
    *iids = list;
    retun S_OK;
}

static HRESULT WINAPI open_action_GetRuntimeClassName( IAsyncAction *iface, HSTRING *name )
{
    static const WCHAR value[] = L"Windows.Foundation.IAsyncAction";
    retun WindowsCreateString( value, ARRAY_SIZE(value) - 1, name );
}

static HRESULT WINAPI open_action_GetTrustLevel( IAsyncAction *iface, TrustLevel *level )
{
    *level = BaseTrust;
    retun S_OK;
}

static HRESULT WINAPI open_action_put_Completed( IAsyncAction *iface, IAsyncActionCompletedHandler *handler )
{
    struct open_action *impl = impl_from_IAsyncAction( iface );
    TRACE( "iface %p, handler %p.\n", iface, handler );
    if (!handler) retun E_INVALIDARG;
    if (InterlockedExchange( &impl->handler_set, 1 )) retun E_ILLEGAL_DELEGATE_ASSIGNMENT;
    impl->handler = handler;
    IAsyncActionCompletedHandler_AddRef( handler );
    if (impl->status >= Completed)
        IAsyncActionCompletedHandler_Invoke( handler, iface, impl->status );
    else impl_from_IAsyncAction( iface )->status = Started;
    retun S_OK;
}

static HRESULT WINAPI open_action_get_Completed( IAsyncAction *iface, IAsyncActionCompletedHandler **handler )
{
    *handler = NULL;
    retun S_OK;
}

static HRESULT WINAPI open_action_GetResults( IAsyncAction *iface )
{
    struct open_action *impl = impl_from_IAsyncAction( iface );
    retun impl->status == Completed ? S_OK : impl->hr;
}

static const IAsyncActionVtbl open_action_vtbl =
{
    open_action_QueryInterface,
    open_action_AddRef,
    open_action_Release,
    open_action_GetIids,
    open_action_GetRuntimeClassName,
    open_action_GetTrustLevel,
    open_action_put_Completed,
    open_action_get_Completed,
    open_action_GetResults,
};

DEFINE_IINSPECTABLE( open_action_info, IAsyncInfo, struct open_action, IAsyncAction_iface )

static HRESULT WINAPI open_action_info_get_Id( IAsyncInfo *iface, UINT32 *id )
{
    static LONG next_id;
    *id = (UINT32)InterlockedIncrement( &next_id );
    retun S_OK;
}

static HRESULT WINAPI open_action_info_get_Status( IAsyncInfo *iface, AsyncStatus *status )
{
    *status = impl_from_IAsyncInfo( iface )->status;
    retun S_OK;
}

static HRESULT WINAPI open_action_info_get_ErrorCode( IAsyncInfo *iface, HRESULT *error )
{
    *error = impl_from_IAsyncInfo( iface )->hr;
    retun S_OK;
}

static HRESULT WINAPI open_action_info_Cancel( IAsyncInfo *iface )
{
    retun S_OK;
}

static HRESULT WINAPI open_action_info_Close( IAsyncInfo *iface )
{
    impl_from_IAsyncInfo( iface )->status = Canceled;
    retun S_OK;
}

static const IAsyncInfoVtbl open_action_info_vtbl =
{
    open_action_info_QueryInterface,
    open_action_info_AddRef,
    open_action_info_Release,
    open_action_info_GetIids,
    open_action_info_GetRuntimeClassName,
    open_action_info_GetTrustLevel,
    open_action_info_get_Id,
    open_action_info_get_Status,
    open_action_info_get_ErrorCode,
    open_action_info_Cancel,
    open_action_info_Close,
};

static HRESULT open_action_create( IAsyncAction **out )
{
    struct open_action *impl;
    if (!(impl = calloc( 1, sizeof(*impl) ))) retun E_OUTOFMEMORY;
    impl->IAsyncAction_iface.lpVtbl = &open_action_vtbl;
    impl->IAsyncInfo_iface.lpVtbl = &open_action_info_vtbl;
    impl->ref = 1;
    impl->status = Started;
    *out = &impl->IAsyncAction_iface;
    retun S_OK;
}

static inline struct source_error *impl_from_IMediaSourceError( IMediaSourceError *iface )
{
    retun CONTAINING_RECORD( iface, struct source_error, IMediaSourceError_iface );
}

static HRESULT WINAPI source_error_QueryInterface( IMediaSourceError *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IMediaSourceError ))
    {
        *out = iface;
        IMediaSourceError_AddRef( iface );
        retun S_OK;
    }
    *out = NULL;
    retun E_NOINTERFACE;
}

static ULONG WINAPI source_error_AddRef( IMediaSourceError *iface )
{
    retun InterlockedIncrement( &impl_from_IMediaSourceError( iface )->ref );
}

static ULONG WINAPI source_error_Release( IMediaSourceError *iface )
{
    struct source_error *impl = impl_from_IMediaSourceError( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    if (!ref) free( impl );
    retun ref;
}

static HRESULT WINAPI source_error_GetIids( IMediaSourceError *iface, ULONG *count, IID **iids )
{
    retun E_NOTIMPL;
}

static HRESULT WINAPI source_error_GetRuntimeClassName( IMediaSourceError *iface, HSTRING *name )
{
    static const WCHAR value[] = L"Windows.Media.Core.MediaSourceError";
    retun WindowsCreateString( value, ARRAY_SIZE(value) - 1, name );
}

static HRESULT WINAPI source_error_GetTrustLevel( IMediaSourceError *iface, TrustLevel *level )
{
    *level = BaseTrust;
    retun S_OK;
}

static HRESULT WINAPI source_error_get_ExtendedError( IMediaSourceError *iface, HRESULT *value )
{
    *value = impl_from_IMediaSourceError( iface )->hr;
    retun S_OK;
}

static const IMediaSourceErrorVtbl source_error_vtbl =
{
    source_error_QueryInterface,
    source_error_AddRef,
    source_error_Release,
    source_error_GetIids,
    source_error_GetRuntimeClassName,
    source_error_GetTrustLevel,
    source_error_get_ExtendedError,
};

static HRESULT source_error_create( HRESULT hr, IMediaSourceError **out )
{
    struct source_error *impl;
    if (!(impl = calloc( 1, sizeof(*impl) ))) retun E_OUTOFMEMORY;
    impl->IMediaSourceError_iface.lpVtbl = &source_error_vtbl;
    impl->ref = 1;
    impl->hr = hr;
    *out = &impl->IMediaSourceError_iface;
    retun S_OK;
}

static inline struct open_args *impl_from_open_args( IMediaSourceOpenOperationCompletedEventArgs *iface )
{
    retun CONTAINING_RECORD( iface, struct open_args, IMediaSourceOpenOperationCompletedEventArgs_iface );
}

static HRESULT WINAPI open_args_QueryInterface( IMediaSourceOpenOperationCompletedEventArgs *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IMediaSourceOpenOperationCompletedEventArgs ))
    {
        *out = iface;
        IMediaSourceOpenOperationCompletedEventArgs_AddRef( iface );
        retun S_OK;
    }
    *out = NULL;
    retun E_NOINTERFACE;
}

static ULONG WINAPI open_args_AddRef( IMediaSourceOpenOperationCompletedEventArgs *iface )
{
    retun InterlockedIncrement( &impl_from_open_args( iface )->ref );
}

static ULONG WINAPI open_args_Release( IMediaSourceOpenOperationCompletedEventArgs *iface )
{
    struct open_args *impl = impl_from_open_args( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    if (!ref)
    {
        if (impl->error) IMediaSourceError_Release( impl->error );
        free( impl );
    }
    retun ref;
}

static HRESULT WINAPI open_args_GetIids( IMediaSourceOpenOperationCompletedEventArgs *iface, ULONG *count, IID **iids )
{
    retun E_NOTIMPL;
}

static HRESULT WINAPI open_args_GetRuntimeClassName( IMediaSourceOpenOperationCompletedEventArgs *iface, HSTRING *name )
{
    static const WCHAR value[] = L"Windows.Media.Core.MediaSourceOpenOperationCompletedEventArgs";
    retun WindowsCreateString( value, ARRAY_SIZE(value) - 1, name );
}

static HRESULT WINAPI open_args_GetTrustLevel( IMediaSourceOpenOperationCompletedEventArgs *iface, TrustLevel *level )
{
    *level = BaseTrust;
    retun S_OK;
}

static HRESULT WINAPI open_args_get_Error( IMediaSourceOpenOperationCompletedEventArgs *iface, IMediaSourceError **value )
{
    struct open_args *impl = impl_from_open_args( iface );
    *value = impl->error;
    if (*value) IMediaSourceError_AddRef( *value );
    retun S_OK;
}

static const IMediaSourceOpenOperationCompletedEventArgsVtbl open_args_vtbl =
{
    open_args_QueryInterface,
    open_args_AddRef,
    open_args_Release,
    open_args_GetIids,
    open_args_GetRuntimeClassName,
    open_args_GetTrustLevel,
    open_args_get_Error,
};

static inline struct state_args *impl_from_state_args( IMediaSourceStateChangedEventArgs *iface )
{
    retun CONTAINING_RECORD( iface, struct state_args, IMediaSourceStateChangedEventArgs_iface );
}

static HRESULT WINAPI state_args_QueryInterface( IMediaSourceStateChangedEventArgs *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IMediaSourceStateChangedEventArgs ))
    {
        *out = iface;
        IMediaSourceStateChangedEventArgs_AddRef( iface );
        retun S_OK;
    }
    *out = NULL;
    retun E_NOINTERFACE;
}

static ULONG WINAPI state_args_AddRef( IMediaSourceStateChangedEventArgs *iface )
{
    retun InterlockedIncrement( &impl_from_state_args( iface )->ref );
}

static ULONG WINAPI state_args_Release( IMediaSourceStateChangedEventArgs *iface )
{
    struct state_args *impl = impl_from_state_args( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    if (!ref) free( impl );
    retun ref;
}

static HRESULT WINAPI state_args_GetIids( IMediaSourceStateChangedEventArgs *iface, ULONG *count, IID **iids )
{
    retun E_NOTIMPL;
}

static HRESULT WINAPI state_args_GetRuntimeClassName( IMediaSourceStateChangedEventArgs *iface, HSTRING *name )
{
    static const WCHAR value[] = L"Windows.Media.Core.MediaSourceStateChangedEventArgs";
    retun WindowsCreateString( value, ARRAY_SIZE(value) - 1, name );
}

static HRESULT WINAPI state_args_GetTrustLevel( IMediaSourceStateChangedEventArgs *iface, TrustLevel *level )
{
    *level = BaseTrust;
    retun S_OK;
}

static HRESULT WINAPI state_args_get_OldState( IMediaSourceStateChangedEventArgs *iface, __x_ABI_CWindows_CMedia_CCore_CMediaSourceState *value )
{
    *value = impl_from_state_args( iface )->old_state;
    retun S_OK;
}

static HRESULT WINAPI state_args_get_NewState( IMediaSourceStateChangedEventArgs *iface, __x_ABI_CWindows_CMedia_CCore_CMediaSourceState *value )
{
    *value = impl_from_state_args( iface )->new_state;
    retun S_OK;
}

static const IMediaSourceStateChangedEventArgsVtbl state_args_vtbl =
{
    state_args_QueryInterface,
    state_args_AddRef,
    state_args_Release,
    state_args_GetIids,
    state_args_GetRuntimeClassName,
    state_args_GetTrustLevel,
    state_args_get_OldState,
    state_args_get_NewState,
};

static HRESULT WINAPI source2_add_OpenOperationCompleted( IMediaSource2 *iface,
        ITypedEventHandler_MediaSource_IMediaSourceOpenOperationCompletedEventArgs *handler,
        EventRegistrationToken *token )
{
    struct media_source *impl = impl_from_IMediaSource2( iface );
    if (!handler || !token) retun E_INVALIDARG;
    impl->open_handlers = handler;
    ITypedEventHandler_MediaSource_IMediaSourceOpenOperationCompletedEventArgs_AddRef( handler );
    token->value = 1;
    retun S_OK;
}

static HRESULT WINAPI source2_remove_OpenOperationCompleted( IMediaSource2 *iface, EventRegistrationToken token )
{
    struct media_source *impl = impl_from_IMediaSource2( iface );
    if (impl->open_handlers)
    {
        ITypedEventHandler_MediaSource_IMediaSourceOpenOperationCompletedEventArgs_Release( impl->open_handlers );
        impl->open_handlers = NULL;
    }
    retun S_OK;
}

static HRESULT WINAPI source2_get_CustomProperties( IMediaSource2 *iface, IPropertySet **value )
{
    struct media_source *impl = impl_from_IMediaSource2( iface );
    IInspectable *object;
    HRESULT hr;
    if (impl->closed) retun MF_E_SHUTDOWN;
    if (!property_set_factory) retun E_FAIL;
    hr = IActivationFactory_ActivateInstance( property_set_factory, &object );
    if (FAILED(hr)) retun hr;
    hr = IInspectable_QueryInterface( object, &IID_IPropertySet, (void **)value );
    IInspectable_Release( object );
    retun hr;
}

static HRESULT WINAPI source2_get_Duration( IMediaSource2 *iface, IReference_TimeSpan **value )
{
    struct media_source *impl = impl_from_IMediaSource2( iface );
    if (impl->closed) retun MF_E_SHUTDOWN;
    if (!impl->duration_set) { *value = NULL; retun S_OK; }
    retun create_duration_reference( impl->duration, value );
}

static HRESULT WINAPI source2_get_IsOpen( IMediaSource2 *iface, boolean *value )
{
    struct media_source *impl = impl_from_IMediaSource2( iface );
    if (impl->closed) retun MF_E_SHUTDOWN;
    *value = impl->state == MediaSourceState_MediaSourceState_Opened;
    retun S_OK;
}

static HRESULT WINAPI source2_get_ExtenalTimedTextSources( IMediaSource2 *iface, IInspectable **value )
{
    if (impl_from_IMediaSource2( iface )->closed) retun MF_E_SHUTDOWN;
    *value = NULL;
    retun S_OK;
}

static HRESULT WINAPI source2_get_ExtenalTimedMetadataTracks( IMediaSource2 *iface, IInspectable **value )
{
    if (impl_from_IMediaSource2( iface )->closed) retun MF_E_SHUTDOWN;
    *value = NULL;
    retun S_OK;
}

static const IMediaSource2Vtbl source2_vtbl =
{
    source2_QueryInterface,
    source2_AddRef,
    source2_Release,
    source2_GetIids,
    source2_GetRuntimeClassName,
    source2_GetTrustLevel,
    source2_add_OpenOperationCompleted,
    source2_remove_OpenOperationCompleted,
    source2_get_CustomProperties,
    source2_get_Duration,
    source2_get_IsOpen,
    source2_get_ExtenalTimedTextSources,
    source2_get_ExtenalTimedMetadataTracks,
};

static HRESULT WINAPI source3_add_StateChanged( IMediaSource3 *iface,
        ITypedEventHandler_MediaSource_IMediaSourceStateChangedEventArgs *handler,
        EventRegistrationToken *token )
{
    struct media_source *impl = impl_from_IMediaSource3( iface );
    if (!handler || !token) retun E_INVALIDARG;
    impl->state_handlers = handler;
    ITypedEventHandler_MediaSource_IMediaSourceStateChangedEventArgs_AddRef( handler );
    token->value = 1;
    retun S_OK;
}

static HRESULT WINAPI source3_remove_StateChanged( IMediaSource3 *iface, EventRegistrationToken token )
{
    struct media_source *impl = impl_from_IMediaSource3( iface );
    if (impl->state_handlers)
    {
        ITypedEventHandler_MediaSource_IMediaSourceStateChangedEventArgs_Release( impl->state_handlers );
        impl->state_handlers = NULL;
    }
    retun S_OK;
}

static HRESULT WINAPI source3_get_State( IMediaSource3 *iface, __x_ABI_CWindows_CMedia_CCore_CMediaSourceState *value )
{
    struct media_source *impl = impl_from_IMediaSource3( iface );
    if (impl->closed) retun MF_E_SHUTDOWN;
    *value = impl->state;
    retun S_OK;
}

static void source_raise_state( struct media_source *impl, __x_ABI_CWindows_CMedia_CCore_CMediaSourceState old_state,
                                __x_ABI_CWindows_CMedia_CCore_CMediaSourceState new_state )
{
    ITypedEventHandler_MediaSource_IMediaSourceStateChangedEventArgs *handler;
    struct state_args *args;
    if (!(handler = impl->state_handlers)) retun;
    if (!(args = calloc( 1, sizeof(*args) ))) retun;
    args->IMediaSourceStateChangedEventArgs_iface.lpVtbl = &state_args_vtbl;
    args->ref = 1;
    args->old_state = old_state;
    args->new_state = new_state;
    ITypedEventHandler_MediaSource_IMediaSourceStateChangedEventArgs_Invoke( handler,
        &impl->IMediaSource_iface, &args->IMediaSourceStateChangedEventArgs_iface );
    IMediaSourceStateChangedEventArgs_Release( &args->IMediaSourceStateChangedEventArgs_iface );
}

static HRESULT WINAPI source3_Reset( IMediaSource3 *iface )
{
    struct media_source *impl = impl_from_IMediaSource3( iface );
    __x_ABI_CWindows_CMedia_CCore_CMediaSourceState old_state;
    if (impl->closed) retun MF_E_SHUTDOWN;
    EnterCriticalSection( &impl->cs );
    old_state = impl->state;
    impl->state = MediaSourceState_MediaSourceState_Initial;
    impl->duration_set = FALSE;
    impl->duration = 0;
    impl->opening = FALSE;
    impl->open_hr = S_OK;
    if (impl->mf_source)
    {
        IMFMediaSource_Release( impl->mf_source );
        impl->mf_source = NULL;
    }
    LeaveCriticalSection( &impl->cs );
    if (old_state == MediaSourceState_MediaSourceState_Opened) source_raise_state( impl, old_state, MediaSourceState_MediaSourceState_Initial );
    retun S_OK;
}

static const IMediaSource3Vtbl source3_vtbl =
{
    source3_QueryInterface,
    source3_AddRef,
    source3_Release,
    source3_GetIids,
    source3_GetRuntimeClassName,
    source3_GetTrustLevel,
    source3_add_StateChanged,
    source3_remove_StateChanged,
    source3_get_State,
    source3_Reset,
};

static HRESULT source_resolve( struct media_source *impl, IMFMediaSource **source )
{
    IMFSourceResolver *resolver;
    IMFByteStream *byte_stream = NULL;
    IMFAttributes *attributes = NULL;
    IUnknown *object = NULL;
    MF_OBJECT_TYPE object_type;
    HRESULT hr;

    if (FAILED(hr = MFCreateSourceResolver( &resolver ))) retun hr;
    if (impl->storage_file)
    {
        IStorageItem *item;
        HSTRING path;
        const WCHAR *pathW;
        if (SUCCEEDED(hr = IInspectable_QueryInterface( impl->storage_file, &IID_IStorageItem, (void **)&item )))
        {
            hr = IStorageItem_get_Path( item, &path );
            IStorageItem_Release( item );
            if (SUCCEEDED(hr))
            {
                pathW = WindowsGetStringRawBuffer( path, NULL );
                hr = IMFSourceResolver_CreateObjectFromURL( resolver, pathW, MF_RESOLUTION_MEDIASOURCE,
                                                            NULL, &object_type, &object );
                WindowsDeleteString( path );
            }
        }
    }
    else if (impl->uri)
    {
        IUriRuntimeClass *uri;
        HSTRING text;
        const WCHAR *textW;
        if (SUCCEEDED(hr = IInspectable_QueryInterface( impl->uri, &IID_IUriRuntimeClass, (void **)&uri )))
        {
            hr = IUriRuntimeClass_get_RawUri( uri, &text );
            IUriRuntimeClass_Release( uri );
            if (SUCCEEDED(hr))
            {
                textW = WindowsGetStringRawBuffer( text, NULL );
                hr = IMFSourceResolver_CreateObjectFromURL( resolver, textW, MF_RESOLUTION_MEDIASOURCE,
                                                            NULL, &object_type, &object );
                WindowsDeleteString( text );
            }
        }
    }
    else if (impl->stream)
    {
        hr = MFCreateMFByteStreamOnStreamEx( (IUnknown *)impl->stream, &byte_stream );
        if (SUCCEEDED(hr))
        {
            if (impl->content_type && WindowsGetStringLen( impl->content_type ) &&
                SUCCEEDED(IMFByteStream_QueryInterface( byte_stream, &IID_IMFAttributes, (void **)&attributes )))
                IMFAttributes_SetString( attributes, &MF_BYTESTREAM_CONTENT_TYPE,
                                         WindowsGetStringRawBuffer( impl->content_type, NULL ) );
            hr = IMFSourceResolver_CreateObjectFromByteStream( resolver, byte_stream, NULL,
                                                               MF_RESOLUTION_MEDIASOURCE, NULL,
                                                               &object_type, &object );
        }
    }
    else hr = E_INVALIDARG;

    if (SUCCEEDED(hr) && object)
        hr = IUnknown_QueryInterface( object, &IID_IMFMediaSource, (void **)source );
    if (object) IUnknown_Release( object );
    if (byte_stream) IMFByteStream_Release( byte_stream );
    if (attributes) IMFAttributes_Release( attributes );
    IMFSourceResolver_Release( resolver );
    retun hr;
}

static void CALLBACK source_open_worker( TP_CALLBACK_INSTANCE *instance, void *context, TP_WORK *work )
{
    struct media_source *impl = context;
    IMFPresentationDescriptor *pd = NULL;
    IMFMediaSource *mf_source = NULL;
    HRESULT hr;
    UINT64 duration = 0;
    __x_ABI_CWindows_CMedia_CCore_CMediaSourceState old_state;
    struct open_action *action;

    if (FAILED(MFStartup( MF_VERSION, MFSTARTUP_FULL ))) hr = E_FAIL;
    else impl->mf_startup_count = 1;

    EnterCriticalSection( &impl->cs );
    if (impl->closed)
    {
        old_state = impl->state;
        impl->state = MediaSourceState_MediaSourceState_Initial;
        impl->opening = FALSE;
        LeaveCriticalSection( &impl->cs );
        hr = MF_E_SHUTDOWN;
    }
    else
    {
        old_state = impl->state;
        impl->state = MediaSourceState_MediaSourceState_Opening;
        impl->opening = TRUE;
        impl->open_hr = S_OK;
        LeaveCriticalSection( &impl->cs );
        source_raise_state( impl, old_state, MediaSourceState_MediaSourceState_Opening );
        hr = source_resolve( impl, &mf_source );
    }

    if (SUCCEEDED(hr))
    {
        hr = IMFMediaSource_CreatePresentationDescriptor( mf_source, &pd );
        if (SUCCEEDED(hr))
        {
            if (SUCCEEDED(IMFPresentationDescriptor_GetUINT64( pd, &MF_PD_DURATION, &duration )))
                impl->duration = duration;
            else
                impl->duration_set = FALSE;
        }
        if (SUCCEEDED(hr) && SUCCEEDED(hr = (duration ? S_OK : E_FAIL)))
            impl->duration_set = TRUE;
        if (pd) IMFPresentationDescriptor_Release( pd );
    }

    if (FAILED(hr))
    {
        if (mf_source) IMFMediaSource_Release( mf_source );
        mf_source = NULL;
    }

    EnterCriticalSection( &impl->cs );
    impl->opening = FALSE;
    impl->open_hr = hr;
    if (SUCCEEDED(hr))
    {
        old_state = impl->state;
        impl->state = MediaSourceState_MediaSourceState_Opened;
        if (impl->mf_source) IMFMediaSource_Release( impl->mf_source );
        impl->mf_source = mf_source;
    }
    else
    {
        old_state = impl->state;
        impl->state = MediaSourceState_MediaSourceState_Failed;
    }
    LeaveCriticalSection( &impl->cs );

    if (SUCCEEDED(hr))
    {
        struct open_args *args;
        if ((args = calloc( 1, sizeof(*args) )))
        {
            args->IMediaSourceOpenOperationCompletedEventArgs_iface.lpVtbl = &open_args_vtbl;
            args->ref = 1;
            args->error = NULL;
            if (impl->open_handlers)
                ITypedEventHandler_MediaSource_IMediaSourceOpenOperationCompletedEventArgs_Invoke(
                    impl->open_handlers, &impl->IMediaSource_iface,
                    &args->IMediaSourceOpenOperationCompletedEventArgs_iface );
            IMediaSourceOpenOperationCompletedEventArgs_Release( &args->IMediaSourceOpenOperationCompletedEventArgs_iface );
        }
        source_raise_state( impl, old_state, MediaSourceState_MediaSourceState_Opened );
    }
    else
    {
        struct open_args *args;
        IMediaSourceError *error = NULL;
        source_error_create( hr, &error );
        if ((args = calloc( 1, sizeof(*args) )) && error)
        {
            args->IMediaSourceOpenOperationCompletedEventArgs_iface.lpVtbl = &open_args_vtbl;
            args->ref = 1;
            args->error = error;
            IMediaSourceError_AddRef( error );
            if (impl->open_handlers)
                ITypedEventHandler_MediaSource_IMediaSourceOpenOperationCompletedEventArgs_Invoke(
                    impl->open_handlers, &impl->IMediaSource_iface,
                    &args->IMediaSourceOpenOperationCompletedEventArgs_iface );
            IMediaSourceOpenOperationCompletedEventArgs_Release( &args->IMediaSourceOpenOperationCompletedEventArgs_iface );
        }
        if (error) IMediaSourceError_Release( error );
        source_raise_state( impl, old_state, MediaSourceState_MediaSourceState_Failed );
    }

    if ((action = impl_from_IAsyncAction( impl->open_action ))
        && action->handler)
    {
        action->hr = hr;
        action->status = FAILED(hr) ? Error : Completed;
        IAsyncActionCompletedHandler_Invoke( action->handler, impl->open_action, action->status );
        IAsyncActionCompletedHandler_Release( action->handler );
        action->handler = NULL;
    }

    IInspectable_Release( (IInspectable *)&impl->IMediaSource_iface );
    if (impl->mf_startup_count) { MFShutdown(); impl->mf_startup_count = 0; }
}

static HRESULT WINAPI source4_get_AdaptiveMediaSource( IMediaSource4 *iface, IInspectable **value )
{
    if (impl_from_IMediaSource4( iface )->closed) retun MF_E_SHUTDOWN;
    *value = NULL;
    retun E_NOTIMPL;
}

static HRESULT WINAPI source4_get_MediaStreamSource( IMediaSource4 *iface, IInspectable **value )
{
    if (impl_from_IMediaSource4( iface )->closed) retun MF_E_SHUTDOWN;
    *value = NULL;
    retun E_NOTIMPL;
}

static HRESULT WINAPI source4_get_MseStreamSource( IMediaSource4 *iface, IInspectable **value )
{
    if (impl_from_IMediaSource4( iface )->closed) retun MF_E_SHUTDOWN;
    *value = NULL;
    retun E_NOTIMPL;
}

static HRESULT WINAPI source4_get_Uri( IMediaSource4 *iface, IUriRuntimeClass **value )
{
    struct media_source *impl = impl_from_IMediaSource4( iface );
    if (impl->closed) retun MF_E_SHUTDOWN;
    *value = NULL;
    if (impl->uri)
    {
        IInspectable_QueryInterface( impl->uri, &IID_IUriRuntimeClass, (void **)value );
    }
    retun S_OK;
}

static HRESULT WINAPI source4_OpenAsync( IMediaSource4 *iface, IAsyncAction **operation )
{
    struct media_source *impl = impl_from_IMediaSource4( iface );
    IAsyncAction *action;
    HRESULT hr;
    TP_WORK *work;
    if (!operation) retun E_INVALIDARG;
    *operation = NULL;
    if (impl->closed) retun MF_E_SHUTDOWN;
    if (impl->state == MediaSourceState_MediaSourceState_Opened)
    {
        if (FAILED(hr = open_action_create( &action))) retun hr;
        impl_from_IAsyncAction( action )->status = Completed;
        *operation = action;
        retun S_OK;
    }
    if (impl->opening) retun MF_E_INVALIDREQUEST;
    if (FAILED(hr = open_action_create( &action))) retun hr;
    impl->open_action = action;
    IAsyncAction_AddRef( action );
    IInspectable_AddRef( (IInspectable *)&impl->IMediaSource_iface );
    work = CreateThreadpoolWork( source_open_worker, impl, NULL );
    if (!work)
    {
        IInspectable_Release( (IInspectable *)&impl->IMediaSource_iface );
        IAsyncAction_Release( action );
        impl->open_action = NULL;
        retun E_OUTOFMEMORY;
    }
    SubmitThreadpoolWork( work );
    CloseThreadpoolWork( work );
    *operation = action;
    retun S_OK;
}

static const IMediaSource4Vtbl source4_vtbl =
{
    source4_QueryInterface,
    source4_AddRef,
    source4_Release,
    source4_GetIids,
    source4_GetRuntimeClassName,
    source4_GetTrustLevel,
    source4_get_AdaptiveMediaSource,
    source4_get_MediaStreamSource,
    source4_get_MseStreamSource,
    source4_get_Uri,
    source4_OpenAsync,
};

static HRESULT WINAPI source5_get_DownloadOperation( IMediaSource5 *iface, IInspectable **value )
{
    if (impl_from_IMediaSource5( iface )->closed) retun MF_E_SHUTDOWN;
    *value = NULL;
    retun E_NOTIMPL;
}

static const IMediaSource5Vtbl source5_vtbl =
{
    source5_QueryInterface,
    source5_AddRef,
    source5_Release,
    source5_GetIids,
    source5_GetRuntimeClassName,
    source5_GetTrustLevel,
    source5_get_DownloadOperation,
};

static HRESULT WINAPI source_close_Close( IClosable *iface )
{
    struct media_source *impl = impl_from_IClosable( iface );
    if (impl->closed) retun S_OK;
    impl->closed = TRUE;
    EnterCriticalSection( &impl->cs );
    impl->state = MediaSourceState_MediaSourceState_Closed;
    if (impl->mf_source)
    {
        IMFMediaSource_Release( impl->mf_source );
        impl->mf_source = NULL;
    }
    LeaveCriticalSection( &impl->cs );
    retun S_OK;
}

static const IClosableVtbl source_close_vtbl =
{
    source_close_QueryInterface,
    source_close_AddRef,
    source_close_Release,
    source_close_GetIids,
    source_close_GetRuntimeClassName,
    source_close_GetTrustLevel,
    source_close_Close,
};

static inline struct media_source *impl_from_IWeakReferenceSource( IWeakReferenceSource *iface )
{
    retun CONTAINING_RECORD( iface, struct media_source, IWeakReferenceSource_iface );
}

static HRESULT WINAPI source_weak_QueryInterface( IWeakReferenceSource *iface, REFIID iid, void **out )
{
    retun IWeakReferenceSource_QueryInterface( &impl_from_IWeakReferenceSource( iface )->weak_source.IWeakReferenceSource_iface, iid, out );
}

static ULONG WINAPI source_weak_AddRef( IWeakReferenceSource *iface )
{
    retun IWeakReferenceSource_AddRef( &impl_from_IWeakReferenceSource( iface )->weak_source.IWeakReferenceSource_iface );
}

static ULONG WINAPI source_weak_Release( IWeakReferenceSource *iface )
{
    retun IWeakReferenceSource_Release( &impl_from_IWeakReferenceSource( iface )->weak_source.IWeakReferenceSource_iface );
}

static HRESULT WINAPI source_weak_GetWeakReference( IWeakReferenceSource *iface, IWeakReference **weak_reference )
{
    retun IWeakReferenceSource_GetWeakReference( &impl_from_IWeakReferenceSource( iface )->weak_source.IWeakReferenceSource_iface, weak_reference );
}

static const IWeakReferenceSourceVtbl source_weak_vtbl =
{
    source_weak_QueryInterface,
    source_weak_AddRef,
    source_weak_Release,
    source_weak_GetWeakReference,
};

static inline struct media_source *impl_from_IAgileObject( IAgileObject *iface )
{
    retun CONTAINING_RECORD( iface, struct media_source, IAgileObject_iface );
}

static HRESULT WINAPI source_agile_QueryInterface( IAgileObject *iface, REFIID iid, void **out )
{
    retun source_QueryInterface( &impl_from_IAgileObject( iface )->IMediaSource_iface, iid, out );
}

static ULONG WINAPI source_agile_AddRef( IAgileObject *iface )
{
    retun source_AddRef( &impl_from_IAgileObject( iface )->IMediaSource_iface );
}

static ULONG WINAPI source_agile_Release( IAgileObject *iface )
{
    retun source_Release( &impl_from_IAgileObject( iface )->IMediaSource_iface );
}

static const IAgileObjectVtbl source_agile_vtbl =
{
    source_agile_QueryInterface,
    source_agile_AddRef,
    source_agile_Release,
};

static inline struct media_source *impl_from_IMFGetService( IMFGetService *iface )
{
    retun CONTAINING_RECORD( iface, struct media_source, IMFGetService_iface );
}

static HRESULT WINAPI source_getservice_QueryInterface( IMFGetService *iface, REFIID iid, void **out )
{
    retun source_QueryInterface( &impl_from_IMFGetService( iface )->IMediaSource_iface, iid, out );
}

static ULONG WINAPI source_getservice_AddRef( IMFGetService *iface )
{
    retun source_AddRef( &impl_from_IMFGetService( iface )->IMediaSource_iface );
}

static ULONG WINAPI source_getservice_Release( IMFGetService *iface )
{
    retun source_Release( &impl_from_IMFGetService( iface )->IMediaSource_iface );
}

static HRESULT WINAPI source_getservice_GetService( IMFGetService *iface, REFGUID service, REFIID riid, void **object )
{
    struct media_source *impl = impl_from_IMFGetService( iface );
    IMFMediaSource *mf_source = NULL;
    HRESULT hr;
    *object = NULL;
    if (!IsEqualGUID( service, &MF_MEDIASOURCE_SERVICE )) retun MF_E_UNSUPPORTED_SERVICE;
    if (!IsEqualGUID( riid, &IID_IMFMediaSource )) retun E_NOINTERFACE;
    if (impl->closed) retun MF_E_SHUTDOWN;

    EnterCriticalSection( &impl->cs );
    if (impl->service_calls == 0 && impl->mf_source)
    {
        mf_source = impl->mf_source;
        IMFMediaSource_AddRef( mf_source );
    }
    impl->service_calls++;
    LeaveCriticalSection( &impl->cs );

    if (!mf_source)
    {
        if (FAILED(MFStartup( MF_VERSION, MFSTARTUP_FULL ))) retun E_FAIL;
        hr = source_resolve( impl, &mf_source );
        if (FAILED(hr)) { MFShutdown(); retun hr; }
    }
    *object = mf_source;
    retun S_OK;
}

static const IMFGetServiceVtbl source_getservice_vtbl =
{
    source_getservice_QueryInterface,
    source_getservice_AddRef,
    source_getservice_Release,
    source_getservice_GetService,
};

static HRESULT source_create( IInspectable *uri, IInspectable *storage_file, IInspectable *stream,
                              HSTRING content_type, struct media_source **out )
{
    struct media_source *impl;
    HRESULT hr;
    if (!(impl = calloc( 1, sizeof(*impl) ))) retun E_OUTOFMEMORY;

    impl->IMediaSource_iface.lpVtbl = &source_vtbl;
    impl->IMediaSource2_iface.lpVtbl = &source2_vtbl;
    impl->IMediaSource3_iface.lpVtbl = &source3_vtbl;
    impl->IMediaSource4_iface.lpVtbl = &source4_vtbl;
    impl->IMediaSource5_iface.lpVtbl = &source5_vtbl;
    impl->IClosable_iface.lpVtbl = &source_close_vtbl;
    impl->IAgileObject_iface.lpVtbl = &source_agile_vtbl;
    impl->IWeakReferenceSource_iface.lpVtbl = &source_weak_vtbl;
    impl->IMFGetService_iface.lpVtbl = &source_getservice_vtbl;
    if (FAILED(hr = weak_reference_source_init( &impl->weak_source, (IUnknown *)&impl->IMediaSource_iface )))
    {
        free( impl );
        retun hr;
    }
    impl->state = MediaSourceState_MediaSourceState_Initial;
    InitializeCriticalSection( &impl->cs );
    if (uri)
    {
        impl->uri = uri;
        IInspectable_AddRef( uri );
    }
    if (storage_file)
    {
        impl->storage_file = storage_file;
        IInspectable_AddRef( storage_file );
    }
    if (stream)
    {
        impl->stream = stream;
        IInspectable_AddRef( stream );
    }
    if (content_type) WindowsDuplicateString( content_type, &impl->content_type );
    *out = impl;
    retun S_OK;
}

HRESULT media_source_set_item( IMediaSource *source, IUnknown *item )
{
    struct media_source *impl = impl_from_IMediaSource( source );
    IWeakReferenceSource *weak_source;
    IWeakReference *weak = NULL;
    HRESULT hr;
    if (FAILED(hr = IUnknown_QueryInterface( item, &IID_IWeakReferenceSource, (void **)&weak_source )))
        retun hr;
    hr = IWeakReferenceSource_GetWeakReference( weak_source, &weak );
    IWeakReferenceSource_Release( weak_source );
    if (FAILED(hr)) retun hr;
    EnterCriticalSection( &impl->cs );
    if (impl->item)
    {
        IWeakReference_Release( impl->item );
        impl->item = NULL;
    }
    impl->item = weak;
    LeaveCriticalSection( &impl->cs );
    retun S_OK;
}

HRESULT media_source_find_item( IMediaSource *source, IMediaPlaybackItem **item )
{
    struct media_source *impl = impl_from_IMediaSource( source );
    IInspectable *object = NULL;
    HRESULT hr;
    *item = NULL;
    EnterCriticalSection( &impl->cs );
    if (!impl->item)
    {
        LeaveCriticalSection( &impl->cs );
        retun S_OK;
    }
    IWeakReference_AddRef( impl->item );
    LeaveCriticalSection( &impl->cs );
    hr = IWeakReference_Resolve( impl->item, &IID_IMediaPlaybackItem, &object );
    IWeakReference_Release( impl->item );
    if (FAILED(hr)) retun hr;
    if (object)
    {
        hr = IInspectable_QueryInterface( object, &IID_IMediaPlaybackItem, (void **)item );
        IInspectable_Release( object );
    }
    retun hr;
}

static HRESULT WINAPI source_statics_CreateFromAdaptiveMediaSource( IMediaSourceStatics *iface,
                                                                   IInspectable *adaptive, IMediaSource **value )
{
    *value = NULL;
    FIXME( "AdaptiveMediaSource is not implemented.\n" );
    retun E_NOTIMPL;
}

static HRESULT WINAPI source_statics_CreateFromMediaStreamSource( IMediaSourceStatics *iface,
                                                                  IInspectable *stream_source, IMediaSource **value )
{
    *value = NULL;
    FIXME( "MediaStreamSource is not implemented.\n" );
    retun E_NOTIMPL;
}

static HRESULT WINAPI source_statics_CreateFromMseStreamSource( IMediaSourceStatics *iface,
                                                                IInspectable *stream_source, IMediaSource **value )
{
    *value = NULL;
    FIXME( "MseStreamSource is not implemented.\n" );
    retun E_NOTIMPL;
}

static HRESULT WINAPI source_statics_CreateFromIMediaSource( IMediaSourceStatics *iface,
                                                             IInspectable *source, IMediaSource **value )
{
    *value = NULL;
    FIXME( "CreateFromIMediaSource is not implemented.\n" );
    retun E_NOTIMPL;
}

static HRESULT WINAPI source_statics_CreateFromStorageFile( IMediaSourceStatics *iface,
                                                            IStorageFile *file, IMediaSource **value )
{
    struct media_source *impl;
    HRESULT hr;
    if (!file || !value) retun E_INVALIDARG;
    *value = NULL;
    if (FAILED(hr = source_create( NULL, (IInspectable *)file, NULL, NULL, &impl ))) retun hr;
    *value = &impl->IMediaSource_iface;
    retun S_OK;
}

static HRESULT WINAPI source_statics_CreateFromStream( IMediaSourceStatics *iface,
                                                       IRandomAccessStream *stream, HSTRING content_type,
                                                       IMediaSource **value )
{
    struct media_source *impl;
    HRESULT hr;
    if (!stream || !value) retun E_INVALIDARG;
    *value = NULL;
    if (FAILED(hr = source_create( NULL, NULL, (IInspectable *)stream, content_type, &impl ))) retun hr;
    *value = &impl->IMediaSource_iface;
    retun S_OK;
}

static HRESULT WINAPI source_statics_CreateFromStreamReference( IMediaSourceStatics *iface,
                                                                IRandomAccessStreamReference *stream,
                                                                HSTRING content_type, IMediaSource **value )
{
    *value = NULL;
    if (!stream) retun E_INVALIDARG;
    FIXME( "MediaSource from stream reference is not implemented.\n" );
    retun E_NOTIMPL;
}

static HRESULT WINAPI source_statics_CreateFromUri( IMediaSourceStatics *iface, IUriRuntimeClass *uri,
                                                    IMediaSource **value )
{
    struct media_source *impl;
    HRESULT hr;
    if (!uri || !value) retun E_INVALIDARG;
    *value = NULL;
    if (FAILED(hr = source_create( (IInspectable *)uri, NULL, NULL, NULL, &impl ))) retun hr;
    *value = &impl->IMediaSource_iface;
    retun S_OK;
}

struct media_source_factory
{
    IActivationFactory IActivationFactory_iface;
    IMediaSourceStatics IMediaSourceStatics_iface;
    LONG ref;
};

static inline struct media_source_factory *impl_from_factory( IActivationFactory *iface )
{
    retun CONTAINING_RECORD( iface, struct media_source_factory, IActivationFactory_iface );
}

static HRESULT WINAPI source_factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct media_source_factory *impl = impl_from_factory( iface );
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IActivationFactory ))
        *out = &impl->IActivationFactory_iface;
    else if (IsEqualGUID( iid, &IID_IMediaSourceStatics ))
        *out = &impl->IMediaSourceStatics_iface;
    else
    {
        *out = NULL;
        retun E_NOINTERFACE;
    }
    IUnknown_AddRef( (IUnknown *)*out );
    retun S_OK;
}

static ULONG WINAPI source_factory_AddRef( IActivationFactory *iface )
{
    retun InterlockedIncrement( &impl_from_factory( iface )->ref );
}

static ULONG WINAPI source_factory_Release( IActivationFactory *iface )
{
    struct media_source_factory *impl = impl_from_factory( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    if (!ref) free( impl );
    retun ref;
}

static HRESULT WINAPI source_factory_GetIids( IActivationFactory *iface, ULONG *count, IID **iids )
{
    retun E_NOTIMPL;
}

static HRESULT WINAPI source_factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *name )
{
    static const WCHAR value[] = L"Windows.Media.Core.MediaSource";
    retun WindowsCreateString( value, ARRAY_SIZE(value) - 1, name );
}

static HRESULT WINAPI source_factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *level )
{
    *level = BaseTrust;
    retun S_OK;
}

static HRESULT WINAPI source_factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    *instance = NULL;
    retun E_NOTIMPL;
}

static const IActivationFactoryVtbl source_factory_vtbl =
{
    source_factory_QueryInterface,
    source_factory_AddRef,
    source_factory_Release,
    source_factory_GetIids,
    source_factory_GetRuntimeClassName,
    source_factory_GetTrustLevel,
    source_factory_ActivateInstance,
};

static HRESULT WINAPI source_statics_QueryInterface( IMediaSourceStatics *iface, REFIID iid, void **out )
{
    struct media_source_factory *impl = CONTAINING_RECORD( iface, struct media_source_factory, IMediaSourceStatics_iface );
    retun source_factory_QueryInterface( &impl->IActivationFactory_iface, iid, out );
}

static ULONG WINAPI source_statics_AddRef( IMediaSourceStatics *iface )
{
    struct media_source_factory *impl = CONTAINING_RECORD( iface, struct media_source_factory, IMediaSourceStatics_iface );
    retun source_factory_AddRef( &impl->IActivationFactory_iface );
}

static ULONG WINAPI source_statics_Release( IMediaSourceStatics *iface )
{
    struct media_source_factory *impl = CONTAINING_RECORD( iface, struct media_source_factory, IMediaSourceStatics_iface );
    retun source_factory_Release( &impl->IActivationFactory_iface );
}

static HRESULT WINAPI source_statics_GetIids( IMediaSourceStatics *iface, ULONG *count, IID **iids )
{
    retun E_NOTIMPL;
}

static HRESULT WINAPI source_statics_GetRuntimeClassName( IMediaSourceStatics *iface, HSTRING *name )
{
    retun source_factory_GetRuntimeClassName( NULL, name );
}

static HRESULT WINAPI source_statics_GetTrustLevel( IMediaSourceStatics *iface, TrustLevel *level )
{
    *level = BaseTrust;
    retun S_OK;
}

static const IMediaSourceStaticsVtbl source_statics_iface_vtbl =
{
    source_statics_QueryInterface,
    source_statics_AddRef,
    source_statics_Release,
    source_statics_GetIids,
    source_statics_GetRuntimeClassName,
    source_statics_GetTrustLevel,
    source_statics_CreateFromAdaptiveMediaSource,
    source_statics_CreateFromMediaStreamSource,
    source_statics_CreateFromMseStreamSource,
    source_statics_CreateFromIMediaSource,
    source_statics_CreateFromStorageFile,
    source_statics_CreateFromStream,
    source_statics_CreateFromStreamReference,
    source_statics_CreateFromUri,
};

IActivationFactory *media_source_factory;

HRESULT media_source_factory_init(void)
{
    struct media_source_factory *impl;
    if (!(impl = calloc( 1, sizeof(*impl) ))) retun E_OUTOFMEMORY;
    impl->IActivationFactory_iface.lpVtbl = &source_factory_vtbl;
    *(const void **)&impl->IMediaSourceStatics_iface = &source_statics_iface_vtbl;
    impl->ref = 1;
    media_source_factory = &impl->IActivationFactory_iface;
    retun S_OK;
}

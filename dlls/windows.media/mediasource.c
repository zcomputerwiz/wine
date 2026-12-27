/* Windows.Media.Core.MediaSource: a file, a stream or an address that can be opened and played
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

#include "private.h"
#include "wine/weakref.h"

#include "mfapi.h"
#include "mferror.h"
#include "mfidl.h"

#include "wine/debug.h"
#include "wine/list.h"

WINE_DEFAULT_DEBUG_CHANNEL(media);

enum source_event
{
    EVENT_OPEN_COMPLETED,
    EVENT_STATE_CHANGED,
};

enum task_kind
{
    TASK_OPEN,           /* do it: opening */
    TASK_TRACKS,         /* tell the handlers of the item */
    TASK_OPEN_COMPLETED, /* tell the handlers: hr */
    TASK_STATE_CHANGED,  /* tell the handlers: old_state, new_state */
    TASK_DONE,           /* the action is complete: action, hr */
};

/* What is told and done one after the other, never on the thread of the program's call. TASK_DONE owns its reference to the action. */
struct task
{
    struct list entry;
    enum task_kind kind;
    MediaSourceState old_state, new_state;
    HRESULT hr;
    UINT64 opening;
    struct open_action *action;
};

struct media_source
{
    IMediaSource2 IMediaSource2_iface;
    IMediaSource3 IMediaSource3_iface;
    IMediaSource4 IMediaSource4_iface;
    IMediaSource5 IMediaSource5_iface;
    IMediaPlaybackSource IMediaPlaybackSource_iface;
    IClosable IClosable_iface;
    IAgileObject IAgileObject_iface;
    IMFGetService IMFGetService_iface;
    struct weak_reference_source weak_reference_source;

    IMediaBinder *binder;              /* or NULL; never changed */

    struct handler_list handlers;

    CRITICAL_SECTION cs;
    MediaSourceState state;
    BOOL closed;
    struct media_content content;      /* what it was made from, or what the binder gave when it was opened last */
    UINT64 opening, last_opening;      /* a number of its own for each time it opens, 0 when it does not */
    HRESULT open_hr;                   /* of the last one that came to its end */
    CONDITION_VARIABLE opening_cv;
    UINT32 waiters;                    /* players that wait for the end of the opening */
    struct media_binding *binding;     /* the program is asked for the content */
    struct open_action *action;        /* of the program, if it is what opens it, or wants to know about it */
    IMFMediaSource *media;             /* the one that was made to look at it, for the first who wants to play it */
    IMFPresentationDescriptor *desc;   /* of an open source */
    BOOL has_duration;
    INT64 duration;
    IInspectable *properties;
    IWeakReference *item;
    struct list tasks;
    BOOL running;                      /* there is a thread for the tasks; it has a reference */
    DWORD runner;                      /* its id */
};

/* the opening of a source, as the program sees it */
struct open_action
{
    IAsyncAction IAsyncAction_iface;
    IAsyncInfo IAsyncInfo_iface;
    LONG ref;
    UINT32 id;

    struct task *done;                 /* for the end, so that it cannot fail then */

    CRITICAL_SECTION cs;
    struct media_source *source;       /* a reference as long as it is not done */
    AsyncStatus status;
    HRESULT hr;
    IAsyncActionCompletedHandler *handler;
    BOOL has_handler;
};

static void source_cancel( struct media_source *impl, struct open_action *action );

static inline struct open_action *impl_from_IAsyncAction( IAsyncAction *iface )
{
    return CONTAINING_RECORD( iface, struct open_action, IAsyncAction_iface );
}

static HRESULT WINAPI action_QueryInterface( IAsyncAction *iface, REFIID iid, void **out )
{
    struct open_action *impl = impl_from_IAsyncAction( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IAsyncAction ))
        *out = &impl->IAsyncAction_iface;
    else if (IsEqualGUID( iid, &IID_IAsyncInfo ))
        *out = &impl->IAsyncInfo_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IAsyncAction_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI action_AddRef( IAsyncAction *iface )
{
    struct open_action *impl = impl_from_IAsyncAction( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI action_Release( IAsyncAction *iface )
{
    struct open_action *impl = impl_from_IAsyncAction( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        if (impl->handler) IAsyncActionCompletedHandler_Release( impl->handler );
        free( impl->done );
        impl->cs.DebugInfo->Spare[0] = 0;
        DeleteCriticalSection( &impl->cs );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI action_GetIids( IAsyncAction *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI action_GetRuntimeClassName( IAsyncAction *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.Foundation.IAsyncAction";
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, class_name );
}

static HRESULT WINAPI action_GetTrustLevel( IAsyncAction *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI action_put_Completed( IAsyncAction *iface, IAsyncActionCompletedHandler *handler )
{
    struct open_action *impl = impl_from_IAsyncAction( iface );
    AsyncStatus status;
    HRESULT hr = S_OK;

    TRACE( "iface %p, handler %p.\n", iface, handler );

    EnterCriticalSection( &impl->cs );
    status = impl->status;
    if (impl->has_handler) hr = E_ILLEGAL_DELEGATE_ASSIGNMENT;
    else
    {
        impl->has_handler = TRUE;
        if (status == Started && (impl->handler = handler)) IAsyncActionCompletedHandler_AddRef( handler );
    }
    LeaveCriticalSection( &impl->cs );
    if (SUCCEEDED(hr) && handler && status != Started) IAsyncActionCompletedHandler_Invoke( handler, iface, status );
    return hr;
}

static HRESULT WINAPI action_get_Completed( IAsyncAction *iface, IAsyncActionCompletedHandler **handler )
{
    struct open_action *impl = impl_from_IAsyncAction( iface );

    TRACE( "iface %p, handler %p.\n", iface, handler );

    EnterCriticalSection( &impl->cs );
    if ((*handler = impl->handler)) IAsyncActionCompletedHandler_AddRef( *handler );
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI action_GetResults( IAsyncAction *iface )
{
    struct open_action *impl = impl_from_IAsyncAction( iface );
    HRESULT hr;

    TRACE( "iface %p.\n", iface );

    EnterCriticalSection( &impl->cs );
    hr = impl->status == Completed || impl->status == Error ? impl->hr : E_ILLEGAL_METHOD_CALL;
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static const struct IAsyncActionVtbl action_vtbl =
{
    action_QueryInterface,
    action_AddRef,
    action_Release,
    /* IInspectable methods */
    action_GetIids,
    action_GetRuntimeClassName,
    action_GetTrustLevel,
    /* IAsyncAction methods */
    action_put_Completed,
    action_get_Completed,
    action_GetResults,
};

DEFINE_IINSPECTABLE( info, IAsyncInfo, struct open_action, IAsyncAction_iface )

static HRESULT WINAPI info_get_Id( IAsyncInfo *iface, UINT32 *id )
{
    *id = impl_from_IAsyncInfo( iface )->id;
    return S_OK;
}

static HRESULT WINAPI info_get_Status( IAsyncInfo *iface, AsyncStatus *status )
{
    struct open_action *impl = impl_from_IAsyncInfo( iface );

    TRACE( "iface %p, status %p.\n", iface, status );

    EnterCriticalSection( &impl->cs );
    *status = impl->status;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI info_get_ErrorCode( IAsyncInfo *iface, HRESULT *error_code )
{
    struct open_action *impl = impl_from_IAsyncInfo( iface );

    TRACE( "iface %p, error_code %p.\n", iface, error_code );

    EnterCriticalSection( &impl->cs );
    *error_code = impl->hr;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI info_Cancel( IAsyncInfo *iface )
{
    struct open_action *impl = impl_from_IAsyncInfo( iface );
    struct media_source *source;

    TRACE( "iface %p.\n", iface );

    EnterCriticalSection( &impl->cs );
    if ((source = impl->source)) IMediaSource2_AddRef( &source->IMediaSource2_iface );
    LeaveCriticalSection( &impl->cs );
    if (!source) return S_OK;
    source_cancel( source, impl );
    IMediaSource2_Release( &source->IMediaSource2_iface );
    return S_OK;
}

static HRESULT WINAPI info_Close( IAsyncInfo *iface )
{
    struct open_action *impl = impl_from_IAsyncInfo( iface );
    HRESULT hr;

    TRACE( "iface %p.\n", iface );

    EnterCriticalSection( &impl->cs );
    hr = impl->status == Started ? E_ILLEGAL_STATE_CHANGE : S_OK;
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static const struct IAsyncInfoVtbl info_vtbl =
{
    info_QueryInterface,
    info_AddRef,
    info_Release,
    /* IInspectable methods */
    info_GetIids,
    info_GetRuntimeClassName,
    info_GetTrustLevel,
    /* IAsyncInfo methods */
    info_get_Id,
    info_get_Status,
    info_get_ErrorCode,
    info_Cancel,
    info_Close,
};

/* without a source it is complete */
static struct open_action *action_create( struct media_source *source )
{
    static LONG last_id;
    struct open_action *impl;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return NULL;
    if (source && !(impl->done = calloc( 1, sizeof(*impl->done) )))
    {
        free( impl );
        return NULL;
    }
    impl->IAsyncAction_iface.lpVtbl = &action_vtbl;
    impl->IAsyncInfo_iface.lpVtbl = &info_vtbl;
    impl->ref = 1;
    impl->id = InterlockedIncrement( &last_id );
    impl->status = source ? Started : Completed;
    if ((impl->source = source)) IMediaSource2_AddRef( &source->IMediaSource2_iface );
    InitializeCriticalSectionEx( &impl->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    impl->cs.DebugInfo->Spare[0] = (DWORD_PTR)( __FILE__ ": open_action.cs" );
    return impl;
}

/* not in a critical section */
static void action_complete( struct open_action *impl, AsyncStatus status, HRESULT hr )
{
    IAsyncActionCompletedHandler *handler = NULL;
    struct media_source *source = NULL;

    EnterCriticalSection( &impl->cs );
    if (impl->status == Started)
    {
        impl->status = status;
        impl->hr = hr;
        handler = impl->handler;
        impl->handler = NULL;
        source = impl->source;
        impl->source = NULL;
    }
    LeaveCriticalSection( &impl->cs );
    if (handler)
    {
        IAsyncActionCompletedHandler_Invoke( handler, &impl->IAsyncAction_iface, status );
        IAsyncActionCompletedHandler_Release( handler );
    }
    if (source) IMediaSource2_Release( &source->IMediaSource2_iface );
}

struct source_error
{
    IMediaSourceError IMediaSourceError_iface;
    LONG ref;
    HRESULT hr;
};

struct open_completed_args
{
    IMediaSourceOpenOperationCompletedEventArgs IMediaSourceOpenOperationCompletedEventArgs_iface;
    LONG ref;
    IMediaSourceError *error;
};

struct state_changed_args
{
    IMediaSourceStateChangedEventArgs IMediaSourceStateChangedEventArgs_iface;
    LONG ref;
    MediaSourceState old_state, new_state;
};

/* the three have one interface each, and nothing that ever changes */
#define DEFINE_ARGS( pfx, iface_type, impl_type, class, last_release )                                                     \
    static inline impl_type *impl_from_##iface_type( iface_type *iface )                                                   \
    {                                                                                                                      \
        return CONTAINING_RECORD( iface, impl_type, iface_type##_iface );                                                  \
    }                                                                                                                      \
    static HRESULT WINAPI pfx##_QueryInterface( iface_type *iface, REFIID iid, void **out )                                \
    {                                                                                                                      \
        TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );                                          \
        if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||                                  \
            IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_##iface_type ))                                \
        {                                                                                                                  \
            *out = iface;                                                                                                  \
            iface_type##_AddRef( iface );                                                                                  \
            return S_OK;                                                                                                   \
        }                                                                                                                  \
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );                                   \
        *out = NULL;                                                                                                       \
        return E_NOINTERFACE;                                                                                              \
    }                                                                                                                      \
    static ULONG WINAPI pfx##_AddRef( iface_type *iface )                                                                  \
    {                                                                                                                      \
        return InterlockedIncrement( &impl_from_##iface_type( iface )->ref );                                              \
    }                                                                                                                      \
    static ULONG WINAPI pfx##_Release( iface_type *iface )                                                                 \
    {                                                                                                                      \
        impl_type *impl = impl_from_##iface_type( iface );                                                                 \
        ULONG ref = InterlockedDecrement( &impl->ref );                                                                    \
        if (!ref)                                                                                                          \
        {                                                                                                                  \
            last_release;                                                                                                  \
            free( impl );                                                                                                  \
        }                                                                                                                  \
        return ref;                                                                                                        \
    }                                                                                                                      \
    static HRESULT WINAPI pfx##_GetIids( iface_type *iface, ULONG *iid_count, IID **iids )                                 \
    {                                                                                                                      \
        FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );                                        \
        return E_NOTIMPL;                                                                                                  \
    }                                                                                                                      \
    static HRESULT WINAPI pfx##_GetRuntimeClassName( iface_type *iface, HSTRING *class_name )                              \
    {                                                                                                                      \
        return WindowsCreateString( class, wcslen( class ), class_name );                                                  \
    }                                                                                                                      \
    static HRESULT WINAPI pfx##_GetTrustLevel( iface_type *iface, TrustLevel *trust_level )                                \
    {                                                                                                                      \
        *trust_level = BaseTrust;                                                                                          \
        return S_OK;                                                                                                       \
    }

DEFINE_ARGS( error, IMediaSourceError, struct source_error, RuntimeClass_Windows_Media_Core_MediaSourceError, (void)0 )

static HRESULT WINAPI error_get_ExtendedError( IMediaSourceError *iface, HRESULT *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl_from_IMediaSourceError( iface )->hr;
    return S_OK;
}

static const struct IMediaSourceErrorVtbl error_vtbl =
{
    error_QueryInterface,
    error_AddRef,
    error_Release,
    /* IInspectable methods */
    error_GetIids,
    error_GetRuntimeClassName,
    error_GetTrustLevel,
    /* IMediaSourceError methods */
    error_get_ExtendedError,
};

DEFINE_ARGS( completed, IMediaSourceOpenOperationCompletedEventArgs, struct open_completed_args,
             RuntimeClass_Windows_Media_Core_MediaSourceOpenOperationCompletedEventArgs,
             if (impl->error) IMediaSourceError_Release( impl->error ) )

static HRESULT WINAPI completed_get_Error( IMediaSourceOpenOperationCompletedEventArgs *iface, IMediaSourceError **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    if ((*value = impl_from_IMediaSourceOpenOperationCompletedEventArgs( iface )->error)) IMediaSourceError_AddRef( *value );
    return S_OK;
}

static const struct IMediaSourceOpenOperationCompletedEventArgsVtbl completed_vtbl =
{
    completed_QueryInterface,
    completed_AddRef,
    completed_Release,
    /* IInspectable methods */
    completed_GetIids,
    completed_GetRuntimeClassName,
    completed_GetTrustLevel,
    /* IMediaSourceOpenOperationCompletedEventArgs methods */
    completed_get_Error,
};

DEFINE_ARGS( changed, IMediaSourceStateChangedEventArgs, struct state_changed_args,
             RuntimeClass_Windows_Media_Core_MediaSourceStateChangedEventArgs, (void)0 )

static HRESULT WINAPI changed_get_OldState( IMediaSourceStateChangedEventArgs *iface, MediaSourceState *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl_from_IMediaSourceStateChangedEventArgs( iface )->old_state;
    return S_OK;
}

static HRESULT WINAPI changed_get_NewState( IMediaSourceStateChangedEventArgs *iface, MediaSourceState *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl_from_IMediaSourceStateChangedEventArgs( iface )->new_state;
    return S_OK;
}

static const struct IMediaSourceStateChangedEventArgsVtbl changed_vtbl =
{
    changed_QueryInterface,
    changed_AddRef,
    changed_Release,
    /* IInspectable methods */
    changed_GetIids,
    changed_GetRuntimeClassName,
    changed_GetTrustLevel,
    /* IMediaSourceStateChangedEventArgs methods */
    changed_get_OldState,
    changed_get_NewState,
};

static void raise_open_completed( struct media_source *impl, HRESULT hr )
{
    struct open_completed_args *args;
    struct source_error *error;

    if (!(args = calloc( 1, sizeof(*args) ))) return;
    args->IMediaSourceOpenOperationCompletedEventArgs_iface.lpVtbl = &completed_vtbl;
    args->ref = 1;
    if (FAILED(hr) && (error = calloc( 1, sizeof(*error) )))
    {
        error->IMediaSourceError_iface.lpVtbl = &error_vtbl;
        error->ref = 1;
        error->hr = hr;
        args->error = &error->IMediaSourceError_iface;
    }
    handler_list_raise( &impl->handlers, EVENT_OPEN_COMPLETED, &impl->IMediaSource2_iface, &args->IMediaSourceOpenOperationCompletedEventArgs_iface );
    IMediaSourceOpenOperationCompletedEventArgs_Release( &args->IMediaSourceOpenOperationCompletedEventArgs_iface );
}

static void raise_state_changed( struct media_source *impl, MediaSourceState old_state, MediaSourceState new_state )
{
    struct state_changed_args *args;

    if (!(args = calloc( 1, sizeof(*args) ))) return;
    args->IMediaSourceStateChangedEventArgs_iface.lpVtbl = &changed_vtbl;
    args->ref = 1;
    args->old_state = old_state;
    args->new_state = new_state;
    handler_list_raise( &impl->handlers, EVENT_STATE_CHANGED, &impl->IMediaSource2_iface, &args->IMediaSourceStateChangedEventArgs_iface );
    IMediaSourceStateChangedEventArgs_Release( &args->IMediaSourceStateChangedEventArgs_iface );
}

/* waits for the stream of a reference */
struct stream_handler
{
    IAsyncOperationCompletedHandler_IRandomAccessStreamWithContentType IAsyncOperationCompletedHandler_IRandomAccessStreamWithContentType_iface;
    LONG ref;
    HANDLE done;
};

static inline struct stream_handler *impl_from_stream_handler( IAsyncOperationCompletedHandler_IRandomAccessStreamWithContentType *iface )
{
    return CONTAINING_RECORD( iface, struct stream_handler, IAsyncOperationCompletedHandler_IRandomAccessStreamWithContentType_iface );
}

static HRESULT WINAPI stream_handler_QueryInterface( IAsyncOperationCompletedHandler_IRandomAccessStreamWithContentType *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IAsyncOperationCompletedHandler_IRandomAccessStreamWithContentType ))
    {
        *out = iface;
        IUnknown_AddRef( (IUnknown *)iface );
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI stream_handler_AddRef( IAsyncOperationCompletedHandler_IRandomAccessStreamWithContentType *iface )
{
    return InterlockedIncrement( &impl_from_stream_handler( iface )->ref );
}

static ULONG WINAPI stream_handler_Release( IAsyncOperationCompletedHandler_IRandomAccessStreamWithContentType *iface )
{
    struct stream_handler *impl = impl_from_stream_handler( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        CloseHandle( impl->done );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI stream_handler_Invoke( IAsyncOperationCompletedHandler_IRandomAccessStreamWithContentType *iface,
                                             IAsyncOperation_IRandomAccessStreamWithContentType *operation, AsyncStatus status )
{
    SetEvent( impl_from_stream_handler( iface )->done );
    return S_OK;
}

static const struct IAsyncOperationCompletedHandler_IRandomAccessStreamWithContentTypeVtbl stream_handler_vtbl =
{
    stream_handler_QueryInterface,
    stream_handler_AddRef,
    stream_handler_Release,
    stream_handler_Invoke,
};

static HRESULT open_reference( IRandomAccessStreamReference *reference, IRandomAccessStream **out )
{
    IAsyncOperation_IRandomAccessStreamWithContentType *operation;
    IRandomAccessStreamWithContentType *stream = NULL;
    struct stream_handler *handler;
    HRESULT hr;

    *out = NULL;
    if (!(handler = calloc( 1, sizeof(*handler) ))) return E_OUTOFMEMORY;
    handler->IAsyncOperationCompletedHandler_IRandomAccessStreamWithContentType_iface.lpVtbl = &stream_handler_vtbl;
    handler->ref = 1;
    if (!(handler->done = CreateEventW( NULL, TRUE, FALSE, NULL ))) hr = HRESULT_FROM_WIN32( GetLastError() );
    else hr = IRandomAccessStreamReference_OpenReadAsync( reference, &operation );
    if (SUCCEEDED(hr))
    {
        hr = IAsyncOperation_IRandomAccessStreamWithContentType_put_Completed( operation, &handler->IAsyncOperationCompletedHandler_IRandomAccessStreamWithContentType_iface );
        if (SUCCEEDED(hr))
        {
            WaitForSingleObject( handler->done, INFINITE );
            hr = IAsyncOperation_IRandomAccessStreamWithContentType_GetResults( operation, &stream );
        }
        IAsyncOperation_IRandomAccessStreamWithContentType_Release( operation );
    }
    if (SUCCEEDED(hr) && !stream) hr = E_FAIL;
    if (SUCCEEDED(hr))
    {
        hr = IRandomAccessStreamWithContentType_QueryInterface( stream, &IID_IRandomAccessStream, (void **)out );
        IRandomAccessStreamWithContentType_Release( stream );
    }
    stream_handler_Release( &handler->IAsyncOperationCompletedHandler_IRandomAccessStreamWithContentType_iface );
    return hr;
}

/* started once and never stopped: MFShutdown() waits for the callbacks of its workers, and we may be in one */
static BOOL CALLBACK start_media_foundation( INIT_ONCE *once, void *param, void **context )
{
    HRESULT hr = MFStartup( MF_VERSION, MFSTARTUP_FULL );

    if (FAILED(hr)) ERR( "Media Foundation does not start, hr %#lx.\n", hr );
    *(HRESULT *)param = hr;
    return SUCCEEDED(hr);
}

static HRESULT create_from_stream( IMFSourceResolver *resolver, IRandomAccessStream *stream, HSTRING content_type, IUnknown **object )
{
    IRandomAccessStream *clone = NULL;
    IMFAttributes *attributes;
    IMFByteStream *bytes;
    MF_OBJECT_TYPE type;
    HRESULT hr;

    /* everybody who plays it needs a position of their own; one that cannot be cloned can only be played by one at a time */
    if (FAILED(IRandomAccessStream_CloneStream( stream, &clone )) || !clone)
    {
        clone = stream;
        IRandomAccessStream_AddRef( clone );
    }
    hr = MFCreateMFByteStreamOnStreamEx( (IUnknown *)clone, &bytes );
    IRandomAccessStream_Release( clone );
    if (FAILED(hr)) return hr;
    IMFByteStream_SetCurrentPosition( bytes, 0 );
    if (!WindowsIsStringEmpty( content_type ) && SUCCEEDED(IMFByteStream_QueryInterface( bytes, &IID_IMFAttributes, (void **)&attributes )))
    {
        IMFAttributes_SetString( attributes, &MF_BYTESTREAM_CONTENT_TYPE, WindowsGetStringRawBuffer( content_type, NULL ) );
        IMFAttributes_Release( attributes );
    }
    hr = IMFSourceResolver_CreateObjectFromByteStream( resolver, bytes, NULL, MF_RESOLUTION_MEDIASOURCE |
                                                       MF_RESOLUTION_CONTENT_DOES_NOT_HAVE_TO_MATCH_EXTENSION_OR_MIME_TYPE, NULL, &type, object );
    IMFByteStream_Release( bytes );
    return hr;
}

/* a new media source, which belongs to the caller; takes its time */
static HRESULT create_media( const struct media_content *content, IMFMediaSource **out )
{
    static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
    IRandomAccessStream *stream;
    IMFSourceResolver *resolver;
    IUnknown *object = NULL;
    MF_OBJECT_TYPE type;
    HSTRING name = NULL;
    HRESULT hr = S_OK;

    *out = NULL;
    if (!InitOnceExecuteOnce( &once, start_media_foundation, &hr, NULL )) return hr;
    if (FAILED(hr = MFCreateSourceResolver( &resolver ))) return hr;

    if (content->uri) hr = IUriRuntimeClass_get_AbsoluteUri( content->uri, &name );
    else if (content->file) hr = IStorageItem_get_Path( content->file, &name );
    if (SUCCEEDED(hr))
    {
        if (!WindowsIsStringEmpty( name ))
            hr = IMFSourceResolver_CreateObjectFromURL( resolver, WindowsGetStringRawBuffer( name, NULL ), MF_RESOLUTION_MEDIASOURCE |
                                                        MF_RESOLUTION_CONTENT_DOES_NOT_HAVE_TO_MATCH_EXTENSION_OR_MIME_TYPE, NULL, &type, &object );
        else if (content->stream) hr = create_from_stream( resolver, content->stream, content->type, &object );
        else if (content->reference && SUCCEEDED(hr = open_reference( content->reference, &stream )))
        {
            hr = create_from_stream( resolver, stream, content->type, &object );
            IRandomAccessStream_Release( stream );
        }
    }
    WindowsDeleteString( name );
    IMFSourceResolver_Release( resolver );

    if (SUCCEEDED(hr) && !object) hr = MF_E_UNSUPPORTED_BYTESTREAM_TYPE;
    if (SUCCEEDED(hr)) hr = IUnknown_QueryInterface( object, &IID_IMFMediaSource, (void **)out );
    if (object) IUnknown_Release( object );
    /* what our parser says of a file that is no media */
    if (hr == MF_E_UNEXPECTED) hr = MF_E_UNSUPPORTED_BYTESTREAM_TYPE;
    TRACE( "content %p, media %p, hr %#lx.\n", content, *out, hr );
    return hr;
}

static void free_media( IMFMediaSource *media )
{
    if (!media) return;
    IMFMediaSource_Shutdown( media );
    IMFMediaSource_Release( media );
}

static void run_task( struct media_source *impl, struct task *task );

static void CALLBACK run_tasks( TP_CALLBACK_INSTANCE *instance, void *context )
{
    HRESULT init = RoInitialize( RO_INIT_MULTITHREADED );
    struct media_source *impl = context;
    struct task *task;
    struct list *entry;

    for (;;)
    {
        task = NULL;
        EnterCriticalSection( &impl->cs );
        if ((entry = list_head( &impl->tasks )))
        {
            list_remove( entry );
            task = LIST_ENTRY( entry, struct task, entry );
            impl->runner = GetCurrentThreadId();
        }
        else
        {
            impl->running = FALSE;
            impl->runner = 0;
        }
        LeaveCriticalSection( &impl->cs );
        if (!task) break;
        run_task( impl, task );
    }

    IMediaSource2_Release( &impl->IMediaSource2_iface );
    if (SUCCEEDED(init)) RoUninitialize();
}

/* in the critical section; the task belongs to the queue if it succeeds */
static BOOL queue_task( struct media_source *impl, struct task *task )
{
    if (!impl->running)
    {
        IMediaSource2_AddRef( &impl->IMediaSource2_iface );
        if (!TrySubmitThreadpoolCallback( run_tasks, impl, NULL ))
        {
            ERR( "no thread for the tasks of %p, error %lu.\n", impl, GetLastError() );
            IMediaSource2_Release( &impl->IMediaSource2_iface );
            return FALSE;
        }
        impl->running = TRUE;
    }
    list_add_tail( &impl->tasks, &task->entry );
    return TRUE;
}

/* in the critical section */
static void set_state( struct media_source *impl, MediaSourceState state )
{
    struct task *task;

    if (impl->state == state) return;
    if ((task = calloc( 1, sizeof(*task) )))
    {
        task->kind = TASK_STATE_CHANGED;
        task->old_state = impl->state;
        task->new_state = state;
        if (!queue_task( impl, task )) free( task );
    }
    impl->state = state;
}

/* what the source is made from; a binder is asked for it */
static HRESULT get_content( struct media_source *impl, UINT64 opening, struct media_content *content )
{
    struct media_binding *binding;
    struct media_content old;
    BOOL current;
    HRESULT hr;

    if (!impl->binder)
    {
        EnterCriticalSection( &impl->cs );
        media_content_copy( content, &impl->content );
        LeaveCriticalSection( &impl->cs );
        return S_OK;
    }

    memset( content, 0, sizeof(*content) );
    if (FAILED(hr = media_binding_create( impl->binder, &binding ))) return hr;
    EnterCriticalSection( &impl->cs );
    if ((current = impl->opening == opening))
    {
        impl->binding = binding;
        media_binding_addref( binding );
    }
    LeaveCriticalSection( &impl->cs );
    if (current)
    {
        hr = media_binding_run( binding, content );

        memset( &old, 0, sizeof(old) );
        EnterCriticalSection( &impl->cs );
        impl->binding = NULL;
        if (impl->opening == opening && SUCCEEDED(hr))
        {
            old = impl->content;
            media_content_copy( &impl->content, content );
        }
        LeaveCriticalSection( &impl->cs );
        media_content_clear( &old );
        media_binding_release( binding );
    }
    media_binding_release( binding );
    return current ? hr : E_ABORT;
}

static void open_source( struct media_source *impl, struct task *task )
{
    IMFPresentationDescriptor *desc = NULL, *old_desc = NULL;
    IMediaPlaybackItem *item = NULL;
    struct task *completed, *done, *tracks;
    struct media_content content;
    IMFMediaSource *media = NULL;
    BOOL current, has_duration;
    UINT64 duration = 0;
    HRESULT hr;

    EnterCriticalSection( &impl->cs );
    current = impl->opening == task->opening;
    LeaveCriticalSection( &impl->cs );
    if (!current) return; /* it was cancelled */

    if (SUCCEEDED(hr = get_content( impl, task->opening, &content )))
    {
        hr = create_media( &content, &media );
        media_content_clear( &content );
    }
    has_duration = FALSE;
    if (SUCCEEDED(hr) && SUCCEEDED(hr = IMFMediaSource_CreatePresentationDescriptor( media, &desc )))
    {
        /* something that does not end has none */
        has_duration = SUCCEEDED(IMFPresentationDescriptor_GetUINT64( desc, &MF_PD_DURATION, &duration ));
        /* The item has its tracks before anybody sees that the source is open. It keeps them, also when this opening is cancelled now and
         * a binder gives something else for the next one. An item that comes later gets them from TASK_TRACKS or when it is made. */
        if (SUCCEEDED(media_source_get_item( &impl->IMediaSource2_iface, &item )) && item) playback_item_set_tracks( item, desc );
    }

    EnterCriticalSection( &impl->cs );
    if (impl->opening == task->opening)
    {
        impl->opening = 0;
        impl->open_hr = hr;
        if (SUCCEEDED(hr) && (tracks = calloc( 1, sizeof(*tracks) )))
        {
            tracks->kind = TASK_TRACKS;
            queue_task( impl, tracks );
        }
        if ((completed = calloc( 1, sizeof(*completed) )))
        {
            completed->kind = TASK_OPEN_COMPLETED;
            completed->hr = hr;
            queue_task( impl, completed ); /* there is a thread, this one */
        }
        if (SUCCEEDED(hr))
        {
            impl->media = media;
            impl->has_duration = has_duration;
            impl->duration = duration;
            old_desc = impl->desc;
            impl->desc = desc;
            media = NULL;
            desc = NULL;
        }
        set_state( impl, SUCCEEDED(hr) ? MediaSourceState_Opened : MediaSourceState_Failed );
        if (impl->action)
        {
            done = impl->action->done;
            impl->action->done = NULL;
            done->kind = TASK_DONE;
            done->hr = hr;
            done->action = impl->action;
            impl->action = NULL;
            queue_task( impl, done );
        }
    }
    LeaveCriticalSection( &impl->cs );
    WakeAllConditionVariable( &impl->opening_cv );
    free_media( media );
    if (desc) IMFPresentationDescriptor_Release( desc );
    if (old_desc) IMFPresentationDescriptor_Release( old_desc );
    if (item) IMediaPlaybackItem_Release( item );
}


static void run_task( struct media_source *impl, struct task *task )
{
    IMFPresentationDescriptor *desc;
    IMediaPlaybackItem *item;

    TRACE( "impl %p, kind %d, state %d to %d, opening %I64u, action %p, hr %#lx.\n", impl, task->kind, task->old_state, task->new_state,
           task->opening, task->action, task->hr );

    switch (task->kind)
    {
    case TASK_OPEN:
        open_source( impl, task );
        break;
    case TASK_TRACKS:
        if (SUCCEEDED(media_source_get_item( &impl->IMediaSource2_iface, &item )) && item)
        {
            /* it may have come while the source opened */
            if (SUCCEEDED(media_source_get_descriptor( &impl->IMediaSource2_iface, &desc )))
            {
                playback_item_set_tracks( item, desc );
                IMFPresentationDescriptor_Release( desc );
            }
            playback_item_raise_tracks( item );
            IMediaPlaybackItem_Release( item );
        }
        break;
    case TASK_OPEN_COMPLETED:
        raise_open_completed( impl, task->hr );
        break;
    case TASK_STATE_CHANGED:
        raise_state_changed( impl, task->old_state, task->new_state );
        break;
    case TASK_DONE:
        action_complete( task->action, SUCCEEDED(task->hr) ? Completed : Error, task->hr );
        IAsyncAction_Release( &task->action->IAsyncAction_iface );
        break;
    }
    free( task );
}

/* in the critical section, of a source that is neither open nor opening nor closed */
static HRESULT start_opening( struct media_source *impl )
{
    MediaSourceState old_state = impl->state;
    struct task *task;

    if (!(task = calloc( 1, sizeof(*task) ))) return E_OUTOFMEMORY;
    set_state( impl, MediaSourceState_Opening );
    task->kind = TASK_OPEN;
    task->opening = ++impl->last_opening;
    if (!queue_task( impl, task ))
    {
        free( task );
        set_state( impl, old_state );
        return E_OUTOFMEMORY;
    }
    impl->opening = task->opening;
    return S_OK;
}

/* the action that opens it: a new one, the one that is under way, or one that is complete because it is open */
static HRESULT source_open( struct media_source *impl, struct open_action **out )
{
    struct open_action *action = NULL;
    HRESULT hr = S_OK;

    *out = NULL;
    EnterCriticalSection( &impl->cs );
    if (impl->closed) hr = MF_E_SHUTDOWN;
    else if (impl->action)
    {
        action = impl->action;
        IAsyncAction_AddRef( &action->IAsyncAction_iface );
    }
    else if (!(action = action_create( impl->state == MediaSourceState_Opened ? NULL : impl ))) hr = E_OUTOFMEMORY;
    else if (impl->state != MediaSourceState_Opened && (impl->opening || SUCCEEDED(hr = start_opening( impl ))))
    {
        impl->action = action;
        IAsyncAction_AddRef( &action->IAsyncAction_iface );
    }
    LeaveCriticalSection( &impl->cs );

    if (SUCCEEDED(hr)) *out = action;
    else if (action)
    {
        action_complete( action, Error, hr );
        IAsyncAction_Release( &action->IAsyncAction_iface );
    }
    return hr;
}

/* in the critical section */
static void cancel_opening( struct media_source *impl )
{
    if (!impl->opening) return;
    impl->opening = 0;
    impl->open_hr = E_ABORT;
    if (impl->binding) media_binding_cancel( impl->binding );
    set_state( impl, MediaSourceState_Initial );
    WakeAllConditionVariable( &impl->opening_cv );
}


/* The action is complete when this returns, unless it was already; its handler is called here. The source goes on opening if a player waits for it. */
static void source_cancel( struct media_source *impl, struct open_action *action )
{
    BOOL current;

    EnterCriticalSection( &impl->cs );
    if ((current = impl->action == action))
    {
        impl->action = NULL;
        if (!impl->waiters) cancel_opening( impl );
    }
    LeaveCriticalSection( &impl->cs );
    if (!current) return;
    action_complete( action, Canceled, S_OK );
    IAsyncAction_Release( &action->IAsyncAction_iface );
}


HRESULT time_span_reference_create( INT64 value, IReference_TimeSpan **out )
{
    const WCHAR *name = RuntimeClass_Windows_Foundation_PropertyValue;
    TimeSpan span = {.Duration = value};
    IPropertyValueStatics *statics;
    IInspectable *inspectable;
    HSTRING str;
    HRESULT hr;

    *out = NULL;
    if (FAILED(hr = WindowsCreateString( name, wcslen( name ), &str ))) return hr;
    hr = RoGetActivationFactory( str, &IID_IPropertyValueStatics, (void **)&statics );
    WindowsDeleteString( str );
    if (FAILED(hr)) return hr;
    if (SUCCEEDED(hr = IPropertyValueStatics_CreateTimeSpan( statics, span, &inspectable )))
    {
        hr = IInspectable_QueryInterface( inspectable, &IID_IReference_TimeSpan, (void **)out );
        IInspectable_Release( inspectable );
    }
    IPropertyValueStatics_Release( statics );
    return hr;
}

static inline struct media_source *impl_from_IMediaSource2( IMediaSource2 *iface )
{
    return CONTAINING_RECORD( iface, struct media_source, IMediaSource2_iface );
}

static HRESULT WINAPI source2_QueryInterface( IMediaSource2 *iface, REFIID iid, void **out )
{
    struct media_source *impl = impl_from_IMediaSource2( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IMediaSource2 ))
        *out = &impl->IMediaSource2_iface;
    else if (IsEqualGUID( iid, &IID_IMediaSource3 ))
        *out = &impl->IMediaSource3_iface;
    else if (IsEqualGUID( iid, &IID_IMediaSource4 ))
        *out = &impl->IMediaSource4_iface;
    else if (IsEqualGUID( iid, &IID_IMediaSource5 ))
        *out = &impl->IMediaSource5_iface;
    else if (IsEqualGUID( iid, &IID_IMediaPlaybackSource ))
        *out = &impl->IMediaPlaybackSource_iface;
    else if (IsEqualGUID( iid, &IID_IClosable ))
        *out = &impl->IClosable_iface;
    else if (IsEqualGUID( iid, &IID_IAgileObject ))
        *out = &impl->IAgileObject_iface;
    else if (IsEqualGUID( iid, &IID_IWeakReferenceSource ))
        *out = &impl->weak_reference_source.IWeakReferenceSource_iface;
    else if (IsEqualGUID( iid, &IID_IMFGetService )) /* only here: how our player gets at the media, native has something of its own */
        *out = &impl->IMFGetService_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IMediaSource2_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI source2_AddRef( IMediaSource2 *iface )
{
    struct media_source *impl = impl_from_IMediaSource2( iface );
    ULONG ref = weak_reference_strong_add_ref( &impl->weak_reference_source );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI source2_Release( IMediaSource2 *iface )
{
    struct media_source *impl = impl_from_IMediaSource2( iface );
    ULONG ref = weak_reference_strong_release( &impl->weak_reference_source );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        /* what opens it and the thread of its tasks have references, so nothing is under way */
        free_media( impl->media );
        if (impl->desc) IMFPresentationDescriptor_Release( impl->desc );
        media_content_clear( &impl->content );
        if (impl->binder) IMediaBinder_Release( impl->binder );
        if (impl->properties) IInspectable_Release( impl->properties );
        if (impl->item) IWeakReference_Release( impl->item );
        handler_list_clear( &impl->handlers );
        impl->cs.DebugInfo->Spare[0] = 0;
        DeleteCriticalSection( &impl->cs );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI source2_GetIids( IMediaSource2 *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI source2_GetRuntimeClassName( IMediaSource2 *iface, HSTRING *class_name )
{
    const WCHAR *name = RuntimeClass_Windows_Media_Core_MediaSource;
    return WindowsCreateString( name, wcslen( name ), class_name );
}

static HRESULT WINAPI source2_GetTrustLevel( IMediaSource2 *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI source2_add_OpenOperationCompleted( IMediaSource2 *iface, ITypedEventHandler_MediaSource_MediaSourceOpenOperationCompletedEventArgs *handler,
                                                          EventRegistrationToken *token )
{
    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );
    return handler_list_add( &impl_from_IMediaSource2( iface )->handlers, EVENT_OPEN_COMPLETED, handler, token );
}

static HRESULT WINAPI source2_remove_OpenOperationCompleted( IMediaSource2 *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return handler_list_remove( &impl_from_IMediaSource2( iface )->handlers, EVENT_OPEN_COMPLETED, token );
}

static HRESULT WINAPI source2_get_CustomProperties( IMediaSource2 *iface, IPropertySet **value )
{
    const WCHAR *name = RuntimeClass_Windows_Foundation_Collections_PropertySet;
    struct media_source *impl = impl_from_IMediaSource2( iface );
    IInspectable *properties;
    HSTRING str;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    *value = NULL;
    if (FAILED(hr = WindowsCreateString( name, wcslen( name ), &str ))) return hr;
    hr = RoActivateInstance( str, &properties );
    WindowsDeleteString( str );
    if (FAILED(hr)) return hr;

    EnterCriticalSection( &impl->cs );
    if (!impl->properties)
    {
        impl->properties = properties;
        properties = NULL;
    }
    LeaveCriticalSection( &impl->cs );
    if (properties) IInspectable_Release( properties );
    return IInspectable_QueryInterface( impl->properties, &IID_IPropertySet, (void **)value );
}

static HRESULT WINAPI source2_get_Duration( IMediaSource2 *iface, IReference_TimeSpan **value )
{
    struct media_source *impl = impl_from_IMediaSource2( iface );
    BOOL closed, has_duration;
    INT64 duration;

    TRACE( "iface %p, value %p.\n", iface, value );

    EnterCriticalSection( &impl->cs );
    closed = impl->closed;
    has_duration = impl->has_duration;
    duration = impl->duration;
    LeaveCriticalSection( &impl->cs );

    *value = NULL;
    if (closed) return MF_E_SHUTDOWN;
    return has_duration ? time_span_reference_create( duration, value ) : S_OK;
}

static HRESULT WINAPI source2_get_IsOpen( IMediaSource2 *iface, boolean *value )
{
    struct media_source *impl = impl_from_IMediaSource2( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    EnterCriticalSection( &impl->cs );
    *value = impl->state == MediaSourceState_Opened;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI source2_get_ExternalTimedTextSources( IMediaSource2 *iface, IInspectable **value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    *value = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI source2_get_ExternalTimedMetadataTracks( IMediaSource2 *iface, IInspectable **value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    *value = NULL;
    return E_NOTIMPL;
}

static const struct IMediaSource2Vtbl source2_vtbl =
{
    source2_QueryInterface,
    source2_AddRef,
    source2_Release,
    /* IInspectable methods */
    source2_GetIids,
    source2_GetRuntimeClassName,
    source2_GetTrustLevel,
    /* IMediaSource2 methods */
    source2_add_OpenOperationCompleted,
    source2_remove_OpenOperationCompleted,
    source2_get_CustomProperties,
    source2_get_Duration,
    source2_get_IsOpen,
    source2_get_ExternalTimedTextSources,
    source2_get_ExternalTimedMetadataTracks,
};

DEFINE_IINSPECTABLE( source3, IMediaSource3, struct media_source, IMediaSource2_iface )

static HRESULT WINAPI source3_add_StateChanged( IMediaSource3 *iface, ITypedEventHandler_MediaSource_MediaSourceStateChangedEventArgs *handler,
                                                EventRegistrationToken *token )
{
    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );
    return handler_list_add( &impl_from_IMediaSource3( iface )->handlers, EVENT_STATE_CHANGED, handler, token );
}

static HRESULT WINAPI source3_remove_StateChanged( IMediaSource3 *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return handler_list_remove( &impl_from_IMediaSource3( iface )->handlers, EVENT_STATE_CHANGED, token );
}

static HRESULT WINAPI source3_get_State( IMediaSource3 *iface, MediaSourceState *value )
{
    struct media_source *impl = impl_from_IMediaSource3( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    EnterCriticalSection( &impl->cs );
    *value = impl->state;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI source3_Reset( IMediaSource3 *iface )
{
    struct media_source *impl = impl_from_IMediaSource3( iface );
    struct media_content content = {0};
    IMFMediaSource *media = NULL;
    HRESULT hr = S_OK;

    TRACE( "iface %p.\n", iface );

    EnterCriticalSection( &impl->cs );
    if (impl->closed) hr = MF_E_SHUTDOWN;
    else if (!impl->opening) /* one that opens goes on with that */
    {
        media = impl->media;
        impl->media = NULL;
        impl->has_duration = FALSE;
        if (impl->binder) /* it is asked again */
        {
            content = impl->content;
            memset( &impl->content, 0, sizeof(impl->content) );
        }
        set_state( impl, MediaSourceState_Initial );
    }
    LeaveCriticalSection( &impl->cs );
    media_content_clear( &content );
    free_media( media );
    return hr;
}

static const struct IMediaSource3Vtbl source3_vtbl =
{
    source3_QueryInterface,
    source3_AddRef,
    source3_Release,
    /* IInspectable methods */
    source3_GetIids,
    source3_GetRuntimeClassName,
    source3_GetTrustLevel,
    /* IMediaSource3 methods */
    source3_add_StateChanged,
    source3_remove_StateChanged,
    source3_get_State,
    source3_Reset,
};

DEFINE_IINSPECTABLE( source4, IMediaSource4, struct media_source, IMediaSource2_iface )

/* there are no sources that are made from one of these three */
static HRESULT WINAPI source4_get_AdaptiveMediaSource( IMediaSource4 *iface, IInspectable **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = NULL;
    return S_OK;
}

static HRESULT WINAPI source4_get_MediaStreamSource( IMediaSource4 *iface, IInspectable **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = NULL;
    return S_OK;
}

static HRESULT WINAPI source4_get_MseStreamSource( IMediaSource4 *iface, IInspectable **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = NULL;
    return S_OK;
}

static HRESULT WINAPI source4_get_Uri( IMediaSource4 *iface, IUriRuntimeClass **value )
{
    struct media_source *impl = impl_from_IMediaSource4( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    EnterCriticalSection( &impl->cs );
    if ((*value = impl->content.uri)) IUriRuntimeClass_AddRef( *value );
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI source4_OpenAsync( IMediaSource4 *iface, IAsyncAction **operation )
{
    struct open_action *action;
    HRESULT hr;

    TRACE( "iface %p, operation %p.\n", iface, operation );

    *operation = NULL;
    if (SUCCEEDED(hr = source_open( impl_from_IMediaSource4( iface ), &action ))) *operation = &action->IAsyncAction_iface;
    return hr;
}

static const struct IMediaSource4Vtbl source4_vtbl =
{
    source4_QueryInterface,
    source4_AddRef,
    source4_Release,
    /* IInspectable methods */
    source4_GetIids,
    source4_GetRuntimeClassName,
    source4_GetTrustLevel,
    /* IMediaSource4 methods */
    source4_get_AdaptiveMediaSource,
    source4_get_MediaStreamSource,
    source4_get_MseStreamSource,
    source4_get_Uri,
    source4_OpenAsync,
};

DEFINE_IINSPECTABLE( source5, IMediaSource5, struct media_source, IMediaSource2_iface )

static HRESULT WINAPI source5_get_DownloadOperation( IMediaSource5 *iface, IInspectable **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = NULL;
    return S_OK;
}

static const struct IMediaSource5Vtbl source5_vtbl =
{
    source5_QueryInterface,
    source5_AddRef,
    source5_Release,
    /* IInspectable methods */
    source5_GetIids,
    source5_GetRuntimeClassName,
    source5_GetTrustLevel,
    /* IMediaSource5 methods */
    source5_get_DownloadOperation,
};

DEFINE_IINSPECTABLE( playback_source, IMediaPlaybackSource, struct media_source, IMediaSource2_iface )

static const struct IMediaPlaybackSourceVtbl playback_source_vtbl =
{
    playback_source_QueryInterface,
    playback_source_AddRef,
    playback_source_Release,
    /* IInspectable methods */
    playback_source_GetIids,
    playback_source_GetRuntimeClassName,
    playback_source_GetTrustLevel,
};

DEFINE_IINSPECTABLE( closable, IClosable, struct media_source, IMediaSource2_iface )

static HRESULT WINAPI closable_Close( IClosable *iface )
{
    struct media_source *impl = impl_from_IClosable( iface );
    struct open_action *action = NULL;
    IMFMediaSource *media = NULL;

    TRACE( "iface %p.\n", iface );

    EnterCriticalSection( &impl->cs );
    if (!impl->closed)
    {
        action = impl->action;
        impl->action = NULL;
        cancel_opening( impl );
        media = impl->media;
        impl->media = NULL;
        set_state( impl, MediaSourceState_Closed );
        impl->closed = TRUE;
    }
    LeaveCriticalSection( &impl->cs );
    free_media( media );
    if (action)
    {
        action_complete( action, Canceled, S_OK );
        IAsyncAction_Release( &action->IAsyncAction_iface );
    }
    return S_OK;
}

static const struct IClosableVtbl closable_vtbl =
{
    closable_QueryInterface,
    closable_AddRef,
    closable_Release,
    /* IInspectable methods */
    closable_GetIids,
    closable_GetRuntimeClassName,
    closable_GetTrustLevel,
    /* IClosable methods */
    closable_Close,
};

static inline struct media_source *impl_from_IAgileObject( IAgileObject *iface )
{
    return CONTAINING_RECORD( iface, struct media_source, IAgileObject_iface );
}

static HRESULT WINAPI agile_QueryInterface( IAgileObject *iface, REFIID iid, void **out )
{
    return IMediaSource2_QueryInterface( &impl_from_IAgileObject( iface )->IMediaSource2_iface, iid, out );
}

static ULONG WINAPI agile_AddRef( IAgileObject *iface )
{
    return IMediaSource2_AddRef( &impl_from_IAgileObject( iface )->IMediaSource2_iface );
}

static ULONG WINAPI agile_Release( IAgileObject *iface )
{
    return IMediaSource2_Release( &impl_from_IAgileObject( iface )->IMediaSource2_iface );
}

static const struct IAgileObjectVtbl agile_vtbl =
{
    agile_QueryInterface,
    agile_AddRef,
    agile_Release,
};

static inline struct media_source *impl_from_IMFGetService( IMFGetService *iface )
{
    return CONTAINING_RECORD( iface, struct media_source, IMFGetService_iface );
}

static HRESULT WINAPI service_QueryInterface( IMFGetService *iface, REFIID iid, void **out )
{
    return IMediaSource2_QueryInterface( &impl_from_IMFGetService( iface )->IMediaSource2_iface, iid, out );
}

static ULONG WINAPI service_AddRef( IMFGetService *iface )
{
    return IMediaSource2_AddRef( &impl_from_IMFGetService( iface )->IMediaSource2_iface );
}

static ULONG WINAPI service_Release( IMFGetService *iface )
{
    return IMediaSource2_Release( &impl_from_IMFGetService( iface )->IMediaSource2_iface );
}

/* Opens the source if it is not open, and waits for that. What it gives belongs to the caller, who shuts it down: everybody gets another one. */
static HRESULT WINAPI service_GetService( IMFGetService *iface, REFGUID service, REFIID iid, void **out )
{
    struct media_source *impl = impl_from_IMFGetService( iface );
    struct media_content content;
    IMFMediaSource *media = NULL;
    HRESULT hr = S_OK;
    UINT64 opening;

    TRACE( "iface %p, service %s, iid %s, out %p.\n", iface, debugstr_guid( service ), debugstr_guid( iid ), out );

    *out = NULL;
    if (!IsEqualGUID( service, &MF_MEDIASOURCE_SERVICE )) return MF_E_UNSUPPORTED_SERVICE;

    EnterCriticalSection( &impl->cs );
    /* It waits for the opening itself, not for the handlers that are told about it, nor for the program's action, which can be cancelled.
     * A handler of the source's events cannot wait for the opening, which comes after it. */
    while (!impl->closed && impl->state != MediaSourceState_Opened && impl->runner != GetCurrentThreadId())
    {
        if (!impl->opening && FAILED(hr = start_opening( impl ))) break;
        opening = impl->opening;
        impl->waiters++;
        while (impl->opening == opening) SleepConditionVariableCS( &impl->opening_cv, &impl->cs, INFINITE );
        impl->waiters--;
        /* if the program has reset it since, it is opened once more */
        if (impl->state == MediaSourceState_Failed)
        {
            hr = impl->open_hr;
            break;
        }
    }
    if (impl->closed) hr = MF_E_SHUTDOWN;
    if (SUCCEEDED(hr))
    {
        media = impl->media;
        impl->media = NULL;
        media_content_copy( &content, &impl->content );
    }
    LeaveCriticalSection( &impl->cs );
    if (FAILED(hr)) return hr;

    if (!media) hr = create_media( &content, &media );
    media_content_clear( &content );
    if (FAILED(hr)) return hr;
    if (FAILED(hr = IMFMediaSource_QueryInterface( media, iid, out ))) free_media( media );
    else IMFMediaSource_Release( media );
    return hr;
}

static const struct IMFGetServiceVtbl service_vtbl =
{
    service_QueryInterface,
    service_AddRef,
    service_Release,
    service_GetService,
};

HRESULT media_source_set_item( IMediaSource2 *iface, IWeakReference *item )
{
    struct media_source *impl = impl_from_IMediaSource2( iface );
    IWeakReference *old = NULL;
    IInspectable *object = NULL;
    HRESULT hr = S_OK;

    if (iface->lpVtbl != &source2_vtbl) return E_INVALIDARG;

    EnterCriticalSection( &impl->cs );
    if (impl->closed) hr = MF_E_SHUTDOWN;
    else if (impl->item && SUCCEEDED(IWeakReference_Resolve( impl->item, &IID_IInspectable, &object )) && object) hr = MF_E_UNEXPECTED;
    else
    {
        old = impl->item;
        impl->item = item;
        IWeakReference_AddRef( impl->item );
    }
    LeaveCriticalSection( &impl->cs );
    /* perhaps the last one, and that releases a source */
    if (object) IInspectable_Release( object );
    if (old) IWeakReference_Release( old );
    return hr;
}

HRESULT media_source_get_descriptor( IMediaSource2 *iface, IMFPresentationDescriptor **desc )
{
    struct media_source *impl = impl_from_IMediaSource2( iface );

    *desc = NULL;
    if (iface->lpVtbl != &source2_vtbl) return E_INVALIDARG;

    EnterCriticalSection( &impl->cs );
    if (impl->state == MediaSourceState_Opened && (*desc = impl->desc)) IMFPresentationDescriptor_AddRef( *desc );
    LeaveCriticalSection( &impl->cs );
    return *desc ? S_OK : MF_E_UNEXPECTED;
}

HRESULT media_source_get_item( IMediaSource2 *iface, IMediaPlaybackItem **item )
{
    struct media_source *impl = impl_from_IMediaSource2( iface );
    IWeakReference *reference;
    HRESULT hr;

    *item = NULL;
    if (iface->lpVtbl != &source2_vtbl) return E_INVALIDARG;

    EnterCriticalSection( &impl->cs );
    if ((reference = impl->item)) IWeakReference_AddRef( reference );
    LeaveCriticalSection( &impl->cs );
    if (!reference) return S_OK;
    hr = IWeakReference_Resolve( reference, &IID_IMediaPlaybackItem, (IInspectable **)item );
    IWeakReference_Release( reference );
    return hr;
}

static HRESULT source_create( struct media_source **out )
{
    struct media_source *impl;
    HRESULT hr;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    if (FAILED(hr = weak_reference_source_init( &impl->weak_reference_source, (IUnknown *)&impl->IMediaSource2_iface )))
    {
        free( impl );
        return hr;
    }
    impl->IMediaSource2_iface.lpVtbl = &source2_vtbl;
    impl->IMediaSource3_iface.lpVtbl = &source3_vtbl;
    impl->IMediaSource4_iface.lpVtbl = &source4_vtbl;
    impl->IMediaSource5_iface.lpVtbl = &source5_vtbl;
    impl->IMediaPlaybackSource_iface.lpVtbl = &playback_source_vtbl;
    impl->IClosable_iface.lpVtbl = &closable_vtbl;
    impl->IAgileObject_iface.lpVtbl = &agile_vtbl;
    impl->IMFGetService_iface.lpVtbl = &service_vtbl;
    list_init( &impl->tasks );
    InitializeConditionVariable( &impl->opening_cv );
    InitializeCriticalSectionEx( &impl->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    impl->cs.DebugInfo->Spare[0] = (DWORD_PTR)( __FILE__ ": media_source.cs" );
    *out = impl;
    return S_OK;
}

struct source_statics
{
    IActivationFactory IActivationFactory_iface;
    IMediaSourceStatics IMediaSourceStatics_iface;
    IMediaSourceStatics2 IMediaSourceStatics2_iface;
    IMediaSourceStatics3 IMediaSourceStatics3_iface;
    IMediaSourceStatics4 IMediaSourceStatics4_iface;
    LONG ref;
};

static inline struct source_statics *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct source_statics, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct source_statics *impl = impl_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IActivationFactory ))
        *out = &impl->IActivationFactory_iface;
    else if (IsEqualGUID( iid, &IID_IMediaSourceStatics ))
        *out = &impl->IMediaSourceStatics_iface;
    else if (IsEqualGUID( iid, &IID_IMediaSourceStatics2 ))
        *out = &impl->IMediaSourceStatics2_iface;
    else if (IsEqualGUID( iid, &IID_IMediaSourceStatics3 ))
        *out = &impl->IMediaSourceStatics3_iface;
    else if (IsEqualGUID( iid, &IID_IMediaSourceStatics4 ))
        *out = &impl->IMediaSourceStatics4_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IActivationFactory_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    struct source_statics *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    struct source_statics *impl = impl_from_IActivationFactory( iface );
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
    TRACE( "iface %p, instance %p.\n", iface, instance );
    *instance = NULL;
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

static HRESULT not_implemented( const char *what, void *object, IMediaSource2 **value )
{
    *value = NULL;
    if (!object) return E_INVALIDARG;
    FIXME( "%s %p: not implemented.\n", what, object );
    return E_NOTIMPL;
}

DEFINE_IINSPECTABLE( statics, IMediaSourceStatics, struct source_statics, IActivationFactory_iface )

static HRESULT WINAPI statics_CreateFromAdaptiveMediaSource( IMediaSourceStatics *iface, IInspectable *source, IMediaSource2 **value )
{
    return not_implemented( "AdaptiveMediaSource", source, value );
}

static HRESULT WINAPI statics_CreateFromMediaStreamSource( IMediaSourceStatics *iface, IInspectable *source, IMediaSource2 **value )
{
    return not_implemented( "MediaStreamSource", source, value );
}

static HRESULT WINAPI statics_CreateFromMseStreamSource( IMediaSourceStatics *iface, IInspectable *source, IMediaSource2 **value )
{
    return not_implemented( "MseStreamSource", source, value );
}

static HRESULT WINAPI statics_CreateFromIMediaSource( IMediaSourceStatics *iface, IMediaSource *source, IMediaSource2 **value )
{
    return not_implemented( "IMediaSource", source, value );
}

static HRESULT WINAPI statics_CreateFromStreamReference( IMediaSourceStatics *iface, IRandomAccessStreamReference *stream, HSTRING content_type, IMediaSource2 **value )
{
    struct media_source *impl;
    HRESULT hr;

    TRACE( "iface %p, stream %p, content_type %s, value %p.\n", iface, stream, debugstr_hstring( content_type ), value );

    *value = NULL;
    if (!stream) return E_INVALIDARG;
    if (FAILED(hr = source_create( &impl ))) return hr;
    impl->content.reference = stream;
    IRandomAccessStreamReference_AddRef( stream );
    if (FAILED(hr = WindowsDuplicateString( content_type, &impl->content.type )))
    {
        IMediaSource2_Release( &impl->IMediaSource2_iface );
        return hr;
    }
    *value = &impl->IMediaSource2_iface;
    return S_OK;
}

static HRESULT WINAPI statics_CreateFromStorageFile( IMediaSourceStatics *iface, IStorageFile *file, IMediaSource2 **value )
{
    struct media_source *impl;
    HRESULT hr;

    TRACE( "iface %p, file %p, value %p.\n", iface, file, value );

    *value = NULL;
    if (!file) return E_INVALIDARG;
    if (FAILED(hr = source_create( &impl ))) return hr;
    if (FAILED(hr = media_content_set_file( &impl->content, file )))
    {
        IMediaSource2_Release( &impl->IMediaSource2_iface );
        return hr;
    }
    *value = &impl->IMediaSource2_iface;
    return S_OK;
}

static HRESULT WINAPI statics_CreateFromStream( IMediaSourceStatics *iface, IRandomAccessStream *stream, HSTRING content_type, IMediaSource2 **value )
{
    struct media_source *impl;
    HRESULT hr;

    TRACE( "iface %p, stream %p, content_type %s, value %p.\n", iface, stream, debugstr_hstring( content_type ), value );

    *value = NULL;
    if (!stream) return E_INVALIDARG;
    if (FAILED(hr = source_create( &impl ))) return hr;
    impl->content.stream = stream;
    IRandomAccessStream_AddRef( stream );
    if (FAILED(hr = WindowsDuplicateString( content_type, &impl->content.type )))
    {
        IMediaSource2_Release( &impl->IMediaSource2_iface );
        return hr;
    }
    *value = &impl->IMediaSource2_iface;
    return S_OK;
}

static HRESULT WINAPI statics_CreateFromUri( IMediaSourceStatics *iface, IUriRuntimeClass *uri, IMediaSource2 **value )
{
    struct media_source *impl;
    HRESULT hr;

    TRACE( "iface %p, uri %p, value %p.\n", iface, uri, value );

    *value = NULL;
    if (!uri) return E_INVALIDARG;
    if (FAILED(hr = source_create( &impl ))) return hr;
    impl->content.uri = uri;
    IUriRuntimeClass_AddRef( uri );
    *value = &impl->IMediaSource2_iface;
    return S_OK;
}

static const struct IMediaSourceStaticsVtbl statics_vtbl =
{
    statics_QueryInterface,
    statics_AddRef,
    statics_Release,
    /* IInspectable methods */
    statics_GetIids,
    statics_GetRuntimeClassName,
    statics_GetTrustLevel,
    /* IMediaSourceStatics methods */
    statics_CreateFromAdaptiveMediaSource,
    statics_CreateFromMediaStreamSource,
    statics_CreateFromMseStreamSource,
    statics_CreateFromIMediaSource,
    statics_CreateFromStorageFile,
    statics_CreateFromStream,
    statics_CreateFromStreamReference,
    statics_CreateFromUri,
};

DEFINE_IINSPECTABLE( statics2, IMediaSourceStatics2, struct source_statics, IActivationFactory_iface )

static HRESULT WINAPI statics2_CreateFromMediaBinder( IMediaSourceStatics2 *iface, IMediaBinder *binder, IMediaSource2 **value )
{
    struct media_source *impl;
    HRESULT hr;

    TRACE( "iface %p, binder %p, value %p.\n", iface, binder, value );

    *value = NULL;
    if (!binder) return E_INVALIDARG;
    if (FAILED(hr = source_create( &impl ))) return hr;
    if (FAILED(hr = media_binder_set_source( binder, impl->weak_reference_source.weak_reference )))
    {
        IMediaSource2_Release( &impl->IMediaSource2_iface );
        return hr;
    }
    impl->binder = binder;
    IMediaBinder_AddRef( binder );
    *value = &impl->IMediaSource2_iface;
    return S_OK;
}

static const struct IMediaSourceStatics2Vtbl statics2_vtbl =
{
    statics2_QueryInterface,
    statics2_AddRef,
    statics2_Release,
    /* IInspectable methods */
    statics2_GetIids,
    statics2_GetRuntimeClassName,
    statics2_GetTrustLevel,
    /* IMediaSourceStatics2 methods */
    statics2_CreateFromMediaBinder,
};

DEFINE_IINSPECTABLE( statics3, IMediaSourceStatics3, struct source_statics, IActivationFactory_iface )

static HRESULT WINAPI statics3_CreateFromMediaFrameSource( IMediaSourceStatics3 *iface, IInspectable *source, IMediaSource2 **value )
{
    return not_implemented( "MediaFrameSource", source, value );
}

static const struct IMediaSourceStatics3Vtbl statics3_vtbl =
{
    statics3_QueryInterface,
    statics3_AddRef,
    statics3_Release,
    /* IInspectable methods */
    statics3_GetIids,
    statics3_GetRuntimeClassName,
    statics3_GetTrustLevel,
    /* IMediaSourceStatics3 methods */
    statics3_CreateFromMediaFrameSource,
};

DEFINE_IINSPECTABLE( statics4, IMediaSourceStatics4, struct source_statics, IActivationFactory_iface )

static HRESULT WINAPI statics4_CreateFromDownloadOperation( IMediaSourceStatics4 *iface, IInspectable *operation, IMediaSource2 **value )
{
    return not_implemented( "DownloadOperation", operation, value );
}

static const struct IMediaSourceStatics4Vtbl statics4_vtbl =
{
    statics4_QueryInterface,
    statics4_AddRef,
    statics4_Release,
    /* IInspectable methods */
    statics4_GetIids,
    statics4_GetRuntimeClassName,
    statics4_GetTrustLevel,
    /* IMediaSourceStatics4 methods */
    statics4_CreateFromDownloadOperation,
};

static struct source_statics source_statics =
{
    {&factory_vtbl},
    {&statics_vtbl},
    {&statics2_vtbl},
    {&statics3_vtbl},
    {&statics4_vtbl},
    1,
};

IActivationFactory *media_source_factory = &source_statics.IActivationFactory_iface;

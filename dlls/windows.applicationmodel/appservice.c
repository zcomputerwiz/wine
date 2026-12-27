/* Windows.ApplicationModel.AppService (WineExplorer UWP)
 *
 * An application service is a service another application (or a background task of the same package) offers to its
 * callers. Both ends talk through the app-service broker (appservice_link.c; WineExplorer docs/uwp/APP_SERVICES.md):
 * OpenAsync asks the broker for the service, SendMessageAsync sends a ValueSet (wine/appservice_valueset.h) and waits
 * for the other end's SendResponseAsync, RequestReceived and ServiceClosed are raised on threadpool threads, never on
 * the caller's thread. The provider's end comes from WexAppServiceHost (wine/appservice_host.h) until background
 * activation raises it.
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

#include "appservice_private.h"
#include "asyncinfo.h"
#include "roerrorapi.h"
#include "wine/appservice_valueset.h"
#include "wine/debug.h"
#include "wine/weakref.h"

WINE_DEFAULT_DEBUG_CHANNEL(model);

/* ---- asynchronous operations ---- */

/* An operation finished later, from a threadpool thread (impl_type##_finish), or at once. Its Completed handler runs
 * once: from finish when it was set before, from put_Completed when it is set after. */
#define DEFINE_OPERATION( impl_type, iface_type, handler_type, result_type, copy_result, release_result, class_name )  \
struct impl_type                                                                                                    \
{                                                                                                                   \
    iface_type iface_type##_iface;                                                                                  \
    IAsyncInfo IAsyncInfo_iface;                                                                                    \
    LONG ref;                                                                                                       \
    SRWLOCK lock;                                                                                                   \
    handler_type *handler;                                                                                          \
    AsyncStatus status;                                                                                             \
    UINT32 id;                                                                                                      \
    result_type value;                                                                                              \
};                                                                                                                  \
static inline struct impl_type *impl_type##_from_op( iface_type *iface )                                            \
{                                                                                                                   \
    return CONTAINING_RECORD( iface, struct impl_type, iface_type##_iface );                                        \
}                                                                                                                   \
static inline struct impl_type *impl_type##_from_info( IAsyncInfo *iface )                                          \
{                                                                                                                   \
    return CONTAINING_RECORD( iface, struct impl_type, IAsyncInfo_iface );                                          \
}                                                                                                                   \
static HRESULT WINAPI impl_type##_QueryInterface( iface_type *iface, REFIID iid, void **out )                       \
{                                                                                                                   \
    struct impl_type *impl = impl_type##_from_op( iface );                                                          \
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||                               \
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_##iface_type ))                             \
        *out = &impl->iface_type##_iface;                                                                           \
    else if (IsEqualGUID( iid, &IID_IAsyncInfo )) *out = &impl->IAsyncInfo_iface;                                   \
    else { *out = NULL; return E_NOINTERFACE; }                                                                     \
    IUnknown_AddRef( (IUnknown *)*out );                                                                            \
    return S_OK;                                                                                                    \
}                                                                                                                   \
static ULONG WINAPI impl_type##_AddRef( iface_type *iface )                                                         \
{                                                                                                                   \
    return InterlockedIncrement( &impl_type##_from_op( iface )->ref );                                              \
}                                                                                                                   \
static ULONG WINAPI impl_type##_Release( iface_type *iface )                                                        \
{                                                                                                                   \
    struct impl_type *impl = impl_type##_from_op( iface );                                                          \
    ULONG ref = InterlockedDecrement( &impl->ref );                                                                 \
    if (!ref)                                                                                                       \
    {                                                                                                               \
        if (impl->handler) IUnknown_Release( (IUnknown *)impl->handler );                                           \
        release_result( impl->value );                                                                              \
        free( impl );                                                                                               \
    }                                                                                                               \
    return ref;                                                                                                     \
}                                                                                                                   \
static HRESULT WINAPI impl_type##_GetIids( iface_type *iface, ULONG *count, IID **iids )                            \
{                                                                                                                   \
    IID *list;                                                                                                      \
    if (!(list = CoTaskMemAlloc( 2 * sizeof(*list) ))) return E_OUTOFMEMORY;                                        \
    list[0] = IID_##iface_type;                                                                                     \
    list[1] = IID_IAsyncInfo;                                                                                       \
    *count = 2;                                                                                                     \
    *iids = list;                                                                                                   \
    return S_OK;                                                                                                    \
}                                                                                                                   \
static HRESULT WINAPI impl_type##_GetRuntimeClassName( iface_type *iface, HSTRING *name )                           \
{                                                                                                                   \
    return WindowsCreateString( class_name, ARRAY_SIZE(class_name) - 1, name );                                     \
}                                                                                                                   \
static HRESULT WINAPI impl_type##_GetTrustLevel( iface_type *iface, TrustLevel *level )                             \
{                                                                                                                   \
    *level = BaseTrust;                                                                                             \
    return S_OK;                                                                                                    \
}                                                                                                                   \
static HRESULT WINAPI impl_type##_put_Completed( iface_type *iface, handler_type *handler )                         \
{                                                                                                                   \
    struct impl_type *impl = impl_type##_from_op( iface );                                                          \
    AsyncStatus status;                                                                                             \
    TRACE( "iface %p, handler %p.\n", iface, handler );                                                             \
    if (!handler) return E_INVALIDARG;                                                                              \
    AcquireSRWLockExclusive( &impl->lock );                                                                         \
    if (impl->handler) { ReleaseSRWLockExclusive( &impl->lock ); return E_ILLEGAL_DELEGATE_ASSIGNMENT; }            \
    impl->handler = handler;                                                                                        \
    IUnknown_AddRef( (IUnknown *)handler );                                                                         \
    status = impl->status;                                                                                          \
    ReleaseSRWLockExclusive( &impl->lock );                                                                         \
    if (status != Started) handler_type##_Invoke( handler, iface, status );                                         \
    return S_OK;                                                                                                    \
}                                                                                                                   \
static HRESULT WINAPI impl_type##_get_Completed( iface_type *iface, handler_type **handler )                        \
{                                                                                                                   \
    struct impl_type *impl = impl_type##_from_op( iface );                                                          \
    AcquireSRWLockExclusive( &impl->lock );                                                                         \
    if ((*handler = impl->handler)) IUnknown_AddRef( (IUnknown *)*handler );                                        \
    ReleaseSRWLockExclusive( &impl->lock );                                                                         \
    return S_OK;                                                                                                    \
}                                                                                                                   \
static HRESULT WINAPI impl_type##_GetResults( iface_type *iface, result_type *results )                             \
{                                                                                                                   \
    struct impl_type *impl = impl_type##_from_op( iface );                                                          \
    HRESULT hr = S_OK;                                                                                              \
    TRACE( "iface %p, results %p.\n", iface, results );                                                             \
    AcquireSRWLockExclusive( &impl->lock );                                                                         \
    if (impl->status == Completed) copy_result( results, impl->value );                                             \
    else hr = impl->status == Canceled ? E_ILLEGAL_STATE_CHANGE : E_ILLEGAL_METHOD_CALL;                            \
    ReleaseSRWLockExclusive( &impl->lock );                                                                         \
    return hr;                                                                                                      \
}                                                                                                                   \
static const struct iface_type##Vtbl impl_type##_vtbl =                                                             \
{                                                                                                                   \
    impl_type##_QueryInterface,                                                                                     \
    impl_type##_AddRef,                                                                                             \
    impl_type##_Release,                                                                                            \
    impl_type##_GetIids,                                                                                            \
    impl_type##_GetRuntimeClassName,                                                                                \
    impl_type##_GetTrustLevel,                                                                                      \
    impl_type##_put_Completed,                                                                                      \
    impl_type##_get_Completed,                                                                                      \
    impl_type##_GetResults,                                                                                         \
};                                                                                                                  \
static HRESULT WINAPI impl_type##_info_QueryInterface( IAsyncInfo *iface, REFIID iid, void **out )                  \
{                                                                                                                   \
    return impl_type##_QueryInterface( &impl_type##_from_info( iface )->iface_type##_iface, iid, out );             \
}                                                                                                                   \
static ULONG WINAPI impl_type##_info_AddRef( IAsyncInfo *iface )                                                    \
{                                                                                                                   \
    return impl_type##_AddRef( &impl_type##_from_info( iface )->iface_type##_iface );                               \
}                                                                                                                   \
static ULONG WINAPI impl_type##_info_Release( IAsyncInfo *iface )                                                   \
{                                                                                                                   \
    return impl_type##_Release( &impl_type##_from_info( iface )->iface_type##_iface );                               \
}                                                                                                                   \
static HRESULT WINAPI impl_type##_info_GetIids( IAsyncInfo *iface, ULONG *count, IID **iids )                       \
{                                                                                                                   \
    return impl_type##_GetIids( &impl_type##_from_info( iface )->iface_type##_iface, count, iids );                 \
}                                                                                                                   \
static HRESULT WINAPI impl_type##_info_GetRuntimeClassName( IAsyncInfo *iface, HSTRING *name )                      \
{                                                                                                                   \
    return impl_type##_GetRuntimeClassName( &impl_type##_from_info( iface )->iface_type##_iface, name );            \
}                                                                                                                   \
static HRESULT WINAPI impl_type##_info_GetTrustLevel( IAsyncInfo *iface, TrustLevel *level )                        \
{                                                                                                                   \
    *level = BaseTrust;                                                                                             \
    return S_OK;                                                                                                    \
}                                                                                                                   \
static HRESULT WINAPI impl_type##_info_get_Id( IAsyncInfo *iface, UINT32 *id )                                      \
{                                                                                                                   \
    *id = impl_type##_from_info( iface )->id;                                                                       \
    return S_OK;                                                                                                    \
}                                                                                                                   \
static HRESULT WINAPI impl_type##_info_get_Status( IAsyncInfo *iface, AsyncStatus *status )                         \
{                                                                                                                   \
    struct impl_type *impl = impl_type##_from_info( iface );                                                        \
    AcquireSRWLockExclusive( &impl->lock );                                                                         \
    *status = impl->status;                                                                                         \
    ReleaseSRWLockExclusive( &impl->lock );                                                                         \
    return S_OK;                                                                                                    \
}                                                                                                                   \
static HRESULT WINAPI impl_type##_info_get_ErrorCode( IAsyncInfo *iface, HRESULT *code )                            \
{                                                                                                                   \
    struct impl_type *impl = impl_type##_from_info( iface );                                                        \
    AcquireSRWLockExclusive( &impl->lock );                                                                         \
    *code = impl->status == Canceled ? HRESULT_FROM_WIN32( ERROR_CANCELLED ) : S_OK;                                \
    ReleaseSRWLockExclusive( &impl->lock );                                                                         \
    return S_OK;                                                                                                    \
}                                                                                                                   \
static HRESULT WINAPI impl_type##_info_Cancel( IAsyncInfo *iface )                                                  \
{                                                                                                                   \
    struct impl_type *impl = impl_type##_from_info( iface );                                                        \
    handler_type *handler = NULL;                                                                                   \
    AcquireSRWLockExclusive( &impl->lock );                                                                         \
    if (impl->status == Started)                                                                                    \
    {                                                                                                               \
        impl->status = Canceled;                                                                                    \
        if ((handler = impl->handler)) IUnknown_AddRef( (IUnknown *)handler );                                      \
    }                                                                                                               \
    ReleaseSRWLockExclusive( &impl->lock );                                                                         \
    if (handler)                                                                                                    \
    {                                                                                                               \
        handler_type##_Invoke( handler, &impl->iface_type##_iface, Canceled );                                      \
        IUnknown_Release( (IUnknown *)handler );                                                                    \
    }                                                                                                               \
    return S_OK;                                                                                                    \
}                                                                                                                   \
static HRESULT WINAPI impl_type##_info_Close( IAsyncInfo *iface )                                                   \
{                                                                                                                   \
    return S_OK;                                                                                                    \
}                                                                                                                   \
static const struct IAsyncInfoVtbl impl_type##_info_vtbl =                                                          \
{                                                                                                                   \
    impl_type##_info_QueryInterface,                                                                                \
    impl_type##_info_AddRef,                                                                                        \
    impl_type##_info_Release,                                                                                       \
    impl_type##_info_GetIids,                                                                                       \
    impl_type##_info_GetRuntimeClassName,                                                                           \
    impl_type##_info_GetTrustLevel,                                                                                 \
    impl_type##_info_get_Id,                                                                                        \
    impl_type##_info_get_Status,                                                                                    \
    impl_type##_info_get_ErrorCode,                                                                                 \
    impl_type##_info_Cancel,                                                                                        \
    impl_type##_info_Close,                                                                                         \
};                                                                                                                  \
static HRESULT impl_type##_create( iface_type **out )                                                               \
{                                                                                                                   \
    static LONG next_id;                                                                                            \
    struct impl_type *impl;                                                                                         \
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;                                                 \
    impl->iface_type##_iface.lpVtbl = &impl_type##_vtbl;                                                            \
    impl->IAsyncInfo_iface.lpVtbl = &impl_type##_info_vtbl;                                                         \
    impl->ref = 1;                                                                                                  \
    impl->status = Started;                                                                                         \
    impl->id = InterlockedIncrement( &next_id );                                                                    \
    InitializeSRWLock( &impl->lock );                                                                               \
    *out = &impl->iface_type##_iface;                                                                               \
    return S_OK;                                                                                                    \
}                                                                                                                   \
/* the result: the operation takes a copy of value (a canceled operation drops it) */                               \
static void impl_type##_finish( iface_type *iface, result_type value )                                              \
{                                                                                                                   \
    struct impl_type *impl = impl_type##_from_op( iface );                                                          \
    handler_type *handler = NULL;                                                                                   \
    AcquireSRWLockExclusive( &impl->lock );                                                                         \
    if (impl->status == Started)                                                                                    \
    {                                                                                                               \
        copy_result( &impl->value, value );                                                                         \
        impl->status = Completed;                                                                                   \
        if ((handler = impl->handler)) IUnknown_AddRef( (IUnknown *)handler );                                      \
    }                                                                                                               \
    ReleaseSRWLockExclusive( &impl->lock );                                                                         \
    if (handler)                                                                                                    \
    {                                                                                                               \
        handler_type##_Invoke( handler, iface, Completed );                                                         \
        IUnknown_Release( (IUnknown *)handler );                                                                    \
    }                                                                                                               \
}

#define COPY_VALUE( dest, src ) (*(dest) = (src))
#define NO_RELEASE( value ) ((void)(value))
#define COPY_INTERFACE( dest, src ) do { if ((*(dest) = (src))) IUnknown_AddRef( (IUnknown *)(src) ); } while (0)
#define RELEASE_INTERFACE( value ) do { if (value) IUnknown_Release( (IUnknown *)(value) ); } while (0)

DEFINE_OPERATION( status_operation, IAsyncOperation_AppServiceConnectionStatus,
                  IAsyncOperationCompletedHandler_AppServiceConnectionStatus, AppServiceConnectionStatus,
                  COPY_VALUE, NO_RELEASE,
                  L"Windows.Foundation.IAsyncOperation`1<Windows.ApplicationModel.AppService.AppServiceConnectionStatus>" )

DEFINE_OPERATION( response_operation, IAsyncOperation_AppServiceResponse,
                  IAsyncOperationCompletedHandler_AppServiceResponse, IAppServiceResponse *,
                  COPY_INTERFACE, RELEASE_INTERFACE,
                  L"Windows.Foundation.IAsyncOperation`1<Windows.ApplicationModel.AppService.AppServiceResponse>" )

DEFINE_OPERATION( response_status_operation, IAsyncOperation_AppServiceResponseStatus,
                  IAsyncOperationCompletedHandler_AppServiceResponseStatus, AppServiceResponseStatus,
                  COPY_VALUE, NO_RELEASE,
                  L"Windows.Foundation.IAsyncOperation`1<Windows.ApplicationModel.AppService.AppServiceResponseStatus>" )

static BOOL run_async( PTP_SIMPLE_CALLBACK callback, void *context )
{
    if (TrySubmitThreadpoolCallback( callback, context, NULL )) return TRUE;
    ERR( "cannot queue the operation: %lu\n", GetLastError() );
    return FALSE;
}

/* a message as the application sees it: the decoded ValueSet, an empty one for an empty payload */
static HRESULT decode_message( const BYTE *data, SIZE_T size, IPropertySet **out )
{
    IInspectable *value = NULL;
    HSTRING name;
    HRESULT hr;

    *out = NULL;
    if (size) hr = appservice_vs_decode( data, size, &value );
    else
    {
        if (FAILED(hr = WindowsCreateString( L"Windows.Foundation.Collections.ValueSet",
                                             ARRAY_SIZE(L"Windows.Foundation.Collections.ValueSet") - 1, &name )))
            return hr;
        hr = RoActivateInstance( name, &value );
        WindowsDeleteString( name );
    }
    if (FAILED(hr)) return hr;
    hr = IInspectable_QueryInterface( value, &IID_IPropertySet, (void **)out );
    IInspectable_Release( value );
    return hr;
}

/* ---- event handlers ---- */

struct handler_entry
{
    struct list entry;
    INT64       token;
    IUnknown   *handler;
};

struct handlers
{
    struct list list;
};

static HRESULT handlers_add( struct handlers *handlers, IUnknown *handler, EventRegistrationToken *token )
{
    static LONG64 next_token;
    struct handler_entry *entry;

    if (!handler) return E_INVALIDARG;
    if (!(entry = calloc( 1, sizeof(*entry) ))) return E_OUTOFMEMORY;
    entry->token = token->value = InterlockedIncrement64( &next_token );
    entry->handler = handler;
    IUnknown_AddRef( handler );
    EnterCriticalSection( &as_cs );
    list_add_tail( &handlers->list, &entry->entry );
    LeaveCriticalSection( &as_cs );
    return S_OK;
}

static HRESULT handlers_remove( struct handlers *handlers, EventRegistrationToken token )
{
    struct handler_entry *entry, *found = NULL;

    EnterCriticalSection( &as_cs );
    LIST_FOR_EACH_ENTRY( entry, &handlers->list, struct handler_entry, entry )
        if (entry->token == token.value) { found = entry; list_remove( &entry->entry ); break; }
    LeaveCriticalSection( &as_cs );
    if (!found) return S_OK;
    IUnknown_Release( found->handler );
    free( found );
    return S_OK;
}

/* the handlers to call, each with a reference (free() the array) */
static IUnknown **handlers_snapshot( struct handlers *handlers, UINT32 *count )
{
    struct handler_entry *entry;
    IUnknown **list;
    UINT32 n = 0;

    EnterCriticalSection( &as_cs );
    *count = list_count( &handlers->list );
    if ((list = calloc( *count ? *count : 1, sizeof(*list) )))
        LIST_FOR_EACH_ENTRY( entry, &handlers->list, struct handler_entry, entry )
        {
            list[n++] = entry->handler;
            IUnknown_AddRef( entry->handler );
        }
    LeaveCriticalSection( &as_cs );
    *count = list ? n : 0;
    return list;
}

static void handlers_clear( struct handlers *handlers )
{
    struct handler_entry *entry, *next;

    LIST_FOR_EACH_ENTRY_SAFE( entry, next, &handlers->list, struct handler_entry, entry )
    {
        IUnknown_Release( entry->handler );
        free( entry );
    }
    list_init( &handlers->list );
}

/* ---- AppServiceResponse ---- */

struct response
{
    IAppServiceResponse IAppServiceResponse_iface;
    LONG ref;
    AppServiceResponseStatus status;
    IPropertySet *message;
};

static inline struct response *impl_from_IAppServiceResponse( IAppServiceResponse *iface )
{
    return CONTAINING_RECORD( iface, struct response, IAppServiceResponse_iface );
}

static HRESULT WINAPI response_QueryInterface( IAppServiceResponse *iface, REFIID iid, void **out )
{
    struct response *impl = impl_from_IAppServiceResponse( iface );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IAppServiceResponse ))
    {
        *out = &impl->IAppServiceResponse_iface;
        IUnknown_AddRef( (IUnknown *)*out );
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI response_AddRef( IAppServiceResponse *iface )
{
    return InterlockedIncrement( &impl_from_IAppServiceResponse( iface )->ref );
}

static ULONG WINAPI response_Release( IAppServiceResponse *iface )
{
    struct response *impl = impl_from_IAppServiceResponse( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        if (impl->message) IPropertySet_Release( impl->message );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI response_GetIids( IAppServiceResponse *iface, ULONG *count, IID **iids )
{
    IID *list;

    if (!(list = CoTaskMemAlloc( sizeof(*list) ))) return E_OUTOFMEMORY;
    *list = IID_IAppServiceResponse;
    *count = 1;
    *iids = list;
    return S_OK;
}

static HRESULT WINAPI response_GetRuntimeClassName( IAppServiceResponse *iface, HSTRING *name )
{
    return WindowsCreateString( L"Windows.ApplicationModel.AppService.AppServiceResponse",
                                ARRAY_SIZE(L"Windows.ApplicationModel.AppService.AppServiceResponse") - 1, name );
}

static HRESULT WINAPI response_GetTrustLevel( IAppServiceResponse *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI response_get_Message( IAppServiceResponse *iface, IPropertySet **value )
{
    struct response *impl = impl_from_IAppServiceResponse( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    if ((*value = impl->message)) IPropertySet_AddRef( *value );
    return S_OK;
}

static HRESULT WINAPI response_get_Status( IAppServiceResponse *iface, AppServiceResponseStatus *value )
{
    *value = impl_from_IAppServiceResponse( iface )->status;
    return S_OK;
}

static const struct IAppServiceResponseVtbl response_vtbl =
{
    response_QueryInterface,
    response_AddRef,
    response_Release,
    response_GetIids,
    response_GetRuntimeClassName,
    response_GetTrustLevel,
    response_get_Message,
    response_get_Status,
};

static HRESULT response_create( AppServiceResponseStatus status, IPropertySet *message, IAppServiceResponse **out )
{
    struct response *impl;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IAppServiceResponse_iface.lpVtbl = &response_vtbl;
    impl->ref = 1;
    impl->status = status;
    if ((impl->message = message)) IPropertySet_AddRef( message );
    *out = &impl->IAppServiceResponse_iface;
    return S_OK;
}

/* ---- AppServiceConnection ---- */

struct connection
{
    IAppServiceConnection IAppServiceConnection_iface;
    IClosable IClosable_iface;
    struct weak_reference_source weak_source;
    HSTRING service_name;
    HSTRING family_name;
    struct as_end end;
    struct handlers request_handlers;
    struct handlers closed_handlers;
};

static inline struct connection *impl_from_IAppServiceConnection( IAppServiceConnection *iface )
{
    return CONTAINING_RECORD( iface, struct connection, IAppServiceConnection_iface );
}

static inline struct connection *impl_from_IClosable( IClosable *iface )
{
    return CONTAINING_RECORD( iface, struct connection, IClosable_iface );
}

/* ---- AppServiceRequest, its event args and deferral ---- */

/* A request of the other end. It is answered once: by SendResponseAsync, or, when the handlers have returned and
 * every deferral is complete without one, with an empty Success response (measured on Windows). */
struct request
{
    IAppServiceRequest IAppServiceRequest_iface;
    LONG ref;
    struct connection *connection;     /* a reference */
    UINT32 id;
    IPropertySet *message;
    LONG responded;
    LONG outstanding;                  /* the handlers' phase, plus every deferral not yet complete */
    SIZE_T received;                   /* the message's bytes, counted against the receiver's budget until now */
};

static inline struct request *impl_from_IAppServiceRequest( IAppServiceRequest *iface )
{
    return CONTAINING_RECORD( iface, struct request, IAppServiceRequest_iface );
}

static HRESULT WINAPI request_QueryInterface( IAppServiceRequest *iface, REFIID iid, void **out )
{
    struct request *impl = impl_from_IAppServiceRequest( iface );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IAppServiceRequest ))
    {
        *out = &impl->IAppServiceRequest_iface;
        IUnknown_AddRef( (IUnknown *)*out );
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI request_AddRef( IAppServiceRequest *iface )
{
    return InterlockedIncrement( &impl_from_IAppServiceRequest( iface )->ref );
}

static ULONG WINAPI request_Release( IAppServiceRequest *iface )
{
    struct request *impl = impl_from_IAppServiceRequest( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        if (impl->message) IPropertySet_Release( impl->message );
        IAppServiceConnection_Release( &impl->connection->IAppServiceConnection_iface );
        as_link_received_free( impl->received );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI request_GetIids( IAppServiceRequest *iface, ULONG *count, IID **iids )
{
    IID *list;

    if (!(list = CoTaskMemAlloc( sizeof(*list) ))) return E_OUTOFMEMORY;
    *list = IID_IAppServiceRequest;
    *count = 1;
    *iids = list;
    return S_OK;
}

static HRESULT WINAPI request_GetRuntimeClassName( IAppServiceRequest *iface, HSTRING *name )
{
    return WindowsCreateString( L"Windows.ApplicationModel.AppService.AppServiceRequest",
                                ARRAY_SIZE(L"Windows.ApplicationModel.AppService.AppServiceRequest") - 1, name );
}

static HRESULT WINAPI request_GetTrustLevel( IAppServiceRequest *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI request_get_Message( IAppServiceRequest *iface, IPropertySet **value )
{
    struct request *impl = impl_from_IAppServiceRequest( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    if ((*value = impl->message)) IPropertySet_AddRef( *value );
    return S_OK;
}

struct send_response
{
    IAsyncOperation_AppServiceResponseStatus *operation;
    struct request *request;
    BYTE *data;
    SIZE_T size;
    UINT32 status;      /* the response's status toward the requester */
};

static void CALLBACK send_response_proc( TP_CALLBACK_INSTANCE *instance, void *arg )
{
    struct send_response *work = arg;
    struct request *request = work->request;
    BOOL ok;

    ok = as_link_send( &request->connection->end, request->id, TRUE, work->status, work->data, work->size );
    response_status_operation_finish( work->operation,
                                      !ok ? AppServiceResponseStatus_Failure :
                                      work->status == APPSERVICE_RESPONSE_MESSAGE_TOO_LARGE ?
                                      AppServiceResponseStatus_MessageSizeTooLarge : AppServiceResponseStatus_Success );
    IAsyncOperation_AppServiceResponseStatus_Release( work->operation );
    IAppServiceRequest_Release( &request->IAppServiceRequest_iface );
    free( work->data );
    free( work );
}

static HRESULT WINAPI request_SendResponseAsync( IAppServiceRequest *iface, IPropertySet *message,
                                                 IAsyncOperation_AppServiceResponseStatus **operation )
{
    struct request *impl = impl_from_IAppServiceRequest( iface );
    struct send_response *work;
    HRESULT hr;

    TRACE( "iface %p, message %p, operation %p.\n", iface, message, operation );
    if (!operation) return E_POINTER;
    *operation = NULL;
    /* a second response (measured: 0x8000000E) */
    if (InterlockedExchange( &impl->responded, 1 )) return E_ILLEGAL_METHOD_CALL;
    if (!(work = calloc( 1, sizeof(*work) ))) hr = E_OUTOFMEMORY;
    else if ((hr = appservice_vs_encode( (IInspectable *)message, &work->data, &work->size )) ==
             APPSERVICE_VS_E_TOO_LARGE)
    {
        /* the requester learns why, the response itself never goes */
        work->status = APPSERVICE_RESPONSE_MESSAGE_TOO_LARGE;
        hr = S_OK;
    }
    if (SUCCEEDED(hr)) hr = response_status_operation_create( operation );
    if (FAILED(hr))
    {
        /* nothing was sent: the application may answer again */
        InterlockedExchange( &impl->responded, 0 );
        if (work) free( work->data );
        free( work );
        return hr;
    }
    work->operation = *operation;
    IAsyncOperation_AppServiceResponseStatus_AddRef( *operation );
    work->request = impl;
    IAppServiceRequest_AddRef( iface );
    if (!run_async( send_response_proc, work ))
    {
        response_status_operation_finish( *operation, AppServiceResponseStatus_Failure );
        IAsyncOperation_AppServiceResponseStatus_Release( *operation );
        IAppServiceRequest_Release( iface );
        free( work->data );
        free( work );
    }
    return S_OK;
}

static const struct IAppServiceRequestVtbl request_vtbl =
{
    request_QueryInterface,
    request_AddRef,
    request_Release,
    request_GetIids,
    request_GetRuntimeClassName,
    request_GetTrustLevel,
    request_get_Message,
    request_SendResponseAsync,
};

/* the handlers returned, or a deferral completed: the last one answers when nobody did */
static void request_release_outstanding( struct request *request )
{
    if (InterlockedDecrement( &request->outstanding )) return;
    if (InterlockedExchange( &request->responded, 1 )) return;
    as_link_send( &request->connection->end, request->id, TRUE, APPSERVICE_RESPONSE_SUCCESS, NULL, 0 );
}

struct deferral
{
    IAppServiceDeferral IAppServiceDeferral_iface;
    LONG ref;
    struct request *request;
    LONG completed;
};

static inline struct deferral *impl_from_IAppServiceDeferral( IAppServiceDeferral *iface )
{
    return CONTAINING_RECORD( iface, struct deferral, IAppServiceDeferral_iface );
}

static HRESULT WINAPI deferral_QueryInterface( IAppServiceDeferral *iface, REFIID iid, void **out )
{
    struct deferral *impl = impl_from_IAppServiceDeferral( iface );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IAppServiceDeferral ))
    {
        *out = &impl->IAppServiceDeferral_iface;
        IUnknown_AddRef( (IUnknown *)*out );
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI deferral_AddRef( IAppServiceDeferral *iface )
{
    return InterlockedIncrement( &impl_from_IAppServiceDeferral( iface )->ref );
}

static ULONG WINAPI deferral_Release( IAppServiceDeferral *iface )
{
    struct deferral *impl = impl_from_IAppServiceDeferral( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        /* a deferral dropped without Complete would hold the request for ever: it completes */
        if (!InterlockedExchange( &impl->completed, 1 )) request_release_outstanding( impl->request );
        IAppServiceRequest_Release( &impl->request->IAppServiceRequest_iface );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI deferral_GetIids( IAppServiceDeferral *iface, ULONG *count, IID **iids )
{
    IID *list;

    if (!(list = CoTaskMemAlloc( sizeof(*list) ))) return E_OUTOFMEMORY;
    *list = IID_IAppServiceDeferral;
    *count = 1;
    *iids = list;
    return S_OK;
}

static HRESULT WINAPI deferral_GetRuntimeClassName( IAppServiceDeferral *iface, HSTRING *name )
{
    return WindowsCreateString( L"Windows.ApplicationModel.AppService.AppServiceDeferral",
                                ARRAY_SIZE(L"Windows.ApplicationModel.AppService.AppServiceDeferral") - 1, name );
}

static HRESULT WINAPI deferral_GetTrustLevel( IAppServiceDeferral *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI deferral_Complete( IAppServiceDeferral *iface )
{
    struct deferral *impl = impl_from_IAppServiceDeferral( iface );

    TRACE( "iface %p.\n", iface );
    if (!InterlockedExchange( &impl->completed, 1 )) request_release_outstanding( impl->request );
    return S_OK;
}

static const struct IAppServiceDeferralVtbl deferral_vtbl =
{
    deferral_QueryInterface,
    deferral_AddRef,
    deferral_Release,
    deferral_GetIids,
    deferral_GetRuntimeClassName,
    deferral_GetTrustLevel,
    deferral_Complete,
};

struct request_args
{
    IAppServiceRequestReceivedEventArgs IAppServiceRequestReceivedEventArgs_iface;
    LONG ref;
    struct request *request;
};

static inline struct request_args *impl_from_IAppServiceRequestReceivedEventArgs( IAppServiceRequestReceivedEventArgs *iface )
{
    return CONTAINING_RECORD( iface, struct request_args, IAppServiceRequestReceivedEventArgs_iface );
}

static HRESULT WINAPI request_args_QueryInterface( IAppServiceRequestReceivedEventArgs *iface, REFIID iid, void **out )
{
    struct request_args *impl = impl_from_IAppServiceRequestReceivedEventArgs( iface );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IAppServiceRequestReceivedEventArgs ))
    {
        *out = &impl->IAppServiceRequestReceivedEventArgs_iface;
        IUnknown_AddRef( (IUnknown *)*out );
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI request_args_AddRef( IAppServiceRequestReceivedEventArgs *iface )
{
    return InterlockedIncrement( &impl_from_IAppServiceRequestReceivedEventArgs( iface )->ref );
}

static ULONG WINAPI request_args_Release( IAppServiceRequestReceivedEventArgs *iface )
{
    struct request_args *impl = impl_from_IAppServiceRequestReceivedEventArgs( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        IAppServiceRequest_Release( &impl->request->IAppServiceRequest_iface );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI request_args_GetIids( IAppServiceRequestReceivedEventArgs *iface, ULONG *count, IID **iids )
{
    IID *list;

    if (!(list = CoTaskMemAlloc( sizeof(*list) ))) return E_OUTOFMEMORY;
    *list = IID_IAppServiceRequestReceivedEventArgs;
    *count = 1;
    *iids = list;
    return S_OK;
}

static HRESULT WINAPI request_args_GetRuntimeClassName( IAppServiceRequestReceivedEventArgs *iface, HSTRING *name )
{
    return WindowsCreateString( L"Windows.ApplicationModel.AppService.AppServiceRequestReceivedEventArgs",
                                ARRAY_SIZE(L"Windows.ApplicationModel.AppService.AppServiceRequestReceivedEventArgs") - 1,
                                name );
}

static HRESULT WINAPI request_args_GetTrustLevel( IAppServiceRequestReceivedEventArgs *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI request_args_get_Request( IAppServiceRequestReceivedEventArgs *iface, IAppServiceRequest **value )
{
    struct request_args *impl = impl_from_IAppServiceRequestReceivedEventArgs( iface );

    *value = &impl->request->IAppServiceRequest_iface;
    IAppServiceRequest_AddRef( *value );
    return S_OK;
}

static HRESULT WINAPI request_args_GetDeferral( IAppServiceRequestReceivedEventArgs *iface, IAppServiceDeferral **result )
{
    struct request_args *impl = impl_from_IAppServiceRequestReceivedEventArgs( iface );
    struct deferral *deferral;

    TRACE( "iface %p, result %p.\n", iface, result );
    if (!(deferral = calloc( 1, sizeof(*deferral) ))) return E_OUTOFMEMORY;
    deferral->IAppServiceDeferral_iface.lpVtbl = &deferral_vtbl;
    deferral->ref = 1;
    deferral->request = impl->request;
    IAppServiceRequest_AddRef( &impl->request->IAppServiceRequest_iface );
    InterlockedIncrement( &impl->request->outstanding );
    *result = &deferral->IAppServiceDeferral_iface;
    return S_OK;
}

static const struct IAppServiceRequestReceivedEventArgsVtbl request_args_vtbl =
{
    request_args_QueryInterface,
    request_args_AddRef,
    request_args_Release,
    request_args_GetIids,
    request_args_GetRuntimeClassName,
    request_args_GetTrustLevel,
    request_args_get_Request,
    request_args_GetDeferral,
};

/* ---- AppServiceClosedEventArgs ---- */

struct closed_args
{
    IAppServiceClosedEventArgs IAppServiceClosedEventArgs_iface;
    LONG ref;
    AppServiceClosedStatus status;
};

static inline struct closed_args *impl_from_IAppServiceClosedEventArgs( IAppServiceClosedEventArgs *iface )
{
    return CONTAINING_RECORD( iface, struct closed_args, IAppServiceClosedEventArgs_iface );
}

static HRESULT WINAPI closed_args_QueryInterface( IAppServiceClosedEventArgs *iface, REFIID iid, void **out )
{
    struct closed_args *impl = impl_from_IAppServiceClosedEventArgs( iface );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IAppServiceClosedEventArgs ))
    {
        *out = &impl->IAppServiceClosedEventArgs_iface;
        IUnknown_AddRef( (IUnknown *)*out );
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI closed_args_AddRef( IAppServiceClosedEventArgs *iface )
{
    return InterlockedIncrement( &impl_from_IAppServiceClosedEventArgs( iface )->ref );
}

static ULONG WINAPI closed_args_Release( IAppServiceClosedEventArgs *iface )
{
    struct closed_args *impl = impl_from_IAppServiceClosedEventArgs( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref) free( impl );
    return ref;
}

static HRESULT WINAPI closed_args_GetIids( IAppServiceClosedEventArgs *iface, ULONG *count, IID **iids )
{
    IID *list;

    if (!(list = CoTaskMemAlloc( sizeof(*list) ))) return E_OUTOFMEMORY;
    *list = IID_IAppServiceClosedEventArgs;
    *count = 1;
    *iids = list;
    return S_OK;
}

static HRESULT WINAPI closed_args_GetRuntimeClassName( IAppServiceClosedEventArgs *iface, HSTRING *name )
{
    return WindowsCreateString( L"Windows.ApplicationModel.AppService.AppServiceClosedEventArgs",
                                ARRAY_SIZE(L"Windows.ApplicationModel.AppService.AppServiceClosedEventArgs") - 1, name );
}

static HRESULT WINAPI closed_args_GetTrustLevel( IAppServiceClosedEventArgs *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI closed_args_get_Status( IAppServiceClosedEventArgs *iface, AppServiceClosedStatus *value )
{
    *value = impl_from_IAppServiceClosedEventArgs( iface )->status;
    return S_OK;
}

static const struct IAppServiceClosedEventArgsVtbl closed_args_vtbl =
{
    closed_args_QueryInterface,
    closed_args_AddRef,
    closed_args_Release,
    closed_args_GetIids,
    closed_args_GetRuntimeClassName,
    closed_args_GetTrustLevel,
    closed_args_get_Status,
};

/* ---- AppServiceConnection ---- */

static HRESULT WINAPI connection_QueryInterface( IAppServiceConnection *iface, REFIID iid, void **out )
{
    struct connection *impl = impl_from_IAppServiceConnection( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IAppServiceConnection ))
        *out = &impl->IAppServiceConnection_iface;
    else if (IsEqualGUID( iid, &IID_IClosable ))
        *out = &impl->IClosable_iface;
    else if (IsEqualGUID( iid, &IID_IWeakReferenceSource ))
        *out = &impl->weak_source.IWeakReferenceSource_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IUnknown_AddRef( (IUnknown *)*out );
    return S_OK;
}

static ULONG WINAPI connection_AddRef( IAppServiceConnection *iface )
{
    return weak_reference_strong_add_ref( &impl_from_IAppServiceConnection( iface )->weak_source );
}

static ULONG WINAPI connection_Release( IAppServiceConnection *iface )
{
    struct connection *impl = impl_from_IAppServiceConnection( iface );
    ULONG ref = weak_reference_strong_release( &impl->weak_source );

    /* while the end is open the link holds a reference: at 0 it is closed */
    if (!ref)
    {
        handlers_clear( &impl->request_handlers );
        handlers_clear( &impl->closed_handlers );
        as_end_cleanup( &impl->end );
        WindowsDeleteString( impl->service_name );
        WindowsDeleteString( impl->family_name );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI connection_GetIids( IAppServiceConnection *iface, ULONG *count, IID **iids )
{
    IID *list;

    if (!(list = CoTaskMemAlloc( 2 * sizeof(*list) ))) return E_OUTOFMEMORY;
    list[0] = IID_IAppServiceConnection;
    list[1] = IID_IClosable;
    *count = 2;
    *iids = list;
    return S_OK;
}

static HRESULT WINAPI connection_GetRuntimeClassName( IAppServiceConnection *iface, HSTRING *name )
{
    return WindowsCreateString( L"Windows.ApplicationModel.AppService.AppServiceConnection",
                                ARRAY_SIZE(L"Windows.ApplicationModel.AppService.AppServiceConnection") - 1, name );
}

static HRESULT WINAPI connection_GetTrustLevel( IAppServiceConnection *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI connection_get_AppServiceName( IAppServiceConnection *iface, HSTRING *value )
{
    struct connection *impl = impl_from_IAppServiceConnection( iface );
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );
    EnterCriticalSection( &as_cs );
    hr = WindowsDuplicateString( impl->service_name, value );
    LeaveCriticalSection( &as_cs );
    return hr;
}

static HRESULT WINAPI connection_put_AppServiceName( IAppServiceConnection *iface, HSTRING value )
{
    struct connection *impl = impl_from_IAppServiceConnection( iface );
    HSTRING copy, old;
    HRESULT hr;

    TRACE( "iface %p, value %s.\n", iface, debugstr_hstring( value ) );
    if (FAILED(hr = WindowsDuplicateString( value, &copy ))) return hr;
    EnterCriticalSection( &as_cs );
    old = impl->service_name;
    impl->service_name = copy;
    LeaveCriticalSection( &as_cs );
    WindowsDeleteString( old );
    return S_OK;
}

static HRESULT WINAPI connection_get_PackageFamilyName( IAppServiceConnection *iface, HSTRING *value )
{
    struct connection *impl = impl_from_IAppServiceConnection( iface );
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );
    EnterCriticalSection( &as_cs );
    hr = WindowsDuplicateString( impl->family_name, value );
    LeaveCriticalSection( &as_cs );
    return hr;
}

static HRESULT WINAPI connection_put_PackageFamilyName( IAppServiceConnection *iface, HSTRING value )
{
    struct connection *impl = impl_from_IAppServiceConnection( iface );
    HSTRING copy, old;
    HRESULT hr;

    TRACE( "iface %p, value %s.\n", iface, debugstr_hstring( value ) );
    if (FAILED(hr = WindowsDuplicateString( value, &copy ))) return hr;
    EnterCriticalSection( &as_cs );
    old = impl->family_name;
    impl->family_name = copy;
    LeaveCriticalSection( &as_cs );
    WindowsDeleteString( old );
    return S_OK;
}

struct open_work
{
    IAsyncOperation_AppServiceConnectionStatus *operation;
    struct connection *connection;
    HSTRING family, name;
};

static void CALLBACK open_proc( TP_CALLBACK_INSTANCE *instance, void *arg )
{
    struct open_work *work = arg;
    struct connection *impl = work->connection;
    const WCHAR *family, *name;
    UINT32 family_len, name_len, status;

    family = WindowsGetStringRawBuffer( work->family, &family_len );
    name = WindowsGetStringRawBuffer( work->name, &name_len );
    status = as_link_open( &impl->end, family, family_len, name, name_len );
    EnterCriticalSection( &as_cs );
    impl->end.opening = FALSE;
    LeaveCriticalSection( &as_cs );
    /* the work's reference goes before the operation completes: a caller that then releases its own is the last */
    IAppServiceConnection_Release( &impl->IAppServiceConnection_iface );
    status_operation_finish( work->operation, status );
    IAsyncOperation_AppServiceConnectionStatus_Release( work->operation );
    WindowsDeleteString( work->family );
    WindowsDeleteString( work->name );
    free( work );
}

static HRESULT WINAPI connection_OpenAsync( IAppServiceConnection *iface, IAsyncOperation_AppServiceConnectionStatus **operation )
{
    struct connection *impl = impl_from_IAppServiceConnection( iface );
    struct open_work *work;
    HRESULT hr;

    TRACE( "iface %p, operation %p.\n", iface, operation );
    if (!operation) return E_POINTER;
    *operation = NULL;
    if (!(work = calloc( 1, sizeof(*work) ))) return E_OUTOFMEMORY;
    EnterCriticalSection( &as_cs );
    /* an empty family or name (measured: 0x8000000E); an end already open, opening, or a provider's */
    if (WindowsIsStringEmpty( impl->family_name ) || WindowsIsStringEmpty( impl->service_name ) ||
        impl->end.open || impl->end.opening || impl->end.provider)
        hr = E_ILLEGAL_METHOD_CALL;
    else if (SUCCEEDED(hr = WindowsDuplicateString( impl->family_name, &work->family )) &&
             SUCCEEDED(hr = WindowsDuplicateString( impl->service_name, &work->name )))
        impl->end.opening = TRUE;
    LeaveCriticalSection( &as_cs );
    if (SUCCEEDED(hr) && FAILED(hr = status_operation_create( operation )))
    {
        EnterCriticalSection( &as_cs );
        impl->end.opening = FALSE;
        LeaveCriticalSection( &as_cs );
    }
    if (FAILED(hr))
    {
        WindowsDeleteString( work->family );
        WindowsDeleteString( work->name );
        free( work );
        return hr;
    }
    work->operation = *operation;
    IAsyncOperation_AppServiceConnectionStatus_AddRef( *operation );
    work->connection = impl;
    IAppServiceConnection_AddRef( iface );
    if (!run_async( open_proc, work ))
    {
        EnterCriticalSection( &as_cs );
        impl->end.opening = FALSE;
        LeaveCriticalSection( &as_cs );
        status_operation_finish( *operation, AppServiceConnectionStatus_Unknown );
        IAsyncOperation_AppServiceConnectionStatus_Release( *operation );
        IAppServiceConnection_Release( iface );
        WindowsDeleteString( work->family );
        WindowsDeleteString( work->name );
        free( work );
    }
    return S_OK;
}

struct send_work
{
    IAsyncOperation_AppServiceResponse *operation;
    struct connection *connection;
    struct as_wait *wait;
    BYTE *data;
    SIZE_T size;
};

static void CALLBACK send_proc( TP_CALLBACK_INSTANCE *instance, void *arg )
{
    struct send_work *work = arg;
    struct connection *impl = work->connection;
    AppServiceResponseStatus status = AppServiceResponseStatus_Failure;
    IAppServiceResponse *response = NULL;
    IPropertySet *message = NULL;

    /* the response may come before the send returns: the wait was added first */
    if (as_link_send( &impl->end, work->wait->id, FALSE, 0, work->data, work->size ))
    {
        WaitForSingleObject( work->wait->event, INFINITE );
        status = work->wait->status;
        if (status == AppServiceResponseStatus_Success &&
            FAILED(decode_message( work->wait->data, work->wait->size, &message )))
        {
            WARN( "a response that does not decode\n" );
            status = AppServiceResponseStatus_Unknown;
        }
    }
    if (FAILED(response_create( status, message, &response ))) response = NULL;
    if (message) IPropertySet_Release( message );
    /* the wait and the work's reference go before the operation completes (see open_proc) */
    as_wait_free( work->wait );
    IAppServiceConnection_Release( &impl->IAppServiceConnection_iface );
    free( work->data );
    response_operation_finish( work->operation, response );
    if (response) IAppServiceResponse_Release( response );
    IAsyncOperation_AppServiceResponse_Release( work->operation );
    free( work );
}

static HRESULT WINAPI connection_SendMessageAsync( IAppServiceConnection *iface, IPropertySet *message,
                                                   IAsyncOperation_AppServiceResponse **operation )
{
    struct connection *impl = impl_from_IAppServiceConnection( iface );
    IAppServiceResponse *response;
    struct send_work *work;
    HRESULT hr;

    TRACE( "iface %p, message %p, operation %p.\n", iface, message, operation );
    if (!operation) return E_POINTER;
    *operation = NULL;
    if (!(work = calloc( 1, sizeof(*work) ))) return E_OUTOFMEMORY;
    /* a value outside the documented set fails the call (measured: 0x8007065E) */
    hr = appservice_vs_encode( (IInspectable *)message, &work->data, &work->size );
    if (hr == APPSERVICE_VS_E_TOO_LARGE)
    {
        free( work );
        if (FAILED(hr = response_create( AppServiceResponseStatus_MessageSizeTooLarge, NULL, &response ))) return hr;
        if (SUCCEEDED(hr = response_operation_create( operation ))) response_operation_finish( *operation, response );
        IAppServiceResponse_Release( response );
        return hr;
    }
    if (FAILED(hr))
    {
        free( work );
        return hr;
    }
    EnterCriticalSection( &as_cs );
    /* measured: before the open 0x8000000E, after a close 0x80000013 */
    if (!impl->end.open) hr = impl->end.closed ? RO_E_CLOSED : E_ILLEGAL_METHOD_CALL;
    else if (!(work->wait = as_wait_add( &impl->end ))) hr = E_OUTOFMEMORY;
    LeaveCriticalSection( &as_cs );
    if (SUCCEEDED(hr)) hr = response_operation_create( operation );
    if (FAILED(hr))
    {
        if (work->wait) as_wait_free( work->wait );
        free( work->data );
        free( work );
        return hr;
    }
    work->operation = *operation;
    IAsyncOperation_AppServiceResponse_AddRef( *operation );
    work->connection = impl;
    IAppServiceConnection_AddRef( iface );
    if (!run_async( send_proc, work ))
    {
        response = NULL;
        response_create( AppServiceResponseStatus_Failure, NULL, &response );
        response_operation_finish( *operation, response );
        if (response) IAppServiceResponse_Release( response );
        as_wait_free( work->wait );
        IAsyncOperation_AppServiceResponse_Release( *operation );
        IAppServiceConnection_Release( iface );
        free( work->data );
        free( work );
    }
    return S_OK;
}

static HRESULT WINAPI connection_add_RequestReceived( IAppServiceConnection *iface,
        ITypedEventHandler_AppServiceConnection_AppServiceRequestReceivedEventArgs *handler, EventRegistrationToken *token )
{
    struct connection *impl = impl_from_IAppServiceConnection( iface );

    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );
    return handlers_add( &impl->request_handlers, (IUnknown *)handler, token );
}

static HRESULT WINAPI connection_remove_RequestReceived( IAppServiceConnection *iface, EventRegistrationToken token )
{
    struct connection *impl = impl_from_IAppServiceConnection( iface );

    TRACE( "iface %p, token %I64d.\n", iface, token.value );
    return handlers_remove( &impl->request_handlers, token );
}

static HRESULT WINAPI connection_add_ServiceClosed( IAppServiceConnection *iface,
        ITypedEventHandler_AppServiceConnection_AppServiceClosedEventArgs *handler, EventRegistrationToken *token )
{
    struct connection *impl = impl_from_IAppServiceConnection( iface );

    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );
    return handlers_add( &impl->closed_handlers, (IUnknown *)handler, token );
}

static HRESULT WINAPI connection_remove_ServiceClosed( IAppServiceConnection *iface, EventRegistrationToken token )
{
    struct connection *impl = impl_from_IAppServiceConnection( iface );

    TRACE( "iface %p, token %I64d.\n", iface, token.value );
    return handlers_remove( &impl->closed_handlers, token );
}

static const struct IAppServiceConnectionVtbl connection_vtbl =
{
    connection_QueryInterface,
    connection_AddRef,
    connection_Release,
    connection_GetIids,
    connection_GetRuntimeClassName,
    connection_GetTrustLevel,
    connection_get_AppServiceName,
    connection_put_AppServiceName,
    connection_get_PackageFamilyName,
    connection_put_PackageFamilyName,
    connection_OpenAsync,
    connection_SendMessageAsync,
    connection_add_RequestReceived,
    connection_remove_RequestReceived,
    connection_add_ServiceClosed,
    connection_remove_ServiceClosed,
};

struct as_end *as_connection_end( IAppServiceConnection *iface )
{
    if (!iface || iface->lpVtbl != &connection_vtbl) return NULL;
    return &impl_from_IAppServiceConnection( iface )->end;
}

static HRESULT WINAPI closable_QueryInterface( IClosable *iface, REFIID iid, void **out )
{
    return connection_QueryInterface( &impl_from_IClosable( iface )->IAppServiceConnection_iface, iid, out );
}

static ULONG WINAPI closable_AddRef( IClosable *iface )
{
    return connection_AddRef( &impl_from_IClosable( iface )->IAppServiceConnection_iface );
}

static ULONG WINAPI closable_Release( IClosable *iface )
{
    return connection_Release( &impl_from_IClosable( iface )->IAppServiceConnection_iface );
}

static HRESULT WINAPI closable_GetIids( IClosable *iface, ULONG *count, IID **iids )
{
    return connection_GetIids( &impl_from_IClosable( iface )->IAppServiceConnection_iface, count, iids );
}

static HRESULT WINAPI closable_GetRuntimeClassName( IClosable *iface, HSTRING *name )
{
    return connection_GetRuntimeClassName( &impl_from_IClosable( iface )->IAppServiceConnection_iface, name );
}

static HRESULT WINAPI closable_GetTrustLevel( IClosable *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

/* the other end gets ServiceClosed Completed; this end raises nothing (measured) */
static HRESULT WINAPI closable_Close( IClosable *iface )
{
    struct connection *impl = impl_from_IClosable( iface );

    TRACE( "iface %p.\n", iface );
    as_link_close( &impl->end );
    return S_OK;
}

static const struct IClosableVtbl closable_vtbl =
{
    closable_QueryInterface,
    closable_AddRef,
    closable_Release,
    closable_GetIids,
    closable_GetRuntimeClassName,
    closable_GetTrustLevel,
    closable_Close,
};

static HRESULT connection_create( struct connection **out )
{
    struct connection *impl;
    HRESULT hr;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IAppServiceConnection_iface.lpVtbl = &connection_vtbl;
    impl->IClosable_iface.lpVtbl = &closable_vtbl;
    if (FAILED(hr = weak_reference_source_init( &impl->weak_source, (IUnknown *)&impl->IAppServiceConnection_iface )))
    {
        free( impl );
        return hr;
    }
    list_init( &impl->request_handlers.list );
    list_init( &impl->closed_handlers.list );
    as_end_init( &impl->end, &impl->IAppServiceConnection_iface );
    *out = impl;
    return S_OK;
}

/* ---- called by the link ---- */

HRESULT as_connection_create_provider( const WCHAR *name, UINT32 name_len, struct as_end **end,
                                       IAppServiceConnection **out )
{
    struct connection *impl;
    HRESULT hr;

    if (FAILED(hr = connection_create( &impl ))) return hr;
    if (FAILED(hr = WindowsCreateString( name, name_len, &impl->service_name )))
    {
        IAppServiceConnection_Release( &impl->IAppServiceConnection_iface );
        return hr;
    }
    impl->end.provider = TRUE;
    *end = &impl->end;
    *out = &impl->IAppServiceConnection_iface;
    return S_OK;
}

void as_connection_request( IAppServiceConnection *iface, UINT32 request_id, BYTE *data, SIZE_T size )
{
    struct connection *impl = impl_from_IAppServiceConnection( iface );
    struct request_args *args = NULL;
    struct request *request;
    IUnknown **handlers;
    UINT32 i, count;
    BOOL closed;
    HRESULT hr;

    /* work items are not ordered: a request may come after the end closed (and its ServiceClosed); nobody hears it */
    EnterCriticalSection( &as_cs );
    closed = !impl->end.open;
    LeaveCriticalSection( &as_cs );
    if (closed || !(request = calloc( 1, sizeof(*request) )))
    {
        free( data );
        as_link_received_free( size );
        if (!closed) as_link_send( &impl->end, request_id, TRUE, APPSERVICE_RESPONSE_RESOURCE_LIMITS, NULL, 0 );
        return;
    }
    request->IAppServiceRequest_iface.lpVtbl = &request_vtbl;
    request->ref = 1;
    request->connection = impl;
    IAppServiceConnection_AddRef( iface );
    request->id = request_id;
    request->outstanding = 1;
    /* the decoded message stands for the bytes until the request is gone */
    request->received = size;
    hr = decode_message( data, size, &request->message );
    free( data );
    if (FAILED(hr))
    {
        /* a message that does not decode never reaches the application */
        WARN( "end %u: request %u does not decode (%#lx)\n", impl->end.id, request_id, hr );
        request->responded = 1;
        as_link_send( &impl->end, request_id, TRUE, APPSERVICE_RESPONSE_FAILURE, NULL, 0 );
        IAppServiceRequest_Release( &request->IAppServiceRequest_iface );
        return;
    }
    if ((args = calloc( 1, sizeof(*args) )))
    {
        args->IAppServiceRequestReceivedEventArgs_iface.lpVtbl = &request_args_vtbl;
        args->ref = 1;
        args->request = request;
        IAppServiceRequest_AddRef( &request->IAppServiceRequest_iface );
        handlers = handlers_snapshot( &impl->request_handlers, &count );
        for (i = 0; i < count; i++)
        {
            ITypedEventHandler_AppServiceConnection_AppServiceRequestReceivedEventArgs_Invoke(
                    (ITypedEventHandler_AppServiceConnection_AppServiceRequestReceivedEventArgs *)handlers[i], iface,
                    &args->IAppServiceRequestReceivedEventArgs_iface );
            IUnknown_Release( handlers[i] );
        }
        free( handlers );
        IAppServiceRequestReceivedEventArgs_Release( &args->IAppServiceRequestReceivedEventArgs_iface );
    }
    request_release_outstanding( request );
    IAppServiceRequest_Release( &request->IAppServiceRequest_iface );
}

void as_connection_closed( IAppServiceConnection *iface, UINT32 status )
{
    struct connection *impl = impl_from_IAppServiceConnection( iface );
    struct closed_args *args;
    IUnknown **handlers;
    UINT32 i, count;

    TRACE( "end %u closed: %u\n", impl->end.id, status );
    if (!(args = calloc( 1, sizeof(*args) ))) return;
    args->IAppServiceClosedEventArgs_iface.lpVtbl = &closed_args_vtbl;
    args->ref = 1;
    args->status = status <= APPSERVICE_CLOSED_UNKNOWN ? status : AppServiceClosedStatus_Unknown;
    handlers = handlers_snapshot( &impl->closed_handlers, &count );
    for (i = 0; i < count; i++)
    {
        ITypedEventHandler_AppServiceConnection_AppServiceClosedEventArgs_Invoke(
                (ITypedEventHandler_AppServiceConnection_AppServiceClosedEventArgs *)handlers[i], iface,
                &args->IAppServiceClosedEventArgs_iface );
        IUnknown_Release( handlers[i] );
    }
    free( handlers );
    IAppServiceClosedEventArgs_Release( &args->IAppServiceClosedEventArgs_iface );
}

/* ---- the class factory ---- */

struct factory
{
    IActivationFactory IActivationFactory_iface;
    LONG ref;
};

static inline struct factory *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct factory, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct factory *impl = impl_from_IActivationFactory( iface );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IActivationFactory ))
    {
        *out = &impl->IActivationFactory_iface;
        IUnknown_AddRef( (IUnknown *)*out );
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    return InterlockedIncrement( &impl_from_IActivationFactory( iface )->ref );
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    return InterlockedDecrement( &impl_from_IActivationFactory( iface )->ref );
}

static HRESULT WINAPI factory_GetIids( IActivationFactory *iface, ULONG *count, IID **iids )
{
    *count = 0;
    *iids = NULL;
    return S_OK;
}

static HRESULT WINAPI factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *name )
{
    return WindowsCreateString( L"Windows.ApplicationModel.AppService.AppServiceConnection",
                                ARRAY_SIZE(L"Windows.ApplicationModel.AppService.AppServiceConnection") - 1, name );
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    struct connection *impl;
    HRESULT hr;

    TRACE( "iface %p, instance %p.\n", iface, instance );

    *instance = NULL;
    if (FAILED(hr = connection_create( &impl ))) return hr;
    *instance = (IInspectable *)&impl->IAppServiceConnection_iface;
    return S_OK;
}

static const struct IActivationFactoryVtbl factory_vtbl =
{
    factory_QueryInterface,
    factory_AddRef,
    factory_Release,
    factory_GetIids,
    factory_GetRuntimeClassName,
    factory_GetTrustLevel,
    factory_ActivateInstance,
};

static struct factory app_service_connection_statics = { {&factory_vtbl}, 1 };

IActivationFactory *app_service_connection_factory = &app_service_connection_statics.IActivationFactory_iface;

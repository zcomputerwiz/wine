/* The clipboard's data object: the formats of a data package, rendered when a program asks for them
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

/* Clipboard.SetContent gives OLE (OleSetClipboard) a data object over the package's formats, so the clipboard is
 * owned by OLE's clipboard window on the thread that called it, as on Windows. Every format is rendered when a
 * program asks for it. A format with a data provider (SetDataProvider) is rendered by calling the provider, as
 * Windows does:
 *  - on another thread (on its own thread in Flush), while the owner thread waits with its messages pumped, so a
 *    provider that goes back to the UI thread works; the wait ends when the provider has returned and every deferral is complete, or after 30 s
 *    (when the program asking gives up too); a provider that completes later is ignored;
 *  - only for a request from another thread or program, or in Clipboard.Flush: when the owner window renders
 *    everything because it goes away (the program exits without Flush), providers are not called, and their formats
 *    are lost, as on Windows.
 * The formats placed: Text (CF_UNICODETEXT), HTML Format, Bitmap (CF_BITMAP from the image the provider gives, decoded
 * with WIC; CF_DIB and CF_DIBV5 are synthesized from it), and PNG (the bytes of a stream the provider gives, unchanged;
 * a stream reference gives nothing, as on Windows). */

#include "private.h"
#include "wingdi.h"
#include "winuser.h"
#include "ole2.h"
#include "wincodec.h"
#include "shcore.h"

WINE_DEFAULT_DEBUG_CHANNEL(twinapi);

#define RENDER_TIMEOUT 30000
#define PROVIDER_DEADLINE (360 * (ULONGLONG)10000000)  /* what Windows reports: six minutes */

/* the thread inside Clipboard.Flush, which renders every format, providers included */
static DWORD flush_thread;

void clipboard_render_flush( BOOL start )
{
    flush_thread = start ? GetCurrentThreadId() : 0;
}

/* A provider is called only for WM_RENDERFORMAT (a reader's GetClipboardData, sent to ole32's clipboard window) or
 * inside Flush. An OLE reader in another process does not come that way: ole32's clipboard snapshot first calls our
 * GetData over COM through the "WineMarshalledDataObject", which arrives as a posted COM message (InSendMessage() is
 * FALSE), so the provider is refused there; the snapshot then falls back to GetClipboardData, which sends
 * WM_RENDERFORMAT. That fallback is what makes OLE readers work; the test reads through both from a child process. */
static BOOL providers_allowed(void)
{
    return flush_thread == GetCurrentThreadId() || InSendMessage();
}

static UINT registered_format( const WCHAR *name )
{
    return RegisterClipboardFormatW( name );
}

/* waits for an event with the thread's messages and COM calls served */
static BOOL wait_pumping( HANDLE event, DWORD timeout )
{
    DWORD index;
    HRESULT hr = CoWaitForMultipleHandles( 0, timeout, 1, &event, &index );
    return hr == S_OK;
}

/* ---- waiting for an IAsyncOperation<IRandomAccessStreamWithContentType> ---- */

struct stream_waiter
{
    IAsyncOperationCompletedHandler_IRandomAccessStreamWithContentType IAsyncOperationCompletedHandler_IRandomAccessStreamWithContentType_iface;
    LONG ref;
    HANDLE event;
};

static inline struct stream_waiter *impl_from_handler( IAsyncOperationCompletedHandler_IRandomAccessStreamWithContentType *iface )
{
    return CONTAINING_RECORD( iface, struct stream_waiter, IAsyncOperationCompletedHandler_IRandomAccessStreamWithContentType_iface );
}

static HRESULT WINAPI waiter_QueryInterface( IAsyncOperationCompletedHandler_IRandomAccessStreamWithContentType *iface,
                                             REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IAsyncOperationCompletedHandler_IRandomAccessStreamWithContentType ))
    {
        IUnknown_AddRef( iface );
        *out = iface;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI waiter_AddRef( IAsyncOperationCompletedHandler_IRandomAccessStreamWithContentType *iface )
{
    return InterlockedIncrement( &impl_from_handler( iface )->ref );
}

static ULONG WINAPI waiter_Release( IAsyncOperationCompletedHandler_IRandomAccessStreamWithContentType *iface )
{
    struct stream_waiter *impl = impl_from_handler( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        CloseHandle( impl->event );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI waiter_Invoke( IAsyncOperationCompletedHandler_IRandomAccessStreamWithContentType *iface,
                                     IAsyncOperation_IRandomAccessStreamWithContentType *operation, AsyncStatus status )
{
    SetEvent( impl_from_handler( iface )->event );
    return S_OK;
}

static const IAsyncOperationCompletedHandler_IRandomAccessStreamWithContentTypeVtbl waiter_vtbl =
{
    waiter_QueryInterface,
    waiter_AddRef,
    waiter_Release,
    waiter_Invoke,
};

/* opens a stream reference and waits for it */
static HRESULT open_stream_reference( IRandomAccessStreamReference *reference, IRandomAccessStream **out )
{
    IAsyncOperation_IRandomAccessStreamWithContentType *operation;
    IRandomAccessStreamWithContentType *stream = NULL;
    struct stream_waiter *waiter;
    HRESULT hr;

    *out = NULL;
    if (FAILED( hr = IRandomAccessStreamReference_OpenReadAsync( reference, &operation ) )) return hr;
    if (!(waiter = calloc( 1, sizeof(*waiter) )) || !(waiter->event = CreateEventW( NULL, TRUE, FALSE, NULL )))
    {
        free( waiter );
        IAsyncOperation_IRandomAccessStreamWithContentType_Release( operation );
        return E_OUTOFMEMORY;
    }
    waiter->IAsyncOperationCompletedHandler_IRandomAccessStreamWithContentType_iface.lpVtbl = &waiter_vtbl;
    waiter->ref = 1;

    hr = IAsyncOperation_IRandomAccessStreamWithContentType_put_Completed( operation,
            &waiter->IAsyncOperationCompletedHandler_IRandomAccessStreamWithContentType_iface );
    if (SUCCEEDED( hr ) && !wait_pumping( waiter->event, RENDER_TIMEOUT )) hr = E_FAIL;
    if (SUCCEEDED( hr )) hr = IAsyncOperation_IRandomAccessStreamWithContentType_GetResults( operation, &stream );
    if (SUCCEEDED( hr ) && stream)
    {
        hr = IRandomAccessStreamWithContentType_QueryInterface( stream, &IID_IRandomAccessStream, (void **)out );
        IRandomAccessStreamWithContentType_Release( stream );
    }
    else if (SUCCEEDED( hr )) hr = E_FAIL;

    IAsyncOperationCompletedHandler_IRandomAccessStreamWithContentType_Release(
            &waiter->IAsyncOperationCompletedHandler_IRandomAccessStreamWithContentType_iface );
    IAsyncOperation_IRandomAccessStreamWithContentType_Release( operation );
    return hr;
}

/* a COM stream over a WinRT stream, from its start */
static HRESULT stream_from_object( IUnknown *object, BOOL references, IStream **out )
{
    IRandomAccessStreamReference *reference;
    IRandomAccessStream *stream = NULL;
    HRESULT hr;

    *out = NULL;
    if (SUCCEEDED( IUnknown_QueryInterface( object, &IID_IRandomAccessStream, (void **)&stream ) )) hr = S_OK;
    else if (references &&
             SUCCEEDED( IUnknown_QueryInterface( object, &IID_IRandomAccessStreamReference, (void **)&reference ) ))
    {
        hr = open_stream_reference( reference, &stream );
        IRandomAccessStreamReference_Release( reference );
    }
    else return DV_E_FORMATETC;
    if (FAILED( hr )) return hr;

    if (SUCCEEDED( hr = IRandomAccessStream_Seek( stream, 0 ) ))
        hr = CreateStreamOverRandomAccessStream( (IUnknown *)stream, &IID_IStream, (void **)out );
    IRandomAccessStream_Release( stream );
    return hr;
}

/* the identifiers of WIC used here, which the uuid library does not have */
static const GUID wic_factory_clsid = {0xcacaf262, 0x9370, 0x4615, {0xa1, 0x3b, 0x9f, 0x55, 0x39, 0xda, 0x4c, 0x0a}};
static const GUID wic_factory_iid = {0xec5ec8a9, 0xc395, 0x4314, {0x9c, 0x77, 0x54, 0xd7, 0xa9, 0x35, 0xff, 0x70}};
static const GUID wic_format_bgra32 = {0x6fddc324, 0x4e03, 0x4bfe, {0xb1, 0x85, 0x3d, 0x77, 0x76, 0x8d, 0xc9, 0x0f}};

/* a 32-bit bitmap of the image in a stream, decoded with WIC; not a DIB section, because the clipboard does not
 * carry those to other processes */
static HRESULT bitmap_from_stream( IStream *stream, HBITMAP *out )
{
    IWICImagingFactory *factory;
    IWICBitmapDecoder *decoder = NULL;
    IWICBitmapFrameDecode *frame = NULL;
    IWICFormatConverter *converter = NULL;
    IWICBitmapSource *source = NULL;
    UINT width, height;
    void *bits;
    HRESULT hr;

    *out = NULL;
    if (FAILED( hr = CoCreateInstance( &wic_factory_clsid, NULL, CLSCTX_INPROC_SERVER, &wic_factory_iid,
                                       (void **)&factory ) )) return hr;
    if (SUCCEEDED( hr = IWICImagingFactory_CreateDecoderFromStream( factory, stream, NULL, WICDecodeMetadataCacheOnDemand,
                                                                   &decoder ) ) &&
        SUCCEEDED( hr = IWICBitmapDecoder_GetFrame( decoder, 0, &frame ) ) &&
        SUCCEEDED( hr = IWICImagingFactory_CreateFormatConverter( factory, &converter ) ) &&
        SUCCEEDED( hr = IWICFormatConverter_Initialize( converter, (IWICBitmapSource *)frame, &wic_format_bgra32,
                                                        WICBitmapDitherTypeNone, NULL, 0.0,
                                                        WICBitmapPaletteTypeCustom ) ) &&
        SUCCEEDED( hr = IWICBitmapSource_GetSize( (source = (IWICBitmapSource *)converter), &width, &height ) ))
    {
        /* 32-bit rows are top-down BGRA, as CreateBitmap takes them */
        if (!width || !height || (UINT64)width * height * 4 > MAXLONG) hr = WINCODEC_ERR_IMAGESIZEOUTOFRANGE;
        else if (!(bits = malloc( (SIZE_T)width * height * 4 ))) hr = E_OUTOFMEMORY;
        else
        {
            if (SUCCEEDED( hr = IWICBitmapSource_CopyPixels( source, NULL, width * 4, width * height * 4, bits ) ) &&
                !(*out = CreateBitmap( width, height, 1, 32, bits )))
                hr = E_OUTOFMEMORY;
            free( bits );
        }
    }
    if (converter) IWICFormatConverter_Release( converter );
    if (frame) IWICBitmapFrameDecode_Release( frame );
    if (decoder) IWICBitmapDecoder_Release( decoder );
    IWICImagingFactory_Release( factory );
    return hr;
}

/* the bytes of a stream, as a stream on memory */
static HRESULT copy_stream( IStream *stream, IStream **out )
{
    ULARGE_INTEGER max;
    HRESULT hr;

    max.QuadPart = ~(ULONGLONG)0;
    if (FAILED( hr = CreateStreamOnHGlobal( NULL, TRUE, out ) )) return hr;
    if (FAILED( hr = IStream_CopyTo( stream, *out, max, NULL, NULL ) ))
    {
        IStream_Release( *out );
        *out = NULL;
    }
    else
    {
        LARGE_INTEGER zero = {{ 0 }};
        IStream_Seek( *out, zero, STREAM_SEEK_SET, NULL );
    }
    return hr;
}

/* ---- DataProviderRequest and DataProviderDeferral ---- */

struct provider_request
{
    IDataProviderRequest IDataProviderRequest_iface;
    LONG ref;
    CRITICAL_SECTION cs;
    HSTRING format_id;
    DateTime deadline;
    IDataProviderHandler *handler;
    IInspectable *data;
    BOOL data_set, returned, abandoned;
    LONG deferrals;   /* taken and not completed */
    HANDLE done;      /* set when the provider has returned and every deferral is complete */
};

struct provider_deferral
{
    IDataProviderDeferral IDataProviderDeferral_iface;
    LONG ref;
    struct provider_request *request;
    BOOL completed;
};

static inline struct provider_request *impl_from_IDataProviderRequest( IDataProviderRequest *iface )
{
    return CONTAINING_RECORD( iface, struct provider_request, IDataProviderRequest_iface );
}

/* called with the lock held */
static void request_check_done( struct provider_request *request )
{
    if (request->returned && !request->deferrals) SetEvent( request->done );
}

static HRESULT WINAPI request_QueryInterface( IDataProviderRequest *iface, REFIID iid, void **out )
{
    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IDataProviderRequest ))
    {
        IDataProviderRequest_AddRef( iface );
        *out = iface;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI request_AddRef( IDataProviderRequest *iface )
{
    return InterlockedIncrement( &impl_from_IDataProviderRequest( iface )->ref );
}

static ULONG WINAPI request_Release( IDataProviderRequest *iface )
{
    struct provider_request *impl = impl_from_IDataProviderRequest( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        if (impl->data) IInspectable_Release( impl->data );
        if (impl->handler) IDataProviderHandler_Release( impl->handler );
        WindowsDeleteString( impl->format_id );
        CloseHandle( impl->done );
        impl->cs.DebugInfo->Spare[0] = 0;
        DeleteCriticalSection( &impl->cs );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI request_GetIids( IDataProviderRequest *iface, ULONG *count, IID **iids )
{
    IID *list;

    if (!(list = CoTaskMemAlloc( sizeof(*list) ))) return E_OUTOFMEMORY;
    list[0] = IID_IDataProviderRequest;
    *count = 1;
    *iids = list;
    return S_OK;
}

static HRESULT WINAPI request_GetRuntimeClassName( IDataProviderRequest *iface, HSTRING *name )
{
    return create_name( L"Windows.ApplicationModel.DataTransfer.DataProviderRequest", name );
}

static HRESULT WINAPI request_GetTrustLevel( IDataProviderRequest *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI request_get_FormatId( IDataProviderRequest *iface, HSTRING *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    return WindowsDuplicateString( impl_from_IDataProviderRequest( iface )->format_id, value );
}

static HRESULT WINAPI request_get_Deadline( IDataProviderRequest *iface, DateTime *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    *value = impl_from_IDataProviderRequest( iface )->deadline;
    return S_OK;
}

static inline struct provider_deferral *impl_from_IDataProviderDeferral( IDataProviderDeferral *iface )
{
    return CONTAINING_RECORD( iface, struct provider_deferral, IDataProviderDeferral_iface );
}

static HRESULT WINAPI deferral_QueryInterface( IDataProviderDeferral *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IDataProviderDeferral ))
    {
        IDataProviderDeferral_AddRef( iface );
        *out = iface;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI deferral_AddRef( IDataProviderDeferral *iface )
{
    return InterlockedIncrement( &impl_from_IDataProviderDeferral( iface )->ref );
}

static ULONG WINAPI deferral_Release( IDataProviderDeferral *iface )
{
    struct provider_deferral *impl = impl_from_IDataProviderDeferral( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        IDataProviderRequest_Release( &impl->request->IDataProviderRequest_iface );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI deferral_GetIids( IDataProviderDeferral *iface, ULONG *count, IID **iids )
{
    IID *list;

    if (!(list = CoTaskMemAlloc( sizeof(*list) ))) return E_OUTOFMEMORY;
    list[0] = IID_IDataProviderDeferral;
    *count = 1;
    *iids = list;
    return S_OK;
}

static HRESULT WINAPI deferral_GetRuntimeClassName( IDataProviderDeferral *iface, HSTRING *name )
{
    return create_name( L"Windows.ApplicationModel.DataTransfer.DataProviderDeferral", name );
}

static HRESULT WINAPI deferral_GetTrustLevel( IDataProviderDeferral *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI deferral_Complete( IDataProviderDeferral *iface )
{
    struct provider_deferral *impl = impl_from_IDataProviderDeferral( iface );
    struct provider_request *request = impl->request;

    TRACE( "iface %p.\n", iface );

    EnterCriticalSection( &request->cs );
    if (!impl->completed)
    {
        impl->completed = TRUE;
        request->deferrals--;
        request_check_done( request );
    }
    LeaveCriticalSection( &request->cs );
    return S_OK;
}

static const IDataProviderDeferralVtbl deferral_vtbl =
{
    deferral_QueryInterface,
    deferral_AddRef,
    deferral_Release,
    /* IInspectable methods */
    deferral_GetIids,
    deferral_GetRuntimeClassName,
    deferral_GetTrustLevel,
    /* IDataProviderDeferral methods */
    deferral_Complete,
};

static HRESULT WINAPI request_GetDeferral( IDataProviderRequest *iface, IDataProviderDeferral **value )
{
    struct provider_request *impl = impl_from_IDataProviderRequest( iface );
    struct provider_deferral *deferral;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    if (!(deferral = calloc( 1, sizeof(*deferral) ))) return E_OUTOFMEMORY;
    deferral->IDataProviderDeferral_iface.lpVtbl = &deferral_vtbl;
    deferral->ref = 1;
    deferral->request = impl;
    IDataProviderRequest_AddRef( iface );

    EnterCriticalSection( &impl->cs );
    impl->deferrals++;
    LeaveCriticalSection( &impl->cs );

    *value = &deferral->IDataProviderDeferral_iface;
    return S_OK;
}

static HRESULT WINAPI request_SetData( IDataProviderRequest *iface, IInspectable *value )
{
    struct provider_request *impl = impl_from_IDataProviderRequest( iface );
    IInspectable *old;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (value) IInspectable_AddRef( value );
    EnterCriticalSection( &impl->cs );
    if (impl->abandoned)
    {
        LeaveCriticalSection( &impl->cs );
        WARN( "format %s: the data came after the requester gave up.\n", debugstr_hstring( impl->format_id ) );
        if (value) IInspectable_Release( value );
        return S_OK;
    }
    old = impl->data;
    impl->data = value;
    impl->data_set = TRUE;
    LeaveCriticalSection( &impl->cs );
    if (old) IInspectable_Release( old );
    return S_OK;
}

static const IDataProviderRequestVtbl request_vtbl =
{
    request_QueryInterface,
    request_AddRef,
    request_Release,
    /* IInspectable methods */
    request_GetIids,
    request_GetRuntimeClassName,
    request_GetTrustLevel,
    /* IDataProviderRequest methods */
    request_get_FormatId,
    request_get_Deadline,
    request_GetDeferral,
    request_SetData,
};

/* calls the provider, then releases the request */
static void invoke_provider( struct provider_request *request )
{
    HRESULT hr = IDataProviderHandler_Invoke( request->handler, &request->IDataProviderRequest_iface );

    if (FAILED( hr )) WARN( "format %s: the provider failed, hr %#lx.\n", debugstr_hstring( request->format_id ), hr );
    EnterCriticalSection( &request->cs );
    request->returned = TRUE;
    request_check_done( request );
    LeaveCriticalSection( &request->cs );
    IDataProviderRequest_Release( &request->IDataProviderRequest_iface );
}

static DWORD WINAPI provider_thread( void *arg )
{
    HRESULT init = CoInitializeEx( NULL, COINIT_MULTITHREADED );

    invoke_provider( arg );
    if (SUCCEEDED( init )) CoUninitialize();
    return 0;
}

/* calls a provider for a format and returns what it set */
static HRESULT call_provider( IUnknown *handler, const WCHAR *format_id, IInspectable **out )
{
    struct provider_request *request;
    FILETIME now;
    HANDLE thread;
    HRESULT hr;

    *out = NULL;
    if (!(request = calloc( 1, sizeof(*request) ))) return E_OUTOFMEMORY;
    request->IDataProviderRequest_iface.lpVtbl = &request_vtbl;
    request->ref = 1;
    InitializeCriticalSectionEx( &request->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    request->cs.DebugInfo->Spare[0] = (DWORD_PTR)(__FILE__ ": provider_request.cs");
    GetSystemTimeAsFileTime( &now );
    request->deadline.UniversalTime = ((ULONGLONG)now.dwHighDateTime << 32 | now.dwLowDateTime) + PROVIDER_DEADLINE;
    if (FAILED( hr = IUnknown_QueryInterface( handler, &IID_IDataProviderHandler, (void **)&request->handler ) ) ||
        FAILED( hr = WindowsCreateString( format_id, wcslen( format_id ), &request->format_id ) ) ||
        !(request->done = CreateEventW( NULL, TRUE, FALSE, NULL )))
    {
        if (SUCCEEDED( hr )) hr = E_OUTOFMEMORY;
        IDataProviderRequest_Release( &request->IDataProviderRequest_iface );
        return hr;
    }

    TRACE( "calling the provider of %s.\n", debugstr_w( format_id ) );
    IDataProviderRequest_AddRef( &request->IDataProviderRequest_iface );
    /* Clipboard.Flush calls the provider on its own thread, a request from a program on another thread */
    if (flush_thread == GetCurrentThreadId()) invoke_provider( request );
    else if (!(thread = CreateThread( NULL, 0, provider_thread, request, 0, NULL )))
    {
        IDataProviderRequest_Release( &request->IDataProviderRequest_iface );
        IDataProviderRequest_Release( &request->IDataProviderRequest_iface );
        return HRESULT_FROM_WIN32( GetLastError() );
    }
    else CloseHandle( thread );

    hr = S_OK;
    if (!wait_pumping( request->done, RENDER_TIMEOUT ))
    {
        WARN( "format %s: the provider did not finish in time.\n", debugstr_w( format_id ) );
        hr = HRESULT_FROM_WIN32( ERROR_TIMEOUT );
    }
    EnterCriticalSection( &request->cs );
    if (FAILED( hr )) request->abandoned = TRUE;
    else if (!request->data_set || !request->data) hr = DV_E_FORMATETC;
    else
    {
        *out = request->data;
        request->data = NULL;
    }
    LeaveCriticalSection( &request->cs );
    IDataProviderRequest_Release( &request->IDataProviderRequest_iface );
    return hr;
}

/* ---- the data object ---- */

enum clip_kind { CLIP_TEXT, CLIP_HTML, CLIP_BITMAP, CLIP_PNG };

static const struct
{
    const WCHAR *id;
    enum clip_kind kind;
    DWORD tymed;
}
clip_formats[] =
{
    { DATA_FORMAT_TEXT, CLIP_TEXT, TYMED_HGLOBAL },
    { DATA_FORMAT_HTML, CLIP_HTML, TYMED_HGLOBAL },
    { DATA_FORMAT_BITMAP, CLIP_BITMAP, TYMED_GDI },
    { L"PNG", CLIP_PNG, TYMED_ISTREAM },
};

static CLIPFORMAT clip_format_cf( enum clip_kind kind )
{
    switch (kind)
    {
    case CLIP_TEXT: return CF_UNICODETEXT;
    case CLIP_HTML: return registered_format( DATA_FORMAT_HTML );
    case CLIP_BITMAP: return CF_BITMAP;
    case CLIP_PNG: return registered_format( L"PNG" );
    }
    return 0;
}

struct clip_object
{
    IDataObject IDataObject_iface;
    LONG ref;
    struct data_store *store;
    FORMATETC formats[ARRAY_SIZE(clip_formats)];
    UINT index[ARRAY_SIZE(clip_formats)];   /* into clip_formats */
    UINT count;
};

static inline struct clip_object *impl_from_IDataObject( IDataObject *iface )
{
    return CONTAINING_RECORD( iface, struct clip_object, IDataObject_iface );
}

static HRESULT WINAPI object_QueryInterface( IDataObject *iface, REFIID iid, void **out )
{
    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IDataObject ))
    {
        IDataObject_AddRef( iface );
        *out = iface;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI object_AddRef( IDataObject *iface )
{
    return InterlockedIncrement( &impl_from_IDataObject( iface )->ref );
}

static ULONG WINAPI object_Release( IDataObject *iface )
{
    struct clip_object *impl = impl_from_IDataObject( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        TRACE( "releasing the clipboard's data object %p.\n", impl );
        data_store_release( impl->store );
        free( impl );
    }
    return ref;
}

static int find_format( struct clip_object *impl, const FORMATETC *format )
{
    UINT i;

    if (format->dwAspect != DVASPECT_CONTENT || format->lindex != -1) return -1;
    for (i = 0; i < impl->count; i++)
        if (impl->formats[i].cfFormat == format->cfFormat && (impl->formats[i].tymed & format->tymed)) return i;
    return -1;
}

static HGLOBAL global_from_string( HSTRING string, BOOL utf8 )
{
    UINT32 len;
    const WCHAR *str = WindowsGetStringRawBuffer( string, &len );
    HGLOBAL mem;
    char *ptr;
    int size = utf8 ? WideCharToMultiByte( CP_UTF8, 0, str, len, NULL, 0, NULL, NULL ) + 1 : (len + 1) * sizeof(WCHAR);

    if (!(mem = GlobalAlloc( GMEM_MOVEABLE, size )) || !(ptr = GlobalLock( mem )))
    {
        GlobalFree( mem );
        return NULL;
    }
    if (utf8)
    {
        WideCharToMultiByte( CP_UTF8, 0, str, len, ptr, size - 1, NULL, NULL );
        ptr[size - 1] = 0;
    }
    else
    {
        memcpy( ptr, str, len * sizeof(WCHAR) );
        ((WCHAR *)ptr)[len] = 0;
    }
    GlobalUnlock( mem );
    return mem;
}

static HRESULT render( const WCHAR *id, enum clip_kind kind, HSTRING string, IUnknown *object, STGMEDIUM *medium )
{
    HSTRING text = NULL;
    IStream *stream;
    HRESULT hr;

    memset( medium, 0, sizeof(*medium) );
    switch (kind)
    {
    case CLIP_TEXT:
    case CLIP_HTML:
        if (!string && object && FAILED( hr = inspectable_get_string( (IInspectable *)object, &text ) )) return hr;
        if (!(medium->hGlobal = global_from_string( text ? text : string, kind == CLIP_HTML ))) hr = E_OUTOFMEMORY;
        else
        {
            medium->tymed = TYMED_HGLOBAL;
            hr = S_OK;
        }
        WindowsDeleteString( text );
        return hr;

    case CLIP_BITMAP:
        if (!object) return DV_E_FORMATETC;
        if (FAILED( hr = stream_from_object( object, TRUE, &stream ) )) return hr;
        hr = bitmap_from_stream( stream, &medium->hBitmap );
        IStream_Release( stream );
        if (SUCCEEDED( hr )) medium->tymed = TYMED_GDI;
        return hr;

    case CLIP_PNG:
        /* a stream gives its bytes; a stream reference gives nothing, as on Windows */
        if (!object) return DV_E_FORMATETC;
        if (FAILED( hr = stream_from_object( object, FALSE, &stream ) )) return hr;
        hr = copy_stream( stream, &medium->pstm );
        IStream_Release( stream );
        if (SUCCEEDED( hr )) medium->tymed = TYMED_ISTREAM;
        return hr;
    }
    return DV_E_FORMATETC;
}

static HRESULT WINAPI object_GetData( IDataObject *iface, FORMATETC *format, STGMEDIUM *medium )
{
    struct clip_object *impl = impl_from_IDataObject( iface );
    const WCHAR *id;
    IInspectable *provided = NULL;
    IUnknown *object;
    HSTRING string;
    BOOL provider;
    HRESULT hr;
    int i;

    TRACE( "iface %p, format %p (%04x, tymed %#lx), medium %p.\n", iface, format, format ? format->cfFormat : 0,
           format ? format->tymed : 0, medium );

    if (!format || !medium) return E_INVALIDARG;
    if ((i = find_format( impl, format )) < 0) return DV_E_FORMATETC;
    id = clip_formats[impl->index[i]].id;

    if (FAILED( hr = data_store_lookup( impl->store, id, &string, &object, &provider ) )) return hr;
    if (hr == S_FALSE) return DV_E_FORMATETC;
    if (provider)
    {
        if (!providers_allowed())
        {
            TRACE( "format %s: the provider is not called when everything is rendered.\n", debugstr_w( id ) );
            hr = DV_E_FORMATETC;
        }
        else hr = call_provider( object, id, &provided );
        IUnknown_Release( object );
        object = (IUnknown *)provided;
        WindowsDeleteString( string );
        string = NULL;
        if (FAILED( hr )) return hr;
    }
    hr = render( id, clip_formats[impl->index[i]].kind, string, object, medium );
    if (FAILED( hr )) WARN( "format %s not rendered, hr %#lx.\n", debugstr_w( id ), hr );
    WindowsDeleteString( string );
    if (object) IUnknown_Release( object );
    return hr;
}

static HRESULT WINAPI object_GetDataHere( IDataObject *iface, FORMATETC *format, STGMEDIUM *medium )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI object_QueryGetData( IDataObject *iface, FORMATETC *format )
{
    TRACE( "iface %p, format %p.\n", iface, format );
    if (!format) return E_INVALIDARG;
    return find_format( impl_from_IDataObject( iface ), format ) >= 0 ? S_OK : DV_E_FORMATETC;
}

static HRESULT WINAPI object_GetCanonicalFormatEtc( IDataObject *iface, FORMATETC *in, FORMATETC *out )
{
    if (!out) return E_INVALIDARG;
    *out = *in;
    out->ptd = NULL;
    return DATA_S_SAMEFORMATETC;
}

static HRESULT WINAPI object_SetData( IDataObject *iface, FORMATETC *format, STGMEDIUM *medium, BOOL release )
{
    return E_NOTIMPL;
}

/* the enumerator of the formats */
struct format_enum
{
    IEnumFORMATETC IEnumFORMATETC_iface;
    LONG ref;
    struct clip_object *object;
    UINT pos;
};

static inline struct format_enum *impl_from_IEnumFORMATETC( IEnumFORMATETC *iface )
{
    return CONTAINING_RECORD( iface, struct format_enum, IEnumFORMATETC_iface );
}

static HRESULT format_enum_create( struct clip_object *object, UINT pos, IEnumFORMATETC **out );

static HRESULT WINAPI enum_QueryInterface( IEnumFORMATETC *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IEnumFORMATETC ))
    {
        IEnumFORMATETC_AddRef( iface );
        *out = iface;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI enum_AddRef( IEnumFORMATETC *iface )
{
    return InterlockedIncrement( &impl_from_IEnumFORMATETC( iface )->ref );
}

static ULONG WINAPI enum_Release( IEnumFORMATETC *iface )
{
    struct format_enum *impl = impl_from_IEnumFORMATETC( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        IDataObject_Release( &impl->object->IDataObject_iface );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI enum_Next( IEnumFORMATETC *iface, ULONG count, FORMATETC *formats, ULONG *fetched )
{
    struct format_enum *impl = impl_from_IEnumFORMATETC( iface );
    ULONG n = 0;

    while (n < count && impl->pos < impl->object->count) formats[n++] = impl->object->formats[impl->pos++];
    if (fetched) *fetched = n;
    return n == count ? S_OK : S_FALSE;
}

static HRESULT WINAPI enum_Skip( IEnumFORMATETC *iface, ULONG count )
{
    struct format_enum *impl = impl_from_IEnumFORMATETC( iface );

    impl->pos = min( impl->pos + count, impl->object->count );
    return impl->pos < impl->object->count ? S_OK : S_FALSE;
}

static HRESULT WINAPI enum_Reset( IEnumFORMATETC *iface )
{
    impl_from_IEnumFORMATETC( iface )->pos = 0;
    return S_OK;
}

static HRESULT WINAPI enum_Clone( IEnumFORMATETC *iface, IEnumFORMATETC **out )
{
    struct format_enum *impl = impl_from_IEnumFORMATETC( iface );
    return format_enum_create( impl->object, impl->pos, out );
}

static const IEnumFORMATETCVtbl enum_vtbl =
{
    enum_QueryInterface,
    enum_AddRef,
    enum_Release,
    enum_Next,
    enum_Skip,
    enum_Reset,
    enum_Clone,
};

static HRESULT format_enum_create( struct clip_object *object, UINT pos, IEnumFORMATETC **out )
{
    struct format_enum *impl;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IEnumFORMATETC_iface.lpVtbl = &enum_vtbl;
    impl->ref = 1;
    impl->object = object;
    impl->pos = pos;
    IDataObject_AddRef( &object->IDataObject_iface );
    *out = &impl->IEnumFORMATETC_iface;
    return S_OK;
}

static HRESULT WINAPI object_EnumFormatEtc( IDataObject *iface, DWORD direction, IEnumFORMATETC **out )
{
    TRACE( "iface %p, direction %lu, out %p.\n", iface, direction, out );
    if (!out) return E_INVALIDARG;
    if (direction != DATADIR_GET) return E_NOTIMPL;
    return format_enum_create( impl_from_IDataObject( iface ), 0, out );
}

static HRESULT WINAPI object_DAdvise( IDataObject *iface, FORMATETC *format, DWORD flags, IAdviseSink *sink,
                                      DWORD *connection )
{
    return OLE_E_ADVISENOTSUPPORTED;
}

static HRESULT WINAPI object_DUnadvise( IDataObject *iface, DWORD connection )
{
    return OLE_E_ADVISENOTSUPPORTED;
}

static HRESULT WINAPI object_EnumDAdvise( IDataObject *iface, IEnumSTATDATA **out )
{
    return OLE_E_ADVISENOTSUPPORTED;
}

static const IDataObjectVtbl object_vtbl =
{
    object_QueryInterface,
    object_AddRef,
    object_Release,
    object_GetData,
    object_GetDataHere,
    object_QueryGetData,
    object_GetCanonicalFormatEtc,
    object_SetData,
    object_EnumFormatEtc,
    object_DAdvise,
    object_DUnadvise,
    object_EnumDAdvise,
};

HRESULT clipboard_data_object_create( struct data_store *store, IDataObject **out )
{
    struct clip_object *impl;
    IUnknown *object;
    HSTRING string;
    BOOL provider;
    UINT i;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IDataObject_iface.lpVtbl = &object_vtbl;
    impl->ref = 1;
    impl->store = store;
    data_store_addref( store );

    for (i = 0; i < ARRAY_SIZE(clip_formats); i++)
    {
        FORMATETC *format = &impl->formats[impl->count];

        if (data_store_lookup( store, clip_formats[i].id, &string, &object, &provider ) != S_OK) continue;
        WindowsDeleteString( string );
        if (object) IUnknown_Release( object );
        format->cfFormat = clip_format_cf( clip_formats[i].kind );
        format->ptd = NULL;
        format->dwAspect = DVASPECT_CONTENT;
        format->lindex = -1;
        format->tymed = clip_formats[i].tymed;
        impl->index[impl->count++] = i;
        TRACE( "offering %s%s.\n", debugstr_w( clip_formats[i].id ), provider ? " (provider)" : "" );
    }

    *out = &impl->IDataObject_iface;
    return S_OK;
}

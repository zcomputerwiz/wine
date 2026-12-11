/* WinRT Direct3D11CaptureFramePool and Direct3D11CaptureFrame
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

/* What Windows 11 does (host probes):
 * - a pool hands out at most its number of buffers; while they are all queued or held, new frames are dropped;
 * - each buffer is a texture of the pool's size and format on the caller's device (Windows reuses them);
 *   ContentSize is the item's size, which may differ from the texture's;
 * - FrameArrived: a pool from CreateFreeThreaded raises it on a capture thread, one from Create on the dispatcher
 *   queue of the thread that created it or, when that thread had no queue, through that thread's messages (so not
 *   until it pumps them); DispatcherQueue reads NULL;
 * - after Close, TryGetNextFrame and CreateCaptureSession return RO_E_CLOSED; a session's StartCapture still succeeds. */

#include "private.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(capture);

HRESULT WINAPI CreateDirect3D11SurfaceFromDXGISurface( IDXGISurface *surface, IInspectable **out );

struct queued_frame
{
    struct list entry;
    ID3D11Texture2D *texture;
    SizeInt32 content_size;
    TimeSpan time;
};

struct frame_pool
{
    IDirect3D11CaptureFramePool IDirect3D11CaptureFramePool_iface;
    IClosable IClosable_iface;
    IUnknown *marshal;
    struct weak_reference_source weak_reference_source;   /* holds the strong count */

    SRWLOCK lock;
    IDirect3DDevice *device;
    ID3D11Device *d3d11_device;
    DirectXPixelFormat format;
    INT32 buffer_count;
    SizeInt32 size;
    UINT buffers_out;       /* textures handed out: being filled, queued or held in a frame */
    struct list queued;     /* frames not yet taken */
    BOOL has_session;
    BOOL closed;

    BOOL free_threaded;
    IDispatcherQueue *queue;
    HWND window;            /* Create on a thread without a dispatcher queue */
    LONG posted;
    struct event_list frame_arrived;
};

static inline struct frame_pool *impl_from_IDirect3D11CaptureFramePool( IDirect3D11CaptureFramePool *iface )
{
    return CONTAINING_RECORD( iface, struct frame_pool, IDirect3D11CaptureFramePool_iface );
}

struct frame_pool *frame_pool_from_iface( IDirect3D11CaptureFramePool *iface )
{
    return impl_from_IDirect3D11CaptureFramePool( iface );
}

void frame_pool_add_ref( struct frame_pool *pool )
{
    IDirect3D11CaptureFramePool_AddRef( &pool->IDirect3D11CaptureFramePool_iface );
}

void frame_pool_release( struct frame_pool *pool )
{
    IDirect3D11CaptureFramePool_Release( &pool->IDirect3D11CaptureFramePool_iface );
}

static BOOL pixel_format_supported( DirectXPixelFormat format )
{
    return format == DirectXPixelFormat_B8G8R8A8UIntNormalized || format == DirectXPixelFormat_R8G8B8A8UIntNormalized ||
           format == DirectXPixelFormat_R16G16B16A16Float;
}

/* Windows takes 0 and negative counts and rejects 100 (host probe); a pool hands out at least one buffer */
static HRESULT check_parameters( IDirect3DDevice *device, DirectXPixelFormat format, INT32 buffer_count, SizeInt32 size )
{
    if (!device) return E_INVALIDARG;
    if (!pixel_format_supported( format )) return E_INVALIDARG;
    if (size.Width <= 0 || size.Height <= 0) return E_INVALIDARG;
    if (buffer_count >= 100) return E_INVALIDARG;
    return S_OK;
}

static HRESULT get_d3d11_device( IDirect3DDevice *device, ID3D11Device **out )
{
    IDxgiAccess *access;
    HRESULT hr;

    if (FAILED(hr = IDirect3DDevice_QueryInterface( device, &IID_IDxgiAccess, (void **)&access ))) return E_INVALIDARG;
    hr = IDxgiAccess_GetInterface( access, &IID_ID3D11Device, (void **)out );
    IDxgiAccess_Release( access );
    return FAILED(hr) ? E_INVALIDARG : S_OK;
}

/* called with the lock held; returns the textures of the frames not taken */
static void pool_drop_queued( struct frame_pool *pool, struct list *dropped )
{
    list_move_tail( dropped, &pool->queued );
}

static void release_dropped( struct frame_pool *pool, struct list *dropped )
{
    struct queued_frame *frame, *next;

    LIST_FOR_EACH_ENTRY_SAFE( frame, next, dropped, struct queued_frame, entry )
    {
        list_remove( &frame->entry );
        frame_pool_return_buffer( pool, frame->texture );
        free( frame );
    }
}

/* A buffer to fill: the device and the description of the texture to create. S_FALSE when the pool is closed or all
 * its buffers are out. Each frame is a new texture made with its pixels as initial data, so the capture thread never
 * touches the program's immediate context; Windows instead reuses its textures, which programs cannot rely on. */
HRESULT frame_pool_get_buffer( struct frame_pool *pool, ID3D11Device **device, D3D11_TEXTURE2D_DESC *desc )
{
    *device = NULL;

    AcquireSRWLockExclusive( &pool->lock );
    if (pool->closed || pool->buffers_out >= max( pool->buffer_count, 1 ))
    {
        ReleaseSRWLockExclusive( &pool->lock );
        return S_FALSE;
    }
    memset( desc, 0, sizeof(*desc) );
    desc->Width = pool->size.Width;
    desc->Height = pool->size.Height;
    desc->MipLevels = 1;
    desc->ArraySize = 1;
    desc->Format = (DXGI_FORMAT)pool->format;
    desc->SampleDesc.Count = 1;
    desc->Usage = D3D11_USAGE_DEFAULT;
    desc->BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    /* Windows also sets D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE; nothing here needs them */
    pool->buffers_out++;
    ID3D11Device_AddRef( (*device = pool->d3d11_device) );
    ReleaseSRWLockExclusive( &pool->lock );
    return S_OK;
}

/* gives back a buffer, with the texture made for it or without (NULL) */
void frame_pool_return_buffer( struct frame_pool *pool, ID3D11Texture2D *texture )
{
    AcquireSRWLockExclusive( &pool->lock );
    if (pool->buffers_out) pool->buffers_out--;
    ReleaseSRWLockExclusive( &pool->lock );

    if (texture) ID3D11Texture2D_Release( texture );
}

struct arrived_callback
{
    IDispatcherQueueHandler IDispatcherQueueHandler_iface;
    LONG ref;
    struct frame_pool *pool;
};

static inline struct arrived_callback *impl_from_IDispatcherQueueHandler( IDispatcherQueueHandler *iface )
{
    return CONTAINING_RECORD( iface, struct arrived_callback, IDispatcherQueueHandler_iface );
}

static HRESULT WINAPI arrived_callback_QueryInterface( IDispatcherQueueHandler *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IDispatcherQueueHandler ))
    {
        *out = iface;
        IDispatcherQueueHandler_AddRef( iface );
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI arrived_callback_AddRef( IDispatcherQueueHandler *iface )
{
    return InterlockedIncrement( &impl_from_IDispatcherQueueHandler( iface )->ref );
}

static ULONG WINAPI arrived_callback_Release( IDispatcherQueueHandler *iface )
{
    struct arrived_callback *impl = impl_from_IDispatcherQueueHandler( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        frame_pool_release( impl->pool );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI arrived_callback_Invoke( IDispatcherQueueHandler *iface )
{
    struct arrived_callback *impl = impl_from_IDispatcherQueueHandler( iface );
    event_list_invoke( &impl->pool->frame_arrived, (IInspectable *)&impl->pool->IDirect3D11CaptureFramePool_iface );
    return S_OK;
}

static const struct IDispatcherQueueHandlerVtbl arrived_callback_vtbl =
{
    arrived_callback_QueryInterface,
    arrived_callback_AddRef,
    arrived_callback_Release,
    /* IDispatcherQueueHandler methods */
    arrived_callback_Invoke,
};

#define WM_FRAME_ARRIVED (WM_APP + 1)

static LRESULT CALLBACK pool_window_proc( HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam )
{
    if (msg == WM_FRAME_ARRIVED)
    {
        struct frame_pool *pool = (struct frame_pool *)lparam;

        InterlockedExchange( &pool->posted, 0 );
        event_list_invoke( &pool->frame_arrived, (IInspectable *)&pool->IDirect3D11CaptureFramePool_iface );
        frame_pool_release( pool );
        return 0;
    }
    return DefWindowProcW( hwnd, msg, wparam, lparam );
}

static BOOL WINAPI register_pool_window_class( INIT_ONCE *once, void *param, void **context )
{
    WNDCLASSW class = {0};

    class.lpfnWndProc = pool_window_proc;
    GetModuleHandleExW( GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                        (const WCHAR *)pool_window_proc, &class.hInstance );
    class.lpszClassName = L"WineGraphicsCaptureFramePool";
    *context = (void *)class.hInstance;
    return RegisterClassW( &class ) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
}

/* a message-only window of the creating thread, for a pool from Create on a thread without a dispatcher queue */
static HWND create_pool_window(void)
{
    static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
    HINSTANCE instance;

    if (!InitOnceExecuteOnce( &once, register_pool_window_class, NULL, (void **)&instance )) return NULL;
    return CreateWindowExW( 0, L"WineGraphicsCaptureFramePool", NULL, 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, instance, NULL );
}

static void destroy_pool_window( HWND window )
{
    if (GetWindowThreadProcessId( window, NULL ) == GetCurrentThreadId()) DestroyWindow( window );
    else PostMessageW( window, WM_CLOSE, 0, 0 );
}

static void pool_raise_frame_arrived( struct frame_pool *pool )
{
    struct arrived_callback *callback;
    boolean queued = FALSE;

    if (event_list_empty( &pool->frame_arrived )) return;
    if (pool->free_threaded)
    {
        event_list_invoke( &pool->frame_arrived, (IInspectable *)&pool->IDirect3D11CaptureFramePool_iface );
        return;
    }
    if (!pool->queue)
    {
        /* without a dispatcher queue, through the creating thread's messages; one message at a time */
        if (!pool->window || InterlockedExchange( &pool->posted, 1 )) return;
        frame_pool_add_ref( pool );
        if (!PostMessageW( pool->window, WM_FRAME_ARRIVED, 0, (LPARAM)pool ))
        {
            pool->posted = 0;
            frame_pool_release( pool );
        }
        return;
    }
    if (!(callback = calloc( 1, sizeof(*callback) ))) return;
    callback->IDispatcherQueueHandler_iface.lpVtbl = &arrived_callback_vtbl;
    callback->ref = 1;
    callback->pool = pool;
    frame_pool_add_ref( pool );
    if (FAILED(IDispatcherQueue_TryEnqueue( pool->queue, &callback->IDispatcherQueueHandler_iface, &queued )) || !queued)
        TRACE( "the pool's dispatcher queue took no callback.\n" );
    IDispatcherQueueHandler_Release( &callback->IDispatcherQueueHandler_iface );
}

/* takes the texture, which came from frame_pool_get_buffer */
void frame_pool_queue_frame( struct frame_pool *pool, ID3D11Texture2D *texture, SizeInt32 content_size, TimeSpan time )
{
    struct queued_frame *frame;
    BOOL closed;

    if (!(frame = calloc( 1, sizeof(*frame) )))
    {
        frame_pool_return_buffer( pool, texture );
        return;
    }
    frame->texture = texture;
    frame->content_size = content_size;
    frame->time = time;

    AcquireSRWLockExclusive( &pool->lock );
    if (!(closed = pool->closed)) list_add_tail( &pool->queued, &frame->entry );
    ReleaseSRWLockExclusive( &pool->lock );

    if (closed)
    {
        frame_pool_return_buffer( pool, texture );
        free( frame );
        return;
    }
    pool_raise_frame_arrived( pool );
}

struct capture_frame
{
    IDirect3D11CaptureFrame IDirect3D11CaptureFrame_iface;
    IClosable IClosable_iface;
    IUnknown *marshal;
    struct weak_reference_source weak_reference_source;   /* holds the strong count */

    SRWLOCK lock;
    struct frame_pool *pool;
    ID3D11Texture2D *texture;   /* NULL once closed */
    IDirect3DSurface *surface;
    SizeInt32 content_size;
    TimeSpan time;
};

static inline struct capture_frame *impl_from_IDirect3D11CaptureFrame( IDirect3D11CaptureFrame *iface )
{
    return CONTAINING_RECORD( iface, struct capture_frame, IDirect3D11CaptureFrame_iface );
}

static HRESULT WINAPI frame_QueryInterface( IDirect3D11CaptureFrame *iface, REFIID iid, void **out )
{
    struct capture_frame *impl = impl_from_IDirect3D11CaptureFrame( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IDirect3D11CaptureFrame ))
        *out = &impl->IDirect3D11CaptureFrame_iface;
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

static void frame_close( struct capture_frame *impl )
{
    ID3D11Texture2D *texture;

    AcquireSRWLockExclusive( &impl->lock );
    texture = impl->texture;
    impl->texture = NULL;
    ReleaseSRWLockExclusive( &impl->lock );

    if (texture) frame_pool_return_buffer( impl->pool, texture );
}

static ULONG WINAPI frame_AddRef( IDirect3D11CaptureFrame *iface )
{
    return weak_reference_strong_add_ref( &impl_from_IDirect3D11CaptureFrame( iface )->weak_reference_source );
}

static ULONG WINAPI frame_Release( IDirect3D11CaptureFrame *iface )
{
    struct capture_frame *impl = impl_from_IDirect3D11CaptureFrame( iface );
    ULONG ref = weak_reference_strong_release( &impl->weak_reference_source );

    if (!ref)
    {
        frame_close( impl );
        if (impl->surface) IDirect3DSurface_Release( impl->surface );
        frame_pool_release( impl->pool );
        IUnknown_Release( impl->marshal );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI frame_GetIids( IDirect3D11CaptureFrame *iface, ULONG *count, IID **iids )
{
    IID *list;

    if (!(list = CoTaskMemAlloc( 2 * sizeof(*list) ))) return E_OUTOFMEMORY;
    list[0] = IID_IDirect3D11CaptureFrame;
    list[1] = IID_IClosable;
    *count = 2;
    *iids = list;
    return S_OK;
}

static HRESULT WINAPI frame_GetRuntimeClassName( IDirect3D11CaptureFrame *iface, HSTRING *name )
{
    return create_hstring( RuntimeClass_Windows_Graphics_Capture_Direct3D11CaptureFrame, name );
}

static HRESULT WINAPI frame_GetTrustLevel( IDirect3D11CaptureFrame *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

/* the same surface object each time; it stays usable after the frame is closed (host probe) */
static HRESULT WINAPI frame_get_Surface( IDirect3D11CaptureFrame *iface, IDirect3DSurface **value )
{
    struct capture_frame *impl = impl_from_IDirect3D11CaptureFrame( iface );
    BOOL closed;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    AcquireSRWLockShared( &impl->lock );
    closed = !impl->texture;
    ReleaseSRWLockShared( &impl->lock );
    if (closed) return RO_E_CLOSED;
    IDirect3DSurface_AddRef( (*value = impl->surface) );
    return S_OK;
}

static HRESULT WINAPI frame_get_SystemRelativeTime( IDirect3D11CaptureFrame *iface, TimeSpan *value )
{
    struct capture_frame *impl = impl_from_IDirect3D11CaptureFrame( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    *value = impl->time;
    return S_OK;
}

static HRESULT WINAPI frame_get_ContentSize( IDirect3D11CaptureFrame *iface, SizeInt32 *value )
{
    struct capture_frame *impl = impl_from_IDirect3D11CaptureFrame( iface );
    BOOL closed;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    AcquireSRWLockShared( &impl->lock );
    closed = !impl->texture;
    ReleaseSRWLockShared( &impl->lock );
    if (closed) return RO_E_CLOSED;
    *value = impl->content_size;
    return S_OK;
}

static const struct IDirect3D11CaptureFrameVtbl frame_vtbl =
{
    frame_QueryInterface,
    frame_AddRef,
    frame_Release,
    /* IInspectable methods */
    frame_GetIids,
    frame_GetRuntimeClassName,
    frame_GetTrustLevel,
    /* IDirect3D11CaptureFrame methods */
    frame_get_Surface,
    frame_get_SystemRelativeTime,
    frame_get_ContentSize,
};

DEFINE_IINSPECTABLE_( frame_closable, IClosable, struct capture_frame, frame_from_IClosable, IClosable_iface,
                      &impl->IDirect3D11CaptureFrame_iface )

static HRESULT WINAPI frame_closable_Close( IClosable *iface )
{
    struct capture_frame *impl = frame_from_IClosable( iface );

    TRACE( "iface %p.\n", iface );

    frame_close( impl );
    return S_OK;
}

static const struct IClosableVtbl frame_closable_vtbl =
{
    frame_closable_QueryInterface,
    frame_closable_AddRef,
    frame_closable_Release,
    /* IInspectable methods */
    frame_closable_GetIids,
    frame_closable_GetRuntimeClassName,
    frame_closable_GetTrustLevel,
    /* IClosable methods */
    frame_closable_Close,
};

static HRESULT create_frame( struct frame_pool *pool, struct queued_frame *queued, IDirect3D11CaptureFrame **out )
{
    struct capture_frame *impl;
    IDXGISurface *dxgi_surface;
    IInspectable *surface;
    HRESULT hr;

    if (FAILED(hr = ID3D11Texture2D_QueryInterface( queued->texture, &IID_IDXGISurface, (void **)&dxgi_surface ))) return hr;
    hr = CreateDirect3D11SurfaceFromDXGISurface( dxgi_surface, &surface );
    IDXGISurface_Release( dxgi_surface );
    if (FAILED(hr)) return hr;

    if (!(impl = calloc( 1, sizeof(*impl) )))
    {
        IInspectable_Release( surface );
        return E_OUTOFMEMORY;
    }
    impl->IDirect3D11CaptureFrame_iface.lpVtbl = &frame_vtbl;
    impl->IClosable_iface.lpVtbl = &frame_closable_vtbl;
    InitializeSRWLock( &impl->lock );
    if (FAILED(hr = weak_reference_source_init( &impl->weak_reference_source,
                                                (IUnknown *)&impl->IDirect3D11CaptureFrame_iface )))
    {
        IInspectable_Release( surface );
        free( impl );
        return hr;
    }
    if (FAILED(hr = CoCreateFreeThreadedMarshaler( (IUnknown *)&impl->IDirect3D11CaptureFrame_iface, &impl->marshal )))
    {
        weak_reference_strong_release( &impl->weak_reference_source );
        IInspectable_Release( surface );
        free( impl );
        return hr;
    }
    hr = IInspectable_QueryInterface( surface, &IID_IDirect3DSurface, (void **)&impl->surface );
    IInspectable_Release( surface );
    if (FAILED(hr))
    {
        weak_reference_strong_release( &impl->weak_reference_source );
        IUnknown_Release( impl->marshal );
        free( impl );
        return hr;
    }
    impl->pool = pool;
    frame_pool_add_ref( pool );
    impl->texture = queued->texture;
    impl->content_size = queued->content_size;
    impl->time = queued->time;
    *out = &impl->IDirect3D11CaptureFrame_iface;
    return S_OK;
}

static HRESULT WINAPI pool_QueryInterface( IDirect3D11CaptureFramePool *iface, REFIID iid, void **out )
{
    struct frame_pool *impl = impl_from_IDirect3D11CaptureFramePool( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IDirect3D11CaptureFramePool ))
        *out = &impl->IDirect3D11CaptureFramePool_iface;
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

static ULONG WINAPI pool_AddRef( IDirect3D11CaptureFramePool *iface )
{
    struct frame_pool *impl = impl_from_IDirect3D11CaptureFramePool( iface );
    ULONG ref = weak_reference_strong_add_ref( &impl->weak_reference_source );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static void pool_close( struct frame_pool *impl )
{
    struct list dropped = LIST_INIT( dropped );

    AcquireSRWLockExclusive( &impl->lock );
    impl->closed = TRUE;
    pool_drop_queued( impl, &dropped );
    ReleaseSRWLockExclusive( &impl->lock );

    release_dropped( impl, &dropped );
}

static ULONG WINAPI pool_Release( IDirect3D11CaptureFramePool *iface )
{
    struct frame_pool *impl = impl_from_IDirect3D11CaptureFramePool( iface );
    ULONG ref = weak_reference_strong_release( &impl->weak_reference_source );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        /* the frames and the queued callbacks hold the pool, so nothing is out now */
        pool_close( impl );
        event_list_clear( &impl->frame_arrived );
        if (impl->queue) IDispatcherQueue_Release( impl->queue );
        if (impl->window) destroy_pool_window( impl->window );
        ID3D11Device_Release( impl->d3d11_device );
        IDirect3DDevice_Release( impl->device );
        IUnknown_Release( impl->marshal );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI pool_GetIids( IDirect3D11CaptureFramePool *iface, ULONG *count, IID **iids )
{
    IID *list;

    if (!(list = CoTaskMemAlloc( 2 * sizeof(*list) ))) return E_OUTOFMEMORY;
    list[0] = IID_IDirect3D11CaptureFramePool;
    list[1] = IID_IClosable;
    *count = 2;
    *iids = list;
    return S_OK;
}

static HRESULT WINAPI pool_GetRuntimeClassName( IDirect3D11CaptureFramePool *iface, HSTRING *name )
{
    return create_hstring( RuntimeClass_Windows_Graphics_Capture_Direct3D11CaptureFramePool, name );
}

static HRESULT WINAPI pool_GetTrustLevel( IDirect3D11CaptureFramePool *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

/* the new size, format and count apply to the buffers handed out from now on */
static HRESULT WINAPI pool_Recreate( IDirect3D11CaptureFramePool *iface, IDirect3DDevice *device, DirectXPixelFormat format,
                                     INT32 buffer_count, SizeInt32 size )
{
    struct frame_pool *impl = impl_from_IDirect3D11CaptureFramePool( iface );
    ID3D11Device *d3d11_device, *old_d3d11_device;
    IDirect3DDevice *old_device;
    HRESULT hr;

    TRACE( "iface %p, device %p, format %d, buffer_count %d, size %dx%d.\n", iface, device, format, buffer_count,
           size.Width, size.Height );

    if (FAILED(hr = check_parameters( device, format, buffer_count, size ))) return hr;
    if (FAILED(hr = get_d3d11_device( device, &d3d11_device ))) return hr;

    AcquireSRWLockExclusive( &impl->lock );
    if (impl->closed)
    {
        ReleaseSRWLockExclusive( &impl->lock );
        ID3D11Device_Release( d3d11_device );
        return RO_E_CLOSED;
    }
    old_device = impl->device;
    old_d3d11_device = impl->d3d11_device;
    IDirect3DDevice_AddRef( (impl->device = device) );
    impl->d3d11_device = d3d11_device;
    impl->format = format;
    impl->buffer_count = buffer_count;
    impl->size = size;
    ReleaseSRWLockExclusive( &impl->lock );

    ID3D11Device_Release( old_d3d11_device );
    IDirect3DDevice_Release( old_device );
    return S_OK;
}

static HRESULT WINAPI pool_TryGetNextFrame( IDirect3D11CaptureFramePool *iface, IDirect3D11CaptureFrame **result )
{
    struct frame_pool *impl = impl_from_IDirect3D11CaptureFramePool( iface );
    struct queued_frame *queued = NULL;
    struct list *head;
    HRESULT hr;

    TRACE( "iface %p, result %p.\n", iface, result );

    if (!result) return E_POINTER;
    *result = NULL;

    AcquireSRWLockExclusive( &impl->lock );
    if (impl->closed)
    {
        ReleaseSRWLockExclusive( &impl->lock );
        return RO_E_CLOSED;
    }
    if ((head = list_head( &impl->queued )))
    {
        queued = LIST_ENTRY( head, struct queued_frame, entry );
        list_remove( &queued->entry );
    }
    ReleaseSRWLockExclusive( &impl->lock );

    if (!queued) return S_OK;
    if (FAILED(hr = create_frame( impl, queued, result ))) frame_pool_return_buffer( impl, queued->texture );
    free( queued );
    return hr;
}

static HRESULT WINAPI pool_add_FrameArrived( IDirect3D11CaptureFramePool *iface,
                                             ITypedEventHandler_Direct3D11CaptureFramePool_IInspectable *handler,
                                             EventRegistrationToken *token )
{
    struct frame_pool *impl = impl_from_IDirect3D11CaptureFramePool( iface );

    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );

    return event_list_add( &impl->frame_arrived, (IUnknown *)handler, token );
}

static HRESULT WINAPI pool_remove_FrameArrived( IDirect3D11CaptureFramePool *iface, EventRegistrationToken token )
{
    struct frame_pool *impl = impl_from_IDirect3D11CaptureFramePool( iface );

    TRACE( "iface %p, token %#I64x.\n", iface, token.value );

    return event_list_remove( &impl->frame_arrived, token );
}

/* one session per pool: a second one, or an item after that, gives E_UNEXPECTED (host probe) */
static HRESULT WINAPI pool_CreateCaptureSession( IDirect3D11CaptureFramePool *iface, IGraphicsCaptureItem *item,
                                                 IGraphicsCaptureSession **result )
{
    struct frame_pool *impl = impl_from_IDirect3D11CaptureFramePool( iface );
    HRESULT hr;

    TRACE( "iface %p, item %p, result %p.\n", iface, item, result );

    if (!result) return E_POINTER;
    *result = NULL;

    AcquireSRWLockExclusive( &impl->lock );
    if (impl->closed) hr = RO_E_CLOSED;
    else if (impl->has_session) hr = E_UNEXPECTED;
    else if (!item) hr = E_INVALIDARG;
    else hr = S_OK;
    if (SUCCEEDED(hr)) impl->has_session = TRUE;
    ReleaseSRWLockExclusive( &impl->lock );
    if (FAILED(hr)) return hr;

    if (FAILED(hr = create_capture_session( impl, item, result )))
    {
        AcquireSRWLockExclusive( &impl->lock );
        impl->has_session = FALSE;
        ReleaseSRWLockExclusive( &impl->lock );
    }
    return hr;
}

static HRESULT WINAPI pool_get_DispatcherQueue( IDirect3D11CaptureFramePool *iface, IDispatcherQueue **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    *value = NULL;
    return S_OK;
}

static const struct IDirect3D11CaptureFramePoolVtbl pool_vtbl =
{
    pool_QueryInterface,
    pool_AddRef,
    pool_Release,
    /* IInspectable methods */
    pool_GetIids,
    pool_GetRuntimeClassName,
    pool_GetTrustLevel,
    /* IDirect3D11CaptureFramePool methods */
    pool_Recreate,
    pool_TryGetNextFrame,
    pool_add_FrameArrived,
    pool_remove_FrameArrived,
    pool_CreateCaptureSession,
    pool_get_DispatcherQueue,
};

DEFINE_IINSPECTABLE_( pool_closable, IClosable, struct frame_pool, pool_from_IClosable, IClosable_iface,
                      &impl->IDirect3D11CaptureFramePool_iface )

static HRESULT WINAPI pool_closable_Close( IClosable *iface )
{
    struct frame_pool *impl = pool_from_IClosable( iface );

    TRACE( "iface %p.\n", iface );

    pool_close( impl );
    return S_OK;
}

static const struct IClosableVtbl pool_closable_vtbl =
{
    pool_closable_QueryInterface,
    pool_closable_AddRef,
    pool_closable_Release,
    /* IInspectable methods */
    pool_closable_GetIids,
    pool_closable_GetRuntimeClassName,
    pool_closable_GetTrustLevel,
    /* IClosable methods */
    pool_closable_Close,
};

static IDispatcherQueue *current_dispatcher_queue(void)
{
    static const WCHAR *name = RuntimeClass_Windows_System_DispatcherQueue;
    IDispatcherQueueStatics *statics;
    IDispatcherQueue *queue = NULL;
    HSTRING str;

    if (FAILED(WindowsCreateString( name, wcslen( name ), &str ))) return NULL;
    if (SUCCEEDED(RoGetActivationFactory( str, &IID_IDispatcherQueueStatics, (void **)&statics )))
    {
        if (FAILED(IDispatcherQueueStatics_GetForCurrentThread( statics, &queue ))) queue = NULL;
        IDispatcherQueueStatics_Release( statics );
    }
    WindowsDeleteString( str );
    return queue;
}

static HRESULT create_pool( IDirect3DDevice *device, DirectXPixelFormat format, INT32 buffer_count, SizeInt32 size,
                            BOOL free_threaded, IDirect3D11CaptureFramePool **out )
{
    struct frame_pool *impl;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if (FAILED(hr = check_parameters( device, format, buffer_count, size ))) return hr;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    if (FAILED(hr = get_d3d11_device( device, &impl->d3d11_device )))
    {
        free( impl );
        return hr;
    }
    impl->IDirect3D11CaptureFramePool_iface.lpVtbl = &pool_vtbl;
    impl->IClosable_iface.lpVtbl = &pool_closable_vtbl;
    InitializeSRWLock( &impl->lock );
    if (FAILED(hr = weak_reference_source_init( &impl->weak_reference_source,
                                                (IUnknown *)&impl->IDirect3D11CaptureFramePool_iface )))
    {
        ID3D11Device_Release( impl->d3d11_device );
        free( impl );
        return hr;
    }
    IDirect3DDevice_AddRef( (impl->device = device) );
    impl->format = format;
    impl->buffer_count = buffer_count;
    impl->size = size;
    list_init( &impl->queued );
    event_list_init( &impl->frame_arrived );
    impl->free_threaded = free_threaded;
    if (!free_threaded && !(impl->queue = current_dispatcher_queue())) impl->window = create_pool_window();
    if (FAILED(hr = CoCreateFreeThreadedMarshaler( (IUnknown *)&impl->IDirect3D11CaptureFramePool_iface, &impl->marshal )))
    {
        if (impl->queue) IDispatcherQueue_Release( impl->queue );
        if (impl->window) DestroyWindow( impl->window );
        weak_reference_strong_release( &impl->weak_reference_source );
        ID3D11Device_Release( impl->d3d11_device );
        IDirect3DDevice_Release( impl->device );
        free( impl );
        return hr;
    }

    TRACE( "created pool %p, %dx%d, format %d, %d buffers, %s, queue %p.\n", impl, size.Width, size.Height, format,
           buffer_count, free_threaded ? "free-threaded" : "on the creating thread", impl->queue );
    *out = &impl->IDirect3D11CaptureFramePool_iface;
    return S_OK;
}

struct pool_factory
{
    IActivationFactory IActivationFactory_iface;
    IDirect3D11CaptureFramePoolStatics IDirect3D11CaptureFramePoolStatics_iface;
    IDirect3D11CaptureFramePoolStatics2 IDirect3D11CaptureFramePoolStatics2_iface;
};

static inline struct pool_factory *pool_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct pool_factory, IActivationFactory_iface );
}

static HRESULT WINAPI pool_factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct pool_factory *impl = pool_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IActivationFactory ))
        *out = &impl->IActivationFactory_iface;
    else if (IsEqualGUID( iid, &IID_IDirect3D11CaptureFramePoolStatics ))
        *out = &impl->IDirect3D11CaptureFramePoolStatics_iface;
    else if (IsEqualGUID( iid, &IID_IDirect3D11CaptureFramePoolStatics2 ))
        *out = &impl->IDirect3D11CaptureFramePoolStatics2_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IInspectable_AddRef( (IInspectable *)*out );
    return S_OK;
}

DEFINE_STATIC_FACTORY_IINSPECTABLE( pool_factory, struct pool_factory, RuntimeClass_Windows_Graphics_Capture_Direct3D11CaptureFramePool )

static const struct IActivationFactoryVtbl pool_factory_vtbl =
{
    pool_factory_QueryInterface,
    pool_factory_AddRef,
    pool_factory_Release,
    /* IInspectable methods */
    pool_factory_GetIids,
    pool_factory_GetRuntimeClassName,
    pool_factory_GetTrustLevel,
    /* IActivationFactory methods */
    pool_factory_ActivateInstance,
};

DEFINE_IINSPECTABLE( pool_statics, IDirect3D11CaptureFramePoolStatics, struct pool_factory, IActivationFactory_iface )

static HRESULT WINAPI pool_statics_Create( IDirect3D11CaptureFramePoolStatics *iface, IDirect3DDevice *device,
                                           DirectXPixelFormat format, INT32 buffer_count, SizeInt32 size,
                                           IDirect3D11CaptureFramePool **result )
{
    TRACE( "iface %p, device %p, format %d, buffer_count %d, size %dx%d, result %p.\n", iface, device, format,
           buffer_count, size.Width, size.Height, result );
    return create_pool( device, format, buffer_count, size, FALSE, result );
}

static const struct IDirect3D11CaptureFramePoolStaticsVtbl pool_statics_vtbl =
{
    pool_statics_QueryInterface,
    pool_statics_AddRef,
    pool_statics_Release,
    /* IInspectable methods */
    pool_statics_GetIids,
    pool_statics_GetRuntimeClassName,
    pool_statics_GetTrustLevel,
    /* IDirect3D11CaptureFramePoolStatics methods */
    pool_statics_Create,
};

DEFINE_IINSPECTABLE( pool_statics2, IDirect3D11CaptureFramePoolStatics2, struct pool_factory, IActivationFactory_iface )

static HRESULT WINAPI pool_statics2_CreateFreeThreaded( IDirect3D11CaptureFramePoolStatics2 *iface, IDirect3DDevice *device,
                                                        DirectXPixelFormat format, INT32 buffer_count, SizeInt32 size,
                                                        IDirect3D11CaptureFramePool **result )
{
    TRACE( "iface %p, device %p, format %d, buffer_count %d, size %dx%d, result %p.\n", iface, device, format,
           buffer_count, size.Width, size.Height, result );
    return create_pool( device, format, buffer_count, size, TRUE, result );
}

static const struct IDirect3D11CaptureFramePoolStatics2Vtbl pool_statics2_vtbl =
{
    pool_statics2_QueryInterface,
    pool_statics2_AddRef,
    pool_statics2_Release,
    /* IInspectable methods */
    pool_statics2_GetIids,
    pool_statics2_GetRuntimeClassName,
    pool_statics2_GetTrustLevel,
    /* IDirect3D11CaptureFramePoolStatics2 methods */
    pool_statics2_CreateFreeThreaded,
};

static struct pool_factory pool_statics =
{
    {&pool_factory_vtbl},
    {&pool_statics_vtbl},
    {&pool_statics2_vtbl},
};

IActivationFactory *pool_factory = &pool_statics.IActivationFactory_iface;

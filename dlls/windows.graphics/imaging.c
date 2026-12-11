/* Windows.Graphics.Imaging.SoftwareBitmap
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
 * - a SoftwareBitmap is a WIC bitmap: ISoftwareBitmapNative::GetData gives it, CreateFromWICBitmap wraps the caller's
 *   bitmap without copying, rows are 4-byte aligned, and LockBuffer is a WIC lock (reads share it, anything else is
 *   exclusive; a refused lock is E_ACCESSDENIED);
 * - a lock lasts until the BitmapBuffer and every reference made from it are closed or gone;
 * - Convert gives what the WIC format converter gives, byte for byte (premultiply, unpremultiply, gray);
 * - Copy gives 96 dpi, Convert keeps the source's dpi; a read-only view shares the pixels and the dpi;
 * - a closed bitmap refuses LockBuffer with RO_E_CLOSED and reads 0 for its properties. */

#include "private.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(imaging);

#define MF_E_UNSUPPORTED_FORMAT_PAIR ((HRESULT)0xc00d3e8c)
#define MF_E_INVALIDMEDIATYPE ((HRESULT)0xc00d36b4)

static const struct
{
    BitmapPixelFormat format;
    BitmapAlphaMode alpha;
    const GUID *wic;
}
pixel_formats[] =
{
    {BitmapPixelFormat_Bgra8, BitmapAlphaMode_Premultiplied, &GUID_WICPixelFormat32bppPBGRA},
    {BitmapPixelFormat_Bgra8, BitmapAlphaMode_Straight, &GUID_WICPixelFormat32bppBGRA},
    {BitmapPixelFormat_Bgra8, BitmapAlphaMode_Ignore, &GUID_WICPixelFormat32bppBGR},
    {BitmapPixelFormat_Rgba8, BitmapAlphaMode_Premultiplied, &GUID_WICPixelFormat32bppPRGBA},
    {BitmapPixelFormat_Rgba8, BitmapAlphaMode_Straight, &GUID_WICPixelFormat32bppRGBA},
    {BitmapPixelFormat_Rgba8, BitmapAlphaMode_Ignore, &GUID_WICPixelFormat32bppRGB},
    {BitmapPixelFormat_Gray8, BitmapAlphaMode_Ignore, &GUID_WICPixelFormat8bppGray},
    {BitmapPixelFormat_Gray16, BitmapAlphaMode_Ignore, &GUID_WICPixelFormat16bppGray},
    {BitmapPixelFormat_Rgba16, BitmapAlphaMode_Premultiplied, &GUID_WICPixelFormat64bppPRGBA},
    {BitmapPixelFormat_Rgba16, BitmapAlphaMode_Straight, &GUID_WICPixelFormat64bppRGBA},
    {BitmapPixelFormat_Rgba16, BitmapAlphaMode_Ignore, &GUID_WICPixelFormat64bppRGB},
};

static const GUID *wic_format( BitmapPixelFormat format, BitmapAlphaMode alpha )
{
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(pixel_formats); i++)
        if (pixel_formats[i].format == format && pixel_formats[i].alpha == alpha) return pixel_formats[i].wic;
    return NULL;
}

static BOOL format_from_wic( const GUID *wic, BitmapPixelFormat *format, BitmapAlphaMode *alpha )
{
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(pixel_formats); i++)
    {
        if (!IsEqualGUID( pixel_formats[i].wic, wic )) continue;
        *format = pixel_formats[i].format;
        *alpha = pixel_formats[i].alpha;
        return TRUE;
    }
    return FALSE;
}

static BOOL is_yuv_format( BitmapPixelFormat format )
{
    return format == BitmapPixelFormat_Nv12 || format == BitmapPixelFormat_P010 || format == BitmapPixelFormat_Yuy2;
}

/* Windows' answers for a format and alpha mode that do not go together (host probes) */
static HRESULT check_format( BitmapPixelFormat format, BitmapAlphaMode alpha )
{
    if (alpha > BitmapAlphaMode_Ignore) return E_INVALIDARG;
    if (is_yuv_format( format ))
    {
        if (alpha != BitmapAlphaMode_Ignore) return E_INVALIDARG;
        FIXME( "pixel format %d not supported.\n", format );
        return E_NOTIMPL;
    }
    return wic_format( format, alpha ) ? S_OK : E_INVALIDARG;
}

static BitmapAlphaMode default_alpha( BitmapPixelFormat format )
{
    if (format == BitmapPixelFormat_Bgra8 || format == BitmapPixelFormat_Rgba8 || format == BitmapPixelFormat_Rgba16)
        return BitmapAlphaMode_Straight;
    return BitmapAlphaMode_Ignore;
}

static IWICImagingFactory *wic_factory;

static BOOL WINAPI init_wic_factory( INIT_ONCE *once, void *param, void **context )
{
    HRESULT hr = WICCreateImagingFactory_Proxy( WINCODEC_SDK_VERSION, &wic_factory );
    if (FAILED(hr)) ERR( "no WIC factory, hr %#lx.\n", hr );
    return SUCCEEDED(hr);
}

static IWICImagingFactory *get_wic_factory(void)
{
    static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
    InitOnceExecuteOnce( &once, init_wic_factory, NULL, NULL );
    return wic_factory;
}

/* the memory reference a BitmapBuffer hands out */

struct buffer_reference
{
    IMemoryBufferReference IMemoryBufferReference_iface;
    IClosable IClosable_iface;
    IMemoryBufferByteAccess IMemoryBufferByteAccess_iface;
    LONG ref;

    struct bitmap_buffer *buffer;
    SRWLOCK lock;
    BOOL closed;
    struct list closed_handlers;
    LONG next_token;
};

struct closed_handler
{
    struct list entry;
    ITypedEventHandler_IMemoryBufferReference_IInspectable *handler;
    INT64 token;
};

struct bitmap_buffer
{
    IBitmapBuffer IBitmapBuffer_iface;
    IMemoryBuffer IMemoryBuffer_iface;
    IClosable IClosable_iface;
    LONG ref;

    SRWLOCK lock;
    IWICBitmapLock *wic_lock;   /* NULL once the last user closed */
    LONG users;                 /* the buffer until closed, and each open reference */
    BOOL closed;
    BYTE *data;
    UINT size;
    BitmapPlaneDescription plane;
};

static void buffer_drop_user( struct bitmap_buffer *buffer )
{
    IWICBitmapLock *wic_lock = NULL;

    AcquireSRWLockExclusive( &buffer->lock );
    if (!--buffer->users)
    {
        wic_lock = buffer->wic_lock;
        buffer->wic_lock = NULL;
        buffer->data = NULL;
        buffer->size = 0;
    }
    ReleaseSRWLockExclusive( &buffer->lock );
    if (wic_lock) IWICBitmapLock_Release( wic_lock );
}

static inline struct buffer_reference *impl_from_IMemoryBufferReference( IMemoryBufferReference *iface )
{
    return CONTAINING_RECORD( iface, struct buffer_reference, IMemoryBufferReference_iface );
}

static HRESULT WINAPI reference_QueryInterface( IMemoryBufferReference *iface, REFIID iid, void **out )
{
    struct buffer_reference *impl = impl_from_IMemoryBufferReference( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IMemoryBufferReference ))
        *out = &impl->IMemoryBufferReference_iface;
    else if (IsEqualGUID( iid, &IID_IClosable ))
        *out = &impl->IClosable_iface;
    else if (IsEqualGUID( iid, &IID_IMemoryBufferByteAccess ))
        *out = &impl->IMemoryBufferByteAccess_iface;
    else
    {
        *out = NULL;
        return E_NOINTERFACE;
    }
    IUnknown_AddRef( (IUnknown *)*out );
    return S_OK;
}

static ULONG WINAPI reference_AddRef( IMemoryBufferReference *iface )
{
    return InterlockedIncrement( &impl_from_IMemoryBufferReference( iface )->ref );
}

static void reference_close( struct buffer_reference *impl )
{
    struct closed_handler *handler, *next;
    struct list handlers;
    BOOL was_closed;

    AcquireSRWLockExclusive( &impl->lock );
    was_closed = impl->closed;
    impl->closed = TRUE;
    list_init( &handlers );
    list_move_tail( &handlers, &impl->closed_handlers );
    ReleaseSRWLockExclusive( &impl->lock );

    if (was_closed) return;
    buffer_drop_user( impl->buffer );
    LIST_FOR_EACH_ENTRY_SAFE( handler, next, &handlers, struct closed_handler, entry )
    {
        ITypedEventHandler_IMemoryBufferReference_IInspectable_Invoke( handler->handler,
                                                                        &impl->IMemoryBufferReference_iface, NULL );
        ITypedEventHandler_IMemoryBufferReference_IInspectable_Release( handler->handler );
        list_remove( &handler->entry );
        free( handler );
    }
}

static ULONG WINAPI reference_Release( IMemoryBufferReference *iface )
{
    struct buffer_reference *impl = impl_from_IMemoryBufferReference( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        struct closed_handler *handler, *next;

        if (!impl->closed) buffer_drop_user( impl->buffer );
        LIST_FOR_EACH_ENTRY_SAFE( handler, next, &impl->closed_handlers, struct closed_handler, entry )
        {
            ITypedEventHandler_IMemoryBufferReference_IInspectable_Release( handler->handler );
            free( handler );
        }
        IBitmapBuffer_Release( &impl->buffer->IBitmapBuffer_iface );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI reference_GetIids( IMemoryBufferReference *iface, ULONG *count, IID **iids )
{
    FIXME( "iface %p, count %p, iids %p stub!\n", iface, count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI reference_GetRuntimeClassName( IMemoryBufferReference *iface, HSTRING *name )
{
    FIXME( "iface %p, name %p stub!\n", iface, name );
    return E_NOTIMPL;
}

static HRESULT WINAPI reference_GetTrustLevel( IMemoryBufferReference *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static void reference_get_data( struct buffer_reference *impl, BYTE **data, UINT32 *size )
{
    *data = NULL;
    *size = 0;
    AcquireSRWLockShared( &impl->lock );
    if (!impl->closed)
    {
        AcquireSRWLockShared( &impl->buffer->lock );
        *data = impl->buffer->data;
        *size = impl->buffer->size;
        ReleaseSRWLockShared( &impl->buffer->lock );
    }
    ReleaseSRWLockShared( &impl->lock );
}

static HRESULT WINAPI reference_get_Capacity( IMemoryBufferReference *iface, UINT32 *value )
{
    BYTE *data;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    reference_get_data( impl_from_IMemoryBufferReference( iface ), &data, value );
    return S_OK;
}

static HRESULT WINAPI reference_add_Closed( IMemoryBufferReference *iface,
                                            ITypedEventHandler_IMemoryBufferReference_IInspectable *handler,
                                            EventRegistrationToken *token )
{
    struct buffer_reference *impl = impl_from_IMemoryBufferReference( iface );
    struct closed_handler *entry;

    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );

    if (!handler || !token) return E_POINTER;
    if (!(entry = calloc( 1, sizeof(*entry) ))) return E_OUTOFMEMORY;
    ITypedEventHandler_IMemoryBufferReference_IInspectable_AddRef( (entry->handler = handler) );
    entry->token = InterlockedIncrement( &impl->next_token );
    token->value = entry->token;
    AcquireSRWLockExclusive( &impl->lock );
    list_add_tail( &impl->closed_handlers, &entry->entry );
    ReleaseSRWLockExclusive( &impl->lock );
    return S_OK;
}

static HRESULT WINAPI reference_remove_Closed( IMemoryBufferReference *iface, EventRegistrationToken token )
{
    struct buffer_reference *impl = impl_from_IMemoryBufferReference( iface );
    struct closed_handler *entry, *found = NULL;

    TRACE( "iface %p, token %#I64x.\n", iface, token.value );

    AcquireSRWLockExclusive( &impl->lock );
    LIST_FOR_EACH_ENTRY( entry, &impl->closed_handlers, struct closed_handler, entry )
    {
        if (entry->token != token.value) continue;
        list_remove( &entry->entry );
        found = entry;
        break;
    }
    ReleaseSRWLockExclusive( &impl->lock );
    if (found)
    {
        ITypedEventHandler_IMemoryBufferReference_IInspectable_Release( found->handler );
        free( found );
    }
    return S_OK;
}

static const struct IMemoryBufferReferenceVtbl reference_vtbl =
{
    reference_QueryInterface,
    reference_AddRef,
    reference_Release,
    reference_GetIids,
    reference_GetRuntimeClassName,
    reference_GetTrustLevel,
    reference_get_Capacity,
    reference_add_Closed,
    reference_remove_Closed,
};

DEFINE_IINSPECTABLE_( reference_closable, IClosable, struct buffer_reference, reference_from_IClosable, IClosable_iface,
                      &impl->IMemoryBufferReference_iface )
static HRESULT WINAPI reference_closable_Close( IClosable *iface )
{
    TRACE( "iface %p.\n", iface );
    reference_close( reference_from_IClosable( iface ) );
    return S_OK;
}

static const struct IClosableVtbl reference_closable_vtbl =
{
    reference_closable_QueryInterface,
    reference_closable_AddRef,
    reference_closable_Release,
    reference_closable_GetIids,
    reference_closable_GetRuntimeClassName,
    reference_closable_GetTrustLevel,
    reference_closable_Close,
};

static inline struct buffer_reference *impl_from_IMemoryBufferByteAccess( IMemoryBufferByteAccess *iface )
{
    return CONTAINING_RECORD( iface, struct buffer_reference, IMemoryBufferByteAccess_iface );
}

static HRESULT WINAPI byte_access_QueryInterface( IMemoryBufferByteAccess *iface, REFIID iid, void **out )
{
    struct buffer_reference *impl = impl_from_IMemoryBufferByteAccess( iface );
    return IMemoryBufferReference_QueryInterface( &impl->IMemoryBufferReference_iface, iid, out );
}

static ULONG WINAPI byte_access_AddRef( IMemoryBufferByteAccess *iface )
{
    struct buffer_reference *impl = impl_from_IMemoryBufferByteAccess( iface );
    return IMemoryBufferReference_AddRef( &impl->IMemoryBufferReference_iface );
}

static ULONG WINAPI byte_access_Release( IMemoryBufferByteAccess *iface )
{
    struct buffer_reference *impl = impl_from_IMemoryBufferByteAccess( iface );
    return IMemoryBufferReference_Release( &impl->IMemoryBufferReference_iface );
}

/* after Close: NULL and 0, S_OK (host probe) */
static HRESULT WINAPI byte_access_GetBuffer( IMemoryBufferByteAccess *iface, BYTE **value, UINT32 *capacity )
{
    TRACE( "iface %p, value %p, capacity %p.\n", iface, value, capacity );

    if (!value || !capacity) return E_POINTER;
    reference_get_data( impl_from_IMemoryBufferByteAccess( iface ), value, capacity );
    return S_OK;
}

static const struct IMemoryBufferByteAccessVtbl byte_access_vtbl =
{
    byte_access_QueryInterface,
    byte_access_AddRef,
    byte_access_Release,
    byte_access_GetBuffer,
};

/* BitmapBuffer */

static inline struct bitmap_buffer *impl_from_IBitmapBuffer( IBitmapBuffer *iface )
{
    return CONTAINING_RECORD( iface, struct bitmap_buffer, IBitmapBuffer_iface );
}

static HRESULT WINAPI buffer_QueryInterface( IBitmapBuffer *iface, REFIID iid, void **out )
{
    struct bitmap_buffer *impl = impl_from_IBitmapBuffer( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IBitmapBuffer ))
        *out = &impl->IBitmapBuffer_iface;
    else if (IsEqualGUID( iid, &IID_IMemoryBuffer ))
        *out = &impl->IMemoryBuffer_iface;
    else if (IsEqualGUID( iid, &IID_IClosable ))
        *out = &impl->IClosable_iface;
    else
    {
        *out = NULL;
        return E_NOINTERFACE;
    }
    IUnknown_AddRef( (IUnknown *)*out );
    return S_OK;
}

static ULONG WINAPI buffer_AddRef( IBitmapBuffer *iface )
{
    return InterlockedIncrement( &impl_from_IBitmapBuffer( iface )->ref );
}

static void buffer_close( struct bitmap_buffer *impl )
{
    BOOL was_closed;

    AcquireSRWLockExclusive( &impl->lock );
    was_closed = impl->closed;
    impl->closed = TRUE;
    ReleaseSRWLockExclusive( &impl->lock );
    if (!was_closed) buffer_drop_user( impl );
}

static ULONG WINAPI buffer_Release( IBitmapBuffer *iface )
{
    struct bitmap_buffer *impl = impl_from_IBitmapBuffer( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    /* references hold the buffer, so none is left now */
    if (!ref)
    {
        buffer_close( impl );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI buffer_GetIids( IBitmapBuffer *iface, ULONG *count, IID **iids )
{
    FIXME( "iface %p, count %p, iids %p stub!\n", iface, count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI buffer_GetRuntimeClassName( IBitmapBuffer *iface, HSTRING *name )
{
    static const WCHAR class_name[] = L"Windows.Graphics.Imaging.BitmapBuffer";
    TRACE( "iface %p, name %p.\n", iface, name );
    return WindowsCreateString( class_name, ARRAY_SIZE(class_name) - 1, name );
}

static HRESULT WINAPI buffer_GetTrustLevel( IBitmapBuffer *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI buffer_GetPlaneCount( IBitmapBuffer *iface, INT32 *value )
{
    struct bitmap_buffer *impl = impl_from_IBitmapBuffer( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    if (impl->closed) return RO_E_CLOSED;
    *value = 1;
    return S_OK;
}

static HRESULT WINAPI buffer_GetPlaneDescription( IBitmapBuffer *iface, INT32 index, BitmapPlaneDescription *value )
{
    struct bitmap_buffer *impl = impl_from_IBitmapBuffer( iface );

    TRACE( "iface %p, index %d, value %p.\n", iface, index, value );

    if (!value) return E_POINTER;
    if (impl->closed) return RO_E_CLOSED;
    if (index) return E_INVALIDARG;
    *value = impl->plane;
    return S_OK;
}

static const struct IBitmapBufferVtbl buffer_vtbl =
{
    buffer_QueryInterface,
    buffer_AddRef,
    buffer_Release,
    buffer_GetIids,
    buffer_GetRuntimeClassName,
    buffer_GetTrustLevel,
    buffer_GetPlaneCount,
    buffer_GetPlaneDescription,
};

DEFINE_IINSPECTABLE( buffer_memory, IMemoryBuffer, struct bitmap_buffer, IBitmapBuffer_iface )

static HRESULT WINAPI buffer_memory_CreateReference( IMemoryBuffer *iface, IMemoryBufferReference **value )
{
    struct bitmap_buffer *impl = impl_from_IMemoryBuffer( iface );
    struct buffer_reference *reference;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    if (!(reference = calloc( 1, sizeof(*reference) ))) return E_OUTOFMEMORY;
    reference->IMemoryBufferReference_iface.lpVtbl = &reference_vtbl;
    reference->IClosable_iface.lpVtbl = &reference_closable_vtbl;
    reference->IMemoryBufferByteAccess_iface.lpVtbl = &byte_access_vtbl;
    reference->ref = 1;
    InitializeSRWLock( &reference->lock );
    list_init( &reference->closed_handlers );
    reference->buffer = impl;
    IBitmapBuffer_AddRef( &impl->IBitmapBuffer_iface );

    /* a reference made once the lock is gone sees no memory (Windows still makes one after Close) */
    AcquireSRWLockExclusive( &impl->lock );
    if (impl->wic_lock) impl->users++;
    else reference->closed = TRUE;
    ReleaseSRWLockExclusive( &impl->lock );

    *value = &reference->IMemoryBufferReference_iface;
    return S_OK;
}

static const struct IMemoryBufferVtbl buffer_memory_vtbl =
{
    buffer_memory_QueryInterface,
    buffer_memory_AddRef,
    buffer_memory_Release,
    buffer_memory_GetIids,
    buffer_memory_GetRuntimeClassName,
    buffer_memory_GetTrustLevel,
    buffer_memory_CreateReference,
};

DEFINE_IINSPECTABLE_( buffer_closable, IClosable, struct bitmap_buffer, buffer_from_IClosable, IClosable_iface,
                      &impl->IBitmapBuffer_iface )
static HRESULT WINAPI buffer_closable_Close( IClosable *iface )
{
    TRACE( "iface %p.\n", iface );
    buffer_close( buffer_from_IClosable( iface ) );
    return S_OK;
}

static const struct IClosableVtbl buffer_closable_vtbl =
{
    buffer_closable_QueryInterface,
    buffer_closable_AddRef,
    buffer_closable_Release,
    buffer_closable_GetIids,
    buffer_closable_GetRuntimeClassName,
    buffer_closable_GetTrustLevel,
    buffer_closable_Close,
};

static HRESULT create_bitmap_buffer( IWICBitmap *bitmap, BitmapBufferAccessMode mode, IBitmapBuffer **out )
{
    struct bitmap_buffer *impl;
    IWICBitmapLock *wic_lock;
    UINT width, height, stride;
    WICRect rect = {0};
    HRESULT hr;

    IWICBitmap_GetSize( bitmap, &width, &height );
    rect.Width = width;
    rect.Height = height;
    hr = IWICBitmap_Lock( bitmap, &rect, mode == BitmapBufferAccessMode_Read ? WICBitmapLockRead
                                                                            : WICBitmapLockRead | WICBitmapLockWrite,
                          &wic_lock );
    if (hr == WINCODEC_ERR_ALREADYLOCKED) return E_ACCESSDENIED;
    if (FAILED(hr)) return hr;

    if (!(impl = calloc( 1, sizeof(*impl) )))
    {
        IWICBitmapLock_Release( wic_lock );
        return E_OUTOFMEMORY;
    }
    impl->IBitmapBuffer_iface.lpVtbl = &buffer_vtbl;
    impl->IMemoryBuffer_iface.lpVtbl = &buffer_memory_vtbl;
    impl->IClosable_iface.lpVtbl = &buffer_closable_vtbl;
    impl->ref = 1;
    InitializeSRWLock( &impl->lock );
    impl->wic_lock = wic_lock;
    impl->users = 1;
    IWICBitmapLock_GetDataPointer( wic_lock, &impl->size, &impl->data );
    IWICBitmapLock_GetStride( wic_lock, &stride );
    impl->plane.StartIndex = 0;
    impl->plane.Width = width;
    impl->plane.Height = height;
    impl->plane.Stride = stride;
    *out = &impl->IBitmapBuffer_iface;
    return S_OK;
}

/* SoftwareBitmap */

struct software_bitmap
{
    ISoftwareBitmap ISoftwareBitmap_iface;
    IClosable IClosable_iface;
    ISoftwareBitmapNative ISoftwareBitmapNative_iface;
    struct weak_reference_source weak_reference_source;   /* holds the strong count */
    IUnknown *marshal;

    SRWLOCK lock;
    IWICBitmap *wic;            /* NULL once closed */
    BitmapPixelFormat format;
    BitmapAlphaMode alpha;
    INT32 width;
    INT32 height;
    BOOL read_only;
    double dpi_x;
    double dpi_y;
};

static const struct ISoftwareBitmapVtbl bitmap_vtbl;

static inline struct software_bitmap *impl_from_ISoftwareBitmap( ISoftwareBitmap *iface )
{
    return CONTAINING_RECORD( iface, struct software_bitmap, ISoftwareBitmap_iface );
}

static struct software_bitmap *unsafe_impl_from_ISoftwareBitmap( ISoftwareBitmap *iface )
{
    if (!iface || iface->lpVtbl != &bitmap_vtbl) return NULL;
    return impl_from_ISoftwareBitmap( iface );
}

/* the WIC bitmap with a reference, or NULL once the bitmap is closed */
static IWICBitmap *bitmap_get_wic( struct software_bitmap *impl )
{
    IWICBitmap *wic;

    AcquireSRWLockShared( &impl->lock );
    if ((wic = impl->wic)) IWICBitmap_AddRef( wic );
    ReleaseSRWLockShared( &impl->lock );
    return wic;
}

static HRESULT WINAPI bitmap_QueryInterface( ISoftwareBitmap *iface, REFIID iid, void **out )
{
    struct software_bitmap *impl = impl_from_ISoftwareBitmap( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_ISoftwareBitmap ))
        *out = &impl->ISoftwareBitmap_iface;
    else if (IsEqualGUID( iid, &IID_IClosable ))
        *out = &impl->IClosable_iface;
    else if (IsEqualGUID( iid, &IID_ISoftwareBitmapNative ))
        *out = &impl->ISoftwareBitmapNative_iface;
    else if (IsEqualGUID( iid, &IID_IWeakReferenceSource ))
        *out = &impl->weak_reference_source.IWeakReferenceSource_iface;
    else if (IsEqualGUID( iid, &IID_IMarshal ))
        return IUnknown_QueryInterface( impl->marshal, iid, out );
    else
    {
        *out = NULL;
        return E_NOINTERFACE;
    }
    IUnknown_AddRef( (IUnknown *)*out );
    return S_OK;
}

static ULONG WINAPI bitmap_AddRef( ISoftwareBitmap *iface )
{
    struct software_bitmap *impl = impl_from_ISoftwareBitmap( iface );
    ULONG ref = weak_reference_strong_add_ref( &impl->weak_reference_source );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI bitmap_Release( ISoftwareBitmap *iface )
{
    struct software_bitmap *impl = impl_from_ISoftwareBitmap( iface );
    ULONG ref = weak_reference_strong_release( &impl->weak_reference_source );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        if (impl->wic) IWICBitmap_Release( impl->wic );
        IUnknown_Release( impl->marshal );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI bitmap_GetIids( ISoftwareBitmap *iface, ULONG *count, IID **iids )
{
    IID *list;

    TRACE( "iface %p, count %p, iids %p.\n", iface, count, iids );

    if (!(list = CoTaskMemAlloc( 2 * sizeof(*list) ))) return E_OUTOFMEMORY;
    list[0] = IID_ISoftwareBitmap;
    list[1] = IID_IClosable;
    *count = 2;
    *iids = list;
    return S_OK;
}

static HRESULT WINAPI bitmap_GetRuntimeClassName( ISoftwareBitmap *iface, HSTRING *name )
{
    static const WCHAR class_name[] = L"Windows.Graphics.Imaging.SoftwareBitmap";
    TRACE( "iface %p, name %p.\n", iface, name );
    return WindowsCreateString( class_name, ARRAY_SIZE(class_name) - 1, name );
}

static HRESULT WINAPI bitmap_GetTrustLevel( ISoftwareBitmap *iface, TrustLevel *level )
{
    TRACE( "iface %p, level %p.\n", iface, level );
    *level = BaseTrust;
    return S_OK;
}

/* a closed bitmap reads 0 (host probe) */
static BOOL bitmap_is_closed( struct software_bitmap *impl )
{
    BOOL closed;

    AcquireSRWLockShared( &impl->lock );
    closed = !impl->wic;
    ReleaseSRWLockShared( &impl->lock );
    return closed;
}

static HRESULT WINAPI bitmap_get_BitmapPixelFormat( ISoftwareBitmap *iface, BitmapPixelFormat *value )
{
    struct software_bitmap *impl = impl_from_ISoftwareBitmap( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    *value = bitmap_is_closed( impl ) ? BitmapPixelFormat_Unknown : impl->format;
    return S_OK;
}

static HRESULT WINAPI bitmap_get_BitmapAlphaMode( ISoftwareBitmap *iface, BitmapAlphaMode *value )
{
    struct software_bitmap *impl = impl_from_ISoftwareBitmap( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    *value = bitmap_is_closed( impl ) ? BitmapAlphaMode_Ignore : impl->alpha;
    return S_OK;
}

static HRESULT WINAPI bitmap_get_PixelWidth( ISoftwareBitmap *iface, INT32 *value )
{
    struct software_bitmap *impl = impl_from_ISoftwareBitmap( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    *value = bitmap_is_closed( impl ) ? 0 : impl->width;
    return S_OK;
}

static HRESULT WINAPI bitmap_get_PixelHeight( ISoftwareBitmap *iface, INT32 *value )
{
    struct software_bitmap *impl = impl_from_ISoftwareBitmap( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    *value = bitmap_is_closed( impl ) ? 0 : impl->height;
    return S_OK;
}

static HRESULT WINAPI bitmap_get_IsReadOnly( ISoftwareBitmap *iface, boolean *value )
{
    struct software_bitmap *impl = impl_from_ISoftwareBitmap( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    *value = impl->read_only;
    return S_OK;
}

/* read from the WIC bitmap when the SoftwareBitmap is made, written through to it (host probes) */
static HRESULT bitmap_get_dpi( struct software_bitmap *impl, double *x, double *y )
{
    AcquireSRWLockShared( &impl->lock );
    *x = impl->dpi_x;
    *y = impl->dpi_y;
    ReleaseSRWLockShared( &impl->lock );
    return S_OK;
}

static HRESULT bitmap_put_dpi( struct software_bitmap *impl, double value, BOOL is_x )
{
    IWICBitmap *wic;
    double x, y;

    if (value < 0.0) return E_INVALIDARG;
    if (impl->read_only) return E_ACCESSDENIED;
    if (!(wic = bitmap_get_wic( impl ))) return RO_E_CLOSED;
    AcquireSRWLockExclusive( &impl->lock );
    if (is_x) impl->dpi_x = value;
    else impl->dpi_y = value;
    x = impl->dpi_x;
    y = impl->dpi_y;
    ReleaseSRWLockExclusive( &impl->lock );
    IWICBitmap_SetResolution( wic, x, y );
    IWICBitmap_Release( wic );
    return S_OK;
}

static HRESULT WINAPI bitmap_put_DpiX( ISoftwareBitmap *iface, DOUBLE value )
{
    TRACE( "iface %p, value %f.\n", iface, value );
    return bitmap_put_dpi( impl_from_ISoftwareBitmap( iface ), value, TRUE );
}

static HRESULT WINAPI bitmap_get_DpiX( ISoftwareBitmap *iface, DOUBLE *value )
{
    double y;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    return bitmap_get_dpi( impl_from_ISoftwareBitmap( iface ), value, &y );
}

static HRESULT WINAPI bitmap_put_DpiY( ISoftwareBitmap *iface, DOUBLE value )
{
    TRACE( "iface %p, value %f.\n", iface, value );
    return bitmap_put_dpi( impl_from_ISoftwareBitmap( iface ), value, FALSE );
}

static HRESULT WINAPI bitmap_get_DpiY( ISoftwareBitmap *iface, DOUBLE *value )
{
    double x;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    return bitmap_get_dpi( impl_from_ISoftwareBitmap( iface ), &x, value );
}

static HRESULT WINAPI bitmap_LockBuffer( ISoftwareBitmap *iface, BitmapBufferAccessMode mode, IBitmapBuffer **value )
{
    struct software_bitmap *impl = impl_from_ISoftwareBitmap( iface );
    IWICBitmap *wic;
    HRESULT hr;

    TRACE( "iface %p, mode %d, value %p.\n", iface, mode, value );

    if (!value) return E_POINTER;
    *value = NULL;
    if (mode > BitmapBufferAccessMode_Write) return E_INVALIDARG;
    if (!(wic = bitmap_get_wic( impl ))) return RO_E_CLOSED;
    if (impl->read_only && mode != BitmapBufferAccessMode_Read) hr = E_ACCESSDENIED;
    else hr = create_bitmap_buffer( wic, mode, value );
    IWICBitmap_Release( wic );
    return hr;
}

static HRESULT copy_pixels( IWICBitmap *source, IWICBitmap *target )
{
    IWICBitmapLock *wic_lock;
    UINT width, height, stride, size;
    WICRect rect = {0};
    BYTE *data;
    HRESULT hr;

    IWICBitmap_GetSize( target, &width, &height );
    rect.Width = width;
    rect.Height = height;
    if (FAILED(hr = IWICBitmap_Lock( target, &rect, WICBitmapLockWrite, &wic_lock )))
        return hr == WINCODEC_ERR_ALREADYLOCKED ? E_ACCESSDENIED : hr;
    IWICBitmapLock_GetStride( wic_lock, &stride );
    IWICBitmapLock_GetDataPointer( wic_lock, &size, &data );
    hr = IWICBitmap_CopyPixels( source, &rect, stride, size, data );
    IWICBitmapLock_Release( wic_lock );
    return hr;
}

static HRESULT WINAPI bitmap_CopyTo( ISoftwareBitmap *iface, ISoftwareBitmap *bitmap )
{
    struct software_bitmap *impl = impl_from_ISoftwareBitmap( iface ), *target;
    IWICBitmap *source_wic, *target_wic;
    HRESULT hr;

    TRACE( "iface %p, bitmap %p.\n", iface, bitmap );

    if (!bitmap) return E_POINTER;
    if (!(target = unsafe_impl_from_ISoftwareBitmap( bitmap ))) return E_INVALIDARG;
    if (target->read_only) return E_ACCESSDENIED;
    if (target->width != impl->width || target->height != impl->height || target->alpha != impl->alpha)
        return E_INVALIDARG;
    if (target->format != impl->format) return MF_E_UNSUPPORTED_FORMAT_PAIR;
    if (!(source_wic = bitmap_get_wic( impl ))) return RO_E_CLOSED;
    if (!(target_wic = bitmap_get_wic( target )))
    {
        IWICBitmap_Release( source_wic );
        return RO_E_CLOSED;
    }
    hr = copy_pixels( source_wic, target_wic );
    IWICBitmap_Release( target_wic );
    IWICBitmap_Release( source_wic );
    return hr;
}

static HRESULT get_buffer_bytes( IBuffer *buffer, BYTE **data, UINT32 *length, UINT32 *capacity )
{
    IBufferByteAccess *access;
    HRESULT hr;

    if (FAILED(hr = IBuffer_QueryInterface( buffer, &IID_IBufferByteAccess, (void **)&access ))) return E_INVALIDARG;
    hr = IBufferByteAccess_Buffer( access, data );
    IBufferByteAccess_Release( access );
    if (FAILED(hr)) return hr;
    if (length && FAILED(hr = IBuffer_get_Length( buffer, length ))) return hr;
    if (capacity && FAILED(hr = IBuffer_get_Capacity( buffer, capacity ))) return hr;
    return S_OK;
}

/* the pixels as WIC lays them out: 4-byte aligned rows, the last row unpadded */
static HRESULT bitmap_copy_buffer( struct software_bitmap *impl, IBuffer *buffer, BOOL to_buffer )
{
    IBitmapBuffer *bitmap_buffer;
    struct bitmap_buffer *locked;
    UINT32 length, capacity;
    IWICBitmap *wic;
    BYTE *bytes;
    HRESULT hr;

    if (!buffer) return E_POINTER;
    if (FAILED(hr = get_buffer_bytes( buffer, &bytes, &length, &capacity ))) return hr;
    if (!(wic = bitmap_get_wic( impl ))) return RO_E_CLOSED;
    if (!to_buffer && impl->read_only) hr = E_ACCESSDENIED;
    else hr = create_bitmap_buffer( wic, to_buffer ? BitmapBufferAccessMode_Read : BitmapBufferAccessMode_Write,
                                    &bitmap_buffer );
    IWICBitmap_Release( wic );
    if (FAILED(hr)) return hr;

    locked = impl_from_IBitmapBuffer( bitmap_buffer );
    if (to_buffer)
    {
        if (capacity < locked->size) hr = E_INVALIDARG;
        else
        {
            memcpy( bytes, locked->data, locked->size );
            hr = IBuffer_put_Length( buffer, locked->size );
        }
    }
    else
    {
        if (length < locked->size) hr = E_INVALIDARG;
        else memcpy( locked->data, bytes, locked->size );
    }
    IBitmapBuffer_Release( bitmap_buffer );
    return hr;
}

static HRESULT WINAPI bitmap_CopyFromBuffer( ISoftwareBitmap *iface, IBuffer *buffer )
{
    TRACE( "iface %p, buffer %p.\n", iface, buffer );
    return bitmap_copy_buffer( impl_from_ISoftwareBitmap( iface ), buffer, FALSE );
}

static HRESULT WINAPI bitmap_CopyToBuffer( ISoftwareBitmap *iface, IBuffer *buffer )
{
    TRACE( "iface %p, buffer %p.\n", iface, buffer );
    return bitmap_copy_buffer( impl_from_ISoftwareBitmap( iface ), buffer, TRUE );
}

static HRESULT create_software_bitmap( IWICBitmap *wic, BitmapPixelFormat format, BitmapAlphaMode alpha,
                                       BOOL read_only, ISoftwareBitmap **out );

static HRESULT WINAPI bitmap_GetReadOnlyView( ISoftwareBitmap *iface, ISoftwareBitmap **value )
{
    struct software_bitmap *impl = impl_from_ISoftwareBitmap( iface );
    IWICBitmap *wic;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    if (!(wic = bitmap_get_wic( impl ))) return RO_E_CLOSED;
    hr = create_software_bitmap( wic, impl->format, impl->alpha, TRUE, value );
    IWICBitmap_Release( wic );
    return hr;
}

static const struct ISoftwareBitmapVtbl bitmap_vtbl =
{
    bitmap_QueryInterface,
    bitmap_AddRef,
    bitmap_Release,
    bitmap_GetIids,
    bitmap_GetRuntimeClassName,
    bitmap_GetTrustLevel,
    bitmap_get_BitmapPixelFormat,
    bitmap_get_BitmapAlphaMode,
    bitmap_get_PixelWidth,
    bitmap_get_PixelHeight,
    bitmap_get_IsReadOnly,
    bitmap_put_DpiX,
    bitmap_get_DpiX,
    bitmap_put_DpiY,
    bitmap_get_DpiY,
    bitmap_LockBuffer,
    bitmap_CopyTo,
    bitmap_CopyFromBuffer,
    bitmap_CopyToBuffer,
    bitmap_GetReadOnlyView,
};

DEFINE_IINSPECTABLE_( bitmap_closable, IClosable, struct software_bitmap, bitmap_from_IClosable, IClosable_iface,
                      &impl->ISoftwareBitmap_iface )
static HRESULT WINAPI bitmap_closable_Close( IClosable *iface )
{
    struct software_bitmap *impl = bitmap_from_IClosable( iface );
    IWICBitmap *wic;

    TRACE( "iface %p.\n", iface );

    AcquireSRWLockExclusive( &impl->lock );
    wic = impl->wic;
    impl->wic = NULL;
    ReleaseSRWLockExclusive( &impl->lock );
    if (wic) IWICBitmap_Release( wic );
    return S_OK;
}

static const struct IClosableVtbl bitmap_closable_vtbl =
{
    bitmap_closable_QueryInterface,
    bitmap_closable_AddRef,
    bitmap_closable_Release,
    bitmap_closable_GetIids,
    bitmap_closable_GetRuntimeClassName,
    bitmap_closable_GetTrustLevel,
    bitmap_closable_Close,
};

DEFINE_IINSPECTABLE( bitmap_native, ISoftwareBitmapNative, struct software_bitmap, ISoftwareBitmap_iface )

static HRESULT WINAPI bitmap_native_GetData( ISoftwareBitmapNative *iface, REFIID iid, void **out )
{
    struct software_bitmap *impl = impl_from_ISoftwareBitmapNative( iface );
    IWICBitmap *wic;
    HRESULT hr;

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (!out) return E_POINTER;
    *out = NULL;
    if (!(wic = bitmap_get_wic( impl ))) return RO_E_CLOSED;
    hr = IWICBitmap_QueryInterface( wic, iid, out );
    IWICBitmap_Release( wic );
    return hr;
}

static const struct ISoftwareBitmapNativeVtbl bitmap_native_vtbl =
{
    bitmap_native_QueryInterface,
    bitmap_native_AddRef,
    bitmap_native_Release,
    bitmap_native_GetIids,
    bitmap_native_GetRuntimeClassName,
    bitmap_native_GetTrustLevel,
    bitmap_native_GetData,
};

static HRESULT create_software_bitmap( IWICBitmap *wic, BitmapPixelFormat format, BitmapAlphaMode alpha,
                                       BOOL read_only, ISoftwareBitmap **out )
{
    struct software_bitmap *impl;
    UINT width, height;
    HRESULT hr;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->ISoftwareBitmap_iface.lpVtbl = &bitmap_vtbl;
    impl->IClosable_iface.lpVtbl = &bitmap_closable_vtbl;
    impl->ISoftwareBitmapNative_iface.lpVtbl = &bitmap_native_vtbl;
    if (FAILED(hr = weak_reference_source_init( &impl->weak_reference_source,
                                                (IUnknown *)&impl->ISoftwareBitmap_iface )))
    {
        free( impl );
        return hr;
    }
    if (FAILED(hr = CoCreateFreeThreadedMarshaler( (IUnknown *)&impl->ISoftwareBitmap_iface, &impl->marshal )))
    {
        weak_reference_strong_release( &impl->weak_reference_source );
        free( impl );
        return hr;
    }
    InitializeSRWLock( &impl->lock );
    IWICBitmap_AddRef( (impl->wic = wic) );
    IWICBitmap_GetSize( wic, &width, &height );
    impl->width = width;
    impl->height = height;
    impl->format = format;
    impl->alpha = alpha;
    impl->read_only = read_only;
    IWICBitmap_GetResolution( wic, &impl->dpi_x, &impl->dpi_y );

    TRACE( "created bitmap %p, format %d, alpha %d, %ux%u, read-only %d, WIC bitmap %p.\n", impl, format, alpha,
           width, height, read_only, wic );
    *out = &impl->ISoftwareBitmap_iface;
    return S_OK;
}

/* a new bitmap at 96 dpi, as Create, Copy and CreateCopyFromBuffer give */
static HRESULT create_new_bitmap( BitmapPixelFormat format, INT32 width, INT32 height, BitmapAlphaMode alpha,
                                  IWICBitmap **wic, ISoftwareBitmap **out )
{
    IWICImagingFactory *factory;
    IWICBitmap *bitmap;
    HRESULT hr;

    if (width <= 0 || height <= 0) return E_INVALIDARG;
    if (FAILED(hr = check_format( format, alpha ))) return hr;
    if (!(factory = get_wic_factory())) return E_FAIL;
    if (FAILED(hr = IWICImagingFactory_CreateBitmap( factory, width, height, wic_format( format, alpha ),
                                                     WICBitmapCacheOnLoad, &bitmap )))
        return hr;
    IWICBitmap_SetResolution( bitmap, 96.0, 96.0 );
    hr = create_software_bitmap( bitmap, format, alpha, FALSE, out );
    if (SUCCEEDED(hr) && wic) IWICBitmap_AddRef( (*wic = bitmap) );
    IWICBitmap_Release( bitmap );
    return hr;
}

/* the activation factory: ISoftwareBitmapFactory and ISoftwareBitmapStatics */

struct bitmap_statics
{
    IActivationFactory IActivationFactory_iface;
    ISoftwareBitmapFactory ISoftwareBitmapFactory_iface;
    ISoftwareBitmapStatics ISoftwareBitmapStatics_iface;
    LONG ref;
};

static inline struct bitmap_statics *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct bitmap_statics, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct bitmap_statics *impl = impl_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IActivationFactory ))
        *out = &impl->IActivationFactory_iface;
    else if (IsEqualGUID( iid, &IID_ISoftwareBitmapFactory ))
        *out = &impl->ISoftwareBitmapFactory_iface;
    else if (IsEqualGUID( iid, &IID_ISoftwareBitmapStatics ))
        *out = &impl->ISoftwareBitmapStatics_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IUnknown_AddRef( (IUnknown *)*out );
    return S_OK;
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
    FIXME( "iface %p, count %p, iids %p stub!\n", iface, count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *name )
{
    FIXME( "iface %p, name %p stub!\n", iface, name );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

/* E_NOTIMPL, as on Windows: SoftwareBitmap has no default constructor */
static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    TRACE( "iface %p, instance %p.\n", iface, instance );
    return E_NOTIMPL;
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

DEFINE_IINSPECTABLE( bitmap_factory, ISoftwareBitmapFactory, struct bitmap_statics, IActivationFactory_iface )

static HRESULT WINAPI bitmap_factory_Create( ISoftwareBitmapFactory *iface, BitmapPixelFormat format, INT32 width,
                                             INT32 height, ISoftwareBitmap **value )
{
    TRACE( "iface %p, format %d, width %d, height %d, value %p.\n", iface, format, width, height, value );

    if (!value) return E_POINTER;
    return create_new_bitmap( format, width, height, default_alpha( format ), NULL, value );
}

static HRESULT WINAPI bitmap_factory_CreateWithAlpha( ISoftwareBitmapFactory *iface, BitmapPixelFormat format,
                                                      INT32 width, INT32 height, BitmapAlphaMode alpha,
                                                      ISoftwareBitmap **value )
{
    TRACE( "iface %p, format %d, width %d, height %d, alpha %d, value %p.\n", iface, format, width, height, alpha,
           value );

    if (!value) return E_POINTER;
    return create_new_bitmap( format, width, height, alpha, NULL, value );
}

static const struct ISoftwareBitmapFactoryVtbl bitmap_factory_vtbl =
{
    bitmap_factory_QueryInterface,
    bitmap_factory_AddRef,
    bitmap_factory_Release,
    bitmap_factory_GetIids,
    bitmap_factory_GetRuntimeClassName,
    bitmap_factory_GetTrustLevel,
    bitmap_factory_Create,
    bitmap_factory_CreateWithAlpha,
};

DEFINE_IINSPECTABLE( bitmap_statics, ISoftwareBitmapStatics, struct bitmap_statics, IActivationFactory_iface )

static HRESULT WINAPI bitmap_statics_Copy( ISoftwareBitmapStatics *iface, ISoftwareBitmap *source,
                                           ISoftwareBitmap **value )
{
    struct software_bitmap *impl;
    IWICBitmap *source_wic, *wic;
    HRESULT hr;

    TRACE( "iface %p, source %p, value %p.\n", iface, source, value );

    if (!source || !value) return E_POINTER;
    if (!(impl = unsafe_impl_from_ISoftwareBitmap( source ))) return E_INVALIDARG;
    if (!(source_wic = bitmap_get_wic( impl ))) return RO_E_CLOSED;
    if (SUCCEEDED(hr = create_new_bitmap( impl->format, impl->width, impl->height, impl->alpha, &wic, value )))
    {
        if (FAILED(hr = copy_pixels( source_wic, wic )))
        {
            ISoftwareBitmap_Release( *value );
            *value = NULL;
        }
        IWICBitmap_Release( wic );
    }
    IWICBitmap_Release( source_wic );
    return hr;
}

/* through the WIC format converter, which is what Windows gives byte for byte (host probes) */
static HRESULT convert_bitmap( ISoftwareBitmap *source, BitmapPixelFormat format, BitmapAlphaMode alpha,
                               ISoftwareBitmap **value )
{
    IWICFormatConverter *converter;
    struct software_bitmap *impl;
    IWICImagingFactory *factory;
    IWICBitmap *source_wic, *wic;
    double dpi_x, dpi_y;
    HRESULT hr;

    if (!source || !value) return E_POINTER;
    *value = NULL;
    if (!(impl = unsafe_impl_from_ISoftwareBitmap( source ))) return E_INVALIDARG;
    if (format == BitmapPixelFormat_P010 && alpha == BitmapAlphaMode_Ignore) return MF_E_INVALIDMEDIATYPE;
    if (FAILED(hr = check_format( format, alpha ))) return hr;
    if (!(factory = get_wic_factory())) return E_FAIL;
    if (!(source_wic = bitmap_get_wic( impl ))) return RO_E_CLOSED;

    if (FAILED(hr = IWICImagingFactory_CreateFormatConverter( factory, &converter ))) goto done;
    hr = IWICFormatConverter_Initialize( converter, (IWICBitmapSource *)source_wic, wic_format( format, alpha ),
                                         WICBitmapDitherTypeNone, NULL, 0.0, WICBitmapPaletteTypeCustom );
    if (SUCCEEDED(hr)) hr = IWICImagingFactory_CreateBitmapFromSource( factory, (IWICBitmapSource *)converter,
                                                                         WICBitmapCacheOnLoad, &wic );
    IWICFormatConverter_Release( converter );
    if (FAILED(hr))
    {
        WARN( "WIC cannot convert format %d alpha %d to format %d alpha %d, hr %#lx.\n", impl->format, impl->alpha,
              format, alpha, hr );
        goto done;
    }
    IWICBitmap_GetResolution( source_wic, &dpi_x, &dpi_y );
    IWICBitmap_SetResolution( wic, dpi_x, dpi_y );
    hr = create_software_bitmap( wic, format, alpha, FALSE, value );
    IWICBitmap_Release( wic );

done:
    IWICBitmap_Release( source_wic );
    return hr;
}

/* without an alpha mode, the source's when the format takes it, else Ignore (host probes) */
static HRESULT WINAPI bitmap_statics_Convert( ISoftwareBitmapStatics *iface, ISoftwareBitmap *source,
                                              BitmapPixelFormat format, ISoftwareBitmap **value )
{
    struct software_bitmap *impl;
    BitmapAlphaMode alpha;

    TRACE( "iface %p, source %p, format %d, value %p.\n", iface, source, format, value );

    if (!source || !value) return E_POINTER;
    if (!(impl = unsafe_impl_from_ISoftwareBitmap( source ))) return E_INVALIDARG;
    alpha = impl->alpha;
    if (is_yuv_format( format ) || !wic_format( format, alpha )) alpha = BitmapAlphaMode_Ignore;
    return convert_bitmap( source, format, alpha, value );
}

static HRESULT WINAPI bitmap_statics_ConvertWithAlpha( ISoftwareBitmapStatics *iface, ISoftwareBitmap *source,
                                                       BitmapPixelFormat format, BitmapAlphaMode alpha,
                                                       ISoftwareBitmap **value )
{
    TRACE( "iface %p, source %p, format %d, alpha %d, value %p.\n", iface, source, format, alpha, value );
    return convert_bitmap( source, format, alpha, value );
}

static HRESULT create_copy_from_buffer( IBuffer *source, BitmapPixelFormat format, INT32 width, INT32 height,
                                        BitmapAlphaMode alpha, ISoftwareBitmap **value )
{
    HRESULT hr;

    if (!source || !value) return E_POINTER;
    *value = NULL;
    if (FAILED(hr = create_new_bitmap( format, width, height, alpha, NULL, value ))) return hr;
    if (FAILED(hr = bitmap_copy_buffer( impl_from_ISoftwareBitmap( *value ), source, FALSE )))
    {
        ISoftwareBitmap_Release( *value );
        *value = NULL;
    }
    return hr;
}

static HRESULT WINAPI bitmap_statics_CreateCopyFromBuffer( ISoftwareBitmapStatics *iface, IBuffer *source,
                                                           BitmapPixelFormat format, INT32 width, INT32 height,
                                                           ISoftwareBitmap **value )
{
    TRACE( "iface %p, source %p, format %d, width %d, height %d, value %p.\n", iface, source, format, width, height,
           value );
    return create_copy_from_buffer( source, format, width, height, default_alpha( format ), value );
}

static HRESULT WINAPI bitmap_statics_CreateCopyWithAlphaFromBuffer( ISoftwareBitmapStatics *iface, IBuffer *source,
                                                                    BitmapPixelFormat format, INT32 width,
                                                                    INT32 height, BitmapAlphaMode alpha,
                                                                    ISoftwareBitmap **value )
{
    TRACE( "iface %p, source %p, format %d, width %d, height %d, alpha %d, value %p.\n", iface, source, format,
           width, height, alpha, value );
    return create_copy_from_buffer( source, format, width, height, alpha, value );
}

static HRESULT WINAPI bitmap_statics_CreateCopyFromSurfaceAsync( ISoftwareBitmapStatics *iface,
                                                                 IDirect3DSurface *surface,
                                                                 IAsyncOperation_SoftwareBitmap **value )
{
    FIXME( "iface %p, surface %p, value %p stub!\n", iface, surface, value );
    return E_NOTIMPL;
}

static HRESULT WINAPI bitmap_statics_CreateCopyWithAlphaFromSurfaceAsync( ISoftwareBitmapStatics *iface,
                                                                          IDirect3DSurface *surface,
                                                                          BitmapAlphaMode alpha,
                                                                          IAsyncOperation_SoftwareBitmap **value )
{
    FIXME( "iface %p, surface %p, alpha %d, value %p stub!\n", iface, surface, alpha, value );
    return E_NOTIMPL;
}

static const struct ISoftwareBitmapStaticsVtbl bitmap_statics_vtbl =
{
    bitmap_statics_QueryInterface,
    bitmap_statics_AddRef,
    bitmap_statics_Release,
    bitmap_statics_GetIids,
    bitmap_statics_GetRuntimeClassName,
    bitmap_statics_GetTrustLevel,
    bitmap_statics_Copy,
    bitmap_statics_Convert,
    bitmap_statics_ConvertWithAlpha,
    bitmap_statics_CreateCopyFromBuffer,
    bitmap_statics_CreateCopyWithAlphaFromBuffer,
    bitmap_statics_CreateCopyFromSurfaceAsync,
    bitmap_statics_CreateCopyWithAlphaFromSurfaceAsync,
};

static struct bitmap_statics bitmap_statics =
{
    {&factory_vtbl},
    {&bitmap_factory_vtbl},
    {&bitmap_statics_vtbl},
    1,
};

IActivationFactory *software_bitmap_factory = &bitmap_statics.IActivationFactory_iface;

/* CLSID_SoftwareBitmapNativeFactory: CoCreateInstance gives an object that also answers IActivationFactory (host
 * probe) */

struct native_factory
{
    ISoftwareBitmapNativeFactory ISoftwareBitmapNativeFactory_iface;
    IActivationFactory IActivationFactory_iface;
    IClassFactory IClassFactory_iface;
};

static inline struct native_factory *impl_from_ISoftwareBitmapNativeFactory( ISoftwareBitmapNativeFactory *iface )
{
    return CONTAINING_RECORD( iface, struct native_factory, ISoftwareBitmapNativeFactory_iface );
}

static HRESULT WINAPI native_factory_QueryInterface( ISoftwareBitmapNativeFactory *iface, REFIID iid, void **out )
{
    struct native_factory *impl = impl_from_ISoftwareBitmapNativeFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_ISoftwareBitmapNativeFactory ))
        *out = &impl->ISoftwareBitmapNativeFactory_iface;
    else if (IsEqualGUID( iid, &IID_IActivationFactory ))
        *out = &impl->IActivationFactory_iface;
    else
    {
        *out = NULL;
        return E_NOINTERFACE;
    }
    IUnknown_AddRef( (IUnknown *)*out );
    return S_OK;
}

static ULONG WINAPI native_factory_AddRef( ISoftwareBitmapNativeFactory *iface )
{
    return 2;
}

static ULONG WINAPI native_factory_Release( ISoftwareBitmapNativeFactory *iface )
{
    return 1;
}

static HRESULT WINAPI native_factory_GetIids( ISoftwareBitmapNativeFactory *iface, ULONG *count, IID **iids )
{
    FIXME( "iface %p, count %p, iids %p stub!\n", iface, count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI native_factory_GetRuntimeClassName( ISoftwareBitmapNativeFactory *iface, HSTRING *name )
{
    FIXME( "iface %p, name %p stub!\n", iface, name );
    return E_NOTIMPL;
}

static HRESULT WINAPI native_factory_GetTrustLevel( ISoftwareBitmapNativeFactory *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

/* the bitmap is wrapped, not copied; its pixel format sets the format and alpha mode (host probes: 24bppBGR is
 * refused) */
static HRESULT WINAPI native_factory_CreateFromWICBitmap( ISoftwareBitmapNativeFactory *iface, IWICBitmap *data,
                                                          BOOL force_read_only, REFIID iid, void **out )
{
    WICPixelFormatGUID pixel_format;
    BitmapPixelFormat format;
    ISoftwareBitmap *bitmap;
    BitmapAlphaMode alpha;
    HRESULT hr;

    TRACE( "iface %p, data %p, force_read_only %d, iid %s, out %p.\n", iface, data, force_read_only,
           debugstr_guid( iid ), out );

    if (!out) return E_POINTER;
    *out = NULL;
    if (!data) return E_POINTER;
    if (FAILED(hr = IWICBitmap_GetPixelFormat( data, &pixel_format ))) return hr;
    if (!format_from_wic( &pixel_format, &format, &alpha ))
    {
        WARN( "unsupported WIC pixel format %s.\n", debugstr_guid( &pixel_format ) );
        return E_INVALIDARG;
    }
    if (FAILED(hr = create_software_bitmap( data, format, alpha, force_read_only, &bitmap ))) return hr;
    hr = ISoftwareBitmap_QueryInterface( bitmap, iid, out );
    ISoftwareBitmap_Release( bitmap );
    return hr;
}

static HRESULT WINAPI native_factory_CreateFromMF2DBuffer2( ISoftwareBitmapNativeFactory *iface, IMF2DBuffer2 *data,
                                                            REFGUID subtype, UINT32 width, UINT32 height,
                                                            BOOL force_read_only, const MFVideoArea *aperture,
                                                            REFIID iid, void **out )
{
    FIXME( "iface %p, data %p, subtype %s, width %u, height %u, force_read_only %d, aperture %p, iid %s, out %p "
           "stub!\n", iface, data, debugstr_guid( subtype ), width, height, force_read_only, aperture,
           debugstr_guid( iid ), out );
    return E_NOTIMPL;
}

static const struct ISoftwareBitmapNativeFactoryVtbl native_factory_vtbl =
{
    native_factory_QueryInterface,
    native_factory_AddRef,
    native_factory_Release,
    native_factory_GetIids,
    native_factory_GetRuntimeClassName,
    native_factory_GetTrustLevel,
    native_factory_CreateFromWICBitmap,
    native_factory_CreateFromMF2DBuffer2,
};

static inline struct native_factory *native_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct native_factory, IActivationFactory_iface );
}

static HRESULT WINAPI native_activation_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct native_factory *impl = native_from_IActivationFactory( iface );
    return native_factory_QueryInterface( &impl->ISoftwareBitmapNativeFactory_iface, iid, out );
}

static ULONG WINAPI native_activation_AddRef( IActivationFactory *iface )
{
    return 2;
}

static ULONG WINAPI native_activation_Release( IActivationFactory *iface )
{
    return 1;
}

static HRESULT WINAPI native_activation_GetIids( IActivationFactory *iface, ULONG *count, IID **iids )
{
    FIXME( "iface %p, count %p, iids %p stub!\n", iface, count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI native_activation_GetRuntimeClassName( IActivationFactory *iface, HSTRING *name )
{
    FIXME( "iface %p, name %p stub!\n", iface, name );
    return E_NOTIMPL;
}

static HRESULT WINAPI native_activation_GetTrustLevel( IActivationFactory *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI native_activation_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    FIXME( "iface %p, instance %p stub!\n", iface, instance );
    return E_NOTIMPL;
}

static const struct IActivationFactoryVtbl native_activation_vtbl =
{
    native_activation_QueryInterface,
    native_activation_AddRef,
    native_activation_Release,
    native_activation_GetIids,
    native_activation_GetRuntimeClassName,
    native_activation_GetTrustLevel,
    native_activation_ActivateInstance,
};

static inline struct native_factory *native_from_IClassFactory( IClassFactory *iface )
{
    return CONTAINING_RECORD( iface, struct native_factory, IClassFactory_iface );
}

static HRESULT WINAPI class_factory_QueryInterface( IClassFactory *iface, REFIID iid, void **out )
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

static ULONG WINAPI class_factory_AddRef( IClassFactory *iface )
{
    return 2;
}

static ULONG WINAPI class_factory_Release( IClassFactory *iface )
{
    return 1;
}

static HRESULT WINAPI class_factory_CreateInstance( IClassFactory *iface, IUnknown *outer, REFIID iid, void **out )
{
    struct native_factory *impl = native_from_IClassFactory( iface );

    TRACE( "iface %p, outer %p, iid %s, out %p.\n", iface, outer, debugstr_guid( iid ), out );

    *out = NULL;
    if (outer) return CLASS_E_NOAGGREGATION;
    return native_factory_QueryInterface( &impl->ISoftwareBitmapNativeFactory_iface, iid, out );
}

static HRESULT WINAPI class_factory_LockServer( IClassFactory *iface, BOOL lock )
{
    return S_OK;
}

static const struct IClassFactoryVtbl class_factory_vtbl =
{
    class_factory_QueryInterface,
    class_factory_AddRef,
    class_factory_Release,
    class_factory_CreateInstance,
    class_factory_LockServer,
};

static struct native_factory native_factory =
{
    {&native_factory_vtbl},
    {&native_activation_vtbl},
    {&class_factory_vtbl},
};

IClassFactory *software_bitmap_native_class_factory = &native_factory.IClassFactory_iface;

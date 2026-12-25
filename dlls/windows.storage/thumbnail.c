/* Thumbnails of storage items (StorageFile and StorageFolder GetThumbnailAsync)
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

/* What Windows 11 did with the probe of WineExplorer (tests/uwp/u1_1 in that repository):
 *   - a thumbnail is a read-only stream of class StorageItemThumbnail at position 0, of content type image/bmp:
 *     a bottom-up 32-bit BMP with a BITMAPV5HEADER (BI_BITFIELDS, masks of BGRA, LCS_WINDOWS_COLOR_SPACE)
 *     followed by the blue, green and red masks again, so the pixels start at byte 150;
 *   - an item without a picture of its own (a text file, a folder) gives its icon (type Icon), square, of the size
 *     asked; a size of 0 is 40 for the list, documents and music views, 190 for the pictures and videos views and
 *     256 for a single item; sizes over 1600 give 1600, and ResizeThumbnail with such a size is E_INVALIDARG;
 *   - a picture gives a picture (type Image): scaled into the size for a single item and the pictures and videos
 *     views (never enlarged without ResizeThumbnail), square for the other views;
 *   - a picture that cannot be read gives no thumbnail (null) except for a single item, which gives the icon;
 *     a folder has no thumbnail in the pictures and videos views;
 *   - a mode over SingleItem or an unknown option is E_INVALIDARG: from the call in an unpackaged process, from
 *     the operation in a packaged one;
 *   - a sound file with a picture in it gives that picture, one without gives its icon;
 *   - a file deleted after the item was made still gives its icon;
 *   - writing is STG_E_ACCESSDENIED; CloneStream gives another StorageItemThumbnail. */

#include <stdlib.h>
#include "private.h"
#include "objbase.h"
#include "wingdi.h"
#include "winuser.h"
#include "shellapi.h"
#include "shlobj.h"
#include "initguid.h"
#include "commoncontrols.h"
#include "wincodec.h"

WINE_DEFAULT_DEBUG_CHANNEL(storage);

#define MAX_THUMBNAIL 1600
#define BMP_HEADERS (sizeof(BITMAPFILEHEADER) + sizeof(BITMAPV5HEADER) + 3 * sizeof(DWORD))

/* the bytes of a thumbnail, shared by its clones */
struct thumbnail_data
{
    LONG ref;
    BYTE *bytes;
    UINT32 size;
    UINT32 width, height;
    ThumbnailType type;
};

struct thumbnail
{
    IRandomAccessStream IRandomAccessStream_iface;
    IRandomAccessStreamWithContentType IRandomAccessStreamWithContentType_iface;
    IContentTypeProvider IContentTypeProvider_iface;
    IInputStream IInputStream_iface;
    IOutputStream IOutputStream_iface;
    IClosable IClosable_iface;
    IThumbnailProperties IThumbnailProperties_iface;
    LONG ref;

    SRWLOCK lock;
    struct thumbnail_data *data; /* NULL when closed */
    UINT64 position;
    struct thumbnail_data *info; /* for the properties, also after closing */
};

static void thumbnail_data_release( struct thumbnail_data *data )
{
    if (InterlockedDecrement( &data->ref )) return;
    free( data->bytes );
    free( data );
}

static struct thumbnail_data *thumbnail_get_data( struct thumbnail *impl )
{
    struct thumbnail_data *data;

    AcquireSRWLockShared( &impl->lock );
    if ((data = impl->data)) InterlockedIncrement( &data->ref );
    ReleaseSRWLockShared( &impl->lock );
    return data;
}

static HRESULT thumbnail_alloc( struct thumbnail_data *data, struct thumbnail **out );

static inline struct thumbnail *impl_from_IRandomAccessStream( IRandomAccessStream *iface )
{
    return CONTAINING_RECORD( iface, struct thumbnail, IRandomAccessStream_iface );
}

static HRESULT WINAPI thumbnail_QueryInterface( IRandomAccessStream *iface, REFIID iid, void **out )
{
    struct thumbnail *impl = impl_from_IRandomAccessStream( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IRandomAccessStream ))
        *out = &impl->IRandomAccessStream_iface;
    else if (IsEqualGUID( iid, &IID_IRandomAccessStreamWithContentType ))
        *out = &impl->IRandomAccessStreamWithContentType_iface;
    else if (IsEqualGUID( iid, &IID_IContentTypeProvider ))
        *out = &impl->IContentTypeProvider_iface;
    else if (IsEqualGUID( iid, &IID_IInputStream ))
        *out = &impl->IInputStream_iface;
    else if (IsEqualGUID( iid, &IID_IOutputStream ))
        *out = &impl->IOutputStream_iface;
    else if (IsEqualGUID( iid, &IID_IClosable ))
        *out = &impl->IClosable_iface;
    else if (IsEqualGUID( iid, &IID_IThumbnailProperties ))
        *out = &impl->IThumbnailProperties_iface;
    else
    {
        WARN( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }

    IRandomAccessStream_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI thumbnail_AddRef( IRandomAccessStream *iface )
{
    struct thumbnail *impl = impl_from_IRandomAccessStream( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p, ref %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI thumbnail_Release( IRandomAccessStream *iface )
{
    struct thumbnail *impl = impl_from_IRandomAccessStream( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p, ref %lu.\n", iface, ref );

    if (!ref)
    {
        if (impl->data) thumbnail_data_release( impl->data );
        thumbnail_data_release( impl->info );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI thumbnail_GetIids( IRandomAccessStream *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI thumbnail_GetRuntimeClassName( IRandomAccessStream *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.Storage.FileProperties.StorageItemThumbnail";
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, class_name );
}

static HRESULT WINAPI thumbnail_GetTrustLevel( IRandomAccessStream *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI thumbnail_get_Size( IRandomAccessStream *iface, UINT64 *value )
{
    struct thumbnail *impl = impl_from_IRandomAccessStream( iface );
    struct thumbnail_data *data;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    if (!(data = thumbnail_get_data( impl ))) return RO_E_CLOSED;
    *value = data->size;
    thumbnail_data_release( data );
    return S_OK;
}

static HRESULT WINAPI thumbnail_put_Size( IRandomAccessStream *iface, UINT64 value )
{
    TRACE( "iface %p, value %I64u.\n", iface, value );
    return STG_E_ACCESSDENIED;
}

static HRESULT thumbnail_at( struct thumbnail *impl, UINT64 position, struct thumbnail **out )
{
    struct thumbnail_data *data;
    HRESULT hr;

    if (!(data = thumbnail_get_data( impl ))) return RO_E_CLOSED;
    hr = thumbnail_alloc( data, out );
    thumbnail_data_release( data );
    if (SUCCEEDED(hr)) (*out)->position = position;
    return hr;
}

static HRESULT WINAPI thumbnail_GetInputStreamAt( IRandomAccessStream *iface, UINT64 position, IInputStream **stream )
{
    struct thumbnail *impl = impl_from_IRandomAccessStream( iface ), *copy;
    HRESULT hr;

    TRACE( "iface %p, position %I64u, stream %p.\n", iface, position, stream );

    if (!stream) return E_POINTER;
    *stream = NULL;
    if (FAILED(hr = thumbnail_at( impl, position, &copy ))) return hr;
    *stream = &copy->IInputStream_iface;
    return S_OK;
}

static HRESULT WINAPI thumbnail_GetOutputStreamAt( IRandomAccessStream *iface, UINT64 position, IOutputStream **stream )
{
    TRACE( "iface %p, position %I64u, stream %p.\n", iface, position, stream );

    if (!stream) return E_POINTER;
    *stream = NULL;
    return STG_E_ACCESSDENIED;
}

static HRESULT WINAPI thumbnail_get_Position( IRandomAccessStream *iface, UINT64 *value )
{
    struct thumbnail *impl = impl_from_IRandomAccessStream( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    AcquireSRWLockShared( &impl->lock );
    *value = impl->position;
    ReleaseSRWLockShared( &impl->lock );
    return S_OK;
}

static HRESULT WINAPI thumbnail_Seek( IRandomAccessStream *iface, UINT64 position )
{
    struct thumbnail *impl = impl_from_IRandomAccessStream( iface );

    TRACE( "iface %p, position %I64u.\n", iface, position );

    AcquireSRWLockExclusive( &impl->lock );
    impl->position = position;
    ReleaseSRWLockExclusive( &impl->lock );
    return S_OK;
}

static HRESULT WINAPI thumbnail_CloneStream( IRandomAccessStream *iface, IRandomAccessStream **stream )
{
    struct thumbnail *impl = impl_from_IRandomAccessStream( iface ), *copy;
    HRESULT hr;

    TRACE( "iface %p, stream %p.\n", iface, stream );

    if (!stream) return E_POINTER;
    *stream = NULL;
    if (FAILED(hr = thumbnail_at( impl, 0, &copy ))) return hr;
    *stream = &copy->IRandomAccessStream_iface;
    return S_OK;
}

static HRESULT WINAPI thumbnail_get_CanRead( IRandomAccessStream *iface, BOOLEAN *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    *value = TRUE;
    return S_OK;
}

static HRESULT WINAPI thumbnail_get_CanWrite( IRandomAccessStream *iface, BOOLEAN *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    *value = FALSE;
    return S_OK;
}

static const struct IRandomAccessStreamVtbl thumbnail_vtbl =
{
    thumbnail_QueryInterface,
    thumbnail_AddRef,
    thumbnail_Release,
    /* IInspectable methods */
    thumbnail_GetIids,
    thumbnail_GetRuntimeClassName,
    thumbnail_GetTrustLevel,
    /* IRandomAccessStream methods */
    thumbnail_get_Size,
    thumbnail_put_Size,
    thumbnail_GetInputStreamAt,
    thumbnail_GetOutputStreamAt,
    thumbnail_get_Position,
    thumbnail_Seek,
    thumbnail_CloneStream,
    thumbnail_get_CanRead,
    thumbnail_get_CanWrite,
};

DEFINE_IINSPECTABLE( thumbnail_typed, IRandomAccessStreamWithContentType, struct thumbnail, IRandomAccessStream_iface )

static const struct IRandomAccessStreamWithContentTypeVtbl thumbnail_typed_vtbl =
{
    thumbnail_typed_QueryInterface,
    thumbnail_typed_AddRef,
    thumbnail_typed_Release,
    /* IInspectable methods */
    thumbnail_typed_GetIids,
    thumbnail_typed_GetRuntimeClassName,
    thumbnail_typed_GetTrustLevel,
};

DEFINE_IINSPECTABLE( thumbnail_content_type, IContentTypeProvider, struct thumbnail, IRandomAccessStream_iface )

static HRESULT WINAPI thumbnail_content_type_get_ContentType( IContentTypeProvider *iface, HSTRING *value )
{
    static const WCHAR type[] = L"image/bmp";

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    return WindowsCreateString( type, ARRAY_SIZE(type) - 1, value );
}

static const struct IContentTypeProviderVtbl thumbnail_content_type_vtbl =
{
    thumbnail_content_type_QueryInterface,
    thumbnail_content_type_AddRef,
    thumbnail_content_type_Release,
    /* IInspectable methods */
    thumbnail_content_type_GetIids,
    thumbnail_content_type_GetRuntimeClassName,
    thumbnail_content_type_GetTrustLevel,
    /* IContentTypeProvider methods */
    thumbnail_content_type_get_ContentType,
};

DEFINE_IINSPECTABLE( thumbnail_closable, IClosable, struct thumbnail, IRandomAccessStream_iface )

static HRESULT WINAPI thumbnail_closable_Close( IClosable *iface )
{
    struct thumbnail *impl = impl_from_IClosable( iface );
    struct thumbnail_data *data;

    TRACE( "iface %p.\n", iface );

    AcquireSRWLockExclusive( &impl->lock );
    data = impl->data;
    impl->data = NULL;
    ReleaseSRWLockExclusive( &impl->lock );
    if (data) thumbnail_data_release( data );
    return S_OK;
}

static const struct IClosableVtbl thumbnail_closable_vtbl =
{
    thumbnail_closable_QueryInterface,
    thumbnail_closable_AddRef,
    thumbnail_closable_Release,
    /* IInspectable methods */
    thumbnail_closable_GetIids,
    thumbnail_closable_GetRuntimeClassName,
    thumbnail_closable_GetTrustLevel,
    /* IClosable methods */
    thumbnail_closable_Close,
};

#define START_CALL( create, call, operation )                                                      \
    do                                                                                             \
    {                                                                                              \
        struct storage_call *call_ = (call);                                                       \
        HRESULT hr_;                                                                               \
        if (!call_) return E_OUTOFMEMORY;                                                          \
        hr_ = create( NULL, &call_->IUnknown_iface, storage_call_async, operation );               \
        IUnknown_Release( &call_->IUnknown_iface );                                                \
        return hr_;                                                                                \
    } while (0)

/* other: the buffer; option: the count of bytes wanted */
static HRESULT thumbnail_read_run( struct storage_call *call, PROPVARIANT *result )
{
    struct thumbnail *impl = impl_from_IRandomAccessStream( (IRandomAccessStream *)call->object );
    IBuffer *buffer = (IBuffer *)call->other;
    struct thumbnail_data *data;
    IBufferByteAccess *access;
    UINT32 capacity, done = 0;
    BYTE *bytes;
    HRESULT hr;

    if (FAILED(hr = IBuffer_get_Capacity( buffer, &capacity ))) return hr;
    if (capacity < call->option) return E_INVALIDARG;
    if (FAILED(hr = IBuffer_QueryInterface( buffer, &IID_IBufferByteAccess, (void **)&access ))) return hr;
    hr = IBufferByteAccess_Buffer( access, &bytes );
    IBufferByteAccess_Release( access );
    if (FAILED(hr)) return hr;
    if (!(data = thumbnail_get_data( impl ))) return RO_E_CLOSED;

    AcquireSRWLockExclusive( &impl->lock );
    if (impl->position < data->size)
    {
        done = min( call->option, data->size - impl->position );
        memcpy( bytes, data->bytes + impl->position, done );
        impl->position += done;
    }
    ReleaseSRWLockExclusive( &impl->lock );
    thumbnail_data_release( data );

    IBuffer_put_Length( buffer, done );
    result->vt = VT_UNKNOWN;
    IBuffer_AddRef( buffer );
    result->punkVal = (IUnknown *)buffer;
    return S_OK;
}

static HRESULT thumbnail_write_run( struct storage_call *call, PROPVARIANT *result )
{
    return STG_E_ACCESSDENIED;
}

static HRESULT thumbnail_flush_run( struct storage_call *call, PROPVARIANT *result )
{
    result->vt = VT_UI1;
    result->bVal = TRUE;
    return S_OK;
}

DEFINE_IINSPECTABLE( thumbnail_input, IInputStream, struct thumbnail, IRandomAccessStream_iface )

static HRESULT WINAPI thumbnail_input_ReadAsync( IInputStream *iface, IBuffer *buffer, UINT32 count,
        InputStreamOptions options, IAsyncOperationWithProgress_IBuffer_UINT32 **operation )
{
    struct thumbnail *impl = impl_from_IInputStream( iface );

    TRACE( "iface %p, buffer %p, count %u, options %d, operation %p.\n", iface, buffer, count, options, operation );

    if (!operation) return E_POINTER;
    *operation = NULL;
    if (!buffer) return E_POINTER;
    START_CALL( async_operation_buffer_uint32_create,
                storage_call_create( thumbnail_read_run, &impl->IRandomAccessStream_iface, buffer, NULL, count ), operation );
}

static const struct IInputStreamVtbl thumbnail_input_vtbl =
{
    thumbnail_input_QueryInterface,
    thumbnail_input_AddRef,
    thumbnail_input_Release,
    /* IInspectable methods */
    thumbnail_input_GetIids,
    thumbnail_input_GetRuntimeClassName,
    thumbnail_input_GetTrustLevel,
    /* IInputStream methods */
    thumbnail_input_ReadAsync,
};

DEFINE_IINSPECTABLE( thumbnail_output, IOutputStream, struct thumbnail, IRandomAccessStream_iface )

static HRESULT WINAPI thumbnail_output_WriteAsync( IOutputStream *iface, IBuffer *buffer,
        IAsyncOperationWithProgress_UINT32_UINT32 **operation )
{
    struct thumbnail *impl = impl_from_IOutputStream( iface );

    TRACE( "iface %p, buffer %p, operation %p.\n", iface, buffer, operation );

    if (!operation) return E_POINTER;
    *operation = NULL;
    if (!buffer) return E_POINTER;
    START_CALL( async_operation_uint32_uint32_create,
                storage_call_create( thumbnail_write_run, &impl->IRandomAccessStream_iface, buffer, NULL, 0 ), operation );
}

static HRESULT WINAPI thumbnail_output_FlushAsync( IOutputStream *iface, IAsyncOperation_boolean **operation )
{
    struct thumbnail *impl = impl_from_IOutputStream( iface );

    TRACE( "iface %p, operation %p.\n", iface, operation );

    if (!operation) return E_POINTER;
    *operation = NULL;
    START_CALL( async_operation_boolean_create,
                storage_call_create( thumbnail_flush_run, &impl->IRandomAccessStream_iface, NULL, NULL, 0 ), operation );
}

static const struct IOutputStreamVtbl thumbnail_output_vtbl =
{
    thumbnail_output_QueryInterface,
    thumbnail_output_AddRef,
    thumbnail_output_Release,
    /* IInspectable methods */
    thumbnail_output_GetIids,
    thumbnail_output_GetRuntimeClassName,
    thumbnail_output_GetTrustLevel,
    /* IOutputStream methods */
    thumbnail_output_WriteAsync,
    thumbnail_output_FlushAsync,
};

DEFINE_IINSPECTABLE( thumbnail_properties, IThumbnailProperties, struct thumbnail, IRandomAccessStream_iface )

static HRESULT WINAPI thumbnail_properties_get_OriginalWidth( IThumbnailProperties *iface, UINT32 *value )
{
    struct thumbnail *impl = impl_from_IThumbnailProperties( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    *value = impl->info->width;
    return S_OK;
}

static HRESULT WINAPI thumbnail_properties_get_OriginalHeight( IThumbnailProperties *iface, UINT32 *value )
{
    struct thumbnail *impl = impl_from_IThumbnailProperties( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    *value = impl->info->height;
    return S_OK;
}

static HRESULT WINAPI thumbnail_properties_get_ReturnedSmallerCachedSize( IThumbnailProperties *iface, boolean *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    *value = FALSE;
    return S_OK;
}

static HRESULT WINAPI thumbnail_properties_get_Type( IThumbnailProperties *iface, ThumbnailType *value )
{
    struct thumbnail *impl = impl_from_IThumbnailProperties( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    *value = impl->info->type;
    return S_OK;
}

static const struct IThumbnailPropertiesVtbl thumbnail_properties_vtbl =
{
    thumbnail_properties_QueryInterface,
    thumbnail_properties_AddRef,
    thumbnail_properties_Release,
    /* IInspectable methods */
    thumbnail_properties_GetIids,
    thumbnail_properties_GetRuntimeClassName,
    thumbnail_properties_GetTrustLevel,
    /* IThumbnailProperties methods */
    thumbnail_properties_get_OriginalWidth,
    thumbnail_properties_get_OriginalHeight,
    thumbnail_properties_get_ReturnedSmallerCachedSize,
    thumbnail_properties_get_Type,
};

static HRESULT thumbnail_alloc( struct thumbnail_data *data, struct thumbnail **out )
{
    struct thumbnail *impl;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IRandomAccessStream_iface.lpVtbl = &thumbnail_vtbl;
    impl->IRandomAccessStreamWithContentType_iface.lpVtbl = &thumbnail_typed_vtbl;
    impl->IContentTypeProvider_iface.lpVtbl = &thumbnail_content_type_vtbl;
    impl->IInputStream_iface.lpVtbl = &thumbnail_input_vtbl;
    impl->IOutputStream_iface.lpVtbl = &thumbnail_output_vtbl;
    impl->IClosable_iface.lpVtbl = &thumbnail_closable_vtbl;
    impl->IThumbnailProperties_iface.lpVtbl = &thumbnail_properties_vtbl;
    impl->ref = 1;
    InitializeSRWLock( &impl->lock );
    InterlockedIncrement( &data->ref );
    InterlockedIncrement( &data->ref );
    impl->data = data;
    impl->info = data;
    *out = impl;
    return S_OK;
}

/* a bottom-up 32-bit BMP as Windows makes them for thumbnails; the pixels are filled in by the caller */
static struct thumbnail_data *bitmap_create( UINT32 width, UINT32 height, ThumbnailType type, DWORD **pixels )
{
    /* the masks after the header are in the order blue, green, red */
    static const DWORD masks[3] = { 0x000000ff, 0x0000ff00, 0x00ff0000 };
    struct thumbnail_data *data;
    BITMAPFILEHEADER *file;
    BITMAPV5HEADER *info;
    UINT64 size = BMP_HEADERS + (UINT64)width * height * 4;

    if (!(data = calloc( 1, sizeof(*data) ))) return NULL;
    if (!(data->bytes = calloc( 1, size )))
    {
        free( data );
        return NULL;
    }
    data->ref = 1;
    data->size = size;
    data->width = width;
    data->height = height;
    data->type = type;

    file = (BITMAPFILEHEADER *)data->bytes;
    file->bfType = 0x4d42;
    file->bfSize = size;
    file->bfOffBits = BMP_HEADERS;
    info = (BITMAPV5HEADER *)(file + 1);
    info->bV5Size = sizeof(*info);
    info->bV5Width = width;
    info->bV5Height = height;
    info->bV5Planes = 1;
    info->bV5BitCount = 32;
    info->bV5Compression = BI_BITFIELDS;
    info->bV5RedMask = masks[2];
    info->bV5GreenMask = masks[1];
    info->bV5BlueMask = masks[0];
    info->bV5AlphaMask = 0xff000000;
    info->bV5CSType = LCS_WINDOWS_COLOR_SPACE;
    memcpy( info + 1, masks, sizeof(masks) );
    *pixels = (DWORD *)(data->bytes + BMP_HEADERS);
    return data;
}

/* the icon of the item, drawn at size x size; an item that is gone gets the icon of its kind */
static HRESULT icon_thumbnail( const WCHAR *path, BOOL folder, UINT32 size, struct thumbnail_data **out )
{
    BITMAPINFO info = {{ .biSize = sizeof(BITMAPINFOHEADER), .biWidth = size, .biHeight = size, .biPlanes = 1,
                         .biBitCount = 32, .biCompression = BI_RGB }};
    struct thumbnail_data *data;
    HBITMAP bitmap, mask_bitmap = NULL;
    DWORD *pixels, *bits, *mask_bits;
    SHFILEINFOW file_info;
    IImageList *list;
    HICON icon = NULL;
    BOOL alpha = FALSE;
    HDC dc;
    int list_kind;
    UINT32 i;
    HRESULT hr;

    if (!SHGetFileInfoW( path, 0, &file_info, sizeof(file_info), SHGFI_SYSICONINDEX ) &&
        !SHGetFileInfoW( path, folder ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL, &file_info, sizeof(file_info),
                         SHGFI_SYSICONINDEX | SHGFI_USEFILEATTRIBUTES )) return E_FAIL;
    if (size <= 16) list_kind = SHIL_SMALL;
    else if (size <= 32) list_kind = SHIL_LARGE;
    else if (size <= 48) list_kind = SHIL_EXTRALARGE;
    else list_kind = SHIL_JUMBO;
    if (FAILED(hr = SHGetImageList( list_kind, &IID_IImageList, (void **)&list ))
        && FAILED(hr = SHGetImageList( SHIL_LARGE, &IID_IImageList, (void **)&list ))) return hr;
    hr = IImageList_GetIcon( list, file_info.iIcon, ILD_TRANSPARENT, &icon );
    IImageList_Release( list );
    if (FAILED(hr)) return hr;

    if (!(data = bitmap_create( size, size, ThumbnailType_Icon, &pixels )))
    {
        DestroyIcon( icon );
        return E_OUTOFMEMORY;
    }

    dc = CreateCompatibleDC( NULL );
    if ((bitmap = CreateDIBSection( dc, &info, DIB_RGB_COLORS, (void **)&bits, NULL, 0 )))
    {
        HGDIOBJ old = SelectObject( dc, bitmap );
        DrawIconEx( dc, 0, 0, icon, size, size, 0, NULL, DI_NORMAL );
        GdiFlush();
        for (i = 0; i < size * size && !alpha; i++) alpha = (bits[i] >> 24) != 0;
        if (!alpha && (mask_bitmap = CreateDIBSection( dc, &info, DIB_RGB_COLORS, (void **)&mask_bits, NULL, 0 )))
        {
            /* an icon without alpha: its mask says which pixels are drawn */
            SelectObject( dc, mask_bitmap );
            DrawIconEx( dc, 0, 0, icon, size, size, 0, NULL, DI_MASK );
            GdiFlush();
            for (i = 0; i < size * size; i++) if (!(mask_bits[i] & 0xffffff)) bits[i] |= 0xff000000;
        }
        SelectObject( dc, old );
        memcpy( pixels, bits, (size_t)size * size * 4 );
        if (mask_bitmap) DeleteObject( mask_bitmap );
        DeleteObject( bitmap );
        hr = S_OK;
    }
    else hr = E_OUTOFMEMORY;
    DeleteDC( dc );
    DestroyIcon( icon );

    if (FAILED(hr)) thumbnail_data_release( data );
    else *out = data;
    return hr;
}

static BOOL is_picture( const WCHAR *path )
{
    static const WCHAR *const extensions[] =
    {
        L".bmp", L".dib", L".gif", L".ico", L".jfif", L".jpe", L".jpeg", L".jpg", L".png", L".tif", L".tiff",
    };
    const WCHAR *dot = wcsrchr( path, '.' );
    UINT32 i;

    if (!dot || wcschr( dot, '\\' )) return FALSE;
    for (i = 0; i < ARRAY_SIZE(extensions); i++) if (!wcsicmp( dot, extensions[i] )) return TRUE;
    return FALSE;
}

/* the picture of a file (or in stream, when there is one), scaled into size x size (fit) or into a square of that size
 * (square) */
static HRESULT picture_thumbnail( const WCHAR *path, IStream *stream, UINT32 size, BOOL square, BOOL enlarge, struct thumbnail_data **out )
{
    IWICFormatConverter *converter = NULL;
    IWICBitmapDecoder *decoder = NULL;
    IWICBitmapFrameDecode *frame = NULL;
    IWICBitmapScaler *scaler = NULL;
    IWICImagingFactory *factory;
    struct thumbnail_data *data;
    UINT width, height, scaled_width, scaled_height, x0, y0, y;
    DWORD *pixels, *rows = NULL;
    HRESULT hr;

    if (FAILED(hr = CoCreateInstance( &CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory,
                                      (void **)&factory ))) return hr;
    if (stream) hr = IWICImagingFactory_CreateDecoderFromStream( factory, stream, NULL, WICDecodeMetadataCacheOnDemand, &decoder );
    else hr = IWICImagingFactory_CreateDecoderFromFilename( factory, path, NULL, GENERIC_READ,
                                                            WICDecodeMetadataCacheOnDemand, &decoder );
    if (FAILED(hr)) goto done;
    if (FAILED(hr = IWICBitmapDecoder_GetFrame( decoder, 0, &frame ))) goto done;
    if (FAILED(hr = IWICBitmapFrameDecode_GetSize( frame, &width, &height ))) goto done;
    if (!width || !height) { hr = E_FAIL; goto done; }

    if (!enlarge && width <= size && height <= size)
    {
        scaled_width = width;
        scaled_height = height;
    }
    else if (width >= height)
    {
        scaled_width = size;
        scaled_height = max( 1, ((UINT64)height * size + width / 2) / width );
    }
    else
    {
        scaled_height = size;
        scaled_width = max( 1, ((UINT64)width * size + height / 2) / height );
    }

    if (FAILED(hr = IWICImagingFactory_CreateBitmapScaler( factory, &scaler ))) goto done;
    if (FAILED(hr = IWICBitmapScaler_Initialize( scaler, (IWICBitmapSource *)frame, scaled_width, scaled_height,
                                                 WICBitmapInterpolationModeFant ))) goto done;
    if (FAILED(hr = IWICImagingFactory_CreateFormatConverter( factory, &converter ))) goto done;
    if (FAILED(hr = IWICFormatConverter_Initialize( converter, (IWICBitmapSource *)scaler, &GUID_WICPixelFormat32bppBGRA,
                                                    WICBitmapDitherTypeNone, NULL, 0.0, WICBitmapPaletteTypeCustom )))
        goto done;
    if (!(rows = malloc( (size_t)scaled_width * scaled_height * 4 ))) { hr = E_OUTOFMEMORY; goto done; }
    if (FAILED(hr = IWICFormatConverter_CopyPixels( converter, NULL, scaled_width * 4, scaled_width * scaled_height * 4,
                                                    (BYTE *)rows ))) goto done;

    width = square ? size : scaled_width;
    height = square ? size : scaled_height;
    if (!(data = bitmap_create( width, height, ThumbnailType_Image, &pixels ))) { hr = E_OUTOFMEMORY; goto done; }
    x0 = (width - scaled_width) / 2;
    y0 = (height - scaled_height) / 2;
    /* the BMP is bottom-up */
    for (y = 0; y < scaled_height; y++)
        memcpy( pixels + (size_t)(height - 1 - y0 - y) * width + x0, rows + (size_t)y * scaled_width, scaled_width * 4 );
    *out = data;

done:
    free( rows );
    if (converter) IWICFormatConverter_Release( converter );
    if (scaler) IWICBitmapScaler_Release( scaler );
    if (frame) IWICBitmapFrameDecode_Release( frame );
    if (decoder) IWICBitmapDecoder_Release( decoder );
    IWICImagingFactory_Release( factory );
    return hr;
}

HRESULT thumbnail_options_check( INT32 mode, UINT32 size, UINT32 options )
{
    if (mode < ThumbnailMode_PicturesView || mode > ThumbnailMode_SingleItem) return E_INVALIDARG;
    if (options & ~(ThumbnailOptions_ReturnOnlyIfCached | ThumbnailOptions_ResizeThumbnail |
                    ThumbnailOptions_UseCurrentScale)) return E_INVALIDARG;
    if ((options & ThumbnailOptions_ResizeThumbnail) && size > MAX_THUMBNAIL) return E_INVALIDARG;
    return S_OK;
}

/* the thumbnail of the item at path (a StorageItemThumbnail, or NULL when there is none) */
HRESULT thumbnail_create( const WCHAR *path, BOOL folder, INT32 mode, UINT32 size, UINT32 options, IUnknown **out )
{
    struct thumbnail_data *data = NULL;
    struct thumbnail *impl;
    IStream *stream;
    BOOL single = mode == ThumbnailMode_SingleItem;
    BOOL wide = mode == ThumbnailMode_PicturesView || mode == ThumbnailMode_VideosView;
    HRESULT hr;

    *out = NULL;
    if (!size)
    {
        if (single) size = 256;
        else if (wide) size = 190;
        else size = 40;
    }
    size = min( size, MAX_THUMBNAIL );

    if (folder)
    {
        if (wide) return S_OK;
    }
    else if (is_picture( path ))
    {
        hr = picture_thumbnail( path, NULL, size, !single && !wide, !!(options & ThumbnailOptions_ResizeThumbnail), &data );
        if (FAILED(hr))
        {
            TRACE( "no picture in %s, %#lx.\n", debugstr_w( path ), hr );
            if (!single) return S_OK;
        }
    }
    else if (file_is_media( path ) && SUCCEEDED(file_get_embedded_picture( path, &stream )))
    {
        hr = picture_thumbnail( path, stream, size, !single && !wide, !!(options & ThumbnailOptions_ResizeThumbnail), &data );
        if (FAILED(hr)) TRACE( "the picture in %s cannot be read, %#lx.\n", debugstr_w( path ), hr );
        IStream_Release( stream );
    }
    if (!data && FAILED(hr = icon_thumbnail( path, folder, size, &data ))) return hr;

    hr = thumbnail_alloc( data, &impl );
    thumbnail_data_release( data );
    if (FAILED(hr)) return hr;
    /* the default interface of the class */
    *out = (IUnknown *)&impl->IRandomAccessStreamWithContentType_iface;
    return S_OK;
}

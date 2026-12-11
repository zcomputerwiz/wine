/*
 * Windows.Graphics.Imaging SoftwareBitmap tests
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

#include <stdarg.h>
#include <math.h>
#define COBJMACROS
#include "windef.h"
#include "winbase.h"
#include "winstring.h"
#include "inspectable.h"
#include "roapi.h"
#define WIDL_using_Windows_Foundation
#include "windows.foundation.h"
#include "windows.storage.streams.h"
#include "windows.graphics.directx.direct3d11.h"
/* graphics.c defines the IIDs of the headers above */
#include "initguid.h"
#include "wincodec.h"
#include "mfobjects.h"
#include "weakreference.h"
#define WIDL_using_Windows_Graphics_Imaging
#include "windows.graphics.imaging.h"
#include "memorybuffer.h"
#include "windows.graphics.imaging.interop.h"
#include "wine/test.h"

#define MF_E_UNSUPPORTED_FORMAT_PAIR ((HRESULT)0xc00d3e8c)
#define MF_E_INVALIDMEDIATYPE ((HRESULT)0xc00d36b4)

#define check_interface( obj, iid, supported ) _check_interface( __LINE__, obj, iid, supported )
static void _check_interface( unsigned int line, void *obj, const IID *iid, BOOL supported )
{
    IUnknown *iface = obj, *unknown;
    HRESULT hr;

    hr = IUnknown_QueryInterface( iface, iid, (void **)&unknown );
    ok_(__FILE__, line)( (supported && hr == S_OK) || (!supported && hr == E_NOINTERFACE),
                         "%s: got hr %#lx.\n", wine_dbgstr_guid( iid ), hr );
    if (SUCCEEDED(hr)) IUnknown_Release( unknown );
}

static ISoftwareBitmapFactory *bitmap_factory;
static ISoftwareBitmapStatics *bitmap_statics;

static BOOL is_yuv( BitmapPixelFormat format )
{
    return format == BitmapPixelFormat_Nv12 || format == BitmapPixelFormat_Yuy2 || format == BitmapPixelFormat_P010;
}

static ISoftwareBitmap *create_bitmap( BitmapPixelFormat format, INT32 width, INT32 height, BitmapAlphaMode alpha )
{
    ISoftwareBitmap *bitmap = NULL;
    HRESULT hr = ISoftwareBitmapFactory_CreateWithAlpha( bitmap_factory, format, width, height, alpha, &bitmap );
    ok( hr == S_OK, "CreateWithAlpha %d %dx%d %d: got hr %#lx.\n", format, width, height, alpha, hr );
    return bitmap;
}

static void close_object( void *object )
{
    IClosable *closable;
    HRESULT hr;

    hr = IUnknown_QueryInterface( (IUnknown *)object, &IID_IClosable, (void **)&closable );
    ok( hr == S_OK, "QueryInterface IClosable: got hr %#lx.\n", hr );
    hr = IClosable_Close( closable );
    ok( hr == S_OK, "Close: got hr %#lx.\n", hr );
    IClosable_Release( closable );
}

struct locked
{
    IBitmapBuffer *buffer;
    IMemoryBufferReference *reference;
    BYTE *data;
    UINT32 capacity;
    BitmapPlaneDescription plane;
};

static HRESULT lock_bitmap( ISoftwareBitmap *bitmap, BitmapBufferAccessMode mode, struct locked *locked )
{
    IMemoryBufferByteAccess *access;
    IMemoryBuffer *memory;
    HRESULT hr;

    memset( locked, 0, sizeof(*locked) );
    if (FAILED(hr = ISoftwareBitmap_LockBuffer( bitmap, mode, &locked->buffer ))) return hr;
    hr = IBitmapBuffer_GetPlaneDescription( locked->buffer, 0, &locked->plane );
    ok( hr == S_OK, "GetPlaneDescription: got hr %#lx.\n", hr );
    hr = IBitmapBuffer_QueryInterface( locked->buffer, &IID_IMemoryBuffer, (void **)&memory );
    ok( hr == S_OK, "QueryInterface IMemoryBuffer: got hr %#lx.\n", hr );
    hr = IMemoryBuffer_CreateReference( memory, &locked->reference );
    ok( hr == S_OK, "CreateReference: got hr %#lx.\n", hr );
    IMemoryBuffer_Release( memory );
    hr = IMemoryBufferReference_QueryInterface( locked->reference, &IID_IMemoryBufferByteAccess, (void **)&access );
    ok( hr == S_OK, "QueryInterface IMemoryBufferByteAccess: got hr %#lx.\n", hr );
    hr = IMemoryBufferByteAccess_GetBuffer( access, &locked->data, &locked->capacity );
    ok( hr == S_OK, "GetBuffer: got hr %#lx.\n", hr );
    IMemoryBufferByteAccess_Release( access );
    return S_OK;
}

static void unlock_bitmap( struct locked *locked )
{
    IMemoryBufferReference_Release( locked->reference );
    IBitmapBuffer_Release( locked->buffer );
}

#define check_bitmap( a, b, c, d, e, f ) _check_bitmap( __LINE__, a, b, c, d, e, f )
static void _check_bitmap( unsigned int line, ISoftwareBitmap *bitmap, BitmapPixelFormat format,
                           BitmapAlphaMode alpha, INT32 width, INT32 height, boolean read_only )
{
    BitmapPixelFormat got_format = -1;
    BitmapAlphaMode got_alpha = -1;
    INT32 got_width = -1, got_height = -1;
    boolean got_read_only = 2;
    HRESULT hr;

    hr = ISoftwareBitmap_get_BitmapPixelFormat( bitmap, &got_format );
    ok_(__FILE__, line)( hr == S_OK && got_format == format, "format: got hr %#lx, %d.\n", hr, got_format );
    hr = ISoftwareBitmap_get_BitmapAlphaMode( bitmap, &got_alpha );
    ok_(__FILE__, line)( hr == S_OK && got_alpha == alpha, "alpha: got hr %#lx, %d.\n", hr, got_alpha );
    hr = ISoftwareBitmap_get_PixelWidth( bitmap, &got_width );
    ok_(__FILE__, line)( hr == S_OK && got_width == width, "width: got hr %#lx, %d.\n", hr, got_width );
    hr = ISoftwareBitmap_get_PixelHeight( bitmap, &got_height );
    ok_(__FILE__, line)( hr == S_OK && got_height == height, "height: got hr %#lx, %d.\n", hr, got_height );
    hr = ISoftwareBitmap_get_IsReadOnly( bitmap, &got_read_only );
    ok_(__FILE__, line)( hr == S_OK && got_read_only == read_only, "read-only: got hr %#lx, %d.\n", hr,
                         got_read_only );
}

#define check_dpi( a, b, c ) _check_dpi( __LINE__, a, b, c )
static void _check_dpi( unsigned int line, ISoftwareBitmap *bitmap, double x, double y )
{
    double got_x = -1.0, got_y = -1.0;
    HRESULT hr;

    hr = ISoftwareBitmap_get_DpiX( bitmap, &got_x );
    ok_(__FILE__, line)( hr == S_OK && got_x == x, "DpiX: got hr %#lx, %f.\n", hr, got_x );
    hr = ISoftwareBitmap_get_DpiY( bitmap, &got_y );
    ok_(__FILE__, line)( hr == S_OK && got_y == y, "DpiY: got hr %#lx, %f.\n", hr, got_y );
}

static void test_create(void)
{
    static const struct
    {
        BitmapPixelFormat format;
        INT32 width, height;
        HRESULT hr;
        BitmapAlphaMode alpha;
        INT32 stride;
        UINT32 capacity;
        INT32 planes;
        BitmapPlaneDescription plane1;
    }
    tests[] =
    {
        {BitmapPixelFormat_Bgra8, 3, 2, S_OK, BitmapAlphaMode_Straight, 12, 24, 1},
        {BitmapPixelFormat_Rgba8, 3, 2, S_OK, BitmapAlphaMode_Straight, 12, 24, 1},
        {BitmapPixelFormat_Gray8, 3, 2, S_OK, BitmapAlphaMode_Ignore, 4, 7, 1},
        {BitmapPixelFormat_Gray16, 3, 2, S_OK, BitmapAlphaMode_Ignore, 8, 14, 1},
        {BitmapPixelFormat_Rgba16, 3, 2, S_OK, BitmapAlphaMode_Straight, 24, 48, 1},
        {BitmapPixelFormat_Nv12, 4, 2, S_OK, BitmapAlphaMode_Ignore, 64, 192, 2, {128, 2, 1, 64}},
        {BitmapPixelFormat_Nv12, 3, 3, S_OK, BitmapAlphaMode_Ignore, 64, 288, 2, {192, 1, 1, 64}},
        {BitmapPixelFormat_Yuy2, 4, 2, S_OK, BitmapAlphaMode_Ignore, 64, 128, 1},
        {BitmapPixelFormat_P010, 4, 2, S_OK, BitmapAlphaMode_Ignore, 64, 192, 2, {128, 2, 1, 64}},
        {BitmapPixelFormat_Unknown, 3, 2, E_INVALIDARG},
        {BitmapPixelFormat_Bgra8, 0, 2, E_INVALIDARG},
        {BitmapPixelFormat_Bgra8, -1, 2, E_INVALIDARG},
        {BitmapPixelFormat_Bgra8, 3, 0, E_INVALIDARG},
        {13, 3, 2, E_INVALIDARG},
    };
    BitmapPlaneDescription plane;
    ISoftwareBitmap *bitmap, *other;
    BitmapAlphaMode alpha;
    struct locked locked;
    unsigned int i, j;
    UINT32 capacity;
    HSTRING name;
    INT32 count;
    HRESULT hr;

    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        winetest_push_context( "%u", i );
        bitmap = NULL;
        hr = ISoftwareBitmapFactory_Create( bitmap_factory, tests[i].format, tests[i].width, tests[i].height, &bitmap );
        todo_wine_if( is_yuv( tests[i].format ) )
        ok( hr == tests[i].hr, "Create: got hr %#lx.\n", hr );
        if (FAILED(hr))
        {
            ok( !bitmap, "got bitmap %p.\n", bitmap );
            winetest_pop_context();
            continue;
        }
        check_bitmap( bitmap, tests[i].format, tests[i].alpha, tests[i].width, tests[i].height, FALSE );
        check_dpi( bitmap, 96.0, 96.0 );

        for (j = BitmapAlphaMode_Premultiplied; j <= BitmapAlphaMode_Ignore + 1; j++)
        {
            BOOL valid = j <= BitmapAlphaMode_Ignore && (tests[i].alpha == BitmapAlphaMode_Straight ||
                                                         j == BitmapAlphaMode_Ignore);
            other = NULL;
            hr = ISoftwareBitmapFactory_CreateWithAlpha( bitmap_factory, tests[i].format, tests[i].width,
                                                         tests[i].height, j, &other );
            ok( hr == (valid ? S_OK : E_INVALIDARG), "CreateWithAlpha %u: got hr %#lx.\n", j, hr );
            if (!other) continue;
            ISoftwareBitmap_get_BitmapAlphaMode( other, &alpha );
            ok( alpha == j, "CreateWithAlpha %u: got alpha %d.\n", j, alpha );
            ISoftwareBitmap_Release( other );
        }

        hr = lock_bitmap( bitmap, BitmapBufferAccessMode_Read, &locked );
        ok( hr == S_OK, "lock: got hr %#lx.\n", hr );
        hr = IBitmapBuffer_GetPlaneCount( locked.buffer, &count );
        ok( hr == S_OK && count == tests[i].planes, "GetPlaneCount: got hr %#lx, %d.\n", hr, count );
        ok( !locked.plane.StartIndex && locked.plane.Width == tests[i].width &&
            locked.plane.Height == tests[i].height && locked.plane.Stride == tests[i].stride,
            "plane 0: got %d %dx%d stride %d.\n", locked.plane.StartIndex, locked.plane.Width, locked.plane.Height,
            locked.plane.Stride );
        ok( locked.capacity == tests[i].capacity, "GetBuffer: got capacity %u.\n", locked.capacity );
        hr = IMemoryBufferReference_get_Capacity( locked.reference, &capacity );
        ok( hr == S_OK && capacity == tests[i].capacity, "get_Capacity: got hr %#lx, %u.\n", hr, capacity );
        ok( locked.data && (is_yuv( tests[i].format ) || !locked.data[0]), "got data %p.\n", locked.data );
        if (tests[i].planes > 1)
        {
            hr = IBitmapBuffer_GetPlaneDescription( locked.buffer, 1, &plane );
            ok( hr == S_OK && !memcmp( &plane, &tests[i].plane1, sizeof(plane) ),
                "plane 1: got hr %#lx, %d %dx%d stride %d.\n", hr, plane.StartIndex, plane.Width, plane.Height,
                plane.Stride );
        }
        hr = IBitmapBuffer_GetPlaneDescription( locked.buffer, tests[i].planes, &plane );
        ok( hr == E_INVALIDARG, "plane %d: got hr %#lx.\n", tests[i].planes, hr );
        unlock_bitmap( &locked );
        ISoftwareBitmap_Release( bitmap );
        winetest_pop_context();
    }

    bitmap = create_bitmap( BitmapPixelFormat_Bgra8, 3, 2, BitmapAlphaMode_Premultiplied );
    check_interface( bitmap, &IID_IUnknown, TRUE );
    check_interface( bitmap, &IID_IInspectable, TRUE );
    check_interface( bitmap, &IID_IAgileObject, TRUE );
    check_interface( bitmap, &IID_ISoftwareBitmap, TRUE );
    check_interface( bitmap, &IID_IClosable, TRUE );
    check_interface( bitmap, &IID_ISoftwareBitmapNative, TRUE );
    check_interface( bitmap, &IID_IWeakReferenceSource, TRUE );
    check_interface( bitmap, &IID_IMemoryBuffer, FALSE );
    hr = ISoftwareBitmap_GetRuntimeClassName( bitmap, &name );
    ok( hr == S_OK, "GetRuntimeClassName: got hr %#lx.\n", hr );
    ok( !wcscmp( WindowsGetStringRawBuffer( name, NULL ), L"Windows.Graphics.Imaging.SoftwareBitmap" ),
        "got name %s.\n", debugstr_hstring( name ) );
    WindowsDeleteString( name );

    hr = ISoftwareBitmap_put_DpiX( bitmap, 120.5 );
    ok( hr == S_OK, "put_DpiX: got hr %#lx.\n", hr );
    hr = ISoftwareBitmap_put_DpiY( bitmap, -3.0 );
    ok( hr == E_INVALIDARG, "put_DpiY: got hr %#lx.\n", hr );
    check_dpi( bitmap, 120.5, 96.0 );
    ISoftwareBitmap_Release( bitmap );
}

static void test_lock(void)
{
    static const BitmapBufferAccessMode modes[] = {BitmapBufferAccessMode_Read, BitmapBufferAccessMode_ReadWrite,
                                                   BitmapBufferAccessMode_Write};
    ISoftwareBitmap *bitmap, *view, *view2, *copy;
    IMemoryBufferReference *reference;
    struct locked first, second;
    IMemoryBuffer *memory;
    IBitmapBuffer *buffer;
    unsigned int i, j;
    UINT32 capacity;
    INT32 count;
    HRESULT hr;
    BYTE *data;

    bitmap = create_bitmap( BitmapPixelFormat_Bgra8, 3, 2, BitmapAlphaMode_Premultiplied );
    hr = lock_bitmap( bitmap, BitmapBufferAccessMode_ReadWrite, &first );
    ok( hr == S_OK, "lock: got hr %#lx.\n", hr );
    memset( first.data, 0x11, first.capacity );
    first.data[0] = 0x42;
    check_interface( first.buffer, &IID_IAgileObject, TRUE );
    check_interface( first.buffer, &IID_IClosable, TRUE );
    check_interface( first.reference, &IID_IAgileObject, TRUE );
    check_interface( first.reference, &IID_IClosable, TRUE );
    unlock_bitmap( &first );

    /* reads share the lock, anything else is exclusive */
    for (i = 0; i < ARRAY_SIZE(modes); i++)
        for (j = 0; j < ARRAY_SIZE(modes); j++)
        {
            BOOL shared = !i && !j;

            hr = lock_bitmap( bitmap, modes[i], &first );
            ok( hr == S_OK, "lock %d: got hr %#lx.\n", modes[i], hr );
            buffer = NULL;
            hr = ISoftwareBitmap_LockBuffer( bitmap, modes[j], &buffer );
            ok( hr == (shared ? S_OK : E_ACCESSDENIED), "lock %d while %d held: got hr %#lx.\n", modes[j], modes[i],
                hr );
            ok( !buffer == !shared, "got buffer %p.\n", buffer );
            if (buffer) IBitmapBuffer_Release( buffer );
            ok( first.data[0] == 0x42, "got data %#x.\n", first.data[0] );
            unlock_bitmap( &first );
        }

    /* the lock lasts while the buffer or a reference is open */
    hr = lock_bitmap( bitmap, BitmapBufferAccessMode_Read, &first );
    ok( hr == S_OK, "lock: got hr %#lx.\n", hr );
    close_object( first.buffer );
    hr = ISoftwareBitmap_LockBuffer( bitmap, BitmapBufferAccessMode_Write, &buffer );
    ok( hr == E_ACCESSDENIED, "lock with the buffer closed, reference open: got hr %#lx.\n", hr );
    hr = IMemoryBufferReference_get_Capacity( first.reference, &capacity );
    ok( hr == S_OK && capacity == 24, "get_Capacity: got hr %#lx, %u.\n", hr, capacity );
    count = -1;
    hr = IBitmapBuffer_GetPlaneCount( first.buffer, &count );
    ok( hr == RO_E_CLOSED, "GetPlaneCount: got hr %#lx, %d.\n", hr, count );
    hr = IBitmapBuffer_QueryInterface( first.buffer, &IID_IMemoryBuffer, (void **)&memory );
    ok( hr == S_OK, "QueryInterface IMemoryBuffer: got hr %#lx.\n", hr );
    hr = IMemoryBuffer_CreateReference( memory, &reference );
    ok( hr == S_OK, "CreateReference after Close: got hr %#lx.\n", hr );
    IMemoryBufferReference_Release( reference );
    IMemoryBuffer_Release( memory );
    unlock_bitmap( &first );
    hr = ISoftwareBitmap_LockBuffer( bitmap, BitmapBufferAccessMode_Write, &buffer );
    ok( hr == S_OK, "lock with both released: got hr %#lx.\n", hr );
    IBitmapBuffer_Release( buffer );

    hr = lock_bitmap( bitmap, BitmapBufferAccessMode_Read, &first );
    ok( hr == S_OK, "lock: got hr %#lx.\n", hr );
    close_object( first.reference );
    hr = ISoftwareBitmap_LockBuffer( bitmap, BitmapBufferAccessMode_Write, &buffer );
    ok( hr == E_ACCESSDENIED, "lock with the reference closed, buffer open: got hr %#lx.\n", hr );
    {
        IMemoryBufferByteAccess *access;

        IMemoryBufferReference_QueryInterface( first.reference, &IID_IMemoryBufferByteAccess, (void **)&access );
        data = (BYTE *)0xdeadbeef;
        capacity = 1234;
        hr = IMemoryBufferByteAccess_GetBuffer( access, &data, &capacity );
        ok( hr == S_OK && !data && !capacity, "GetBuffer after Close: got hr %#lx, %p %u.\n", hr, data, capacity );
        IMemoryBufferByteAccess_Release( access );
    }
    hr = IMemoryBufferReference_get_Capacity( first.reference, &capacity );
    ok( hr == S_OK && !capacity, "get_Capacity after Close: got hr %#lx, %u.\n", hr, capacity );
    close_object( first.buffer );
    hr = ISoftwareBitmap_LockBuffer( bitmap, BitmapBufferAccessMode_Write, &buffer );
    ok( hr == S_OK, "lock with both closed: got hr %#lx.\n", hr );
    IBitmapBuffer_Release( buffer );
    unlock_bitmap( &first );

    /* a read-only view shares the pixels and the lock */
    hr = ISoftwareBitmap_GetReadOnlyView( bitmap, &view );
    ok( hr == S_OK, "GetReadOnlyView: got hr %#lx.\n", hr );
    ok( view != bitmap, "got the same object.\n" );
    check_bitmap( view, BitmapPixelFormat_Bgra8, BitmapAlphaMode_Premultiplied, 3, 2, TRUE );
    hr = ISoftwareBitmap_LockBuffer( view, BitmapBufferAccessMode_ReadWrite, &buffer );
    ok( hr == E_ACCESSDENIED, "view ReadWrite lock: got hr %#lx.\n", hr );
    hr = ISoftwareBitmap_LockBuffer( view, BitmapBufferAccessMode_Write, &buffer );
    ok( hr == E_ACCESSDENIED, "view Write lock: got hr %#lx.\n", hr );
    hr = lock_bitmap( view, BitmapBufferAccessMode_Read, &first );
    ok( hr == S_OK, "view Read lock: got hr %#lx.\n", hr );
    hr = lock_bitmap( bitmap, BitmapBufferAccessMode_Read, &second );
    ok( hr == S_OK, "source Read lock: got hr %#lx.\n", hr );
    ok( first.data == second.data, "got data %p and %p.\n", first.data, second.data );
    ok( first.data[0] == 0x42, "got data %#x.\n", first.data[0] );
    unlock_bitmap( &second );
    hr = ISoftwareBitmap_LockBuffer( bitmap, BitmapBufferAccessMode_Write, &buffer );
    ok( hr == E_ACCESSDENIED, "source Write lock while the view is locked: got hr %#lx.\n", hr );
    unlock_bitmap( &first );
    hr = ISoftwareBitmap_GetReadOnlyView( view, &view2 );
    ok( hr == S_OK, "GetReadOnlyView: got hr %#lx.\n", hr );
    ok( view2 != view, "got the same object.\n" );
    ISoftwareBitmap_Release( view2 );
    hr = ISoftwareBitmap_put_DpiX( view, 50.0 );
    ok( hr == E_ACCESSDENIED, "view put_DpiX: got hr %#lx.\n", hr );

    /* Copy and CopyTo */
    hr = ISoftwareBitmapStatics_Copy( bitmap_statics, view, &copy );
    ok( hr == S_OK, "Copy: got hr %#lx.\n", hr );
    check_bitmap( copy, BitmapPixelFormat_Bgra8, BitmapAlphaMode_Premultiplied, 3, 2, FALSE );
    hr = lock_bitmap( copy, BitmapBufferAccessMode_Read, &first );
    ok( hr == S_OK, "lock: got hr %#lx.\n", hr );
    ok( first.data[0] == 0x42 && first.data[1] == 0x11 && first.data[23] == 0x11, "got data %02x %02x %02x.\n",
        first.data[0], first.data[1], first.data[23] );
    unlock_bitmap( &first );
    ISoftwareBitmap_Release( copy );

    copy = create_bitmap( BitmapPixelFormat_Bgra8, 3, 2, BitmapAlphaMode_Straight );
    hr = ISoftwareBitmap_CopyTo( bitmap, copy );
    ok( hr == E_INVALIDARG, "CopyTo another alpha mode: got hr %#lx.\n", hr );
    ISoftwareBitmap_Release( copy );
    copy = create_bitmap( BitmapPixelFormat_Bgra8, 4, 2, BitmapAlphaMode_Premultiplied );
    hr = ISoftwareBitmap_CopyTo( bitmap, copy );
    ok( hr == E_INVALIDARG, "CopyTo another size: got hr %#lx.\n", hr );
    ISoftwareBitmap_Release( copy );
    copy = create_bitmap( BitmapPixelFormat_Rgba8, 3, 2, BitmapAlphaMode_Premultiplied );
    hr = ISoftwareBitmap_CopyTo( bitmap, copy );
    ok( hr == MF_E_UNSUPPORTED_FORMAT_PAIR, "CopyTo another format: got hr %#lx.\n", hr );
    ISoftwareBitmap_Release( copy );
    hr = ISoftwareBitmap_CopyTo( bitmap, view );
    ok( hr == E_ACCESSDENIED, "CopyTo a read-only view: got hr %#lx.\n", hr );
    hr = ISoftwareBitmap_CopyTo( bitmap, NULL );
    ok( hr == E_POINTER, "CopyTo NULL: got hr %#lx.\n", hr );
    copy = create_bitmap( BitmapPixelFormat_Bgra8, 3, 2, BitmapAlphaMode_Premultiplied );
    hr = ISoftwareBitmap_CopyTo( bitmap, copy );
    ok( hr == S_OK, "CopyTo: got hr %#lx.\n", hr );
    hr = lock_bitmap( copy, BitmapBufferAccessMode_Read, &first );
    ok( hr == S_OK, "lock: got hr %#lx.\n", hr );
    ok( first.data[0] == 0x42 && first.data[1] == 0x11, "got data %02x %02x.\n", first.data[0], first.data[1] );
    unlock_bitmap( &first );
    ISoftwareBitmap_Release( copy );

    /* Close */
    close_object( bitmap );
    buffer = (IBitmapBuffer *)0xdeadbeef;
    hr = ISoftwareBitmap_LockBuffer( bitmap, BitmapBufferAccessMode_Read, &buffer );
    ok( hr == RO_E_CLOSED, "lock after Close: got hr %#lx.\n", hr );
    check_bitmap( bitmap, BitmapPixelFormat_Unknown, BitmapAlphaMode_Ignore, 0, 0, FALSE );
    hr = lock_bitmap( view, BitmapBufferAccessMode_Read, &first );
    ok( hr == S_OK, "view lock after the source's Close: got hr %#lx.\n", hr );
    ok( first.data[0] == 0x42, "got data %#x.\n", first.data[0] );
    unlock_bitmap( &first );
    close_object( bitmap );
    ISoftwareBitmap_Release( view );
    ISoftwareBitmap_Release( bitmap );
}

/* Windows' rounding (host probes over every value and alpha) */
static BYTE premultiply( BYTE value, BYTE alpha )
{
    return (value * alpha + 127) / 255;
}

static BYTE unpremultiply( BYTE value, BYTE alpha )
{
    if (!alpha) return value;
    return min( 255, (value * ((255u << 16) / alpha)) >> 16 );
}

/* a 256x256 grid: x walks the blue value, green and red follow it shifted, y is the alpha */
static void fill_grid( ISoftwareBitmap *bitmap )
{
    struct locked locked;
    unsigned int x, y;
    HRESULT hr;
    BYTE *p;

    hr = lock_bitmap( bitmap, BitmapBufferAccessMode_Write, &locked );
    ok( hr == S_OK, "lock: got hr %#lx.\n", hr );
    for (y = 0; y < 256; y++)
        for (x = 0; x < 256; x++)
        {
            p = locked.data + y * locked.plane.Stride + x * 4;
            p[0] = x;
            p[1] = x + 85;
            p[2] = x + 170;
            p[3] = y;
        }
    unlock_bitmap( &locked );
}

enum grid_check
{
    GRID_SAME,              /* bytes unchanged */
    GRID_PREMULTIPLY,       /* colour premultiplied, alpha kept */
    GRID_UNPREMULTIPLY,     /* colour unpremultiplied, alpha kept */
    GRID_OPAQUE,            /* colour unchanged, alpha 255 */
    GRID_REPREMULTIPLY,     /* colour unpremultiplied and premultiplied again, alpha kept */
};

#define check_grid( a, b, c, d, e ) _check_grid( __LINE__, a, b, c, d, e )
static void _check_grid( unsigned int line, ISoftwareBitmap *source, BitmapPixelFormat format,
                         BitmapAlphaMode alpha, BOOL with_alpha, enum grid_check check )
{
    BitmapAlphaMode source_alpha;
    unsigned int x, y, i, misses = 0;
    ISoftwareBitmap *result = NULL;
    struct locked locked;
    BYTE want[4];
    HRESULT hr;
    BYTE *p;

    ISoftwareBitmap_get_BitmapAlphaMode( source, &source_alpha );
    if (with_alpha) hr = ISoftwareBitmapStatics_ConvertWithAlpha( bitmap_statics, source, format, alpha, &result );
    else hr = ISoftwareBitmapStatics_Convert( bitmap_statics, source, format, &result );
    ok_(__FILE__, line)( hr == S_OK, "Convert: got hr %#lx.\n", hr );
    if (FAILED(hr)) return;
    _check_bitmap( line, result, format, alpha, 256, 256, FALSE );
    hr = lock_bitmap( result, BitmapBufferAccessMode_Read, &locked );
    ok_(__FILE__, line)( hr == S_OK, "lock: got hr %#lx.\n", hr );
    for (y = 0; y < 256; y++)
        for (x = 0; x < 256; x++)
        {
            want[0] = x;
            want[1] = x + 85;
            want[2] = x + 170;
            want[3] = y;
            for (i = 0; i < 3; i++)
            {
                if (check == GRID_PREMULTIPLY) want[i] = premultiply( want[i], y );
                if (check == GRID_UNPREMULTIPLY) want[i] = unpremultiply( want[i], y );
                if (check == GRID_REPREMULTIPLY) want[i] = premultiply( unpremultiply( want[i], y ), y );
            }
            if (check == GRID_OPAQUE) want[3] = 255;
            if (format == BitmapPixelFormat_Rgba8)
            {
                BYTE b = want[0];
                want[0] = want[2];
                want[2] = b;
            }
            p = locked.data + y * locked.plane.Stride + x * 4;
            if (!memcmp( p, want, 4 )) continue;
            if (!misses++)
                ok_(__FILE__, line)( 0, "first miss at x %u alpha %u: got %02x %02x %02x %02x, want %02x %02x %02x "
                                     "%02x.\n", x, y, p[0], p[1], p[2], p[3], want[0], want[1], want[2], want[3] );
        }
    ok_(__FILE__, line)( !misses, "%u of 65536 pixels differ.\n", misses );
    unlock_bitmap( &locked );
    ISoftwareBitmap_Release( result );
}

static void test_convert_alpha(void)
{
    ISoftwareBitmap *straight, *premultiplied, *ignore;

    straight = create_bitmap( BitmapPixelFormat_Bgra8, 256, 256, BitmapAlphaMode_Straight );
    fill_grid( straight );
    premultiplied = create_bitmap( BitmapPixelFormat_Bgra8, 256, 256, BitmapAlphaMode_Premultiplied );
    fill_grid( premultiplied );
    ignore = create_bitmap( BitmapPixelFormat_Bgra8, 256, 256, BitmapAlphaMode_Ignore );
    fill_grid( ignore );

    check_grid( straight, BitmapPixelFormat_Bgra8, BitmapAlphaMode_Premultiplied, TRUE, GRID_PREMULTIPLY );
    check_grid( premultiplied, BitmapPixelFormat_Bgra8, BitmapAlphaMode_Straight, TRUE, GRID_UNPREMULTIPLY );
    check_grid( premultiplied, BitmapPixelFormat_Bgra8, BitmapAlphaMode_Ignore, TRUE, GRID_UNPREMULTIPLY );
    check_grid( straight, BitmapPixelFormat_Bgra8, BitmapAlphaMode_Ignore, TRUE, GRID_SAME );
    check_grid( ignore, BitmapPixelFormat_Bgra8, BitmapAlphaMode_Premultiplied, TRUE, GRID_OPAQUE );
    check_grid( ignore, BitmapPixelFormat_Bgra8, BitmapAlphaMode_Straight, TRUE, GRID_OPAQUE );
    /* without an alpha mode, the source's */
    check_grid( straight, BitmapPixelFormat_Bgra8, BitmapAlphaMode_Straight, FALSE, GRID_SAME );
    check_grid( premultiplied, BitmapPixelFormat_Rgba8, BitmapAlphaMode_Premultiplied, FALSE, GRID_REPREMULTIPLY );
    check_grid( straight, BitmapPixelFormat_Rgba8, BitmapAlphaMode_Premultiplied, TRUE, GRID_PREMULTIPLY );

    ISoftwareBitmap_Release( ignore );
    ISoftwareBitmap_Release( premultiplied );
    ISoftwareBitmap_Release( straight );
}

/* Windows' 8-bit gray: the Rec. 709 luminance of the sRGB-decoded colour, with measured steps back to 8 bits (the
 * same table as windowscodecs, which says how it was measured from Windows' output) */
static const double gray_thresholds[255] =
{
    1.41231e-04, 4.48915e-04, 7.44053e-04, 1.04342e-03,
    1.34177e-03, 1.63946e-03, 1.93821e-03, 2.23616e-03,
    2.53439e-03, 2.83245e-03, 3.13063e-03, 3.42869e-03,
    3.72685e-03, 4.32320e-03, 4.62139e-03, 4.91953e-03,
    5.51580e-03, 5.81384e-03, 6.41026e-03, 6.70836e-03,
    7.30473e-03, 7.90105e-03, 8.19923e-03, 8.79549e-03,
    9.39182e-03, 9.98807e-03, 1.05843e-02, 1.118067e-02,
    1.20752e-02, 1.26715e-02, 1.326775e-02, 1.41622e-02,
    1.47585e-02, 1.565296e-02, 1.65474e-02, 1.71437e-02,
    1.80382e-02, 1.89326e-02, 1.982706e-02, 2.07215e-02,
    2.16160e-02, 2.28085e-02, 2.370304e-02, 2.45975e-02,
    2.57901e-02, 2.66846e-02, 2.787717e-02, 2.906977e-02,
    3.026236e-02, 3.11569e-02, 3.234943e-02, 3.38402e-02,
    3.50328e-02, 3.62254e-02, 3.7418004e-02, 3.890876e-02,
    4.010136e-02, 4.15921e-02, 4.308289e-02, 4.45736e-02,
    4.606436e-02, 4.75552e-02, 4.90459e-02, 5.05367e-02,
    5.20274e-02, 5.3518186e-02, 5.53071e-02, 5.70960e-02,
    5.85868e-02, 6.037566e-02, 6.216455e-02, 6.39534e-02,
    6.57424e-02, 6.753132e-02, 6.93202e-02, 7.140728e-02,
    7.31962e-02, 7.528325e-02, 7.707216e-02, 7.9159213e-02,
    8.124628e-02, 8.333333e-02, 8.54204e-02, 8.75075e-02,
    8.989264e-02, 9.197971e-02, 9.40668e-02, 9.64520e-02,
    9.88372e-02, 1.009242e-01, 1.033095e-01, 1.056947e-01,
    1.0837805e-01, 1.10763271e-01, 1.1314845e-01, 1.1583184e-01,
    1.1821705e-01, 1.209004e-01, 1.235838e-01, 1.25969e-01,
    1.2865237e-01, 1.316339e-01, 1.3431723e-01, 1.370006e-01,
    1.399821146e-01, 1.4266546e-01, 1.45647e-01, 1.486285e-01,
    1.5131185e-01, 1.5429337e-01, 1.57573e-01, 1.6055455e-01,
    1.6353606e-01, 1.668157e-01, 1.6979727e-01, 1.730769e-01,
    1.763566e-01, 1.7963625e-01, 1.829159e-01, 1.861956e-01,
    1.894753e-01, 1.93053e-01, 1.963327e-01, 1.999105e-01,
    2.031902e-01, 2.0676801e-01, 2.1034586e-01, 2.1392365e-01,
    2.177996e-01, 2.2137747e-01, 2.2495527e-01, 2.2883123e-01,
    2.327072e-01, 2.365832e-01, 2.40459e-01, 2.443351e-01,
    2.4821107e-01, 2.52087e-01, 2.562612e-01, 2.60137135e-01,
    2.6431128e-01, 2.6848538e-01, 2.7265945e-01, 2.7683363e-01,
    2.8100775e-01, 2.8518185e-01, 2.896541e-01, 2.938283e-01,
    2.983005e-01, 3.027728e-01, 3.0724503e-01, 3.1171733e-01,
    3.161896e-01, 3.20960e-01, 3.2543234e-01, 3.3020275e-01,
    3.34675e-01, 3.394454e-01, 3.4421587e-01, 3.4898626e-01,
    3.5405484e-01, 3.5882528e-01, 3.63894e-01, 3.686642e-01,
    3.737329e-01, 3.788014e-01, 3.83870e-01, 3.8893855e-01,
    3.943053e-01, 3.993739e-01, 4.047405e-01, 4.0980916e-01,
    4.15176e-01, 4.205426e-01, 4.259093e-01, 4.312761e-01,
    4.3694096e-01, 4.4230765e-01, 4.4797256e-01, 4.536374e-01,
    4.593023e-01, 4.64967e-01, 4.706321e-01, 4.7629693e-01,
    4.8225995e-01, 4.882229e-01, 4.938879e-01, 4.998509e-01,
    5.058139e-01, 5.117769e-01, 5.180381e-01, 5.2400114e-01,
    5.302624e-01, 5.362254e-01, 5.424866e-01, 5.487477e-01,
    5.55307e-01, 5.615683e-01, 5.678296e-01, 5.743888e-01,
    5.809481e-01, 5.872094e-01, 5.937685e-01, 6.00626e-01,
    6.071854e-01, 6.1374477e-01, 6.206022e-01, 6.274596e-01,
    6.3431725e-01, 6.411748e-01, 6.480321e-01, 6.548897e-01,
    6.61747e-01, 6.689028e-01, 6.760584e-01, 6.83214e-01,
    6.903697e-01, 6.975253e-01, 7.04681e-01, 7.121346e-01,
    7.192903e-01, 7.267442e-01, 7.34198e-01, 7.416517e-01,
    7.491054e-01, 7.568575e-01, 7.643113e-01, 7.720632e-01,
    7.798151e-01, 7.87269e-01, 7.95319e-01, 8.030709e-01,
    8.108229e-01, 8.18873e-01, 8.26625e-01, 8.34675e-01,
    8.42725e-01, 8.510732e-01, 8.59123e-01, 8.67174e-01,
    8.75522e-01, 8.83869e-01, 8.92218e-01, 9.00566e-01,
    9.08915e-01, 9.17263e-01, 9.25909e-01, 9.34259e-01,
    9.42905e-01, 9.51548e-01, 9.60200e-01, 9.69135e-01,
    9.77774e-01, 9.86731e-01, 9.95888e-01
};

static const BYTE gray_ties[][3] =
{
    {36, 160, 135}, {67, 200, 113}, {96, 56, 189}, {143, 159, 77}, {152, 175, 128},
    {156, 94, 151}, {183, 207, 44}, {208, 64, 114}, {234, 3, 230}, {235, 63, 132},
};

static double srgb_linear[256];

static BYTE expect_gray( BYTE r, BYTE g, BYTE b )
{
    double linear = srgb_linear[r] * 0.2126 + srgb_linear[g] * 0.7152 + srgb_linear[b] * 0.0722;
    unsigned int i, lo = 0, hi = ARRAY_SIZE(gray_thresholds);

    while (lo < hi)
    {
        unsigned int mid = (lo + hi) / 2;
        if (linear >= gray_thresholds[mid]) lo = mid + 1;
        else hi = mid;
    }
    for (i = 0; i < ARRAY_SIZE(gray_ties); i++)
        if (r == gray_ties[i][0] && g == gray_ties[i][1] && b == gray_ties[i][2]) return lo - 1;
    return lo;
}

static void test_convert_gray(void)
{
    static const struct
    {
        BYTE value, alpha, gray;
    }
    premultiplied_tests[] =
    {
        {100, 128, 199}, {100, 255, 100}, {0, 0, 0}, {64, 64, 255},
    };
    ISoftwareBitmap *source, *result, *gray;
    struct locked locked, out;
    unsigned int i, x, y, misses = 0;
    HRESULT hr;
    BYTE *p;

    for (i = 0; i < 256; i++)
    {
        double f = i / 255.0;
        srgb_linear[i] = f <= 0.04045 ? f / 12.92 : pow( (f + 0.055) / 1.055, 2.4 );
    }

    /* every colour: blue from x, green from x >> 8, red from y */
    source = create_bitmap( BitmapPixelFormat_Bgra8, 65536, 256, BitmapAlphaMode_Ignore );
    hr = lock_bitmap( source, BitmapBufferAccessMode_Write, &locked );
    ok( hr == S_OK, "lock: got hr %#lx.\n", hr );
    for (y = 0; y < 256; y++)
        for (x = 0; x < 65536; x++)
        {
            p = locked.data + y * locked.plane.Stride + x * 4;
            p[0] = x;
            p[1] = x >> 8;
            p[2] = y;
            p[3] = 0xff;
        }
    unlock_bitmap( &locked );
    hr = ISoftwareBitmapStatics_Convert( bitmap_statics, source, BitmapPixelFormat_Gray8, &gray );
    ok( hr == S_OK, "Convert: got hr %#lx.\n", hr );
    check_bitmap( gray, BitmapPixelFormat_Gray8, BitmapAlphaMode_Ignore, 65536, 256, FALSE );
    hr = lock_bitmap( gray, BitmapBufferAccessMode_Read, &out );
    ok( hr == S_OK, "lock: got hr %#lx.\n", hr );
    for (y = 0; y < 256; y++)
        for (x = 0; x < 65536; x++)
        {
            BYTE want = expect_gray( y, x >> 8, x & 0xff ), got = out.data[y * out.plane.Stride + x];
            if (got == want) continue;
            if (!misses++) ok( 0, "first miss at r %u g %u b %u: got %u, want %u.\n", y, x >> 8, x & 0xff, got, want );
        }
    ok( !misses, "%u of 16777216 colours differ.\n", misses );
    unlock_bitmap( &out );
    ISoftwareBitmap_Release( source );

    /* gray to Bgra8: the value in each channel, opaque */
    hr = ISoftwareBitmapStatics_Convert( bitmap_statics, gray, BitmapPixelFormat_Bgra8, &result );
    ok( hr == S_OK, "Convert: got hr %#lx.\n", hr );
    check_bitmap( result, BitmapPixelFormat_Bgra8, BitmapAlphaMode_Ignore, 65536, 256, FALSE );
    hr = lock_bitmap( gray, BitmapBufferAccessMode_Read, &out );
    ok( hr == S_OK, "lock: got hr %#lx.\n", hr );
    hr = lock_bitmap( result, BitmapBufferAccessMode_Read, &locked );
    ok( hr == S_OK, "lock: got hr %#lx.\n", hr );
    misses = 0;
    for (y = 0; y < 256; y++)
        for (x = 0; x < 65536; x++)
        {
            BYTE v = out.data[y * out.plane.Stride + x];
            p = locked.data + y * locked.plane.Stride + x * 4;
            if (p[0] != v || p[1] != v || p[2] != v || p[3] != 0xff) misses++;
        }
    ok( !misses, "%u pixels differ.\n", misses );
    unlock_bitmap( &locked );
    unlock_bitmap( &out );
    ISoftwareBitmap_Release( result );
    hr = ISoftwareBitmapStatics_ConvertWithAlpha( bitmap_statics, gray, BitmapPixelFormat_Bgra8,
                                                  BitmapAlphaMode_Straight, &result );
    ok( hr == S_OK, "ConvertWithAlpha: got hr %#lx.\n", hr );
    ISoftwareBitmap_Release( result );
    ISoftwareBitmap_Release( gray );

    /* gray of a premultiplied colour: unpremultiplied first */
    source = create_bitmap( BitmapPixelFormat_Bgra8, ARRAY_SIZE(premultiplied_tests), 1,
                            BitmapAlphaMode_Premultiplied );
    hr = ISoftwareBitmapStatics_ConvertWithAlpha( bitmap_statics, source, BitmapPixelFormat_Gray8,
                                                  BitmapAlphaMode_Premultiplied, &result );
    ok( hr == E_INVALIDARG, "ConvertWithAlpha Premultiplied: got hr %#lx.\n", hr );
    hr = ISoftwareBitmapStatics_ConvertWithAlpha( bitmap_statics, source, BitmapPixelFormat_Gray8,
                                                  BitmapAlphaMode_Straight, &result );
    ok( hr == E_INVALIDARG, "ConvertWithAlpha Straight: got hr %#lx.\n", hr );
    hr = lock_bitmap( source, BitmapBufferAccessMode_Write, &locked );
    ok( hr == S_OK, "lock: got hr %#lx.\n", hr );
    for (i = 0; i < ARRAY_SIZE(premultiplied_tests); i++)
    {
        memset( locked.data + i * 4, premultiplied_tests[i].value, 3 );
        locked.data[i * 4 + 3] = premultiplied_tests[i].alpha;
    }
    unlock_bitmap( &locked );
    hr = ISoftwareBitmapStatics_Convert( bitmap_statics, source, BitmapPixelFormat_Gray8, &result );
    ok( hr == S_OK, "Convert: got hr %#lx.\n", hr );
    hr = lock_bitmap( result, BitmapBufferAccessMode_Read, &locked );
    ok( hr == S_OK, "lock: got hr %#lx.\n", hr );
    for (i = 0; i < ARRAY_SIZE(premultiplied_tests); i++)
        ok( locked.data[i] == premultiplied_tests[i].gray, "%u: got %u.\n", i, locked.data[i] );
    unlock_bitmap( &locked );
    ISoftwareBitmap_Release( result );
    ISoftwareBitmap_Release( source );
}

static void test_convert_formats(void)
{
    static const struct
    {
        BitmapPixelFormat format;
        HRESULT hr;
        BitmapAlphaMode alpha;
        BOOL todo;
    }
    tests[] =
    {
        {BitmapPixelFormat_Gray16, S_OK, BitmapAlphaMode_Ignore, TRUE},
        {BitmapPixelFormat_Rgba16, S_OK, BitmapAlphaMode_Premultiplied},
        {BitmapPixelFormat_Nv12, S_OK, BitmapAlphaMode_Ignore, TRUE},
        {BitmapPixelFormat_Yuy2, S_OK, BitmapAlphaMode_Ignore, TRUE},
        {BitmapPixelFormat_P010, MF_E_INVALIDMEDIATYPE},
        {BitmapPixelFormat_Unknown, E_INVALIDARG},
        {13, E_INVALIDARG},
    };
    ISoftwareBitmap *source, *result;
    BitmapAlphaMode alpha;
    unsigned int i;
    HRESULT hr;

    source = create_bitmap( BitmapPixelFormat_Bgra8, 4, 2, BitmapAlphaMode_Premultiplied );
    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        result = NULL;
        hr = ISoftwareBitmapStatics_Convert( bitmap_statics, source, tests[i].format, &result );
        todo_wine_if( tests[i].todo )
        ok( hr == tests[i].hr, "%d: got hr %#lx.\n", tests[i].format, hr );
        if (!result) continue;
        ISoftwareBitmap_get_BitmapAlphaMode( result, &alpha );
        ok( alpha == tests[i].alpha, "%d: got alpha %d.\n", tests[i].format, alpha );
        ISoftwareBitmap_Release( result );
    }
    hr = ISoftwareBitmapStatics_Convert( bitmap_statics, NULL, BitmapPixelFormat_Bgra8, &result );
    ok( hr == E_POINTER, "Convert NULL: got hr %#lx.\n", hr );
    ISoftwareBitmap_Release( source );
}

static void test_native(void)
{
    static const struct
    {
        const GUID *wic;
        HRESULT hr;
        BitmapPixelFormat format;
        BitmapAlphaMode alpha;
    }
    tests[] =
    {
        {&GUID_WICPixelFormat32bppPBGRA, S_OK, BitmapPixelFormat_Bgra8, BitmapAlphaMode_Premultiplied},
        {&GUID_WICPixelFormat32bppBGRA, S_OK, BitmapPixelFormat_Bgra8, BitmapAlphaMode_Straight},
        {&GUID_WICPixelFormat32bppBGR, S_OK, BitmapPixelFormat_Bgra8, BitmapAlphaMode_Ignore},
        {&GUID_WICPixelFormat32bppRGBA, S_OK, BitmapPixelFormat_Rgba8, BitmapAlphaMode_Straight},
        {&GUID_WICPixelFormat32bppPRGBA, S_OK, BitmapPixelFormat_Rgba8, BitmapAlphaMode_Premultiplied},
        {&GUID_WICPixelFormat8bppGray, S_OK, BitmapPixelFormat_Gray8, BitmapAlphaMode_Ignore},
        {&GUID_WICPixelFormat16bppGray, S_OK, BitmapPixelFormat_Gray16, BitmapAlphaMode_Ignore},
        {&GUID_WICPixelFormat64bppRGBA, S_OK, BitmapPixelFormat_Rgba16, BitmapAlphaMode_Straight},
        {&GUID_WICPixelFormat64bppPRGBA, S_OK, BitmapPixelFormat_Rgba16, BitmapAlphaMode_Premultiplied},
        {&GUID_WICPixelFormat24bppBGR, E_INVALIDARG},
    };
    ISoftwareBitmapNativeFactory *native_factory;
    ISoftwareBitmap *bitmap, *other;
    ISoftwareBitmapNative *native;
    IWICBitmap *wic_bitmap, *data;
    WICPixelFormatGUID format;
    IWICImagingFactory *wic;
    struct locked locked;
    IWICBitmapLock *lock;
    WICRect rect = {0, 0, 5, 3};
    UINT size, stride;
    IClosable *closable;
    BYTE *wic_data;
    double x, y;
    unsigned int i;
    HRESULT hr;
    void *mf;

    hr = CoCreateInstance( &CLSID_SoftwareBitmapNativeFactory, NULL, CLSCTX_INPROC_SERVER,
                           &IID_ISoftwareBitmapNativeFactory, (void **)&native_factory );
    ok( hr == S_OK, "CoCreateInstance: got hr %#lx.\n", hr );
    if (FAILED(hr)) return;
    check_interface( native_factory, &IID_IInspectable, TRUE );
    check_interface( native_factory, &IID_IAgileObject, TRUE );
    check_interface( native_factory, &IID_IActivationFactory, TRUE );
    check_interface( native_factory, &IID_IClassFactory, FALSE );

    hr = CoCreateInstance( &CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory,
                           (void **)&wic );
    ok( hr == S_OK, "WIC: got hr %#lx.\n", hr );

    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        winetest_push_context( "%s", wine_dbgstr_guid( tests[i].wic ) );
        hr = IWICImagingFactory_CreateBitmap( wic, 5, 3, tests[i].wic, WICBitmapCacheOnLoad, &wic_bitmap );
        ok( hr == S_OK, "CreateBitmap: got hr %#lx.\n", hr );
        bitmap = NULL;
        hr = ISoftwareBitmapNativeFactory_CreateFromWICBitmap( native_factory, wic_bitmap, FALSE, &IID_ISoftwareBitmap,
                                                               (void **)&bitmap );
        ok( hr == tests[i].hr, "CreateFromWICBitmap: got hr %#lx.\n", hr );
        if (bitmap)
        {
            check_bitmap( bitmap, tests[i].format, tests[i].alpha, 5, 3, FALSE );
            ISoftwareBitmap_Release( bitmap );
        }
        IWICBitmap_Release( wic_bitmap );
        winetest_pop_context();
    }

    /* the WIC bitmap is wrapped, not copied */
    IWICImagingFactory_CreateBitmap( wic, 5, 3, &GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &wic_bitmap );
    IWICBitmap_GetResolution( wic_bitmap, &x, &y );
    ok( x == 0.0 && y == 0.0, "got WIC resolution %f %f.\n", x, y );
    IWICBitmap_SetResolution( wic_bitmap, 144.0, 72.0 );
    hr = ISoftwareBitmapNativeFactory_CreateFromWICBitmap( native_factory, wic_bitmap, FALSE, &IID_ISoftwareBitmap,
                                                           (void **)&bitmap );
    ok( hr == S_OK, "CreateFromWICBitmap: got hr %#lx.\n", hr );
    check_dpi( bitmap, 144.0, 72.0 );
    hr = ISoftwareBitmap_put_DpiX( bitmap, 200.0 );
    ok( hr == S_OK, "put_DpiX: got hr %#lx.\n", hr );
    IWICBitmap_GetResolution( wic_bitmap, &x, &y );
    ok( x == 200.0 && y == 72.0, "got WIC resolution %f %f.\n", x, y );
    hr = ISoftwareBitmapStatics_Copy( bitmap_statics, bitmap, &other );
    ok( hr == S_OK, "Copy: got hr %#lx.\n", hr );
    check_dpi( other, 96.0, 96.0 );
    ISoftwareBitmap_Release( other );
    hr = ISoftwareBitmapStatics_ConvertWithAlpha( bitmap_statics, bitmap, BitmapPixelFormat_Bgra8,
                                                  BitmapAlphaMode_Straight, &other );
    ok( hr == S_OK, "ConvertWithAlpha: got hr %#lx.\n", hr );
    check_dpi( other, 200.0, 72.0 );
    ISoftwareBitmap_Release( other );
    hr = ISoftwareBitmap_GetReadOnlyView( bitmap, &other );
    ok( hr == S_OK, "GetReadOnlyView: got hr %#lx.\n", hr );
    check_dpi( other, 200.0, 72.0 );
    ISoftwareBitmap_Release( other );

    hr = IWICBitmap_Lock( wic_bitmap, &rect, WICBitmapLockWrite, &lock );
    ok( hr == S_OK, "WIC Lock: got hr %#lx.\n", hr );
    IWICBitmapLock_GetDataPointer( lock, &size, &wic_data );
    IWICBitmapLock_GetStride( lock, &stride );
    wic_data[0] = 0x5a;
    IWICBitmapLock_Release( lock );
    hr = lock_bitmap( bitmap, BitmapBufferAccessMode_Read, &locked );
    ok( hr == S_OK, "lock: got hr %#lx.\n", hr );
    ok( locked.data == wic_data, "got data %p, WIC data %p.\n", locked.data, wic_data );
    ok( locked.data[0] == 0x5a, "got data %#x.\n", locked.data[0] );
    ok( locked.plane.Stride == stride && locked.capacity == size, "got stride %d capacity %u, WIC %u %u.\n",
        locked.plane.Stride, locked.capacity, stride, size );
    hr = IWICBitmap_Lock( wic_bitmap, &rect, WICBitmapLockWrite, &lock );
    ok( hr == WINCODEC_ERR_ALREADYLOCKED, "WIC write lock while read locked: got hr %#lx.\n", hr );
    if (SUCCEEDED(hr)) IWICBitmapLock_Release( lock );
    unlock_bitmap( &locked );

    hr = ISoftwareBitmap_QueryInterface( bitmap, &IID_ISoftwareBitmapNative, (void **)&native );
    ok( hr == S_OK, "QueryInterface ISoftwareBitmapNative: got hr %#lx.\n", hr );
    hr = ISoftwareBitmapNative_GetData( native, &IID_IWICBitmap, (void **)&data );
    ok( hr == S_OK && data == wic_bitmap, "GetData IWICBitmap: got hr %#lx, %p.\n", hr, data );
    if (SUCCEEDED(hr)) IWICBitmap_Release( data );
    mf = (void *)0xdeadbeef;
    hr = ISoftwareBitmapNative_GetData( native, &IID_IMF2DBuffer2, &mf );
    ok( hr == E_NOINTERFACE, "GetData IMF2DBuffer2: got hr %#lx.\n", hr );
    ISoftwareBitmapNative_Release( native );
    ISoftwareBitmap_Release( bitmap );

    hr = ISoftwareBitmapNativeFactory_CreateFromWICBitmap( native_factory, wic_bitmap, TRUE, &IID_ISoftwareBitmap,
                                                           (void **)&bitmap );
    ok( hr == S_OK, "CreateFromWICBitmap: got hr %#lx.\n", hr );
    check_bitmap( bitmap, BitmapPixelFormat_Bgra8, BitmapAlphaMode_Premultiplied, 5, 3, TRUE );
    hr = ISoftwareBitmap_LockBuffer( bitmap, BitmapBufferAccessMode_Write, &locked.buffer );
    ok( hr == E_ACCESSDENIED, "Write lock: got hr %#lx.\n", hr );
    ISoftwareBitmap_Release( bitmap );
    hr = ISoftwareBitmapNativeFactory_CreateFromWICBitmap( native_factory, wic_bitmap, FALSE, &IID_IClosable,
                                                           (void **)&closable );
    ok( hr == S_OK, "CreateFromWICBitmap IClosable: got hr %#lx.\n", hr );
    IClosable_Release( closable );
    hr = ISoftwareBitmapNativeFactory_CreateFromWICBitmap( native_factory, NULL, FALSE, &IID_ISoftwareBitmap,
                                                           (void **)&bitmap );
    ok( hr == E_POINTER, "CreateFromWICBitmap NULL: got hr %#lx.\n", hr );
    IWICBitmap_Release( wic_bitmap );

    /* bitmaps from Create are WIC bitmaps too */
    bitmap = create_bitmap( BitmapPixelFormat_Bgra8, 5, 3, BitmapAlphaMode_Premultiplied );
    ISoftwareBitmap_QueryInterface( bitmap, &IID_ISoftwareBitmapNative, (void **)&native );
    hr = ISoftwareBitmapNative_GetData( native, &IID_IWICBitmap, (void **)&data );
    ok( hr == S_OK, "GetData IWICBitmap: got hr %#lx.\n", hr );
    IWICBitmap_GetPixelFormat( data, &format );
    ok( IsEqualGUID( &format, &GUID_WICPixelFormat32bppPBGRA ), "got format %s.\n", wine_dbgstr_guid( &format ) );
    IWICBitmap_Release( data );
    ISoftwareBitmapNative_Release( native );
    ISoftwareBitmap_Release( bitmap );

    IWICImagingFactory_Release( wic );
    ISoftwareBitmapNativeFactory_Release( native_factory );
}

START_TEST(imaging)
{
    IActivationFactory *factory;
    IInspectable *instance;
    HSTRING name;
    HRESULT hr;

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( hr == S_OK, "RoInitialize: got hr %#lx.\n", hr );

    WindowsCreateString( RuntimeClass_Windows_Graphics_Imaging_SoftwareBitmap,
                         wcslen( RuntimeClass_Windows_Graphics_Imaging_SoftwareBitmap ), &name );
    hr = RoGetActivationFactory( name, &IID_IActivationFactory, (void **)&factory );
    WindowsDeleteString( name );
    ok( hr == S_OK, "RoGetActivationFactory: got hr %#lx.\n", hr );
    if (FAILED(hr)) return;
    check_interface( factory, &IID_IAgileObject, TRUE );
    hr = IActivationFactory_QueryInterface( factory, &IID_ISoftwareBitmapFactory, (void **)&bitmap_factory );
    ok( hr == S_OK, "ISoftwareBitmapFactory: got hr %#lx.\n", hr );
    hr = IActivationFactory_QueryInterface( factory, &IID_ISoftwareBitmapStatics, (void **)&bitmap_statics );
    ok( hr == S_OK, "ISoftwareBitmapStatics: got hr %#lx.\n", hr );
    hr = IActivationFactory_ActivateInstance( factory, &instance );
    ok( hr == E_NOTIMPL, "ActivateInstance: got hr %#lx.\n", hr );

    test_create();
    test_lock();
    test_convert_alpha();
    test_convert_gray();
    test_convert_formats();
    test_native();

    ISoftwareBitmapStatics_Release( bitmap_statics );
    ISoftwareBitmapFactory_Release( bitmap_factory );
    IActivationFactory_Release( factory );
    RoUninitialize();
}

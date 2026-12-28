/*
 * Copyright (C) 2025 Mohamad Al-Jaf
 * Copyright 2026 Conor McCarthy for CodeWeavers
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
#define COBJMACROS
#include "initguid.h"
#include <stdarg.h>

#include "windef.h"
#include "winbase.h"
#include "wingdi.h"
#include "winstring.h"

#include "roapi.h"

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#include "windows.foundation.h"
#define WIDL_using_Windows_Storage
#define WIDL_using_Windows_Storage_Streams
#define WIDL_using_Windows_Storage_Search
#define WIDL_using_Windows_Storage_FileProperties
#include "windows.storage.h"
#include "windows.storage.streams.h"
#include "windows.storage.fileproperties.h"
#define WIDL_using_Windows_Storage_AccessCache
#include "windows.storage.accesscache.h"
#define WIDL_using_Windows_Storage_Pickers
#include "windows.storage.pickers.h"
#include "robuffer.h"
#include "shlobj.h"
#include "knownfolders.h"
#include "appmodel.h"

#include "weakreference.h"
#include "wine/test.h"

#define check_interface( obj, iid, is_broken ) check_interface_( __LINE__, obj, iid, is_broken )
static void check_interface_( unsigned int line, void *obj, const IID *iid, BOOL is_broken )
{
    IUnknown *iface = obj;
    IUnknown *unk;
    HRESULT hr;

    hr = IUnknown_QueryInterface( iface, iid, (void **)&unk );
    ok_(__FILE__, line)( hr == S_OK || broken( is_broken && hr == E_NOINTERFACE ), "got hr %#lx.\n", hr );
    if (SUCCEEDED(hr))
        IUnknown_Release( unk );
}

/* Counted comparison of an HSTRING against a NUL-terminated expected value.
 * HSTRING buffers are not guaranteed to be NUL-terminated, so lstrcmpW must
 * not be used on them directly. */
static BOOL hstring_equals( HSTRING hstr, const WCHAR *expected )
{
    UINT32 len = WindowsGetStringLen( hstr );
    const WCHAR *buffer;
    UINT32 i;

    buffer = WindowsGetStringRawBuffer( hstr, NULL );
    if (lstrlenW( expected ) != len)
        return FALSE;
    for (i = 0; i < len; i++)
        if (buffer[i] != expected[i])
            return FALSE;
    return TRUE;
}

#define DEFINE_ASYNC_COMPLETED_HANDLER( name, iface_type, async_type )                              \
    struct name                                                                                     \
    {                                                                                               \
        iface_type iface_type##_iface;                                                              \
        LONG ref;                                                                                   \
        BOOL invoked;                                                                               \
        HANDLE event;                                                                               \
    };                                                                                              \
                                                                                                    \
    static HRESULT WINAPI name##_QueryInterface( iface_type *iface, REFIID iid, void **out )        \
    {                                                                                               \
        if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IAgileObject ) ||           \
            IsEqualGUID( iid, &IID_##iface_type ))                                                  \
        {                                                                                           \
            IUnknown_AddRef( iface );                                                               \
            *out = iface;                                                                           \
            return S_OK;                                                                            \
        }                                                                                           \
                                                                                                    \
        trace( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );            \
        *out = NULL;                                                                                \
        return E_NOINTERFACE;                                                                       \
    }                                                                                               \
                                                                                                    \
    static ULONG WINAPI name##_AddRef( iface_type *iface )                                          \
    {                                                                                               \
        struct name *impl = CONTAINING_RECORD( iface, struct name, iface_type##_iface );            \
        return InterlockedIncrement( &impl->ref );                                                  \
    }                                                                                               \
                                                                                                    \
    static ULONG WINAPI name##_Release( iface_type *iface )                                         \
    {                                                                                               \
        struct name *impl = CONTAINING_RECORD( iface, struct name, iface_type##_iface );            \
        ULONG ref = InterlockedDecrement( &impl->ref );                                             \
        if (!ref) free( impl );                                                                     \
        return ref;                                                                                 \
    }                                                                                               \
                                                                                                    \
    static HRESULT WINAPI name##_Invoke( iface_type *iface, async_type *async, AsyncStatus status ) \
    {                                                                                               \
        struct name *impl = CONTAINING_RECORD( iface, struct name, iface_type##_iface );            \
        ok( !impl->invoked, "invoked twice\n" );                                                    \
        impl->invoked = TRUE;                                                                       \
        if (impl->event) SetEvent( impl->event );                                                   \
        return S_OK;                                                                                \
    }                                                                                               \
                                                                                                    \
    static iface_type##Vtbl name##_vtbl =                                                           \
    {                                                                                               \
        name##_QueryInterface,                                                                      \
        name##_AddRef,                                                                              \
        name##_Release,                                                                             \
        name##_Invoke,                                                                              \
    };                                                                                              \
                                                                                                    \
    static iface_type *name##_create( HANDLE event )                                                \
    {                                                                                               \
        struct name *impl;                                                                          \
                                                                                                    \
        if (!(impl = calloc( 1, sizeof(*impl) ))) return NULL;                                      \
        impl->iface_type##_iface.lpVtbl = &name##_vtbl;                                             \
        impl->event = event;                                                                        \
        impl->ref = 1;                                                                              \
                                                                                                    \
        return &impl->iface_type##_iface;                                                           \
    }                                                                                               \
                                                                                                    \
    static DWORD await_##async_type( async_type *async, DWORD timeout )                             \
    {                                                                                               \
        iface_type *handler;                                                                        \
        HANDLE event;                                                                               \
        HRESULT hr;                                                                                 \
        DWORD ret;                                                                                  \
                                                                                                    \
        event = CreateEventW( NULL, FALSE, FALSE, NULL );                                           \
        ok( !!event, "CreateEventW failed, error %lu\n", GetLastError() );                          \
        handler = name##_create( event );                                                           \
        ok( !!handler, "Failed to create completion handler\n" );                                   \
        hr = async_type##_put_Completed( async, handler );                                          \
        ok( hr == S_OK, "put_Completed returned %#lx\n", hr );                                      \
        ret = WaitForSingleObject( event, timeout );                                                \
        ok( !ret, "WaitForSingleObject returned %#lx\n", ret );                                     \
        CloseHandle( event );                                                                       \
        iface_type##_Release( handler );                                                            \
                                                                                                    \
        return ret;                                                                                 \
    }

static HRESULT get_activation_factory( const WCHAR *name, IActivationFactory **factory )
{
    HSTRING str = NULL;
    HRESULT hr;

    hr = WindowsCreateString( name, wcslen( name ), &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = RoGetActivationFactory( str, &IID_IActivationFactory, (void **)factory );
    WindowsDeleteString( str );
    ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ), "got hr %#lx.\n", hr );

    if (hr == REGDB_E_CLASSNOTREG)
        win_skip( "%s runtimeclass not registered, skipping tests.\n", wine_dbgstr_w( name ) );
    else if (hr == CLASS_E_CLASSNOTAVAILABLE)
        skip( "%s runtimeclass not available, skipping tests.\n", wine_dbgstr_w( name ) );

    return hr;
}

static void test_RandomAccessStreamReference(void)
{
    static const WCHAR *random_access_stream_reference_statics_name = L"Windows.Storage.Streams.RandomAccessStreamReference";
    IRandomAccessStreamReferenceStatics *random_access_stream_reference_statics = (void *)0xdeadbeef;
    IRandomAccessStreamReference *random_access_stream_reference = (void *)0xdeadbeef;
    IActivationFactory *factory = (void *)0xdeadbeef;
    HSTRING str = NULL;
    HRESULT hr;
    LONG ref;

    hr = WindowsCreateString( random_access_stream_reference_statics_name, wcslen( random_access_stream_reference_statics_name ), &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = RoGetActivationFactory( str, &IID_IActivationFactory, (void **)&factory );
    WindowsDeleteString( str );
    ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ), "got hr %#lx.\n", hr );
    if (hr == REGDB_E_CLASSNOTREG)
    {
        win_skip( "%s runtimeclass not registered, skipping tests.\n", wine_dbgstr_w( random_access_stream_reference_statics_name ) );
        return;
    }

    check_interface( factory, &IID_IUnknown, FALSE );
    check_interface( factory, &IID_IInspectable, FALSE );
    check_interface( factory, &IID_IAgileObject, TRUE /* Supported after Windows 10 1607 */ );

    hr = IActivationFactory_QueryInterface( factory, &IID_IRandomAccessStreamReferenceStatics, (void **)&random_access_stream_reference_statics );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    hr = IRandomAccessStreamReferenceStatics_CreateFromStream( random_access_stream_reference_statics, NULL, &random_access_stream_reference );
    ok( hr == E_POINTER, "got hr %#lx.\n", hr );
    ok( random_access_stream_reference == NULL, "IRandomAccessStreamReferenceStatics_CreateFromStream returned %p.\n", random_access_stream_reference );

    ref = IRandomAccessStreamReferenceStatics_Release( random_access_stream_reference_statics );
    ok( ref == 1, "got ref %ld.\n", ref );
    ref = IActivationFactory_Release( factory );
    ok( ref == 0, "got ref %ld.\n", ref );
}

DEFINE_ASYNC_COMPLETED_HANDLER( async_uint32_uint32_completed_handler, \
        IAsyncOperationWithProgressCompletedHandler_UINT32_UINT32, IAsyncOperationWithProgress_UINT32_UINT32 )

DEFINE_ASYNC_COMPLETED_HANDLER( async_buffer_uint32_completed_handler, \
        IAsyncOperationWithProgressCompletedHandler_IBuffer_UINT32, IAsyncOperationWithProgress_IBuffer_UINT32 )

DEFINE_ASYNC_COMPLETED_HANDLER( async_storage_folder_completed_handler, \
        IAsyncOperationCompletedHandler_StorageFolder, IAsyncOperation_StorageFolder )

DEFINE_ASYNC_COMPLETED_HANDLER( async_storage_item_completed_handler, \
        IAsyncOperationCompletedHandler_IStorageItem, IAsyncOperation_IStorageItem )

DEFINE_ASYNC_COMPLETED_HANDLER( async_stream_completed_handler, \
        IAsyncOperationCompletedHandler_IRandomAccessStream, IAsyncOperation_IRandomAccessStream )

DEFINE_ASYNC_COMPLETED_HANDLER( async_access_status_completed_handler, \
        IAsyncOperationCompletedHandler_KnownFoldersAccessStatus, IAsyncOperation_KnownFoldersAccessStatus )

#define check_async_info( a, b, c ) check_async_info_( __LINE__, a, b, c )
static void check_async_info_( int line, void *async, AsyncStatus expect_status, HRESULT expect_hr )
{
    AsyncStatus async_status;
    IAsyncInfo *async_info;
    HRESULT hr, async_hr;
    UINT32 async_id;

    hr = IInspectable_QueryInterface( async, &IID_IAsyncInfo, (void **)&async_info );
    ok_(__FILE__, line)( hr == S_OK, "QueryInterface returned %#lx\n", hr );

    async_id = 0xdeadbeef;
    hr = IAsyncInfo_get_Id( async_info, &async_id );
    if (expect_status < 4) ok_(__FILE__, line)( hr == S_OK, "get_Id returned %#lx\n", hr );
    else ok_(__FILE__, line)( hr == E_ILLEGAL_METHOD_CALL, "get_Id returned %#lx\n", hr );
    ok_(__FILE__, line)( !!async_id, "got id %u\n", async_id );

    async_status = 0xdeadbeef;
    hr = IAsyncInfo_get_Status( async_info, &async_status );
    if (expect_status < 4) ok_(__FILE__, line)( hr == S_OK, "get_Status returned %#lx\n", hr );
    else ok_(__FILE__, line)( hr == E_ILLEGAL_METHOD_CALL, "get_Status returned %#lx\n", hr );
    ok_(__FILE__, line)( async_status == expect_status, "got status %u\n", async_status );

    async_hr = 0xdeadbeef;
    hr = IAsyncInfo_get_ErrorCode( async_info, &async_hr );
    if (expect_status < 4) ok_(__FILE__, line)( hr == S_OK, "get_ErrorCode returned %#lx\n", hr );
    else ok_(__FILE__, line)( hr == E_ILLEGAL_METHOD_CALL, "get_ErrorCode returned %#lx\n", hr );
    if (expect_status < 4) ok_(__FILE__, line)( async_hr == expect_hr, "got error %#lx\n", async_hr );
    else ok_(__FILE__, line)( async_hr == E_ILLEGAL_METHOD_CALL, "got error %#lx\n", async_hr );

    IAsyncInfo_Release( async_info );
}

#define output_stream_write( a, b, c ) output_stream_write_(__LINE__, a, b, c )
static void output_stream_write_( unsigned int line, IOutputStream *output_stream, IBuffer *buffer, UINT32 count )
{
    IAsyncOperationWithProgress_UINT32_UINT32 *operation;
    UINT32 written;
    HRESULT hr;
    UINT res;

    hr = IBuffer_put_Length( buffer, count );
    ok_(__FILE__, line)( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IOutputStream_WriteAsync( output_stream, buffer, &operation );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    res = await_IAsyncOperationWithProgress_UINT32_UINT32( operation, 1000 );
    ok( res == 0, "await_IAsyncOperationWithProgress_UINT32_UINT32 returned %#x\n", res );
    check_async_info( operation, Completed, S_OK );
    hr = IAsyncOperationWithProgress_UINT32_UINT32_GetResults( operation, &written );
    ok_(__FILE__, line)( hr == S_OK, "got hr %#lx.\n", hr );
    ok_(__FILE__, line)( written == count, "wrote %u bytes.\n", written );
    IAsyncOperationWithProgress_UINT32_UINT32_Release( operation );
}

#define input_stream_read( a, b, c, d, e, f ) input_stream_read_(__LINE__, a, b, c, d, e, f )
static void input_stream_read_( unsigned int line, IInputStream *input_stream, IBuffer *buffer, UINT32 count,
        AsyncStatus expect_status, HRESULT expect_hr, IBuffer **res_buffer )
{
    IAsyncOperationWithProgress_IBuffer_UINT32 *operation;
    HRESULT hr;
    UINT res;

    hr = IInputStream_ReadAsync( input_stream, buffer, count, 0, &operation );
    ok_(__FILE__, line)( hr == S_OK, "got hr %#lx.\n", hr );
    res = await_IAsyncOperationWithProgress_IBuffer_UINT32( operation, 1000 );
    ok_(__FILE__, line)( res == 0, "await_IAsyncOperationWithProgress_IBuffer_UINT32 returned %#x\n", res );
    check_async_info( operation, expect_status, expect_hr );
    hr = IAsyncOperationWithProgress_IBuffer_UINT32_GetResults( operation, res_buffer );
    ok_(__FILE__, line)( hr == expect_hr, "got hr %#lx.\n", hr );
    IAsyncOperationWithProgress_IBuffer_UINT32_Release( operation );
}

static BYTE *buffer_get_data( IBuffer *buffer )
{
    IBufferByteAccess *access;
    BYTE *data = NULL;
    HRESULT hr;

    hr = IBuffer_QueryInterface( buffer, &IID_IBufferByteAccess, (void **)&access );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IBufferByteAccess_Buffer( access, &data );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IBufferByteAccess_Release( access );

    return data;
}

static void test_InMemoryRandomAccessStream(void)
{
    static const WCHAR *in_memory_stream_statics_name = L"Windows.Storage.Streams.InMemoryRandomAccessStream";
    static const WCHAR *buffer_statics_name = L"Windows.Storage.Streams.Buffer";
    IRandomAccessStream *in_memory_stream = (void *)0xdeadbeef;
    IInspectable *in_memory_inspectable = (void *)0xdeadbeef;
    IAsyncOperationWithProgress_IBuffer_UINT32 *operation;
    IAsyncOperationWithProgress_UINT32_UINT32 *write_op;
    IActivationFactory *factory = (void *)0xdeadbeef;
    const UINT64 uint64_value = 0xdeadbeefcafef00d;
    IBuffer *buffer, *res_buffer = NULL;
    IBufferFactory *buffer_factory;
    IOutputStream *output_stream;
    IInputStream *input_stream;
    BYTE byte_value = 0xab;
    BOOLEAN value_bool = 0;
    IClosable *closable;
    UINT64 value64 = 0;
    BYTE *data = NULL;
    UINT32 value = 0;
    HRESULT hr;
    LONG ref;

    if (FAILED(hr = get_activation_factory( in_memory_stream_statics_name, &factory )))
        return;

    check_interface( factory, &IID_IUnknown, FALSE );
    check_interface( factory, &IID_IInspectable, FALSE );
    check_interface( factory, &IID_IAgileObject, TRUE /* Supported after Windows 10 1607 */ );

    hr = IActivationFactory_ActivateInstance( factory, &in_memory_inspectable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ref = IActivationFactory_Release( factory );
    flaky ok( ref == 1, "got ref %ld.\n", ref );
    hr = IInspectable_QueryInterface( in_memory_inspectable, &IID_IRandomAccessStream, (void **)&in_memory_stream );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IInspectable_Release( in_memory_inspectable );

    check_interface( in_memory_stream, &IID_IClosable, FALSE );

    hr = IRandomAccessStream_QueryInterface( in_memory_stream, &IID_IInputStream, (void **)&input_stream );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_interface( input_stream, &IID_IUnknown, FALSE );
    check_interface( input_stream, &IID_IInspectable, FALSE );
    check_interface( input_stream, &IID_IRandomAccessStream, FALSE );
    check_interface( input_stream, &IID_IOutputStream, FALSE );
    check_interface( input_stream, &IID_IClosable, FALSE );

    hr = IRandomAccessStream_QueryInterface( in_memory_stream, &IID_IOutputStream, (void **)&output_stream );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_interface( output_stream, &IID_IUnknown, FALSE );
    check_interface( output_stream, &IID_IInspectable, FALSE );
    check_interface( output_stream, &IID_IRandomAccessStream, FALSE );
    check_interface( output_stream, &IID_IInputStream, FALSE );

    if (FAILED(hr = get_activation_factory( buffer_statics_name, &factory )))
        return;

    hr = IActivationFactory_QueryInterface( factory, &IID_IBufferFactory, (void **)&buffer_factory );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IBufferFactory_Create( buffer_factory, 17, &buffer );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IBufferFactory_Release( buffer_factory );

    IActivationFactory_Release( factory );

    data = buffer_get_data( buffer );

    hr = IRandomAccessStream_get_Size( in_memory_stream, &value64 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( value64 == 0, "got size %I64u.\n", value64 );
    hr = IRandomAccessStream_get_Position( in_memory_stream, &value64 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( value64 == 0, "got pos %I64u.\n", value64 );
    hr = IRandomAccessStream_Seek( in_memory_stream, 16 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IRandomAccessStream_get_Size( in_memory_stream, &value64 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( value64 == 0, "got size %I64u.\n", value64 );
    hr = IRandomAccessStream_get_Position( in_memory_stream, &value64 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( value64 == 16, "got pos %I64u.\n", value64 );

    /* Write 0 bytes at position 16 */
    output_stream_write( output_stream, buffer, 0 );
    hr = IRandomAccessStream_get_Size( in_memory_stream, &value64 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( value64 == 0, "got size %I64u.\n", value64 );
    /* Write 1 byte at position 16 */
    data[0] = byte_value;
    output_stream_write( output_stream, buffer, 1 );
    hr = IRandomAccessStream_get_Size( in_memory_stream, &value64 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( value64 == 17, "got size %I64u.\n", value64 );

    hr = IRandomAccessStream_Seek( in_memory_stream, 0 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IRandomAccessStream_get_Position( in_memory_stream, &value64 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( value64 == 0, "got pos %I64u.\n", value64 );
    memcpy( data, &uint64_value, 8 );
    output_stream_write( output_stream, buffer, 8 );
    hr = IRandomAccessStream_get_Size( in_memory_stream, &value64 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( value64 == 17, "got size %I64u.\n", value64 );
    hr = IRandomAccessStream_get_Position( in_memory_stream, &value64 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( value64 == 8, "got pos %I64u.\n", value64 );

    hr = IOutputStream_WriteAsync( output_stream, NULL, &write_op );
    ok( hr == E_POINTER, "got hr %#lx.\n", hr );
    /* Crashes on Windows if the op pointer is null
     * hr = IOutputStream_WriteAsync( output_stream, NULL, NULL ); */

    memset( data, 0xcd, 17 );

    hr = IRandomAccessStream_Seek( in_memory_stream, 0 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    res_buffer = NULL;
    input_stream_read( input_stream, buffer, 0, Completed, S_OK, &res_buffer );
    ok( res_buffer == buffer, "got different buffer.\n" );
    hr = IBuffer_get_Length( res_buffer, &value );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( value == 0, "got read %u.\n", value );
    IBuffer_Release( res_buffer );

    res_buffer = (void *)0xdeadbeef;
    input_stream_read( input_stream, buffer, 20, Error, E_INVALIDARG, &res_buffer );
    ok( !res_buffer, "got res_buffer %p.\n", res_buffer );

    res_buffer = NULL;
    input_stream_read( input_stream, buffer, 17, Completed, S_OK, &res_buffer );
    ok( res_buffer == buffer, "got different buffer.\n" );
    hr = IBuffer_get_Length( res_buffer, &value );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( value == 17, "got read %u.\n", value );
    hr = IRandomAccessStream_get_Position( in_memory_stream, &value64 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( value64 == 17, "got pos %I64u.\n", value64 );
    data = buffer_get_data( res_buffer );
    memcpy( &value64, data, sizeof(value64 ) );
    ok( value64 == uint64_value, "got value64 %#I64x.\n", value64 );
    ok ( data[16] == byte_value, "got byte value %#x.\n", data[16]);
    IBuffer_Release( res_buffer );

    hr = IRandomAccessStream_Seek( in_memory_stream, 18 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    res_buffer = NULL;
    input_stream_read( input_stream, buffer, 1, Completed, S_OK, &res_buffer );
    ok( res_buffer == buffer, "got different buffer.\n" );
    hr = IBuffer_get_Length( res_buffer, &value );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( value == 0, "got read %u.\n", value );
    IBuffer_Release( res_buffer );

    operation = (void *)0xdeadbeef;
    hr = IInputStream_ReadAsync( input_stream, NULL, 1, 0, &operation );
    ok( hr == E_POINTER, "got hr %#lx.\n", hr );
    ok( !operation, "got operation %p.\n", operation );
    /* Crashes on Windows if the op pointer is null
     * hr = IInputStream_ReadAsync( input_stream, NULL, 1, 0, NULL ); */

    value_bool = 0;
    hr = IRandomAccessStream_get_CanRead( in_memory_stream, &value_bool );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( value_bool == TRUE, "got bool %#x.\n", value_bool );
    value_bool = 0;
    hr = IRandomAccessStream_get_CanWrite( in_memory_stream, &value_bool );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( value_bool == TRUE, "got bool %#x.\n", value_bool );

    /* Test large put size and read. Native truncates put_Size() to 32-bit,
     * but only allows reading from positions less than 1 << 31
     * Both of these seem potentially subject to change, so are untested. */
    hr = IRandomAccessStream_put_Size( in_memory_stream, 0x100000 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IRandomAccessStream_get_Size( in_memory_stream, &value64 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( value64 == 0x100000, "got size %I64u.\n", value64 );
    hr = IRandomAccessStream_get_Position( in_memory_stream, &value64 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( value64 == 18, "got pos %I64u.\n", value64 );

    hr = IRandomAccessStream_Seek( in_memory_stream, 0xffff8 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    res_buffer = NULL;
    input_stream_read( input_stream, buffer, 8, Completed, S_OK, &res_buffer );
    ok( res_buffer == buffer, "got different buffer.\n" );
    hr = IBuffer_get_Length( res_buffer, &value );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( value == 8, "got read %u.\n", value );
    data = buffer_get_data( res_buffer );
    memcpy( &value64, data, sizeof(value64) );
    ok( value64 == 0, "got value64 %#I64x.\n", value64 );
    IBuffer_Release( res_buffer );

    hr = IOutputStream_QueryInterface( output_stream, &IID_IClosable, (void **)&closable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IClosable_Close( closable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IClosable_Release( closable );

    write_op = (void *)0xdeadbeef;
    hr = IOutputStream_WriteAsync( output_stream, buffer, &write_op );
    ok( hr == RO_E_CLOSED, "got hr %#lx.\n", hr );
    ok( !write_op, "got operation %p.\n", write_op );
    operation = (void *)0xdeadbeef;
    hr = IInputStream_ReadAsync( input_stream, buffer, 0, 0, &operation );
    ok( hr == RO_E_CLOSED, "got hr %#lx.\n", hr );
    ok( !operation, "got operation %p.\n", operation );

    hr = IRandomAccessStream_Seek( in_memory_stream, 0 );
    ok( hr == RO_E_CLOSED, "got hr %#lx.\n", hr );
    value64 = uint64_value;
    hr = IRandomAccessStream_get_Size( in_memory_stream, &value64 );
    ok( hr == RO_E_CLOSED, "got hr %#lx.\n", hr );
    ok( value64 == 0, "got size %I64u.\n", value64 );
    hr = IRandomAccessStream_put_Size( in_memory_stream, 1 );
    ok( hr == RO_E_CLOSED, "got hr %#lx.\n", hr );
    value64 = uint64_value;
    hr = IRandomAccessStream_get_Position( in_memory_stream, &value64 );
    ok( hr == RO_E_CLOSED, "got hr %#lx.\n", hr );
    ok( value64 == 0x100000, "got pos %I64u.\n", value64 );
    value_bool = 0;
    hr = IRandomAccessStream_get_CanRead( in_memory_stream, &value_bool );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( value_bool == TRUE, "got bool %#x.\n", value_bool );
    value_bool = 0;
    hr = IRandomAccessStream_get_CanWrite( in_memory_stream, &value_bool );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( value_bool == TRUE, "got bool %#x.\n", value_bool );

    IBuffer_Release( buffer );
    IOutputStream_Release( output_stream );
    IInputStream_Release( input_stream );

    ref = IRandomAccessStream_Release( in_memory_stream );
    ok( ref == 0, "got ref %ld.\n", ref );
}

/* Unmeasured on Windows: GetInputStreamAt and GetOutputStreamAt behavior on InMemoryRandomAccessStream. */
static void test_InMemoryRandomAccessStream_streams_at(void)
{
    static const WCHAR *in_memory_stream_name = L"Windows.Storage.Streams.InMemoryRandomAccessStream";
    static const WCHAR *buffer_name = L"Windows.Storage.Streams.Buffer";
    IRandomAccessStream *stream = NULL;
    IInputStream *in0 = NULL, *in3 = NULL, *in_at_end = NULL, *in_past_end = NULL;
    IOutputStream *out = NULL, *out_at = NULL, *out_past_end = NULL;
    IBuffer *buffer = NULL, *res_buffer = NULL;
    IBufferFactory *buffer_factory = NULL;
    IActivationFactory *factory = NULL;
    IInspectable *inspectable = NULL;
    IClosable *closable = NULL;
    UINT64 value64 = 0;
    UINT32 value = 0;
    BYTE *data;
    HRESULT hr;

    if (FAILED(get_activation_factory( in_memory_stream_name, &factory )))
        return;
    hr = IActivationFactory_ActivateInstance( factory, &inspectable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IActivationFactory_Release( factory );
    hr = IInspectable_QueryInterface( inspectable, &IID_IRandomAccessStream, (void **)&stream );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IInspectable_Release( inspectable );

    if (FAILED(get_activation_factory( buffer_name, &factory )))
    {
        IRandomAccessStream_Release( stream );
        return;
    }
    hr = IActivationFactory_QueryInterface( factory, &IID_IBufferFactory, (void **)&buffer_factory );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IActivationFactory_Release( factory );
    hr = IBufferFactory_Create( buffer_factory, 16, &buffer );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IBufferFactory_Release( buffer_factory );

    /* NULL out parameter (unmeasured on Windows). */
    hr = IRandomAccessStream_GetInputStreamAt( stream, 0, NULL );
    ok( hr == E_POINTER, "got hr %#lx.\n", hr );
    hr = IRandomAccessStream_GetOutputStreamAt( stream, 0, NULL );
    ok( hr == E_POINTER, "got hr %#lx.\n", hr );

    /* Write "abcdef" at offset 0. */
    hr = IRandomAccessStream_QueryInterface( stream, &IID_IOutputStream, (void **)&out );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    data = buffer_get_data( buffer );
    memcpy( data, "abcdef", 6 );
    output_stream_write( out, buffer, 6 );
    IOutputStream_Release( out );

    /* Parent is now at position 6. Creating input streams must not move parent. */
    hr = IRandomAccessStream_GetInputStreamAt( stream, 0, &in0 );
    ok( hr == S_OK && in0, "got hr %#lx, in0 %p.\n", hr, in0 );
    hr = IRandomAccessStream_GetInputStreamAt( stream, 3, &in3 );
    ok( hr == S_OK && in3, "got hr %#lx, in3 %p.\n", hr, in3 );
    ok( in0 != in3, "expected distinct stream objects.\n" );

    hr = IRandomAccessStream_get_Position( stream, &value64 );
    ok( hr == S_OK && value64 == 6, "got hr %#lx, pos %I64u.\n", hr, value64 );

    /* Reading at offset 3 yields "def" and leaves parent position at 6. */
    memset( data, 0, 16 );
    res_buffer = NULL;
    input_stream_read( in3, buffer, 5, Completed, S_OK, &res_buffer );
    hr = IBuffer_get_Length( res_buffer, &value );
    ok( hr == S_OK && value == 3, "got hr %#lx, len %u.\n", hr, value );
    ok( !memcmp( buffer_get_data( res_buffer ), "def", 3 ), "unexpected data.\n" );
    IBuffer_Release( res_buffer );

    hr = IRandomAccessStream_get_Position( stream, &value64 );
    ok( hr == S_OK && value64 == 6, "got hr %#lx, pos %I64u.\n", hr, value64 );

    /* Reading at and beyond the end returns an empty buffer (unmeasured on Windows). */
    hr = IRandomAccessStream_GetInputStreamAt( stream, 6, &in_at_end );
    ok( hr == S_OK && in_at_end, "got hr %#lx, in_at_end %p.\n", hr, in_at_end );
    res_buffer = NULL;
    input_stream_read( in_at_end, buffer, 4, Completed, S_OK, &res_buffer );
    hr = IBuffer_get_Length( res_buffer, &value );
    ok( hr == S_OK && value == 0, "got hr %#lx, len %u.\n", hr, value );
    IBuffer_Release( res_buffer );
    IInputStream_Release( in_at_end );

    hr = IRandomAccessStream_GetInputStreamAt( stream, 100, &in_past_end );
    ok( hr == S_OK && in_past_end, "got hr %#lx, in_past_end %p.\n", hr, in_past_end );
    res_buffer = NULL;
    input_stream_read( in_past_end, buffer, 4, Completed, S_OK, &res_buffer );
    hr = IBuffer_get_Length( res_buffer, &value );
    ok( hr == S_OK && value == 0, "got hr %#lx, len %u.\n", hr, value );
    IBuffer_Release( res_buffer );
    IInputStream_Release( in_past_end );

    /* Position beyond 32 bits must not wrap on 32-bit builds (unmeasured on Windows). */
    hr = IRandomAccessStream_GetInputStreamAt( stream, (UINT64)1 << 33, &in_past_end );
    ok( hr == S_OK && in_past_end, "got hr %#lx, in_past_end %p.\n", hr, in_past_end );
    res_buffer = NULL;
    input_stream_read( in_past_end, buffer, 4, Completed, S_OK, &res_buffer );
    hr = IBuffer_get_Length( res_buffer, &value );
    ok( hr == S_OK && value == 0, "got hr %#lx, len %u.\n", hr, value );
    IBuffer_Release( res_buffer );
    IInputStream_Release( in_past_end );

    /* GetOutputStreamAt shares data and keeps its own position (unmeasured on Windows). */
    hr = IRandomAccessStream_GetOutputStreamAt( stream, 2, &out_at );
    ok( hr == S_OK && out_at, "got hr %#lx, out_at %p.\n", hr, out_at );
    memcpy( data, "XY", 2 );
    output_stream_write( out_at, buffer, 2 );
    hr = IRandomAccessStream_get_Position( stream, &value64 );
    ok( hr == S_OK && value64 == 6, "got hr %#lx, pos %I64u.\n", hr, value64 );
    IOutputStream_Release( out_at );

    /* Writing beyond the end extends size and zero-fills the gap (unmeasured on Windows). */
    hr = IRandomAccessStream_GetOutputStreamAt( stream, 8, &out_past_end );
    ok( hr == S_OK && out_past_end, "got hr %#lx, out_past_end %p.\n", hr, out_past_end );
    memcpy( data, "Z", 1 );
    output_stream_write( out_past_end, buffer, 1 );
    hr = IRandomAccessStream_get_Size( stream, &value64 );
    ok( hr == S_OK && value64 == 9, "got hr %#lx, size %I64u.\n", hr, value64 );
    IOutputStream_Release( out_past_end );

    /* Keep in0 alive across closing and releasing the parent (unmeasured on Windows). */
    hr = IRandomAccessStream_QueryInterface( stream, &IID_IClosable, (void **)&closable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IClosable_Close( closable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IClosable_Release( closable );

    /* Closed parent rejects GetInputStreamAt and GetOutputStreamAt (unmeasured on Windows). */
    in_at_end = (void *)0xdeadbeef;
    hr = IRandomAccessStream_GetInputStreamAt( stream, 0, &in_at_end );
    ok( hr == RO_E_CLOSED && !in_at_end, "got hr %#lx, in_at_end %p.\n", hr, in_at_end );
    out_at = (void *)0xdeadbeef;
    hr = IRandomAccessStream_GetOutputStreamAt( stream, 0, &out_at );
    ok( hr == RO_E_CLOSED && !out_at, "got hr %#lx, out_at %p.\n", hr, out_at );

    IRandomAccessStream_Release( stream );

    /* in0 must still see "abXYef\0\0Z" after parent is closed and released. */
    memset( data, 0xaa, 16 );
    res_buffer = NULL;
    input_stream_read( in0, buffer, 16, Completed, S_OK, &res_buffer );
    hr = IBuffer_get_Length( res_buffer, &value );
    ok( hr == S_OK && value == 9, "got hr %#lx, len %u.\n", hr, value );
    ok( !memcmp( buffer_get_data( res_buffer ), "abXYef\0\0Z", 9 ), "unexpected shared data.\n" );
    IBuffer_Release( res_buffer );

    IInputStream_Release( in0 );
    IInputStream_Release( in3 );
    IBuffer_Release( buffer );
}

static void test_StorageFolder(void)
{
    static const WCHAR *storage_folder_name = L"Windows.Storage.StorageFolder";
    IStorageFolderStatics *statics = (void *)0xdeadbeef;
    IStorageFolder *folder = (void *)0xdeadbeef;
    IStorageItem *item = (void *)0xdeadbeef;
    IActivationFactory *factory = (void *)0xdeadbeef;
    IAsyncOperation_StorageFolder *operation;
    HSTRING path, name, res_path, class_name;
    WCHAR temp_path[MAX_PATH], dir_path[MAX_PATH + 64], file_path[MAX_PATH + 64], missing_path[MAX_PATH + 64];
    WCHAR *dir_name;
    HANDLE file_handle;
    FileAttributes attrs;
    DateTime date_created;
    boolean is_folder, is_file;
    HRESULT hr;
    LONG ref;
    DWORD res;
    unsigned int attempt;
    BOOL dir_created = FALSE;
    IID *iids;
    ULONG iid_count;

    hr = get_activation_factory( storage_folder_name, &factory );
    if (FAILED(hr))
        return;

    check_interface( factory, &IID_IUnknown, FALSE );
    check_interface( factory, &IID_IInspectable, FALSE );

    hr = IActivationFactory_QueryInterface( factory, &IID_IStorageFolderStatics, (void **)&statics );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    /* Native x86 and x64 return E_ILLEGAL_METHOD_CALL for this factory metadata. */
    class_name = (HSTRING)(ULONG_PTR)0xdeadbeef;
    hr = IStorageFolderStatics_GetRuntimeClassName( statics, &class_name );
    ok( hr == E_ILLEGAL_METHOD_CALL, "got hr %#lx.\n", hr );
    ok( !class_name, "got class_name %p.\n", class_name );
    if (class_name != (HSTRING)(ULONG_PTR)0xdeadbeef) WindowsDeleteString( class_name );

    /* Defensive Wine-only checks; native NULL-pointer behavior is unmeasured. */
    if (winetest_platform_is_wine)
    {
        hr = IActivationFactory_QueryInterface( factory, &IID_IStorageFolderStatics, NULL );
        ok( hr == E_POINTER, "got hr %#lx.\n", hr );
        hr = IStorageFolderStatics_QueryInterface( statics, &IID_IStorageFolderStatics, NULL );
        ok( hr == E_POINTER, "got hr %#lx.\n", hr );
        hr = IActivationFactory_ActivateInstance( factory, NULL );
        ok( hr == E_POINTER, "got hr %#lx.\n", hr );
        hr = IStorageFolderStatics_GetRuntimeClassName( statics, NULL );
        ok( hr == E_POINTER, "got hr %#lx.\n", hr );
        hr = IStorageFolderStatics_GetTrustLevel( statics, NULL );
        ok( hr == E_POINTER, "got hr %#lx.\n", hr );
        hr = IStorageFolderStatics_GetIids( statics, NULL, &iids );
        ok( hr == E_POINTER, "got hr %#lx.\n", hr );
        hr = IStorageFolderStatics_GetIids( statics, &iid_count, NULL );
        ok( hr == E_POINTER, "got hr %#lx.\n", hr );
        hr = IStorageFolderStatics_GetFolderFromPathAsync( statics, NULL, NULL );
        ok( hr == E_POINTER, "got hr %#lx.\n", hr );
    }

    /* A nonzero unique value produces a name without creating a file.
     * CreateDirectoryW establishes ownership exclusively; retry collisions. */
    if (GetTempPathW( MAX_PATH, temp_path ))
        for (attempt = 0; attempt < 64; ++attempt)
        {
            UINT unique = ((GetCurrentProcessId() + GetTickCount() + attempt) % 65535) + 1;
            if (!GetTempFileNameW( temp_path, L"wsf", unique, dir_path )) break;
            if (CreateDirectoryW( dir_path, NULL )) { dir_created = TRUE; break; }
            if (GetLastError() != ERROR_ALREADY_EXISTS) break;
        }
    if (!dir_created)
    {
        win_skip( "failed to create unique temp directory, error %lu.\n", GetLastError() );
        IStorageFolderStatics_Release( statics );
        IActivationFactory_Release( factory );
        return;
    }
    /* The item name is the last component of the unique directory path. */
    dir_name = wcsrchr( dir_path, L'\\' );
    dir_name = dir_name ? dir_name + 1 : dir_path;
    lstrcpynW( file_path, dir_path, MAX_PATH + 64 );
    lstrcatW( file_path, L"\\file" );
    file_handle = CreateFileW( file_path, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL );
    if (file_handle == INVALID_HANDLE_VALUE)
    {
        win_skip( "failed to create temp file, error %lu.\n", GetLastError() );
        RemoveDirectoryW( dir_path );
        IStorageFolderStatics_Release( statics );
        IActivationFactory_Release( factory );
        return;
    }
    CloseHandle( file_handle );
    lstrcpynW( missing_path, dir_path, MAX_PATH + 64 );
    lstrcatW( missing_path, L"\\does_not_exist" );

    /* Success case: a real directory. */
    hr = WindowsCreateString( dir_path, lstrlenW( dir_path ), &path );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    operation = (void *)0xdeadbeef;
    hr = IStorageFolderStatics_GetFolderFromPathAsync( statics, path, &operation );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !!operation, "got operation %p.\n", operation );
    WindowsDeleteString( path );

    check_interface( operation, &IID_IUnknown, FALSE );
    check_interface( operation, &IID_IInspectable, FALSE );
    check_interface( operation, &IID_IAsyncInfo, FALSE );

    if (winetest_platform_is_wine)
    {
        hr = IAsyncOperation_StorageFolder_GetResults( operation, NULL );
        ok( hr == E_POINTER, "got hr %#lx.\n", hr );
    }

    res = await_IAsyncOperation_StorageFolder( operation, 1000 );
    ok( res == 0, "await_IAsyncOperation_StorageFolder returned %#x\n", res );
    check_async_info( operation, Completed, S_OK );

    hr = IAsyncOperation_StorageFolder_GetResults( operation, &folder );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !!folder, "got folder %p.\n", folder );

    check_interface( folder, &IID_IUnknown, FALSE );
    check_interface( folder, &IID_IInspectable, FALSE );
    check_interface( folder, &IID_IStorageFolder, FALSE );
    check_interface( folder, &IID_IStorageItem, FALSE );

    hr = IStorageFolder_QueryInterface( folder, &IID_IStorageItem, (void **)&item );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    name = NULL;
    hr = IStorageItem_get_Name( item, &name );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !!name, "got name %p.\n", name );
    {
        const WCHAR *name_buf;
        UINT32 name_len = WindowsGetStringLen( name );
        name_buf = WindowsGetStringRawBuffer( name, NULL );
        ok( hstring_equals( name, dir_name ), "got name %s.\n", wine_dbgstr_wn( name_buf, name_len ) );
    }
    WindowsDeleteString( name );

    res_path = NULL;
    hr = IStorageItem_get_Path( item, &res_path );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !!res_path, "got path %p.\n", res_path );
    {
        const WCHAR *path_buf;
        UINT32 path_len = WindowsGetStringLen( res_path );
        path_buf = WindowsGetStringRawBuffer( res_path, NULL );
        ok( hstring_equals( res_path, dir_path ), "got path %s.\n", wine_dbgstr_wn( path_buf, path_len ) );
    }
    WindowsDeleteString( res_path );

    attrs = 0;
    hr = IStorageItem_get_Attributes( item, &attrs );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( (attrs & FileAttributes_Directory) == FileAttributes_Directory, "got attrs %#x.\n", attrs );

    date_created.UniversalTime = 0;
    hr = IStorageItem_get_DateCreated( item, &date_created );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( date_created.UniversalTime > 0, "got date created %I64d.\n", date_created.UniversalTime );

    is_folder = FALSE;
    hr = IStorageItem_IsOfType( item, StorageItemTypes_Folder, &is_folder );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( is_folder == TRUE, "got is_folder %d.\n", is_folder );
    is_file = TRUE;
    hr = IStorageItem_IsOfType( item, StorageItemTypes_File, &is_file );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( is_file == FALSE, "got is_file %d.\n", is_file );

    /* Defensive Wine-only checks; native NULL-pointer behavior is unmeasured. */
    if (winetest_platform_is_wine)
    {
        hr = IStorageFolder_QueryInterface( folder, &IID_IStorageFolder, NULL );
        ok( hr == E_POINTER, "got hr %#lx.\n", hr );
        hr = IStorageFolder_GetIids( folder, NULL, &iids );
        ok( hr == E_POINTER, "got hr %#lx.\n", hr );
        hr = IStorageFolder_GetIids( folder, &iid_count, NULL );
        ok( hr == E_POINTER, "got hr %#lx.\n", hr );
        hr = IStorageFolder_GetRuntimeClassName( folder, NULL );
        ok( hr == E_POINTER, "got hr %#lx.\n", hr );
        hr = IStorageFolder_GetTrustLevel( folder, NULL );
        ok( hr == E_POINTER, "got hr %#lx.\n", hr );
        hr = IStorageItem_get_Name( item, NULL );
        ok( hr == E_POINTER, "got hr %#lx.\n", hr );
        hr = IStorageItem_get_Path( item, NULL );
        ok( hr == E_POINTER, "got hr %#lx.\n", hr );
        hr = IStorageItem_get_Attributes( item, NULL );
        ok( hr == E_POINTER, "got hr %#lx.\n", hr );
        hr = IStorageItem_get_DateCreated( item, NULL );
        ok( hr == E_POINTER, "got hr %#lx.\n", hr );
        hr = IStorageItem_IsOfType( item, StorageItemTypes_Folder, NULL );
        ok( hr == E_POINTER, "got hr %#lx.\n", hr );
        /* Unsupported mutation/enumeration stubs reject a NULL operation output. */
        hr = IStorageFolder_GetFileAsync( folder, NULL, NULL );
        ok( hr == E_POINTER, "got hr %#lx.\n", hr );
        hr = IStorageItem_DeleteAsyncOverloadDefaultOptions( item, NULL );
        ok( hr == E_POINTER, "got hr %#lx.\n", hr );
    }

    IStorageItem_Release( item );
    IStorageFolder_Release( folder );
    IAsyncOperation_StorageFolder_Release( operation );

    /* Success case: lowercase-drive absolute path (drive letters are case insensitive). */
    {
        WCHAR lower_dir_path[MAX_PATH + 64];
        lstrcpynW( lower_dir_path, dir_path, MAX_PATH + 64 );
        if (lower_dir_path[0] >= L'A' && lower_dir_path[0] <= L'Z')
            lower_dir_path[0] += (L'a' - L'A');
        hr = WindowsCreateString( lower_dir_path, lstrlenW( lower_dir_path ), &path );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        operation = (void *)0xdeadbeef;
        hr = IStorageFolderStatics_GetFolderFromPathAsync( statics, path, &operation );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ok( !!operation, "got operation %p.\n", operation );
        WindowsDeleteString( path );

        res = await_IAsyncOperation_StorageFolder( operation, 1000 );
        ok( res == 0, "await_IAsyncOperation_StorageFolder returned %#x\n", res );
        check_async_info( operation, Completed, S_OK );

        hr = IAsyncOperation_StorageFolder_GetResults( operation, &folder );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ok( !!folder, "got folder %p.\n", folder );

        hr = IStorageFolder_QueryInterface( folder, &IID_IStorageItem, (void **)&item );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        name = NULL;
        hr = IStorageItem_get_Name( item, &name );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        {
            const WCHAR *name_buf;
            UINT32 name_len = WindowsGetStringLen( name );
            name_buf = WindowsGetStringRawBuffer( name, NULL );
            ok( hstring_equals( name, dir_name ), "got name %s.\n", wine_dbgstr_wn( name_buf, name_len ) );
        }
        WindowsDeleteString( name );

        IStorageItem_Release( item );
        IStorageFolder_Release( folder );
        IAsyncOperation_StorageFolder_Release( operation );
    }

    /* Error case: missing path. */
    hr = WindowsCreateString( missing_path, lstrlenW( missing_path ), &path );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    operation = (void *)0xdeadbeef;
    hr = IStorageFolderStatics_GetFolderFromPathAsync( statics, path, &operation );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !!operation, "got operation %p.\n", operation );
    WindowsDeleteString( path );

    res = await_IAsyncOperation_StorageFolder( operation, 1000 );
    ok( res == 0, "await_IAsyncOperation_StorageFolder returned %#x\n", res );
    check_async_info( operation, Error, HRESULT_FROM_WIN32( ERROR_FILE_NOT_FOUND ) );
    folder = (void *)0xdeadbeef;
    hr = IAsyncOperation_StorageFolder_GetResults( operation, &folder );
    ok( hr == HRESULT_FROM_WIN32( ERROR_FILE_NOT_FOUND ), "got hr %#lx.\n", hr );
    ok( !folder, "got folder %p.\n", folder );
    IAsyncOperation_StorageFolder_Release( operation );

    /* Error case: path is a file, not a directory. */
    hr = WindowsCreateString( file_path, lstrlenW( file_path ), &path );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    operation = (void *)0xdeadbeef;
    hr = IStorageFolderStatics_GetFolderFromPathAsync( statics, path, &operation );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !!operation, "got operation %p.\n", operation );
    WindowsDeleteString( path );

    res = await_IAsyncOperation_StorageFolder( operation, 1000 );
    ok( res == 0, "await_IAsyncOperation_StorageFolder returned %#x\n", res );
    check_async_info( operation, Error, HRESULT_FROM_WIN32( ERROR_INVALID_PARAMETER ) );
    folder = (void *)0xdeadbeef;
    hr = IAsyncOperation_StorageFolder_GetResults( operation, &folder );
    ok( hr == HRESULT_FROM_WIN32( ERROR_INVALID_PARAMETER ), "got hr %#lx.\n", hr );
    ok( !folder, "got folder %p.\n", folder );
    IAsyncOperation_StorageFolder_Release( operation );

    /* Error case: empty path. */
    hr = WindowsCreateString( L"", 0, &path );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    operation = (void *)0xdeadbeef;
    hr = IStorageFolderStatics_GetFolderFromPathAsync( statics, path, &operation );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !!operation, "got operation %p.\n", operation );
    WindowsDeleteString( path );

    res = await_IAsyncOperation_StorageFolder( operation, 1000 );
    ok( res == 0, "await_IAsyncOperation_StorageFolder returned %#x\n", res );
    check_async_info( operation, Error, HRESULT_FROM_WIN32( ERROR_INVALID_PARAMETER ) );
    folder = (void *)0xdeadbeef;
    hr = IAsyncOperation_StorageFolder_GetResults( operation, &folder );
    ok( hr == HRESULT_FROM_WIN32( ERROR_INVALID_PARAMETER ), "got hr %#lx.\n", hr );
    ok( !folder, "got folder %p.\n", folder );
    IAsyncOperation_StorageFolder_Release( operation );

    /* These path edge cases are not yet measured on Windows. */
    if (winetest_platform_is_wine)
    {
        /* Error case: embedded NUL code unit in the counted path. */
        {
            /* Counted length 7: C : \ 0 b a r (a true embedded NUL at index 3). */
            WCHAR embedded_nul_src[] = { L'C', L':', L'\\', 0, L'b', L'a', L'r', 0 };
            hr = WindowsCreateString( embedded_nul_src, 7, &path );
            ok( hr == S_OK, "got hr %#lx.\n", hr );
            operation = (void *)0xdeadbeef;
            hr = IStorageFolderStatics_GetFolderFromPathAsync( statics, path, &operation );
            ok( hr == S_OK, "got hr %#lx.\n", hr );
            ok( !!operation, "got operation %p.\n", operation );
            WindowsDeleteString( path );

            res = await_IAsyncOperation_StorageFolder( operation, 1000 );
            ok( res == 0, "await_IAsyncOperation_StorageFolder returned %#x\n", res );
            check_async_info( operation, Error, HRESULT_FROM_WIN32( ERROR_INVALID_PARAMETER ) );
            folder = (void *)0xdeadbeef;
            hr = IAsyncOperation_StorageFolder_GetResults( operation, &folder );
            ok( hr == HRESULT_FROM_WIN32( ERROR_INVALID_PARAMETER ), "got hr %#lx.\n", hr );
            ok( !folder, "got folder %p.\n", folder );
            IAsyncOperation_StorageFolder_Release( operation );
        }

        /* Error case: relative path. */
        hr = WindowsCreateString( L"relative\\path", lstrlenW( L"relative\\path" ), &path );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        operation = (void *)0xdeadbeef;
        hr = IStorageFolderStatics_GetFolderFromPathAsync( statics, path, &operation );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ok( !!operation, "got operation %p.\n", operation );
        WindowsDeleteString( path );

        res = await_IAsyncOperation_StorageFolder( operation, 1000 );
        ok( res == 0, "await_IAsyncOperation_StorageFolder returned %#x\n", res );
        check_async_info( operation, Error, HRESULT_FROM_WIN32( ERROR_INVALID_PARAMETER ) );
        folder = (void *)0xdeadbeef;
        hr = IAsyncOperation_StorageFolder_GetResults( operation, &folder );
        ok( hr == HRESULT_FROM_WIN32( ERROR_INVALID_PARAMETER ), "got hr %#lx.\n", hr );
        ok( !folder, "got folder %p.\n", folder );
        IAsyncOperation_StorageFolder_Release( operation );

        /* Error case: relative name beginning with a letter (no colon). */
        hr = WindowsCreateString( L"folder", lstrlenW( L"folder" ), &path );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        operation = (void *)0xdeadbeef;
        hr = IStorageFolderStatics_GetFolderFromPathAsync( statics, path, &operation );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ok( !!operation, "got operation %p.\n", operation );
        WindowsDeleteString( path );

        res = await_IAsyncOperation_StorageFolder( operation, 1000 );
        ok( res == 0, "await_IAsyncOperation_StorageFolder returned %#x\n", res );
        check_async_info( operation, Error, HRESULT_FROM_WIN32( ERROR_INVALID_PARAMETER ) );
        folder = (void *)0xdeadbeef;
        hr = IAsyncOperation_StorageFolder_GetResults( operation, &folder );
        ok( hr == HRESULT_FROM_WIN32( ERROR_INVALID_PARAMETER ), "got hr %#lx.\n", hr );
        ok( !folder, "got folder %p.\n", folder );
        IAsyncOperation_StorageFolder_Release( operation );

        /* Error case: drive-relative path (letter and colon, no backslash). */
        hr = WindowsCreateString( L"C:relative", lstrlenW( L"C:relative" ), &path );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        operation = (void *)0xdeadbeef;
        hr = IStorageFolderStatics_GetFolderFromPathAsync( statics, path, &operation );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ok( !!operation, "got operation %p.\n", operation );
        WindowsDeleteString( path );

        res = await_IAsyncOperation_StorageFolder( operation, 1000 );
        ok( res == 0, "await_IAsyncOperation_StorageFolder returned %#x\n", res );
        check_async_info( operation, Error, HRESULT_FROM_WIN32( ERROR_INVALID_PARAMETER ) );
        folder = (void *)0xdeadbeef;
        hr = IAsyncOperation_StorageFolder_GetResults( operation, &folder );
        ok( hr == HRESULT_FROM_WIN32( ERROR_INVALID_PARAMETER ), "got hr %#lx.\n", hr );
        ok( !folder, "got folder %p.\n", folder );
        IAsyncOperation_StorageFolder_Release( operation );

        /* Error case: device namespace \\.\ (rejected). */
        hr = WindowsCreateString( L"\\\\.\\", lstrlenW( L"\\\\.\\\\" ), &path );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        operation = (void *)0xdeadbeef;
        hr = IStorageFolderStatics_GetFolderFromPathAsync( statics, path, &operation );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ok( !!operation, "got operation %p.\n", operation );
        WindowsDeleteString( path );

        res = await_IAsyncOperation_StorageFolder( operation, 1000 );
        ok( res == 0, "await_IAsyncOperation_StorageFolder returned %#x\n", res );
        check_async_info( operation, Error, HRESULT_FROM_WIN32( ERROR_INVALID_PARAMETER ) );
        folder = (void *)0xdeadbeef;
        hr = IAsyncOperation_StorageFolder_GetResults( operation, &folder );
        ok( hr == HRESULT_FROM_WIN32( ERROR_INVALID_PARAMETER ), "got hr %#lx.\n", hr );
        ok( !folder, "got folder %p.\n", folder );
        IAsyncOperation_StorageFolder_Release( operation );

        /* Error case: device namespace \\?\ (rejected). */
        hr = WindowsCreateString( L"\\\\?\\", lstrlenW( L"\\\\?\\\\" ), &path );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        operation = (void *)0xdeadbeef;
        hr = IStorageFolderStatics_GetFolderFromPathAsync( statics, path, &operation );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ok( !!operation, "got operation %p.\n", operation );
        WindowsDeleteString( path );

        res = await_IAsyncOperation_StorageFolder( operation, 1000 );
        ok( res == 0, "await_IAsyncOperation_StorageFolder returned %#x\n", res );
        check_async_info( operation, Error, HRESULT_FROM_WIN32( ERROR_INVALID_PARAMETER ) );
        folder = (void *)0xdeadbeef;
        hr = IAsyncOperation_StorageFolder_GetResults( operation, &folder );
        ok( hr == HRESULT_FROM_WIN32( ERROR_INVALID_PARAMETER ), "got hr %#lx.\n", hr );
        ok( !folder, "got folder %p.\n", folder );
        IAsyncOperation_StorageFolder_Release( operation );

        /* Error case: bare double-backslash (no server or share). */
        hr = WindowsCreateString( L"\\\\", lstrlenW( L"\\\\" ), &path );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        operation = (void *)0xdeadbeef;
        hr = IStorageFolderStatics_GetFolderFromPathAsync( statics, path, &operation );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ok( !!operation, "got operation %p.\n", operation );
        WindowsDeleteString( path );

        res = await_IAsyncOperation_StorageFolder( operation, 1000 );
        ok( res == 0, "await_IAsyncOperation_StorageFolder returned %#x\n", res );
        check_async_info( operation, Error, HRESULT_FROM_WIN32( ERROR_INVALID_PARAMETER ) );
        folder = (void *)0xdeadbeef;
        hr = IAsyncOperation_StorageFolder_GetResults( operation, &folder );
        ok( hr == HRESULT_FROM_WIN32( ERROR_INVALID_PARAMETER ), "got hr %#lx.\n", hr );
        ok( !folder, "got folder %p.\n", folder );
        IAsyncOperation_StorageFolder_Release( operation );

        /* Error case: UNC path with no share. */
        hr = WindowsCreateString( L"\\\\server", lstrlenW( L"\\\\server" ), &path );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        operation = (void *)0xdeadbeef;
        hr = IStorageFolderStatics_GetFolderFromPathAsync( statics, path, &operation );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ok( !!operation, "got operation %p.\n", operation );
        WindowsDeleteString( path );

        res = await_IAsyncOperation_StorageFolder( operation, 1000 );
        ok( res == 0, "await_IAsyncOperation_StorageFolder returned %#x\n", res );
        check_async_info( operation, Error, HRESULT_FROM_WIN32( ERROR_INVALID_PARAMETER ) );
        folder = (void *)0xdeadbeef;
        hr = IAsyncOperation_StorageFolder_GetResults( operation, &folder );
        ok( hr == HRESULT_FROM_WIN32( ERROR_INVALID_PARAMETER ), "got hr %#lx.\n", hr );
        ok( !folder, "got folder %p.\n", folder );
        IAsyncOperation_StorageFolder_Release( operation );

        /* Error case: UNC path with empty share. */
        {
            WCHAR empty_share[] = { L'\\', L'\\', L's', L'e', L'r', L'v', L'e', L'r', L'\\', 0 };
            hr = WindowsCreateString( empty_share, 9, &path );
        }
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        operation = (void *)0xdeadbeef;
        hr = IStorageFolderStatics_GetFolderFromPathAsync( statics, path, &operation );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ok( !!operation, "got operation %p.\n", operation );
        WindowsDeleteString( path );

        res = await_IAsyncOperation_StorageFolder( operation, 1000 );
        ok( res == 0, "await_IAsyncOperation_StorageFolder returned %#x\n", res );
        check_async_info( operation, Error, HRESULT_FROM_WIN32( ERROR_INVALID_PARAMETER ) );
        folder = (void *)0xdeadbeef;
        hr = IAsyncOperation_StorageFolder_GetResults( operation, &folder );
        ok( hr == HRESULT_FROM_WIN32( ERROR_INVALID_PARAMETER ), "got hr %#lx.\n", hr );
        ok( !folder, "got folder %p.\n", folder );
        IAsyncOperation_StorageFolder_Release( operation );

        /* Error case: UNC path with a second separator after the server separator
         * (\\server\\): the first share code unit is a separator, so the share is empty. */
        {
            WCHAR empty_share2[] = { L'\\', L'\\', L's', L'e', L'r', L'v', L'e', L'r', L'\\', L'\\', 0 };
            hr = WindowsCreateString( empty_share2, 10, &path );
        }
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        operation = (void *)0xdeadbeef;
        hr = IStorageFolderStatics_GetFolderFromPathAsync( statics, path, &operation );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ok( !!operation, "got operation %p.\n", operation );
        WindowsDeleteString( path );

        res = await_IAsyncOperation_StorageFolder( operation, 1000 );
        ok( res == 0, "await_IAsyncOperation_StorageFolder returned %#x\n", res );
        check_async_info( operation, Error, HRESULT_FROM_WIN32( ERROR_INVALID_PARAMETER ) );
        folder = (void *)0xdeadbeef;
        hr = IAsyncOperation_StorageFolder_GetResults( operation, &folder );
        ok( hr == HRESULT_FROM_WIN32( ERROR_INVALID_PARAMETER ), "got hr %#lx.\n", hr );
        ok( !folder, "got folder %p.\n", folder );
        IAsyncOperation_StorageFolder_Release( operation );

        /* Error case: overlong path. */
        {
            WCHAR overlong_path[MAX_PATH + 2];
            overlong_path[0] = L'C';
            overlong_path[1] = L':';
            overlong_path[2] = L'\\';
            for (UINT32 i = 3; i < MAX_PATH + 1; i++)
                overlong_path[i] = L'a';
            overlong_path[MAX_PATH + 1] = 0;
            hr = WindowsCreateString( overlong_path, MAX_PATH + 1, &path );
            ok( hr == S_OK, "got hr %#lx.\n", hr );
            operation = (void *)0xdeadbeef;
            hr = IStorageFolderStatics_GetFolderFromPathAsync( statics, path, &operation );
            ok( hr == S_OK, "got hr %#lx.\n", hr );
            ok( !!operation, "got operation %p.\n", operation );
            WindowsDeleteString( path );

            res = await_IAsyncOperation_StorageFolder( operation, 1000 );
            ok( res == 0, "await_IAsyncOperation_StorageFolder returned %#x\n", res );
            check_async_info( operation, Error, HRESULT_FROM_WIN32( ERROR_INVALID_PARAMETER ) );
            folder = (void *)0xdeadbeef;
            hr = IAsyncOperation_StorageFolder_GetResults( operation, &folder );
            ok( hr == HRESULT_FROM_WIN32( ERROR_INVALID_PARAMETER ), "got hr %#lx.\n", hr );
            ok( !folder, "got folder %p.\n", folder );
            IAsyncOperation_StorageFolder_Release( operation );
        }

    }

    /* NULL path is the canonical empty string: returns an operation that errors with 0x80070057. */
    operation = (void *)0xdeadbeef;
    hr = IStorageFolderStatics_GetFolderFromPathAsync( statics, NULL, &operation );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !!operation, "got operation %p.\n", operation );

    res = await_IAsyncOperation_StorageFolder( operation, 1000 );
    ok( res == 0, "await_IAsyncOperation_StorageFolder returned %#x\n", res );
    check_async_info( operation, Error, HRESULT_FROM_WIN32( ERROR_INVALID_PARAMETER ) );
    folder = (void *)0xdeadbeef;
    hr = IAsyncOperation_StorageFolder_GetResults( operation, &folder );
    ok( hr == HRESULT_FROM_WIN32( ERROR_INVALID_PARAMETER ), "got hr %#lx.\n", hr );
    ok( !folder, "got folder %p.\n", folder );
    IAsyncOperation_StorageFolder_Release( operation );

    if (winetest_platform_is_wine)
    {
        hr = WindowsCreateString( dir_path, lstrlenW( dir_path ), &path );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = IStorageFolderStatics_GetFolderFromPathAsync( statics, path, NULL );
        ok( hr == E_POINTER, "got hr %#lx.\n", hr );
        WindowsDeleteString( path );
    }

    ref = IStorageFolderStatics_Release( statics );
    ok( ref == 1, "got ref %ld.\n", ref );
    ref = IActivationFactory_Release( factory );
    ok( ref == 0, "got ref %ld.\n", ref );

    DeleteFileW( file_path );
    RemoveDirectoryW( dir_path );
}

DEFINE_ASYNC_COMPLETED_HANDLER( async_typed_stream_completed_handler, \
        IAsyncOperationCompletedHandler_IRandomAccessStreamWithContentType, IAsyncOperation_IRandomAccessStreamWithContentType )

DEFINE_ASYNC_COMPLETED_HANDLER( async_boolean_completed_handler, \
        IAsyncOperationCompletedHandler_boolean, IAsyncOperation_boolean )

/* a reference to a stream opens to that stream's data, from its start */
static void test_RandomAccessStreamReference_stream(void)
{
    IAsyncOperation_IRandomAccessStreamWithContentType *operation;
    IRandomAccessStreamReferenceStatics *statics;
    IRandomAccessStreamWithContentType *typed;
    IRandomAccessStreamReference *reference;
    IContentTypeProvider *provider;
    IActivationFactory *factory;
    IInspectable *inspectable;
    IRandomAccessStream *stream, *opened;
    IOutputStream *output_stream;
    IBufferFactory *buffer_factory;
    IAsyncOperation_boolean *flush;
    boolean flushed;
    IBuffer *buffer;
    HSTRING content_type;
    UINT64 value64;
    HRESULT hr;

    if (FAILED(get_activation_factory( L"Windows.Storage.Streams.InMemoryRandomAccessStream", &factory ))) return;
    hr = IActivationFactory_ActivateInstance( factory, &inspectable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IActivationFactory_Release( factory );
    IInspectable_QueryInterface( inspectable, &IID_IRandomAccessStream, (void **)&stream );
    IInspectable_Release( inspectable );

    if (FAILED(get_activation_factory( L"Windows.Storage.Streams.Buffer", &factory ))) return;
    IActivationFactory_QueryInterface( factory, &IID_IBufferFactory, (void **)&buffer_factory );
    IActivationFactory_Release( factory );
    hr = IBufferFactory_Create( buffer_factory, 5, &buffer );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IBufferFactory_Release( buffer_factory );
    memcpy( buffer_get_data( buffer ), "hello", 5 );
    IRandomAccessStream_QueryInterface( stream, &IID_IOutputStream, (void **)&output_stream );
    output_stream_write( output_stream, buffer, 5 );
    /* a flush completes with TRUE (Snipping Tool flushes the stream it encodes its snip into) */
    hr = IOutputStream_FlushAsync( output_stream, &flush );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        await_IAsyncOperation_boolean( flush, 5000 );
        check_async_info( flush, Completed, S_OK );
        flushed = FALSE;
        hr = IAsyncOperation_boolean_GetResults( flush, &flushed );
        ok( hr == S_OK && flushed == TRUE, "got hr %#lx, flushed %d.\n", hr, flushed );
        IAsyncOperation_boolean_Release( flush );
    }
    IOutputStream_Release( output_stream );
    IBuffer_Release( buffer );

    if (FAILED(get_activation_factory( L"Windows.Storage.Streams.RandomAccessStreamReference", &factory ))) return;
    IActivationFactory_QueryInterface( factory, &IID_IRandomAccessStreamReferenceStatics, (void **)&statics );
    IActivationFactory_Release( factory );
    hr = IRandomAccessStreamReferenceStatics_CreateFromStream( statics, stream, &reference );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IRandomAccessStreamReferenceStatics_Release( statics );
    if (FAILED(hr))
    {
        IRandomAccessStream_Release( stream );
        return;
    }
    check_interface( reference, &IID_IAgileObject, FALSE );

    hr = IRandomAccessStreamReference_OpenReadAsync( reference, &operation );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    await_IAsyncOperation_IRandomAccessStreamWithContentType( operation, 5000 );
    check_async_info( operation, Completed, S_OK );
    hr = IAsyncOperation_IRandomAccessStreamWithContentType_GetResults( operation, &typed );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IAsyncOperation_IRandomAccessStreamWithContentType_Release( operation );

    hr = IRandomAccessStreamWithContentType_QueryInterface( typed, &IID_IRandomAccessStream, (void **)&opened );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IRandomAccessStream_get_Size( opened, &value64 );
    ok( hr == S_OK && value64 == 5, "got hr %#lx, size %I64u.\n", hr, value64 );
    hr = IRandomAccessStream_get_Position( opened, &value64 );
    ok( hr == S_OK && !value64, "got hr %#lx, position %I64u.\n", hr, value64 );
    hr = IRandomAccessStreamWithContentType_QueryInterface( typed, &IID_IContentTypeProvider, (void **)&provider );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IContentTypeProvider_get_ContentType( provider, &content_type );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !WindowsGetStringLen( content_type ), "got content type %s\n",
        debugstr_w( WindowsGetStringRawBuffer( content_type, NULL ) ) );
    WindowsDeleteString( content_type );
    IContentTypeProvider_Release( provider );
    IRandomAccessStream_Release( opened );
    IRandomAccessStreamWithContentType_Release( typed );

    IRandomAccessStreamReference_Release( reference );
    IRandomAccessStream_Release( stream );
}

/* a folder for a path through StorageFolder.GetFolderFromPathAsync, as an IStorageItem */
static IStorageItem *get_folder_item( const WCHAR *path )
{
    IAsyncOperation_StorageFolder *operation;
    IStorageFolderStatics *statics;
    IActivationFactory *factory;
    IStorageFolder *folder;
    IStorageItem *item = NULL;
    HSTRING str;
    HRESULT hr;

    if (FAILED(get_activation_factory( L"Windows.Storage.StorageFolder", &factory ))) return NULL;
    hr = IActivationFactory_QueryInterface( factory, &IID_IStorageFolderStatics, (void **)&statics );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WindowsCreateString( path, wcslen( path ), &str );
    hr = IStorageFolderStatics_GetFolderFromPathAsync( statics, str, &operation );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WindowsDeleteString( str );
    await_IAsyncOperation_StorageFolder( operation, 5000 );
    hr = IAsyncOperation_StorageFolder_GetResults( operation, &folder );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        IStorageFolder_QueryInterface( folder, &IID_IStorageItem, (void **)&item );
        IStorageFolder_Release( folder );
    }
    IAsyncOperation_StorageFolder_Release( operation );
    IStorageFolderStatics_Release( statics );
    IActivationFactory_Release( factory );
    return item;
}

static BOOL item_has_path( IStorageItem *item, const WCHAR *expected )
{
    HSTRING path;
    BOOL ret;

    if (FAILED(IStorageItem_get_Path( item, &path ))) return FALSE;
    ret = !wcsicmp( WindowsGetStringRawBuffer( path, NULL ), expected );
    if (!ret) trace( "path %s, expected %s\n", debugstr_w( WindowsGetStringRawBuffer( path, NULL ) ),
            debugstr_w( expected ) );
    WindowsDeleteString( path );
    return ret;
}

static BOOL is_packaged(void)
{
    WCHAR name[PACKAGE_FAMILY_NAME_MAX_LENGTH + 1];
    UINT32 length = ARRAY_SIZE(name);

    return !GetCurrentPackageFamilyName( &length, name );
}

/* a new unique directory under the temp directory */
static BOOL create_temp_dir( const WCHAR *prefix, WCHAR *path )
{
    WCHAR temp_path[MAX_PATH];
    unsigned int attempt;

    if (!GetTempPathW( MAX_PATH, temp_path )) return FALSE;
    for (attempt = 0; attempt < 64; ++attempt)
    {
        UINT unique = ((GetCurrentProcessId() + GetTickCount() + attempt) % 65535) + 1;
        if (!GetTempFileNameW( temp_path, prefix, unique, path )) return FALSE;
        if (CreateDirectoryW( path, NULL )) return TRUE;
        if (GetLastError() != ERROR_ALREADY_EXISTS) return FALSE;
    }
    return FALSE;
}

static IStorageItem *get_child_item( IStorageItem *folder_item, const WCHAR *name )
{
    IAsyncOperation_IStorageItem *operation;
    IStorageFolder *folder;
    IStorageItem *item = NULL;
    HSTRING str;
    HRESULT hr;

    hr = IStorageItem_QueryInterface( folder_item, &IID_IStorageFolder, (void **)&folder );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (FAILED(hr)) return NULL;
    WindowsCreateString( name, wcslen( name ), &str );
    hr = IStorageFolder_GetItemAsync( folder, str, &operation );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WindowsDeleteString( str );
    IStorageFolder_Release( folder );
    if (FAILED(hr)) return NULL;
    await_IAsyncOperation_IStorageItem( operation, 5000 );
    hr = IAsyncOperation_IStorageItem_GetResults( operation, &item );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IAsyncOperation_IStorageItem_Release( operation );
    return item;
}

/* the parent through IStorageItem2.GetParentAsync; *found is FALSE for a null result */
static IStorageItem *get_parent( IStorageItem *item, BOOL *found )
{
    IAsyncOperation_StorageFolder *operation;
    IStorageItem2 *item2;
    IStorageFolder *parent = NULL;
    IStorageItem *result = NULL;
    HRESULT hr;

    *found = FALSE;
    hr = IStorageItem_QueryInterface( item, &IID_IStorageItem2, (void **)&item2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (FAILED(hr)) return NULL;
    hr = IStorageItem2_GetParentAsync( item2, &operation );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IStorageItem2_Release( item2 );
    if (FAILED(hr)) return NULL;
    await_IAsyncOperation_StorageFolder( operation, 5000 );
    hr = IAsyncOperation_StorageFolder_GetResults( operation, &parent );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IAsyncOperation_StorageFolder_Release( operation );
    if (parent)
    {
        *found = TRUE;
        IStorageFolder_QueryInterface( parent, &IID_IStorageItem, (void **)&result );
        IStorageFolder_Release( parent );
    }
    return result;
}

static BOOL items_equal( IStorageItem *a, IStorageItem *b, HRESULT *hr )
{
    IStorageItem2 *item2;
    boolean value = FALSE;

    *hr = IStorageItem_QueryInterface( a, &IID_IStorageItem2, (void **)&item2 );
    if (FAILED(*hr)) return FALSE;
    *hr = IStorageItem2_IsEqual( item2, b, &value );
    IStorageItem2_Release( item2 );
    return value;
}

/* GetParentAsync and IsEqual of an unpackaged process (a packaged one sees no parent outside its own folders) */
static void test_StorageItem2(void)
{
    IStorageItem *folder, *upper, *file, *file2, *sub, *parent, *root;
    WCHAR path[MAX_PATH], child[MAX_PATH], *p;
    HANDLE handle;
    BOOL found;
    HRESULT hr;

    if (is_packaged())
    {
        skip( "packaged process.\n" );
        return;
    }
    if (!create_temp_dir( L"si2", path ))
    {
        skip( "no temporary directory.\n" );
        return;
    }
    swprintf( child, ARRAY_SIZE(child), L"%s\\f.txt", path );
    handle = CreateFileW( child, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL );
    ok( handle != INVALID_HANDLE_VALUE, "CreateFileW failed, error %lu.\n", GetLastError() );
    CloseHandle( handle );
    swprintf( child, ARRAY_SIZE(child), L"%s\\s", path );
    ok( CreateDirectoryW( child, NULL ), "CreateDirectoryW failed, error %lu.\n", GetLastError() );

    if (!(folder = get_folder_item( path ))) goto done;
    file = get_child_item( folder, L"f.txt" );
    file2 = get_child_item( folder, L"f.txt" );
    sub = get_child_item( folder, L"s" );
    ok( file && file2 && sub, "missing items.\n" );
    if (!file || !file2 || !sub) goto done;
    check_interface( file, &IID_IStorageItem2, FALSE );
    check_interface( folder, &IID_IStorageItem2, FALSE );

    parent = get_parent( file, &found );
    ok( found && parent && item_has_path( parent, path ), "wrong parent of the file.\n" );
    if (parent)
    {
        ok( items_equal( parent, folder, &hr ) && hr == S_OK, "the parent is not the folder, hr %#lx.\n", hr );
        IStorageItem_Release( parent );
    }
    parent = get_parent( sub, &found );
    ok( found && parent && item_has_path( parent, path ), "wrong parent of the subfolder.\n" );
    if (parent) IStorageItem_Release( parent );

    ok( items_equal( file, file2, &hr ) && hr == S_OK, "the same file is not equal, hr %#lx.\n", hr );
    ok( !items_equal( file, folder, &hr ) && hr == S_OK, "a file equals a folder, hr %#lx.\n", hr );
    ok( !items_equal( file, sub, &hr ) && hr == S_OK, "a file equals a subfolder, hr %#lx.\n", hr );
    items_equal( file, NULL, &hr );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    for (p = path; *p; p++) *p = towupper( *p );
    if ((upper = get_folder_item( path )))
    {
        ok( items_equal( folder, upper, &hr ) && hr == S_OK, "the upper-case path is not equal, hr %#lx.\n", hr );
        IStorageItem_Release( upper );
    }

    GetWindowsDirectoryW( child, ARRAY_SIZE(child) );
    child[3] = 0;
    if ((root = get_folder_item( child )))
    {
        parent = get_parent( root, &found );
        ok( !found && !parent, "a drive root has a parent.\n" );
        IStorageItem_Release( root );
    }

    IStorageItem_Release( file );
    IStorageItem_Release( file2 );
    IStorageItem_Release( sub );
    IStorageItem_Release( folder );
done:
    swprintf( child, ARRAY_SIZE(child), L"%s\\f.txt", path );
    DeleteFileW( child );
    swprintf( child, ARRAY_SIZE(child), L"%s\\s", path );
    RemoveDirectoryW( child );
    RemoveDirectoryW( path );
}

/* waits for an operation through IAsyncInfo; FALSE if it did not complete */
static BOOL wait_async( void *operation )
{
    AsyncStatus status = Started;
    IAsyncInfo *info;
    DWORD start = GetTickCount();

    if (FAILED(IInspectable_QueryInterface( (IInspectable *)operation, &IID_IAsyncInfo, (void **)&info ))) return FALSE;
    while (SUCCEEDED(IAsyncInfo_get_Status( info, &status )) && status == Started && GetTickCount() - start < 10000)
        Sleep( 10 );
    IAsyncInfo_Release( info );
    return status == Completed;
}

static void append_name( WCHAR *out, IInspectable *object )
{
    IStorageItem *item;
    HSTRING name;

    if (FAILED(IInspectable_QueryInterface( object, &IID_IStorageItem, (void **)&item ))) return;
    if (SUCCEEDED(IStorageItem_get_Name( item, &name )))
    {
        if (*out) wcscat( out, L"," );
        wcscat( out, WindowsGetStringRawBuffer( name, NULL ) );
        WindowsDeleteString( name );
    }
    IStorageItem_Release( item );
}

/* the names of a query's results, joined by commas; the operation is released */
static const WCHAR *file_names( IAsyncOperation_IVectorView_StorageFile *operation, HRESULT *hr )
{
    static WCHAR out[512];
    IVectorView_StorageFile *view;
    IStorageFile *file;
    UINT32 size = 0, i;

    out[0] = 0;
    wait_async( operation );
    *hr = IAsyncOperation_IVectorView_StorageFile_GetResults( operation, &view );
    IAsyncOperation_IVectorView_StorageFile_Release( operation );
    if (FAILED(*hr)) return out;
    IVectorView_StorageFile_get_Size( view, &size );
    for (i = 0; i < size; i++)
    {
        if (FAILED(IVectorView_StorageFile_GetAt( view, i, &file ))) continue;
        append_name( out, (IInspectable *)file );
        IStorageFile_Release( file );
    }
    IVectorView_StorageFile_Release( view );
    return out;
}

static const WCHAR *folder_names( IAsyncOperation_IVectorView_StorageFolder *operation, HRESULT *hr )
{
    static WCHAR out[512];
    IVectorView_StorageFolder *view;
    IStorageFolder *folder;
    UINT32 size = 0, i;

    out[0] = 0;
    wait_async( operation );
    *hr = IAsyncOperation_IVectorView_StorageFolder_GetResults( operation, &view );
    IAsyncOperation_IVectorView_StorageFolder_Release( operation );
    if (FAILED(*hr)) return out;
    IVectorView_StorageFolder_get_Size( view, &size );
    for (i = 0; i < size; i++)
    {
        if (FAILED(IVectorView_StorageFolder_GetAt( view, i, &folder ))) continue;
        append_name( out, (IInspectable *)folder );
        IStorageFolder_Release( folder );
    }
    IVectorView_StorageFolder_Release( view );
    return out;
}

static const WCHAR *item_names( IAsyncOperation_IVectorView_IStorageItem *operation, HRESULT *hr )
{
    static WCHAR out[512];
    IVectorView_IStorageItem *view;
    IStorageItem *item;
    UINT32 size = 0, i;

    out[0] = 0;
    wait_async( operation );
    *hr = IAsyncOperation_IVectorView_IStorageItem_GetResults( operation, &view );
    IAsyncOperation_IVectorView_IStorageItem_Release( operation );
    if (FAILED(*hr)) return out;
    IVectorView_IStorageItem_get_Size( view, &size );
    for (i = 0; i < size; i++)
    {
        if (FAILED(IVectorView_IStorageItem_GetAt( view, i, &item ))) continue;
        append_name( out, (IInspectable *)item );
        IStorageItem_Release( item );
    }
    IVectorView_IStorageItem_Release( view );
    return out;
}

static UINT32 uint32_result( IAsyncOperation_UINT32 *operation, HRESULT *hr )
{
    UINT32 value = 0xdeadbeef;

    wait_async( operation );
    *hr = IAsyncOperation_UINT32_GetResults( operation, &value );
    IAsyncOperation_UINT32_Release( operation );
    return value;
}

struct query_handler
{
    ITypedEventHandler_IStorageQueryResultBase_IInspectable iface;
    LONG ref;
    LONG invoked;
    HANDLE event;
};

static HRESULT WINAPI query_handler_QueryInterface( ITypedEventHandler_IStorageQueryResultBase_IInspectable *iface,
                                                    REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_ITypedEventHandler_IStorageQueryResultBase_IInspectable ))
    {
        ITypedEventHandler_IStorageQueryResultBase_IInspectable_AddRef( (*out = iface) );
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI query_handler_AddRef( ITypedEventHandler_IStorageQueryResultBase_IInspectable *iface )
{
    return InterlockedIncrement( &CONTAINING_RECORD( iface, struct query_handler, iface )->ref );
}

static ULONG WINAPI query_handler_Release( ITypedEventHandler_IStorageQueryResultBase_IInspectable *iface )
{
    return InterlockedDecrement( &CONTAINING_RECORD( iface, struct query_handler, iface )->ref );
}

static HRESULT WINAPI query_handler_Invoke( ITypedEventHandler_IStorageQueryResultBase_IInspectable *iface,
                                           IStorageQueryResultBase *sender, IInspectable *args )
{
    struct query_handler *impl = CONTAINING_RECORD( iface, struct query_handler, iface );

    ok( !!sender, "no sender.\n" );
    InterlockedIncrement( &impl->invoked );
    if (impl->event) SetEvent( impl->event );
    return S_OK;
}

static const ITypedEventHandler_IStorageQueryResultBase_IInspectableVtbl query_handler_vtbl =
{
    query_handler_QueryInterface,
    query_handler_AddRef,
    query_handler_Release,
    query_handler_Invoke,
};

static void create_test_file( const WCHAR *folder, const WCHAR *name, DWORD size )
{
    static const char data[] = "0123456789abcdef";
    WCHAR path[MAX_PATH];
    HANDLE handle;
    DWORD written;

    swprintf( path, ARRAY_SIZE(path), L"%s\\%s", folder, name );
    handle = CreateFileW( path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL );
    ok( handle != INVALID_HANDLE_VALUE, "CreateFileW %s failed, error %lu.\n", debugstr_w( path ), GetLastError() );
    if (size) WriteFile( handle, data, size, &written, NULL );
    CloseHandle( handle );
}

static void remove_tree( const WCHAR *path )
{
    WIN32_FIND_DATAW data;
    WCHAR pattern[MAX_PATH], child[MAX_PATH];
    HANDLE find;

    swprintf( pattern, ARRAY_SIZE(pattern), L"%s\\*", path );
    if ((find = FindFirstFileW( pattern, &data )) != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (!wcscmp( data.cFileName, L"." ) || !wcscmp( data.cFileName, L".." )) continue;
            swprintf( child, ARRAY_SIZE(child), L"%s\\%s", path, data.cFileName );
            if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) remove_tree( child );
            else DeleteFileW( child );
        } while (FindNextFileW( find, &data ));
        FindClose( find );
    }
    RemoveDirectoryW( path );
}

static void set_single_sort( IQueryOptions *options, const WCHAR *name, boolean ascending )
{
    IVector_SortEntry *sort;
    SortEntry entry;
    HRESULT hr;

    hr = IQueryOptions_get_SortOrder( options, &sort );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IVector_SortEntry_Clear( sort );
    WindowsCreateString( name, wcslen( name ), &entry.PropertyName );
    entry.AscendingOrder = ascending;
    hr = IVector_SortEntry_Append( sort, entry );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WindowsDeleteString( entry.PropertyName );
    IVector_SortEntry_Release( sort );
}

/* Windows.Storage.Search on a folder that is not indexed, as Windows 11 answered for the same tree */
static ULONG check_weak_reference( IActivationFactory *factory, void *instance, REFIID iid, BOOL final_release )
{
    IUnknown *object = instance, *identity, *actual, *requested = NULL;
    IWeakReference *weak = NULL, *other;
    IWeakReferenceSource *source;
    IInspectable *resolved;
    HRESULT hr;
    ULONG ref;

    if (factory)
    {
        source = (void *)0xdeadbeef;
        hr = IActivationFactory_QueryInterface( factory, &IID_IWeakReferenceSource, (void **)&source );
        ok( hr == E_NOINTERFACE && !source, "Factory QueryInterface returned %#lx, %p.\n", hr, source );
        if (SUCCEEDED(hr) && source) IWeakReferenceSource_Release( source );
    }

    hr = IUnknown_QueryInterface( object, &IID_IWeakReferenceSource, (void **)&source );
    ok( hr == S_OK, "QueryInterface returned %#lx.\n", hr );
    if (FAILED(hr))
        return IUnknown_Release( object );
    hr = IUnknown_QueryInterface( object, &IID_IUnknown, (void **)&identity );
    ok( hr == S_OK, "Object QueryInterface returned %#lx.\n", hr );
    hr = IWeakReferenceSource_QueryInterface( source, &IID_IUnknown, (void **)&actual );
    ok( hr == S_OK && actual == identity, "Source identity returned %#lx, %p, expected %p.\n", hr, actual, identity );
    if (SUCCEEDED(hr)) IUnknown_Release( actual );

    hr = IWeakReferenceSource_GetWeakReference( source, &weak );
    ok( hr == S_OK && !!weak, "GetWeakReference returned %#lx, %p.\n", hr, weak );
    if (FAILED(hr) || !weak)
    {
        IWeakReferenceSource_Release( source );
        IUnknown_Release( identity );
        return IUnknown_Release( object );
    }
    hr = IWeakReferenceSource_GetWeakReference( source, &other );
    ok( hr == S_OK && other == weak, "GetWeakReference returned %#lx, %p, expected %p.\n", hr, other, weak );
    if (SUCCEEDED(hr)) IWeakReference_Release( other );
    IWeakReferenceSource_Release( source );

    hr = IUnknown_QueryInterface( object, iid, (void **)&requested );
    ok( hr == S_OK, "Requested interface QueryInterface returned %#lx.\n", hr );
    hr = IWeakReference_Resolve( weak, iid, &resolved );
    ok( hr == S_OK && resolved == (void *)requested, "Resolve returned %#lx, %p, expected %p.\n", hr, resolved, requested );
    if (requested) IUnknown_Release( requested );
    IUnknown_Release( identity );
    ref = IUnknown_Release( object );
    if (SUCCEEDED(hr) && resolved)
    {
        hr = IWeakReference_Resolve( weak, &IID_IUnknown, (IInspectable **)&actual );
        ok( hr == S_OK && actual == identity, "Resolve identity returned %#lx, %p, expected %p.\n", hr, actual, identity );
        if (SUCCEEDED(hr) && actual) IUnknown_Release( actual );
        ref = IInspectable_Release( resolved );
    }
    if (final_release)
    {
        resolved = (IInspectable *)0xdeadbeef;
        hr = IWeakReference_Resolve( weak, iid, &resolved );
        ok( hr == S_OK && !resolved, "Resolve after destruction returned %#lx, %p.\n", hr, resolved );
        if (SUCCEEDED(hr) && resolved && resolved != (void *)0xdeadbeef) IInspectable_Release( resolved );
    }
    IWeakReference_Release( weak );
    return ref;
}

static HRESULT vector_append( IVector_HSTRING *vector, const WCHAR *value )
{
    HSTRING str;
    HRESULT hr;

    WindowsCreateString( value, wcslen( value ), &str );
    hr = IVector_HSTRING_Append( vector, str );
    WindowsDeleteString( str );
    return hr;
}

/* an empty Windows.Storage.Pickers.FileExtensionVector; the same for the pickers and for QueryOptions (Windows 11) */
static void check_extension_vector( IVector_HSTRING *filter )
{
    static const struct { const WCHAR *value; HRESULT hr; } extensions[] =
    {
        { L"txt", E_INVALIDARG }, { L".txt", S_OK }, { L"*", S_OK }, { L"*.txt", E_INVALIDARG }, { L"", E_INVALIDARG },
        { L".", S_OK }, { L".t xt", S_OK }, { L".TXT", S_OK }, { L".tar.gz", E_INVALIDARG }, { L"..", E_INVALIDARG },
        { L".*", E_INVALIDARG }, { L".t?t", E_INVALIDARG }, { L"*x", E_INVALIDARG },
    };
    UINT32 size, i;
    HSTRING str;
    HRESULT hr;

    for (i = 0; i < ARRAY_SIZE(extensions); i++)
    {
        hr = vector_append( filter, extensions[i].value );
        ok( hr == extensions[i].hr, "%s: got hr %#lx\n", debugstr_w( extensions[i].value ), hr );
    }
    hr = IVector_HSTRING_get_Size( filter, &size );
    ok( hr == S_OK && size == 5, "got hr %#lx, size %u\n", hr, size );
    WindowsCreateString( L"txt", 3, &str );
    hr = IVector_HSTRING_InsertAt( filter, 0, str );
    ok( hr == E_INVALIDARG, "InsertAt returned %#lx\n", hr );
    hr = IVector_HSTRING_SetAt( filter, 0, str );
    ok( hr == E_INVALIDARG, "SetAt returned %#lx\n", hr );
    hr = IVector_HSTRING_ReplaceAll( filter, 1, &str );
    ok( hr == S_OK, "ReplaceAll returned %#lx\n", hr );
    WindowsDeleteString( str );
}

static void test_StorageQueries(void)
{
    IStorageFolderQueryOperations *operations = NULL;
    IStorageQueryResultBase *base;
    IStorageFileQueryResult *files;
    IStorageFolderQueryResult *folders;
    IStorageItemQueryResult *items;
    IQueryOptionsFactory *options_factory = NULL;
    IAsyncOperation_IndexedState *state_operation;
    IAsyncOperation_UINT32 *count_operation;
    IPropertyValueStatics *values = NULL;
    IActivationFactory *factory = NULL, *value_factory;
    IQueryOptions *options, *current, *current2;
    IVector_HSTRING *types;
    IVector_SortEntry *sort;
    IStorageItem *folder = NULL;
    IInspectable *object;
    struct query_handler handler = {{&query_handler_vtbl}, 1};
    EventRegistrationToken token;
    WCHAR path[MAX_PATH], child[MAX_PATH];
    const WCHAR *names;
    IndexedState state;
    SortEntry entry;
    boolean supported;
    FolderDepth depth;
    IndexerOption indexer;
    HSTRING str;
    UINT32 size, value;
    HRESULT hr;

    if (is_packaged())
    {
        skip( "packaged process.\n" );
        return;
    }
    if (FAILED(get_activation_factory( L"Windows.Storage.Search.QueryOptions", &factory ))) return;
    if (!create_temp_dir( L"sq", path ))
    {
        skip( "no temporary directory.\n" );
        IActivationFactory_Release( factory );
        return;
    }
    create_test_file( path, L"b.txt", 0 );
    create_test_file( path, L"a.txt", 12 );
    create_test_file( path, L"C.log", 2 );
    swprintf( child, ARRAY_SIZE(child), L"%s\\sub", path );
    CreateDirectoryW( child, NULL );
    create_test_file( child, L"d.txt", 1 );
    create_test_file( child, L"e.log", 1 );
    swprintf( child, ARRAY_SIZE(child), L"%s\\sub\\inner", path );
    CreateDirectoryW( child, NULL );
    swprintf( child, ARRAY_SIZE(child), L"%s\\empty", path );
    CreateDirectoryW( child, NULL );

    /* QueryOptions */
    hr = IActivationFactory_QueryInterface( factory, &IID_IQueryOptionsFactory, (void **)&options_factory );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IActivationFactory_ActivateInstance( factory, &object );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInspectable_QueryInterface( object, &IID_IQueryOptions, (void **)&options );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IInspectable_Release( object );
    check_interface( options, &IID_IQueryOptionsWithProviderFilter, FALSE );
    IQueryOptions_get_FolderDepth( options, &depth );
    IQueryOptions_get_IndexerOption( options, &indexer );
    ok( depth == FolderDepth_Shallow && indexer == IndexerOption_DoNotUseIndexer, "got depth %d, indexer %d.\n", depth, indexer );
    hr = IQueryOptions_get_SortOrder( options, &sort );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    size = 0;
    IVector_SortEntry_get_Size( sort, &size );
    ok( size == 1, "got %u sort entries.\n", size );
    hr = IVector_SortEntry_GetAt( sort, 0, &entry );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (hr == S_OK)
    {
        ok( hstring_equals( entry.PropertyName, L"System.ItemNameDisplay" ) && entry.AscendingOrder, "wrong sort entry.\n" );
        WindowsDeleteString( entry.PropertyName );
    }
    hr = IVector_SortEntry_GetRuntimeClassName( sort, &str );
    ok( hr == S_OK && hstring_equals( str, L"Windows.Storage.Search.SortEntryVector" ), "got hr %#lx.\n", hr );
    WindowsDeleteString( str );
    IVector_SortEntry_Release( sort );
    hr = IQueryOptions_get_FileTypeFilter( options, &types );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IVector_HSTRING_GetRuntimeClassName( types, &str );
    ok( hr == S_OK && hstring_equals( str, L"Windows.Storage.Pickers.FileExtensionVector" ), "got hr %#lx.\n", hr );
    WindowsDeleteString( str );
    check_extension_vector( types );
    IVector_HSTRING_Clear( types );
    WindowsCreateString( L".txt", 4, &str );
    hr = IVector_HSTRING_Append( types, str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WindowsDeleteString( str );
    {
        IVectorView_HSTRING *view = NULL;
        IIterable_HSTRING *iterable = NULL;
        IIterator_HSTRING *iterator = NULL;
        HSTRING items[2] = {0};
        UINT32 count = 0xdeadbeef;

        hr = IVector_HSTRING_GetView( types, &view );
        ok( hr == S_OK && view, "got hr %#lx.\n", hr );
        if (SUCCEEDED(hr) && view)
        {
            hr = IVectorView_HSTRING_GetMany( view, 1, 2, items, &count );
            ok( hr == S_OK && count == 0, "view GetMany at end got hr %#lx, count %u.\n", hr, count );
            hr = IVectorView_HSTRING_QueryInterface( view, &IID_IIterable_HSTRING, (void **)&iterable );
            ok( hr == S_OK && iterable, "got hr %#lx.\n", hr );
            if (SUCCEEDED(hr) && iterable)
            {
                hr = IIterable_HSTRING_First( iterable, &iterator );
                ok( hr == S_OK && iterator, "got hr %#lx.\n", hr );
                if (SUCCEEDED(hr) && iterator)
                {
                    count = 0xdeadbeef;
                    hr = IIterator_HSTRING_GetMany( iterator, 1, items, &count );
                    ok( hr == S_OK && count == 1, "iter GetMany #1 got hr %#lx, count %u.\n", hr, count );
                    if (SUCCEEDED(hr) && count == 1) WindowsDeleteString( items[0] );
                    items[0] = NULL;
                    count = 0xdeadbeef;
                    hr = IIterator_HSTRING_GetMany( iterator, 1, items, &count );
                    ok( hr == S_OK && count == 0, "iter GetMany #2 got hr %#lx, count %u.\n", hr, count );
                    if (SUCCEEDED(hr) && count == 1) WindowsDeleteString( items[0] );
                    IIterator_HSTRING_Release( iterator );
                }
                IIterable_HSTRING_Release( iterable );
            }
            IVectorView_HSTRING_Release( view );
        }
    }
    IVector_HSTRING_Release( types );
    check_weak_reference( factory, options, &IID_IQueryOptions, TRUE );

    hr = IQueryOptionsFactory_CreateCommonFileQuery( options_factory, CommonFileQuery_OrderByName, NULL, &options );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IQueryOptions_get_FolderDepth( options, &depth );
    IQueryOptions_get_IndexerOption( options, &indexer );
    ok( depth == FolderDepth_Deep && indexer == IndexerOption_UseIndexerWhenAvailable, "got depth %d, indexer %d.\n", depth, indexer );
    IQueryOptions_Release( options );
    hr = IQueryOptionsFactory_CreateCommonFileQuery( options_factory, CommonFileQuery_OrderByDate, NULL, &options );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IQueryOptions_get_IndexerOption( options, &indexer );
    ok( indexer == IndexerOption_OnlyUseIndexer, "got indexer %d.\n", indexer );
    IQueryOptions_Release( options );
    hr = IQueryOptionsFactory_CreateCommonFolderQuery( options_factory, CommonFolderQuery_GroupByType, &options );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IQueryOptions_get_GroupPropertyName( options, &str );
    ok( hr == S_OK && hstring_equals( str, L"System.ItemTypeText" ), "got hr %#lx.\n", hr );
    WindowsDeleteString( str );
    IQueryOptions_Release( options );

    /* the queries of a folder */
    if (!(folder = get_folder_item( path ))) goto done;
    hr = IStorageItem_QueryInterface( folder, &IID_IStorageFolderQueryOperations, (void **)&operations );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        hr = IStorageFolderQueryOperations_CreateFolderQueryOverloadDefault( operations, &folders );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        if (SUCCEEDED(hr)) check_weak_reference( NULL, folders, &IID_IStorageFolderQueryResult, TRUE );
    }
    if (FAILED(hr)) goto done;

    hr = IStorageFolderQueryOperations_IsCommonFileQuerySupported( operations, CommonFileQuery_DefaultQuery, &supported );
    ok( hr == S_OK && supported, "got hr %#lx, supported %d.\n", hr, supported );
    hr = IStorageFolderQueryOperations_IsCommonFileQuerySupported( operations, CommonFileQuery_OrderByDate, &supported );
    ok( hr == S_OK && !supported, "got hr %#lx, supported %d.\n", hr, supported );
    hr = IStorageFolderQueryOperations_IsCommonFolderQuerySupported( operations, CommonFolderQuery_GroupByType, &supported );
    ok( hr == S_OK && !supported, "got hr %#lx, supported %d.\n", hr, supported );
    hr = IStorageFolderQueryOperations_GetIndexedStateAsync( operations, &state_operation );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    wait_async( state_operation );
    hr = IAsyncOperation_IndexedState_GetResults( state_operation, &state );
    ok( hr == S_OK && state == IndexedState_NotIndexed, "got hr %#lx, state %d.\n", hr, state );
    IAsyncOperation_IndexedState_Release( state_operation );

    {
        IAsyncOperation_IVectorView_StorageFile *file_operation;
        IAsyncOperation_IVectorView_StorageFolder *folder_operation;
        IAsyncOperation_IVectorView_IStorageItem *item_operation;

        hr = IStorageFolderQueryOperations_GetFilesAsync( operations, CommonFileQuery_DefaultQuery, 0, 100, &file_operation );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        names = file_names( file_operation, &hr );
        ok( hr == S_OK && !wcscmp( names, L"a.txt,b.txt,C.log" ), "got hr %#lx, %s.\n", hr, debugstr_w( names ) );
        hr = IStorageFolderQueryOperations_GetFilesAsync( operations, CommonFileQuery_DefaultQuery, 1, 2, &file_operation );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        names = file_names( file_operation, &hr );
        ok( hr == S_OK && !wcscmp( names, L"b.txt,C.log" ), "got hr %#lx, %s.\n", hr, debugstr_w( names ) );
        hr = IStorageFolderQueryOperations_GetFilesAsync( operations, CommonFileQuery_DefaultQuery, 5, 2, &file_operation );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        names = file_names( file_operation, &hr );
        ok( hr == S_OK && !*names, "got hr %#lx, %s.\n", hr, debugstr_w( names ) );
        hr = IStorageFolderQueryOperations_GetFilesAsync( operations, CommonFileQuery_OrderByName, 0, 100, &file_operation );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        names = file_names( file_operation, &hr );
        ok( hr == S_OK && !wcscmp( names, L"a.txt,b.txt,C.log,d.txt,e.log" ), "got hr %#lx, %s.\n", hr, debugstr_w( names ) );
        hr = IStorageFolderQueryOperations_GetFilesAsync( operations, CommonFileQuery_OrderByDate, 0, 100, &file_operation );
        ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
        if (SUCCEEDED(hr)) IAsyncOperation_IVectorView_StorageFile_Release( file_operation );

        hr = IStorageFolderQueryOperations_GetFoldersAsync( operations, CommonFolderQuery_DefaultQuery, 0, 100, &folder_operation );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        names = folder_names( folder_operation, &hr );
        ok( hr == S_OK && !wcscmp( names, L"empty,sub" ), "got hr %#lx, %s.\n", hr, debugstr_w( names ) );
        hr = IStorageFolderQueryOperations_GetFoldersAsync( operations, CommonFolderQuery_GroupByType, 0, 100, &folder_operation );
        ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
        if (SUCCEEDED(hr)) IAsyncOperation_IVectorView_StorageFolder_Release( folder_operation );

        hr = IStorageFolderQueryOperations_GetItemsAsync( operations, 0, 100, &item_operation );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        names = item_names( item_operation, &hr );
        ok( hr == S_OK && !wcscmp( names, L"empty,sub,a.txt,b.txt,C.log" ), "got hr %#lx, %s.\n", hr, debugstr_w( names ) );
        hr = IStorageFolderQueryOperations_GetItemsAsync( operations, 1, 2, &item_operation );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        names = item_names( item_operation, &hr );
        ok( hr == S_OK && !wcscmp( names, L"sub,a.txt" ), "got hr %#lx, %s.\n", hr, debugstr_w( names ) );

        /* sorting and filters */
        hr = IActivationFactory_ActivateInstance( factory, &object );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        IInspectable_QueryInterface( object, &IID_IQueryOptions, (void **)&options );
        IInspectable_Release( object );
        set_single_sort( options, L"System.Size", FALSE );
        hr = IStorageFolderQueryOperations_CreateFileQueryWithOptions( operations, options, &files );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = IStorageFileQueryResult_GetFilesAsyncDefaultStartAndCount( files, &file_operation );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        names = file_names( file_operation, &hr );
        ok( hr == S_OK && !wcscmp( names, L"a.txt,C.log,b.txt" ), "got hr %#lx, %s.\n", hr, debugstr_w( names ) );
        hr = IStorageFileQueryResult_GetRuntimeClassName( files, &str );
        ok( hr == S_OK && hstring_equals( str, L"Windows.Storage.Search.StorageFileQueryResult" ), "got hr %#lx.\n", hr );
        WindowsDeleteString( str );
        check_weak_reference( NULL, files, &IID_IStorageQueryResultBase, TRUE );

        set_single_sort( options, L"System.FileName", FALSE );
        hr = IStorageFolderQueryOperations_AreQueryOptionsSupported( operations, options, &supported );
        ok( hr == S_OK && !supported, "got hr %#lx, supported %d.\n", hr, supported );
        /* an unsupported query is made, and fails when it is read */
        hr = IStorageFolderQueryOperations_CreateFileQueryWithOptions( operations, options, &files );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        if (SUCCEEDED(hr))
        {
            IStorageFileQueryResult_QueryInterface( files, &IID_IStorageQueryResultBase, (void **)&base );
            hr = IStorageFileQueryResult_GetFilesAsyncDefaultStartAndCount( files, &file_operation );
            ok( hr == S_OK, "got hr %#lx.\n", hr );
            if (SUCCEEDED(hr))
            {
                ok( !wait_async( file_operation ), "the operation completed.\n" );
                check_async_info( file_operation, Error, E_INVALIDARG );
                names = file_names( file_operation, &hr );
                ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
            }
            hr = IStorageQueryResultBase_GetItemCountAsync( base, &count_operation );
            ok( hr == S_OK, "got hr %#lx.\n", hr );
            if (SUCCEEDED(hr))
            {
                uint32_result( count_operation, &hr );
                ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
            }
            IStorageQueryResultBase_Release( base );
            IStorageFileQueryResult_Release( files );
        }
        hr = IStorageFolderQueryOperations_CreateItemQuery( operations, &items );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        if (SUCCEEDED(hr))
        {
            IStorageItemQueryResult_QueryInterface( items, &IID_IStorageQueryResultBase, (void **)&base );
            hr = IStorageQueryResultBase_ApplyNewQueryOptions( base, options );
            ok( hr == S_OK, "got hr %#lx.\n", hr );
            IStorageQueryResultBase_Release( base );
            check_weak_reference( NULL, items, &IID_IStorageItemQueryResult, TRUE );
        }
        hr = IStorageFolderQueryOperations_CreateFileQuery( operations, CommonFileQuery_OrderByDate, &files );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        if (SUCCEEDED(hr)) IStorageFileQueryResult_Release( files );
        set_single_sort( options, L"System.ItemNameDisplay", TRUE );

        WindowsCreateString( L"a", 1, &str );
        IQueryOptions_put_UserSearchFilter( options, str );
        WindowsDeleteString( str );
        hr = IStorageFolderQueryOperations_CreateFileQueryWithOptions( operations, options, &files );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = IStorageFileQueryResult_GetFilesAsyncDefaultStartAndCount( files, &file_operation );
        names = file_names( file_operation, &hr );
        ok( hr == S_OK && !wcscmp( names, L"a.txt" ), "got hr %#lx, %s.\n", hr, debugstr_w( names ) );
        IStorageFileQueryResult_Release( files );
        IQueryOptions_put_UserSearchFilter( options, NULL );

        WindowsCreateString( L"System.FileName:~<\"b\"", 21, &str );
        IQueryOptions_put_ApplicationSearchFilter( options, str );
        WindowsDeleteString( str );
        hr = IStorageFolderQueryOperations_CreateFileQueryWithOptions( operations, options, &files );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = IStorageFileQueryResult_GetFilesAsyncDefaultStartAndCount( files, &file_operation );
        names = file_names( file_operation, &hr );
        ok( hr == S_OK && !wcscmp( names, L"b.txt" ), "got hr %#lx, %s.\n", hr, debugstr_w( names ) );
        IStorageFileQueryResult_Release( files );
        IQueryOptions_Release( options );

        hr = IStorageFolderQueryOperations_CreateFileQueryWithOptions( operations, NULL, &files );
        ok( hr == E_POINTER, "got hr %#lx.\n", hr );

        /* a deep query of text files: a result, its count, its options and events */
        WindowsCreateString( L".txt", 4, &str );
        hr = IQueryOptionsFactory_CreateCommonFileQuery( options_factory, CommonFileQuery_OrderByName, NULL, &options );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        IQueryOptions_get_FileTypeFilter( options, &types );
        IVector_HSTRING_Append( types, str );
        IVector_HSTRING_Release( types );
        WindowsDeleteString( str );

        hr = IStorageFolderQueryOperations_CreateItemQuery( operations, &items );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = IStorageItemQueryResult_QueryInterface( items, &IID_IStorageQueryResultBase, (void **)&base );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = IStorageQueryResultBase_add_OptionsChanged( base, &handler.iface, &token );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = IStorageQueryResultBase_ApplyNewQueryOptions( base, options );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ok( handler.invoked == 1, "OptionsChanged raised %ld times.\n", handler.invoked );
        IStorageQueryResultBase_remove_OptionsChanged( base, token );
        hr = IStorageQueryResultBase_ApplyNewQueryOptions( base, NULL );
        ok( hr == E_POINTER, "got hr %#lx.\n", hr );
        IQueryOptions_Release( options );

        hr = IStorageItemQueryResult_GetItemsAsyncDefaultStartAndCount( items, &item_operation );
        names = item_names( item_operation, &hr );
        ok( hr == S_OK && !wcscmp( names, L"empty,inner,sub,a.txt,b.txt,d.txt" ), "got hr %#lx, %s.\n", hr, debugstr_w( names ) );
        hr = IStorageQueryResultBase_GetItemCountAsync( base, &count_operation );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        value = uint32_result( count_operation, &hr );
        ok( hr == S_OK && value == 6, "got hr %#lx, count %u.\n", hr, value );

        hr = IStorageQueryResultBase_GetCurrentQueryOptions( base, &current );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = IStorageQueryResultBase_GetCurrentQueryOptions( base, &current2 );
        ok( hr == S_OK && current != current2, "got hr %#lx, the same options.\n", hr );
        IQueryOptions_get_FolderDepth( current, &depth );
        ok( depth == FolderDepth_Deep, "got depth %d.\n", depth );
        IQueryOptions_Release( current );
        IQueryOptions_Release( current2 );

        /* FindStartIndexAsync on the files a.txt, b.txt, C.log */
        if (SUCCEEDED(get_activation_factory( L"Windows.Foundation.PropertyValue", &value_factory )))
        {
            IActivationFactory_QueryInterface( value_factory, &IID_IPropertyValueStatics, (void **)&values );
            IActivationFactory_Release( value_factory );
        }
        if (values && SUCCEEDED(IStorageFolderQueryOperations_CreateFileQuery( operations, CommonFileQuery_DefaultQuery, &files )))
        {
            static const struct { const WCHAR *value; UINT32 index; } finds[] =
            {
                { L"b", 1 }, { L"zz", ~0u }, { L"bb", 2 }, { L"B", 2 }, { L"c.log", ~0u },
            };
            IStorageQueryResultBase *file_base;
            IInspectable *boxed;
            unsigned int i;

            IStorageFileQueryResult_QueryInterface( files, &IID_IStorageQueryResultBase, (void **)&file_base );
            for (i = 0; i < ARRAY_SIZE(finds); i++)
            {
                WindowsCreateString( finds[i].value, wcslen( finds[i].value ), &str );
                IPropertyValueStatics_CreateString( values, str, &boxed );
                WindowsDeleteString( str );
                hr = IStorageQueryResultBase_FindStartIndexAsync( file_base, boxed, &count_operation );
                ok( hr == S_OK, "got hr %#lx.\n", hr );
                value = uint32_result( count_operation, &hr );
                ok( hr == S_OK && value == finds[i].index, "%s: got hr %#lx, index %#x.\n",
                    debugstr_w( finds[i].value ), hr, value );
                IInspectable_Release( boxed );
            }
            IStorageQueryResultBase_Release( file_base );
            IStorageFileQueryResult_Release( files );
        }
        if (values) IPropertyValueStatics_Release( values );

        handler.invoked = 0;
        handler.event = CreateEventW( NULL, FALSE, FALSE, NULL );
        hr = IStorageQueryResultBase_add_ContentsChanged( base, &handler.iface, &token );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        create_test_file( path, L"f.txt", 1 );
        ok( !WaitForSingleObject( handler.event, 5000 ), "ContentsChanged not raised.\n" );
        Sleep( 500 );
        ok( handler.invoked == 1, "ContentsChanged raised %ld times.\n", handler.invoked );
        hr = IStorageQueryResultBase_remove_ContentsChanged( base, token );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        Sleep( 200 );
        CloseHandle( handler.event );
        handler.event = NULL;

        IStorageQueryResultBase_Release( base );
        IStorageItemQueryResult_Release( items );

        /* a result released while ContentsChanged still has a handler releases it and raises the event no more */
        hr = IStorageFolderQueryOperations_CreateFileQuery( operations, CommonFileQuery_DefaultQuery, &files );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        if (SUCCEEDED(hr))
        {
            IStorageFileQueryResult_QueryInterface( files, &IID_IStorageQueryResultBase, (void **)&base );
            hr = IStorageFileQueryResult_GetFilesAsyncDefaultStartAndCount( files, &file_operation );
            names = file_names( file_operation, &hr );
            handler.invoked = 0;
            handler.ref = 1;
            handler.event = CreateEventW( NULL, FALSE, FALSE, NULL );
            hr = IStorageQueryResultBase_add_ContentsChanged( base, &handler.iface, &token );
            ok( hr == S_OK, "got hr %#lx.\n", hr );
            ok( handler.ref == 2, "got handler ref %ld.\n", handler.ref );
            IStorageQueryResultBase_Release( base );
            IStorageFileQueryResult_Release( files );
            Sleep( 200 );
            ok( handler.ref == 1, "got handler ref %ld.\n", handler.ref );
            create_test_file( path, L"g.txt", 1 );
            WaitForSingleObject( handler.event, 2000 );
            Sleep( 300 );
            ok( !handler.invoked, "ContentsChanged raised %ld times after the result was released.\n", handler.invoked );
            CloseHandle( handler.event );
            handler.event = NULL;
        }
    }

done:
    if (operations) IStorageFolderQueryOperations_Release( operations );
    if (folder) IStorageItem_Release( folder );
    if (options_factory) IQueryOptionsFactory_Release( options_factory );
    IActivationFactory_Release( factory );
    remove_tree( path );
}

/* the entries one after the other with GetMany, which goes on where it was */
static void check_entry_iterator( IVectorView_AccessListEntry *entries, UINT32 size )
{
    IIterable_AccessListEntry *iterable;
    IIterator_AccessListEntry *iterator;
    AccessListEntry entry, expected;
    UINT32 i, count;
    boolean value;
    INT32 order;
    HRESULT hr;

    hr = IVectorView_AccessListEntry_QueryInterface( entries, &IID_IIterable_AccessListEntry, (void **)&iterable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IIterable_AccessListEntry_First( iterable, &iterator );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    for (i = 0; i < size; i++)
    {
        count = 0xdeadbeef;
        hr = IIterator_AccessListEntry_GetMany( iterator, 1, &entry, &count );
        ok( hr == S_OK && count == 1, "%u: got hr %#lx, count %u.\n", i, hr, count );
        if (FAILED(hr) || count != 1) break;
        hr = IVectorView_AccessListEntry_GetAt( entries, i, &expected );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        order = -1;
        WindowsCompareStringOrdinal( entry.Token, expected.Token, &order );
        ok( !order, "%u: got token %s, not %s.\n", i, debugstr_w( WindowsGetStringRawBuffer( entry.Token, NULL ) ),
            debugstr_w( WindowsGetStringRawBuffer( expected.Token, NULL ) ) );
        WindowsDeleteString( entry.Token );
        WindowsDeleteString( entry.Metadata );
        WindowsDeleteString( expected.Token );
        WindowsDeleteString( expected.Metadata );
    }
    count = 0xdeadbeef;
    hr = IIterator_AccessListEntry_GetMany( iterator, 1, &entry, &count );
    ok( hr == S_OK && !count, "at the end: got hr %#lx, count %u.\n", hr, count );
    hr = IIterator_AccessListEntry_get_HasCurrent( iterator, &value );
    ok( hr == S_OK && !value, "at the end: got hr %#lx, value %d.\n", hr, value );
    IIterator_AccessListEntry_Release( iterator );
    IIterable_AccessListEntry_Release( iterable );
}

/* the tokens of an access list's entries, in order, joined by spaces */
static void get_entry_tokens( IStorageItemAccessList *list, WCHAR *out, UINT32 *count )
{
    IVectorView_AccessListEntry *entries;
    AccessListEntry entry;
    UINT32 i, size = 0;
    HRESULT hr;

    *out = 0;
    *count = 0;
    hr = IStorageItemAccessList_get_Entries( list, &entries );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (FAILED(hr)) return;
    IVectorView_AccessListEntry_get_Size( entries, &size );
    for (i = 0; i < size; i++)
    {
        hr = IVectorView_AccessListEntry_GetAt( entries, i, &entry );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        if (FAILED(hr)) continue;
        if (i) wcscat( out, L" " );
        wcscat( out, WindowsGetStringRawBuffer( entry.Token, NULL ) );
        WindowsDeleteString( entry.Token );
        WindowsDeleteString( entry.Metadata );
    }
    *count = size;
    check_entry_iterator( entries, size );
    IVectorView_AccessListEntry_Release( entries );
}

static void test_AccessCache(void)
{
    static const WCHAR *class_name = L"Windows.Storage.AccessCache.StorageApplicationPermissions";
    IStorageApplicationPermissionsStatics *statics;
    IStorageItemMostRecentlyUsedList *mru;
    IAsyncOperation_StorageFolder *folder_operation;
    IAsyncOperation_IStorageItem *operation;
    IStorageItemAccessList *list, *mru_list;
    IStorageItem *item_a, *item_b, *result;
    IStorageFolder *folder;
    IActivationFactory *factory;
    HSTRING token_a, token_b, metadata, bad_token;
    WCHAR dir_a[MAX_PATH], dir_b[MAX_PATH], tokens[256], expected[256];
    UINT32 max_items, count;
    boolean contains;
    HRESULT hr;

    hr = get_activation_factory( class_name, &factory );
    if (FAILED(hr)) return;
    hr = IActivationFactory_QueryInterface( factory, &IID_IStorageApplicationPermissionsStatics, (void **)&statics );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IActivationFactory_Release( factory );

    if (!create_temp_dir( L"wac", dir_a ) || !create_temp_dir( L"wac", dir_b ))
    {
        win_skip( "failed to create temp directories.\n" );
        IStorageApplicationPermissionsStatics_Release( statics );
        return;
    }
    item_a = get_folder_item( dir_a );
    item_b = get_folder_item( dir_b );
    if (!item_a || !item_b) goto done;

    /* the future access list */
    hr = IStorageApplicationPermissionsStatics_get_FutureAccessList( statics, &list );
    ok( hr == S_OK, "get_FutureAccessList returned %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        IStorageItemAccessList_AddRef( list );
        check_weak_reference( factory, list, &IID_IStorageItemAccessList, FALSE );
    }
    if (FAILED(hr)) goto done;
    hr = IStorageItemAccessList_get_MaximumItemsAllowed( list, &max_items );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( max_items == 1000, "got %u.\n", max_items );
    /* Without package identity Windows refuses to change or read the lists; Wine keeps them for unpackaged
     * programs too. The rest is checked with identity on Windows. */
    hr = IStorageItemAccessList_Clear( list );
    if (!is_packaged())
    {
        todo_wine ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
        contains = TRUE;
        WindowsCreateString( L"{00000000-0000-0000-0000-000000000000}", 38, &bad_token );
        hr = IStorageItemAccessList_ContainsItem( list, bad_token, &contains );
        WindowsDeleteString( bad_token );
        ok( hr == S_OK && !contains, "got hr %#lx, contains %d.\n", hr, contains );
        hr = IStorageItemAccessList_Clear( list );
        if (FAILED(hr))
        {
            win_skip( "no package identity.\n" );
            IStorageItemAccessList_Release( list );
            goto done;
        }
    }
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    WindowsCreateString( L"some metadata", 13, &metadata );
    token_a = NULL;
    hr = IStorageItemAccessList_Add( list, item_a, metadata, &token_a );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( WindowsGetStringLen( token_a ) > 0, "got empty token.\n" );
    WindowsDeleteString( metadata );
    contains = FALSE;
    hr = IStorageItemAccessList_ContainsItem( list, token_a, &contains );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( contains, "item not in the list.\n" );
    get_entry_tokens( list, tokens, &count );
    ok( count == 1, "got %u entries.\n", count );
    ok( !wcscmp( tokens, WindowsGetStringRawBuffer( token_a, NULL ) ), "got tokens %s.\n", debugstr_w( tokens ) );

    /* get by token */
    hr = IStorageItemAccessList_GetItemAsync( list, token_a, &operation );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    await_IAsyncOperation_IStorageItem( operation, 5000 );
    check_async_info( operation, Completed, S_OK );
    result = NULL;
    hr = IAsyncOperation_IStorageItem_GetResults( operation, &result );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (result)
    {
        ok( item_has_path( result, dir_a ), "wrong item.\n" );
        IStorageItem_Release( result );
    }
    IAsyncOperation_IStorageItem_Release( operation );
    hr = IStorageItemAccessList_GetFolderAsync( list, token_a, &folder_operation );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    await_IAsyncOperation_StorageFolder( folder_operation, 5000 );
    check_async_info( folder_operation, Completed, S_OK );
    hr = IAsyncOperation_StorageFolder_GetResults( folder_operation, &folder );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (SUCCEEDED(hr)) IStorageFolder_Release( folder );
    IAsyncOperation_StorageFolder_Release( folder_operation );

    /* a token that is not in the list */
    WindowsCreateString( L"{00000000-0000-0000-0000-000000000000}", 38, &bad_token );
    contains = TRUE;
    hr = IStorageItemAccessList_ContainsItem( list, bad_token, &contains );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !contains, "bad token in the list.\n" );
    operation = (void *)0xdeadbeef;
    hr = IStorageItemAccessList_GetItemAsync( list, bad_token, &operation );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    if (SUCCEEDED(hr)) IAsyncOperation_IStorageItem_Release( operation );
    hr = IStorageItemAccessList_Remove( list, bad_token );
    ok( hr == E_INVALIDARG, "Remove of a bad token returned %#lx.\n", hr );

    /* remove */
    hr = IStorageItemAccessList_Remove( list, token_a );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    contains = TRUE;
    hr = IStorageItemAccessList_ContainsItem( list, token_a, &contains );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !contains, "removed item in the list.\n" );
    get_entry_tokens( list, tokens, &count );
    ok( !count, "got %u entries.\n", count );
    WindowsDeleteString( token_a );
    IStorageItemAccessList_Release( list );

    /* the most recently used list: the newest entry first */
    hr = IStorageApplicationPermissionsStatics_get_MostRecentlyUsedList( statics, &mru );
    ok( hr == S_OK, "get_MostRecentlyUsedList returned %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        hr = IStorageItemMostRecentlyUsedList_QueryInterface( mru, &IID_IStorageItemAccessList, (void **)&mru_list );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = IStorageItemAccessList_get_MaximumItemsAllowed( mru_list, &max_items );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ok( max_items == 25, "got %u.\n", max_items );
        IStorageItemAccessList_Clear( mru_list );
        hr = IStorageItemAccessList_AddOverloadDefaultMetadata( mru_list, item_a, &token_a );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = IStorageItemAccessList_AddOverloadDefaultMetadata( mru_list, item_b, &token_b );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        get_entry_tokens( mru_list, tokens, &count );
        ok( count == 2, "got %u entries.\n", count );
        swprintf( expected, ARRAY_SIZE(expected), L"%s %s", WindowsGetStringRawBuffer( token_b, NULL ),
                WindowsGetStringRawBuffer( token_a, NULL ) );
        ok( !wcscmp( tokens, expected ), "got %s, expected %s.\n", debugstr_w( tokens ), debugstr_w( expected ) );
        /* using an entry again moves it to the front */
        hr = IStorageItemAccessList_AddOrReplaceOverloadDefaultMetadata( mru_list, token_a, item_a );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        get_entry_tokens( mru_list, tokens, &count );
        swprintf( expected, ARRAY_SIZE(expected), L"%s %s", WindowsGetStringRawBuffer( token_a, NULL ),
                WindowsGetStringRawBuffer( token_b, NULL ) );
        ok( !wcscmp( tokens, expected ), "got %s, expected %s.\n", debugstr_w( tokens ), debugstr_w( expected ) );
        hr = IStorageItemAccessList_Clear( mru_list );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        WindowsDeleteString( token_a );
        WindowsDeleteString( token_b );
        IStorageItemAccessList_Release( mru_list );
        check_weak_reference( NULL, mru, &IID_IStorageItemMostRecentlyUsedList, FALSE );
    }
    WindowsDeleteString( bad_token );

done:
    if (item_a) IStorageItem_Release( item_a );
    if (item_b) IStorageItem_Release( item_b );
    RemoveDirectoryW( dir_a );
    RemoveDirectoryW( dir_b );
    IStorageApplicationPermissionsStatics_Release( statics );
}

/* The pictures library (the property and GetFolderAsync) is a library folder, which has no path on Windows; Wine
 * gives the Pictures folder. Saved Pictures is a folder under Pictures (subfolder NULL: Pictures itself). */
static void check_known_folder( IStorageFolder *folder, BOOL library, const WCHAR *subfolder )
{
    WCHAR *pictures, expected[MAX_PATH];
    IStorageItem *item;
    HRESULT hr;

    hr = IStorageFolder_QueryInterface( folder, &IID_IStorageItem, (void **)&item );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (library) todo_wine ok( item_has_path( item, L"" ), "not a library folder.\n" );
    else
    {
        hr = SHGetKnownFolderPath( &FOLDERID_Pictures, 0, NULL, &pictures );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        if (SUCCEEDED(hr))
        {
            swprintf( expected, ARRAY_SIZE(expected), L"%s%s%s", pictures, subfolder ? L"\\" : L"",
                    subfolder ? subfolder : L"" );
            ok( item_has_path( item, expected ), "wrong folder.\n" );
            CoTaskMemFree( pictures );
        }
    }
    IStorageItem_Release( item );
}

static void test_KnownFolders(void)
{
    IAsyncOperation_KnownFoldersAccessStatus *access_operation;
    IKnownFoldersSavedPicturesStatics *saved_pictures_statics;
    IAsyncOperation_StorageFolder *operation;
    IKnownFoldersStatics4 *statics4;
    IKnownFoldersStatics *statics;
    IActivationFactory *factory;
    KnownFoldersAccessStatus status;
    IStorageFolder *folder;
    HRESULT hr;

    hr = get_activation_factory( L"Windows.Storage.KnownFolders", &factory );
    if (FAILED(hr)) return;
    hr = IActivationFactory_QueryInterface( factory, &IID_IKnownFoldersStatics, (void **)&statics );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    hr = IKnownFoldersStatics_get_PicturesLibrary( statics, &folder );
    ok( hr == S_OK, "get_PicturesLibrary returned %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        check_known_folder( folder, TRUE, NULL );
        IStorageFolder_Release( folder );
    }
    IKnownFoldersStatics_Release( statics );

    hr = IActivationFactory_QueryInterface( factory, &IID_IKnownFoldersSavedPicturesStatics,
            (void **)&saved_pictures_statics );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        hr = IKnownFoldersSavedPicturesStatics_get_SavedPictures( saved_pictures_statics, &folder );
        ok( hr == S_OK, "get_SavedPictures returned %#lx.\n", hr );
        if (SUCCEEDED(hr))
        {
            check_known_folder( folder, FALSE, L"Saved Pictures" );
            IStorageFolder_Release( folder );
        }
        IKnownFoldersSavedPicturesStatics_Release( saved_pictures_statics );
    }

    hr = IActivationFactory_QueryInterface( factory, &IID_IKnownFoldersStatics4, (void **)&statics4 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        hr = IKnownFoldersStatics4_RequestAccessAsync( statics4, KnownFolderId_PicturesLibrary, &access_operation );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        await_IAsyncOperation_KnownFoldersAccessStatus( access_operation, 5000 );
        check_async_info( access_operation, Completed, S_OK );
        hr = IAsyncOperation_KnownFoldersAccessStatus_GetResults( access_operation, &status );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ok( status == KnownFoldersAccessStatus_Allowed, "got status %d.\n", status );
        IAsyncOperation_KnownFoldersAccessStatus_Release( access_operation );

        hr = IKnownFoldersStatics4_GetFolderAsync( statics4, KnownFolderId_PicturesLibrary, &operation );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        await_IAsyncOperation_StorageFolder( operation, 5000 );
        check_async_info( operation, Completed, S_OK );
        hr = IAsyncOperation_StorageFolder_GetResults( operation, &folder );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        if (SUCCEEDED(hr))
        {
            check_known_folder( folder, TRUE, NULL );
            IStorageFolder_Release( folder );
        }
        IAsyncOperation_StorageFolder_Release( operation );
        IKnownFoldersStatics4_Release( statics4 );
    }
    IActivationFactory_Release( factory );
}

static IRandomAccessStream *open_file_stream( IFileRandomAccessStreamStatics *statics, const WCHAR *path,
        FileAccessMode mode, StorageOpenOptions options, FileOpenDisposition disposition, BOOL with_options,
        HRESULT expect_hr )
{
    IAsyncOperation_IRandomAccessStream *operation;
    IRandomAccessStream *stream = NULL;
    HSTRING str;
    HRESULT hr;

    WindowsCreateString( path, wcslen( path ), &str );
    if (with_options)
        hr = IFileRandomAccessStreamStatics_OpenWithOptionsAsync( statics, str, mode, options, disposition, &operation );
    else
        hr = IFileRandomAccessStreamStatics_OpenAsync( statics, str, mode, &operation );
    WindowsDeleteString( str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (FAILED(hr)) return NULL;
    await_IAsyncOperation_IRandomAccessStream( operation, 5000 );
    check_async_info( operation, expect_hr == S_OK ? Completed : Error, expect_hr );
    if (expect_hr == S_OK)
    {
        hr = IAsyncOperation_IRandomAccessStream_GetResults( operation, &stream );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
    }
    IAsyncOperation_IRandomAccessStream_Release( operation );
    return stream;
}

static void test_FileRandomAccessStream(void)
{
    IFileRandomAccessStreamStatics *statics;
    IActivationFactory *factory;
    IRandomAccessStream *stream;
    WCHAR dir[MAX_PATH], path[MAX_PATH + 16];
    boolean can_read, can_write;
    UINT64 size;
    HRESULT hr;

    hr = get_activation_factory( L"Windows.Storage.Streams.FileRandomAccessStream", &factory );
    if (FAILED(hr)) return;
    hr = IActivationFactory_QueryInterface( factory, &IID_IFileRandomAccessStreamStatics, (void **)&statics );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IActivationFactory_Release( factory );
    if (FAILED(hr)) return;
    if (!create_temp_dir( L"wfs", dir ))
    {
        win_skip( "failed to create a temp directory.\n" );
        IFileRandomAccessStreamStatics_Release( statics );
        return;
    }
    swprintf( path, ARRAY_SIZE(path), L"%s\\file.bin", dir );

    /* OpenAsync opens existing files only, for reading and for writing */
    stream = open_file_stream( statics, path, FileAccessMode_Read, 0, 0, FALSE,
            HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) );
    ok( !stream, "got a stream.\n" );
    stream = open_file_stream( statics, path, FileAccessMode_ReadWrite, 0, 0, FALSE,
            HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) );
    ok( !stream, "got a stream.\n" );
    ok( GetFileAttributesW( path ) == INVALID_FILE_ATTRIBUTES, "file created.\n" );

    /* CreateNew creates it */
    stream = open_file_stream( statics, path, FileAccessMode_ReadWrite, StorageOpenOptions_None,
            FileOpenDisposition_CreateNew, TRUE, S_OK );
    if (stream)
    {
        ok( GetFileAttributesW( path ) != INVALID_FILE_ATTRIBUTES, "file not created.\n" );
        hr = IRandomAccessStream_get_CanRead( stream, &can_read );
        ok( hr == S_OK && can_read, "got hr %#lx, can_read %d.\n", hr, can_read );
        hr = IRandomAccessStream_get_CanWrite( stream, &can_write );
        ok( hr == S_OK && can_write, "got hr %#lx, can_write %d.\n", hr, can_write );
        hr = IRandomAccessStream_put_Size( stream, 100 );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = IRandomAccessStream_get_Size( stream, &size );
        ok( hr == S_OK && size == 100, "got hr %#lx, size %I64u.\n", hr, size );
        IRandomAccessStream_Release( stream );
    }

    /* read only */
    stream = open_file_stream( statics, path, FileAccessMode_Read, 0, 0, FALSE, S_OK );
    if (stream)
    {
        hr = IRandomAccessStream_get_Size( stream, &size );
        ok( hr == S_OK && size == 100, "got hr %#lx, size %I64u.\n", hr, size );
        hr = IRandomAccessStream_get_CanWrite( stream, &can_write );
        ok( hr == S_OK && !can_write, "got hr %#lx, can_write %d.\n", hr, can_write );
        IRandomAccessStream_Release( stream );
    }

    /* the other dispositions */
    stream = open_file_stream( statics, path, FileAccessMode_ReadWrite, StorageOpenOptions_None,
            FileOpenDisposition_CreateNew, TRUE, HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS) );
    ok( !stream, "got a stream.\n" );
    stream = open_file_stream( statics, path, FileAccessMode_ReadWrite, StorageOpenOptions_None,
            FileOpenDisposition_TruncateExisting, TRUE, S_OK );
    if (stream)
    {
        hr = IRandomAccessStream_get_Size( stream, &size );
        ok( hr == S_OK && !size, "got hr %#lx, size %I64u.\n", hr, size );
        IRandomAccessStream_Release( stream );
    }

    DeleteFileW( path );
    RemoveDirectoryW( dir );
    IFileRandomAccessStreamStatics_Release( statics );
}

/* Windows.Storage.IStorageItemProperties, which the headers of Wine do not declare yet */
DEFINE_GUID( IID_IStorageItemProperties_test, 0x86664478, 0x8029, 0x46fe, 0xa7, 0x89, 0x1c, 0x2f, 0x3e, 0x2f, 0xfb, 0x5c );
typedef struct item_properties { const struct item_properties_vtbl *lpVtbl; } item_properties;
struct item_properties_vtbl
{
    HRESULT (WINAPI *QueryInterface)( item_properties *iface, REFIID iid, void **out );
    ULONG (WINAPI *AddRef)( item_properties *iface );
    ULONG (WINAPI *Release)( item_properties *iface );
    HRESULT (WINAPI *GetIids)( item_properties *iface, ULONG *count, IID **iids );
    HRESULT (WINAPI *GetRuntimeClassName)( item_properties *iface, HSTRING *name );
    HRESULT (WINAPI *GetTrustLevel)( item_properties *iface, TrustLevel *level );
    HRESULT (WINAPI *GetThumbnailAsyncOverloadDefaultSizeDefaultOptions)( item_properties *iface, INT32 mode,
            IAsyncOperation_StorageItemThumbnail **operation );
    HRESULT (WINAPI *GetThumbnailAsyncOverloadDefaultOptions)( item_properties *iface, INT32 mode, UINT32 size,
            IAsyncOperation_StorageItemThumbnail **operation );
    HRESULT (WINAPI *GetThumbnailAsync)( item_properties *iface, INT32 mode, UINT32 size, UINT32 options,
            IAsyncOperation_StorageItemThumbnail **operation );
};

#define BMP_HEADERS 150

/* overload: 0 mode only, 1 mode and size, 2 all; *call_hr: the hr of the call itself */
static IRandomAccessStreamWithContentType *get_thumbnail( IStorageItem *item, int overload, INT32 mode, UINT32 size,
                                                          UINT32 options, HRESULT *call_hr, HRESULT *hr )
{
    IAsyncOperation_StorageItemThumbnail *operation = NULL;
    IRandomAccessStreamWithContentType *thumbnail = NULL;
    item_properties *properties;

    *hr = IStorageItem_QueryInterface( item, &IID_IStorageItemProperties_test, (void **)&properties );
    ok( *hr == S_OK, "got hr %#lx.\n", *hr );
    *call_hr = *hr;
    if (FAILED(*hr)) return NULL;
    if (overload == 0) *call_hr = properties->lpVtbl->GetThumbnailAsyncOverloadDefaultSizeDefaultOptions( properties, mode, &operation );
    else if (overload == 1) *call_hr = properties->lpVtbl->GetThumbnailAsyncOverloadDefaultOptions( properties, mode, size, &operation );
    else *call_hr = properties->lpVtbl->GetThumbnailAsync( properties, mode, size, options, &operation );
    properties->lpVtbl->Release( properties );
    *hr = *call_hr;
    if (FAILED(*call_hr)) return NULL;
    wait_async( operation );
    *hr = IAsyncOperation_StorageItemThumbnail_GetResults( operation, &thumbnail );
    IAsyncOperation_StorageItemThumbnail_Release( operation );
    return thumbnail;
}

/* checks a thumbnail of type, width and height; with bmp, also its bytes; releases it */
#define check_thumbnail( a, b, c, d, e ) check_thumbnail_( __LINE__, a, b, c, d, e )
static void check_thumbnail_( int line, IRandomAccessStreamWithContentType *thumbnail, ThumbnailType type,
                              UINT32 width, UINT32 height, BOOL bmp )
{
    IThumbnailProperties *properties;
    IContentTypeProvider *provider;
    IRandomAccessStream *stream;
    IInputStream *input;
    IAsyncOperationWithProgress_IBuffer_UINT32 *read;
    IBufferFactory *buffer_factory;
    IActivationFactory *factory;
    IBuffer *buffer, *result;
    ThumbnailType got_type;
    UINT32 got_width, got_height;
    UINT64 size, position;
    boolean value;
    HSTRING str;
    HRESULT hr;

    ok_(__FILE__, line)( thumbnail != NULL, "no thumbnail.\n" );
    if (!thumbnail) return;
    hr = IRandomAccessStreamWithContentType_GetRuntimeClassName( thumbnail, &str );
    ok_(__FILE__, line)( hr == S_OK && hstring_equals( str, L"Windows.Storage.FileProperties.StorageItemThumbnail" ),
                         "got hr %#lx, class %s.\n", hr, debugstr_w( WindowsGetStringRawBuffer( str, NULL ) ) );
    WindowsDeleteString( str );
    hr = IRandomAccessStreamWithContentType_QueryInterface( thumbnail, &IID_IThumbnailProperties, (void **)&properties );
    ok_(__FILE__, line)( hr == S_OK, "got hr %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        IThumbnailProperties_get_Type( properties, &got_type );
        IThumbnailProperties_get_OriginalWidth( properties, &got_width );
        IThumbnailProperties_get_OriginalHeight( properties, &got_height );
        IThumbnailProperties_get_ReturnedSmallerCachedSize( properties, &value );
        ok_(__FILE__, line)( got_type == type && got_width == width && got_height == height && !value,
                             "got type %d, %ux%u, smaller %d.\n", got_type, got_width, got_height, value );
        IThumbnailProperties_Release( properties );
    }
    hr = IRandomAccessStreamWithContentType_QueryInterface( thumbnail, &IID_IContentTypeProvider, (void **)&provider );
    ok_(__FILE__, line)( hr == S_OK, "got hr %#lx.\n", hr );
    if (bmp && SUCCEEDED(hr))
    {
        hr = IContentTypeProvider_get_ContentType( provider, &str );
        ok_(__FILE__, line)( hr == S_OK && hstring_equals( str, L"image/bmp" ), "got hr %#lx, type %s.\n", hr,
                             debugstr_w( WindowsGetStringRawBuffer( str, NULL ) ) );
        WindowsDeleteString( str );
    }
    if (SUCCEEDED(hr)) IContentTypeProvider_Release( provider );

    IRandomAccessStreamWithContentType_QueryInterface( thumbnail, &IID_IRandomAccessStream, (void **)&stream );
    IRandomAccessStream_get_Size( stream, &size );
    IRandomAccessStream_get_Position( stream, &position );
    IRandomAccessStream_get_CanWrite( stream, &value );
    ok_(__FILE__, line)( !position && !value, "got position %I64u, can write %d.\n", position, value );
    if (bmp)
    {
        ok_(__FILE__, line)( size == BMP_HEADERS + (UINT64)width * height * 4, "got size %I64u.\n", size );
        get_activation_factory( L"Windows.Storage.Streams.Buffer", &factory );
        IActivationFactory_QueryInterface( factory, &IID_IBufferFactory, (void **)&buffer_factory );
        IBufferFactory_Create( buffer_factory, BMP_HEADERS, &buffer );
        IRandomAccessStream_QueryInterface( stream, &IID_IInputStream, (void **)&input );
        hr = IInputStream_ReadAsync( input, buffer, BMP_HEADERS, InputStreamOptions_None, &read );
        ok_(__FILE__, line)( hr == S_OK, "got hr %#lx.\n", hr );
        if (SUCCEEDED(hr))
        {
            wait_async( read );
            hr = IAsyncOperationWithProgress_IBuffer_UINT32_GetResults( read, &result );
            ok_(__FILE__, line)( hr == S_OK, "got hr %#lx.\n", hr );
            if (SUCCEEDED(hr))
            {
                const BYTE *bytes = buffer_get_data( result );
                const BITMAPFILEHEADER *file = (const BITMAPFILEHEADER *)bytes;
                const BITMAPV5HEADER *info = (const BITMAPV5HEADER *)(file + 1);
                const DWORD *masks = (const DWORD *)(info + 1);

                ok_(__FILE__, line)( file->bfType == 0x4d42 && file->bfSize == size && file->bfOffBits == BMP_HEADERS &&
                                     info->bV5Size == sizeof(*info) && info->bV5Width == width &&
                                     info->bV5Height == height && info->bV5BitCount == 32 &&
                                     info->bV5Compression == BI_BITFIELDS && info->bV5AlphaMask == 0xff000000 &&
                                     info->bV5RedMask == 0xff0000 && info->bV5GreenMask == 0xff00 &&
                                     info->bV5BlueMask == 0xff && info->bV5CSType == LCS_WINDOWS_COLOR_SPACE &&
                                     masks[0] == 0xff && masks[1] == 0xff00 && masks[2] == 0xff0000,
                                     "got bitmap %#x %lu %lu, header %lu %ldx%ld, bpp %u, compression %lu, cs %#lx.\n",
                                     file->bfType, file->bfSize, file->bfOffBits, info->bV5Size, info->bV5Width,
                                     info->bV5Height, info->bV5BitCount, info->bV5Compression, info->bV5CSType );
                IBuffer_Release( result );
            }
            IAsyncOperationWithProgress_IBuffer_UINT32_Release( read );
        }
        IRandomAccessStream_get_Position( stream, &position );
        ok_(__FILE__, line)( position == BMP_HEADERS, "got position %I64u.\n", position );
        IInputStream_Release( input );
        IBuffer_Release( buffer );
        IBufferFactory_Release( buffer_factory );
        IActivationFactory_Release( factory );
    }
    IRandomAccessStream_Release( stream );
    IRandomAccessStreamWithContentType_Release( thumbnail );
}

/* a 300x200 red bitmap of 24 bits */
static void create_test_bitmap( const WCHAR *folder, const WCHAR *name )
{
    BITMAPFILEHEADER file = { .bfType = 0x4d42 };
    BITMAPINFOHEADER info = { .biSize = sizeof(info), .biWidth = 300, .biHeight = 200, .biPlanes = 1, .biBitCount = 24 };
    WCHAR path[MAX_PATH];
    BYTE row[900];
    HANDLE handle;
    DWORD written;
    int i;

    file.bfOffBits = sizeof(file) + sizeof(info);
    file.bfSize = file.bfOffBits + sizeof(row) * 200;
    for (i = 0; i < 300; i++) { row[i * 3] = 0; row[i * 3 + 1] = 0; row[i * 3 + 2] = 0xff; }
    swprintf( path, ARRAY_SIZE(path), L"%s\\%s", folder, name );
    handle = CreateFileW( path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL );
    ok( handle != INVALID_HANDLE_VALUE, "CreateFileW %s failed, error %lu.\n", debugstr_w( path ), GetLastError() );
    WriteFile( handle, &file, sizeof(file), &written, NULL );
    WriteFile( handle, &info, sizeof(info), &written, NULL );
    for (i = 0; i < 200; i++) WriteFile( handle, row, sizeof(row), &written, NULL );
    CloseHandle( handle );
}

/* StorageFile and StorageFolder GetThumbnailAsync, as Windows 11 answered */
static void test_StorageItemThumbnail(void)
{
    IStorageItem *folder, *text, *sub, *empty, *picture, *gone;
    IRandomAccessStreamWithContentType *thumbnail;
    IRandomAccessStream *stream, *clone;
    IOutputStream *output;
    IAsyncOperationWithProgress_UINT32_UINT32 *write;
    IClosable *closable;
    WCHAR path[MAX_PATH], child[MAX_PATH];
    HRESULT hr, call_hr;
    UINT64 size;
    HSTRING str;

    if (!create_temp_dir( L"th", path ))
    {
        skip( "no temp directory.\n" );
        return;
    }
    create_test_file( path, L"t.txt", 5 );
    create_test_file( path, L"e.bmp", 0 );
    create_test_file( path, L"g.txt", 5 );
    create_test_bitmap( path, L"p.bmp" );
    swprintf( child, ARRAY_SIZE(child), L"%s\\sub", path );
    CreateDirectoryW( child, NULL );

    if (!(folder = get_folder_item( path ))) goto done;
    text = get_child_item( folder, L"t.txt" );
    empty = get_child_item( folder, L"e.bmp" );
    picture = get_child_item( folder, L"p.bmp" );
    gone = get_child_item( folder, L"g.txt" );
    sub = get_child_item( folder, L"sub" );
    if (!text || !empty || !picture || !gone || !sub) goto release;

    /* an icon, square, of the size of the mode or the size asked */
    thumbnail = get_thumbnail( text, 0, ThumbnailMode_ListView, 0, 0, &call_hr, &hr );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_thumbnail( thumbnail, ThumbnailType_Icon, 40, 40, TRUE );
    thumbnail = get_thumbnail( text, 0, ThumbnailMode_DocumentsView, 0, 0, &call_hr, &hr );
    check_thumbnail( thumbnail, ThumbnailType_Icon, 40, 40, TRUE );
    thumbnail = get_thumbnail( text, 0, ThumbnailMode_MusicView, 0, 0, &call_hr, &hr );
    check_thumbnail( thumbnail, ThumbnailType_Icon, 40, 40, TRUE );
    thumbnail = get_thumbnail( text, 0, ThumbnailMode_PicturesView, 0, 0, &call_hr, &hr );
    check_thumbnail( thumbnail, ThumbnailType_Icon, 190, 190, TRUE );
    thumbnail = get_thumbnail( text, 0, ThumbnailMode_VideosView, 0, 0, &call_hr, &hr );
    check_thumbnail( thumbnail, ThumbnailType_Icon, 190, 190, TRUE );
    thumbnail = get_thumbnail( text, 0, ThumbnailMode_SingleItem, 0, 0, &call_hr, &hr );
    check_thumbnail( thumbnail, ThumbnailType_Icon, 256, 256, TRUE );
    thumbnail = get_thumbnail( text, 1, ThumbnailMode_ListView, 16, 0, &call_hr, &hr );
    check_thumbnail( thumbnail, ThumbnailType_Icon, 16, 16, TRUE );
    thumbnail = get_thumbnail( text, 1, ThumbnailMode_ListView, 1, 0, &call_hr, &hr );
    check_thumbnail( thumbnail, ThumbnailType_Icon, 1, 1, TRUE );
    thumbnail = get_thumbnail( text, 2, ThumbnailMode_SingleItem, 100, ThumbnailOptions_ResizeThumbnail, &call_hr, &hr );
    check_thumbnail( thumbnail, ThumbnailType_Icon, 100, 100, TRUE );
    thumbnail = get_thumbnail( text, 2, ThumbnailMode_SingleItem, 100, ThumbnailOptions_ReturnOnlyIfCached, &call_hr, &hr );
    check_thumbnail( thumbnail, ThumbnailType_Icon, 100, 100, TRUE );
    thumbnail = get_thumbnail( text, 1, ThumbnailMode_ListView, 2000, 0, &call_hr, &hr );
    check_thumbnail( thumbnail, ThumbnailType_Icon, 1600, 1600, TRUE );

    /* invalid arguments */
    thumbnail = get_thumbnail( text, 2, ThumbnailMode_ListView, 2000, ThumbnailOptions_ResizeThumbnail, &call_hr, &hr );
    ok( call_hr == E_INVALIDARG && hr == E_INVALIDARG && !thumbnail, "got call hr %#lx, hr %#lx.\n", call_hr, hr );
    thumbnail = get_thumbnail( text, 2, 6, 100, 0, &call_hr, &hr );
    ok( call_hr == E_INVALIDARG && hr == E_INVALIDARG && !thumbnail, "got call hr %#lx, hr %#lx.\n", call_hr, hr );
    thumbnail = get_thumbnail( text, 2, -1, 100, 0, &call_hr, &hr );
    ok( call_hr == E_INVALIDARG && hr == E_INVALIDARG && !thumbnail, "got call hr %#lx, hr %#lx.\n", call_hr, hr );
    thumbnail = get_thumbnail( text, 2, ThumbnailMode_SingleItem, 100, 8, &call_hr, &hr );
    ok( call_hr == E_INVALIDARG && hr == E_INVALIDARG && !thumbnail, "got call hr %#lx, hr %#lx.\n", call_hr, hr );

    /* a folder has no thumbnail in the pictures and videos views */
    thumbnail = get_thumbnail( sub, 0, ThumbnailMode_ListView, 0, 0, &call_hr, &hr );
    check_thumbnail( thumbnail, ThumbnailType_Icon, 40, 40, TRUE );
    thumbnail = get_thumbnail( sub, 0, ThumbnailMode_MusicView, 0, 0, &call_hr, &hr );
    check_thumbnail( thumbnail, ThumbnailType_Icon, 40, 40, TRUE );
    thumbnail = get_thumbnail( sub, 0, ThumbnailMode_SingleItem, 0, 0, &call_hr, &hr );
    check_thumbnail( thumbnail, ThumbnailType_Icon, 256, 256, TRUE );
    thumbnail = get_thumbnail( sub, 0, ThumbnailMode_PicturesView, 0, 0, &call_hr, &hr );
    ok( hr == S_OK && !thumbnail, "got hr %#lx, thumbnail %p.\n", hr, thumbnail );
    thumbnail = get_thumbnail( sub, 0, ThumbnailMode_VideosView, 0, 0, &call_hr, &hr );
    ok( hr == S_OK && !thumbnail, "got hr %#lx, thumbnail %p.\n", hr, thumbnail );

    /* a picture that cannot be read: no thumbnail, but the icon for a single item */
    thumbnail = get_thumbnail( empty, 0, ThumbnailMode_ListView, 0, 0, &call_hr, &hr );
    ok( hr == S_OK && !thumbnail, "got hr %#lx, thumbnail %p.\n", hr, thumbnail );
    thumbnail = get_thumbnail( empty, 0, ThumbnailMode_PicturesView, 0, 0, &call_hr, &hr );
    ok( hr == S_OK && !thumbnail, "got hr %#lx, thumbnail %p.\n", hr, thumbnail );
    thumbnail = get_thumbnail( empty, 0, ThumbnailMode_SingleItem, 0, 0, &call_hr, &hr );
    check_thumbnail( thumbnail, ThumbnailType_Icon, 256, 256, TRUE );

    /* a picture: scaled into the size, not enlarged without ResizeThumbnail */
    thumbnail = get_thumbnail( picture, 2, ThumbnailMode_SingleItem, 64, ThumbnailOptions_ResizeThumbnail, &call_hr, &hr );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_thumbnail( thumbnail, ThumbnailType_Image, 64, 43, FALSE );
    thumbnail = get_thumbnail( picture, 1, ThumbnailMode_SingleItem, 1000, 0, &call_hr, &hr );
    check_thumbnail( thumbnail, ThumbnailType_Image, 300, 200, FALSE );
    thumbnail = get_thumbnail( picture, 0, ThumbnailMode_SingleItem, 0, 0, &call_hr, &hr );
    check_thumbnail( thumbnail, ThumbnailType_Image, 256, 171, FALSE );
    thumbnail = get_thumbnail( picture, 0, ThumbnailMode_MusicView, 0, 0, &call_hr, &hr );
    check_thumbnail( thumbnail, ThumbnailType_Image, 40, 40, FALSE );

    /* the stream: read-only, cloned as a thumbnail */
    thumbnail = get_thumbnail( text, 1, ThumbnailMode_ListView, 16, 0, &call_hr, &hr );
    ok( thumbnail != NULL, "no thumbnail, hr %#lx.\n", hr );
    if (thumbnail)
    {
        IRandomAccessStreamWithContentType_QueryInterface( thumbnail, &IID_IRandomAccessStream, (void **)&stream );
        hr = IRandomAccessStream_CloneStream( stream, &clone );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        if (SUCCEEDED(hr))
        {
            IRandomAccessStream_GetRuntimeClassName( clone, &str );
            ok( hstring_equals( str, L"Windows.Storage.FileProperties.StorageItemThumbnail" ), "got class %s.\n",
                debugstr_w( WindowsGetStringRawBuffer( str, NULL ) ) );
            WindowsDeleteString( str );
            IRandomAccessStream_get_Size( clone, &size );
            ok( size == BMP_HEADERS + 16 * 16 * 4, "got size %I64u.\n", size );
            IRandomAccessStream_Release( clone );
        }
        IRandomAccessStream_QueryInterface( stream, &IID_IOutputStream, (void **)&output );
        hr = IOutputStream_WriteAsync( output, NULL, &write );
        ok( hr == E_POINTER, "got hr %#lx.\n", hr );
        IOutputStream_Release( output );
        hr = IRandomAccessStream_put_Size( stream, 4 );
        ok( hr == STG_E_ACCESSDENIED, "got hr %#lx.\n", hr );
        IRandomAccessStream_QueryInterface( stream, &IID_IClosable, (void **)&closable );
        hr = IClosable_Close( closable );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = IRandomAccessStream_get_Size( stream, &size );
        ok( hr == RO_E_CLOSED, "got hr %#lx.\n", hr );
        IClosable_Release( closable );
        IRandomAccessStream_Release( stream );
        IRandomAccessStreamWithContentType_Release( thumbnail );
    }

    /* a file that is gone still has the icon of its kind */
    swprintf( child, ARRAY_SIZE(child), L"%s\\g.txt", path );
    DeleteFileW( child );
    thumbnail = get_thumbnail( gone, 0, ThumbnailMode_ListView, 0, 0, &call_hr, &hr );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_thumbnail( thumbnail, ThumbnailType_Icon, 40, 40, TRUE );

release:
    if (text) IStorageItem_Release( text );
    if (empty) IStorageItem_Release( empty );
    if (picture) IStorageItem_Release( picture );
    if (gone) IStorageItem_Release( gone );
    if (sub) IStorageItem_Release( sub );
    IStorageItem_Release( folder );
done:
    remove_tree( path );
}

/* the pickers' dialogs are answered by a thread of the test: Windows 11 shows them in PickerHost.exe, Wine in this
 * process; either way they belong to the window given with IInitializeWithWindow */
static HWND picker_owner;
static WCHAR picker_answer[2 * MAX_PATH];  /* empty: cancel */
static HANDLE picker_stop;
static LONG picker_dialogs;
static BOOL picker_stuck;

static BOOL CALLBACK find_name_box( HWND hwnd, LPARAM param )
{
    int id = GetDlgCtrlID( hwnd );
    WCHAR name[64];
    HWND edit = hwnd;

    if (id != 0x47c && id != 0x3e9 && id != 0x480) return TRUE;
    GetClassNameW( hwnd, name, ARRAY_SIZE(name) );
    if (!wcscmp( name, L"ComboBoxEx32" )) edit = FindWindowExW( FindWindowExW( hwnd, 0, L"ComboBox", NULL ), 0, L"Edit", NULL );
    else if (!wcscmp( name, L"ComboBox" )) edit = FindWindowExW( hwnd, 0, L"Edit", NULL );
    else if (wcscmp( name, L"Edit" )) return TRUE;
    if (!edit || !IsWindowVisible( edit )) return TRUE;
    *(HWND *)param = edit;
    return FALSE;
}

static BOOL CALLBACK find_picker_dialog( HWND hwnd, LPARAM param )
{
    WCHAR name[64];

    GetClassNameW( hwnd, name, ARRAY_SIZE(name) );
    if (GetWindow( hwnd, GW_OWNER ) != picker_owner || wcscmp( name, L"#32770" ) || !IsWindowVisible( hwnd )) return TRUE;
    *(HWND *)param = hwnd;
    return FALSE;
}

static DWORD WINAPI picker_driver( void *arg )
{
    while (WaitForSingleObject( picker_stop, 50 ))
    {
        HWND dialog = NULL, edit = NULL;
        int i;

        EnumWindows( find_picker_dialog, (LPARAM)&dialog );
        if (!dialog) continue;
        InterlockedIncrement( &picker_dialogs );
        Sleep( 700 );
        if (!picker_answer[0]) PostMessageW( dialog, WM_COMMAND, IDCANCEL, 0 );
        else
        {
            EnumChildWindows( dialog, find_name_box, (LPARAM)&edit );
            if (!edit) PostMessageW( dialog, WM_COMMAND, IDCANCEL, 0 );
            else
            {
                SendMessageW( edit, WM_SETTEXT, 0, (LPARAM)picker_answer );
                Sleep( 300 );
                PostMessageW( dialog, WM_COMMAND, MAKEWPARAM( IDOK, BN_CLICKED ), (LPARAM)GetDlgItem( dialog, IDOK ) );
            }
        }
        for (i = 0; i < 50 && IsWindow( dialog ); i++) Sleep( 100 );
        if (IsWindow( dialog )) PostMessageW( dialog, WM_COMMAND, IDCANCEL, 0 );
        for (i = 0; i < 20 && IsWindow( dialog ); i++) Sleep( 100 );
    }
    return 0;
}

static DWORD WINAPI picker_window_thread( void *arg )
{
    MSG msg;

    picker_owner = CreateWindowExW( 0, L"static", L"picker owner", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 50, 50, 300, 200,
                                    NULL, NULL, NULL, NULL );
    SetEvent( arg );
    while (GetMessageW( &msg, NULL, 0, 0 ))
    {
        TranslateMessage( &msg );
        DispatchMessageW( &msg );
    }
    DestroyWindow( picker_owner );
    return 0;
}

static IInspectable *create_picker( const WCHAR *name, const IID *iid )
{
    IActivationFactory *factory;
    IInspectable *object, *picker = NULL;
    HSTRING class_name;
    HRESULT hr;

    if (FAILED(get_activation_factory( name, &factory ))) return NULL;
    hr = IActivationFactory_ActivateInstance( factory, &object );
    ok( hr == S_OK, "ActivateInstance %s returned %#lx\n", debugstr_w( name ), hr );
    IActivationFactory_Release( factory );
    if (FAILED(hr)) return NULL;
    hr = IInspectable_GetRuntimeClassName( object, &class_name );
    ok( hr == S_OK && hstring_equals( class_name, name ), "got hr %#lx, class %s\n", hr,
        debugstr_w( WindowsGetStringRawBuffer( class_name, NULL ) ) );
    WindowsDeleteString( class_name );
    check_interface( object, &IID_IInitializeWithWindow, FALSE );
    hr = IInspectable_QueryInterface( object, &IID_IAgileObject, (void **)&picker );
    ok( hr == E_NOINTERFACE, "the picker is agile: got hr %#lx\n", hr );
    if (SUCCEEDED(hr)) IInspectable_Release( picker );
    picker = NULL;
    hr = IInspectable_QueryInterface( object, iid, (void **)&picker );
    ok( hr == S_OK, "got hr %#lx\n", hr );
    IInspectable_Release( object );
    return picker;
}

static void bind_picker( void *picker )
{
    IInitializeWithWindow *init;
    HRESULT hr;

    hr = IInspectable_QueryInterface( (IInspectable *)picker, &IID_IInitializeWithWindow, (void **)&init );
    ok( hr == S_OK, "got hr %#lx\n", hr );
    hr = IInitializeWithWindow_Initialize( init, picker_owner );
    ok( hr == S_OK, "Initialize returned %#lx\n", hr );
    IInitializeWithWindow_Release( init );
}

static IVector_HSTRING *string_list( const WCHAR *first, const WCHAR *second )
{
    IVector_HSTRING *vector = NULL;
    IFileOpenPicker *helper;

    /* a plain vector of strings: the filter vector of a picker would check the values */
    if (!(helper = (IFileOpenPicker *)create_picker( L"Windows.Storage.Pickers.FileOpenPicker", &IID_IFileOpenPicker )))
        return NULL;
    IFileOpenPicker_get_FileTypeFilter( helper, &vector );
    IFileOpenPicker_Release( helper );
    if (!vector) return NULL;
    IVector_HSTRING_Clear( vector );
    if (first) { HSTRING s; WindowsCreateString( first, wcslen( first ), &s ); IVector_HSTRING_ReplaceAll( vector, 1, &s ); WindowsDeleteString( s ); }
    if (second) { HSTRING s[2]; WindowsCreateString( first, wcslen( first ), &s[0] ); WindowsCreateString( second, wcslen( second ), &s[1] );
                  IVector_HSTRING_ReplaceAll( vector, 2, s ); WindowsDeleteString( s[0] ); WindowsDeleteString( s[1] ); }
    return vector;
}

static HRESULT insert_choice( IMap_HSTRING_IVector_HSTRING *map, const WCHAR *name, const WCHAR *first, const WCHAR *second )
{
    IVector_HSTRING *list = string_list( first, second );
    boolean replaced;
    HSTRING key;
    HRESULT hr;

    if (!list) return E_FAIL;
    WindowsCreateString( name, wcslen( name ), &key );
    replaced = 0xcc;
    hr = IMap_HSTRING_IVector_HSTRING_Insert( map, key, list, &replaced );
    ok( !replaced, "%s: got replaced %#x\n", debugstr_w( name ), replaced );
    WindowsDeleteString( key );
    IVector_HSTRING_Release( list );
    return hr;
}

/* the path of a picked item, or NULL */
static const WCHAR *picked_path( void *item )
{
    static WCHAR buffer[MAX_PATH];
    IStorageItem *storage_item;
    HSTRING path;

    if (!item) return NULL;
    if (FAILED(IInspectable_QueryInterface( (IInspectable *)item, &IID_IStorageItem, (void **)&storage_item ))) return NULL;
    buffer[0] = 0;
    if (SUCCEEDED(IStorageItem_get_Path( storage_item, &path )))
    {
        lstrcpynW( buffer, WindowsGetStringRawBuffer( path, NULL ), MAX_PATH );
        WindowsDeleteString( path );
    }
    IStorageItem_Release( storage_item );
    return buffer;
}

static void set_answer( const WCHAR *dir, const WCHAR *name )
{
    if (!dir) picker_answer[0] = 0;
    else swprintf( picker_answer, ARRAY_SIZE(picker_answer), L"%s\\%s", dir, name );
}

static void close_picker_dialogs(void)
{
    HWND dialog;
    int i;

    for (i = 0; i < 20; i++)
    {
        dialog = NULL;
        EnumWindows( find_picker_dialog, (LPARAM)&dialog );
        if (!dialog) return;
        PostMessageW( dialog, WM_COMMAND, IDCANCEL, 0 );
        Sleep( 100 );
    }
}

/* waits up to 10 s for a pick. One that does not end in time (its dialog never shown, or never dismissed) fails;
 * it is cancelled, its dialog closed, and every later pick is skipped, so that the test ends within about 30 s */
static BOOL wait_pick( void *operation )
{
    AsyncStatus status = Started;
    DWORD start = GetTickCount();
    IAsyncInfo *info;

    if (picker_stuck) return FALSE;
    if (FAILED(IInspectable_QueryInterface( (IInspectable *)operation, &IID_IAsyncInfo, (void **)&info ))) return FALSE;
    while (SUCCEEDED(IAsyncInfo_get_Status( info, &status )) && status == Started && GetTickCount() - start < 10000)
        Sleep( 10 );
    if (status == Started)
    {
        ok( 0, "the pick did not end within 10 s (%ld dialogs seen); the other picks are skipped\n", picker_dialogs );
        picker_stuck = TRUE;
        IAsyncInfo_Cancel( info );
        close_picker_dialogs();
    }
    IAsyncInfo_Release( info );
    return status == Completed;
}

static IStorageFile *pick_file( IFileOpenPicker *picker, IFileSavePicker *save, const WCHAR *dir, const WCHAR *name, BOOL *ok_ )
{
    IAsyncOperation_StorageFile *operation = NULL;
    IStorageFile *file = NULL;
    HRESULT hr;

    *ok_ = FALSE;
    if (picker_stuck) return NULL;
    set_answer( dir, name );
    hr = picker ? IFileOpenPicker_PickSingleFileAsync( picker, &operation ) : IFileSavePicker_PickSaveFileAsync( save, &operation );
    *ok_ = hr == S_OK && wait_pick( operation );
    if (*ok_) *ok_ = SUCCEEDED(IAsyncOperation_StorageFile_GetResults( operation, &file ));
    if (operation) IAsyncOperation_StorageFile_Release( operation );
    return file;
}

static void test_Pickers(void)
{
    IAsyncOperation_IVectorView_StorageFile *files_operation;
    IAsyncOperation_StorageFolder *folder_operation;
    IAsyncOperation_StorageFile *file_operation;
    IMap_HSTRING_IVector_HSTRING *choices;
    IVectorView_StorageFile *files;
    IFileOpenPicker *open;
    IVector_HSTRING *filter, *list;
    HANDLE window_thread, driver, ready;
    IStorageFolder *folder;
    IFileSavePicker *save;
    IFolderPicker *folders;
    PickerLocationId start;
    PickerViewMode mode;
    WCHAR dir[MAX_PATH], path[MAX_PATH];
    IStorageFile *file;
    HSTRING str, key;
    IInspectable *object;
    boolean found;
    UINT32 size, i;
    BOOL done;
    HRESULT hr;

    if (!(open = (IFileOpenPicker *)create_picker( L"Windows.Storage.Pickers.FileOpenPicker", &IID_IFileOpenPicker ))) return;

    /* the open picker: defaults, the file type filter */
    hr = IFileOpenPicker_get_ViewMode( open, &mode );
    ok( hr == S_OK && mode == PickerViewMode_List, "got hr %#lx, mode %d\n", hr, mode );
    hr = IFileOpenPicker_get_SuggestedStartLocation( open, &start );
    ok( hr == S_OK && start == PickerLocationId_DocumentsLibrary, "got hr %#lx, start %d\n", hr, start );
    hr = IFileOpenPicker_get_CommitButtonText( open, &str );
    ok( hr == S_OK && !WindowsGetStringLen( str ), "got hr %#lx\n", hr );
    WindowsDeleteString( str );
    hr = IFileOpenPicker_get_SettingsIdentifier( open, &str );
    ok( hr == S_OK && !WindowsGetStringLen( str ), "got hr %#lx\n", hr );
    WindowsDeleteString( str );
    hr = IFileOpenPicker_get_FileTypeFilter( open, &filter );
    ok( hr == S_OK, "got hr %#lx\n", hr );
    hr = IVector_HSTRING_GetRuntimeClassName( filter, &str );
    ok( hr == S_OK && hstring_equals( str, L"Windows.Storage.Pickers.FileExtensionVector" ), "got hr %#lx, class %s\n", hr,
        debugstr_w( WindowsGetStringRawBuffer( str, NULL ) ) );
    WindowsDeleteString( str );
    check_interface( filter, &IID_IIterable_HSTRING, FALSE );

    file_operation = (void *)0xdeadbeef;
    hr = IFileOpenPicker_PickSingleFileAsync( open, &file_operation );
    ok( hr == E_FAIL, "PickSingleFileAsync with no file type returned %#lx\n", hr );
    ok( !file_operation, "got operation %p\n", file_operation );
    hr = IFileOpenPicker_PickMultipleFilesAsync( open, &files_operation );
    ok( hr == E_FAIL, "PickMultipleFilesAsync with no file type returned %#lx\n", hr );

    check_extension_vector( filter );
    IVector_HSTRING_Release( filter );

    hr = IFileOpenPicker_put_ViewMode( open, 7 );
    ok( hr == E_INVALIDARG, "got hr %#lx\n", hr );
    hr = IFileOpenPicker_put_ViewMode( open, PickerViewMode_Thumbnail );
    ok( hr == S_OK, "got hr %#lx\n", hr );
    hr = IFileOpenPicker_put_SuggestedStartLocation( open, 99 );
    ok( hr == E_INVALIDARG, "got hr %#lx\n", hr );
    hr = IFileOpenPicker_put_SuggestedStartLocation( open, -1 );
    ok( hr == E_INVALIDARG, "got hr %#lx\n", hr );
    hr = IFileOpenPicker_put_SuggestedStartLocation( open, PickerLocationId_Unspecified );
    ok( hr == E_INVALIDARG, "Unspecified: got hr %#lx\n", hr );
    hr = IFileOpenPicker_get_SuggestedStartLocation( open, &start );
    ok( hr == S_OK && start == PickerLocationId_DocumentsLibrary, "got hr %#lx, start %d\n", hr, start );
    hr = IFileOpenPicker_put_SuggestedStartLocation( open, PickerLocationId_Downloads );
    ok( hr == S_OK, "got hr %#lx\n", hr );
    for (i = 0; i < 100; i++) path[i] = 'a';
    path[100] = 0;
    WindowsCreateString( path, 100, &str );
    hr = IFileOpenPicker_put_SettingsIdentifier( open, str );
    ok( hr == S_OK, "got hr %#lx\n", hr );
    WindowsDeleteString( str );
    IFileOpenPicker_Release( open );

    /* a pick with no window to own the dialog fails in the operation */
    if ((open = (IFileOpenPicker *)create_picker( L"Windows.Storage.Pickers.FileOpenPicker", &IID_IFileOpenPicker )))
    {
        IFileOpenPicker_get_FileTypeFilter( open, &filter );
        vector_append( filter, L".txt" );
        IVector_HSTRING_Release( filter );
        hr = IFileOpenPicker_PickSingleFileAsync( open, &file_operation );
        ok( hr == S_OK, "got hr %#lx\n", hr );
        if (hr == S_OK)
        {
            wait_async( file_operation );
            check_async_info( file_operation, Error, HRESULT_FROM_WIN32( ERROR_INVALID_WINDOW_HANDLE ) );
            IAsyncOperation_StorageFile_Release( file_operation );
        }
        IFileOpenPicker_Release( open );
    }

    /* the save picker and its choices */
    if (!(save = (IFileSavePicker *)create_picker( L"Windows.Storage.Pickers.FileSavePicker", &IID_IFileSavePicker ))) return;
    hr = IFileSavePicker_get_FileTypeChoices( save, &choices );
    ok( hr == S_OK, "got hr %#lx\n", hr );
    hr = IMap_HSTRING_IVector_HSTRING_GetRuntimeClassName( choices, &str );
    ok( hr == S_OK && hstring_equals( str, L"Windows.Storage.Pickers.FilePickerFileTypesOrderedMap" ), "got hr %#lx, class %s\n",
        hr, debugstr_w( WindowsGetStringRawBuffer( str, NULL ) ) );
    WindowsDeleteString( str );
    hr = IFileSavePicker_get_SuggestedSaveFile( save, &file );
    ok( hr == S_OK && !file, "got hr %#lx, file %p\n", hr, file );
    hr = IFileSavePicker_PickSaveFileAsync( save, &file_operation );
    ok( hr == E_FAIL, "PickSaveFileAsync with no choice returned %#lx\n", hr );

    hr = insert_choice( choices, L"Text", L"txt", NULL );
    ok( hr == E_INVALIDARG, "got hr %#lx\n", hr );
    hr = insert_choice( choices, L"Empty", NULL, NULL );
    ok( hr == E_FAIL, "got hr %#lx\n", hr );
    hr = insert_choice( choices, L"", L".a", NULL );
    ok( hr == S_OK, "got hr %#lx\n", hr );
    hr = insert_choice( choices, L"Star", L"*", NULL );
    ok( hr == E_INVALIDARG, "got hr %#lx\n", hr );
    hr = insert_choice( choices, L"Text2", L".txt", NULL );
    ok( hr == S_OK, "got hr %#lx\n", hr );
    hr = insert_choice( choices, L"Text2", L".md", NULL );
    ok( hr == S_OK, "got hr %#lx\n", hr );
    /* a name given again is another entry */
    hr = IMap_HSTRING_IVector_HSTRING_get_Size( choices, &size );
    ok( hr == S_OK && size == 3, "got hr %#lx, size %u\n", hr, size );
    hr = insert_choice( choices, L"Text2", L".txt", NULL );
    ok( hr == S_OK, "got hr %#lx\n", hr );
    hr = IMap_HSTRING_IVector_HSTRING_get_Size( choices, &size );
    ok( hr == S_OK && size == 4, "got hr %#lx, size %u\n", hr, size );
    hr = IMap_HSTRING_IVector_HSTRING_QueryInterface( choices, &IID_IAgileObject, (void **)&object );
    ok( hr == E_NOINTERFACE, "the choices are agile: got hr %#lx\n", hr );
    if (SUCCEEDED(hr)) IInspectable_Release( object );
    hr = IMap_HSTRING_IVector_HSTRING_QueryInterface( choices, &IID_IIterable_IKeyValuePair_HSTRING_IVector_HSTRING, (void **)&object );
    ok( hr == E_NOINTERFACE, "got hr %#lx\n", hr );
    hr = IMap_HSTRING_IVector_HSTRING_GetView( choices, (void *)&object );
    ok( hr == E_NOTIMPL, "GetView returned %#lx\n", hr );
    WindowsCreateString( L"Text2", 5, &key );
    hr = IMap_HSTRING_IVector_HSTRING_Lookup( choices, key, &list );
    ok( hr == S_OK, "got hr %#lx\n", hr );
    WindowsDeleteString( key );
    if (hr == S_OK)
    {
        hr = IVector_HSTRING_get_Size( list, &size );
        ok( hr == S_OK && size == 1, "got hr %#lx, size %u\n", hr, size );
        hr = IVector_HSTRING_GetAt( list, 0, &str );
        ok( hr == S_OK && hstring_equals( str, L".txt" ), "the first insert stays: got %s\n",
            debugstr_w( WindowsGetStringRawBuffer( str, NULL ) ) );
        WindowsDeleteString( str );
        hr = IVector_HSTRING_GetRuntimeClassName( list, &str );
        ok( hr == S_OK && hstring_equals( str, L"Windows.Storage.Pickers.FileExtensionVector" ), "got class %s\n",
            debugstr_w( WindowsGetStringRawBuffer( str, NULL ) ) );
        WindowsDeleteString( str );
        hr = vector_append( list, L"x" );
        ok( hr == E_INVALIDARG, "got hr %#lx\n", hr );
        check_interface( list, &IID_IAgileObject, FALSE );
        IVector_HSTRING_Release( list );
    }
    /* Remove takes out the first entry of a name */
    WindowsCreateString( L"Text2", 5, &key );
    hr = IMap_HSTRING_IVector_HSTRING_Remove( choices, key );
    ok( hr == S_OK, "got hr %#lx\n", hr );
    hr = IMap_HSTRING_IVector_HSTRING_get_Size( choices, &size );
    ok( hr == S_OK && size == 3, "got hr %#lx, size %u\n", hr, size );
    hr = IMap_HSTRING_IVector_HSTRING_Lookup( choices, key, &list );
    ok( hr == S_OK, "got hr %#lx\n", hr );
    if (hr == S_OK)
    {
        hr = IVector_HSTRING_GetAt( list, 0, &str );
        ok( hr == S_OK && hstring_equals( str, L".md" ), "got %s\n", debugstr_w( WindowsGetStringRawBuffer( str, NULL ) ) );
        WindowsDeleteString( str );
        IVector_HSTRING_Release( list );
    }
    WindowsDeleteString( key );
    WindowsCreateString( L"Text", 4, &key );
    hr = IMap_HSTRING_IVector_HSTRING_HasKey( choices, key, &found );
    ok( hr == S_OK && !found, "got hr %#lx, found %d\n", hr, found );
    WindowsDeleteString( key );
    hr = IMap_HSTRING_IVector_HSTRING_HasKey( choices, NULL, &found );
    ok( hr == S_OK && found, "got hr %#lx, found %d\n", hr, found );
    hr = IMap_HSTRING_IVector_HSTRING_Remove( choices, NULL );
    ok( hr == S_OK, "got hr %#lx\n", hr );
    WindowsCreateString( L"none", 4, &key );
    hr = IMap_HSTRING_IVector_HSTRING_Remove( choices, key );
    ok( hr == E_FAIL, "Remove of a missing name returned %#lx\n", hr );
    WindowsDeleteString( key );
    hr = IMap_HSTRING_IVector_HSTRING_Clear( choices );
    ok( hr == S_OK, "got hr %#lx\n", hr );
    hr = IMap_HSTRING_IVector_HSTRING_get_Size( choices, &size );
    ok( hr == S_OK && !size, "got hr %#lx, size %u\n", hr, size );
    IMap_HSTRING_IVector_HSTRING_Release( choices );

    WindowsCreateString( L"txt", 3, &str );
    hr = IFileSavePicker_put_DefaultFileExtension( save, str );
    ok( hr == E_INVALIDARG, "got hr %#lx\n", hr );
    WindowsDeleteString( str );
    WindowsCreateString( L".txt", 4, &str );
    hr = IFileSavePicker_put_DefaultFileExtension( save, str );
    ok( hr == S_OK, "got hr %#lx\n", hr );
    WindowsDeleteString( str );
    hr = IFileSavePicker_get_DefaultFileExtension( save, &str );
    ok( hr == S_OK && hstring_equals( str, L".txt" ), "DefaultFileExtension reads back %s\n",
        debugstr_w( WindowsGetStringRawBuffer( str, NULL ) ) );
    WindowsDeleteString( str );
    WindowsCreateString( L"a\\b", 3, &str );
    hr = IFileSavePicker_put_SuggestedFileName( save, str );
    ok( hr == S_OK, "got hr %#lx\n", hr );
    WindowsDeleteString( str );
    hr = IFileSavePicker_put_SuggestedStartLocation( save, 99 );
    ok( hr == E_INVALIDARG, "got hr %#lx\n", hr );
    IFileSavePicker_Release( save );

    if (!(folders = (IFolderPicker *)create_picker( L"Windows.Storage.Pickers.FolderPicker", &IID_IFolderPicker ))) return;
    hr = IFolderPicker_get_FileTypeFilter( folders, &filter );
    ok( hr == S_OK, "got hr %#lx\n", hr );
    hr = vector_append( filter, L"txt" );
    ok( hr == E_INVALIDARG, "got hr %#lx\n", hr );
    IVector_HSTRING_Release( filter );
    IFolderPicker_Release( folders );

    /* picks answered in the dialog */
    if (!create_temp_dir( L"pck", dir )) { skip( "no temporary directory\n" ); return; }
    create_test_file( dir, L"a.txt", 5 );
    create_test_file( dir, L"b.txt", 4 );
    create_test_file( dir, L"c.md", 5 );
    ready = CreateEventW( NULL, TRUE, FALSE, NULL );
    picker_stop = CreateEventW( NULL, TRUE, FALSE, NULL );
    window_thread = CreateThread( NULL, 0, picker_window_thread, ready, 0, NULL );
    WaitForSingleObject( ready, 5000 );
    CloseHandle( ready );
    driver = CreateThread( NULL, 0, picker_driver, NULL, 0, NULL );

    open = (IFileOpenPicker *)create_picker( L"Windows.Storage.Pickers.FileOpenPicker", &IID_IFileOpenPicker );
    if (!open) goto done;
    bind_picker( open );
    IFileOpenPicker_get_FileTypeFilter( open, &filter );
    vector_append( filter, L".txt" );
    IVector_HSTRING_Release( filter );

    file = pick_file( open, NULL, NULL, NULL, &done );
    ok( done && !file, "cancelled: done %d, file %p\n", done, file );
    if (!picker_dialogs) skip( "no picker dialog seen\n" );
    if (!picker_dialogs || picker_stuck) { IFileOpenPicker_Release( open ); goto done; }
    file = pick_file( open, NULL, dir, L"a.txt", &done );
    swprintf( path, MAX_PATH, L"%s\\a.txt", dir );
    ok( done && file && !wcsicmp( picked_path( file ), path ), "got done %d, path %s\n", done, debugstr_w( picked_path( file ) ) );
    if (file) IStorageFile_Release( file );
    /* a full path gets past the filter */
    if (picker_stuck) { IFileOpenPicker_Release( open ); goto done; }
    file = pick_file( open, NULL, dir, L"c.md", &done );
    swprintf( path, MAX_PATH, L"%s\\c.md", dir );
    ok( done && file && !wcsicmp( picked_path( file ), path ), "got done %d, path %s\n", done, debugstr_w( picked_path( file ) ) );
    if (file) IStorageFile_Release( file );

    set_answer( NULL, NULL );
    hr = picker_stuck ? E_ABORT : IFileOpenPicker_PickMultipleFilesAsync( open, &files_operation );
    ok( hr == S_OK || picker_stuck, "got hr %#lx\n", hr );
    if (hr == S_OK && !wait_pick( files_operation )) IAsyncOperation_IVectorView_StorageFile_Release( files_operation );
    else if (hr == S_OK)
    {
        hr = IAsyncOperation_IVectorView_StorageFile_GetResults( files_operation, &files );
        ok( hr == S_OK && files, "got hr %#lx, files %p\n", hr, files );
        if (files)
        {
            hr = IVectorView_StorageFile_get_Size( files, &size );
            ok( hr == S_OK && !size, "a cancelled pick of files gives an empty list: size %u\n", size );
            IVectorView_StorageFile_Release( files );
        }
        IAsyncOperation_IVectorView_StorageFile_Release( files_operation );
    }
    swprintf( picker_answer, ARRAY_SIZE(picker_answer), L"\"%s\\a.txt\" \"%s\\b.txt\"", dir, dir );
    hr = picker_stuck ? E_ABORT : IFileOpenPicker_PickMultipleFilesAsync( open, &files_operation );
    ok( hr == S_OK || picker_stuck, "got hr %#lx\n", hr );
    if (hr == S_OK && !wait_pick( files_operation )) IAsyncOperation_IVectorView_StorageFile_Release( files_operation );
    else if (hr == S_OK)
    {
        files = NULL;
        IAsyncOperation_IVectorView_StorageFile_GetResults( files_operation, &files );
        size = 0;
        if (files) IVectorView_StorageFile_get_Size( files, &size );
        ok( size == 2, "got %u files\n", size );
        if (files) IVectorView_StorageFile_Release( files );
        IAsyncOperation_IVectorView_StorageFile_Release( files_operation );
    }
    IFileOpenPicker_Release( open );

    /* SettingsIdentifier remembers the last folder per app+identifier */
    if (!picker_stuck && (open = (IFileOpenPicker *)create_picker( L"Windows.Storage.Pickers.FileOpenPicker", &IID_IFileOpenPicker )))
    {
        HSTRING ident;
        bind_picker( open );
        IFileOpenPicker_get_FileTypeFilter( open, &filter );
        vector_append( filter, L".txt" );
        IVector_HSTRING_Release( filter );
        IFileOpenPicker_put_ViewMode( open, PickerViewMode_Thumbnail );
        WindowsCreateString( L"WexTestIdent1", wcslen( L"WexTestIdent1" ), &ident );
        IFileOpenPicker_put_SettingsIdentifier( open, ident );
        WindowsDeleteString( ident );
        file = pick_file( open, NULL, dir, L"a.txt", &done );
        if (file) IStorageFile_Release( file );
        IFileOpenPicker_Release( open );

        if (GetProcAddress( GetModuleHandleA( "ntdll" ), "wine_get_version" ))
        {
            HKEY root = NULL;
            BOOL found_dir = FALSE;
            if (!RegOpenKeyExW( HKEY_CURRENT_USER, L"Software\\Wine\\Windows.Storage\\Pickers", 0,
                                KEY_ENUMERATE_SUB_KEYS, &root ))
            {
                WCHAR app[MAX_PATH], saved[MAX_PATH];
                DWORD idx = 0, app_len, val_len, type;
                while (app_len = ARRAY_SIZE(app), !RegEnumKeyExW( root, idx++, app, &app_len, NULL, NULL, NULL, NULL ))
                {
                    HKEY sub = NULL;
                    WCHAR subkey[MAX_PATH + 64];
                    swprintf( subkey, ARRAY_SIZE(subkey), L"%s\\WexTestIdent1", app );
                    if (!RegOpenKeyExW( root, subkey, 0, KEY_QUERY_VALUE, &sub ))
                    {
                        val_len = sizeof(saved);
                        if (!RegQueryValueExW( sub, L"LastFolder", NULL, &type, (BYTE *)saved, &val_len ) &&
                            type == REG_SZ && !wcsicmp( saved, dir ))
                            found_dir = TRUE;
                        RegCloseKey( sub );
                        RegDeleteKeyW( root, subkey );
                    }
                }
                RegCloseKey( root );
            }
            ok( found_dir, "SettingsIdentifier did not remember picked folder %s\n", debugstr_w( dir ) );
        }
    }

    /* the save picker creates the file, and gives a name the extension of the chosen type */
    if (!picker_stuck && (save = (IFileSavePicker *)create_picker( L"Windows.Storage.Pickers.FileSavePicker", &IID_IFileSavePicker )))
    {
        bind_picker( save );
        IFileSavePicker_get_FileTypeChoices( save, &choices );
        insert_choice( choices, L"Text", L".txt", NULL );
        IMap_HSTRING_IVector_HSTRING_Release( choices );

        file = pick_file( NULL, save, NULL, NULL, &done );
        ok( done && !file, "cancelled: done %d, file %p\n", done, file );
        if (picker_stuck) goto save_done;
        file = pick_file( NULL, save, dir, L"new.txt", &done );
        swprintf( path, MAX_PATH, L"%s\\new.txt", dir );
        ok( done && file && !wcsicmp( picked_path( file ), path ), "got done %d, path %s\n", done, debugstr_w( picked_path( file ) ) );
        ok( GetFileAttributesW( path ) != INVALID_FILE_ATTRIBUTES, "the picked file was not created\n" );
        if (file) IStorageFile_Release( file );
        if (picker_stuck) goto save_done;
        file = pick_file( NULL, save, dir, L"new2", &done );
        swprintf( path, MAX_PATH, L"%s\\new2.txt", dir );
        ok( done && file && !wcsicmp( picked_path( file ), path ), "got done %d, path %s\n", done, debugstr_w( picked_path( file ) ) );
        ok( GetFileAttributesW( path ) != INVALID_FILE_ATTRIBUTES, "the picked file was not created\n" );
        if (file) IStorageFile_Release( file );
        if (picker_stuck) goto save_done;
        file = pick_file( NULL, save, dir, L"new3.md", &done );
        swprintf( path, MAX_PATH, L"%s\\new3.md.txt", dir );
        ok( done && file && !wcsicmp( picked_path( file ), path ), "got done %d, path %s\n", done, debugstr_w( picked_path( file ) ) );
        if (file) IStorageFile_Release( file );
save_done:
        IFileSavePicker_Release( save );
    }

    if (!picker_stuck && (folders = (IFolderPicker *)create_picker( L"Windows.Storage.Pickers.FolderPicker", &IID_IFolderPicker )))
    {
        bind_picker( folders );
        set_answer( NULL, NULL );
        hr = IFolderPicker_PickSingleFolderAsync( folders, &folder_operation );
        ok( hr == S_OK, "a folder picker needs no file type: got hr %#lx\n", hr );
        if (hr == S_OK && !wait_pick( folder_operation )) IAsyncOperation_StorageFolder_Release( folder_operation );
        else if (hr == S_OK)
        {
            folder = (void *)0xdeadbeef;
            hr = IAsyncOperation_StorageFolder_GetResults( folder_operation, &folder );
            ok( hr == S_OK && !folder, "cancelled: got hr %#lx, folder %p\n", hr, folder );
            IAsyncOperation_StorageFolder_Release( folder_operation );
        }
        /* the folder typed in the dialog; Windows 11 may only navigate there, and the driver then cancels */
        lstrcpynW( picker_answer, dir, ARRAY_SIZE(picker_answer) );
        hr = picker_stuck ? E_ABORT : IFolderPicker_PickSingleFolderAsync( folders, &folder_operation );
        ok( hr == S_OK || picker_stuck, "got hr %#lx\n", hr );
        if (hr == S_OK && !wait_pick( folder_operation )) IAsyncOperation_StorageFolder_Release( folder_operation );
        else if (hr == S_OK)
        {
            folder = NULL;
            hr = IAsyncOperation_StorageFolder_GetResults( folder_operation, &folder );
            ok( hr == S_OK && (folder || broken( !folder )), "got hr %#lx, folder %p\n", hr, folder );
            if (folder) trace( "picked folder %s\n", debugstr_w( picked_path( folder ) ) );
            if (folder) IStorageFolder_Release( folder );
            IAsyncOperation_StorageFolder_Release( folder_operation );
        }
        IFolderPicker_Release( folders );
    }

done:
    close_picker_dialogs();
    SetEvent( picker_stop );
    WaitForSingleObject( driver, 10000 );
    CloseHandle( driver );
    PostThreadMessageW( GetThreadId( window_thread ), WM_QUIT, 0, 0 );
    WaitForSingleObject( window_thread, 5000 );
    CloseHandle( window_thread );
    CloseHandle( picker_stop );
    remove_tree( dir );
}

START_TEST(storage)
{
    HRESULT hr;

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( hr == S_OK, "RoInitialize failed, hr %#lx\n", hr );

    test_RandomAccessStreamReference();
    test_InMemoryRandomAccessStream();
    test_InMemoryRandomAccessStream_streams_at();
    test_RandomAccessStreamReference_stream();
    test_StorageFolder();
    test_AccessCache();
    test_StorageItem2();
    test_StorageQueries();
    test_StorageItemThumbnail();
    test_KnownFolders();
    test_FileRandomAccessStream();
    test_Pickers();

    RoUninitialize();
}

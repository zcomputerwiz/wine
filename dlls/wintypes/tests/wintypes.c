/*
 * Copyright 2022 Zhiyi Zhang for CodeWeavers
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
#include <stdarg.h>

#include "windef.h"
#include "winbase.h"
#include "winerror.h"
#include "winstring.h"

#include "initguid.h"
#include "roapi.h"
#include "rometadataresolution.h"

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#define WIDL_using_Windows_Foundation_Metadata
#include "windows.foundation.h"
#include "windows.foundation.metadata.h"
#include "wintypes_test.h"

#define WIDL_using_Windows_Storage_Streams
#include "windows.storage.streams.h"

#include "robuffer.h"

#include "weakreference.h"
#include "wine/test.h"

static BOOL is_wow64;

static HRESULT get_activation_factory(const WCHAR *name, IActivationFactory **factory)
{
    HSTRING str = NULL;
    HRESULT hr;

    hr = WindowsCreateString(name, wcslen(name), &str);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    hr = RoGetActivationFactory(str, &IID_IActivationFactory, (void **)factory);
    WindowsDeleteString(str);
    ok(hr == S_OK || broken(hr == REGDB_E_CLASSNOTREG), "got hr %#lx.\n", hr);

    if (hr == REGDB_E_CLASSNOTREG)
        win_skip("%s runtimeclass not registered, skipping tests.\n", wine_dbgstr_w(name));

    return hr;
}

static BYTE *buffer_get_data(IBuffer *buffer)
{
    IBufferByteAccess *access;
    BYTE *data = NULL;
    HRESULT hr;

    hr = IBuffer_QueryInterface(buffer, &IID_IBufferByteAccess, (void **)&access);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    hr = IBufferByteAccess_Buffer(access, &data);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    IBufferByteAccess_Release(access);

    return data;
}

#define DEFINE_ASYNC_COMPLETED_HANDLER(name, iface_type, async_type)                                \
    struct name                                                                                     \
    {                                                                                               \
        iface_type iface_type##_iface;                                                              \
        LONG refcount;                                                                              \
        BOOL invoked;                                                                               \
        HANDLE event;                                                                               \
    };                                                                                              \
                                                                                                    \
    static HRESULT WINAPI name##_QueryInterface(iface_type *iface, REFIID iid, void **out)          \
    {                                                                                               \
        if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IAgileObject) ||               \
            IsEqualGUID(iid, &IID_##iface_type))                                                    \
        {                                                                                           \
            IUnknown_AddRef(iface);                                                                 \
            *out = iface;                                                                           \
            return S_OK;                                                                            \
        }                                                                                           \
                                                                                                    \
        trace("%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid(iid));                \
        *out = NULL;                                                                                \
        return E_NOINTERFACE;                                                                       \
    }                                                                                               \
                                                                                                    \
    static ULONG WINAPI name##_AddRef(iface_type *iface)                                            \
    {                                                                                               \
        struct name *impl = CONTAINING_RECORD(iface, struct name, iface_type##_iface);              \
        return InterlockedIncrement(&impl->refcount);                                               \
    }                                                                                               \
                                                                                                    \
    static ULONG WINAPI name##_Release(iface_type *iface)                                           \
    {                                                                                               \
        struct name *impl = CONTAINING_RECORD(iface, struct name, iface_type##_iface);              \
        ULONG ref = InterlockedDecrement(&impl->refcount);                                          \
        if (!ref) free(impl);                                                                       \
        return ref;                                                                                 \
    }                                                                                               \
                                                                                                    \
    static HRESULT WINAPI name##_Invoke(iface_type *iface, async_type *async, AsyncStatus status)   \
    {                                                                                               \
        struct name *impl = CONTAINING_RECORD(iface, struct name, iface_type##_iface);              \
        ok(!impl->invoked, "invoked twice\n");                                                      \
        impl->invoked = TRUE;                                                                       \
        if (impl->event) SetEvent(impl->event);                                                     \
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
    static iface_type *name##_create(HANDLE event)                                                  \
    {                                                                                               \
        struct name *impl;                                                                          \
                                                                                                    \
        if (!(impl = calloc(1, sizeof(*impl)))) return NULL;                                        \
        impl->iface_type##_iface.lpVtbl = &name##_vtbl;                                             \
        impl->event = event;                                                                        \
        impl->refcount = 1;                                                                         \
                                                                                                    \
        return &impl->iface_type##_iface;                                                           \
    }                                                                                               \
                                                                                                    \
    static DWORD await_##async_type(async_type *async, DWORD timeout)                               \
    {                                                                                               \
        iface_type *handler;                                                                        \
        HANDLE event;                                                                               \
        HRESULT hr;                                                                                 \
        DWORD ret;                                                                                  \
                                                                                                    \
        event = CreateEventW(NULL, FALSE, FALSE, NULL);                                             \
        ok(!!event, "CreateEventW failed, error %lu\n", GetLastError());                            \
        handler = name##_create(event);                                                             \
        ok(!!handler, "Failed to create completion handler\n");                                     \
        hr = async_type##_put_Completed(async, handler);                                            \
        ok(hr == S_OK, "put_Completed returned %#lx\n", hr);                                        \
        ret = WaitForSingleObject(event, timeout);                                                  \
        ok(!ret, "WaitForSingleObject returned %#lx\n", ret);                                       \
        CloseHandle(event);                                                                         \
        iface_type##_Release(handler);                                                              \
                                                                                                    \
        return ret;                                                                                 \
    }

#define check_async_info(a, b, c) check_async_info_(__LINE__, a, b, c)
static void check_async_info_(int line, void *async, AsyncStatus expect_status, HRESULT expect_hr)
{
    AsyncStatus async_status;
    IAsyncInfo *async_info;
    HRESULT hr, async_hr;
    UINT32 async_id;

    hr = IInspectable_QueryInterface(async, &IID_IAsyncInfo, (void **)&async_info);
    ok_(__FILE__, line)(hr == S_OK, "QueryInterface returned %#lx\n", hr);

    async_id = 0xdeadbeef;
    hr = IAsyncInfo_get_Id(async_info, &async_id);
    if (expect_status < 4) ok_(__FILE__, line)(hr == S_OK, "get_Id returned %#lx\n", hr);
    else ok_(__FILE__, line)(hr == E_ILLEGAL_METHOD_CALL, "get_Id returned %#lx\n", hr);
    ok_(__FILE__, line)(!!async_id, "got id %u\n", async_id);

    async_status = 0xdeadbeef;
    hr = IAsyncInfo_get_Status(async_info, &async_status);
    if (expect_status < 4) ok_(__FILE__, line)(hr == S_OK, "get_Status returned %#lx\n", hr);
    else ok_(__FILE__, line)(hr == E_ILLEGAL_METHOD_CALL, "get_Status returned %#lx\n", hr);
    ok_(__FILE__, line)(async_status == expect_status, "got status %u\n", async_status);

    async_hr = 0xdeadbeef;
    hr = IAsyncInfo_get_ErrorCode(async_info, &async_hr);
    if (expect_status < 4) ok_(__FILE__, line)(hr == S_OK, "get_ErrorCode returned %#lx\n", hr);
    else ok_(__FILE__, line)(hr == E_ILLEGAL_METHOD_CALL, "get_ErrorCode returned %#lx\n", hr);
    if (expect_status < 4) todo_wine_if(FAILED(expect_hr)) ok_(__FILE__, line)(async_hr == expect_hr, "got error %#lx\n", async_hr);
    else ok_(__FILE__, line)(async_hr == E_ILLEGAL_METHOD_CALL, "got error %#lx\n", async_hr);

    IAsyncInfo_Release(async_info);
}

#define check_interface(obj, iid, supported) check_interface_(__LINE__, obj, iid, supported)
static void check_interface_(unsigned int line, void *obj, const IID *iid, BOOL supported)
{
    HRESULT hr, expected_hr;
    IUnknown *iface = obj;
    IUnknown *unk;

    expected_hr = supported ? S_OK : E_NOINTERFACE;
    hr = IUnknown_QueryInterface(iface, iid, (void **)&unk);
    ok_(__FILE__, line)(hr == expected_hr, "Got hr %#lx.\n", hr);
    if (SUCCEEDED(hr))
        IUnknown_Release(unk);
}

static void test_interfaces(void)
{
    static WCHAR class_name[1024];
    IActivationFactory *factory;
    IUnknown *unk;
    HSTRING str;
    HRESULT hr;

    hr = RoInitialize(RO_INIT_MULTITHREADED);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);

    wcscpy(class_name, L"Windows.Foundation.Metadata.ApiInformation");
    hr = WindowsCreateString(class_name, wcslen(class_name), &str);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = RoGetActivationFactory(str, &IID_IActivationFactory, (void **)&factory);
    ok(hr == S_OK || broken(hr == REGDB_E_CLASSNOTREG) /* pre-win8 */, "Got hr %#lx.\n", hr);
    if (hr == S_OK)
    {
        check_interface(factory, &IID_IUnknown, TRUE);
        check_interface(factory, &IID_IInspectable, TRUE);
        check_interface(factory, &IID_IAgileObject, TRUE);
        check_interface(factory, &IID_IActivationFactory, TRUE);
        check_interface(factory, &IID_IApiInformationStatics, TRUE);
        check_interface(factory, &IID_IPropertyValueStatics, FALSE);
        IActivationFactory_Release(factory);
    }
    else
        win_skip("%s runtimeclass not registered, skipping tests.\n", wine_dbgstr_w(class_name));
    WindowsDeleteString(str);

    wcscpy(class_name, L"Windows.Foundation.PropertyValue");
    hr = WindowsCreateString(class_name, wcslen(class_name), &str);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = RoGetActivationFactory(str, &IID_IActivationFactory, (void **)&factory);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    check_interface(factory, &IID_IUnknown, TRUE);
    check_interface(factory, &IID_IInspectable, TRUE);
    check_interface(factory, &IID_IAgileObject, TRUE);
    check_interface(factory, &IID_IActivationFactory, TRUE);
    check_interface(factory, &IID_IApiInformationStatics, FALSE);
    check_interface(factory, &IID_IPropertyValueStatics, TRUE);
    IActivationFactory_Release(factory);
    WindowsDeleteString(str);

    wcscpy(class_name, L"Windows.Storage.Streams.DataWriter");
    hr = WindowsCreateString(class_name, wcslen(class_name), &str);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = RoGetActivationFactory(str, &IID_IActivationFactory, (void **)&factory);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    check_interface(factory, &IID_IUnknown, TRUE);
    check_interface(factory, &IID_IInspectable, TRUE);
    check_interface(factory, &IID_IAgileObject, TRUE);
    check_interface(factory, &IID_IActivationFactory, TRUE);
    check_interface(factory, &IID_IDataWriterFactory, TRUE);
    check_interface(factory, &IID_IRandomAccessStreamReferenceStatics, FALSE);
    check_interface(factory, &IID_IApiInformationStatics, FALSE);
    check_interface(factory, &IID_IPropertyValueStatics, FALSE);
    IActivationFactory_Release(factory);
    WindowsDeleteString(str);

    wcscpy(class_name, L"Windows.Storage.Streams.RandomAccessStreamReference");
    hr = WindowsCreateString(class_name, wcslen(class_name), &str);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = RoGetActivationFactory(str, &IID_IActivationFactory, (void **)&factory);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    check_interface(factory, &IID_IUnknown, TRUE);
    check_interface(factory, &IID_IInspectable, TRUE);
    hr = IActivationFactory_QueryInterface(factory, &IID_IAgileObject, (void **)&unk);
    ok(hr == S_OK || broken(hr == E_NOINTERFACE) /* pre win10 v1809 */, "Got hr %#lx.\n", hr);
    if (SUCCEEDED(hr)) IUnknown_Release(unk);
    check_interface(factory, &IID_IActivationFactory, TRUE);
    check_interface(factory, &IID_IDataWriterFactory, FALSE);
    check_interface(factory, &IID_IRandomAccessStreamReferenceStatics, TRUE);
    check_interface(factory, &IID_IApiInformationStatics, FALSE);
    check_interface(factory, &IID_IPropertyValueStatics, FALSE);
    IActivationFactory_Release(factory);
    WindowsDeleteString(str);

    RoUninitialize();
}

static void test_IBufferStatics(void)
{
    static const WCHAR *class_name = L"Windows.Storage.Streams.Buffer";
    IBufferByteAccess *buffer_byte_access = NULL;
    IBufferFactory *buffer_factory = NULL;
    IActivationFactory *factory = NULL;
    UINT32 capacity, length;
    IBuffer *buffer = NULL;
    HSTRING str;
    HRESULT hr;
    BYTE *data;

    hr = RoInitialize(RO_INIT_MULTITHREADED);
    ok(hr == S_OK, "RoInitialize failed, hr %#lx.\n", hr);

    hr = WindowsCreateString(class_name, wcslen(class_name), &str);
    ok(hr == S_OK, "WindowsCreateString failed, hr %#lx.\n", hr);

    hr = RoGetActivationFactory(str, &IID_IActivationFactory, (void **)&factory);
    ok(hr == S_OK || broken(hr == REGDB_E_CLASSNOTREG), "RoGetActivationFactory failed, hr %#lx.\n", hr);
    WindowsDeleteString(str);
    if (hr == REGDB_E_CLASSNOTREG)
    {
        win_skip("%s runtimeclass not registered, skipping tests.\n", wine_dbgstr_w(class_name));
        RoUninitialize();
        return;
    }

    check_interface(factory, &IID_IUnknown, TRUE);
    check_interface(factory, &IID_IInspectable, TRUE);
    check_interface(factory, &IID_IAgileObject, TRUE);
    check_interface(factory, &IID_IBufferByteAccess, FALSE);

    hr = IActivationFactory_QueryInterface(factory, &IID_IBufferFactory, (void **)&buffer_factory);
    ok(hr == S_OK, "QueryInterface IID_IBufferFactory failed, hr %#lx.\n", hr);

    if (0) /* Crash on Windows */
    {
    hr = IBufferFactory_Create(buffer_factory, 0, NULL);
    ok(hr == E_INVALIDARG, "IBufferFactory_Create failed, hr %#lx.\n", hr);
    }

    hr = IBufferFactory_Create(buffer_factory, 0, &buffer);
    ok(hr == S_OK, "IBufferFactory_Create failed, hr %#lx.\n", hr);

    check_interface(buffer, &IID_IAgileObject, TRUE);

    if (0) /* Crash on Windows */
    {
    hr = IBuffer_get_Capacity(buffer, NULL);
    ok(hr == E_INVALIDARG, "IBuffer_get_Capacity failed, hr %#lx.\n", hr);
    }

    capacity = 0xdeadbeef;
    hr = IBuffer_get_Capacity(buffer, &capacity);
    ok(hr == S_OK, "IBuffer_get_Capacity failed, hr %#lx.\n", hr);
    ok(capacity == 0, "IBuffer_get_Capacity returned capacity %u.\n", capacity);

    if (0) /* Crash on Windows */
    {
    hr = IBuffer_get_Length(buffer, NULL);
    ok(hr == E_INVALIDARG, "IBuffer_get_Length failed, hr %#lx.\n", hr);
    }

    length = 0xdeadbeef;
    hr = IBuffer_get_Length(buffer, &length);
    ok(hr == S_OK, "IBuffer_get_Length failed, hr %#lx.\n", hr);
    ok(length == 0, "IBuffer_get_Length returned length %u.\n", length);

    hr = IBuffer_put_Length(buffer, 1);
    ok(hr == E_INVALIDARG, "IBuffer_put_Length failed, hr %#lx.\n", hr);

    hr = IBuffer_QueryInterface(buffer, &IID_IBufferByteAccess, (void **)&buffer_byte_access);
    ok(hr == S_OK, "QueryInterface IID_IBufferByteAccess failed, hr %#lx.\n", hr);

    check_interface(buffer_byte_access, &IID_IInspectable, TRUE);
    check_interface(buffer_byte_access, &IID_IAgileObject, TRUE);
    check_interface(buffer_byte_access, &IID_IBuffer, TRUE);

    if (0) /* Crash on Windows */
    {
    hr = IBufferByteAccess_Buffer(buffer_byte_access, NULL);
    ok(hr == E_INVALIDARG, "IBufferByteAccess_Buffer failed, hr %#lx.\n", hr);
    }

    data = NULL;
    hr = IBufferByteAccess_Buffer(buffer_byte_access, &data);
    ok(hr == S_OK, "IBufferByteAccess_Buffer failed, hr %#lx.\n", hr);
    ok(data != NULL, "IBufferByteAccess_Buffer returned NULL data.\n");

    IBufferByteAccess_Release(buffer_byte_access);
    IBuffer_Release(buffer);

    hr = IBufferFactory_Create(buffer_factory, 100, &buffer);
    ok(hr == S_OK, "IBufferFactory_Create failed, hr %#lx.\n", hr);

    capacity = 0;
    hr = IBuffer_get_Capacity(buffer, &capacity);
    ok(hr == S_OK, "IBuffer_get_Capacity failed, hr %#lx.\n", hr);
    ok(capacity == 100, "IBuffer_get_Capacity returned capacity %u.\n", capacity);

    length = 0xdeadbeef;
    hr = IBuffer_get_Length(buffer, &length);
    ok(hr == S_OK, "IBuffer_get_Length failed, hr %#lx.\n", hr);
    ok(length == 0, "IBuffer_get_Length returned length %u.\n", length);

    hr = IBuffer_put_Length(buffer, 1);
    ok(hr == S_OK, "IBuffer_put_Length failed, hr %#lx.\n", hr);
    length = 0xdeadbeef;
    hr = IBuffer_get_Length(buffer, &length);
    ok(hr == S_OK, "IBuffer_get_Length failed, hr %#lx.\n", hr);
    ok(length == 1, "IBuffer_get_Length returned length %u.\n", length);

    hr = IBuffer_put_Length(buffer, 100 + 1);
    ok(hr == E_INVALIDARG, "IBuffer_put_Length failed, hr %#lx.\n", hr);

    hr = IBuffer_put_Length(buffer, 100);
    ok(hr == S_OK, "IBuffer_put_Length failed, hr %#lx.\n", hr);
    length = 0;
    hr = IBuffer_get_Length(buffer, &length);
    ok(hr == S_OK, "IBuffer_get_Length failed, hr %#lx.\n", hr);
    ok(length == 100, "IBuffer_get_Length returned length %u.\n", length);

    hr = IBuffer_QueryInterface(buffer, &IID_IBufferByteAccess, (void **)&buffer_byte_access);
    ok(hr == S_OK, "QueryInterface IID_IBufferByteAccess failed, hr %#lx.\n", hr);

    hr = IBufferByteAccess_Buffer(buffer_byte_access, &data);
    ok(hr == S_OK, "IBufferByteAccess_Buffer failed, hr %#lx.\n", hr);

    /* Windows does not zero out data when changing Length */

    hr = IBuffer_put_Length(buffer, 0);
    ok(hr == S_OK, "IBuffer_put_Length failed, hr %#lx.\n", hr);
    data[0] = 1;
    data[10] = 10;
    length = 0xdeadbeef;
    hr = IBuffer_get_Length(buffer, &length);
    ok(hr == S_OK, "IBuffer_get_Length failed, hr %#lx.\n", hr);
    ok(length == 0, "IBuffer_get_Length returned length %u.\n", length);
    hr = IBuffer_put_Length(buffer, 1);
    ok(hr == S_OK, "IBuffer_put_Length failed, hr %#lx.\n", hr);
    ok(data[0] == 1, "Buffer returned %#x.\n", data[0]);
    ok(data[10] == 10, "Buffer returned %#x.\n", data[10]);

    IBufferByteAccess_Release(buffer_byte_access);
    IBuffer_Release(buffer);
    IBufferFactory_Release(buffer_factory);
    IActivationFactory_Release(factory);
    RoUninitialize();
}

static void test_IApiInformationStatics(void)
{
    static const struct
    {
        const WCHAR *name;
        unsigned int max_major;
    }
    present_contracts[] =
    {
        { L"Windows.Foundation.UniversalApiContract", 10, },
    };
    static const struct
    {
        const WCHAR *name;
        HRESULT hr;
        BOOLEAN present;
    }
    types[] =
    {
        { L"Windows.Foundation.Uri", S_OK, TRUE },
        { L"Windows.Foundation.PropertyValue", S_OK, TRUE },
        { L"Windows.Foundation.UniversalApiContract", S_OK, TRUE },
        { L"Windows.Foundation", S_OK, FALSE },
        { L"Windows.Foundation.Nope", S_OK, FALSE },
        /* looked up in the process's package */
        { L"windows.foundation.uri", __HRESULT_FROM_WIN32(APPMODEL_ERROR_NO_PACKAGE) },
        { L"System.String", __HRESULT_FROM_WIN32(APPMODEL_ERROR_NO_PACKAGE) },
        { L"Object", __HRESULT_FROM_WIN32(APPMODEL_ERROR_NO_PACKAGE) },
    };

    static const WCHAR *class_name = L"Windows.Foundation.Metadata.ApiInformation";
    IAgileObject *agile_object = NULL, *tmp_agile_object = NULL;
    IInspectable *inspectable = NULL, *tmp_inspectable = NULL;
    IApiInformationStatics *statics = NULL;
    IActivationFactory *factory = NULL;
    HSTRING str, str2;
    unsigned int i, j;
    BOOLEAN ret;
    HRESULT hr;

    hr = RoInitialize(RO_INIT_MULTITHREADED);
    ok(hr == S_OK, "RoInitialize failed, hr %#lx.\n", hr);

    hr = WindowsCreateString(class_name, wcslen(class_name), &str);
    ok(hr == S_OK, "WindowsCreateString failed, hr %#lx.\n", hr);

    hr = RoGetActivationFactory(str, &IID_IActivationFactory, (void **)&factory);
    ok(hr == S_OK || broken(hr == REGDB_E_CLASSNOTREG), "RoGetActivationFactory failed, hr %#lx.\n", hr);
    WindowsDeleteString(str);
    if (hr == REGDB_E_CLASSNOTREG)
    {
        win_skip("%s runtimeclass not registered, skipping tests.\n", wine_dbgstr_w(class_name));
        RoUninitialize();
        return;
    }

    hr = IActivationFactory_QueryInterface(factory, &IID_IInspectable, (void **)&inspectable);
    ok(hr == S_OK, "QueryInterface IID_IInspectable failed, hr %#lx.\n", hr);

    hr = IActivationFactory_QueryInterface(factory, &IID_IAgileObject, (void **)&agile_object);
    ok(hr == S_OK, "QueryInterface IID_IAgileObject failed, hr %#lx.\n", hr);

    hr = IActivationFactory_QueryInterface(factory, &IID_IApiInformationStatics, (void **)&statics);
    ok(hr == S_OK, "QueryInterface IID_IApiInformationStatics failed, hr %#lx.\n", hr);

    hr = IApiInformationStatics_QueryInterface(statics, &IID_IInspectable, (void **)&tmp_inspectable);
    ok(hr == S_OK, "QueryInterface IID_IInspectable failed, hr %#lx.\n", hr);
    ok(tmp_inspectable == inspectable, "QueryInterface IID_IInspectable returned %p, expected %p.\n",
            tmp_inspectable, inspectable);
    IInspectable_Release(tmp_inspectable);

    hr = IApiInformationStatics_QueryInterface(statics, &IID_IAgileObject, (void **)&tmp_agile_object);
    ok(hr == S_OK, "QueryInterface IID_IAgileObject failed, hr %#lx.\n", hr);
    ok(tmp_agile_object == agile_object, "QueryInterface IID_IAgileObject returned %p, expected %p.\n",
            tmp_agile_object, agile_object);
    IAgileObject_Release(tmp_agile_object);

    /* IsTypePresent() */
    hr = WindowsCreateString(L"Windows.Foundation.FoundationContract",
            wcslen(L"Windows.Foundation.FoundationContract"), &str);
    ok(hr == S_OK, "WindowsCreateString failed, hr %#lx.\n", hr);

    hr = IApiInformationStatics_IsTypePresent(statics, NULL, &ret);
    ok(hr == E_INVALIDARG, "IsTypePresent failed, hr %#lx.\n", hr);

    if (0) /* Crash on Windows */
    {
    hr = IApiInformationStatics_IsTypePresent(statics, str, NULL);
    ok(hr == E_INVALIDARG, "IsTypePresent failed, hr %#lx.\n", hr);
    }

    ret = FALSE;
    hr = IApiInformationStatics_IsTypePresent(statics, str, &ret);
    ok(hr == S_OK, "IsTypePresent failed, hr %#lx.\n", hr);
    ok(ret == TRUE, "IsTypePresent returned FALSE.\n");

    WindowsDeleteString(str);

    for (i = 0; i < ARRAY_SIZE(types); ++i)
    {
        winetest_push_context("%s", debugstr_w(types[i].name));
        hr = WindowsCreateString(types[i].name, wcslen(types[i].name), &str);
        ok(hr == S_OK, "got hr %#lx.\n", hr);
        ret = !types[i].present;
        hr = IApiInformationStatics_IsTypePresent(statics, str, &ret);
        ok(hr == types[i].hr, "got hr %#lx.\n", hr);
        if (SUCCEEDED(hr)) ok(ret == types[i].present, "got %d.\n", ret);
        WindowsDeleteString(str);
        winetest_pop_context();
    }

    /* IsMethodPresent() */
    hr = WindowsCreateString(L"Windows.Foundation.Metadata.IApiInformationStatics",
            wcslen(L"Windows.Foundation.Metadata.IApiInformationStatics"), &str);
    ok(hr == S_OK, "WindowsCreateString failed, hr %#lx.\n", hr);
    hr = WindowsCreateString(L"IsTypePresent", wcslen(L"IsTypePresent"), &str2);
    ok(hr == S_OK, "WindowsCreateString failed, hr %#lx.\n", hr);

    hr = IApiInformationStatics_IsMethodPresent(statics, NULL, str2, &ret);
    ok(hr == E_INVALIDARG, "IsMethodPresent failed, hr %#lx.\n", hr);

    ret = TRUE;
    hr = IApiInformationStatics_IsMethodPresent(statics, str, NULL, &ret);
    ok(hr == S_OK, "IsMethodPresent failed, hr %#lx.\n", hr);
    ok(ret == FALSE, "IsMethodPresent returned TRUE.\n");

    if (0) /* Crash on Windows */
    {
    hr = IApiInformationStatics_IsMethodPresent(statics, str, str2, NULL);
    ok(hr == E_INVALIDARG, "IsMethodPresent failed, hr %#lx.\n", hr);
    }

    ret = FALSE;
    hr = IApiInformationStatics_IsMethodPresent(statics, str, str2, &ret);
    ok(hr == S_OK, "IsMethodPresent failed, hr %#lx.\n", hr);
    todo_wine
    ok(ret == TRUE, "IsMethodPresent returned FALSE.\n");

    /* IsMethodPresentWithArity() */
    hr = IApiInformationStatics_IsMethodPresentWithArity(statics, NULL, str2, 1, &ret);
    ok(hr == E_INVALIDARG, "IsMethodPresentWithArity failed, hr %#lx.\n", hr);

    ret = TRUE;
    hr = IApiInformationStatics_IsMethodPresentWithArity(statics, str, NULL, 1, &ret);
    ok(hr == S_OK, "IsMethodPresentWithArity failed, hr %#lx.\n", hr);
    ok(ret == FALSE, "IsMethodPresentWithArity returned FALSE.\n");

    ret = TRUE;
    hr = IApiInformationStatics_IsMethodPresentWithArity(statics, str, str2, 0, &ret);
    ok(hr == S_OK, "IsMethodPresentWithArity failed, hr %#lx.\n", hr);
    ok(ret == FALSE, "IsMethodPresentWithArity returned FALSE.\n");

    ret = TRUE;
    hr = IApiInformationStatics_IsMethodPresentWithArity(statics, str, str2, 2, &ret);
    ok(hr == S_OK, "IsMethodPresentWithArity failed, hr %#lx.\n", hr);
    ok(ret == FALSE, "IsMethodPresentWithArity returned FALSE.\n");

    if (0) /* Crash on Windows */
    {
    hr = IApiInformationStatics_IsMethodPresentWithArity(statics, str, str2, 1, NULL);
    ok(hr == E_INVALIDARG, "IsMethodPresentWithArity failed, hr %#lx.\n", hr);
    }

    ret = FALSE;
    hr = IApiInformationStatics_IsMethodPresentWithArity(statics, str, str2, 1, &ret);
    ok(hr == S_OK, "IsMethodPresentWithArity failed, hr %#lx.\n", hr);
    todo_wine
    ok(ret == TRUE, "IsMethodPresentWithArity returned FALSE.\n");

    WindowsDeleteString(str2);
    WindowsDeleteString(str);

    /* IsEventPresent() */
    hr = WindowsCreateString(L"Windows.Devices.Enumeration.IDeviceWatcher",
            wcslen(L"Windows.Devices.Enumeration.IDeviceWatcher"), &str);
    ok(hr == S_OK, "WindowsCreateString failed, hr %#lx.\n", hr);
    hr = WindowsCreateString(L"Added", wcslen(L"Added"), &str2);
    ok(hr == S_OK, "WindowsCreateString failed, hr %#lx.\n", hr);

    hr = IApiInformationStatics_IsEventPresent(statics, NULL, str2, &ret);
    ok(hr == E_INVALIDARG, "IsEventPresent failed, hr %#lx.\n", hr);

    ret = TRUE;
    hr = IApiInformationStatics_IsEventPresent(statics, str, NULL, &ret);
    ok(hr == S_OK, "IsEventPresent failed, hr %#lx.\n", hr);
    ok(ret == FALSE, "IsEventPresent returned FALSE.\n");

    if (0) /* Crash on Windows */
    {
    hr = IApiInformationStatics_IsEventPresent(statics, str, str2, NULL);
    ok(hr == E_INVALIDARG, "IsEventPresent failed, hr %#lx.\n", hr);
    }

    ret = FALSE;
    hr = IApiInformationStatics_IsEventPresent(statics, str, str2, &ret);
    ok(hr == S_OK, "IsEventPresent failed, hr %#lx.\n", hr);
    todo_wine
    ok(ret == TRUE, "IsEventPresent returned FALSE.\n");

    WindowsDeleteString(str2);
    WindowsDeleteString(str);

    /* IsPropertyPresent() */
    hr = WindowsCreateString(L"Windows.Devices.Enumeration.IDeviceWatcher",
            wcslen(L"Windows.Devices.Enumeration.IDeviceWatcher"), &str);
    ok(hr == S_OK, "WindowsCreateString failed, hr %#lx.\n", hr);
    hr = WindowsCreateString(L"Status", wcslen(L"Status"), &str2);
    ok(hr == S_OK, "WindowsCreateString failed, hr %#lx.\n", hr);

    hr = IApiInformationStatics_IsPropertyPresent(statics, NULL, str2, &ret);
    ok(hr == E_INVALIDARG, "IsPropertyPresent failed, hr %#lx.\n", hr);

    ret = TRUE;
    hr = IApiInformationStatics_IsPropertyPresent(statics, str, NULL, &ret);
    ok(hr == S_OK, "IsPropertyPresent failed, hr %#lx.\n", hr);
    ok(ret == FALSE, "IsPropertyPresent returned TRUE.\n");

    if (0) /* Crash on Windows */
    {
    hr = IApiInformationStatics_IsPropertyPresent(statics, str, str2, NULL);
    ok(hr == E_INVALIDARG, "IsPropertyPresent failed, hr %#lx.\n", hr);
    }

    ret = FALSE;
    hr = IApiInformationStatics_IsPropertyPresent(statics, str, str2, &ret);
    ok(hr == S_OK, "IsPropertyPresent failed, hr %#lx.\n", hr);
    todo_wine
    ok(ret == TRUE, "IsPropertyPresent returned FALSE.\n");

    WindowsDeleteString(str2);
    WindowsDeleteString(str);

    /* IsReadOnlyPropertyPresent() */
    hr = WindowsCreateString(L"Windows.Devices.Enumeration.IDeviceWatcher",
            wcslen(L"Windows.Devices.Enumeration.IDeviceWatcher"), &str);
    ok(hr == S_OK, "WindowsCreateString failed, hr %#lx.\n", hr);
    hr = WindowsCreateString(L"Id", wcslen(L"Id"), &str2);
    ok(hr == S_OK, "WindowsCreateString failed, hr %#lx.\n", hr);

    hr = IApiInformationStatics_IsReadOnlyPropertyPresent(statics, NULL, str2, &ret);
    ok(hr == E_INVALIDARG, "IsReadOnlyPropertyPresent failed, hr %#lx.\n", hr);

    ret = TRUE;
    hr = IApiInformationStatics_IsReadOnlyPropertyPresent(statics, str, NULL, &ret);
    ok(hr == S_OK, "IsReadOnlyPropertyPresent failed, hr %#lx.\n", hr);
    ok(ret == FALSE, "IsReadOnlyPropertyPresent returned TRUE.\n");

    if (0) /* Crash on Windows */
    {
    hr = IApiInformationStatics_IsReadOnlyPropertyPresent(statics, str, str2, NULL);
    ok(hr == E_INVALIDARG, "IsReadOnlyPropertyPresent failed, hr %#lx.\n", hr);
    }

    ret = TRUE;
    hr = IApiInformationStatics_IsReadOnlyPropertyPresent(statics, str, str2, &ret);
    ok(hr == S_OK, "IsReadOnlyPropertyPresent failed, hr %#lx.\n", hr);
    ok(ret == FALSE, "IsReadOnlyPropertyPresent returned TRUE.\n");

    WindowsDeleteString(str2);
    WindowsDeleteString(str);

    /* IsWriteablePropertyPresent() */
    hr = WindowsCreateString(L"Windows.Gaming.Input.ForceFeedback.IForceFeedbackEffect",
            wcslen(L"Windows.Gaming.Input.ForceFeedback.IForceFeedbackEffect"), &str);
    ok(hr == S_OK, "WindowsCreateString failed, hr %#lx.\n", hr);
    hr = WindowsCreateString(L"Gain", wcslen(L"Gain"), &str2);
    ok(hr == S_OK, "WindowsCreateString failed, hr %#lx.\n", hr);

    hr = IApiInformationStatics_IsWriteablePropertyPresent(statics, NULL, str2, &ret);
    ok(hr == E_INVALIDARG, "IsWriteablePropertyPresent failed, hr %#lx.\n", hr);

    ret = TRUE;
    hr = IApiInformationStatics_IsWriteablePropertyPresent(statics, str, NULL, &ret);
    ok(hr == S_OK, "IsWriteablePropertyPresent failed, hr %#lx.\n", hr);
    ok(ret == FALSE, "IsWriteablePropertyPresent returned TRUE.\n");

    if (0) /* Crash on Windows */
    {
    hr = IApiInformationStatics_IsWriteablePropertyPresent(statics, str, str2, NULL);
    ok(hr == E_INVALIDARG, "IsWriteablePropertyPresent failed, hr %#lx.\n", hr);
    }

    ret = FALSE;
    hr = IApiInformationStatics_IsWriteablePropertyPresent(statics, str, str2, &ret);
    ok(hr == S_OK, "IsWriteablePropertyPresent failed, hr %#lx.\n", hr);
    todo_wine
    ok(ret == TRUE || broken(ret == FALSE) /* Win10 1507 */,
            "IsWriteablePropertyPresent returned FALSE.\n");

    WindowsDeleteString(str2);
    WindowsDeleteString(str);

    /* IsEnumNamedValuePresent */
    hr = WindowsCreateString(L"Windows.Foundation.Metadata.GCPressureAmount",
            wcslen(L"Windows.Foundation.Metadata.GCPressureAmount"), &str);
    ok(hr == S_OK, "WindowsCreateString failed, hr %#lx.\n", hr);
    hr = WindowsCreateString(L"Low", wcslen(L"Low"), &str2);
    ok(hr == S_OK, "WindowsCreateString failed, hr %#lx.\n", hr);

    hr = IApiInformationStatics_IsEnumNamedValuePresent(statics, NULL, str2, &ret);
    ok(hr == E_INVALIDARG, "IsEnumNamedValuePresent failed, hr %#lx.\n", hr);

    ret = TRUE;
    hr = IApiInformationStatics_IsEnumNamedValuePresent(statics, str, NULL, &ret);
    ok(hr == S_OK, "IsEnumNamedValuePresent failed, hr %#lx.\n", hr);
    ok(ret == FALSE, "IsEnumNamedValuePresent returned TRUE.\n");

    if (0) /* Crash on Windows */
    {
    hr = IApiInformationStatics_IsEnumNamedValuePresent(statics, str, str2, NULL);
    ok(hr == E_INVALIDARG, "IsEnumNamedValuePresent failed, hr %#lx.\n", hr);
    }

    ret = FALSE;
    hr = IApiInformationStatics_IsEnumNamedValuePresent(statics, str, str2, &ret);
    ok(hr == S_OK, "IsEnumNamedValuePresent failed, hr %#lx.\n", hr);
    todo_wine
    ok(ret == TRUE, "IsEnumNamedValuePresent returned FALSE.\n");

    ret = TRUE;
    hr = IApiInformationStatics_IsEnumNamedValuePresent(statics, str, str, &ret);
    ok(hr == S_OK, "IsEnumNamedValuePresent failed, hr %#lx.\n", hr);
    ok(ret == FALSE, "IsEnumNamedValuePresent returned TRUE.\n");

    WindowsDeleteString(str2);
    WindowsDeleteString(str);

    /* the case of the names counts */
    {
        static const struct { const WCHAR *type, *value; BOOLEAN present; } tests[] =
        {
            { L"Windows.ApplicationModel.Store.Preview.StoreSystemFeature", L"ArchitectureX86", TRUE },
            { L"Windows.ApplicationModel.Store.Preview.StoreSystemFeature", L"Memory20GB", TRUE },
            { L"Windows.ApplicationModel.Store.Preview.StoreSystemFeature", L"ResolutionWxgaOr720P", TRUE },
            { L"Windows.ApplicationModel.Store.Preview.StoreSystemFeature", L"memory20gb", FALSE },
            { L"Windows.ApplicationModel.Store.Preview.StoreSystemFeature", L"Memory20G", FALSE },
            { L"Windows.ApplicationModel.Store.Preview.StoreConfiguration", L"Memory20GB", FALSE },
            { L"Windows.No.Such", L"Low", FALSE },
        };
        unsigned int i;

        for (i = 0; i < ARRAY_SIZE(tests); ++i)
        {
            WindowsCreateString(tests[i].type, wcslen(tests[i].type), &str);
            WindowsCreateString(tests[i].value, wcslen(tests[i].value), &str2);
            ret = !tests[i].present;
            hr = IApiInformationStatics_IsEnumNamedValuePresent(statics, str, str2, &ret);
            ok(hr == S_OK, "%u: got hr %#lx.\n", i, hr);
            ok(ret == tests[i].present, "%u: got %d.\n", i, ret);
            if (!i)
            {
                ret = FALSE;
                hr = IApiInformationStatics_IsTypePresent(statics, str, &ret);
                ok(hr == S_OK && ret, "got hr %#lx, %d.\n", hr, ret);
            }
            WindowsDeleteString(str2);
            WindowsDeleteString(str);
        }
    }

    /* IsApiContractPresentByMajor */
    hr = WindowsCreateString(L"Windows.Foundation.FoundationContract",
            wcslen(L"Windows.Foundation.FoundationContract"), &str);
    ok(hr == S_OK, "WindowsCreateString failed, hr %#lx.\n", hr);

    hr = IApiInformationStatics_IsApiContractPresentByMajor(statics, NULL, 1, &ret);
    ok(hr == E_INVALIDARG, "IsApiContractPresentByMajor failed, hr %#lx.\n", hr);

    if (0) /* Crash on Windows */
    {
    hr = IApiInformationStatics_IsApiContractPresentByMajor(statics, str, 1, NULL);
    ok(hr == E_INVALIDARG, "IsApiContractPresentByMajor failed, hr %#lx.\n", hr);
    }

    ret = FALSE;
    hr = IApiInformationStatics_IsApiContractPresentByMajor(statics, str, 1, &ret);
    ok(hr == S_OK, "IsApiContractPresentByMajor failed, hr %#lx.\n", hr);
    ok(ret == TRUE, "IsApiContractPresentByMajor returned FALSE.\n");

    ret = FALSE;
    hr = IApiInformationStatics_IsApiContractPresentByMajor(statics, str, 0, &ret);
    ok(hr == S_OK, "IsApiContractPresentByMajor failed, hr %#lx.\n", hr);
    ok(ret == TRUE, "IsApiContractPresentByMajor returned FALSE.\n");

    ret = TRUE;
    hr = IApiInformationStatics_IsApiContractPresentByMajor(statics, str, 999, &ret);
    ok(hr == S_OK, "IsApiContractPresentByMajor failed, hr %#lx.\n", hr);
    ok(ret == FALSE, "IsApiContractPresentByMajor returned TRUE.\n");

    WindowsDeleteString(str);

    /* applications ask for this one before they use FullTrustProcessLauncher */
    hr = WindowsCreateString(L"Windows.ApplicationModel.FullTrustAppContract",
            wcslen(L"Windows.ApplicationModel.FullTrustAppContract"), &str);
    ok(hr == S_OK, "WindowsCreateString failed, hr %#lx.\n", hr);

    ret = FALSE;
    hr = IApiInformationStatics_IsApiContractPresentByMajor(statics, str, 1, &ret);
    ok(hr == S_OK, "IsApiContractPresentByMajor failed, hr %#lx.\n", hr);
    ok(ret == TRUE, "IsApiContractPresentByMajor returned FALSE.\n");

    ret = FALSE;
    hr = IApiInformationStatics_IsApiContractPresentByMajorAndMinor(statics, str, 1, 0, &ret);
    ok(hr == S_OK, "IsApiContractPresentByMajorAndMinor failed, hr %#lx.\n", hr);
    ok(ret == TRUE, "IsApiContractPresentByMajorAndMinor returned FALSE.\n");

    ret = TRUE;
    hr = IApiInformationStatics_IsApiContractPresentByMajor(statics, str, 999, &ret);
    ok(hr == S_OK, "IsApiContractPresentByMajor failed, hr %#lx.\n", hr);
    ok(ret == FALSE, "IsApiContractPresentByMajor returned TRUE.\n");

    WindowsDeleteString(str);

    /* IsApiContractPresentByMajorAndMinor */
    hr = WindowsCreateString(L"Windows.Foundation.FoundationContract",
            wcslen(L"Windows.Foundation.FoundationContract"), &str);
    ok(hr == S_OK, "WindowsCreateString failed, hr %#lx.\n", hr);

    hr = IApiInformationStatics_IsApiContractPresentByMajorAndMinor(statics, NULL, 1, 0, &ret);
    ok(hr == E_INVALIDARG, "IsApiContractPresentByMajorAndMinor failed, hr %#lx.\n", hr);

    if (0) /* Crash on Windows */
    {
    hr = IApiInformationStatics_IsApiContractPresentByMajorAndMinor(statics, str, 1, 0, NULL);
    ok(hr == E_INVALIDARG, "IsApiContractPresentByMajorAndMinor failed, hr %#lx.\n", hr);
    }

    ret = FALSE;
    hr = IApiInformationStatics_IsApiContractPresentByMajorAndMinor(statics, str, 1, 0, &ret);
    ok(hr == S_OK, "IsApiContractPresentByMajorAndMinor failed, hr %#lx.\n", hr);
    ok(ret == TRUE, "IsApiContractPresentByMajorAndMinor returned FALSE.\n");

    ret = FALSE;
    hr = IApiInformationStatics_IsApiContractPresentByMajorAndMinor(statics, str, 0, 999, &ret);
    ok(hr == S_OK, "IsApiContractPresentByMajorAndMinor failed, hr %#lx.\n", hr);
    ok(ret == TRUE, "IsApiContractPresentByMajorAndMinor returned FALSE.\n");

    ret = FALSE;
    hr = IApiInformationStatics_IsApiContractPresentByMajorAndMinor(statics, str, 1, 999, &ret);
    ok(hr == S_OK, "IsApiContractPresentByMajorAndMinor failed, hr %#lx.\n", hr);
    ok(ret == TRUE || broken(ret == FALSE) /* Win10 1507 */,
            "IsApiContractPresentByMajorAndMinor returned FALSE.\n");

    ret = TRUE;
    hr = IApiInformationStatics_IsApiContractPresentByMajorAndMinor(statics, str, 999, 999, &ret);
    ok(hr == S_OK, "IsApiContractPresentByMajorAndMinor failed, hr %#lx.\n", hr);
    ok(ret == FALSE, "IsApiContractPresentByMajorAndMinor returned TRUE.\n");

    WindowsDeleteString(str);

    /* Test API contracts presence. */
    for (i = 0; i < ARRAY_SIZE(present_contracts); ++i)
    {
        hr = WindowsCreateString(present_contracts[i].name, wcslen(present_contracts[i].name), &str);
        ok(hr == S_OK, "WindowsCreateString failed, hr %#lx.\n", hr);
        for (j = 0; j <= present_contracts[i].max_major; ++j)
        {
            ret = FALSE;
            hr = IApiInformationStatics_IsApiContractPresentByMajor(statics, str, i, &ret);
            ok(hr == S_OK, "IsApiContractPresentByMajor failed, hr %#lx, i %u, major %u.\n", hr, i, j);
            ok(ret == TRUE, "IsApiContractPresentByMajor returned FALSE, i %u, major %u.\n", i, j);
        }
        WindowsDeleteString(str);
    }

    IApiInformationStatics_Release(statics);
    IAgileObject_Release(agile_object);
    IInspectable_Release(inspectable);
    IActivationFactory_Release(factory);
    RoUninitialize();
}

/* the runtime class name of a property value: Windows.Foundation.IReference`1<T>, IReferenceArray`1<T> for arrays;
 * type is the PropertyType name (UInt8, PointArray, ...) */
#define check_property_value_class(value, type) check_property_value_class_(__LINE__, value, type)
static void check_property_value_class_(int line, IPropertyValue *value, const char *type)
{
    static const char *structs[] = {"DateTime", "TimeSpan", "Point", "Size", "Rect"};
    char element[32], expected[96];
    const WCHAR *buffer;
    TrustLevel trust;
    BOOL array;
    HSTRING name;
    HRESULT hr;
    size_t len;
    int i;

    len = strlen(type);
    array = len > 5 && !strcmp(type + len - 5, "Array");
    snprintf(element, sizeof(element), "%.*s", (int)(array ? len - 5 : len), type);
    snprintf(expected, sizeof(expected), "Windows.Foundation.IReference%s`1<%s", array ? "Array" : "", element);
    for (i = 0; i < ARRAY_SIZE(structs); i++)
        if (!strcmp(element, structs[i]))
            snprintf(expected, sizeof(expected), "Windows.Foundation.IReference%s`1<Windows.Foundation.%s",
                     array ? "Array" : "", element);
    strcat(expected, ">");

    hr = IPropertyValue_GetRuntimeClassName(value, &name);
    ok_(__FILE__, line)(hr == S_OK, "%s: got hr %#lx.\n", type, hr);
    if (hr != S_OK) return;
    buffer = WindowsGetStringRawBuffer(name, NULL);
    for (i = 0; expected[i] && buffer[i] == expected[i]; i++) ;
    ok_(__FILE__, line)(!expected[i] && !buffer[i], "%s: got class %s, expected %s.\n",
                        type, wine_dbgstr_w(buffer), expected);
    WindowsDeleteString(name);

    trust = -1;
    hr = IPropertyValue_GetTrustLevel(value, &trust);
    ok_(__FILE__, line)(hr == S_OK, "%s: got hr %#lx.\n", type, hr);
    ok_(__FILE__, line)(trust == BaseTrust, "%s: got trust level %d.\n", type, trust);
}

static void test_IPropertyValueStatics(void)
{
    static const WCHAR *class_name = L"Windows.Foundation.PropertyValue";
    static const BYTE byte_value = 0x12;
    static const INT16 int16_value = 0x1234;
    static const UINT16 uint16_value = 0x1234;
    static const INT32 int32_value= 0x1234abcd;
    static const UINT32 uint32_value = 0x1234abcd;
    static const INT64 int64_value = 0x12345678abcdef;
    static const UINT64 uint64_value = 0x12345678abcdef;
    static const FLOAT float_value = 1.5;
    static const DOUBLE double_value = 1.5;
    static const WCHAR wchar_value = 0x1234;
    static const boolean boolean_value = TRUE;
    static const struct DateTime datetime_value = {0x12345678abcdef};
    static const struct TimeSpan timespan_value = {0x12345678abcdef};
    static const struct Point point_value = {1, 2};
    static const struct Size size_value = {1, 2};
    static const struct Rect rect_value = {1, 2, 3, 4};
    IAgileObject *agile_object = NULL, *tmp_agile_object = NULL;
    IInspectable *inspectable = NULL, *tmp_inspectable = NULL;
    IPropertyValueStatics *statics = NULL;
    IActivationFactory *factory = NULL;
    IReference_BYTE *iref_byte;
    IReference_INT16 *iref_int16;
    IReference_INT32 *iref_int32;
    IReference_UINT32 *iref_uint32;
    IReference_INT64 *iref_int64;
    IReference_UINT64 *iref_uint64;
    IReference_boolean *iref_boolean;
    IReference_HSTRING *iref_hstring;
    IReference_FLOAT *iref_float;
    IReference_DOUBLE *iref_double;
    IReference_DateTime *iref_datetime;
    IReference_TimeSpan *iref_timespan;
    IReference_GUID *iref_guid;
    IReference_Point *iref_point;
    IReference_Size *iref_size;
    IReference_Rect *iref_rect;
    IPropertyValue *value = NULL;
    enum PropertyType type;
    unsigned int i, count;
    BYTE byte, *ptr_byte;
    HSTRING str, ret_str;
    INT16 ret_int16;
    INT32 ret_int32;
    UINT32 ret_uint32;
    INT64 ret_int64;
    UINT64 ret_uint64;
    FLOAT ret_float;
    DOUBLE ret_double;
    struct DateTime ret_datetime;
    struct TimeSpan ret_timespan;
    GUID ret_guid;
    struct Point ret_point;
    struct Size ret_size;
    struct Rect ret_rect;
    boolean ret;
    HRESULT hr;

    hr = RoInitialize(RO_INIT_MULTITHREADED);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    hr = WindowsCreateString(class_name, wcslen(class_name), &str);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = RoGetActivationFactory(str, &IID_IActivationFactory, (void **)&factory);
    ok(hr == S_OK || broken(hr == REGDB_E_CLASSNOTREG), "RoGetActivationFactory failed, hr %#lx.\n", hr);
    if (hr == REGDB_E_CLASSNOTREG)
    {
        win_skip("%s runtimeclass not registered, skipping tests.\n", wine_dbgstr_w(class_name));
        WindowsDeleteString(str);
        RoUninitialize();
        return;
    }

    hr = IActivationFactory_QueryInterface(factory, &IID_IInspectable, (void **)&inspectable);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    hr = IActivationFactory_QueryInterface(factory, &IID_IAgileObject, (void **)&agile_object);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    hr = IActivationFactory_QueryInterface(factory, &IID_IPropertyValueStatics, (void **)&statics);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    hr = IPropertyValueStatics_QueryInterface(statics, &IID_IInspectable, (void **)&tmp_inspectable);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    ok(tmp_inspectable == inspectable, "QueryInterface IID_IInspectable returned %p, expected %p.\n",
            tmp_inspectable, inspectable);
    IInspectable_Release(tmp_inspectable);
    IInspectable_Release(inspectable);

    hr = IPropertyValueStatics_QueryInterface(statics, &IID_IAgileObject, (void **)&tmp_agile_object);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    ok(tmp_agile_object == agile_object, "QueryInterface IID_IAgileObject returned %p, expected %p.\n",
            tmp_agile_object, agile_object);
    IAgileObject_Release(tmp_agile_object);
    IAgileObject_Release(agile_object);

    /* Parameter checks */
    hr = IPropertyValueStatics_CreateUInt8(statics, 0x12, NULL);
    ok(hr == E_POINTER, "Got unexpected hr %#lx.\n", hr);

    hr = IPropertyValueStatics_CreateUInt8(statics, 0x12, &inspectable);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    hr = IInspectable_QueryInterface(inspectable, &IID_IPropertyValue, (void **)&value);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    ok(value == (IPropertyValue *)inspectable, "Expected the same pointer.\n");
    IInspectable_Release(inspectable);

    hr = IPropertyValue_get_Type(value, NULL);
    ok(hr == E_POINTER, "Got unexpected hr %#lx.\n", hr);

    hr = IPropertyValue_GetBoolean(value, NULL);
    ok(hr == E_POINTER, "Got unexpected hr %#lx.\n", hr);

    hr = IPropertyValue_GetBoolean(value, &ret);
    ok(hr == TYPE_E_TYPEMISMATCH, "Got unexpected hr %#lx.\n", hr);

    hr = IPropertyValueStatics_CreateString(statics, (HSTRING)-1, NULL);
    ok(hr == E_POINTER, "Got unexpected hr %#lx.\n", hr);

    IPropertyValue_Release(value);

    /* Parameter checks for array types */
    hr = IPropertyValueStatics_CreateUInt8Array(statics, 1, NULL, &inspectable);
    ok(hr == E_POINTER, "Got unexpected hr %#lx.\n", hr);

    hr = IPropertyValueStatics_CreateUInt8Array(statics, 1, &byte, NULL);
    ok(hr == E_POINTER, "Got unexpected hr %#lx.\n", hr);

    hr = IPropertyValueStatics_CreateUInt8Array(statics, 1, &byte, &inspectable);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    hr = IInspectable_QueryInterface(inspectable, &IID_IPropertyValue, (void **)&value);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    ok(value == (IPropertyValue *)inspectable, "Expected the same pointer.\n");
    IInspectable_Release(inspectable);

    hr = IPropertyValue_get_Type(value, NULL);
    ok(hr == E_POINTER, "Got unexpected hr %#lx.\n", hr);

    hr = IPropertyValue_GetBoolean(value, NULL);
    ok(hr == E_POINTER, "Got unexpected hr %#lx.\n", hr);

    hr = IPropertyValue_GetBoolean(value, &ret);
    ok(hr == TYPE_E_TYPEMISMATCH, "Got unexpected hr %#lx.\n", hr);

    hr = IPropertyValue_GetUInt8Array(value, NULL, &ptr_byte);
    ok(hr == E_POINTER, "Got unexpected hr %#lx.\n", hr);

    hr = IPropertyValue_GetUInt8Array(value, &count, NULL);
    ok(hr == E_POINTER, "Got unexpected hr %#lx.\n", hr);

    hr = IPropertyValue_GetUInt8Array(value, &count, &ptr_byte);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    /* A receive array: each call returns a copy that the caller frees */
    {
        BYTE *ptr_byte2 = NULL;

        hr = IPropertyValue_GetUInt8Array(value, &count, &ptr_byte2);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        ok(count == 1, "Got count %u.\n", count);
        ok(ptr_byte2 && ptr_byte2 != ptr_byte, "Got the same array %p.\n", ptr_byte2);
        ok(ptr_byte2 && ptr_byte2[0] == byte, "Got %#x.\n", ptr_byte2 ? ptr_byte2[0] : 0);
        CoTaskMemFree(ptr_byte2);
        CoTaskMemFree(ptr_byte);
    }

    IPropertyValue_Release(value);

    /* The strings of a string array are the caller's, and the array keeps its own */
    {
        HSTRING strings[2], *got = NULL, *got2 = NULL;
        UINT32 n = 0, n2 = 0, i;
        INT32 order = 1;

        WindowsCreateString(L"one", 3, &strings[0]);
        WindowsCreateString(L"two", 3, &strings[1]);
        hr = IPropertyValueStatics_CreateStringArray(statics, 2, strings, &inspectable);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        hr = IInspectable_QueryInterface(inspectable, &IID_IPropertyValue, (void **)&value);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        IInspectable_Release(inspectable);
        hr = IPropertyValue_GetStringArray(value, &n, &got);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        ok(n == 2, "Got count %u.\n", n);
        for (i = 0; i < n; ++i) WindowsDeleteString(got[i]);
        CoTaskMemFree(got);
        hr = IPropertyValue_GetStringArray(value, &n2, &got2);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        ok(n2 == 2, "Got count %u.\n", n2);
        if (n2 == 2)
        {
            WindowsCompareStringOrdinal(got2[1], strings[1], &order);
            ok(!order, "Got %s.\n", debugstr_hstring(got2[1]));
        }
        for (i = 0; i < n2; ++i) WindowsDeleteString(got2[i]);
        CoTaskMemFree(got2);

        /* IReferenceArray<String>, as .NET reads it; no other T */
        {
            static const GUID iid_strings = {0x0385688e, 0xe3c7, 0x5c5e, {0xa3, 0x89, 0x55, 0x24, 0xed, 0xe3, 0x49, 0xf1}};
            static const GUID iid_uints = {0x97374b68, 0xeb87, 0x56cc, {0xb1, 0x8e, 0x27, 0xef, 0x0f, 0x9c, 0xfc, 0x0c}};
            HRESULT (STDMETHODCALLTYPE *get_Value)(IInspectable *iface, UINT32 *value_size, void **value);
            IInspectable *array, *other;
            UINT32 number = 5, *numbers = NULL;
            IUnknown *unknown, *unknown2;

            hr = IPropertyValue_QueryInterface(value, &iid_uints, (void **)&other);
            ok(hr == E_NOINTERFACE, "Got unexpected hr %#lx.\n", hr);
            hr = IPropertyValue_QueryInterface(value, &iid_strings, (void **)&array);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            if (hr == S_OK)
            {
                IInspectable_QueryInterface(array, &IID_IUnknown, (void **)&unknown);
                IPropertyValue_QueryInterface(value, &IID_IUnknown, (void **)&unknown2);
                ok(unknown == unknown2, "Got another object.\n");
                IUnknown_Release(unknown);
                IUnknown_Release(unknown2);
                get_Value = (*(void ***)array)[6];
                n2 = 0;
                got2 = NULL;
                hr = get_Value(array, &n2, (void **)&got2);
                ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
                ok(n2 == 2, "Got count %u.\n", n2);
                if (n2 == 2)
                {
                    WindowsCompareStringOrdinal(got2[0], strings[0], &order);
                    ok(!order, "Got %s.\n", debugstr_hstring(got2[0]));
                }
                for (i = 0; i < n2; ++i) WindowsDeleteString(got2[i]);
                CoTaskMemFree(got2);
                IInspectable_Release(array);
            }

            hr = IPropertyValueStatics_CreateUInt32Array(statics, 1, &number, &inspectable);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            hr = IInspectable_QueryInterface(inspectable, &iid_uints, (void **)&array);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            if (hr == S_OK)
            {
                get_Value = (*(void ***)array)[6];
                hr = get_Value(array, &n2, (void **)&numbers);
                ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
                ok(n2 == 1 && numbers && numbers[0] == 5, "Got count %u.\n", n2);
                CoTaskMemFree(numbers);
                IInspectable_Release(array);
            }
            IInspectable_Release(inspectable);
        }
        IPropertyValue_Release(value);
        WindowsDeleteString(strings[0]);
        WindowsDeleteString(strings[1]);
    }

    /* PropertyType_Empty */
    hr = IPropertyValueStatics_CreateEmpty(statics, NULL);
    ok(hr == E_POINTER, "Got unexpected hr %#lx.\n", hr);

    inspectable = (IInspectable *)0xdeadbeef;
    hr = IPropertyValueStatics_CreateEmpty(statics, &inspectable);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    ok(inspectable == NULL, "Got unexpected inspectable.\n");

    /* Test a single property value */
#define TEST_PROPERTY_VALUE(PROPERTY_TYPE, TYPE, VALUE)                                      \
    do                                                                                       \
    {                                                                                        \
        TYPE expected_value;                                                                 \
                                                                                             \
        inspectable = NULL;                                                                  \
        hr = IPropertyValueStatics_Create##PROPERTY_TYPE(statics, VALUE, &inspectable);      \
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);                                     \
        ok(inspectable != NULL, "Got unexpected inspectable.\n");                            \
                                                                                             \
        hr = IInspectable_QueryInterface(inspectable, &IID_IPropertyValue, (void **)&value); \
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);                                     \
        IInspectable_Release(inspectable);                                                   \
                                                                                             \
        hr = IPropertyValue_get_Type(value, &type);                                          \
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);                                     \
        ok(type == PropertyType_##PROPERTY_TYPE, "Got unexpected type %d.\n",                \
           PropertyType_##PROPERTY_TYPE);                                                    \
        check_property_value_class(value, #PROPERTY_TYPE);                                   \
                                                                                             \
        ret = TRUE;                                                                          \
        hr = IPropertyValue_get_IsNumericScalar(value, &ret);                                \
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);                                     \
        ok(ret == FALSE, "Expected not numeric scalar.\n");                                  \
                                                                                             \
        hr = IPropertyValue_Get##PROPERTY_TYPE(value, &expected_value);                      \
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);                                     \
        ok(!memcmp(&VALUE, &expected_value, sizeof(VALUE)), "Got unexpected value.\n");      \
                                                                                             \
        IPropertyValue_Release(value);                                                       \
    } while (0);

    TEST_PROPERTY_VALUE(UInt8, BYTE, byte_value)
    TEST_PROPERTY_VALUE(Int16, INT16, int16_value)
    TEST_PROPERTY_VALUE(UInt16, UINT16, uint16_value)
    TEST_PROPERTY_VALUE(Int32, INT32, int32_value)
    TEST_PROPERTY_VALUE(UInt32, UINT32, uint32_value)
    TEST_PROPERTY_VALUE(Int64, INT64, int64_value)
    TEST_PROPERTY_VALUE(UInt64, UINT64, uint64_value)
    TEST_PROPERTY_VALUE(Single, FLOAT, float_value)
    TEST_PROPERTY_VALUE(Double, DOUBLE, double_value)
    TEST_PROPERTY_VALUE(Char16, WCHAR, wchar_value)
    TEST_PROPERTY_VALUE(Boolean, boolean, boolean_value)
    TEST_PROPERTY_VALUE(String, HSTRING, str)
    TEST_PROPERTY_VALUE(DateTime, DateTime, datetime_value)
    TEST_PROPERTY_VALUE(TimeSpan, TimeSpan, timespan_value)
    TEST_PROPERTY_VALUE(Guid, GUID, IID_IPropertyValue)
    TEST_PROPERTY_VALUE(Point, Point, point_value)
    TEST_PROPERTY_VALUE(Size, Size, size_value)
    TEST_PROPERTY_VALUE(Rect, Rect, rect_value)

#undef TEST_PROPERTY_VALUE

    /* Test property value array */
#define TEST_PROPERTY_COUNT 2
#define TEST_PROPERTY_VALUE_ARRAY(PROPERTY_TYPE, TYPE, VALUE)                                   \
    do                                                                                          \
    {                                                                                           \
        TYPE values[TEST_PROPERTY_COUNT], *expected_values;                                     \
                                                                                                \
        for (i = 0; i < TEST_PROPERTY_COUNT; i++)                                               \
            memcpy(&values[i], &VALUE, sizeof(VALUE));                                          \
                                                                                                \
        hr = IPropertyValueStatics_Create##PROPERTY_TYPE(statics, TEST_PROPERTY_COUNT, values,  \
                                                         NULL);                                 \
        ok(hr == E_POINTER, "Got unexpected hr %#lx.\n", hr);                                   \
                                                                                                \
        inspectable = NULL;                                                                     \
        hr = IPropertyValueStatics_Create##PROPERTY_TYPE(statics, TEST_PROPERTY_COUNT, values,  \
                                                         &inspectable);                         \
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);                                        \
        ok(inspectable != NULL, "Got unexpected inspectable.\n");                               \
                                                                                                \
        hr = IInspectable_QueryInterface(inspectable, &IID_IPropertyValue, (void **)&value);    \
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);                                        \
        IInspectable_Release(inspectable);                                                      \
                                                                                                \
        hr = IPropertyValue_get_Type(value, &type);                                             \
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);                                        \
        ok(type == PropertyType_##PROPERTY_TYPE, "Got unexpected type %d.\n",                   \
           PropertyType_##PROPERTY_TYPE);                                                       \
        check_property_value_class(value, #PROPERTY_TYPE);                                      \
                                                                                                \
        ret = TRUE;                                                                             \
        hr = IPropertyValue_get_IsNumericScalar(value, &ret);                                   \
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);                                        \
        ok(ret == FALSE, "Expected not numeric scalar.\n");                                     \
                                                                                                \
        count = 0;                                                                              \
        hr = IPropertyValue_Get##PROPERTY_TYPE(value, &count, &expected_values);                \
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);                                        \
        ok(count == TEST_PROPERTY_COUNT, "Got unexpected count %u.\n", count);                  \
        ok(expected_values != values, "Got same pointer.\n");                                   \
        for (i = 0; i < TEST_PROPERTY_COUNT; i++)                                               \
            ok(!memcmp(&VALUE, &expected_values[i], sizeof(VALUE)), "Got unexpected value.\n"); \
                                                                                                \
        IPropertyValue_Release(value);                                                          \
    } while (0);

    TEST_PROPERTY_VALUE_ARRAY(UInt8Array, BYTE, byte_value)
    TEST_PROPERTY_VALUE_ARRAY(Int16Array, INT16, int16_value)
    TEST_PROPERTY_VALUE_ARRAY(UInt16Array, UINT16, uint16_value)
    TEST_PROPERTY_VALUE_ARRAY(Int32Array, INT32, int32_value)
    TEST_PROPERTY_VALUE_ARRAY(UInt32Array, UINT32, uint32_value)
    TEST_PROPERTY_VALUE_ARRAY(Int64Array, INT64, int64_value)
    TEST_PROPERTY_VALUE_ARRAY(UInt64Array, UINT64, uint64_value)
    TEST_PROPERTY_VALUE_ARRAY(SingleArray, FLOAT, float_value)
    TEST_PROPERTY_VALUE_ARRAY(DoubleArray, DOUBLE, double_value)
    TEST_PROPERTY_VALUE_ARRAY(Char16Array, WCHAR, wchar_value)
    TEST_PROPERTY_VALUE_ARRAY(BooleanArray, boolean, boolean_value)
    TEST_PROPERTY_VALUE_ARRAY(StringArray, HSTRING, str)
    TEST_PROPERTY_VALUE_ARRAY(DateTimeArray, DateTime, datetime_value)
    TEST_PROPERTY_VALUE_ARRAY(TimeSpanArray, TimeSpan, timespan_value)
    TEST_PROPERTY_VALUE_ARRAY(GuidArray, GUID, IID_IPropertyValue)
    TEST_PROPERTY_VALUE_ARRAY(PointArray, Point, point_value)
    TEST_PROPERTY_VALUE_ARRAY(SizeArray, Size, size_value)
    TEST_PROPERTY_VALUE_ARRAY(RectArray, Rect, rect_value)

#undef TEST_PROPERTY_VALUE_ARRAY
#undef TEST_PROPERTY_COUNT

    /* Test IReference<*> interface */
#define TEST_PROPERTY_VALUE_IREFERENCE(TYPE, IFACE_TYPE, VALUE, RET_OBJ, RET_VALUE)          \
    do                                                                                       \
    {                                                                                        \
        hr = IPropertyValueStatics_Create##TYPE(statics, VALUE, &inspectable);               \
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);                                     \
                                                                                             \
        hr = IInspectable_QueryInterface(inspectable, &IID_IPropertyValue, (void **)&value); \
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);                                     \
        ok(value == (IPropertyValue *)inspectable, "Expected the same pointer.\n");          \
                                                                                             \
        hr = IPropertyValue_QueryInterface(value, &IID_##IFACE_TYPE, (void **)&RET_OBJ);     \
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);                                     \
                                                                                             \
        hr = IFACE_TYPE##_get_Value(RET_OBJ, &RET_VALUE);                                    \
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);                                     \
        ok(!memcmp(&RET_VALUE, &VALUE, sizeof(VALUE)), "Got unexpected value.\n");           \
                                                                                             \
        IFACE_TYPE##_Release(RET_OBJ);                                                       \
        IPropertyValue_Release(value);                                                       \
        IInspectable_Release(inspectable);                                                   \
    } while (0);

    TEST_PROPERTY_VALUE_IREFERENCE(UInt8, IReference_BYTE, byte_value, iref_byte, byte)
    TEST_PROPERTY_VALUE_IREFERENCE(Int16, IReference_INT16, int16_value, iref_int16, ret_int16)
    TEST_PROPERTY_VALUE_IREFERENCE(Int32, IReference_INT32, int32_value, iref_int32, ret_int32)
    TEST_PROPERTY_VALUE_IREFERENCE(UInt32, IReference_UINT32, uint32_value, iref_uint32, ret_uint32)
    TEST_PROPERTY_VALUE_IREFERENCE(Int64, IReference_INT64, int64_value, iref_int64, ret_int64)
    TEST_PROPERTY_VALUE_IREFERENCE(UInt64, IReference_UINT64, uint64_value, iref_uint64, ret_uint64)
    TEST_PROPERTY_VALUE_IREFERENCE(Boolean, IReference_boolean, boolean_value, iref_boolean, ret)
    TEST_PROPERTY_VALUE_IREFERENCE(String, IReference_HSTRING, str, iref_hstring, ret_str)
    TEST_PROPERTY_VALUE_IREFERENCE(Single, IReference_FLOAT, float_value, iref_float, ret_float)
    TEST_PROPERTY_VALUE_IREFERENCE(Double, IReference_DOUBLE, double_value, iref_double, ret_double)
    TEST_PROPERTY_VALUE_IREFERENCE(DateTime, IReference_DateTime, datetime_value, iref_datetime, ret_datetime)
    TEST_PROPERTY_VALUE_IREFERENCE(TimeSpan, IReference_TimeSpan, timespan_value, iref_timespan, ret_timespan)
    TEST_PROPERTY_VALUE_IREFERENCE(Guid, IReference_GUID, IID_IPropertyValue, iref_guid, ret_guid)
    TEST_PROPERTY_VALUE_IREFERENCE(Point, IReference_Point, point_value, iref_point, ret_point)
    TEST_PROPERTY_VALUE_IREFERENCE(Size, IReference_Size, size_value, iref_size, ret_size)
    TEST_PROPERTY_VALUE_IREFERENCE(Rect, IReference_Rect, rect_value, iref_rect, ret_rect)

#undef TEST_PROPERTY_VALUE_IREFERENCE

    IPropertyValueStatics_Release(statics);
    IActivationFactory_Release(factory);
    WindowsDeleteString(str);
    RoUninitialize();
}

#define test_metadata_file_paths(paths, count, exp_path, exp_path_wow64) \
    test_metadata_file_paths_(__LINE__, paths, count, exp_path, exp_path_wow64)
static void test_metadata_file_paths_(int line, HSTRING *paths, UINT32 count, const WCHAR *exp_path,
                                      const WCHAR *exp_path_wow64)
{
    UINT32 i;

    ok_(__FILE__, line)(count == 1, "got count %I32u\n", count);
    if (count)
    {
        const WCHAR *str = WindowsGetStringRawBuffer(paths[0], NULL);

        ok((!is_wow64 && !wcsicmp(str, exp_path)) || (is_wow64 && !wcsicmp(str, exp_path_wow64)) ||
               broken(is_wow64 && !wcsicmp(str, exp_path_wow64)) /* win8, win10 1507 */,
           "got %s\n", wine_dbgstr_w(str));
    }

    for (i = 0; i < count; i++)
        WindowsDeleteString(paths[i]);
    CoTaskMemFree(paths);
}

static void test_RoResolveNamespace(void)
{
    static const WCHAR foundation[] = L"c:\\windows\\system32\\winmetadata\\windows.foundation.winmd";
    static const WCHAR foundation_wow64[] = L"c:\\windows\\sysnative\\winmetadata\\windows.foundation.winmd";
    static const WCHAR networking[] = L"c:\\windows\\system32\\winmetadata\\windows.networking.winmd";
    static const WCHAR networking_wow64[] = L"c:\\windows\\sysnative\\winmetadata\\windows.networking.winmd";
    static const WCHAR ui[] = L"c:\\windows\\system32\\winmetadata\\windows.ui.winmd";
    static const WCHAR ui_wow64[] = L"c:\\windows\\sysnative\\winmetadata\\windows.ui.winmd";
    static const WCHAR ui_xaml[] = L"c:\\windows\\system32\\winmetadata\\windows.ui.xaml.winmd";
    static const WCHAR ui_xaml_wow64[] = L"c:\\windows\\sysnative\\winmetadata\\windows.ui.xaml.winmd";

    static void *dummy = (void *)0xdeadbeef;
    HSTRING name, *paths = dummy, *namespaces = dummy;
    DWORD count = 0xdeadbeef, count2 = 0xdeadbeef, i;
    HSTRING_HEADER hdr;
    HRESULT hr;
    static const struct
    {
        const WCHAR *namespace;
        DWORD        len_namespace;
        const WCHAR *path;
        const WCHAR *path_wow64;
    }
    tests[] =
    {
        { L"Windows.Networking.Connectivity", ARRAY_SIZE(L"Windows.Networking.Connectivity") - 1,
          networking, networking_wow64 },
        { L"Windows.Foundation", ARRAY_SIZE(L"Windows.Foundation") - 1,
          foundation, foundation_wow64 },
        { L"Windows.Foundation.Collections", ARRAY_SIZE(L"Windows.Foundation.Collections") - 1,
            foundation, foundation_wow64 },
        { L"Windows.Foundation.NonExistent", ARRAY_SIZE(L"Windows.Foundation.NonExistent") - 1,
            foundation, foundation_wow64 },
        { L"Windows.UI", ARRAY_SIZE(L"Windows.UI") - 1, ui, ui_wow64 },
        { L"Windows.UI.Xaml", ARRAY_SIZE(L"Windows.UI.Xaml") - 1, ui_xaml, ui_xaml_wow64 },
    };

    hr = RoInitialize(RO_INIT_MULTITHREADED);
    ok(hr == S_OK, "got %#lx\n", hr);

    hr = RoResolveNamespace(NULL, NULL, 0, NULL, &count, &paths, &count2, &namespaces);
    ok(hr == E_INVALIDARG, "got hr %#lx\n", hr);
    ok(!count, "got count %lu\n", count);
    ok(!count2, "got count2 %lu\n", count2);
    ok(!paths, "got paths %p\n", paths);
    ok(!namespaces, "got namespaces %p\n", namespaces);

    paths = dummy;
    count = 0xdeadbeef;
    WindowsCreateStringReference(L"Windows.Foundation\0", wcslen(L"Windows.Foundation") + 1, &hdr, &name);
    hr = RoResolveNamespace(name, NULL, 0, NULL, &count, &paths, NULL, NULL);
    ok(hr == E_INVALIDARG, "got hr %#lx\n", hr);
    ok(!count, "got count %lu\n", count);
    ok(!paths, "got paths %p\n", paths);

    WindowsCreateStringReference(L"Windows..Foundation", wcslen(L"Windows..Foundation"), &hdr, &name);
    paths = dummy;
    count = 0xdeadbeef;
    hr = RoResolveNamespace(name, NULL, 0, NULL, &count, &paths, NULL, NULL);
    ok(hr == RO_E_METADATA_NAME_NOT_FOUND, "got hr %#lx\n", hr);
    ok(!paths, "got paths %p\n", paths);
    ok(!count, "got count %lu\n", count);

    paths = dummy;
    hr = RoResolveNamespace(name, NULL, 0, NULL, NULL, &paths, NULL, NULL);
    ok(hr == E_INVALIDARG, "got hr %#lx\n", hr);
    ok(!paths, "got paths %p\n", paths);

    count = 0xdeadbeef;
    namespaces = dummy;
    hr = RoResolveNamespace(name, NULL, 0, NULL, &count, NULL, NULL, &namespaces);
    ok(hr == E_INVALIDARG, "got hr %#lx\n", hr);
    ok(!count, "got count %lu\n", count);
    ok(!namespaces, "got namespaces %p\n", namespaces);

    paths = namespaces = dummy;
    hr = RoResolveNamespace(name, NULL, 0, NULL, NULL, &paths, NULL, &namespaces);
    ok(hr == E_INVALIDARG, "got hr %#lx\n", hr);
    ok(!paths, "got paths %p\n", paths);
    ok(!namespaces, "got namespaces %p\n", namespaces);

    count = count2 = 0xdeadbeef;
    hr = RoResolveNamespace(name, NULL, 0, NULL, &count, NULL, &count2, NULL);
    ok(hr == E_INVALIDARG, "got hr %#lx\n", hr);
    ok(!paths, "got paths %p\n", paths);
    ok(!namespaces, "got namespaces %p\n", namespaces);

    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        winetest_push_context("%lu: ", i);
        hr = WindowsCreateString(tests[i].namespace, tests[i].len_namespace, &name);
        ok(hr == S_OK, "got %#lx\n", hr);

        count = 0;
        paths = NULL;
        hr = RoResolveNamespace(name, NULL, 0, NULL, &count, &paths, 0, NULL);
        todo_wine_if(hr == RO_E_METADATA_NAME_NOT_FOUND) ok(hr == S_OK, "got %#lx\n", hr);
        todo_wine_if(hr == RO_E_METADATA_NAME_NOT_FOUND)
            test_metadata_file_paths(paths, count, tests[i].path, tests[i].path_wow64);

        WindowsDeleteString(name);
        winetest_pop_context();
    }

    RoUninitialize();
}

static void test_RoParseTypeName(void)
{
    static const struct
    {
        const WCHAR *type_name;
        HRESULT hr;
        DWORD parts_count;
        const WCHAR *parts[16];
    }
    tests[] =
    {
        /* Invalid type names */
        {L"", E_INVALIDARG},
        {L" ", RO_E_METADATA_INVALID_TYPE_FORMAT},
        {L"`", RO_E_METADATA_INVALID_TYPE_FORMAT},
        {L"<", RO_E_METADATA_INVALID_TYPE_FORMAT},
        {L">", RO_E_METADATA_INVALID_TYPE_FORMAT},
        {L",", RO_E_METADATA_INVALID_TYPE_FORMAT},
        {L"<>", RO_E_METADATA_INVALID_TYPE_FORMAT},
        {L"`<>", RO_E_METADATA_INVALID_TYPE_FORMAT},
        {L"a b", RO_E_METADATA_INVALID_TYPE_FORMAT},
        {L"a,b", RO_E_METADATA_INVALID_TYPE_FORMAT},
        {L"1<>", RO_E_METADATA_INVALID_TYPE_FORMAT},
        {L" a", RO_E_METADATA_INVALID_TYPE_FORMAT},
        {L" a ", RO_E_METADATA_INVALID_TYPE_FORMAT},
        {L"a<", RO_E_METADATA_INVALID_TYPE_FORMAT},
        {L"a<>", RO_E_METADATA_INVALID_TYPE_FORMAT},
        {L"a`<>", RO_E_METADATA_INVALID_TYPE_FORMAT},
        {L"a`1<>", RO_E_METADATA_INVALID_TYPE_FORMAT},
        {L"a<b>", RO_E_METADATA_INVALID_TYPE_FORMAT},
        {L"a`<b> ", RO_E_METADATA_INVALID_TYPE_FORMAT},
        {L"`1<b>", RO_E_METADATA_INVALID_TYPE_FORMAT},
        {L" a`1<b>", RO_E_METADATA_INVALID_TYPE_FORMAT},
        {L"a`1<b>c", RO_E_METADATA_INVALID_TYPE_FORMAT},
        {L"a`1<b,>", RO_E_METADATA_INVALID_TYPE_FORMAT},
        {L"a`2<b, <c, d>>", RO_E_METADATA_INVALID_TYPE_FORMAT},
        {L"a`10<b1, b2, b3, b4, b5, b6, b7, b8, b9, b10>", RO_E_METADATA_INVALID_TYPE_FORMAT},
        {L"a`0xa<b1, b2, b3, b4, b5, b6, b7, b8, b9, b10>", RO_E_METADATA_INVALID_TYPE_FORMAT},
        {L"a`a<b1, b2, b3, b4, b5, b6, b7, b8, b9, b10>", RO_E_METADATA_INVALID_TYPE_FORMAT},
        /* Valid type names */
        {L"1", S_OK, 1, {L"1"}},
        {L"a", S_OK, 1, {L"a"}},
        {L"-", S_OK, 1, {L"-"}},
        {L"a ", S_OK, 1, {L"a"}},
        {L"0`1<b>", S_OK, 2, {L"0`1", L"b"}},
        {L"a`1<b>", S_OK, 2, {L"a`1", L"b"}},
        {L"a`1<b> ", S_OK, 2, {L"a`1", L"b"}},
        {L"a`1<b >", S_OK, 2, {L"a`1", L"b"}},
        {L"a`1< b>", S_OK, 2, {L"a`1", L"b"}},
        {L"a`1< b >", S_OK, 2, {L"a`1", L"b"}},
        {L"a`2<b,c>", S_OK, 3, {L"a`2", L"b", L"c"}},
        {L"a`2<b, c>", S_OK, 3, {L"a`2", L"b", L"c"}},
        {L"a`2<b ,c>", S_OK, 3, {L"a`2", L"b", L"c"}},
        {L"a`2<b , c>", S_OK, 3, {L"a`2", L"b", L"c"}},
        {L"a`3<b, c, d>", S_OK, 4, {L"a`3", L"b", L"c", L"d"}},
        {L"a`1<b`1<c>>", S_OK, 3, {L"a`1", L"b`1", L"c"}},
        {L"a`1<b`2<c, d>>", S_OK, 4, {L"a`1", L"b`2", L"c", L"d"}},
        {L"a`2<b`2<c, d>, e>", S_OK, 5, {L"a`2", L"b`2", L"c", L"d", L"e"}},
        {L"a`2<b, c`2<d, e>>", S_OK, 5, {L"a`2", L"b", L"c`2", L"d", L"e"}},
        {L"a`9<b1, b2, b3, b4, b5, b6, b7, b8, b9>", S_OK, 10, {L"a`9", L"b1", L"b2", L"b3", L"b4", L"b5", L"b6", L"b7", L"b8", L"b9"}},
        {L"Windows.Foundation.IExtensionInformation", S_OK, 1, {L"Windows.Foundation.IExtensionInformation"}},
        {L"Windows.Foundation.IReference`1<Windows.UI.Color>", S_OK, 2, {L"Windows.Foundation.IReference`1", L"Windows.UI.Color"}},
        {L"Windows.Foundation.Collections.IIterator`1<Windows.Foundation.Collections.IMapView`2<Windows.Foundation.Collections.IVector`1<String>, String>>",
         S_OK, 5, {L"Windows.Foundation.Collections.IIterator`1",
                   L"Windows.Foundation.Collections.IMapView`2",
                   L"Windows.Foundation.Collections.IVector`1",
                   L"String",
                   L"String"}},
    };
    HSTRING type_name, *parts;
    const WCHAR *buffer;
    DWORD parts_count;
    unsigned int i, j;
    HRESULT hr;

    /* Parameter checks */
    hr = WindowsCreateString(L"a", 1, &type_name);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    hr = RoParseTypeName(NULL, &parts_count, &parts);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);

    /* Crash on Windows */
    if (0)
    {
    hr = RoParseTypeName(type_name, NULL, &parts);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);

    hr = RoParseTypeName(type_name, &parts_count, NULL);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);
    }

    hr = RoParseTypeName(type_name, &parts_count, &parts);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    ok(parts_count == 1, "Got unexpected %ld.\n", parts_count);
    hr = WindowsDeleteString(parts[0]);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    CoTaskMemFree(parts);
    hr = WindowsDeleteString(type_name);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    /* Parsing checks */
    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        winetest_push_context("%s", wine_dbgstr_w(tests[i].type_name));

        if (tests[i].type_name)
        {
            hr = WindowsCreateString(tests[i].type_name, wcslen(tests[i].type_name), &type_name);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        }
        else
        {
            type_name = NULL;
        }

        parts_count = 0;
        hr = RoParseTypeName(type_name, &parts_count, &parts);
        ok(hr == tests[i].hr, "Got unexpected hr %#lx.\n", hr);
        if (FAILED(hr))
        {
            hr = WindowsDeleteString(type_name);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            winetest_pop_context();
            continue;
        }
        ok(parts_count == tests[i].parts_count, "Got unexpected %lu.\n", parts_count);

        for (j = 0; j < parts_count; j++)
        {
            winetest_push_context("%s", wine_dbgstr_w(tests[i].parts[j]));

            buffer = WindowsGetStringRawBuffer(parts[j], NULL);
            ok(!lstrcmpW(tests[i].parts[j], buffer), "Got unexpected %s.\n", wine_dbgstr_w(buffer));
            hr = WindowsDeleteString(parts[j]);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

            winetest_pop_context();
        }
        CoTaskMemFree(parts);

        hr = WindowsDeleteString(type_name);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        winetest_pop_context();
    }
}

static void test_GuidHelper(void)
{
    static const WCHAR *class_name = L"Windows.Foundation.GuidHelper";
    IGuidHelperStatics *statics;
    GUID empty, first, second;
    HSTRING name;
    boolean equal;
    HRESULT hr;

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( hr == S_OK, "got %#lx\n", hr );

    WindowsCreateString( class_name, wcslen( class_name ), &name );
    hr = RoGetActivationFactory( name, &IID_IGuidHelperStatics, (void **)&statics );
    WindowsDeleteString( name );
    ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ), "RoGetActivationFactory failed, hr %#lx.\n", hr );
    if (hr != S_OK)
    {
        win_skip( "%s runtimeclass not registered, skipping tests.\n", wine_dbgstr_w( class_name ) );
        goto done;
    }

    hr = IGuidHelperStatics_get_Empty( statics, &empty );
    ok( hr == S_OK, "got %#lx\n", hr );
    ok( !memcmp( &empty, &(GUID){0}, sizeof(GUID) ), "got %s\n", debugstr_guid( &empty ) );

    hr = IGuidHelperStatics_CreateNewGuid( statics, &first );
    ok( hr == S_OK, "got %#lx\n", hr );
    hr = IGuidHelperStatics_CreateNewGuid( statics, &second );
    ok( hr == S_OK, "got %#lx\n", hr );
    ok( !IsEqualGUID( &first, &second ), "got the same GUID twice, %s\n", debugstr_guid( &first ) );
    ok( memcmp( &first, &(GUID){0}, sizeof(GUID) ), "got an empty GUID\n" );

    equal = FALSE;
    hr = IGuidHelperStatics_Equals( statics, &first, &first, &equal );
    ok( hr == S_OK && equal, "got hr %#lx, equal %d\n", hr, equal );
    equal = TRUE;
    hr = IGuidHelperStatics_Equals( statics, &first, &second, &equal );
    ok( hr == S_OK && !equal, "got hr %#lx, equal %d\n", hr, equal );

    IGuidHelperStatics_Release( statics );
done:
    RoUninitialize();
}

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

static void test_ValueSet(void)
{
    static const WCHAR *class_name = L"Windows.Foundation.Collections.ValueSet";
    IActivationFactory *activation;
    IMap_HSTRING_IInspectable *map;
    IPropertyValueStatics *propval_statics;
    IInspectable *inspectable, *value, *found;
    IObservableMap_HSTRING_IInspectable *observable_map;
    IIterable_IKeyValuePair_HSTRING_IInspectable *iterable;
    IPropertySet *propset;
    UINT32 size = 0;
    ULONG count = 0;
    HSTRING name, key;
    BOOLEAN replaced;
    IID *iids;
    HRESULT hr;

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( hr == S_OK, "got %#lx\n", hr );

    WindowsCreateString( class_name, wcslen( class_name ), &name );
    hr = RoGetActivationFactory( name, &IID_IActivationFactory, (void **)&activation );
    WindowsDeleteString( name );
    ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ), "RoGetActivationFactory failed, hr %#lx.\n", hr );
    if (hr != S_OK)
    {
        win_skip( "%s runtimeclass not registered, skipping tests.\n", wine_dbgstr_w( class_name ) );
        goto done;
    }
    hr = IActivationFactory_ActivateInstance( activation, &inspectable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (FAILED(hr))
    {
        IActivationFactory_Release( activation );
        goto done;
    }

    hr = IInspectable_GetRuntimeClassName( inspectable, &name );
    ok( hr == S_OK, "got %#lx\n", hr );
    ok( !wcscmp( WindowsGetStringRawBuffer( name, NULL ), class_name ), "got class name %s.\n", debugstr_hstring( name ) );
    WindowsDeleteString( name );
    hr = IInspectable_GetIids( inspectable, &count, &iids );
    ok( hr == S_OK, "got %#lx\n", hr );
    ok( count >= 3, "got %lu interfaces.\n", count );
    CoTaskMemFree( iids );

    hr = IInspectable_QueryInterface( inspectable, &IID_IPropertySet, (void **)&propset );
    ok( hr == S_OK, "got %#lx\n", hr );
    hr = IPropertySet_QueryInterface( propset, &IID_IObservableMap_HSTRING_IInspectable, (void **)&observable_map );
    ok( hr == S_OK, "got %#lx\n", hr );
    IObservableMap_HSTRING_IInspectable_Release( observable_map );
    hr = IPropertySet_QueryInterface( propset, &IID_IIterable_IKeyValuePair_HSTRING_IInspectable, (void **)&iterable );
    ok( hr == S_OK, "got %#lx\n", hr );
    IIterable_IKeyValuePair_HSTRING_IInspectable_Release( iterable );
    hr = IPropertySet_QueryInterface( propset, &IID_IMap_HSTRING_IInspectable, (void **)&map );
    ok( hr == S_OK, "got %#lx\n", hr );
    IPropertySet_Release( propset );

    WindowsCreateString( L"Command", 7, &name );
    hr = IMap_HSTRING_IInspectable_get_Size( map, &size );
    ok( hr == S_OK && !size, "got hr %#lx, size %u\n", hr, size );

    WindowsCreateString( RuntimeClass_Windows_Foundation_PropertyValue,
                         wcslen( RuntimeClass_Windows_Foundation_PropertyValue ), &key );
    hr = RoGetActivationFactory( key, &IID_IPropertyValueStatics, (void **)&propval_statics );
    WindowsDeleteString( key );
    ok( hr == S_OK, "got %#lx\n", hr );
    hr = IPropertyValueStatics_CreateUInt32( propval_statics, 7, &value );
    ok( hr == S_OK, "got %#lx\n", hr );
    IPropertyValueStatics_Release( propval_statics );
    replaced = TRUE;
    hr = IMap_HSTRING_IInspectable_Insert( map, name, value, &replaced );
    ok( hr == S_OK && !replaced, "got hr %#lx, replaced %d\n", hr, replaced );
    hr = IMap_HSTRING_IInspectable_Lookup( map, name, &found );
    ok( hr == S_OK && found == value, "got hr %#lx, value %p\n", hr, found );
    if (hr == S_OK) IInspectable_Release( found );
    hr = IMap_HSTRING_IInspectable_get_Size( map, &size );
    ok( hr == S_OK && size == 1, "got hr %#lx, size %u\n", hr, size );
    IInspectable_Release( value );
    WindowsDeleteString( name );

    IMap_HSTRING_IInspectable_Release( map );
    check_weak_reference( activation, inspectable, &IID_IMap_HSTRING_IInspectable, TRUE );
    IActivationFactory_Release( activation );
done:
    RoUninitialize();
}

/* GetMany writes at most items_size pairs and moves on; a NULL value is a value; Split's views hold disjoint keys */
/* a value whose last Release uses the map it was in */
struct reentrant_value
{
    IInspectable IInspectable_iface;
    LONG ref;
    IMap_HSTRING_IInspectable *map;
    HSTRING key;
    HRESULT lookup_hr;
    BOOL destroyed;
};

static struct reentrant_value *reentrant_value_from_IInspectable( IInspectable *iface )
{
    return CONTAINING_RECORD( iface, struct reentrant_value, IInspectable_iface );
}

static HRESULT WINAPI reentrant_value_QueryInterface( IInspectable *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IAgileObject ))
    {
        IInspectable_AddRef( (*out = iface) );
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI reentrant_value_AddRef( IInspectable *iface )
{
    return InterlockedIncrement( &reentrant_value_from_IInspectable( iface )->ref );
}

static ULONG WINAPI reentrant_value_Release( IInspectable *iface )
{
    struct reentrant_value *impl = reentrant_value_from_IInspectable( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    IInspectable *got = NULL;

    if (!ref)
    {
        impl->lookup_hr = IMap_HSTRING_IInspectable_Lookup( impl->map, impl->key, &got );
        if (got) IInspectable_Release( got );
        impl->destroyed = TRUE;
    }
    return ref;
}

static HRESULT WINAPI reentrant_value_GetIids( IInspectable *iface, ULONG *count, IID **iids )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI reentrant_value_GetRuntimeClassName( IInspectable *iface, HSTRING *name )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI reentrant_value_GetTrustLevel( IInspectable *iface, TrustLevel *level )
{
    return E_NOTIMPL;
}

static const IInspectableVtbl reentrant_value_vtbl =
{
    reentrant_value_QueryInterface,
    reentrant_value_AddRef,
    reentrant_value_Release,
    reentrant_value_GetIids,
    reentrant_value_GetRuntimeClassName,
    reentrant_value_GetTrustLevel,
};

struct reentrant_params
{
    IMap_HSTRING_IInspectable *map;
    HSTRING key;
    int step;               /* 0 replaced by Insert, 1 Remove, 2 Clear */
    struct reentrant_value value;
};

static DWORD WINAPI reentrant_thread( void *arg )
{
    struct reentrant_params *params = arg;
    boolean replaced;

    params->value.IInspectable_iface.lpVtbl = &reentrant_value_vtbl;
    params->value.ref = 1;
    params->value.map = params->map;
    params->value.key = params->key;
    params->value.lookup_hr = 0xdeadbeef;
    IMap_HSTRING_IInspectable_Insert( params->map, params->key, &params->value.IInspectable_iface, &replaced );
    IInspectable_Release( &params->value.IInspectable_iface );

    if (params->step == 0) IMap_HSTRING_IInspectable_Insert( params->map, params->key, NULL, &replaced );
    else if (params->step == 1) IMap_HSTRING_IInspectable_Remove( params->map, params->key );
    else IMap_HSTRING_IInspectable_Clear( params->map );
    return 0;
}

/* the map lets go of a value outside its lock, with the map consistent again (B190) */
static void test_map_reentrant_release( IMap_HSTRING_IInspectable *map )
{
    static const HRESULT expect[] = { S_OK, E_BOUNDS, E_BOUNDS };
    struct reentrant_params params;
    HANDLE thread;
    DWORD ret;

    WindowsCreateString( L"reentrant", 9, &params.key );
    params.map = map;
    for (params.step = 0; params.step < 3; params.step++)
    {
        winetest_push_context( "step %d", params.step );
        memset( &params.value, 0, sizeof(params.value) );
        thread = CreateThread( NULL, 0, reentrant_thread, &params, 0, NULL );
        ret = WaitForSingleObject( thread, 5000 );
        ok( ret == WAIT_OBJECT_0, "the map deadlocked in the value's destructor, ret %lu.\n", ret );
        if (ret != WAIT_OBJECT_0)
        {
            /* the thread holds the map's lock: leave both */
            winetest_pop_context();
            return;
        }
        CloseHandle( thread );
        ok( params.value.destroyed, "the value was not released.\n" );
        ok( params.value.lookup_hr == expect[params.step], "got %#lx.\n", params.value.lookup_hr );
        winetest_pop_context();
    }
    IMap_HSTRING_IInspectable_Clear( map );
    WindowsDeleteString( params.key );
}

static void test_map_iteration(void)
{
    static const WCHAR *class_name = RuntimeClass_Windows_Foundation_Collections_PropertySet;
    static const WCHAR *names[] = {L"a", L"b", L"c"};
    IIterator_IKeyValuePair_HSTRING_IInspectable *iterator;
    IIterable_IKeyValuePair_HSTRING_IInspectable *iterable;
    IMapView_HSTRING_IInspectable *view, *first, *second;
    IKeyValuePair_HSTRING_IInspectable *pairs[2];
    IActivationFactory *factory;
    IMap_HSTRING_IInspectable *map;
    IInspectable *inspectable, *got;
    UINT32 count, i;
    boolean replaced;
    HSTRING name, keys[3];
    HRESULT hr;

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( hr == S_OK, "got %#lx\n", hr );
    WindowsCreateString( class_name, wcslen( class_name ), &name );
    hr = RoGetActivationFactory( name, &IID_IActivationFactory, (void **)&factory );
    WindowsDeleteString( name );
    if (hr != S_OK)
    {
        win_skip( "PropertySet not registered, hr %#lx.\n", hr );
        RoUninitialize();
        return;
    }
    hr = IActivationFactory_ActivateInstance( factory, &inspectable );
    IActivationFactory_Release( factory );
    ok( hr == S_OK, "got %#lx\n", hr );
    hr = IInspectable_QueryInterface( inspectable, &IID_IMap_HSTRING_IInspectable, (void **)&map );
    ok( hr == S_OK, "got %#lx\n", hr );

    for (i = 0; i < 3; ++i)
    {
        WindowsCreateString( names[i], 1, &keys[i] );
        /* every value NULL: legal for IMap<HSTRING, IInspectable> */
        hr = IMap_HSTRING_IInspectable_Insert( map, keys[i], NULL, &replaced );
        ok( hr == S_OK, "Insert %u: got %#lx\n", i, hr );
    }
    got = (IInspectable *)0xdeadbeef;
    hr = IMap_HSTRING_IInspectable_Lookup( map, keys[1], &got );
    ok( hr == S_OK, "got %#lx\n", hr );
    ok( !got, "got %p\n", got );

    hr = IInspectable_QueryInterface( inspectable, &IID_IIterable_IKeyValuePair_HSTRING_IInspectable, (void **)&iterable );
    ok( hr == S_OK, "got %#lx\n", hr );
    hr = IIterable_IKeyValuePair_HSTRING_IInspectable_First( iterable, &iterator );
    ok( hr == S_OK, "got %#lx\n", hr );
    count = 0xdeadbeef;
    hr = IIterator_IKeyValuePair_HSTRING_IInspectable_GetMany( iterator, 2, pairs, &count );
    ok( hr == S_OK, "got %#lx\n", hr );
    ok( count == 2, "got count %u\n", count );
    for (i = 0; i < count && i < 2; ++i) IKeyValuePair_HSTRING_IInspectable_Release( pairs[i] );
    count = 0xdeadbeef;
    hr = IIterator_IKeyValuePair_HSTRING_IInspectable_GetMany( iterator, 2, pairs, &count );
    ok( hr == S_OK, "got %#lx\n", hr );
    ok( count == 1, "got count %u\n", count );
    for (i = 0; i < count && i < 2; ++i) IKeyValuePair_HSTRING_IInspectable_Release( pairs[i] );
    count = 0xdeadbeef;
    hr = IIterator_IKeyValuePair_HSTRING_IInspectable_GetMany( iterator, 2, pairs, &count );
    ok( hr == S_OK, "got %#lx\n", hr );
    ok( count == 0, "got count %u\n", count );
    IIterator_IKeyValuePair_HSTRING_IInspectable_Release( iterator );
    IIterable_IKeyValuePair_HSTRING_IInspectable_Release( iterable );

    hr = IMap_HSTRING_IInspectable_GetView( map, &view );
    ok( hr == S_OK, "got %#lx\n", hr );
    /* Windows 11 splits none of these maps, whatever its size */
    first = second = (void *)0xdeadbeef;
    hr = IMapView_HSTRING_IInspectable_Split( view, &first, &second );
    ok( hr == S_OK, "got %#lx\n", hr );
    ok( !first && !second, "got views %p and %p\n", first, second );
    IMapView_HSTRING_IInspectable_Release( view );

    test_map_reentrant_release( map );

    for (i = 0; i < 3; ++i) WindowsDeleteString( keys[i] );
    IMap_HSTRING_IInspectable_Release( map );
    IInspectable_Release( inspectable );
    RoUninitialize();
}

/* the events of a PropertySet, as measured on Windows 11 */
struct map_changed_handler
{
    IMapChangedEventHandler_HSTRING_IInspectable IMapChangedEventHandler_HSTRING_IInspectable_iface;
    LONG ref;
    IObservableMap_HSTRING_IInspectable *sender;
    IMap_HSTRING_IInspectable *change;      /* tries to change this map in the call */
    EventRegistrationToken remove;          /* takes this handler out in the call */
    int calls;
    CollectionChange last;
    WCHAR key[16];
};

static struct map_changed_handler *impl_from_map_changed_handler( IMapChangedEventHandler_HSTRING_IInspectable *iface )
{
    return CONTAINING_RECORD( iface, struct map_changed_handler, IMapChangedEventHandler_HSTRING_IInspectable_iface );
}

static HRESULT WINAPI map_changed_handler_QueryInterface( IMapChangedEventHandler_HSTRING_IInspectable *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IMapChangedEventHandler_HSTRING_IInspectable ))
    {
        *out = iface;
        IMapChangedEventHandler_HSTRING_IInspectable_AddRef( iface );
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI map_changed_handler_AddRef( IMapChangedEventHandler_HSTRING_IInspectable *iface )
{
    return InterlockedIncrement( &impl_from_map_changed_handler( iface )->ref );
}

static ULONG WINAPI map_changed_handler_Release( IMapChangedEventHandler_HSTRING_IInspectable *iface )
{
    return InterlockedDecrement( &impl_from_map_changed_handler( iface )->ref );
}

static HRESULT WINAPI map_changed_handler_Invoke( IMapChangedEventHandler_HSTRING_IInspectable *iface,
                                                  IObservableMap_HSTRING_IInspectable *sender, IMapChangedEventArgs_HSTRING *args )
{
    struct map_changed_handler *impl = impl_from_map_changed_handler( iface );
    HSTRING str = NULL;
    boolean replaced;
    HRESULT hr;

    impl->calls++;
    ok( sender == impl->sender, "got sender %p\n", sender );
    ok( !!args, "got no arguments\n" );
    if (!args) return S_OK;
    hr = IMapChangedEventArgs_HSTRING_get_CollectionChanged( args, &impl->last );
    ok( hr == S_OK, "got %#lx\n", hr );
    hr = IMapChangedEventArgs_HSTRING_get_Key( args, &str );
    ok( hr == S_OK, "got %#lx\n", hr );
    lstrcpynW( impl->key, WindowsGetStringRawBuffer( str, NULL ), ARRAY_SIZE(impl->key) );
    WindowsDeleteString( str );
    hr = IMapChangedEventArgs_HSTRING_GetRuntimeClassName( args, &str );
    ok( hr == S_OK, "got %#lx\n", hr );
    ok( !wcscmp( WindowsGetStringRawBuffer( str, NULL ), L"Windows.Foundation.Collections.IMapChangedEventArgs`1<String>" ),
        "got %s\n", debugstr_hstring( str ) );
    WindowsDeleteString( str );
    if (impl->change)
    {
        UINT32 before, after;

        IMap_HSTRING_IInspectable_get_Size( impl->change, &before );
        hr = IMap_HSTRING_IInspectable_Insert( impl->change, NULL, NULL, &replaced );
        ok( hr == RO_E_CHANGE_NOTIFICATION_IN_PROGRESS, "got %#lx\n", hr );
        hr = IMap_HSTRING_IInspectable_Remove( impl->change, NULL );
        ok( hr == RO_E_CHANGE_NOTIFICATION_IN_PROGRESS, "got %#lx\n", hr );
        hr = IMap_HSTRING_IInspectable_Clear( impl->change );
        ok( hr == RO_E_CHANGE_NOTIFICATION_IN_PROGRESS, "got %#lx\n", hr );
        IMap_HSTRING_IInspectable_get_Size( impl->change, &after );
        ok( before == after, "got %u then %u entries\n", before, after );
    }
    if (impl->remove.value)
    {
        hr = IObservableMap_HSTRING_IInspectable_remove_MapChanged( sender, impl->remove );
        ok( hr == S_OK, "got %#lx\n", hr );
    }
    return E_FAIL;  /* nobody looks at it */
}

static const IMapChangedEventHandler_HSTRING_IInspectableVtbl map_changed_handler_vtbl =
{
    map_changed_handler_QueryInterface,
    map_changed_handler_AddRef,
    map_changed_handler_Release,
    map_changed_handler_Invoke,
};

#define check_map_changed( handler, count, change, key ) check_map_changed_( __LINE__, handler, count, change, key )
static void check_map_changed_( int line, struct map_changed_handler *handler, int count, CollectionChange change, const WCHAR *key )
{
    ok_(__FILE__, line)( handler->calls == count, "got %d calls\n", handler->calls );
    if (count && handler->calls)
    {
        ok_(__FILE__, line)( handler->last == change, "got change %d\n", handler->last );
        ok_(__FILE__, line)( !wcscmp( handler->key, key ), "got key %s\n", debugstr_w( handler->key ) );
    }
    handler->calls = 0;
}

static void test_map_changed( const WCHAR *class_name )
{
    struct map_changed_handler handler = { { &map_changed_handler_vtbl }, 1 }, second = { { &map_changed_handler_vtbl }, 1 };
    EventRegistrationToken token = { 0 }, token2 = { 0 }, unknown = { 0x7fffffff };
    IObservableMap_HSTRING_IInspectable *observable;
    IActivationFactory *factory;
    IMap_HSTRING_IInspectable *map;
    IInspectable *inspectable;
    HSTRING a, b;
    boolean replaced;
    HRESULT hr;

    if (FAILED(get_activation_factory( class_name, &factory ))) return;
    hr = IActivationFactory_ActivateInstance( factory, &inspectable );
    ok( hr == S_OK, "got %#lx\n", hr );
    hr = IInspectable_QueryInterface( inspectable, &IID_IObservableMap_HSTRING_IInspectable, (void **)&observable );
    ok( hr == S_OK, "got %#lx\n", hr );
    hr = IInspectable_QueryInterface( inspectable, &IID_IMap_HSTRING_IInspectable, (void **)&map );
    ok( hr == S_OK, "got %#lx\n", hr );
    IInspectable_Release( inspectable );
    WindowsCreateString( L"a", 1, &a );
    WindowsCreateString( L"b", 1, &b );
    handler.sender = second.sender = observable;

    hr = IObservableMap_HSTRING_IInspectable_add_MapChanged( observable, NULL, &token );
    ok( hr == E_INVALIDARG, "got %#lx\n", hr );
    hr = IObservableMap_HSTRING_IInspectable_add_MapChanged( observable, &handler.IMapChangedEventHandler_HSTRING_IInspectable_iface, &token );
    ok( hr == S_OK, "got %#lx\n", hr );
    ok( !!token.value, "got no token\n" );

    hr = IMap_HSTRING_IInspectable_Clear( map );
    ok( hr == S_OK, "got %#lx\n", hr );
    check_map_changed( &handler, 0, 0, NULL );
    hr = IMap_HSTRING_IInspectable_Insert( map, a, NULL, &replaced );
    ok( hr == S_OK, "got %#lx\n", hr );
    check_map_changed( &handler, 1, CollectionChange_ItemInserted, L"a" );
    hr = IMap_HSTRING_IInspectable_Insert( map, a, NULL, &replaced );
    ok( hr == S_OK && replaced, "got %#lx, %d\n", hr, replaced );
    check_map_changed( &handler, 1, CollectionChange_ItemChanged, L"a" );
    hr = IMap_HSTRING_IInspectable_Insert( map, b, NULL, &replaced );
    ok( hr == S_OK, "got %#lx\n", hr );
    check_map_changed( &handler, 1, CollectionChange_ItemInserted, L"b" );
    hr = IMap_HSTRING_IInspectable_Remove( map, b );
    ok( hr == S_OK, "got %#lx\n", hr );
    check_map_changed( &handler, 1, CollectionChange_ItemRemoved, L"b" );
    hr = IMap_HSTRING_IInspectable_Remove( map, b );
    ok( hr == E_BOUNDS, "got %#lx\n", hr );
    check_map_changed( &handler, 0, 0, NULL );
    hr = IMap_HSTRING_IInspectable_Insert( map, b, NULL, &replaced );
    ok( hr == S_OK, "got %#lx\n", hr );
    handler.calls = 0;
    /* one event for all entries */
    hr = IMap_HSTRING_IInspectable_Clear( map );
    ok( hr == S_OK, "got %#lx\n", hr );
    check_map_changed( &handler, 1, CollectionChange_Reset, L"" );

    /* the map does not change while its handlers are called; every handler is */
    handler.change = map;
    hr = IObservableMap_HSTRING_IInspectable_add_MapChanged( observable, &second.IMapChangedEventHandler_HSTRING_IInspectable_iface, &token2 );
    ok( hr == S_OK, "got %#lx\n", hr );
    ok( token2.value != token.value, "got the same token\n" );
    hr = IMap_HSTRING_IInspectable_Insert( map, a, NULL, &replaced );
    ok( hr == S_OK, "got %#lx\n", hr );
    check_map_changed( &handler, 1, CollectionChange_ItemInserted, L"a" );
    check_map_changed( &second, 1, CollectionChange_ItemInserted, L"a" );
    handler.change = NULL;

    /* a handler that takes itself out */
    second.remove = token2;
    hr = IMap_HSTRING_IInspectable_Insert( map, b, NULL, &replaced );
    ok( hr == S_OK, "got %#lx\n", hr );
    check_map_changed( &second, 1, CollectionChange_ItemInserted, L"b" );
    ok( second.ref == 1, "got ref %ld\n", second.ref );
    handler.calls = 0;
    hr = IMap_HSTRING_IInspectable_Insert( map, b, NULL, &replaced );
    ok( hr == S_OK, "got %#lx\n", hr );
    check_map_changed( &second, 0, 0, NULL );
    check_map_changed( &handler, 1, CollectionChange_ItemChanged, L"b" );

    hr = IObservableMap_HSTRING_IInspectable_remove_MapChanged( observable, token );
    ok( hr == S_OK, "got %#lx\n", hr );
    ok( handler.ref == 1, "got ref %ld\n", handler.ref );
    hr = IMap_HSTRING_IInspectable_Remove( map, b );
    ok( hr == S_OK, "got %#lx\n", hr );
    check_map_changed( &handler, 0, 0, NULL );

    /* a handler left behind goes with the map */
    hr = IObservableMap_HSTRING_IInspectable_add_MapChanged( observable, &handler.IMapChangedEventHandler_HSTRING_IInspectable_iface, &token );
    ok( hr == S_OK, "got %#lx\n", hr );
    ok( handler.ref > 1, "got ref %ld\n", handler.ref );
    /* last: Windows 11 counts this as one handler less, and the only one left is not called any more */
    hr = IObservableMap_HSTRING_IInspectable_remove_MapChanged( observable, unknown );
    ok( hr == S_OK, "got %#lx\n", hr );
    WindowsDeleteString( a );
    WindowsDeleteString( b );
    IMap_HSTRING_IInspectable_Release( map );
    IObservableMap_HSTRING_IInspectable_Release( observable );
    ok( handler.ref == 1, "got ref %ld\n", handler.ref );
    IActivationFactory_Release( factory );
}

static void test_IPropertySet(void)
{
    static const WCHAR *class_name = RuntimeClass_Windows_Foundation_Collections_PropertySet;
    IActivationFactory *propset_factory;
    IPropertyValueStatics *propval_statics;
    IInspectable *inspectable, *val, *val1, *val2, *val3;
    IPropertySet *propset;
    IMap_HSTRING_IInspectable *map;
    IMapView_HSTRING_IInspectable *map_view;
    IObservableMap_HSTRING_IInspectable *observable_map;
    IIterable_IKeyValuePair_HSTRING_IInspectable *iterable;
    IIterator_IKeyValuePair_HSTRING_IInspectable *iterator;
    IKeyValuePair_HSTRING_IInspectable *pair;
    BOOLEAN boolean;
    HRESULT hr;
    HSTRING name, key1, key2;
    IPropertyValue *propval;
    UINT32 uint32 = 0;

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( hr == S_OK, "got %#lx\n", hr );

    hr = WindowsCreateString( class_name, wcslen( class_name ), &name );
    ok( hr == S_OK, "got %#lx\n", hr );
    hr = RoGetActivationFactory( name, &IID_IActivationFactory, (void **)&propset_factory );
    WindowsDeleteString( name );
    ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ), "RoGetActivationFactory failed, hr %#lx.\n", hr );
    if (hr != S_OK)
    {
        win_skip( "%s runtimeclass not registered, skipping tests.\n", wine_dbgstr_w( class_name ) );
        goto done;
    }

    class_name = RuntimeClass_Windows_Foundation_PropertyValue;
    hr = WindowsCreateString( class_name, wcslen( class_name ), &name );
    ok( hr == S_OK, "got %#lx\n", hr );
    hr = RoGetActivationFactory( name, &IID_IPropertyValueStatics, (void **)&propval_statics);
    WindowsDeleteString( name );
    ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ), "RoGetActivationFactory failed, hr %#lx.\n", hr );
    if (hr != S_OK)
    {
        win_skip( "%s runtimeclass not registered, skipping tests.\n", wine_dbgstr_w( class_name ) );
        IActivationFactory_Release( propset_factory );
        goto done;
    }

    hr = IActivationFactory_ActivateInstance( propset_factory, &inspectable );
    ok( hr == S_OK, "got %#lx\n", hr );
    if (FAILED(hr))
    {
        IPropertyValueStatics_Release( propval_statics );
        IActivationFactory_Release( propset_factory );
        goto done;
    }

    hr = IInspectable_QueryInterface( inspectable, &IID_IPropertySet, (void **)&propset );
    IInspectable_Release( inspectable );
    ok( hr == S_OK, "QueryInterface failed, got %#lx\n", hr );

    hr = IPropertySet_QueryInterface( propset, &IID_IObservableMap_HSTRING_IInspectable, (void **)&observable_map );
    ok( hr == S_OK, "QueryInterface failed, got %#lx\n", hr );
    IObservableMap_HSTRING_IInspectable_Release( observable_map );

    hr = IPropertySet_QueryInterface( propset, &IID_IMap_HSTRING_IInspectable, (void **)&map );
    IPropertySet_Release( propset );
    ok( hr == S_OK, "QueryInterface failed, got %#lx\n", hr );

    boolean = TRUE;
    hr = IMap_HSTRING_IInspectable_HasKey( map, NULL, &boolean );
    ok( hr == S_OK, "HasKey failed, got %#lx\n", hr );
    ok( !boolean, "Got boolean %d.\n", boolean );
    hr = IMap_HSTRING_IInspectable_Lookup( map, NULL, &val );
    ok( hr == E_BOUNDS, "Got hr %#lx\n", hr );

    hr = IPropertyValueStatics_CreateUInt32( propval_statics, 0xdeadbeef, &val1 );
    ok( hr == S_OK, "CreateUInt32 failed, got %#lx\n", hr );
    boolean = TRUE;
    hr = IMap_HSTRING_IInspectable_Insert( map, NULL, val1, &boolean );
    ok( hr == S_OK, "Insert failed, got %#lx\n", hr );
    ok( !boolean, "Got boolean %d.\n", boolean );

    hr = IPropertyValueStatics_CreateUInt32( propval_statics, 0xc0decafe, &val2 );
    ok( hr == S_OK, "CreateUInt32 failed, got %#lx\n", hr );
    boolean = FALSE;
    hr = IMap_HSTRING_IInspectable_Insert( map, NULL, val2, &boolean );
    IInspectable_Release( val2 );
    ok( boolean, "Got boolean %d.\n", boolean );
    ok( hr == S_OK, "Insert failed, got %#lx\n", hr );
    boolean = FALSE;
    hr = IMap_HSTRING_IInspectable_HasKey( map, NULL, &boolean );
    ok( hr == S_OK, "HasKey failed, got %#lx\n", hr );
    ok( boolean, "Got boolean %d.\n", boolean );
    hr = IMap_HSTRING_IInspectable_Lookup( map, NULL, &val );
    ok( hr == S_OK, "Lookup failed, got %#lx\n", hr );
    hr = IInspectable_QueryInterface( val, &IID_IPropertyValue, (void **)&propval );
    IInspectable_Release( val );
    ok( hr == S_OK, "QueryInterface failed, got %#lx\n", hr );
    hr = IPropertyValue_GetUInt32( propval, &uint32 );
    IPropertyValue_Release( propval );
    ok( hr == S_OK, "GetUInt32, got %#lx\n", hr );
    ok( uint32 == 0xc0decafe, "Got uint32 %u\n", uint32 );

    hr = WindowsCreateString( L"foo", 3, &key1 );
    ok( hr == S_OK, "WindowsCreateString failed, got %#lx\n", hr );
    boolean = TRUE;
    hr = IMap_HSTRING_IInspectable_Lookup( map, key1, &val );
    ok( hr == E_BOUNDS, "Got hr %#lx\n", hr );
    hr = IMap_HSTRING_IInspectable_Insert( map, key1, val1, &boolean );
    IInspectable_Release( val1 );
    ok( hr == S_OK, "Insert failed, got %#lx\n", hr );
    ok( !boolean, "Got boolean %d.\n", boolean );
    boolean = FALSE;
    hr = IMap_HSTRING_IInspectable_HasKey( map, key1, &boolean );
    ok( hr == S_OK, "HasKey failed, got %#lx\n", hr );
    ok( boolean, "Got boolean %d.\n", boolean );
    hr = IMap_HSTRING_IInspectable_Lookup( map, key1, &val );
    ok( hr == S_OK, "Lookup failed, got %#lx\n", hr );
    hr = IInspectable_QueryInterface( val, &IID_IPropertyValue, (void **)&propval );
    IInspectable_Release( val );
    ok( hr == S_OK, "QueryInterface failed, got %#lx\n", hr );
    hr = IPropertyValue_GetUInt32( propval, &uint32 );
    IPropertyValue_Release( propval );
    ok( hr == S_OK, "GetUInt32, got %#lx\n", hr );
    ok( uint32 == 0xdeadbeef, "Got uint32 %u\n", uint32 );
    WindowsDeleteString( key1 );

    hr = WindowsCreateString( L"bar", 3, &key2 );
    ok( hr == S_OK, "WindowsCreateString failed, got %#lx\n", hr );
    boolean = TRUE;
    hr = IMap_HSTRING_IInspectable_HasKey( map, key2, &boolean );
    ok( hr == S_OK, "HasKey failed, got %#lx\n", hr );
    ok( !boolean, "Got boolean %d.\n", boolean );
    hr = IPropertyValueStatics_CreateUInt64( propval_statics, 0xdeadbeefdeadbeef, &val3 );
    ok( hr == S_OK, "CreateUInt32 failed, got %#lx\n", hr );
    boolean = TRUE;
    hr = IMap_HSTRING_IInspectable_Insert( map, key2, val3, &boolean );
    IInspectable_Release( val3 );
    ok( hr == S_OK, "Insert failed, got %#lx\n", hr );
    ok( !boolean, "Got boolean %d.\n", boolean );
    boolean = FALSE;
    hr = IMap_HSTRING_IInspectable_HasKey( map, key2, &boolean );
    ok( hr == S_OK, "HasKey failed, got %#lx\n", hr );
    ok( boolean, "Got boolean %d.\n", boolean );
    hr = IMap_HSTRING_IInspectable_Lookup( map, key2, &val );
    ok( hr == S_OK, "Lookup failed, got %#lx\n", hr );
    if (SUCCEEDED(hr))
    {
        IPropertyValue *propval;
        UINT64 uint64 = 0;

        hr = IInspectable_QueryInterface( val, &IID_IPropertyValue, (void **)&propval );
        IInspectable_Release( val );
        ok( hr == S_OK, "QueryInterface failed, got %#lx\n", hr );
        hr = IPropertyValue_GetUInt64( propval, &uint64 );
        IPropertyValue_Release( propval );
        ok( hr == S_OK, "GetUInt32, got %#lx\n", hr );
        ok( uint64 == 0xdeadbeefdeadbeef, "Got uint64 %I64u\n", uint64 );
    }

    check_interface( map, &IID_IAgileObject, TRUE );
    hr = IMap_HSTRING_IInspectable_QueryInterface( map, &IID_IIterable_IKeyValuePair_HSTRING_IInspectable,
                                                   (void **)&iterable );
    ok( hr == S_OK, "QueryInterface failed, got %#lx\n", hr );
    hr = IIterable_IKeyValuePair_HSTRING_IInspectable_First( iterable, &iterator );
    ok( hr == S_OK, "got %#lx\n", hr );
    IIterable_IKeyValuePair_HSTRING_IInspectable_Release( iterable );

    check_interface( iterator, &IID_IAgileObject, TRUE );
    hr = IIterator_IKeyValuePair_HSTRING_IInspectable_get_HasCurrent( iterator, &boolean );
    ok( hr == S_OK, "Got hr %#lx\n", hr );
    ok( boolean == TRUE, "Got %u\n", boolean );

    hr = IIterator_IKeyValuePair_HSTRING_IInspectable_get_Current( iterator, &pair );
    ok( hr == S_OK, "Got hr %#lx\n", hr );
    check_interface( pair, &IID_IAgileObject, TRUE );
    hr = IKeyValuePair_HSTRING_IInspectable_get_Key( pair, &key2 );
    ok( hr == S_OK, "Got %#lx\n", hr );
    WindowsDeleteString( key2 );
    hr = IKeyValuePair_HSTRING_IInspectable_get_Value( pair, &val );
    ok( hr == S_OK, "Got %#lx\n", hr );
    IInspectable_Release( val );

    hr = IMap_HSTRING_IInspectable_GetView( map, &map_view );
    ok( hr == S_OK, "GetView failed, got %#lx\n", hr );

    check_interface( map_view, &IID_IAgileObject, TRUE );
    hr = IMapView_HSTRING_IInspectable_QueryInterface( map_view, &IID_IIterable_IKeyValuePair_HSTRING_IInspectable,
                                                       (void **)&iterable );
    ok( hr == S_OK, "QueryInterface failed, got %#lx\n", hr );
    hr = IMapView_HSTRING_IInspectable_Lookup( map_view, key2, &val );
    ok( hr == S_OK, "Lookup failed, got %#lx\n", hr );
    IInspectable_Release( val );


    /* after map is modified, associated objects are invalidated */
    hr = IMap_HSTRING_IInspectable_Remove( map, key2 );
    ok( hr == S_OK, "Remove failed, got %#lx\n", hr );

    hr = IKeyValuePair_HSTRING_IInspectable_get_Key( pair, &key2 );
    ok( hr == S_OK, "Got %#lx\n", hr );
    WindowsDeleteString( key2 );
    hr = IKeyValuePair_HSTRING_IInspectable_get_Value( pair, &val );
    ok( hr == S_OK, "Got %#lx\n", hr );
    IInspectable_Release( val );
    IKeyValuePair_HSTRING_IInspectable_Release( pair );

    hr = IIterator_IKeyValuePair_HSTRING_IInspectable_get_HasCurrent( iterator, &boolean );
    ok( hr == S_OK, "Got hr %#lx\n", hr );
    ok( boolean == TRUE, "Got %u\n", boolean );
    hr = IIterator_IKeyValuePair_HSTRING_IInspectable_get_Current( iterator, &pair );
    ok( hr == E_CHANGED_STATE, "Got hr %#lx\n", hr );
    IIterator_IKeyValuePair_HSTRING_IInspectable_Release( iterator );

    hr = IMapView_HSTRING_IInspectable_Lookup( map_view, key2, &val );
    ok( hr == E_CHANGED_STATE, "Got hr %#lx\n", hr );
    WindowsDeleteString( key2 );
    hr = IIterable_IKeyValuePair_HSTRING_IInspectable_First( iterable, &iterator );
    ok( hr == E_CHANGED_STATE, "got %#lx\n", hr );
    IIterable_IKeyValuePair_HSTRING_IInspectable_Release( iterable );
    IMapView_HSTRING_IInspectable_Release( map_view );

    hr = IMap_HSTRING_IInspectable_GetView( map, &map_view );
    ok( hr == S_OK, "GetView failed, got %#lx\n", hr );
    hr = IMapView_HSTRING_IInspectable_QueryInterface( map_view, &IID_IIterable_IKeyValuePair_HSTRING_IInspectable,
                                                       (void **)&iterable );
    ok( hr == S_OK, "QueryInterface failed, got %#lx\n", hr );
    hr = IIterable_IKeyValuePair_HSTRING_IInspectable_First( iterable, &iterator );
    ok( hr == S_OK, "got %#lx\n", hr );
    IIterator_IKeyValuePair_HSTRING_IInspectable_Release( iterator );
    IIterable_IKeyValuePair_HSTRING_IInspectable_Release( iterable );
    IMapView_HSTRING_IInspectable_Release( map_view );

    check_weak_reference( propset_factory, map, &IID_IObservableMap_HSTRING_IInspectable, TRUE );
    IActivationFactory_Release( propset_factory );
    IPropertyValueStatics_Release( propval_statics );
done:
    RoUninitialize();
}

DEFINE_ASYNC_COMPLETED_HANDLER(async_uint32_result_handler, IAsyncOperationCompletedHandler_UINT32, IAsyncOperation_UINT32)

static void test_DataWriter(void)
{
    static const WCHAR *in_memory_stream_statics_name = L"Windows.Storage.Streams.InMemoryRandomAccessStream";
    static const WCHAR *data_writer_statics_name = L"Windows.Storage.Streams.DataWriter";
    IAsyncOperationWithProgress_IBuffer_UINT32 *op_with_progress;
    IRandomAccessStream *in_memory_stream = (void *)0xdeadbeef;
    IOutputStream *detached_stream = (void *)0xdeadbeef;
    IOutputStream *output_stream = (void *)0xdeadbeef;
    IActivationFactory *factory = (void *)0xdeadbeef;
    IInspectable *inspectable = (void *)0xdeadbeef;
    const UINT64 uint64_value = 0xdeadbeefcafef00d;
    IDataWriterFactory *data_writer_factory = NULL;
    IAsyncOperation_UINT32 *operation;
    IAsyncOperation_boolean *bool_op;
    IInputStream *input_stream;
    IDataWriter *data_writer;
    BYTE byte_value = 0xab;
    IBuffer *buffer;
    UINT64 value64;
    UINT32 value;
    UINT res, i;
    HRESULT hr;
    BYTE *data;
    LONG ref;

    hr = RoInitialize(RO_INIT_MULTITHREADED);
    ok(hr == S_OK, "got %#lx\n", hr);

    if (FAILED(hr = get_activation_factory(data_writer_statics_name, &factory)))
    {
        RoUninitialize();
        return;
    }

    hr = IActivationFactory_ActivateInstance(factory, &inspectable);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    hr = IActivationFactory_QueryInterface(factory, &IID_IDataWriterFactory, (void **)&data_writer_factory);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    IActivationFactory_Release(factory);

    hr = IInspectable_QueryInterface(inspectable, &IID_IDataWriter, (void **)&data_writer);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    IInspectable_Release(inspectable);

    check_interface(data_writer, &IID_IAgileObject, TRUE);

    hr = IDataWriter_DetachStream(data_writer, &output_stream);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    ok(!output_stream, "got stream %p.\n", output_stream);

    hr = IDataWriter_WriteBytes(data_writer, 8, (BYTE *)&uint64_value);
    ok(hr == S_OK, "got hr %#lx.\n", hr);

    hr = IDataWriter_StoreAsync(data_writer, &operation);
    ok(hr == HRESULT_FROM_WIN32(ERROR_INVALID_OPERATION), "got hr %#lx.\n", hr);
    hr = IDataWriter_FlushAsync(data_writer, &bool_op);
    ok(hr == HRESULT_FROM_WIN32(ERROR_INVALID_OPERATION), "got hr %#lx.\n", hr);

    hr = IDataWriter_DetachBuffer(data_writer, &buffer);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    hr = IBuffer_get_Length(buffer, &value);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    ok(value == 8, "got length %u.\n", value);

    data = buffer_get_data(buffer);
    memcpy(&value64, data, sizeof(value64));
    ok(value64 == uint64_value, "got %I64x.\n", value64);

    IBuffer_Release(buffer);

    ref = IDataWriter_Release(data_writer);
    ok(ref == 0, "got ref %ld.\n", ref);

    get_activation_factory(in_memory_stream_statics_name, &factory);

    hr = IActivationFactory_ActivateInstance(factory, &inspectable);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    hr = IInspectable_QueryInterface(inspectable, &IID_IRandomAccessStream, (void **)&in_memory_stream);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    IInspectable_Release(inspectable);

    hr = IRandomAccessStream_QueryInterface(in_memory_stream, &IID_IOutputStream, (void **)&output_stream);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    hr = IDataWriterFactory_CreateDataWriter(data_writer_factory, output_stream, &data_writer);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    IOutputStream_Release(output_stream);

    for (i = 0; i < 2; ++i)
    {
        winetest_push_context("%u", i);

        hr = IDataWriter_DetachBuffer(data_writer, &buffer);
        ok(hr == S_OK, "got hr %#lx.\n", hr);
        hr = IBuffer_get_Capacity(buffer, &value);
        ok(hr == S_OK, "got hr %#lx.\n", hr);
        /* Capacity starts small */
        ok(value > 0 && value <= 16384, "got capacity %u.\n", value);
        hr = IBuffer_get_Length(buffer, &value);
        ok(hr == S_OK, "got hr %#lx.\n", hr);
        ok(value == 0, "got length %u.\n", value);
        IBuffer_Release(buffer);

        winetest_pop_context();
    }

    hr = IDataWriter_WriteBytes(data_writer, 8, (BYTE *)&uint64_value);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    hr = IDataWriter_StoreAsync(data_writer, &operation);
    ok(hr == S_OK, "got hr %#lx.\n", hr);

    /* Writing is allowed while storing, and the data will be stored by the next StoreAsync() call */
    hr = IDataWriter_WriteBytes(data_writer, 1, &byte_value);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    res = await_IAsyncOperation_UINT32(operation, 1000);
    ok(res == 0, "await_IAsyncOperation_UINT32 returned %#x\n", res);
    check_async_info(operation, Completed, S_OK);
    hr = IAsyncOperation_UINT32_GetResults(operation, &value);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    ok(value == 8, "got written %u.\n", value);
    check_async_info(operation, Completed, S_OK);
    ref = IAsyncOperation_UINT32_Release(operation);
    ok(ref == 0, "got ref %ld.\n", ref);

    hr = IDataWriter_StoreAsync(data_writer, &operation);
    ok(hr == S_OK, "got hr %#lx.\n", hr);

    /* Storing replaces the buffer */
    hr = IDataWriter_DetachBuffer(data_writer, &buffer);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    hr = IBuffer_get_Length(buffer, &value);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    ok(value == 0, "got length %u.\n", value);
    /* Use the buffer later */

    res = await_IAsyncOperation_UINT32(operation, 1000);
    ok(res == 0, "await_IAsyncOperation_UINT32 returned %#x\n", res);
    check_async_info(operation, Completed, S_OK);
    hr = IAsyncOperation_UINT32_GetResults(operation, &value);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    ok(value == 1, "got written %u.\n", value);
    ref = IAsyncOperation_UINT32_Release(operation);
    ok(ref == 0, "got ref %ld.\n", ref);

    hr = IRandomAccessStream_get_Size(in_memory_stream, &value64);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    ok(value64 == 9, "got size %lu.\n", (long)value64);
    hr = IRandomAccessStream_get_Position(in_memory_stream, &value64);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    ok(value64 == 9, "got pos %lu.\n", (long)value64);

    data = buffer_get_data(buffer);
    hr = IBuffer_get_Capacity(buffer, &value);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    ok(value >= 9, "got capacity %u.\n", value);
    memset(data, 0xcd, 9);

    hr = IRandomAccessStream_QueryInterface(in_memory_stream, &IID_IInputStream, (void **)&input_stream);
    ok(hr == S_OK, "got hr %#lx.\n", hr);

    hr = IRandomAccessStream_Seek(in_memory_stream, 0);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    hr = IInputStream_ReadAsync(input_stream, buffer, 9, 0, &op_with_progress);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    IBuffer_Release(buffer);
    hr = IAsyncOperationWithProgress_IBuffer_UINT32_GetResults(op_with_progress, &buffer);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    ref = IAsyncOperationWithProgress_IBuffer_UINT32_Release(op_with_progress);
    ok(ref == 0, "got ref %ld.\n", ref);
    hr = IBuffer_get_Length(buffer, &value);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    ok(value == 9, "got read %u.\n", value);

    data = buffer_get_data(buffer);
    memcpy(&value64, data, sizeof(value64));
    ok(value64 == uint64_value, "got %I64x.\n", value64);
    ok(data[8] == byte_value, "got %#x.\n", data[8]);

    ref = IDataWriter_Release(data_writer);
    ok(ref == 0, "got ref %ld.\n", ref);

    /* Releasing the data writer closes all streams */
    hr = IInputStream_ReadAsync(input_stream, buffer, 8, 0, &op_with_progress);
    ok(hr == RO_E_CLOSED, "got hr %#lx.\n", hr);

    IBuffer_Release(buffer);
    IInputStream_Release(input_stream);
    ref = IRandomAccessStream_Release(in_memory_stream);
    ok(ref == 0, "got ref %ld.\n", ref);

    /* DetachStream() */

    hr = IActivationFactory_ActivateInstance(factory, &inspectable);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    IActivationFactory_Release(factory);
    hr = IInspectable_QueryInterface(inspectable, &IID_IRandomAccessStream, (void **)&in_memory_stream);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    IInspectable_Release(inspectable);

    hr = IRandomAccessStream_QueryInterface(in_memory_stream, &IID_IOutputStream, (void **)&output_stream);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    hr = IDataWriterFactory_CreateDataWriter(data_writer_factory, output_stream, &data_writer);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    IOutputStream_Release(output_stream);

    hr = IDataWriter_DetachStream(data_writer, &detached_stream);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    ok(detached_stream == output_stream, "got stream %p.\n", detached_stream);
    IOutputStream_Release(detached_stream);

    hr = IDataWriter_StoreAsync(data_writer, &operation);
    ok(hr == HRESULT_FROM_WIN32(ERROR_INVALID_OPERATION), "got hr %#lx.\n", hr);
    hr = IDataWriter_FlushAsync(data_writer, &bool_op);
    ok(hr == HRESULT_FROM_WIN32(ERROR_INVALID_OPERATION), "got hr %#lx.\n", hr);

    ref = IDataWriter_Release(data_writer);
    ok(ref == 0, "got ref %ld.\n", ref);
    ref = IRandomAccessStream_Release(in_memory_stream);
    ok(ref == 0, "got ref %ld.\n", ref);
    ref = IDataWriterFactory_Release(data_writer_factory);
    ok(ref == 1, "got ref %ld.\n", ref);

    RoUninitialize();
}

START_TEST(wintypes)
{
    IsWow64Process(GetCurrentProcess(), &is_wow64);

    test_interfaces();
    test_IApiInformationStatics();
    test_IBufferStatics();
    test_IPropertyValueStatics();
    test_RoParseTypeName();
    test_RoResolveNamespace();
    test_GuidHelper();
    test_ValueSet();
    test_IPropertySet();
    RoInitialize( RO_INIT_MULTITHREADED );
    test_map_changed( L"Windows.Foundation.Collections.PropertySet" );
    test_map_changed( L"Windows.Foundation.Collections.ValueSet" );
    RoUninitialize();
    test_map_iteration();
    test_DataWriter();
}

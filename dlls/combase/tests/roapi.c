/*
 * Copyright (c) 2018 Alistair Leslie-Hughes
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
#include "winternl.h"

#include "initguid.h"
#include "roapi.h"
#include "roerrorapi.h"

#include "wine/test.h"

#define EXPECT_REF(obj,ref) _expect_ref((IUnknown*)obj, ref, __LINE__)
static void _expect_ref(IUnknown* obj, ULONG ref, int line)
{
    ULONG rc;
    IUnknown_AddRef(obj);
    rc = IUnknown_Release(obj);
    ok_(__FILE__,line)(rc == ref, "expected refcount %ld, got %ld\n", ref, rc);
}

static void flush_events(void)
{
    int diff = 200;
    DWORD time;
    MSG msg;

    time = GetTickCount() + diff;
    while (diff > 0)
    {
        if (MsgWaitForMultipleObjects(0, NULL, FALSE, 100, QS_ALLINPUT) == WAIT_TIMEOUT)
            break;
        while (PeekMessageA(&msg, 0, 0, 0, PM_REMOVE))
            DispatchMessageA(&msg);
        diff = time - GetTickCount();
    }
}

static void load_resource(const WCHAR *filename)
{
    DWORD written;
    HANDLE file;
    HRSRC res;
    void *ptr;

    file = CreateFileW(filename, GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, 0);
    ok(file != INVALID_HANDLE_VALUE, "failed to create %s, error %lu\n", debugstr_w(filename), GetLastError());

    res = FindResourceW(NULL, filename, L"TESTDLL");
    ok(res != 0, "couldn't find resource\n");
    ptr = LockResource(LoadResource(GetModuleHandleW(NULL), res));
    WriteFile(file, ptr, SizeofResource(GetModuleHandleW(NULL), res), &written, NULL);
    ok(written == SizeofResource(GetModuleHandleW(NULL), res), "couldn't write resource\n");
    CloseHandle(file);
}

static void test_ActivationFactories(void)
{
    HRESULT hr;
    HSTRING str, str2;
    IActivationFactory *factory = NULL;
    IInspectable *inspect = NULL;
    ULONG ref;

    hr = WindowsCreateString(L"Windows.Data.Xml.Dom.XmlDocument",
                              ARRAY_SIZE(L"Windows.Data.Xml.Dom.XmlDocument") - 1, &str);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);

    hr = WindowsCreateString(L"Does.Not.Exist", ARRAY_SIZE(L"Does.Not.Exist") - 1, &str2);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);

    hr = RoInitialize(RO_INIT_MULTITHREADED);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);

    hr = RoGetActivationFactory(str2, &IID_IActivationFactory, (void **)&factory);
    ok(hr == REGDB_E_CLASSNOTREG, "Unexpected hr %#lx.\n", hr);

    hr = RoGetActivationFactory(str, &IID_IActivationFactory, (void **)&factory);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    if(factory)
        IActivationFactory_Release(factory);
    factory = NULL;

    hr = RoActivateInstance(str2, &inspect);
    ok(hr == REGDB_E_CLASSNOTREG, "Unexpected hr %#lx.\n", hr);

    hr = RoActivateInstance(str, &inspect);
    ok(hr == S_OK, "UNexpected hr %#lx.\n", hr);
    if(inspect)
        IInspectable_Release(inspect);
    inspect = NULL;

    WindowsDeleteString(str2);
    WindowsDeleteString(str);

    hr = WindowsCreateString(L"Wine.Test.Missing", ARRAY_SIZE(L"Wine.Test.Missing") - 1, &str);
    ok(hr == S_OK, "WindowsCreateString returned %#lx.\n", hr);
    hr = RoGetActivationFactory(str, &IID_IActivationFactory, (void **)&factory);
    ok(hr == REGDB_E_CLASSNOTREG, "RoGetActivationFactory returned %#lx.\n", hr);
    ok(factory == NULL, "got factory %p.\n", factory);
    WindowsDeleteString(str);
    hr = WindowsCreateString(L"Wine.Test.Class", ARRAY_SIZE(L"Wine.Test.Class") - 1, &str);
    ok(hr == S_OK, "WindowsCreateString returned %#lx.\n", hr);
    hr = RoGetActivationFactory(str, &IID_IActivationFactory, (void **)&factory);
    todo_wine
    ok(hr == E_NOTIMPL || broken(hr == REGDB_E_CLASSNOTREG) /* <= w1064v1809 */,
            "RoGetActivationFactory returned %#lx.\n", hr);
    todo_wine
    ok(factory == NULL, "got factory %p.\n", factory);
    if (factory) IActivationFactory_Release(factory);
    WindowsDeleteString(str);
    hr = WindowsCreateString(L"Wine.Test.Trusted", ARRAY_SIZE(L"Wine.Test.Trusted") - 1, &str);
    ok(hr == S_OK, "WindowsCreateString returned %#lx.\n", hr);
    hr = RoGetActivationFactory(str, &IID_IActivationFactory, (void **)&factory);
    ok(hr == S_OK || broken(hr == REGDB_E_CLASSNOTREG) /* <= w1064v1809 */,
            "RoGetActivationFactory returned %#lx.\n", hr);
    if (hr == REGDB_E_CLASSNOTREG)
        ok(!factory, "got factory %p.\n", factory);
    else
        ok(!!factory, "got factory %p.\n", factory);
    if (!factory) ref = 0;
    else ref = IActivationFactory_Release(factory);
    ok(ref == 0, "Release returned %lu\n", ref);
    WindowsDeleteString(str);

    RoUninitialize();
}

static APTTYPE check_thread_apttype;
static APTTYPEQUALIFIER check_thread_aptqualifier;
static HRESULT check_thread_hr;

static DWORD WINAPI check_apartment_thread(void *dummy)
{
    check_thread_apttype = 0xdeadbeef;
    check_thread_aptqualifier = 0xdeadbeef;
    check_thread_hr = CoGetApartmentType(&check_thread_apttype, &check_thread_aptqualifier);
    return 0;
}

#define check_thread_apartment(a) check_thread_apartment_(__LINE__, FALSE, a)
#define check_thread_apartment_broken(a) check_thread_apartment_(__LINE__, TRUE, a)
static void check_thread_apartment_(unsigned int line, BOOL broken_fail, HRESULT expected_hr_thread)
{
    HANDLE thread;

    check_thread_hr = 0xdeadbeef;
    thread = CreateThread(NULL, 0, check_apartment_thread, NULL, 0, NULL);
    WaitForSingleObject(thread, INFINITE);
    CloseHandle(thread);
    ok_(__FILE__, line)(check_thread_hr == expected_hr_thread
            || broken(broken_fail && expected_hr_thread == S_OK && check_thread_hr == CO_E_NOTINITIALIZED),
            "got %#lx, expected %#lx.\n", check_thread_hr, expected_hr_thread);
    if (SUCCEEDED(check_thread_hr))
    {
        ok_(__FILE__, line)(check_thread_apttype == APTTYPE_MTA, "got %d.\n", check_thread_apttype);
        ok_(__FILE__, line)(check_thread_aptqualifier == APTTYPEQUALIFIER_IMPLICIT_MTA, "got %d.\n", check_thread_aptqualifier);
    }
}

static HANDLE mta_init_thread_init_done_event, mta_init_thread_done_event;

static DWORD WINAPI mta_init_thread(void *dummy)
{
    HRESULT hr;

    hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    ok(hr == S_OK, "got %#lx.\n", hr);
    SetEvent(mta_init_thread_init_done_event);

    WaitForSingleObject(mta_init_thread_done_event, INFINITE);
    CoUninitialize();
    return 0;
}

static DWORD WINAPI mta_init_implicit_thread(void *dummy)
{
    IActivationFactory *factory;
    HSTRING str;
    HRESULT hr;

    hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    ok(hr == S_OK, "got %#lx.\n", hr);

    hr = WindowsCreateString(L"Does.Not.Exist", ARRAY_SIZE(L"Does.Not.Exist") - 1, &str);
    ok(hr == S_OK, "got %#lx.\n", hr);
    hr = RoGetActivationFactory(str, &IID_IActivationFactory, (void **)&factory);
    ok(hr == REGDB_E_CLASSNOTREG, "got %#lx.\n", hr);
    WindowsDeleteString(str);

    SetEvent(mta_init_thread_init_done_event);
    WaitForSingleObject(mta_init_thread_done_event, INFINITE);

    /* No CoUninitialize(), testing cleanup on thread exit. */
    return 0;
}

enum oletlsflags
{
    OLETLS_UUIDINITIALIZED = 0x2,
    OLETLS_DISABLE_OLE1DDE = 0x40,
    OLETLS_APARTMENTTHREADED = 0x80,
    OLETLS_MULTITHREADED = 0x100,
};

struct oletlsdata
{
    void *threadbase;
    void *smallocator;
    DWORD id;
    DWORD flags;
};

static DWORD get_oletlsflags(void)
{
    struct oletlsdata *data = NtCurrentTeb()->ReservedForOle;
    return data ? data->flags : 0;
}

static void test_implicit_mta(void)
{
    static const struct
    {
        BOOL ro_init;
        BOOL mta;
    }
    tests[] =
    {
        { FALSE, FALSE },
        { FALSE, TRUE },
        { TRUE, FALSE },
        { TRUE, TRUE },
    };
    APTTYPEQUALIFIER aptqualifier;
    IActivationFactory *factory;
    APTTYPE apttype;
    unsigned int i;
    HANDLE thread;
    HSTRING str;
    HRESULT hr;

    hr = WindowsCreateString(L"Does.Not.Exist", ARRAY_SIZE(L"Does.Not.Exist") - 1, &str);
    ok(hr == S_OK, "got %#lx.\n", hr);
    /* RoGetActivationFactory doesn't implicitly initialize COM. */
    hr = RoGetActivationFactory(str, &IID_IActivationFactory, (void **)&factory);
    ok(hr == CO_E_NOTINITIALIZED, "got %#lx.\n", hr);

    check_thread_apartment(CO_E_NOTINITIALIZED);

    /* RoGetActivationFactory initializes implicit MTA. */
    for (i = 0; i < ARRAY_SIZE(tests); ++i)
    {
        winetest_push_context("test %u", i);
        if (tests[i].ro_init)
        {
            DWORD flags = tests[i].mta ? OLETLS_MULTITHREADED : OLETLS_APARTMENTTHREADED;

            hr = RoInitialize(tests[i].mta ? RO_INIT_MULTITHREADED : RO_INIT_SINGLETHREADED);

            flags |= OLETLS_DISABLE_OLE1DDE;
            ok((get_oletlsflags() & flags) == flags, "get_oletlsflags() = %lx\n", get_oletlsflags());
        }
        else
            hr = CoInitializeEx(NULL, tests[i].mta ? COINIT_MULTITHREADED : COINIT_APARTMENTTHREADED);
        ok(hr == S_OK, "got %#lx.\n", hr);
        check_thread_apartment(tests[i].mta ? S_OK : CO_E_NOTINITIALIZED);
        hr = RoGetActivationFactory(str, &IID_IActivationFactory, (void **)&factory);
        ok(hr == REGDB_E_CLASSNOTREG, "got %#lx.\n", hr);
        check_thread_apartment_broken(S_OK); /* Broken on Win8. */
        hr = RoGetActivationFactory(str, &IID_IActivationFactory, (void **)&factory);
        ok(hr == REGDB_E_CLASSNOTREG, "got %#lx.\n", hr);
        check_thread_apartment_broken(S_OK); /* Broken on Win8. */
        if (tests[i].ro_init)
            RoUninitialize();
        else
            CoUninitialize();
        check_thread_apartment(CO_E_NOTINITIALIZED);
        winetest_pop_context();
    }

    mta_init_thread_init_done_event = CreateEventW(NULL, FALSE, FALSE, NULL);
    mta_init_thread_done_event = CreateEventW(NULL, FALSE, FALSE, NULL);

    /* RoGetActivationFactory references implicit MTA in a current thread
     * even if implicit MTA was already initialized: check with STA init
     * after RoGetActivationFactory(). */
    thread = CreateThread(NULL, 0, mta_init_thread, NULL, 0, NULL);
    ok(!!thread, "failed.\n");
    WaitForSingleObject(mta_init_thread_init_done_event, INFINITE);
    check_thread_apartment(S_OK);

    hr = RoGetActivationFactory(str, &IID_IActivationFactory, (void **)&factory);
    ok(hr == REGDB_E_CLASSNOTREG, "got %#lx.\n", hr);
    check_thread_apartment(S_OK);

    hr = CoGetApartmentType(&apttype, &aptqualifier);
    ok(hr == S_OK, "got %#lx.\n", hr);
    ok(apttype == APTTYPE_MTA, "got %d.\n", apttype);
    ok(aptqualifier == APTTYPEQUALIFIER_IMPLICIT_MTA, "got %d.\n", aptqualifier);

    hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    ok(hr == S_OK, "got %#lx.\n", hr);

    hr = CoGetApartmentType(&apttype, &aptqualifier);
    ok(hr == S_OK, "got %#lx.\n", hr);
    ok(apttype == APTTYPE_MAINSTA, "got %d.\n", apttype);
    ok(aptqualifier == APTTYPEQUALIFIER_NONE, "got %d.\n", aptqualifier);

    SetEvent(mta_init_thread_done_event);
    WaitForSingleObject(thread, INFINITE);
    CloseHandle(thread);
    check_thread_apartment_broken(S_OK); /* Broken on Win8. */
    CoUninitialize();
    check_thread_apartment(CO_E_NOTINITIALIZED);

    /* RoGetActivationFactory references implicit MTA in a current thread
     * even if implicit MTA was already initialized: check with STA init
     * before RoGetActivationFactory(). */
    thread = CreateThread(NULL, 0, mta_init_thread, NULL, 0, NULL);
    ok(!!thread, "failed.\n");
    WaitForSingleObject(mta_init_thread_init_done_event, INFINITE);
    check_thread_apartment(S_OK);

    hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    ok(hr == S_OK, "got %#lx.\n", hr);

    hr = RoGetActivationFactory(str, &IID_IActivationFactory, (void **)&factory);
    ok(hr == REGDB_E_CLASSNOTREG, "got %#lx.\n", hr);
    check_thread_apartment(S_OK);

    SetEvent(mta_init_thread_done_event);
    WaitForSingleObject(thread, INFINITE);
    CloseHandle(thread);
    check_thread_apartment_broken(S_OK); /* Broken on Win8. */
    CoUninitialize();
    check_thread_apartment(CO_E_NOTINITIALIZED);

    /* Test implicit MTA apartment thread exit. */
    thread = CreateThread(NULL, 0, mta_init_implicit_thread, NULL, 0, NULL);
    ok(!!thread, "failed.\n");
    WaitForSingleObject(mta_init_thread_init_done_event, INFINITE);
    check_thread_apartment_broken(S_OK); /* Broken on Win8. */
    SetEvent(mta_init_thread_done_event);
    WaitForSingleObject(thread, INFINITE);
    CloseHandle(thread);
    check_thread_apartment(CO_E_NOTINITIALIZED);

    CloseHandle(mta_init_thread_init_done_event);
    CloseHandle(mta_init_thread_done_event);
    WindowsDeleteString(str);
}

struct unk_impl
{
    IUnknown IUnknown_iface;
    LONG ref;
};

static inline struct unk_impl *impl_from_IUnknown(IUnknown *iface)
{
    return CONTAINING_RECORD(iface, struct unk_impl, IUnknown_iface);
}

static HRESULT WINAPI unk_QueryInterface(IUnknown *iface, REFIID riid, void **ppv)
{
    if (IsEqualGUID(riid, &IID_IUnknown))
    {
        *ppv = iface;
        IUnknown_AddRef(iface);
        return S_OK;
    }

    return E_NOINTERFACE;
}

static HRESULT WINAPI unk_no_marshal_QueryInterface(IUnknown *iface, REFIID riid, void **ppv)
{
    if (IsEqualGUID(riid, &IID_IUnknown)
        || IsEqualGUID(riid, &IID_INoMarshal))
    {
        *ppv = iface;
        IUnknown_AddRef(iface);
        return S_OK;
    }

    return E_NOINTERFACE;
}

static HRESULT WINAPI unk_agile_QueryInterface(IUnknown *iface, REFIID riid, void **ppv)
{
    if (IsEqualGUID(riid, &IID_IUnknown)
        || IsEqualGUID(riid, &IID_IAgileObject))
    {
        *ppv = iface;
        IUnknown_AddRef(iface);
        return S_OK;
    }

    return E_NOINTERFACE;
}

static ULONG WINAPI unk_AddRef(IUnknown *iface)
{
    struct unk_impl *impl = impl_from_IUnknown(iface);
    return InterlockedIncrement(&impl->ref);
}

static ULONG WINAPI unk_Release(IUnknown *iface)
{
    struct unk_impl *impl = impl_from_IUnknown(iface);
    return InterlockedDecrement(&impl->ref);
}

static const IUnknownVtbl unk_vtbl =
{
    unk_QueryInterface,
    unk_AddRef,
    unk_Release
};

static const IUnknownVtbl unk_no_marshal_vtbl =
{
    unk_no_marshal_QueryInterface,
    unk_AddRef,
    unk_Release
};

static const IUnknownVtbl unk_agile_vtbl =
{
    unk_agile_QueryInterface,
    unk_AddRef,
    unk_Release
};

/* IUnknown implementation that has affinity to the STA it was created in. */
struct unk_ctx_impl
{
    IUnknown IUnknown_iface;
    BOOL todo;
    UINT64 apt_id; /* Identifier of the apartment this object belongs to. */
    ULONG_PTR context; /* The COM context this object belongs to. */
    APTTYPE type; /* APTTYPE of the apartment this object belongs to. */
    DWORD thread_id;
    GUID com_thread_id;
    LONG ref;
};

static inline struct unk_ctx_impl *impl_unk_ctx_impl_from_IUnknown(IUnknown *iface)
{
    return CONTAINING_RECORD(iface, struct unk_ctx_impl, IUnknown_iface);
}

/* If true, the method call is being made from the test thread. */
static BOOL caller_test_thread;

#define test_apartment_context(impl) test_apartment_context_(__LINE__, impl)
static void test_apartment_context_(int line, const struct unk_ctx_impl *impl)
{
    APTTYPEQUALIFIER qualifier;
    ULONG_PTR cur_ctx;
    UINT64 cur_id;
    APTTYPE type;
    HRESULT hr;

    hr = CoGetContextToken(&cur_ctx);
    ok_(__FILE__, line)(hr == S_OK, "CoGetContextToken failed, got hr %#lx\n", hr);
    /* As this object has apartment-affinity, its methods can only be called from the apartment and context it was
     * created in. */
    ok_(__FILE__, line)(cur_ctx == impl->context, "got cur_ctx %#Ix != %#Ix\n", cur_ctx, impl->context);

    hr = CoGetApartmentType(&type, &qualifier);
    ok_(__FILE__, line)(hr == S_OK, "CoGetApartmentType failed, got hr %#lx\n", hr);
    ok_(__FILE__, line)(type == impl->type, "got type %d\n", type);

    hr = RoGetApartmentIdentifier(&cur_id);
    /* win10 and below fail with ERROR_API_UNAVAILABLE */
    ok_(__FILE__, line)(hr == S_OK || broken(hr == HRESULT_FROM_WIN32(ERROR_API_UNAVAILABLE)),
                        "RoGetApartmentIdentifier failed, got hr %#lx\n", hr);
    if (SUCCEEDED(hr))
        ok_(__FILE__, line)(cur_id == impl->apt_id, "got cur_id %#I64x != %#I64x\n", cur_id, impl->apt_id);

    if (caller_test_thread)
    {
        DWORD cur_tid = GetCurrentThreadId();
        IUnknown *unk = (IUnknown *)cur_ctx;
        GUID ctx_com_tid, cur_com_tid;
        IComThreadingInfo *info;

        hr = IUnknown_QueryInterface(unk, &IID_IComThreadingInfo, (void **)&info);
        ok_(__FILE__, line)(hr == S_OK, "QueryInterface failed, got hr %#lx\n", hr);

        hr = IComThreadingInfo_GetCurrentLogicalThreadId(info, &ctx_com_tid);
        ok_(__FILE__, line)(hr == S_OK, "GetCurrentLogicalThreadId failed, got hr %#lx\n", hr);

        hr = CoGetCurrentLogicalThreadId(&cur_com_tid);
        ok_(__FILE__, line)(hr == S_OK, "CoGetCurrentLogicalThreadId failed, got hr %#lx\n", hr);
        ok_(__FILE__, line)(IsEqualGUID(&cur_com_tid, &ctx_com_tid), "Got cur_com_tid %s != %s.\n",
                            debugstr_guid(&cur_com_tid), debugstr_guid(&ctx_com_tid));
        IComThreadingInfo_Release(info);

        /* If this object belongs to an STA, we should now be in the same thread that the object was created in. */
        if (impl->type == APTTYPE_STA || impl->type == APTTYPE_MAINSTA)
        {
            ok(cur_tid == impl->thread_id, "Got cur_tid %lu != %lu\n", cur_tid, impl->thread_id);
            ok(!IsEqualGUID(&ctx_com_tid, &impl->com_thread_id), "Got cur_com_tid %s != %s\n",
               debugstr_guid(&ctx_com_tid), debugstr_guid(&impl->com_thread_id));
        }
        else
            /* If this object belongs to a MTA, then the method call will be made from the same thread as that of the
             * caller. */
            ok(cur_tid != impl->thread_id, "Got cur_tid %lu\n", cur_tid);
    }
}

static HRESULT WINAPI unk_ctx_impl_QueryInterface(IUnknown *iface, const GUID *iid, void **out)
{
    struct unk_ctx_impl *impl = impl_unk_ctx_impl_from_IUnknown(iface);

    if (winetest_debug > 1)
        trace("(%p, %s, %p)\n", iface, debugstr_guid(iid), out);

    test_apartment_context(impl);
    if (IsEqualGUID(iid, &IID_IUnknown))
    {
        *out = &impl->IUnknown_iface;
        IUnknown_AddRef((IUnknown *)*out);
        return S_OK;
    }

    *out = NULL;
    if (winetest_debug > 1)
        trace("%s not implemeneted, returning E_NOINTERFACE\n", debugstr_guid(iid));
    return E_NOINTERFACE;
}

static ULONG WINAPI unk_ctx_impl_AddRef(IUnknown *iface)
{
    struct unk_ctx_impl *impl = impl_unk_ctx_impl_from_IUnknown(iface);

    test_apartment_context(impl);
    return InterlockedIncrement(&impl->ref);
}

static ULONG WINAPI unk_ctx_impl_Release(IUnknown *iface)
{
    struct unk_ctx_impl *impl = impl_unk_ctx_impl_from_IUnknown(iface);
    ULONG ref = InterlockedDecrement(&impl->ref);

    test_apartment_context(impl);
    if (!ref) free(impl);
    return ref;
}

static const IUnknownVtbl unk_ctx_impl_IUnknown_vtbl =
{
    unk_ctx_impl_QueryInterface,
    unk_ctx_impl_AddRef,
    unk_ctx_impl_Release,
};

static IUnknown *unk_ctx_impl_create(void)
{
    APTTYPEQUALIFIER qualifier;
    struct unk_ctx_impl *impl;
    UINT64 apt_id = 0;
    ULONG_PTR context;
    APTTYPE type;
    HRESULT hr;
    GUID id;

    hr = CoGetApartmentType(&type, &qualifier);
    ok(hr == S_OK, "got hr %#lx\n", hr);

    hr = CoGetContextToken(&context);
    ok(hr == S_OK, "got hr %#lx\n", hr);

    hr = RoGetApartmentIdentifier(&apt_id);
    /* win10 and below fail with ERROR_API_UNAVAILABLE */
    ok(hr == S_OK || broken(hr == HRESULT_FROM_WIN32(ERROR_API_UNAVAILABLE)), "got hr %#lx\n", hr);

    hr = CoGetCurrentLogicalThreadId(&id);
    ok(hr == S_OK, "got hr %#lx\n", hr);

    if (!(impl = calloc(1, sizeof(*impl)))) return NULL;
    impl->IUnknown_iface.lpVtbl = &unk_ctx_impl_IUnknown_vtbl;
    impl->context = context;
    impl->type = type;
    impl->apt_id = apt_id;
    impl->com_thread_id = id;
    impl->thread_id = GetCurrentThreadId();
    impl->ref = 1;
    return &impl->IUnknown_iface;
}

struct test_RoGetAgileReference_thread_param
{
    enum AgileReferenceOptions option;
    RO_INIT_TYPE from_type;
    RO_INIT_TYPE to_type;
    IAgileReference *agile_reference;
    IUnknown *unk_obj;
    BOOLEAN obj_is_agile;
};

static DWORD CALLBACK test_RoGetAgileReference_thread_proc(void *arg)
{
    struct test_RoGetAgileReference_thread_param *param = (struct test_RoGetAgileReference_thread_param *)arg;
    IUnknown *unknown;
    HRESULT hr;

    winetest_push_context("%d %d %d", param->option, param->from_type, param->to_type);

    RoInitialize(param->to_type);

    unknown = NULL;
    hr = IAgileReference_Resolve(param->agile_reference, &IID_IUnknown, (void **)&unknown);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    ok(!!unknown, "Expected pointer not NULL.\n");
    if (param->obj_is_agile)
    {
        ok(unknown == param->unk_obj, "Expected the same object.\n");
        EXPECT_REF(param->unk_obj, 4);
    }
    else if (param->from_type == RO_INIT_MULTITHREADED && param->to_type == RO_INIT_MULTITHREADED)
    {
        ok(unknown == param->unk_obj, "Expected the same object.\n");
        todo_wine_if(param->option == AGILEREFERENCE_DEFAULT)
        EXPECT_REF(param->unk_obj, param->option == AGILEREFERENCE_DEFAULT ? 5 : 6);
    }
    else
    {
        ok(unknown != param->unk_obj, "Expected a different object pointer.\n");
        todo_wine_if(param->option == AGILEREFERENCE_DEFAULT)
        EXPECT_REF(param->unk_obj, param->option == AGILEREFERENCE_DEFAULT ? 4 : 5);
        EXPECT_REF(unknown, 1);
    }
    IUnknown_Release(unknown);

    RoUninitialize();
    winetest_pop_context();
    return 0;
}

struct test_agile_resolve_context_params
{
    RO_INIT_TYPE from_type;
    RO_INIT_TYPE to_type;
    IAgileReference *ref;
};

static DWORD CALLBACK test_agile_resolve_context(void *arg)
{
    struct test_agile_resolve_context_params *params = arg;
    IUnknown *unknown;
    HRESULT hr;

    caller_test_thread = TRUE;
    hr = RoInitialize(params->to_type);
    ok(hr == S_OK, "got hr %#lx.\n", hr);

    winetest_push_context("from_type=%d, to_type=%d", params->from_type, params->to_type);
    hr = IAgileReference_Resolve(params->ref, &IID_IUnknown, (void **)&unknown);
    ok(hr == S_OK, "got hr %#lx\n", hr);
    if (SUCCEEDED(hr))
        IUnknown_Release(unknown);
    winetest_pop_context();

    RoUninitialize();
    caller_test_thread = FALSE;
    return 0;
}

struct agile_ref_create_params
{
    IUnknown *obj;
    IAgileReference *agile_reference;
    HRESULT hr;
};

/* creates a delayed-marshal agile reference in an STA and leaves the apartment */
static DWORD CALLBACK test_agile_ref_create_sta(void *arg)
{
    struct agile_ref_create_params *params = arg;

    RoInitialize(RO_INIT_SINGLETHREADED);
    params->hr = RoGetAgileReference(AGILEREFERENCE_DELAYEDMARSHAL, &IID_IUnknown, params->obj,
            &params->agile_reference);
    RoUninitialize();
    return 0;
}

static void test_RoGetAgileReference(void)
{
    struct test_RoGetAgileReference_thread_param param;
    struct unk_impl unk_no_marshal_obj = {{&unk_no_marshal_vtbl}, 1};
    struct unk_impl unk_obj = {{&unk_vtbl}, 1};
    struct unk_impl unk_agile_obj = {{&unk_agile_vtbl}, 1};
    struct unk_ctx_impl *unk_ctx_impl;
    enum AgileReferenceOptions option;
    IAgileReference *agile_reference;
    RO_INIT_TYPE from_type, to_type;
    IUnknown *unknown, *unknown2;
    IAgileObject *agile_object;
    HANDLE thread;
    HRESULT hr;
    DWORD ret;

    for (option = AGILEREFERENCE_DEFAULT; option <= AGILEREFERENCE_DELAYEDMARSHAL; option++)
    {
        for (from_type = RO_INIT_SINGLETHREADED; from_type <= RO_INIT_MULTITHREADED; from_type++)
        {
            winetest_push_context("%d %d", option, from_type);

            hr = RoGetAgileReference(option, &IID_IUnknown, &unk_obj.IUnknown_iface, &agile_reference);
            ok(hr == CO_E_NOTINITIALIZED, "Got unexpected hr %#lx.\n", hr);

            RoInitialize(from_type);

            agile_reference = NULL;
            EXPECT_REF(&unk_obj, 1);

            /* Invalid option */
            hr = RoGetAgileReference(AGILEREFERENCE_DELAYEDMARSHAL + 1, &IID_IUnknown, &unk_obj.IUnknown_iface, &agile_reference);
            ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);

            /* Non-existent interface for the object */
            hr = RoGetAgileReference(option, &IID_IActivationFactory, &unk_obj.IUnknown_iface, &agile_reference);
            ok(hr == E_NOINTERFACE, "Got unexpected hr %#lx.\n", hr);

            /* Objects that implements INoMarshal */
            hr = RoGetAgileReference(option, &IID_IUnknown, &unk_no_marshal_obj.IUnknown_iface, &agile_reference);
            ok(hr == CO_E_NOT_SUPPORTED, "Got unexpected hr %#lx.\n", hr);

            /* Create agile reference object */
            hr = RoGetAgileReference(option, &IID_IUnknown, &unk_obj.IUnknown_iface, &agile_reference);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            ok(!!agile_reference, "Got unexpected agile_reference.\n");
            todo_wine_if(option == AGILEREFERENCE_DEFAULT)
            EXPECT_REF(&unk_obj, 2);

            /* Check the created agile reference object has IAgileObject */
            hr = IAgileReference_QueryInterface(agile_reference, &IID_IAgileObject, (void **)&agile_object);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            IAgileObject_Release(agile_object);

            /* Resolve once */
            unknown = NULL;
            hr = IAgileReference_Resolve(agile_reference, &IID_IUnknown, (void **)&unknown);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            ok(!!unknown, "Expected pointer not NULL.\n");
            ok(unknown == &unk_obj.IUnknown_iface, "Expected the same object.\n");
            todo_wine
            EXPECT_REF(&unk_obj, 3);

            /* Resolve twice */
            unknown2 = NULL;
            hr = IAgileReference_Resolve(agile_reference, &IID_IUnknown, (void **)&unknown2);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            ok(!!unknown2, "Expected pointer not NULL.\n");
            ok(unknown2 == &unk_obj.IUnknown_iface, "Expected the same object.\n");
            todo_wine
            EXPECT_REF(&unk_obj, 4);

            /* Resolve in another apartment */
            for (to_type = RO_INIT_SINGLETHREADED; to_type <= RO_INIT_MULTITHREADED; to_type++)
            {
                param.option = option;
                param.from_type = from_type;
                param.to_type = to_type;
                param.agile_reference = agile_reference;
                param.unk_obj = &unk_obj.IUnknown_iface;
                param.obj_is_agile = FALSE;
                thread = CreateThread(NULL, 0, test_RoGetAgileReference_thread_proc, &param, 0, NULL);
                flush_events();
                ret = WaitForSingleObject(thread, 100);
                ok(!ret, "WaitForSingleObject failed, error %ld.\n", GetLastError());
            }

            IUnknown_Release(unknown2);
            IUnknown_Release(unknown);
            IAgileReference_Release(agile_reference);
            EXPECT_REF(&unk_obj, 1);

            hr = RoGetAgileReference(option, &IID_IUnknown, &unk_agile_obj.IUnknown_iface, &agile_reference);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            ok(!!agile_reference, "Got unexpected agile_reference.\n");
            EXPECT_REF(&unk_agile_obj, 2);

            unknown = NULL;
            hr = IAgileReference_Resolve(agile_reference, &IID_IUnknown, (void **)&unknown);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            ok(!!unknown, "Expected pointer not NULL.\n");
            ok(unknown == &unk_agile_obj.IUnknown_iface, "Expected the same object.\n");
            EXPECT_REF(&unk_agile_obj, 3);

            for (to_type = RO_INIT_SINGLETHREADED; to_type <= RO_INIT_MULTITHREADED; to_type++)
            {
                param.option = option;
                param.from_type = from_type;
                param.to_type = to_type;
                param.agile_reference = agile_reference;
                param.unk_obj = &unk_agile_obj.IUnknown_iface;
                param.obj_is_agile = TRUE;
                thread = CreateThread(NULL, 0, test_RoGetAgileReference_thread_proc, &param, 0, NULL);
                flush_events();
                ret = WaitForSingleObject(thread, 100);
                ok(!ret, "WaitForSingleObject failed, error %ld.\n", GetLastError());
            }

            IUnknown_Release(unknown);
            IAgileReference_Release(agile_reference);
            EXPECT_REF(&unk_obj, 1);

            RoUninitialize();
            winetest_pop_context();
        }
    }

    /* Tests specific to delayed marshaling */
    for (from_type = RO_INIT_SINGLETHREADED; from_type <= RO_INIT_MULTITHREADED; from_type++)
    {
        winetest_push_context("from_type=%d", from_type);
        hr = RoInitialize(from_type);
        ok(hr == S_OK, "got hr %#lx.\n", hr);

        unknown = unk_ctx_impl_create();
        ok(unknown != NULL, "got unknown %p.\n", unknown);

        unk_ctx_impl = impl_unk_ctx_impl_from_IUnknown(unknown);
        hr = RoGetAgileReference(AGILEREFERENCE_DELAYEDMARSHAL, &IID_IUnknown, unknown, &agile_reference);
        ok(hr == S_OK, "got hr %#lx\n", hr);
        EXPECT_REF(unknown, 2);

        for (to_type = RO_INIT_SINGLETHREADED; to_type <= RO_INIT_MULTITHREADED; to_type++)
        {
            struct test_agile_resolve_context_params params = {from_type, to_type, agile_reference};

            winetest_push_context("to_type=%d", to_type);
            unk_ctx_impl->todo = TRUE;
            thread = CreateThread(NULL, 0, test_agile_resolve_context, &params, 0, NULL);
            flush_events();
            ret = WaitForSingleObject(thread, INFINITE);
            ok(!ret, "got ret %lu\n", ret);
            CloseHandle(thread);
            unk_ctx_impl->todo = FALSE;
            winetest_pop_context();
        }

        IAgileReference_Release(agile_reference);
        EXPECT_REF(unknown, 1);
        IUnknown_Release(unknown);
        RoUninitialize();
        winetest_pop_context();
    }

    /* A delayed marshal that fails keeps the object: the reference resolves another interface afterwards */
    hr = RoInitialize(RO_INIT_MULTITHREADED);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    hr = RoGetAgileReference(AGILEREFERENCE_DELAYEDMARSHAL, &IID_IUnknown, &unk_obj.IUnknown_iface, &agile_reference);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    unknown = (IUnknown *)0xdeadbeef;
    hr = IAgileReference_Resolve(agile_reference, &IID_IActivationFactory, (void **)&unknown);
    ok(hr == E_NOINTERFACE, "got hr %#lx.\n", hr);
    ok(!unknown, "got %p.\n", unknown);
    unknown = NULL;
    hr = IAgileReference_Resolve(agile_reference, &IID_IUnknown, (void **)&unknown);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    ok(unknown == &unk_obj.IUnknown_iface, "got %p.\n", unknown);
    if (unknown) IUnknown_Release(unknown);
    IAgileReference_Release(agile_reference);
    EXPECT_REF(&unk_obj, 1);

    /* The creating thread's apartment is gone before Resolve */
    {
        struct agile_ref_create_params create = {&unk_obj.IUnknown_iface};

        thread = CreateThread(NULL, 0, test_agile_ref_create_sta, &create, 0, NULL);
        ret = WaitForSingleObject(thread, INFINITE);
        ok(!ret, "got ret %lu\n", ret);
        CloseHandle(thread);
        ok(create.hr == S_OK, "got hr %#lx.\n", create.hr);
        if (create.agile_reference)
        {
            unknown = NULL;
            hr = IAgileReference_Resolve(create.agile_reference, &IID_IUnknown, (void **)&unknown);
            todo_wine ok(hr == E_INVALIDARG, "got hr %#lx.\n", hr);
            ok(!unknown, "got %p.\n", unknown);
            if (SUCCEEDED(hr) && unknown) IUnknown_Release(unknown);
            IAgileReference_Release(create.agile_reference);
        }
    }
    RoUninitialize();
}

static void test_RoGetErrorReportingFlags(void)
{
    UINT32 flags;
    HRESULT hr;

    hr = RoGetErrorReportingFlags(NULL);
    ok(hr == E_POINTER, "Got unexpected hr %#lx.\n", hr);

    hr = RoGetErrorReportingFlags(&flags);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    ok(flags == RO_ERROR_REPORTING_USESETERRORINFO, "Got unexpected flag %#x.\n", flags);
}

static void test_RoTransformError(void)
{
    IErrorInfo *info;
    HSTRING message;
    HRESULT hr;
    BOOL ret;

    /* TRUE when the error changes, and the error info is set */
    WindowsCreateString(L"transformed", 11, &message);
    SetErrorInfo(0, NULL);
    ret = RoTransformError(E_FAIL, E_INVALIDARG, message);
    ok(ret == TRUE, "Got %d.\n", ret);
    info = NULL;
    hr = GetErrorInfo(0, &info);
    ok(hr == S_OK && info, "Got hr %#lx, info %p.\n", hr, info);
    if (info) IErrorInfo_Release(info);
    ret = RoTransformError(E_FAIL, E_INVALIDARG, NULL);
    ok(ret == TRUE, "Got %d.\n", ret);
    ret = RoTransformError(S_OK, E_FAIL, NULL);
    ok(ret == TRUE, "Got %d.\n", ret);
    ret = RoTransformError(E_FAIL, S_OK, NULL);
    ok(ret == TRUE, "Got %d.\n", ret);
    ret = RoTransformErrorW(E_FAIL, E_INVALIDARG, 11, L"transformed");
    ok(ret == TRUE, "Got %d.\n", ret);
    /* FALSE when it does not */
    ret = RoTransformError(E_FAIL, E_FAIL, NULL);
    ok(ret == FALSE, "Got %d.\n", ret);
    ret = RoTransformError(S_OK, S_OK, NULL);
    ok(ret == FALSE, "Got %d.\n", ret);
    WindowsDeleteString(message);
}

#define check_details(info, error, description, restricted) check_details_(__LINE__, info, error, description, restricted)
static void check_details_(unsigned int line, IRestrictedErrorInfo *info, HRESULT error, const WCHAR *description,
        const WCHAR *restricted)
{
    BSTR text = NULL, restricted_text = NULL, sid = (BSTR)0xdeadbeef, reference = (BSTR)0xdeadbeef;
    HRESULT hr, found = 0xdeadbeef;

    hr = IRestrictedErrorInfo_GetErrorDetails(info, &text, &found, &restricted_text, &sid);
    ok_(__FILE__, line)(hr == S_OK, "Got hr %#lx.\n", hr);
    ok_(__FILE__, line)(found == error, "Got error %#lx.\n", found);
    ok_(__FILE__, line)(text && *text, "Got no text.\n");
    if (description) ok_(__FILE__, line)(!wcscmp(text, description), "Got %s.\n", debugstr_w(text));
    if (restricted) ok_(__FILE__, line)(!wcscmp(restricted_text, restricted), "Got %s.\n", debugstr_w(restricted_text));
    else ok_(__FILE__, line)(!wcscmp(restricted_text, text), "Got %s.\n", debugstr_w(restricted_text));
    ok_(__FILE__, line)(!sid, "Got a capability.\n");
    hr = IRestrictedErrorInfo_GetReference(info, &reference);
    ok_(__FILE__, line)(hr == S_OK && !reference, "Got hr %#lx, %p.\n", hr, reference);
    SysFreeString(text);
    SysFreeString(restricted_text);
}

static void test_free_threaded_marshaler(void)
{
    static const GUID *const iids[] = { &IID_IMarshal, &IID_IMarshal2, &IID_IAgileObject };
    IUnknown *marshaler, *unk, *first = NULL;
    unsigned int i;
    HRESULT hr;

    hr = CoCreateFreeThreadedMarshaler(NULL, &marshaler);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    for (i = 0; i < ARRAY_SIZE(iids); ++i)
    {
        winetest_push_context("%s", debugstr_guid(iids[i]));
        unk = NULL;
        hr = IUnknown_QueryInterface(marshaler, iids[i], (void **)&unk);
        ok(hr == S_OK && unk, "Got hr %#lx, %p.\n", hr, unk);
        if (!first) first = unk;
        ok(unk == first, "Got %p, expected %p.\n", unk, first);
        if (unk) IUnknown_Release(unk);
        winetest_pop_context();
    }
    unk = (void *)0xdeadbeef;
    hr = IUnknown_QueryInterface(marshaler, &IID_INoMarshal, (void **)&unk);
    ok(hr == E_NOINTERFACE && !unk, "Got hr %#lx, %p.\n", hr, unk);
    ok(!IUnknown_Release(marshaler), "The object is not gone.\n");
}

static void test_restricted_error_info(void)
{
    ILanguageExceptionErrorInfo2 *language, *head, *previous;
    ILanguageExceptionErrorInfo *language1;
    IRestrictedErrorInfo *info, *again;
    ICreateErrorInfo *create, *create2;
    IErrorInfo *error_info;
    IUnknown *exception;
    WCHAR large[700];
    HSTRING message;
    IMarshal *marshal;
    UINT32 flags, i;
    HRESULT hr;
    BSTR text;
    BOOL ret;

    WindowsCreateString(L"text", 4, &message);
    SetErrorInfo(0, NULL);
    info = (void *)0xdeadbeef;
    hr = GetRestrictedErrorInfo(&info);
    ok(hr == S_FALSE && !info, "Got hr %#lx, %p.\n", hr, info);
    ret = IsErrorPropagationEnabled();
    ok(!ret, "Got %d.\n", ret);

    /* taken once; IErrorInfo is the same object */
    ret = RoOriginateError(E_FAIL, message);
    ok(ret, "Got %d.\n", ret);
    hr = GetRestrictedErrorInfo(&info);
    ok(hr == S_OK && info, "Got hr %#lx, %p.\n", hr, info);
    check_details(info, E_FAIL, NULL, L"text");
    hr = GetRestrictedErrorInfo(&again);
    ok(hr == S_FALSE && !again, "Got hr %#lx, %p.\n", hr, again);
    hr = SetRestrictedErrorInfo(info);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = GetErrorInfo(0, &error_info);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = IErrorInfo_QueryInterface(error_info, &IID_IRestrictedErrorInfo, (void **)&again);
    ok(hr == S_OK && again == info, "Got hr %#lx, %p, expected %p.\n", hr, again, info);
    IRestrictedErrorInfo_Release(again);
    text = NULL;
    hr = IErrorInfo_GetDescription(error_info, &text);
    ok(hr == S_OK && text && wcscmp(text, L"text"), "Got hr %#lx, %s.\n", hr, debugstr_w(text));
    SysFreeString(text);
    text = (BSTR)0xdeadbeef;
    hr = IErrorInfo_GetSource(error_info, &text);
    ok(hr == S_OK && !text, "Got hr %#lx, %p.\n", hr, text);
    IErrorInfo_Release(error_info);
    hr = IRestrictedErrorInfo_QueryInterface(info, &IID_IMarshal, (void **)&marshal);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    IMarshal_Release(marshal);
    hr = IRestrictedErrorInfo_QueryInterface(info, &IID_ILanguageExceptionErrorInfo, (void **)&language1);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    exception = (void *)0xdeadbeef;
    hr = ILanguageExceptionErrorInfo_GetLanguageException(language1, &exception);
    ok(hr == S_OK && !exception, "Got hr %#lx, %p.\n", hr, exception);
    ILanguageExceptionErrorInfo_Release(language1);
    IRestrictedErrorInfo_Release(info);

    /* the texts */
    ret = RoOriginateError(S_OK, message);
    ok(!ret, "Got %d.\n", ret);
    hr = GetRestrictedErrorInfo(&info);
    ok(hr == S_FALSE && !info, "Got hr %#lx, %p.\n", hr, info);
    ret = RoOriginateError(E_FAIL, NULL);
    ok(ret, "Got %d.\n", ret);
    hr = GetRestrictedErrorInfo(&info);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    check_details(info, E_FAIL, NULL, NULL);
    IRestrictedErrorInfo_Release(info);
    ret = RoOriginateError(0x80131500, NULL);
    ok(ret, "Got %d.\n", ret);
    hr = GetRestrictedErrorInfo(&info);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    check_details(info, 0x80131500, PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_ENGLISH ?
            L"The text associated with this error code could not be found.\r\n" : NULL, NULL);
    IRestrictedErrorInfo_Release(info);
    ret = RoOriginateErrorW(E_FAIL, 3, L"abcdef");
    ok(ret, "Got %d.\n", ret);
    hr = GetRestrictedErrorInfo(&info);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    check_details(info, E_FAIL, NULL, L"abc");
    IRestrictedErrorInfo_Release(info);
    for (i = 0; i < ARRAY_SIZE(large); ++i) large[i] = 'q';
    large[ARRAY_SIZE(large) - 1] = 0;
    ret = RoOriginateErrorW(E_FAIL, 0, large);
    ok(ret, "Got %d.\n", ret);
    hr = GetRestrictedErrorInfo(&info);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    large[512] = 0;
    check_details(info, E_FAIL, NULL, large);
    IRestrictedErrorInfo_Release(info);

    /* error information of another kind is taken as well, and not given */
    hr = CreateErrorInfo(&create);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    ICreateErrorInfo_QueryInterface(create, &IID_IErrorInfo, (void **)&error_info);
    SetErrorInfo(0, error_info);
    IErrorInfo_Release(error_info);
    hr = GetRestrictedErrorInfo(&info);
    ok(hr == S_FALSE && !info, "Got hr %#lx, %p.\n", hr, info);
    hr = GetErrorInfo(0, &error_info);
    ok(hr == S_FALSE, "Got hr %#lx.\n", hr);

    /* an exception of a language, and the places it went through */
    hr = CreateErrorInfo(&create2);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    ret = RoOriginateLanguageException(E_INVALIDARG, message, (IUnknown *)create);
    ok(ret, "Got %d.\n", ret);
    hr = GetRestrictedErrorInfo(&info);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    check_details(info, E_INVALIDARG, NULL, L"text");
    hr = IRestrictedErrorInfo_QueryInterface(info, &IID_ILanguageExceptionErrorInfo2, (void **)&language);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = ILanguageExceptionErrorInfo2_GetLanguageException(language, &exception);
    ok(hr == S_OK && exception == (IUnknown *)create, "Got hr %#lx, %p.\n", hr, exception);
    IUnknown_Release(exception);
    previous = head = (void *)0xdeadbeef;
    hr = ILanguageExceptionErrorInfo2_GetPreviousLanguageExceptionErrorInfo(language, &previous);
    ok(hr == S_OK && !previous, "Got hr %#lx, %p.\n", hr, previous);
    hr = ILanguageExceptionErrorInfo2_GetPropagationContextHead(language, &head);
    ok(hr == S_OK && !head, "Got hr %#lx, %p.\n", hr, head);
    hr = ILanguageExceptionErrorInfo2_CapturePropagationContext(language, (IUnknown *)create2);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = ILanguageExceptionErrorInfo2_GetPropagationContextHead(language, &head);
    ok(hr == S_OK && head && head != language, "Got hr %#lx, %p.\n", hr, head);
    hr = ILanguageExceptionErrorInfo2_GetLanguageException(head, &exception);
    ok(hr == S_OK && exception == (IUnknown *)create2, "Got hr %#lx, %p.\n", hr, exception);
    IUnknown_Release(exception);
    previous = (void *)0xdeadbeef;
    hr = ILanguageExceptionErrorInfo2_GetPreviousLanguageExceptionErrorInfo(head, &previous);
    ok(hr == S_OK && !previous, "Got hr %#lx, %p.\n", hr, previous);
    ILanguageExceptionErrorInfo2_Release(head);
    ILanguageExceptionErrorInfo2_Release(language);
    ok(!IRestrictedErrorInfo_Release(info), "The object is not gone.\n");
    ok(!ICreateErrorInfo_Release(create2), "The object is not gone.\n");
    ok(!ICreateErrorInfo_Release(create), "The object is not gone.\n");

    /* another error for one that is there, and the one that matches */
    RoOriginateError(E_FAIL, message);
    ret = RoTransformError(E_FAIL, E_ACCESSDENIED, NULL);
    ok(ret, "Got %d.\n", ret);
    hr = GetRestrictedErrorInfo(&info);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    check_details(info, E_ACCESSDENIED, NULL, NULL);
    IRestrictedErrorInfo_Release(info);
    RoOriginateError(E_FAIL, message);
    hr = RoGetMatchingRestrictedErrorInfo(E_FAIL, &info);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    check_details(info, E_FAIL, NULL, L"text");
    IRestrictedErrorInfo_Release(info);
    RoOriginateError(E_FAIL, message);
    hr = RoGetMatchingRestrictedErrorInfo(E_ACCESSDENIED, &info);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    check_details(info, E_ACCESSDENIED, NULL, NULL);
    IRestrictedErrorInfo_Release(info);
    hr = GetRestrictedErrorInfo(&info);
    ok(hr == S_FALSE, "Got hr %#lx.\n", hr);
    RoOriginateError(E_FAIL, message);
    hr = RoCaptureErrorContext(E_FAIL);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = GetRestrictedErrorInfo(&info);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    check_details(info, E_FAIL, NULL, L"text");
    hr = RoReportUnhandledError(info);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    IRestrictedErrorInfo_Release(info);
    RoOriginateError(E_FAIL, message);
    RoClearError();
    hr = GetRestrictedErrorInfo(&info);
    ok(hr == S_FALSE, "Got hr %#lx.\n", hr);

    /* nothing is kept without the flag, and with the one against it */
    hr = RoSetErrorReportingFlags(RO_ERROR_REPORTING_SUPPRESSSETERRORINFO);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = RoGetErrorReportingFlags(&flags);
    ok(hr == S_OK && flags == RO_ERROR_REPORTING_SUPPRESSSETERRORINFO, "Got hr %#lx, %#x.\n", hr, flags);
    ret = RoOriginateError(E_FAIL, message);
    ok(ret, "Got %d.\n", ret);
    hr = GetRestrictedErrorInfo(&info);
    ok(hr == S_FALSE, "Got hr %#lx.\n", hr);
    RoSetErrorReportingFlags(RO_ERROR_REPORTING_NONE);
    ret = RoOriginateError(E_FAIL, message);
    ok(ret, "Got %d.\n", ret);
    hr = GetRestrictedErrorInfo(&info);
    ok(hr == S_FALSE, "Got hr %#lx.\n", hr);
    RoSetErrorReportingFlags(RO_ERROR_REPORTING_USESETERRORINFO);
    WindowsDeleteString(message);
}

START_TEST(roapi)
{
    BOOL ret;

    load_resource(L"wine.combase.test.dll");

    test_implicit_mta();
    test_ActivationFactories();
    test_RoGetAgileReference();
    test_RoGetErrorReportingFlags();
    test_RoTransformError();
    test_free_threaded_marshaler();
    test_restricted_error_info();

    SetLastError(0xdeadbeef);
    ret = DeleteFileW(L"wine.combase.test.dll");
    todo_wine_if(!ret && GetLastError() == ERROR_ACCESS_DENIED)
    ok(ret, "Failed to delete file, error %lu\n", GetLastError());
}

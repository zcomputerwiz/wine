/*
 * Copyright 2014 Sebastian Lackner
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

#include "windef.h"
#include "winbase.h"
#include "winerror.h"

#include "slpublic.h"
#include "slerror.h"

#include <wine/test.h>

static void test_SLGetWindowsInformationDWORD(void)
{
    DWORD value;
    HRESULT res;

    res = SLGetWindowsInformationDWORD(L"Nonexistent-License-Value", NULL);
    ok(res == E_INVALIDARG, "expected E_INVALIDARG, got %08lx\n", res);

    res = SLGetWindowsInformationDWORD(NULL, &value);
    ok(res == E_INVALIDARG, "expected E_INVALIDARG, got %08lx\n", res);

    value = 0xdeadbeef;
    res = SLGetWindowsInformationDWORD(L"Nonexistent-License-Value", &value);
    ok(res == SL_E_VALUE_NOT_FOUND, "expected SL_E_VALUE_NOT_FOUND, got %08lx\n", res);
    ok(value == 0xdeadbeef, "expected value = 0xdeadbeef, got %lu\n", value);

    value = 0xdeadbeef;
    res = SLGetWindowsInformationDWORD(L"", &value);
    ok(res == SL_E_RIGHT_NOT_GRANTED || broken(res == 0xd000000d) /* Win 8 */,
       "expected SL_E_RIGHT_NOT_GRANTED, got %08lx\n", res);
    ok(value == 0xdeadbeef, "expected value = 0xdeadbeef, got %lu\n", value);

    value = 0xdeadbeef;
    res = SLGetWindowsInformationDWORD(L"Kernel-MUI-Language-Allowed", &value);
    ok(res == SL_E_DATATYPE_MISMATCHED, "expected SL_E_DATATYPE_MISMATCHED, got %08lx\n", res);
    ok(value == 0xdeadbeef, "expected value = 0xdeadbeef, got %lu\n", value);

    value = 0xdeadbeef;
    res = SLGetWindowsInformationDWORD(L"Kernel-MUI-Number-Allowed", &value);
    ok(res == S_OK, "expected S_OK, got %lu\n", res);
    ok(value != 0xdeadbeef, "expected value != 0xdeadbeef\n");
}

static void test_SLRegisterEvent(void)
{
    static const SLID windows_app = {0x55c92734, 0xd682, 0x4d71, {0x98, 0x3e, 0xd6, 0xec, 0x3f, 0x16, 0x05, 0x9f}};
    static const SLID other_app = {0x12345678, 0x1234, 0x1234, {1, 2, 3, 4, 5, 6, 7, 8}};
    HANDLE event, event2;
    HSLC slc;
    HRESULT hr;

    hr = SLOpen(&slc);
    ok(hr == S_OK, "SLOpen returned %08lx\n", hr);
    event = CreateEventW(NULL, FALSE, FALSE, NULL);
    event2 = CreateEventW(NULL, FALSE, FALSE, NULL);

    hr = SLRegisterEvent(NULL, SL_EVENT_USER_NOTIFICATION, &windows_app, event2);
    ok(hr == S_OK, "no session handle: got %08lx\n", hr);
    hr = SLUnregisterEvent(NULL, SL_EVENT_USER_NOTIFICATION, &windows_app, event2);
    ok(hr == S_OK, "no session handle: got %08lx\n", hr);

    hr = SLRegisterEvent(slc, SL_EVENT_LICENSING_STATE_CHANGED, &windows_app, event);
    /* 32-bit slc on 64-bit Windows 11 refuses a registration through an SLOpen handle */
    ok(hr == S_OK || broken(hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)), "got %08lx\n", hr);
    if (hr != S_OK)
    {
        win_skip("SLRegisterEvent with a session handle is not available\n");
        CloseHandle(event);
        CloseHandle(event2);
        SLClose(slc);
        return;
    }
    hr = SLRegisterEvent(slc, SL_EVENT_LICENSING_STATE_CHANGED, &windows_app, event);
    ok(hr == S_OK, "second registration: got %08lx\n", hr);
    hr = SLRegisterEvent(slc, SL_EVENT_POLICY_CHANGED, &other_app, event2);
    ok(hr == S_OK, "got %08lx\n", hr);
    hr = SLRegisterEvent(slc, SL_EVENT_USER_NOTIFICATION, &windows_app, event2);
    ok(hr == S_OK, "got %08lx\n", hr);

    hr = SLRegisterEvent(slc, L"msft:rm/event/nonexistent", &windows_app, event);
    ok(hr == SL_E_INVALID_EVENT_ID, "got %08lx\n", hr);
    hr = SLRegisterEvent(slc, L"MSFT:RM/EVENT/LICENSINGSTATECHANGED", &windows_app, event);
    ok(hr == SL_E_INVALID_EVENT_ID, "upper case: got %08lx\n", hr);
    hr = SLRegisterEvent(slc, L"", &windows_app, event);
    ok(hr == SL_E_INVALID_EVENT_ID, "got %08lx\n", hr);
    hr = SLRegisterEvent(slc, NULL, &windows_app, event);
    ok(hr == E_INVALIDARG, "got %08lx\n", hr);
    hr = SLRegisterEvent(slc, SL_EVENT_LICENSING_STATE_CHANGED, NULL, event);
    ok(hr == E_INVALIDARG, "got %08lx\n", hr);
    hr = SLRegisterEvent(slc, SL_EVENT_LICENSING_STATE_CHANGED, &windows_app, NULL);
    ok(hr == E_INVALIDARG, "got %08lx\n", hr);
    hr = SLRegisterEvent(slc, SL_EVENT_LICENSING_STATE_CHANGED, &windows_app, (HANDLE)0xdead);
    ok(hr == HRESULT_FROM_WIN32(ERROR_INVALID_HANDLE), "got %08lx\n", hr);

    hr = SLUnregisterEvent(slc, SL_EVENT_LICENSING_STATE_CHANGED, &windows_app, event);
    ok(hr == S_OK, "got %08lx\n", hr);
    hr = SLUnregisterEvent(slc, SL_EVENT_LICENSING_STATE_CHANGED, &windows_app, event);
    ok(hr == SL_E_EVENT_NOT_REGISTERED, "second unregistration: got %08lx\n", hr);
    hr = SLUnregisterEvent(slc, SL_EVENT_POLICY_CHANGED, &windows_app, event2);
    ok(hr == SL_E_EVENT_NOT_REGISTERED, "other application: got %08lx\n", hr);
    hr = SLUnregisterEvent(slc, SL_EVENT_POLICY_CHANGED, &other_app, event2);
    ok(hr == S_OK, "got %08lx\n", hr);
    hr = SLUnregisterEvent(slc, SL_EVENT_USER_NOTIFICATION, &windows_app, event2);
    ok(hr == S_OK, "got %08lx\n", hr);
    hr = SLUnregisterEvent(slc, L"msft:rm/event/nonexistent", &windows_app, event);
    ok(hr == SL_E_INVALID_EVENT_ID, "got %08lx\n", hr);
    hr = SLUnregisterEvent(slc, NULL, &windows_app, event);
    ok(hr == E_INVALIDARG, "got %08lx\n", hr);
    hr = SLUnregisterEvent(slc, SL_EVENT_LICENSING_STATE_CHANGED, NULL, event);
    ok(hr == E_INVALIDARG, "got %08lx\n", hr);
    hr = SLUnregisterEvent(slc, SL_EVENT_LICENSING_STATE_CHANGED, &windows_app, NULL);
    ok(hr == E_INVALIDARG, "got %08lx\n", hr);

    CloseHandle(event);
    CloseHandle(event2);
    SLClose(slc);
}

/* What Wine promises programs that install license files: a file is accepted and gets an id, nothing is kept, and
 * nothing is ever licensed. Never run on Windows, where these calls change the machine's license store. */
static void test_license_files(const char *dll, BOOL has_policies)
{
    static const SLID app = {0x12345678, 0x1234, 0x1234, {1, 2, 3, 4, 5, 6, 7, 8}};
    static const SLID null_id;
    static const BYTE blob[] = "<not a license/>";
    static const struct
    {
        SLIDTYPE type;
        BOOL by_id;
        SLIDTYPE ret;
    }
    queries[] =
    {
        {SL_ID_APPLICATION, FALSE, SL_ID_APPLICATION},
        {SL_ID_PRODUCT_SKU, FALSE, SL_ID_PRODUCT_SKU},
        {SL_ID_LICENSE_FILE, TRUE, SL_ID_LICENSE},
        {SL_ID_ALL_LICENSES, FALSE, SL_ID_LICENSE},
        {SL_ID_ALL_LICENSE_FILES, FALSE, SL_ID_LICENSE_FILE},
    };
    HRESULT (WINAPI *pSLConsumeRight)(HSLC, const SLID *, const SLID *, PCWSTR, void *);
    HRESULT (WINAPI *pSLGetLicensingStatusInformation)(HSLC, const SLID *, const SLID *, PCWSTR, UINT *,
                                                       SL_LICENSING_STATUS **);
    HRESULT (WINAPI *pSLGetSLIDList)(HSLC, SLIDTYPE, const SLID *, SLIDTYPE, UINT *, SLID **);
    HRESULT (WINAPI *pSLInstallLicense)(HSLC, UINT, const BYTE *, SLID *);
    HRESULT (WINAPI *pSLLoadApplicationPolicies)(const SLID *, const SLID *, DWORD, HSLP *);
    HRESULT (WINAPI *pSLSetAuthenticationData)(HSLC, UINT, const BYTE *);
    HRESULT (WINAPI *pSLUninstallLicense)(HSLC, const SLID *);
    HRESULT (WINAPI *pSLUnloadApplicationPolicies)(HSLP, DWORD);
    SL_LICENSING_STATUS *status;
    HMODULE module;
    SLID id, id2, *ids;
    HSLP policies;
    UINT count, i;
    HSLC slc;
    HRESULT hr;

    if (!winetest_platform_is_wine)
    {
        skip("not changing the licenses of a Windows machine\n");
        return;
    }

    winetest_push_context("%s", dll);
    module = LoadLibraryA(dll);
    ok(!!module, "not loaded, error %lu\n", GetLastError());
    /* Windows 11's slc.dll does not export the last three, though the documentation names it for them */
#define GET_PROC(name, present) p##name = (void *)GetProcAddress(module, #name); \
                                ok(!!p##name == (present), #name " is at %p\n", p##name)
    GET_PROC(SLConsumeRight, TRUE);
    GET_PROC(SLGetLicensingStatusInformation, TRUE);
    GET_PROC(SLGetSLIDList, TRUE);
    GET_PROC(SLInstallLicense, TRUE);
    GET_PROC(SLUninstallLicense, TRUE);
    GET_PROC(SLLoadApplicationPolicies, has_policies);
    GET_PROC(SLSetAuthenticationData, has_policies);
    GET_PROC(SLUnloadApplicationPolicies, has_policies);
#undef GET_PROC

    hr = SLOpen(&slc);
    ok(hr == S_OK, "got %08lx\n", hr);

    id = null_id;
    hr = pSLInstallLicense(slc, 0, blob, &id);
    ok(hr == E_INVALIDARG, "got %08lx\n", hr);
    hr = pSLInstallLicense(slc, sizeof(blob), NULL, &id);
    ok(hr == E_INVALIDARG, "got %08lx\n", hr);
    ok(IsEqualGUID(&id, &null_id), "got %s\n", wine_dbgstr_guid(&id));
    hr = pSLInstallLicense(slc, sizeof(blob), blob, NULL);
    ok(hr == E_INVALIDARG, "got %08lx\n", hr);

    hr = pSLInstallLicense(slc, sizeof(blob), blob, &id);
    ok(hr == S_OK, "got %08lx\n", hr);
    ok(!IsEqualGUID(&id, &null_id), "no id\n");
    id2 = null_id;
    hr = pSLInstallLicense(slc, sizeof(blob), blob, &id2);
    ok(hr == S_OK, "got %08lx\n", hr);
    ok(!IsEqualGUID(&id2, &null_id), "no id\n");
    ok(!IsEqualGUID(&id2, &id), "got the same id twice\n");

    /* it is not kept */
    hr = pSLGetSLIDList(slc, SL_ID_APPLICATION, NULL, SL_ID_APPLICATION, NULL, &ids);
    ok(hr == E_INVALIDARG, "got %08lx\n", hr);
    hr = pSLGetSLIDList(slc, SL_ID_APPLICATION, NULL, SL_ID_APPLICATION, &count, NULL);
    ok(hr == E_INVALIDARG, "got %08lx\n", hr);
    for (i = 0; i < ARRAY_SIZE(queries); i++)
    {
        winetest_push_context("query %u", i);
        count = 0;
        ids = NULL;
        hr = pSLGetSLIDList(slc, queries[i].type, queries[i].by_id ? &id : NULL, queries[i].ret, &count, &ids);
        ok(FAILED(hr), "got %08lx\n", hr);
        ok(!count && !ids, "got %u ids at %p\n", count, ids);
        winetest_pop_context();
    }
    hr = pSLUninstallLicense(slc, NULL);
    ok(hr == E_INVALIDARG, "got %08lx\n", hr);
    hr = pSLUninstallLicense(slc, &id);
    ok(hr == SL_E_LICENSE_FILE_NOT_INSTALLED, "got %08lx\n", hr);

    /* and gives no right */
    if (has_policies)
    {
        hr = pSLSetAuthenticationData(slc, sizeof(blob), blob);
        ok(FAILED(hr), "got %08lx\n", hr);
    }
    hr = pSLConsumeRight(slc, NULL, NULL, NULL, NULL);
    ok(hr == E_INVALIDARG, "got %08lx\n", hr);
    hr = pSLConsumeRight(slc, &app, NULL, NULL, NULL);
    ok(FAILED(hr), "got %08lx\n", hr);
    count = 0;
    status = NULL;
    hr = pSLGetLicensingStatusInformation(slc, &app, NULL, NULL, &count, &status);
    ok(hr == SL_E_RIGHT_NOT_CONSUMED, "got %08lx\n", hr);
    hr = pSLGetLicensingStatusInformation(slc, NULL, NULL, NULL, &count, &status);
    ok(hr == SL_E_RIGHT_NOT_CONSUMED, "got %08lx\n", hr);
    ok(!count && !status, "got %u states at %p\n", count, status);

    /* nor a policy */
    if (has_policies)
    {
        hr = pSLLoadApplicationPolicies(NULL, NULL, 0, &policies);
        ok(hr == E_INVALIDARG, "got %08lx\n", hr);
        hr = pSLLoadApplicationPolicies(&app, NULL, 0, NULL);
        ok(hr == E_INVALIDARG, "got %08lx\n", hr);
        hr = pSLLoadApplicationPolicies(&app, NULL, 0, &policies);
        ok(FAILED(hr), "got %08lx\n", hr);
        hr = pSLUnloadApplicationPolicies(NULL, 0);
        ok(hr == E_INVALIDARG, "got %08lx\n", hr);
        hr = pSLUnloadApplicationPolicies((HSLP)0xdeadbeef, 0);
        ok(hr == SL_E_APPLICATION_POLICIES_NOT_LOADED, "got %08lx\n", hr);
    }

    SLClose(slc);
    FreeLibrary(module);
    winetest_pop_context();
}

START_TEST(slc)
{
    test_SLGetWindowsInformationDWORD();
    test_SLRegisterEvent();
    test_license_files("sppc.dll", TRUE);
    test_license_files("slc.dll", FALSE);
}

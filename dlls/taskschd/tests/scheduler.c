/*
 * Copyright 2014 Dmitry Timoshkov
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
#include <assert.h>

#define COBJMACROS

#include "windef.h"
#include "winternl.h"
#include "winbase.h"
#include "initguid.h"
#include "objbase.h"
#include "taskschd.h"

#include <wine/test.h>

static BOOL is_process_elevated(void)
{
    HANDLE token;
    if (OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &token ))
    {
        TOKEN_ELEVATION_TYPE type;
        DWORD size;
        BOOL ret;

        ret = GetTokenInformation( token, TokenElevationType, &type, sizeof(type), &size );
        CloseHandle( token );
        return (ret && type == TokenElevationTypeFull);
    }
    return FALSE;
}

static void test_Connect(void)
{
    WCHAR comp_name[MAX_COMPUTERNAME_LENGTH + 1];
    WCHAR user_name[256];
    WCHAR domain_name[256];
    DWORD len;
    HRESULT hr;
    BSTR bstr;
    VARIANT v_null, v_comp;
    VARIANT_BOOL vbool;
    BOOL was_connected;
    ITaskService *service;

    hr = CoCreateInstance(&CLSID_TaskScheduler, NULL, CLSCTX_INPROC_SERVER, &IID_ITaskService, (void **)&service);
    if (hr != S_OK)
    {
        win_skip("CoCreateInstance(CLSID_TaskScheduler) error %#lx\n", hr);
        return;
    }

    hr = ITaskService_get_Connected(service, NULL);
    ok(hr == E_POINTER, "expected E_POINTER, got %#lx\n", hr);

    vbool = 0xdead;
    hr = ITaskService_get_Connected(service, &vbool);
    ok(hr == S_OK, "get_Connected error %#lx\n", hr);
    ok(vbool == VARIANT_FALSE, "expected VARIANT_FALSE, got %d\n", vbool);

    hr = ITaskService_get_TargetServer(service, NULL);
    ok(hr == E_POINTER, "expected E_POINTER, got %#lx\n", hr);

    hr = ITaskService_get_TargetServer(service, &bstr);
    ok(hr == HRESULT_FROM_WIN32(ERROR_ONLY_IF_CONNECTED), "expected ERROR_ONLY_IF_CONNECTED, got %#lx\n", hr);

    hr = ITaskService_get_ConnectedUser(service, NULL);
    ok(hr == E_POINTER, "expected E_POINTER, got %#lx\n", hr);

    hr = ITaskService_get_ConnectedUser(service, &bstr);
    ok(hr == HRESULT_FROM_WIN32(ERROR_ONLY_IF_CONNECTED), "expected ERROR_ONLY_IF_CONNECTED, got %#lx\n", hr);

    hr = ITaskService_get_ConnectedDomain(service, NULL);
    ok(hr == E_POINTER, "expected E_POINTER, got %#lx\n", hr);

    hr = ITaskService_get_ConnectedDomain(service, &bstr);
    ok(hr == HRESULT_FROM_WIN32(ERROR_ONLY_IF_CONNECTED), "expected ERROR_ONLY_IF_CONNECTED, got %#lx\n", hr);

    /* Win7 doesn't support UNC \\ prefix, but according to a user
     * comment on MSDN Win8 supports both ways.
     */
    len = ARRAY_SIZE(comp_name);
    GetComputerNameW(comp_name, &len);

    V_VT(&v_null) = VT_NULL;

    V_VT(&v_comp) = VT_BSTR;
    V_BSTR(&v_comp) = SysAllocString(comp_name);

    hr = ITaskService_Connect(service, v_comp, v_null, v_null, v_null);
    ok(hr == S_OK || (hr == E_ACCESSDENIED && !is_process_elevated()),
       "Connect error %#lx\n", hr);
    was_connected = hr == S_OK;
    SysFreeString(V_BSTR(&v_comp));

    V_BSTR(&v_comp) = SysAllocString(L"0.0.0.0");
    hr = ITaskService_Connect(service, v_comp, v_null, v_null, v_null);
    ok(hr == HRESULT_FROM_WIN32(RPC_S_INVALID_NET_ADDR) || hr == HRESULT_FROM_WIN32(ERROR_BAD_NETPATH) /* VM */,
       "expected RPC_S_INVALID_NET_ADDR, got %#lx\n", hr);
    SysFreeString(V_BSTR(&v_comp));

    vbool = 0xdead;
    hr = ITaskService_get_Connected(service, &vbool);
    ok(hr == S_OK, "get_Connected error %#lx\n", hr);
    ok(vbool == VARIANT_FALSE || (was_connected && vbool == VARIANT_TRUE),
       "Connect shouldn't trash an existing connection, got %d (was connected %d)\n", vbool, was_connected);

    V_BSTR(&v_comp) = SysAllocString(L"");
    hr = ITaskService_Connect(service, v_comp, v_null, v_null, v_null);
    ok(hr == S_OK, "Connect error %#lx\n", hr);
    SysFreeString(V_BSTR(&v_comp));

    V_BSTR(&v_comp) = NULL;
    hr = ITaskService_Connect(service, v_comp, v_null, v_null, v_null);
    ok(hr == S_OK, "Connect error %#lx\n", hr);

    hr = ITaskService_Connect(service, v_null, v_null, v_null, v_null);
    ok(hr == S_OK, "Connect error %#lx\n", hr);

    vbool = 0xdead;
    hr = ITaskService_get_Connected(service, &vbool);
    ok(hr == S_OK, "get_Connected error %#lx\n", hr);
    ok(vbool == VARIANT_TRUE, "expected VARIANT_TRUE, got %d\n", vbool);

    hr = ITaskService_get_TargetServer(service, &bstr);
    ok(hr == S_OK, "get_TargetServer error %#lx\n", hr);
    ok(!lstrcmpW(comp_name, bstr), "compname %s != server name %s\n", wine_dbgstr_w(comp_name), wine_dbgstr_w(bstr));
    SysFreeString(bstr);

    len = ARRAY_SIZE(user_name);
    GetUserNameW(user_name, &len);

    hr = ITaskService_get_ConnectedUser(service, &bstr);
    ok(hr == S_OK, "get_ConnectedUser error %#lx\n", hr);
    ok(!lstrcmpW(user_name, bstr), "username %s != user name %s\n", wine_dbgstr_w(user_name), wine_dbgstr_w(bstr));
    SysFreeString(bstr);

    len = ARRAY_SIZE(domain_name);
    if (!GetEnvironmentVariableW(L"USERDOMAIN", domain_name, len))
    {
         GetComputerNameExW(ComputerNameDnsHostname, domain_name, &len);
    }

    hr = ITaskService_get_ConnectedDomain(service, &bstr);
    ok(hr == S_OK, "get_ConnectedDomain error %#lx\n", hr);
    ok(!lstrcmpiW(domain_name, bstr), "domainname %s != domain name %s\n", wine_dbgstr_w(domain_name), wine_dbgstr_w(bstr));
    SysFreeString(bstr);

    ITaskService_Release(service);
}

static void test_GetFolder(void)
{
    static WCHAR dot[] = L".";
    static WCHAR empty[] = L"";
    static WCHAR slash[] = L"/";
    static WCHAR bslash[] = L"\\";
    static WCHAR Wine[] = L"\\Wine";
    static WCHAR Wine_Folder1[] = L"\\Wine\\Folder1";
    static WCHAR Wine_Folder1_[] = L"\\Wine\\Folder1\\";
    static WCHAR Wine_Folder1_Folder2[] = L"\\Wine\\Folder1\\Folder2";
    static WCHAR Folder1_Folder2[] = L"\\Folder1\\Folder2";
    HRESULT hr;
    BSTR bstr;
    VARIANT v_null;
    ITaskService *service;
    ITaskFolder *folder, *subfolder, *subfolder2;

    hr = CoCreateInstance(&CLSID_TaskScheduler, NULL, CLSCTX_INPROC_SERVER, &IID_ITaskService, (void **)&service);
    if (hr != S_OK)
    {
        win_skip("CoCreateInstance(CLSID_TaskScheduler) error %#lx\n", hr);
        return;
    }

    hr = ITaskService_GetFolder(service, NULL, &folder);
    ok(hr == HRESULT_FROM_WIN32(ERROR_ONLY_IF_CONNECTED), "expected ERROR_ONLY_IF_CONNECTED, got %#lx\n", hr);

    V_VT(&v_null) = VT_NULL;

    hr = ITaskService_Connect(service, v_null, v_null, v_null, v_null);
    ok(hr == S_OK, "Connect error %#lx\n", hr);

    hr = ITaskService_GetFolder(service, slash, &folder);
    todo_wine
    ok(hr == HRESULT_FROM_WIN32(ERROR_INVALID_NAME), "expected ERROR_INVALID_NAME, got %#lx\n", hr);

    hr = ITaskService_GetFolder(service, dot, &folder);
    ok(hr == HRESULT_FROM_WIN32(ERROR_INVALID_NAME) || hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) /* win7 */,
       "expected ERROR_INVALID_NAME, got %#lx\n", hr);

    hr = ITaskService_GetFolder(service, bslash, &folder);
    ok(hr == S_OK, "GetFolder error %#lx\n", hr);
    ITaskFolder_Release(folder);

    hr = ITaskService_GetFolder(service, NULL, NULL);
    ok(hr == E_POINTER, "expected E_POINTER, got %#lx\n", hr);

    hr = ITaskService_GetFolder(service, empty, &folder);
    ok(hr == S_OK, "GetFolder error %#lx\n", hr);
    ITaskFolder_Release(folder);

    hr = ITaskService_GetFolder(service, NULL, &folder);
    ok(hr == S_OK, "GetFolder error %#lx\n", hr);

    hr = ITaskFolder_get_Name(folder, NULL);
    ok(hr == E_POINTER, "expected E_POINTER, got %#lx\n", hr);

    hr = ITaskFolder_get_Name(folder, &bstr);
    ok (hr == S_OK, "get_Name error %#lx\n", hr);
    ok(!lstrcmpW(bstr, bslash), "expected '\\', got %s\n", wine_dbgstr_w(bstr));
    SysFreeString(bstr);

    hr = ITaskFolder_get_Path(folder, NULL);
    ok(hr == E_POINTER, "expected E_POINTER, got %#lx\n", hr);

    hr = ITaskFolder_get_Path(folder, &bstr);
    ok(hr == S_OK, "get_Path error %#lx\n", hr);
    ok(!lstrcmpW(bstr, bslash), "expected '\\', got %s\n", wine_dbgstr_w(bstr));
    SysFreeString(bstr);

    hr = ITaskFolder_CreateFolder(folder, NULL, v_null, &subfolder);
    ok(hr == E_INVALIDARG, "expected E_INVALIDARG, got %#lx\n", hr);

    /* Just in case something was left from previous runs */
    ITaskFolder_DeleteFolder(folder, Wine_Folder1_Folder2, 0);
    ITaskFolder_DeleteFolder(folder, Wine_Folder1, 0);
    ITaskFolder_DeleteFolder(folder, Wine, 0);

    hr = ITaskFolder_CreateFolder(folder, slash, v_null, &subfolder);
    todo_wine
    ok(hr == HRESULT_FROM_WIN32(ERROR_INVALID_NAME), "expected ERROR_INVALID_NAME, got %#lx\n", hr);

    hr = ITaskService_GetFolder(service, Wine_Folder1_Folder2, &subfolder);
    ok(hr == HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND) || hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) /* win7 */,
       "expected ERROR_PATH_NOT_FOUND, got %#lx\n", hr);

    hr = ITaskFolder_CreateFolder(folder, bslash, v_null, &subfolder);
    todo_wine
    ok(hr == E_INVALIDARG, "expected E_INVALIDARG, got %#lx\n", hr);

    hr = ITaskFolder_CreateFolder(folder, Wine_Folder1_Folder2, v_null, &subfolder);
    ok(hr == S_OK, "CreateFolder error %#lx\n", hr);
    ITaskFolder_Release(subfolder);

    hr = ITaskFolder_CreateFolder(folder, Wine, v_null, NULL);
    ok(hr == HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS), "expected ERROR_ALREADY_EXISTS, got %#lx\n", hr);

    hr = ITaskFolder_CreateFolder(folder, Wine_Folder1_, v_null, &subfolder);
    ok(hr == HRESULT_FROM_WIN32(ERROR_INVALID_NAME), "expected ERROR_INVALID_NAME, got %#lx\n", hr);

    hr = ITaskFolder_CreateFolder(folder, Wine, v_null, &subfolder);
    ok(hr == HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS), "expected ERROR_ALREADY_EXISTS, got %#lx\n", hr);
    hr = ITaskFolder_CreateFolder(folder, Wine+1, v_null, &subfolder);
    ok(hr == HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS), "expected ERROR_ALREADY_EXISTS, got %#lx\n", hr);
    hr = ITaskFolder_CreateFolder(folder, Wine_Folder1, v_null, &subfolder);
    ok(hr == HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS), "expected ERROR_ALREADY_EXISTS, got %#lx\n", hr);
    hr = ITaskFolder_CreateFolder(folder, Wine_Folder1+1, v_null, &subfolder);
    ok(hr == HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS), "expected ERROR_ALREADY_EXISTS, got %#lx\n", hr);
    hr = ITaskFolder_CreateFolder(folder, Wine_Folder1_Folder2, v_null, &subfolder);
    ok(hr == HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS), "expected ERROR_ALREADY_EXISTS, got %#lx\n", hr);
    hr = ITaskFolder_CreateFolder(folder, Wine_Folder1_Folder2+1, v_null, &subfolder);
    ok(hr == HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS), "expected ERROR_ALREADY_EXISTS, got %#lx\n", hr);

    hr = ITaskService_GetFolder(service, Wine_Folder1_Folder2, NULL);
    ok(hr == E_POINTER, "expected E_POINTER, got %#lx\n", hr);

    hr = ITaskService_GetFolder(service, Wine_Folder1_Folder2, &subfolder);
    ok(hr == S_OK, "GetFolder error %#lx\n", hr);

    hr = ITaskFolder_get_Name(subfolder, &bstr);
    ok (hr == S_OK, "get_Name error %#lx\n", hr);
    ok(!lstrcmpW(bstr, L"Folder2"), "expected Folder2, got %s\n", wine_dbgstr_w(bstr));
    SysFreeString(bstr);
    hr = ITaskFolder_get_Path(subfolder, &bstr);
    ok(hr == S_OK, "get_Path error %#lx\n", hr);
    ok(!lstrcmpW(bstr, Wine_Folder1_Folder2), "expected \\Wine\\Folder1\\Folder2, got %s\n", wine_dbgstr_w(bstr));
    SysFreeString(bstr);
    ITaskFolder_Release(subfolder);

    hr = ITaskService_GetFolder(service, Wine_Folder1_Folder2+1, &subfolder);
    ok(hr == S_OK, "GetFolder error %#lx\n", hr);
    hr = ITaskFolder_get_Name(subfolder, &bstr);
    ok (hr == S_OK, "get_Name error %#lx\n", hr);
    ok(!lstrcmpW(bstr, L"Folder2"), "expected Folder2, got %s\n", wine_dbgstr_w(bstr));
    SysFreeString(bstr);
    hr = ITaskFolder_get_Path(subfolder, &bstr);
    ok(hr == S_OK, "get_Path error %#lx\n", hr);
    ok(!lstrcmpW(bstr, Wine_Folder1_Folder2+1), "expected Wine\\Folder1\\Folder2, got %s\n", wine_dbgstr_w(bstr));
    SysFreeString(bstr);
    ITaskFolder_Release(subfolder);

    hr = ITaskService_GetFolder(service, Wine_Folder1, &subfolder);
    ok(hr == S_OK, "GetFolder error %#lx\n", hr);
    hr = ITaskFolder_get_Name(subfolder, &bstr);
    ok (hr == S_OK, "get_Name error %#lx\n", hr);
    ok(!lstrcmpW(bstr, L"Folder1"), "expected Folder1, got %s\n", wine_dbgstr_w(bstr));
    SysFreeString(bstr);
    hr = ITaskFolder_get_Path(subfolder, &bstr);
    ok(hr == S_OK, "get_Path error %#lx\n", hr);
    ok(!lstrcmpW(bstr, Wine_Folder1), "expected \\Wine\\Folder1, got %s\n", wine_dbgstr_w(bstr));
    SysFreeString(bstr);
    ITaskFolder_Release(subfolder);

    hr = ITaskService_GetFolder(service, Wine, &subfolder);
    ok(hr == S_OK, "GetFolder error %#lx\n", hr);
    hr = ITaskFolder_get_Name(subfolder, &bstr);
    ok (hr == S_OK, "get_Name error %#lx\n", hr);
    ok(!lstrcmpW(bstr, Wine+1), "expected Wine, got %s\n", wine_dbgstr_w(bstr));
    SysFreeString(bstr);
    hr = ITaskFolder_get_Path(subfolder, &bstr);
    ok(hr == S_OK, "get_Path error %#lx\n", hr);
    ok(!lstrcmpW(bstr, Wine), "expected \\Wine, got %s\n", wine_dbgstr_w(bstr));
    SysFreeString(bstr);
    ITaskFolder_Release(subfolder);

    hr = ITaskService_GetFolder(service, Wine+1, &subfolder);
    ok(hr == S_OK, "GetFolder error %#lx\n", hr);
    hr = ITaskFolder_get_Name(subfolder, &bstr);
    ok (hr == S_OK, "get_Name error %#lx\n", hr);
    ok(!lstrcmpW(bstr, Wine+1), "expected Wine, got %s\n", wine_dbgstr_w(bstr));
    SysFreeString(bstr);
    hr = ITaskFolder_get_Path(subfolder, &bstr);
    ok(hr == S_OK, "get_Path error %#lx\n", hr);
    ok(!lstrcmpW(bstr, Wine+1), "expected Wine, got %s\n", wine_dbgstr_w(bstr));
    SysFreeString(bstr);

    hr = ITaskFolder_GetFolder(subfolder, bslash, &subfolder2);
    ok(hr == HRESULT_FROM_WIN32(ERROR_INVALID_NAME), "expected ERROR_INVALID_NAME, got %#lx\n", hr);

    hr = ITaskFolder_GetFolder(subfolder, NULL, &subfolder2);
    ok(hr == E_INVALIDARG, "expected E_INVALIDARG, got %#lx\n", hr);

    hr = ITaskFolder_GetFolder(subfolder, empty, &subfolder2);
    ok(hr == S_OK, "GetFolder error %#lx\n", hr);
    hr = ITaskFolder_get_Name(subfolder2, &bstr);
    ok (hr == S_OK, "get_Name error %#lx\n", hr);
    ok(!lstrcmpW(bstr, Wine+1), "expected Wine, got %s\n", wine_dbgstr_w(bstr));
    SysFreeString(bstr);
    hr = ITaskFolder_get_Path(subfolder2, &bstr);
    ok(hr == S_OK, "get_Path error %#lx\n", hr);
    ok(!lstrcmpW(bstr, Wine+1), "expected Wine, got %s\n", wine_dbgstr_w(bstr));
    SysFreeString(bstr);
    ITaskFolder_Release(subfolder2);

    hr = ITaskFolder_GetFolder(subfolder, Folder1_Folder2, &subfolder2);
    ok(hr == S_OK, "GetFolder error %#lx\n", hr);
    hr = ITaskFolder_get_Name(subfolder2, &bstr);
    ok (hr == S_OK, "get_Name error %#lx\n", hr);
    ok(!lstrcmpW(bstr, L"Folder2"), "expected Folder2, got %s\n", wine_dbgstr_w(bstr));
    SysFreeString(bstr);
    hr = ITaskFolder_get_Path(subfolder2, &bstr);
    ok(hr == S_OK, "get_Path error %#lx\n", hr);
    ok(!lstrcmpW(bstr, Wine_Folder1_Folder2+1), "expected Wine\\Folder1\\Folder2, got %s\n", wine_dbgstr_w(bstr));
    SysFreeString(bstr);
    ITaskFolder_Release(subfolder2);

    hr = ITaskFolder_GetFolder(subfolder, Folder1_Folder2+1, &subfolder2);
    ok(hr == S_OK, "GetFolder error %#lx\n", hr);

    hr = ITaskFolder_get_Name(subfolder2, &bstr);
    ok (hr == S_OK, "get_Name error %#lx\n", hr);
    ok(!lstrcmpW(bstr, L"Folder2"), "expected Folder2, got %s\n", wine_dbgstr_w(bstr));
    SysFreeString(bstr);
    hr = ITaskFolder_get_Path(subfolder2, &bstr);
    ok(hr == S_OK, "get_Path error %#lx\n", hr);
    ok(!lstrcmpW(bstr, Wine_Folder1_Folder2+1), "expected Wine\\Folder1\\Folder2, got %s\n", wine_dbgstr_w(bstr));
    SysFreeString(bstr);
    ITaskFolder_Release(subfolder2);

    ITaskFolder_Release(subfolder);

    hr = ITaskFolder_DeleteFolder(folder, Wine, 0);
    ok(hr == HRESULT_FROM_WIN32(ERROR_DIR_NOT_EMPTY), "expected ERROR_DIR_NOT_EMPTY, got %#lx\n", hr);

    hr = ITaskFolder_DeleteFolder(folder, Wine_Folder1_Folder2, 0);
    ok(hr == S_OK, "DeleteFolder error %#lx\n", hr);
    hr = ITaskFolder_DeleteFolder(folder, Wine_Folder1+1, 0);
    ok(hr == S_OK, "DeleteFolder error %#lx\n", hr);
    hr = ITaskFolder_DeleteFolder(folder, Wine+1, 0);
    ok(hr == S_OK, "DeleteFolder error %#lx\n", hr);

    hr = ITaskFolder_DeleteFolder(folder, Wine, 0);
    ok(hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) || hr == S_OK /* win7 */, "expected ERROR_FILE_NOT_FOUND, got %#lx\n", hr);

    hr = ITaskFolder_DeleteFolder(folder, NULL, 0);
    ok(hr == E_ACCESSDENIED || hr == E_INVALIDARG /* Vista */, "expected E_ACCESSDENIED, got %#lx\n", hr);

    hr = ITaskFolder_DeleteFolder(folder, empty, 0);
    ok(hr == E_ACCESSDENIED || hr == E_INVALIDARG /* Vista */, "expected E_ACCESSDENIED, got %#lx\n", hr);

    hr = ITaskFolder_DeleteFolder(folder, slash, 0);
    todo_wine
    ok(hr == HRESULT_FROM_WIN32(ERROR_INVALID_NAME), "expected ERROR_INVALID_NAME, got %#lx\n", hr);

    ITaskFolder_Release(folder);
    ITaskService_Release(service);
}

static void set_var(int vt, VARIANT *var, LONG val)
{
    V_VT(var) = vt;

    switch(vt)
    {
    case VT_I1:
    case VT_UI1:
        V_UI1(var) = (BYTE)val;
        break;

    case VT_I2:
    case VT_UI2:
        V_UI2(var) = (USHORT)val;
        break;

    case VT_I4:
    case VT_UI4:
        V_UI4(var) = val;
        break;

    case VT_I8:
    case VT_UI8:
        V_UI8(var) = val;
        break;

    case VT_INT:
    case VT_UINT:
        V_UINT(var) = val;
        break;

    default:
        assert(0);
        break;
    }
}

static void test_FolderCollection(void)
{
    static WCHAR Wine[] = L"\\Wine";
    static WCHAR Wine_Folder1[] = L"\\Wine\\Folder1";
    static WCHAR Wine_Folder2[] = L"\\Wine\\Folder2";
    static WCHAR Wine_Folder3[] = L"\\Wine\\Folder3";
    HRESULT hr;
    BSTR bstr;
    VARIANT v_null, var[3];
    ITaskService *service;
    ITaskFolder *root, *folder, *subfolder;
    ITaskFolderCollection *folders;
    IUnknown *unknown;
    IEnumVARIANT *enumvar;
    ULONG count, i;
    BOOL is_first;
    VARIANT idx;
    static const int vt[] = { VT_I1, VT_I2, VT_I4, VT_I8, VT_UI1, VT_UI2, VT_UI4, VT_UI8, VT_INT, VT_UINT };

    hr = CoCreateInstance(&CLSID_TaskScheduler, NULL, CLSCTX_INPROC_SERVER, &IID_ITaskService, (void **)&service);
    if (hr != S_OK)
    {
        win_skip("CoCreateInstance(CLSID_TaskScheduler) error %#lx\n", hr);
        return;
    }

    V_VT(&v_null) = VT_NULL;

    hr = ITaskService_Connect(service, v_null, v_null, v_null, v_null);
    ok(hr == S_OK, "Connect error %#lx\n", hr);

    hr = ITaskService_GetFolder(service, NULL, &root);
    ok(hr == S_OK, "GetFolder error %#lx\n", hr);

    /* Just in case something was left from previous runs */
    ITaskFolder_DeleteFolder(root, Wine_Folder1, 0);
    ITaskFolder_DeleteFolder(root, Wine_Folder2, 0);
    ITaskFolder_DeleteFolder(root, Wine_Folder3, 0);
    ITaskFolder_DeleteFolder(root, Wine, 0);

    hr = ITaskFolder_CreateFolder(root, Wine_Folder1, v_null, &subfolder);
    ok(hr == S_OK, "CreateFolder error %#lx\n", hr);
    ITaskFolder_Release(subfolder);

    hr = ITaskFolder_CreateFolder(root, Wine_Folder2, v_null, &subfolder);
    ok(hr == S_OK, "CreateFolder error %#lx\n", hr);
    ITaskFolder_Release(subfolder);

    hr = ITaskFolder_GetFolder(root, Wine, &folder);
    ok(hr == S_OK, "GetFolder error %#lx\n", hr);

    hr = ITaskFolder_GetFolders(folder, 0, NULL);
    ok (hr == E_POINTER, "expected E_POINTER, got %#lx\n", hr);

    hr = ITaskFolder_GetFolders(folder, 0, &folders);
    ok(hr == S_OK, "GetFolders error %#lx\n", hr);

    ITaskFolder_Release(folder);

    hr = ITaskFolderCollection_get_Count(folders, NULL);
    ok (hr == E_POINTER, "expected E_POINTER, got %#lx\n", hr);

    count = 0;
    hr = ITaskFolderCollection_get_Count(folders, (LONG *)&count);
    ok(hr == S_OK, "get_Count error %#lx\n", hr);
    ok(count == 2, "expected 2, got %ld\n", count);

    hr = ITaskFolder_CreateFolder(root, Wine_Folder3, v_null, &subfolder);
    ok(hr == S_OK, "CreateFolder error %#lx\n", hr);
    ITaskFolder_Release(subfolder);

    count = 0;
    hr = ITaskFolderCollection_get_Count(folders, (LONG *)&count);
    ok(hr == S_OK, "get_Count error %#lx\n", hr);
    ok(count == 2, "expected 2, got %ld\n", count);

    set_var(VT_INT, &idx, 0);
    hr = ITaskFolderCollection_get_Item(folders, idx, NULL);
    ok (hr == E_POINTER, "expected E_POINTER, got %#lx\n", hr);

    for (i = 0; i < ARRAY_SIZE(vt); i++)
    {
        set_var(vt[i], &idx, 1);
        hr = ITaskFolderCollection_get_Item(folders, idx, &subfolder);
        ok(hr == S_OK, "get_Item(vt = %d) error %#lx\n", vt[i], hr);
        ITaskFolder_Release(subfolder);
    }

    for (i = 0; i <= count; i++)
    {
        V_VT(&idx) = VT_I4;
        V_UI4(&idx) = i;
        hr = ITaskFolderCollection_get_Item(folders, idx, &subfolder);
        if (i == 0)
        {
            ok (hr == E_INVALIDARG, "expected E_INVALIDARG, got %#lx\n", hr);
            continue;
        }
        ok(hr == S_OK, "get_Item error %#lx\n", hr);

        hr = ITaskFolder_get_Path(subfolder, &bstr);
        ok(hr == S_OK, "get_Path error %#lx\n", hr);
        is_first = !lstrcmpW(bstr, Wine_Folder1);
        if (is_first)
            ok(!lstrcmpW(bstr, Wine_Folder1), "expected \\Wine\\Folder1, got %s\n", wine_dbgstr_w(bstr));
        else
            ok(!lstrcmpW(bstr, Wine_Folder2), "expected \\Wine\\Folder2, got %s\n", wine_dbgstr_w(bstr));
        SysFreeString(bstr);

        hr = ITaskFolder_get_Name(subfolder, &bstr);
        ok(hr == S_OK, "get_Name error %#lx\n", hr);
        if (is_first)
            ok(!lstrcmpW(bstr, L"Folder1"), "expected Folder1, got %s\n", wine_dbgstr_w(bstr));
        else
            ok(!lstrcmpW(bstr, L"Folder2"), "expected Folder2, got %s\n", wine_dbgstr_w(bstr));

        ITaskFolder_Release(subfolder);

        V_VT(&idx) = VT_BSTR;
        V_BSTR(&idx) = bstr;
        hr = ITaskFolderCollection_get_Item(folders, idx, &subfolder);
        ok(hr == S_OK, "get_Item error %#lx\n", hr);
        SysFreeString(bstr);

        hr = ITaskFolder_get_Path(subfolder, &bstr);
        ok(hr == S_OK, "get_Path error %#lx\n", hr);
        if (is_first)
            ok(!lstrcmpW(bstr, Wine_Folder1), "expected \\Wine\\Folder1, got %s\n", wine_dbgstr_w(bstr));
        else
            ok(!lstrcmpW(bstr, Wine_Folder2), "expected \\Wine\\Folder2, got %s\n", wine_dbgstr_w(bstr));
        SysFreeString(bstr);

        hr = ITaskFolder_get_Name(subfolder, &bstr);
        ok(hr == S_OK, "get_Name error %#lx\n", hr);
        if (is_first)
            ok(!lstrcmpW(bstr, L"Folder1"), "expected Folder1, got %s\n", wine_dbgstr_w(bstr));
        else
            ok(!lstrcmpW(bstr, L"Folder2"), "expected Folder2, got %s\n", wine_dbgstr_w(bstr));
        SysFreeString(bstr);

        ITaskFolder_Release(subfolder);
    }

    V_VT(&idx) = VT_I4;
    V_UI4(&idx) = 3;
    hr = ITaskFolderCollection_get_Item(folders, idx, &subfolder);
    ok (hr == E_INVALIDARG, "expected E_INVALIDARG, got %#lx\n", hr);

    hr = ITaskFolderCollection_QueryInterface(folders, &IID_IEnumVARIANT, (void **)&enumvar);
    ok(hr == E_NOINTERFACE, "expected E_NOINTERFACE, got %#lx\n", hr);
    hr = ITaskFolderCollection_QueryInterface(folders, &IID_IEnumUnknown, (void **)&enumvar);
    ok(hr == E_NOINTERFACE, "expected E_NOINTERFACE, got %#lx\n", hr);

    hr = ITaskFolderCollection_get__NewEnum(folders, NULL);
    ok (hr == E_POINTER, "expected E_POINTER, got %#lx\n", hr);

    hr = ITaskFolderCollection_get__NewEnum(folders, &unknown);
    ok(hr == S_OK, "get__NewEnum error %#lx\n", hr);
    hr = IUnknown_QueryInterface(unknown, &IID_IEnumUnknown, (void **)&enumvar);
    ok(hr == E_NOINTERFACE, "expected E_NOINTERFACE, got %#lx\n", hr);
    hr = IUnknown_QueryInterface(unknown, &IID_IEnumVARIANT, (void **)&enumvar);
    ok(hr == S_OK, "QueryInterface error %#lx\n", hr);
    IEnumVARIANT_Release(enumvar);

    hr = IUnknown_QueryInterface(unknown, &IID_IUnknown, (void **)&enumvar);
    ok(hr == S_OK, "QueryInterface error %#lx\n", hr);
    IUnknown_Release(unknown);

    hr = IEnumVARIANT_Skip(enumvar, 0);
    ok(hr == S_OK, "expected S_OK, got %#lx\n", hr);
    hr = IEnumVARIANT_Skip(enumvar, 2);
    ok(hr == S_OK, "expected S_OK, got %#lx\n", hr);
    hr = IEnumVARIANT_Skip(enumvar, 1);
    ok(hr == S_FALSE, "expected S_FALSE, got %#lx\n", hr);

    hr = IEnumVARIANT_Reset(enumvar);
    ok(hr == S_OK, "expected S_OK, got %#lx\n", hr);

    count = -1;
    hr = IEnumVARIANT_Next(enumvar, 1, NULL, &count);
    ok(hr == E_POINTER, "expected E_POINTER, got %#lx\n", hr);

    memset(var, 0, sizeof(var));
    count = -1;
    hr = IEnumVARIANT_Next(enumvar, 1, var, &count);
    ok(hr == S_OK, "expected S_OK, got %#lx\n", hr);
    ok(count == 1, "expected 1, got %ld\n", count);
    hr = ITaskFolder_get_Path((ITaskFolder *)V_DISPATCH(&var[0]), &bstr);
    ok(hr == S_OK, "get_Path error %#lx\n", hr);
    is_first = !lstrcmpW(bstr, Wine_Folder1);
    if (is_first)
        ok(!lstrcmpW(bstr, Wine_Folder1), "expected \\Wine\\Folder1, got %s\n", wine_dbgstr_w(bstr));
    else
        ok(!lstrcmpW(bstr, Wine_Folder2), "expected \\Wine\\Folder2, got %s\n", wine_dbgstr_w(bstr));
    SysFreeString(bstr);
    hr = ITaskFolder_get_Name((ITaskFolder *)V_DISPATCH(&var[0]), &bstr);
    ok(hr == S_OK, "get_Name error %#lx\n", hr);
    if (is_first)
        ok(!lstrcmpW(bstr, L"Folder1"), "expected Folder1, got %s\n", wine_dbgstr_w(bstr));
    else
        ok(!lstrcmpW(bstr, L"Folder2"), "expected Folder2, got %s\n", wine_dbgstr_w(bstr));
    SysFreeString(bstr);
    IDispatch_Release(V_DISPATCH(&var[0]));

    memset(var, 0, sizeof(var));
    count = -1;
    hr = IEnumVARIANT_Next(enumvar, 1, var, &count);
    ok(hr == S_FALSE, "expected S_FALSE, got %#lx\n", hr);
    ok(count == 0, "expected 0, got %ld\n", count);

    count = -1;
    hr = IEnumVARIANT_Next(enumvar, 1, NULL, &count);
    ok(hr == S_FALSE, "expected S_FALSE, got %#lx\n", hr);
    ok(count == 0, "expected 0, got %ld\n", count);

    hr = IEnumVARIANT_Reset(enumvar);
    ok(hr == S_OK, "expected S_OK, got %#lx\n", hr);

    memset(var, 0, sizeof(var));
    count = -1;
    hr = IEnumVARIANT_Next(enumvar, 3, var, &count);
    ok(hr == S_FALSE, "expected S_FALSE, got %#lx\n", hr);
    ok(count == 2, "expected 2, got %ld\n", count);
    ok(V_VT(&var[0]) == VT_DISPATCH, "expected VT_DISPATCH, got %d\n", V_VT(&var[0]));
    ok(V_VT(&var[1]) == VT_DISPATCH, "expected VT_DISPATCH, got %d\n", V_VT(&var[1]));
    IEnumVARIANT_Release(enumvar);

    for (i = 0; i < count; i++)
    {
        hr = IDispatch_QueryInterface(V_DISPATCH(&var[i]), &IID_ITaskFolder, (void **)&subfolder);
        ok(hr == S_OK, "QueryInterface error %#lx\n", hr);

        hr = ITaskFolder_get_Path(subfolder, &bstr);
        ok(hr == S_OK, "get_Path error %#lx\n", hr);
        is_first = !lstrcmpW(bstr, Wine_Folder1);
        if (is_first)
            ok(!lstrcmpW(bstr, Wine_Folder1), "expected \\Wine\\Folder1, got %s\n", wine_dbgstr_w(bstr));
        else
            ok(!lstrcmpW(bstr, Wine_Folder2), "expected \\Wine\\Folder2, got %s\n", wine_dbgstr_w(bstr));
        SysFreeString(bstr);

        hr = ITaskFolder_get_Name(subfolder, &bstr);
        ok(hr == S_OK, "get_Name error %#lx\n", hr);
        if (is_first)
            ok(!lstrcmpW(bstr, L"Folder1"), "expected Folder1, got %s\n", wine_dbgstr_w(bstr));
        else
            ok(!lstrcmpW(bstr, L"Folder2"), "expected Folder2, got %s\n", wine_dbgstr_w(bstr));
        SysFreeString(bstr);

        ITaskFolder_Release(subfolder);
    }

    IDispatch_Release(V_DISPATCH(&var[0]));
    IDispatch_Release(V_DISPATCH(&var[1]));

    ITaskFolderCollection_Release(folders);

    hr = ITaskFolder_DeleteFolder(root, Wine_Folder1, 0);
    ok(hr == S_OK, "DeleteFolder error %#lx\n", hr);
    hr = ITaskFolder_DeleteFolder(root, Wine_Folder2, 0);
    ok(hr == S_OK, "DeleteFolder error %#lx\n", hr);
    hr = ITaskFolder_DeleteFolder(root, Wine_Folder3, 0);
    ok(hr == S_OK, "DeleteFolder error %#lx\n", hr);
    hr = ITaskFolder_DeleteFolder(root, Wine, 0);
    ok(hr == S_OK, "DeleteFolder error %#lx\n", hr);

    ITaskFolder_Release(root);
    ITaskService_Release(service);
}

static void test_GetTask(void)
{
    static WCHAR Wine[] = L"\\Wine";
    static WCHAR Wine_Task1[] = L"\\Wine\\Task1";
    static WCHAR Wine_Task2[] = L"\\Wine\\Task2";
    static WCHAR Task1[] = L"Task1";
    static WCHAR Task2[] = L"Task2";
    static WCHAR xml1[] =
        L"<?xml version=\"1.0\"?>\n"
        "<Task xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">\n"
        "  <RegistrationInfo>\n"
        "    <Description>\"Task1\"</Description>\n"
        "  </RegistrationInfo>\n"
        "  <Settings>\n"
        "    <Enabled>false</Enabled>\n"
        "    <Hidden>false</Hidden>\n"
        "  </Settings>\n"
        "  <Actions>\n"
        "    <Exec>\n"
        "      <Command>\"task1.exe\"</Command>\n"
        "    </Exec>\n"
        "  </Actions>\n"
        "</Task>\n";
    static WCHAR xml2[] =
        L"<?xml version=\"1.0\"?>\n"
        "<Task xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">\n"
        "  <RegistrationInfo>\n"
        "    <Description>\"Task2\"</Description>\n"
        "  </RegistrationInfo>\n"
        "  <Settings>\n"
        "    <Enabled>true</Enabled>\n"
        "    <Hidden>true</Hidden>\n"
        "  </Settings>\n"
        "  <Actions>\n"
        "    <Exec>\n"
        "      <Command>\"task2.exe\"</Command>\n"
        "    </Exec>\n"
        "  </Actions>\n"
        "</Task>\n";
    static const struct
    {
        DWORD flags, hr;
    } create_new_task[] =
    {
        { 0, S_OK },
        { TASK_CREATE, S_OK },
        { TASK_UPDATE, __HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) },
        { TASK_CREATE | TASK_UPDATE, S_OK }
    };
    static const struct
    {
        DWORD flags, hr;
    } open_existing_task[] =
    {
        { 0, __HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS) },
        { TASK_CREATE, __HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS) },
        { TASK_UPDATE, S_OK },
        { TASK_CREATE | TASK_UPDATE, S_OK }
    };
    HRESULT hr;
    BSTR bstr;
    TASK_STATE state;
    VARIANT_BOOL vbool;
    VARIANT v_null;
    ITaskService *service;
    ITaskFolder *root, *folder;
    IRegisteredTask *task1, *task2;
    DATE date;
    IID iid;
    int i;

    hr = CoCreateInstance(&CLSID_TaskScheduler, NULL, CLSCTX_INPROC_SERVER, &IID_ITaskService, (void **)&service);
    if (hr != S_OK)
    {
        win_skip("CoCreateInstance(CLSID_TaskScheduler) error %#lx\n", hr);
        return;
    }

    V_VT(&v_null) = VT_NULL;

    hr = ITaskService_Connect(service, v_null, v_null, v_null, v_null);
    ok(hr == S_OK, "Connect error %#lx\n", hr);

    hr = ITaskService_GetFolder(service, NULL, &root);
    ok(hr == S_OK, "GetFolder error %#lx\n", hr);

    /* Just in case something was left from previous runs */
    ITaskFolder_DeleteTask(root, Wine_Task1, 0);
    ITaskFolder_DeleteTask(root, Wine_Task2, 0);
    ITaskFolder_DeleteFolder(root, Wine, 0);

    hr = ITaskFolder_GetTask(root, Wine_Task1, &task1);
    ok(hr == HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND) || hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) /* win7 */,
       "expected ERROR_PATH_NOT_FOUND, got %#lx\n", hr);

    hr = ITaskFolder_RegisterTask(root, Wine, xml1, TASK_CREATE, v_null, v_null, TASK_LOGON_NONE, v_null, NULL);
    ok(hr == S_OK, "RegisterTask error %#lx\n", hr);

    /* Without elevated privileges this fails on Windows 7 */
    hr = ITaskFolder_DeleteTask(root, Wine, 0);
    ok(hr == S_OK, "DeleteTask error %#lx\n", hr);

    hr = ITaskFolder_CreateFolder(root, Wine, v_null, &folder);
    ok(hr == S_OK, "CreateFolder error %#lx\n", hr);

    hr = ITaskFolder_RegisterTask(root, Wine, xml1, TASK_CREATE, v_null, v_null, TASK_LOGON_NONE, v_null, NULL);
    todo_wine
    ok(hr == HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED) || broken(hr == HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS)) /* Vista */, "expected ERROR_ACCESS_DENIED, got %#lx\n", hr);

    /* Delete the folder and recreate it to prevent a crash on w1064v1507 */
    hr = ITaskFolder_DeleteFolder(root, Wine, 0);
    todo_wine
    ok(hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) || broken(hr == S_OK) /* w1064v1507 */,
       "expected ERROR_FILE_NOT_FOUND, got %#lx\n", hr);
    ITaskFolder_Release(folder);

    hr = ITaskFolder_CreateFolder(root, Wine, v_null, &folder);
    ok(hr == S_OK, "CreateFolder error %#lx\n", hr);

    hr = ITaskFolder_GetTask(root, Wine, &task1);
    ok(hr == HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND) || hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) /* win7 */,
       "expected ERROR_PATH_NOT_FOUND, got %#lx\n", hr);

    for (i = 0; i < ARRAY_SIZE(create_new_task); i++)
    {
        winetest_push_context("%d", i);
        hr = ITaskFolder_RegisterTask(root, Wine_Task1, xml1, create_new_task[i].flags, v_null, v_null, TASK_LOGON_NONE, v_null, &task1);
        ok(hr == create_new_task[i].hr, "expected %#lx, got %#lx\n", create_new_task[i].hr, hr);
        if (hr == S_OK)
        {
            hr = ITaskFolder_DeleteTask(root, Wine_Task1, 0);
            ok(hr == S_OK, "DeleteTask error %#lx\n", hr);
            IRegisteredTask_Release(task1);
        }
        winetest_pop_context();
    }

    hr = ITaskFolder_RegisterTask(root, Wine_Task1, NULL, TASK_CREATE, v_null, v_null, TASK_LOGON_NONE, v_null, NULL);
    ok(hr == HRESULT_FROM_WIN32(RPC_X_NULL_REF_POINTER), "expected RPC_X_NULL_REF_POINTER, got %#lx\n", hr);

    hr = ITaskFolder_RegisterTask(root, Wine, xml1, TASK_VALIDATE_ONLY, v_null, v_null, TASK_LOGON_NONE, v_null, NULL);
    ok(hr == S_OK, "RegisterTask error %#lx\n", hr);

    hr = ITaskFolder_RegisterTask(root, Wine_Task1, xml1, TASK_CREATE, v_null, v_null, TASK_LOGON_NONE, v_null, NULL);
    ok(hr == S_OK, "RegisterTask error %#lx\n", hr);

    hr = ITaskFolder_RegisterTask(root, Wine_Task1, xml1, TASK_CREATE, v_null, v_null, TASK_LOGON_NONE, v_null, &task1);
    ok(hr == HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS), "expected ERROR_ALREADY_EXISTS, got %#lx\n", hr);

    hr = ITaskFolder_RegisterTask(root, Wine_Task1, xml1, 0, v_null, v_null, TASK_LOGON_NONE, v_null, NULL);
    ok(hr == HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS), "expected ERROR_ALREADY_EXISTS, got %#lx\n", hr);

    hr = ITaskFolder_RegisterTask(root, Wine_Task1, xml1, TASK_CREATE_OR_UPDATE, v_null, v_null, TASK_LOGON_NONE, v_null, &task1);
    ok(hr == S_OK, "RegisterTask error %#lx\n", hr);

    for (i = 0; i < ARRAY_SIZE(open_existing_task); i++)
    {
        hr = ITaskFolder_RegisterTask(root, Wine_Task1, xml1, open_existing_task[i].flags, v_null, v_null, TASK_LOGON_NONE, v_null, &task2);
        ok(hr == open_existing_task[i].hr, "%d: expected %#lx, got %#lx\n", i, open_existing_task[i].hr, hr);
        if (hr == S_OK)
            IRegisteredTask_Release(task2);
    }

    hr = IRegisteredTask_get_Name(task1, NULL);
    ok(hr == E_POINTER, "expected E_POINTER, got %#lx\n", hr);

    hr = IRegisteredTask_get_Name(task1, &bstr);
    ok(hr == S_OK, "get_Name error %#lx\n", hr);
    ok(!lstrcmpW(bstr, Task1), "expected Task1, got %s\n", wine_dbgstr_w(bstr));
    SysFreeString(bstr);
    hr = IRegisteredTask_get_Path(task1, &bstr);
    ok(hr == S_OK, "get_Path error %#lx\n", hr);
    ok(!lstrcmpW(bstr, Wine_Task1), "expected \\Wine\\Task1, got %s\n", wine_dbgstr_w(bstr));
    SysFreeString(bstr);
    hr = IRegisteredTask_get_State(task1, &state);
    ok(hr == S_OK, "get_State error %#lx\n", hr);
    ok(state == TASK_STATE_DISABLED, "expected TASK_STATE_DISABLED, got %d\n", state);
    hr = IRegisteredTask_get_Enabled(task1, &vbool);
    ok(hr == S_OK, "get_Enabled error %#lx\n", hr);
    ok(vbool == VARIANT_FALSE, "expected VARIANT_FALSE, got %d\n", vbool);

    hr = IRegisteredTask_get_LastRunTime(task1, &date);
    ok(hr == SCHED_S_TASK_HAS_NOT_RUN, "got %#lx\n", hr);

    IRegisteredTask_Release(task1);

    hr = ITaskFolder_RegisterTask(folder, Task1, xml1, TASK_CREATE, v_null, v_null, TASK_LOGON_NONE, v_null, &task2);
    ok(hr == HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS), "expected ERROR_ALREADY_EXISTS, got %#lx\n", hr);

    hr = ITaskFolder_RegisterTask(folder, Task2, xml2, TASK_CREATE, v_null, v_null, TASK_LOGON_NONE, v_null, &task2);
    ok(hr == S_OK, "RegisterTask error %#lx\n", hr);

    hr = IRegisteredTask_get_Name(task2, &bstr);
    ok(hr == S_OK, "get_Name error %#lx\n", hr);
    ok(!lstrcmpW(bstr, Task2), "expected Task2, got %s\n", wine_dbgstr_w(bstr));
    SysFreeString(bstr);
    hr = IRegisteredTask_get_Path(task2, &bstr);
    ok(hr == S_OK, "get_Path error %#lx\n", hr);
    ok(!lstrcmpW(bstr, Wine_Task2), "expected \\Wine\\Task2, got %s\n", wine_dbgstr_w(bstr));
    SysFreeString(bstr);
    hr = IRegisteredTask_get_State(task2, &state);
    ok(hr == S_OK, "get_State error %#lx\n", hr);
    ok(state == TASK_STATE_READY, "expected TASK_STATE_READY, got %d\n", state);
    hr = IRegisteredTask_get_Enabled(task2, &vbool);
    ok(hr == S_OK, "get_Enabled error %#lx\n", hr);
    ok(vbool == VARIANT_TRUE, "expected VARIANT_TRUE, got %d\n", vbool);

    hr = IRegisteredTask_get_LastRunTime(task2, &date);
    ok(hr == SCHED_S_TASK_HAS_NOT_RUN, "got %#lx\n", hr);

    IRegisteredTask_Release(task2);

    hr = ITaskFolder_GetTask(root, NULL, &task1);
    ok(hr == E_INVALIDARG, "expected E_INVALIDARG, got %#lx\n", hr);

    hr = ITaskFolder_GetTask(root, Wine_Task1, NULL);
    ok(hr == E_POINTER, "expected E_POINTER, got %#lx\n", hr);

    hr = ITaskFolder_GetTask(root, Wine_Task1, &task1);
    ok(hr == S_OK, "GetTask error %#lx\n", hr);

    hr = IRegisteredTask_get_Name(task1, &bstr);
    ok(hr == S_OK, "get_Name error %#lx\n", hr);
    ok(!lstrcmpW(bstr, Task1), "expected Task1, got %s\n", wine_dbgstr_w(bstr));
    SysFreeString(bstr);
    hr = IRegisteredTask_get_Path(task1, &bstr);
    ok(hr == S_OK, "get_Path error %#lx\n", hr);
    ok(!lstrcmpW(bstr, Wine_Task1), "expected \\Wine\\Task1, got %s\n", wine_dbgstr_w(bstr));
    SysFreeString(bstr);
    hr = IRegisteredTask_get_State(task1, &state);
    ok(hr == S_OK, "get_State error %#lx\n", hr);
    ok(state == TASK_STATE_DISABLED, "expected TASK_STATE_DISABLED, got %d\n", state);
    hr = IRegisteredTask_get_Enabled(task1, &vbool);
    ok(hr == S_OK, "get_Enabled error %#lx\n", hr);
    ok(vbool == VARIANT_FALSE, "expected VARIANT_FALSE, got %d\n", vbool);

    hr = IRegisteredTask_get_LastRunTime(task1, &date);
    ok(hr == SCHED_S_TASK_HAS_NOT_RUN, "got %#lx\n", hr);

    hr = IRegisteredTask_put_Enabled(task1, VARIANT_TRUE);
    ok(hr == S_OK, "put_Enabled error %#lx\n", hr);
    hr = IRegisteredTask_get_State(task1, &state);
    ok(hr == S_OK, "get_State error %#lx\n", hr);
    todo_wine
    ok(state == TASK_STATE_READY, "expected TASK_STATE_READY, got %d\n", state);
    hr = IRegisteredTask_get_Enabled(task1, &vbool);
    ok(hr == S_OK, "get_Enabled error %#lx\n", hr);
    todo_wine
    ok(vbool == VARIANT_TRUE, "expected VARIANT_TRUE, got %d\n", vbool);

    hr = IRegisteredTask_get_LastRunTime(task1, &date);
    ok(hr == SCHED_S_TASK_HAS_NOT_RUN, "got %#lx\n", hr);

    IRegisteredTask_Release(task1);

    hr = ITaskFolder_GetTask(folder, Task2, &task2);
    ok(hr == S_OK, "GetTask error %#lx\n", hr);

    hr = IRegisteredTask_get_Name(task2, &bstr);
    ok(hr == S_OK, "get_Name error %#lx\n", hr);
    ok(!lstrcmpW(bstr, Task2), "expected Task2, got %s\n", wine_dbgstr_w(bstr));
    SysFreeString(bstr);
    hr = IRegisteredTask_get_Path(task2, &bstr);
    ok(hr == S_OK, "get_Path error %#lx\n", hr);
    ok(!lstrcmpW(bstr, Wine_Task2), "expected \\Wine\\Task2, got %s\n", wine_dbgstr_w(bstr));
    SysFreeString(bstr);
    hr = IRegisteredTask_get_State(task2, &state);
    ok(hr == S_OK, "get_State error %#lx\n", hr);
    ok(state == TASK_STATE_READY, "expected TASK_STATE_READY, got %d\n", state);
    hr = IRegisteredTask_get_Enabled(task2, &vbool);
    ok(hr == S_OK, "get_Enabled error %#lx\n", hr);
    ok(vbool == VARIANT_TRUE, "expected VARIANT_TRUE, got %d\n", vbool);

    hr = IRegisteredTask_get_LastRunTime(task2, &date);
    ok(hr == SCHED_S_TASK_HAS_NOT_RUN, "got %#lx\n", hr);

    hr = IRegisteredTask_get_State(task2, NULL);
    ok(hr == E_POINTER, "expected E_POINTER, got %#lx\n", hr);
    hr = IRegisteredTask_get_Enabled(task2, NULL);
    ok(hr == E_POINTER, "expected E_POINTER, got %#lx\n", hr);

    IRegisteredTask_Release(task2);

    hr = ITaskFolder_DeleteTask(folder, NULL, 0);
    todo_wine
    ok(hr == HRESULT_FROM_WIN32(ERROR_DIR_NOT_EMPTY), "expected ERROR_DIR_NOT_EMPTY, got %#lx\n", hr);

    hr = ITaskFolder_DeleteTask(root, Wine_Task1, 0);
    ok(hr == S_OK, "DeleteTask error %#lx\n", hr);
    hr = ITaskFolder_DeleteTask(folder, Task2, 0);
    ok(hr == S_OK, "DeleteTask error %#lx\n", hr);

    hr = ITaskFolder_DeleteTask(folder, Task2, 0);
    ok(hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) || hr == S_OK /* win7 */, "expected ERROR_FILE_NOT_FOUND, got %#lx\n", hr);

    hr = ITaskFolder_RegisterTask(root, NULL, xml2, TASK_CREATE, v_null, v_null, TASK_LOGON_NONE, v_null, &task1);
    if(hr == E_ACCESSDENIED)
    {
        skip("Access denied\n");
        goto no_access;
    }
    ok(hr == S_OK, "RegisterTask error %#lx\n", hr);

    hr = IRegisteredTask_get_Name(task1, &bstr);
    ok(hr == S_OK, "get_Name error %#lx\n", hr);
    hr = IIDFromString(bstr, &iid);
    ok(hr == S_OK, "IIDFromString error %#lx\n", hr);

    IRegisteredTask_Release(task1);

    hr = ITaskFolder_DeleteTask(root, bstr, 0);
    ok(hr == S_OK, "DeleteTask error %#lx\n", hr);
    SysFreeString(bstr);

    hr = ITaskFolder_RegisterTask(folder, NULL, xml2, TASK_CREATE, v_null, v_null, TASK_LOGON_NONE, v_null, &task1);
    ok(hr == E_INVALIDARG, "expected E_INVALIDARG, got %#lx\n", hr);

no_access:
    ITaskFolder_Release(folder);

    hr = ITaskFolder_DeleteFolder(root, Wine, 0);
    ok(hr == S_OK, "DeleteFolder error %#lx\n", hr);

    ITaskFolder_Release(root);
    ITaskService_Release(service);
}

struct settings
{
    WCHAR restart_interval[20];
    WCHAR execution_time_limit[20];
    WCHAR delete_expired_task_after[20];
    int restart_count;
    int priority;
    TASK_INSTANCES_POLICY policy;
    TASK_COMPATIBILITY compatibility;
    VARIANT_BOOL allow_on_demand_start;
    VARIANT_BOOL stop_if_going_on_batteries;
    VARIANT_BOOL disallow_start_if_on_batteries;
    VARIANT_BOOL allow_hard_terminate;
    VARIANT_BOOL start_when_available;
    VARIANT_BOOL run_only_if_network_available;
    VARIANT_BOOL enabled;
    VARIANT_BOOL hidden;
    VARIANT_BOOL run_only_if_idle;
    VARIANT_BOOL wake_to_run;
};

/* test the version 1 compatibility settings */
static void test_settings_v1(ITaskDefinition *taskdef, struct settings *test, struct settings *def)
{
    HRESULT hr;
    ITaskSettings *set;
    int vint;
    VARIANT_BOOL vbool;
    BSTR bstr;
    TASK_INSTANCES_POLICY policy;
    TASK_COMPATIBILITY compat;

    hr = ITaskDefinition_get_Settings(taskdef, &set);
    ok(hr == S_OK, "get_Settings error %#lx\n", hr);

    hr = ITaskSettings_get_AllowDemandStart(set, &vbool);
    ok(hr == S_OK, "expected S_OK, got %#lx\n", hr);
    ok(vbool == def->allow_on_demand_start, "expected %d, got %d\n", def->allow_on_demand_start, vbool);

    hr = ITaskSettings_get_RestartInterval(set, &bstr);
    ok(hr == S_OK, "expected S_OK, got %#lx\n", hr);
    if (!def->restart_interval[0])
        ok(bstr == NULL, "expected NULL, got %s\n", wine_dbgstr_w(bstr));
    else
    {
        ok(!lstrcmpW(bstr, def->restart_interval), "expected %s, got %s\n", wine_dbgstr_w(def->restart_interval), wine_dbgstr_w(bstr));
        SysFreeString(bstr);
    }

    hr = ITaskSettings_get_RestartCount(set, &vint);
    ok(hr == S_OK, "expected S_OK, got %#lx\n", hr);
    ok(vint == def->restart_count, "expected %d, got %d\n", def->restart_count, vint);

    hr = ITaskSettings_get_MultipleInstances(set, &policy);
    ok(hr == S_OK, "expected S_OK, got %#lx\n", hr);
    ok(policy == def->policy, "expected %d, got %d\n", def->policy, policy);

    hr = ITaskSettings_get_StopIfGoingOnBatteries(set, &vbool);
    ok(hr == S_OK, "expected S_OK, got %#lx\n", hr);
    ok(vbool == test->stop_if_going_on_batteries, "expected %d, got %d\n", test->stop_if_going_on_batteries, vbool);

    hr = ITaskSettings_get_DisallowStartIfOnBatteries(set, &vbool);
    ok(hr == S_OK, "expected S_OK, got %#lx\n", hr);
    ok(vbool == test->disallow_start_if_on_batteries, "expected %d, got %d\n", test->disallow_start_if_on_batteries, vbool);

    hr = ITaskSettings_get_AllowHardTerminate(set, &vbool);
    ok(hr == S_OK, "expected S_OK, got %#lx\n", hr);
    ok(vbool == def->allow_hard_terminate, "expected %d, got %d\n", def->allow_hard_terminate, vbool);

    hr = ITaskSettings_get_StartWhenAvailable(set, &vbool);
    ok(hr == S_OK, "expected S_OK, got %#lx\n", hr);
    ok(vbool == def->start_when_available, "expected %d, got %d\n", def->start_when_available, vbool);

    hr = ITaskSettings_get_RunOnlyIfNetworkAvailable(set, &vbool);
    ok(hr == S_OK, "expected S_OK, got %#lx\n", hr);
    ok(vbool == def->run_only_if_network_available, "expected %d, got %d\n", def->run_only_if_network_available, vbool);

    hr = ITaskSettings_get_ExecutionTimeLimit(set, &bstr);
    ok(hr == S_OK, "expected S_OK, got %#lx\n", hr);
    if (!test->execution_time_limit[0])
        ok(bstr == NULL, "expected NULL, got %s\n", wine_dbgstr_w(bstr));
    else
    {
        ok(!lstrcmpW(bstr, test->execution_time_limit), "expected %s, got %s\n", wine_dbgstr_w(test->execution_time_limit), wine_dbgstr_w(bstr));
        SysFreeString(bstr);
    }

    hr = ITaskSettings_get_Enabled(set, &vbool);
    ok(hr == S_OK, "expected S_OK, got %#lx\n", hr);
    ok(vbool == test->enabled, "expected %d, got %d\n", test->enabled, vbool);

    hr = ITaskSettings_get_DeleteExpiredTaskAfter(set, &bstr);
    ok(hr == S_OK, "expected S_OK, got %#lx\n", hr);
    if (!test->delete_expired_task_after[0])
        ok(bstr == NULL, "expected NULL, got %s\n", wine_dbgstr_w(bstr));
    else
    {
        ok(!lstrcmpW(bstr, test->delete_expired_task_after), "expected %s, got %s\n", wine_dbgstr_w(test->delete_expired_task_after), wine_dbgstr_w(bstr));
        SysFreeString(bstr);
    }

    hr = ITaskSettings_get_Priority(set, &vint);
    ok(hr == S_OK, "expected S_OK, got %#lx\n", hr);
    ok(vint == test->priority, "expected %d, got %d\n", test->priority, vint);

    hr = ITaskSettings_get_Compatibility(set, &compat);
    ok(hr == S_OK, "expected S_OK, got %#lx\n", hr);
    ok(compat == test->compatibility, "expected %d, got %d\n", test->compatibility, compat);

    hr = ITaskSettings_get_Hidden(set, &vbool);
    ok(hr == S_OK, "expected S_OK, got %#lx\n", hr);
    ok(vbool == test->hidden, "expected %d, got %d\n", test->hidden, vbool);

    hr = ITaskSettings_get_RunOnlyIfIdle(set, &vbool);
    ok(hr == S_OK, "expected S_OK, got %#lx\n", hr);
    ok(vbool == test->run_only_if_idle, "expected %d, got %d\n", test->run_only_if_idle, vbool);

    hr = ITaskSettings_get_WakeToRun(set, &vbool);
    ok(hr == S_OK, "expected S_OK, got %#lx\n", hr);
    ok(vbool == test->wake_to_run, "expected %d, got %d\n", test->wake_to_run, vbool);

    /* FIXME: test IIdleSettings and INetworkSettings */

    ITaskSettings_Release(set);
}

static void change_settings(ITaskDefinition *taskdef, struct settings *test)
{
    HRESULT hr;
    ITaskSettings *set;
    ITriggerCollection *triggers;
    IPrincipal *principal;
    IActionCollection *actions;

    hr = ITaskDefinition_get_Settings(taskdef, &set);
    ok(hr == S_OK, "get_Settings error %#lx\n", hr);

    if (!test->restart_interval[0])
        hr = ITaskSettings_put_RestartInterval(set, NULL);
    else
        hr = ITaskSettings_put_RestartInterval(set, test->restart_interval);
    ok(hr == S_OK, "expected S_OK, got %#lx\n", hr);

    hr = ITaskSettings_put_RestartCount(set, test->restart_count);
    ok(hr == S_OK, "expected S_OK, got %#lx\n", hr);

    hr = ITaskSettings_put_MultipleInstances(set, test->policy);
    ok(hr == S_OK, "expected S_OK, got %#lx\n", hr);

    hr = ITaskSettings_put_StopIfGoingOnBatteries(set, test->stop_if_going_on_batteries);
    ok(hr == S_OK, "expected S_OK, got %#lx\n", hr);

    hr = ITaskSettings_put_DisallowStartIfOnBatteries(set, test->disallow_start_if_on_batteries);
    ok(hr == S_OK, "expected S_OK, got %#lx\n", hr);

    hr = ITaskSettings_put_AllowHardTerminate(set, test->allow_hard_terminate);
    ok(hr == S_OK, "expected S_OK, got %#lx\n", hr);

    hr = ITaskSettings_put_StartWhenAvailable(set, test->start_when_available);
    ok(hr == S_OK, "expected S_OK, got %#lx\n", hr);

    hr = ITaskSettings_put_RunOnlyIfNetworkAvailable(set, test->run_only_if_network_available);
    ok(hr == S_OK, "expected S_OK, got %#lx\n", hr);

    if (!test->execution_time_limit[0])
        hr = ITaskSettings_put_ExecutionTimeLimit(set, NULL);
    else
        hr = ITaskSettings_put_ExecutionTimeLimit(set, test->execution_time_limit);
    ok(hr == S_OK, "expected S_OK, got %#lx\n", hr);

    hr = ITaskSettings_put_Enabled(set, test->enabled);
    ok(hr == S_OK, "expected S_OK, got %#lx\n", hr);

    if (!test->delete_expired_task_after[0])
        hr = ITaskSettings_put_DeleteExpiredTaskAfter(set, NULL);
    else
        hr = ITaskSettings_put_DeleteExpiredTaskAfter(set, test->delete_expired_task_after);
    ok(hr == S_OK, "expected S_OK, got %#lx\n", hr);

    hr = ITaskSettings_put_Priority(set, test->priority);
    ok(hr == S_OK, "expected S_OK, got %#lx\n", hr);

    hr = ITaskSettings_put_Compatibility(set, test->compatibility);
    ok(hr == S_OK, "expected S_OK, got %#lx\n", hr);

    hr = ITaskSettings_put_Hidden(set, test->hidden);
    ok(hr == S_OK, "expected S_OK, got %#lx\n", hr);

    hr = ITaskSettings_put_RunOnlyIfIdle(set, test->run_only_if_idle);
    ok(hr == S_OK, "expected S_OK, got %#lx\n", hr);

    hr = ITaskSettings_put_WakeToRun(set, test->wake_to_run);
    ok(hr == S_OK, "expected S_OK, got %#lx\n", hr);

    hr = ITaskSettings_put_AllowDemandStart(set, test->allow_on_demand_start);
    ok(hr == S_OK, "expected S_OK, got %#lx\n", hr);

    triggers = NULL;
    hr = ITaskDefinition_get_Triggers(taskdef, &triggers);
    ok(hr == S_OK, "expected S_OK, got %#lx\n", hr);
    ok(triggers != NULL, "triggers not set\n");

    hr = ITaskDefinition_put_Triggers(taskdef, triggers);
    ok(hr == S_OK, "expected S_OK, got %#lx\n", hr);
    if (triggers) ITriggerCollection_Release(triggers);

    principal = NULL;
    hr = ITaskDefinition_get_Principal(taskdef, &principal);
    ok(hr == S_OK, "expected S_OK, got %#lx\n", hr);
    ok(principal != NULL, "principal not set\n");

    hr = ITaskDefinition_put_Principal(taskdef, principal);
    ok(hr == S_OK, "expected S_OK, got %#lx\n", hr);
    if (principal) IPrincipal_Release(principal);

    actions = NULL;
    hr = ITaskDefinition_get_Actions(taskdef, &actions);
    ok(hr == S_OK, "expected S_OK, got %#lx\n", hr);
    ok(actions != NULL, "actions not set\n");

    hr = ITaskDefinition_put_Actions(taskdef, actions);
    ok(hr == S_OK, "expected S_OK, got %#lx\n", hr);
    if (actions) IActionCollection_Release(actions);

    /* FIXME: set IIdleSettings and INetworkSettings */

    ITaskSettings_Release(set);
}

static void test_daily_trigger(ITrigger *trigger)
{
    static const struct
    {
        const WCHAR *str;
        const WCHAR *end;
        HRESULT      hr;
    }
    start_test[] =
    {
        {L"2004-01-01T00:00:00", L"2004-01-02T00:00:00", S_OK},
        {L"2004-01-01T00:00:00Z", L"2004-01-02T00:00:00Z", S_OK},
        {L"2004-01-01T00:00:00+01:00", L"2004-01-02T00:00:00+01:00", S_OK},
        {L"2004.01.01T00.00.00", L"2004.01.02T00.00.00", S_OK},
        {L"9999-99-99T99:99:99", L"9999-99-99T99:99:99", S_OK},
        {L"invalid", L"invalid", S_OK},
    };
    IDailyTrigger *daily_trigger;
    BSTR start_boundary, end_boundary;
    VARIANT_BOOL enabled;
    short interval;
    HRESULT hr;
    ULONG i;

    hr = ITrigger_QueryInterface(trigger, &IID_IDailyTrigger, (void**)&daily_trigger);
    ok(hr == S_OK, "Could not get IDailyTrigger iface: %08lx\n", hr);

    interval = -1;
    hr = IDailyTrigger_get_DaysInterval(daily_trigger, &interval);
    ok(hr == S_OK, "get_DaysInterval failed: %08lx\n", hr);
    ok(interval == 1, "interval = %d\n", interval);

    hr = IDailyTrigger_put_DaysInterval(daily_trigger, -2);
    ok(hr == E_INVALIDARG, "put_DaysInterval failed: %08lx\n", hr);
    hr = IDailyTrigger_put_DaysInterval(daily_trigger, 0);
    ok(hr == E_INVALIDARG, "put_DaysInterval failed: %08lx\n", hr);

    interval = -1;
    hr = IDailyTrigger_get_DaysInterval(daily_trigger, &interval);
    ok(hr == S_OK, "get_DaysInterval failed: %08lx\n", hr);
    ok(interval == 1, "interval = %d\n", interval);

    hr = IDailyTrigger_put_DaysInterval(daily_trigger, 2);
    ok(hr == S_OK, "put_DaysInterval failed: %08lx\n", hr);

    interval = -1;
    hr = IDailyTrigger_get_DaysInterval(daily_trigger, &interval);
    ok(hr == S_OK, "get_DaysInterval failed: %08lx\n", hr);
    ok(interval == 2, "interval = %d\n", interval);

    hr = IDailyTrigger_get_StartBoundary(daily_trigger, NULL);
    ok(hr == E_POINTER, "get_StartBoundary failed: %08lx\n", hr);

    hr = IDailyTrigger_get_EndBoundary(daily_trigger, NULL);
    ok(hr == E_POINTER, "get_EndBoundary failed: %08lx\n", hr);

    start_boundary = (BSTR)0xdeadbeef;
    hr = IDailyTrigger_get_StartBoundary(daily_trigger, &start_boundary);
    ok(hr == S_OK, "get_StartBoundary failed: %08lx\n", hr);
    ok(start_boundary == NULL, "start_boundary not set\n");

    end_boundary = (BSTR)0xdeadbeef;
    hr = IDailyTrigger_get_EndBoundary(daily_trigger, &end_boundary);
    ok(hr == S_OK, "get_EndBoundary failed: %08lx\n", hr);
    ok(end_boundary == NULL, "end_boundary not set\n");

    for (i = 0; i < ARRAY_SIZE(start_test); i++)
    {
        winetest_push_context("%lu", i);
        start_boundary = SysAllocString(start_test[i].str);
        hr = IDailyTrigger_put_StartBoundary(daily_trigger, start_boundary);
        ok(hr == start_test[i].hr, "got %08lx expected %08lx\n", hr, start_test[i].hr);
        SysFreeString(start_boundary);
        if (hr == S_OK)
        {
            start_boundary = NULL;
            hr = IDailyTrigger_get_StartBoundary(daily_trigger, &start_boundary);
            ok(hr == S_OK, "got %08lx\n", hr);
            ok(start_boundary != NULL, "start_boundary not set\n");
            ok(!lstrcmpW(start_boundary, start_test[i].str), "got %s\n", wine_dbgstr_w(start_boundary));
            SysFreeString(start_boundary);
        }

        end_boundary = SysAllocString(start_test[i].end);
        hr = IDailyTrigger_put_EndBoundary(daily_trigger, end_boundary);
        ok(hr == start_test[i].hr, "got %08lx expected %08lx\n", hr, start_test[i].hr);
        SysFreeString(end_boundary);
        if (hr == S_OK)
        {
            end_boundary = NULL;
            hr = IDailyTrigger_get_EndBoundary(daily_trigger, &end_boundary);
            ok(hr == S_OK, "got %08lx\n", hr);
            ok(end_boundary != NULL, "end_boundary not set\n");
            ok(!lstrcmpW(end_boundary, start_test[i].end), "got %s\n", wine_dbgstr_w(end_boundary));
            SysFreeString(end_boundary);
        }
        winetest_pop_context();
    }

    hr = IDailyTrigger_put_StartBoundary(daily_trigger, NULL);
    ok(hr == S_OK, "put_StartBoundary failed: %08lx\n", hr);

    hr = IDailyTrigger_put_EndBoundary(daily_trigger, NULL);
    ok(hr == S_OK, "put_EndBoundary failed: %08lx\n", hr);

    hr = IDailyTrigger_get_Enabled(daily_trigger, NULL);
    ok(hr == E_POINTER, "get_Enabled failed: %08lx\n", hr);

    enabled = VARIANT_FALSE;
    hr = IDailyTrigger_get_Enabled(daily_trigger, &enabled);
    ok(hr == S_OK, "get_Enabled failed: %08lx\n", hr);
    ok(enabled == VARIANT_TRUE, "got %d\n", enabled);

    hr = IDailyTrigger_put_Enabled(daily_trigger, VARIANT_FALSE);
    ok(hr == S_OK, "put_Enabled failed: %08lx\n", hr);

    enabled = VARIANT_TRUE;
    hr = IDailyTrigger_get_Enabled(daily_trigger, &enabled);
    ok(hr == S_OK, "get_Enabled failed: %08lx\n", hr);
    ok(enabled == VARIANT_FALSE, "got %d\n", enabled);

    IDailyTrigger_Release(daily_trigger);
}

static void test_registration_trigger(ITrigger *trigger)
{
    IRegistrationTrigger *reg_trigger;
    VARIANT_BOOL enabled;
    HRESULT hr;

    hr = ITrigger_QueryInterface(trigger, &IID_IRegistrationTrigger, (void**)&reg_trigger);
    ok(hr == S_OK, "Could not get IRegistrationTrigger iface: %08lx\n", hr);

    enabled = VARIANT_FALSE;
    hr = IRegistrationTrigger_get_Enabled(reg_trigger, &enabled);
    ok(hr == S_OK, "get_Enabled failed: %08lx\n", hr);
    ok(enabled == VARIANT_TRUE, "got %d\n", enabled);

    hr = IRegistrationTrigger_put_Enabled(reg_trigger, VARIANT_FALSE);
    ok(hr == S_OK, "put_Enabled failed: %08lx\n", hr);

    enabled = VARIANT_TRUE;
    hr = IRegistrationTrigger_get_Enabled(reg_trigger, &enabled);
    ok(hr == S_OK, "get_Enabled failed: %08lx\n", hr);
    ok(enabled == VARIANT_FALSE, "got %d\n", enabled);

    IRegistrationTrigger_Release(reg_trigger);
}

static void test_logon_trigger(ITrigger *trigger)
{
    ILogonTrigger *log_trigger;
    HRESULT hr;
    TASK_TRIGGER_TYPE2 type;
    BSTR id, exc_time_limit, start_boundary, end_boundary, delay, user_id;
    VARIANT_BOOL enabled;
    static WCHAR id_str[] = L"Trigger_id_test";
    static WCHAR exc_time_limit_str[] = L"Time_limit_test";
    static WCHAR start_boundary_str[] = L"2023-01-01T00:00:00";
    static WCHAR end_boundary_str[] = L"2026-01-01T01:00:00";
    static WCHAR delay_str[] = L"10H";
    static WCHAR user_id_str[] = L"User_id_test";

    hr = ITrigger_QueryInterface(trigger, &IID_ILogonTrigger, (void**)&log_trigger);
    ok(hr == S_OK, "Could not get IRegistrationTrigger iface: %08lx\n", hr);

    hr = ILogonTrigger_get_Type(log_trigger, &type);
    ok(hr == S_OK, "get_Type failed: %08lx\n", hr);
    ok(type == TASK_TRIGGER_LOGON, "got %u\n", type);

    hr = ILogonTrigger_get_Id(log_trigger, &id);
    ok(hr == S_OK, "get_Id failed: %08lx\n", hr);
    ok(id == NULL, "test ok!\n");

    hr = ILogonTrigger_put_Id(log_trigger, id_str);
    ok(hr == S_OK, "put_Id failed: %08lx\n", hr);
    hr = ILogonTrigger_get_Id(log_trigger, &id);
    ok(hr == S_OK, "get_Id failed: %08lx\n", hr);
    ok(!lstrcmpW(id, id_str), "got %s\n", wine_dbgstr_w(id));

    hr = ILogonTrigger_get_ExecutionTimeLimit(log_trigger, &exc_time_limit);
    ok(hr == S_OK, "get_ExecutionTimeLimit failed: %08lx\n", hr);
    ok(exc_time_limit == NULL, "test ok!\n");

    hr = ILogonTrigger_put_ExecutionTimeLimit(log_trigger, exc_time_limit_str);
    ok(hr == S_OK, "put_ExecutionTimeLimit failed: %08lx\n", hr);
    hr = ILogonTrigger_get_ExecutionTimeLimit(log_trigger, &exc_time_limit);
    ok(hr == S_OK, "get_ExecutionTimeLimit failed: %08lx\n", hr);
    ok(!lstrcmpW(exc_time_limit, exc_time_limit_str), "got %s\n", wine_dbgstr_w(exc_time_limit));

    hr = ILogonTrigger_get_StartBoundary(log_trigger, &start_boundary);
    ok(hr == S_OK, "get_StartBoundary failed: %08lx\n", hr);
    ok(start_boundary == NULL, "test ok!\n");

    hr = ILogonTrigger_put_StartBoundary(log_trigger, start_boundary_str);
    ok(hr == S_OK, "put_StartBoundary failed: %08lx\n", hr);
    hr = ILogonTrigger_get_StartBoundary(log_trigger, &start_boundary);
    ok(hr == S_OK, "get_StartBoundary failed: %08lx\n", hr);
    ok(!lstrcmpW(start_boundary, start_boundary_str), "got %s\n", wine_dbgstr_w(start_boundary));

    hr = ILogonTrigger_get_EndBoundary(log_trigger, &end_boundary);
    ok(hr == S_OK, "get_EndBoundary failed: %08lx\n", hr);
    ok(end_boundary == NULL, "test ok!\n");

    hr = ILogonTrigger_put_EndBoundary(log_trigger, end_boundary_str);
    ok(hr == S_OK, "put_EndBoundary failed: %08lx\n", hr);
    hr = ILogonTrigger_get_EndBoundary(log_trigger, &end_boundary);
    ok(hr == S_OK, "get_EndBoundary failed: %08lx\n", hr);
    ok(!lstrcmpW(end_boundary, end_boundary_str), "got %s\n", wine_dbgstr_w(end_boundary));

    enabled = VARIANT_FALSE;
    hr = ILogonTrigger_get_Enabled(log_trigger, &enabled);
    ok(hr == S_OK, "get_Enabled failed: %08lx\n", hr);
    ok(enabled == VARIANT_TRUE, "got %d\n", enabled);

    hr = ILogonTrigger_put_Enabled(log_trigger, VARIANT_FALSE);
    ok(hr == S_OK, "put_Enabled failed: %08lx\n", hr);

    enabled = VARIANT_TRUE;
    hr = ILogonTrigger_get_Enabled(log_trigger, &enabled);
    ok(hr == S_OK, "get_Enabled failed: %08lx\n", hr);
    ok(enabled == VARIANT_FALSE, "got %d\n", enabled);

    hr = ILogonTrigger_get_Delay(log_trigger, &delay);
    ok(hr == S_OK, "get_Delay failed: %08lx\n", hr);
    ok(delay == NULL, "test ok!\n");

    hr = ILogonTrigger_put_Delay(log_trigger, delay_str);
    ok(hr == S_OK, "put_Delay failed: %08lx\n", hr);
    hr = ILogonTrigger_get_Delay(log_trigger, &delay);
    ok(hr == S_OK, "get_EndBoundary failed: %08lx\n", hr);
    ok(!lstrcmpW(delay, delay_str), "got %s\n", wine_dbgstr_w(delay));

    hr = ILogonTrigger_get_UserId(log_trigger, &user_id);
    ok(hr == S_OK, "get_UserId failed: %08lx\n", hr);
    ok(user_id == NULL, "test ok!\n");

    hr = ILogonTrigger_put_UserId(log_trigger, user_id_str);
    ok(hr == S_OK, "put_UserId failed: %08lx\n", hr);
    hr = ILogonTrigger_get_UserId(log_trigger, &user_id);
    ok(hr == S_OK, "get_UserId failed: %08lx\n", hr);
    ok(!lstrcmpW(user_id, user_id_str), "got %s\n", wine_dbgstr_w(user_id));

    ILogonTrigger_Release(log_trigger);
}

static void create_action(ITaskDefinition *taskdef)
{
    static WCHAR task1_exe[] = L"task1.exe";
    static WCHAR workdir[] = L"workdir";
    static WCHAR args[] = L"arguments";
    static WCHAR comment[] = L"comment";
    HRESULT hr;
    IActionCollection *actions;
    IAction *action;
    IExecAction *exec_action;
    TASK_ACTION_TYPE type;
    BSTR path, str;

    hr = ITaskDefinition_get_Actions(taskdef, NULL);
    ok(hr == E_POINTER, "got %#lx\n", hr);

    hr = ITaskDefinition_get_Actions(taskdef, &actions);
    ok(hr == S_OK, "get_Actions error %#lx\n", hr);

    hr = IActionCollection_Create(actions, TASK_ACTION_EXEC, &action);
    ok(hr == S_OK, "Create action error %#lx\n", hr);

    hr = IAction_QueryInterface(action, &IID_IExecAction, (void **)&exec_action);
    ok(hr == S_OK, "QueryInterface error %#lx\n", hr);

    type = 0xdeadbeef;
    hr = IExecAction_get_Type(exec_action, &type);
    ok(hr == S_OK, "get_Type error %#lx\n", hr);
    ok(type == TASK_ACTION_EXEC, "got %u\n", type );

    hr = IExecAction_get_Path(exec_action, NULL);
    ok(hr == E_POINTER, "got %#lx\n", hr);

    path = (BSTR)0xdeadbeef;
    hr = IExecAction_get_Path(exec_action, &path);
    ok(hr == S_OK, "get_Path error %#lx\n", hr);
    ok(path == NULL, "path not set\n");

    hr = IExecAction_put_Path(exec_action, NULL);
    ok(hr == S_OK, "put_Path error %#lx\n", hr);

    hr = IExecAction_put_Path(exec_action, task1_exe);
    ok(hr == S_OK, "put_Path error %#lx\n", hr);

    path = NULL;
    hr = IExecAction_get_Path(exec_action, &path);
    ok(hr == S_OK, "get_Path error %#lx\n", hr);
    ok(path != NULL, "path not set\n");
    ok(!lstrcmpW(path, task1_exe), "got %s\n", wine_dbgstr_w(path));
    SysFreeString(path);

    hr = IExecAction_get_WorkingDirectory(exec_action, NULL);
    ok(hr == E_POINTER, "got %#lx\n", hr);

    path = (BSTR)0xdeadbeef;
    hr = IExecAction_get_WorkingDirectory(exec_action, &path);
    ok(hr == S_OK, "get_WorkingDirectory error %#lx\n", hr);
    ok(path == NULL, "workdir not set\n");

    hr = IExecAction_put_WorkingDirectory(exec_action, NULL);
    ok(hr == S_OK, "put_WorkingDirectory error %#lx\n", hr);

    hr = IExecAction_put_WorkingDirectory(exec_action, workdir);
    ok(hr == S_OK, "put_WorkingDirectory error %#lx\n", hr);

    path = NULL;
    hr = IExecAction_get_WorkingDirectory(exec_action, &path);
    ok(hr == S_OK, "get_WorkingDirectory error %#lx\n", hr);
    ok(path != NULL, "workdir not set\n");
    ok(!lstrcmpW(path, workdir), "got %s\n", wine_dbgstr_w(path));
    SysFreeString(path);

    hr = IExecAction_get_Arguments(exec_action, NULL);
    ok(hr == E_POINTER, "got %#lx\n", hr);

    path = (BSTR)0xdeadbeef;
    hr = IExecAction_get_Arguments(exec_action, &path);
    ok(hr == S_OK, "get_Arguments error %#lx\n", hr);
    ok(path == NULL, "args not set\n");

    hr = IExecAction_put_Arguments(exec_action, NULL);
    ok(hr == S_OK, "put_Arguments error %#lx\n", hr);

    hr = IExecAction_put_Arguments(exec_action, args);
    ok(hr == S_OK, "put_Arguments error %#lx\n", hr);

    path = NULL;
    hr = IExecAction_get_Arguments(exec_action, &path);
    ok(hr == S_OK, "get_Arguments error %#lx\n", hr);
    ok(path != NULL, "args not set\n");
    ok(!lstrcmpW(path, args), "got %s\n", wine_dbgstr_w(path));
    SysFreeString(path);


    str = (BSTR)0xdeadbeef;
    hr = IExecAction_get_Id(exec_action, &str);
    ok(hr == S_OK, "get_Id error %#lx\n", hr);
    ok(str == NULL, "id should be NULL\n");

    hr = IExecAction_put_Id(exec_action, NULL);
    ok(hr == S_OK, "put_Id error %#lx\n", hr);

    hr = IExecAction_put_Id(exec_action, comment);
    ok(hr == S_OK, "put_Id error %#lx\n", hr);

    str = NULL;
    hr = IExecAction_get_Id(exec_action, &str);
    ok(hr == S_OK, "get_Id error %#lx\n", hr);
    ok(str != NULL, "should not be NULL\n");
    ok(!lstrcmpW(str, comment), "got %s\n", wine_dbgstr_w(str));
    SysFreeString(str);

    IExecAction_Release(exec_action);
    IAction_Release(action);
    IActionCollection_Release(actions);
}

static void test_TaskDefinition(void)
{
    static WCHAR xml0[] = L"";
    static WCHAR xml1[] =
        L"<Task xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">\n"
        "  <RegistrationInfo>\n"
        "    <Description>\"Task1\"</Description>\n"
        "    <Author>author</Author>\n"
        "    <Version>1.0</Version>\n"
        "    <Date>2018-04-02T11:22:33</Date>\n"
        "    <Documentation>doc</Documentation>\n"
        "    <URI>uri</URI>\n"
        "    <Source>source</Source>\n"
        "  </RegistrationInfo>\n"
        "  <Settings>\n"
        "    <Enabled>false</Enabled>\n"
        "    <Hidden>false</Hidden>\n"
        "  </Settings>\n"
        "  <Actions>\n"
        "    <Exec>\n"
        "      <Command>\"task1.exe\"</Command>\n"
        "    </Exec>\n"
        "  </Actions>\n"
        "  <Data>MyTestData</Data>\n"
        "</Task>\n";
    static WCHAR xml2[] =
        L"<Task>\n"
        "  <RegistrationInfo>\n"
        "    <Description>\"Task1\"</Description>\n"
        "  </RegistrationInfo>\n"
        "  <Settings>\n"
        "    <Enabled>false</Enabled>\n"
        "    <Hidden>false</Hidden>\n"
        "  </Settings>\n"
        "  <Actions>\n"
        "    <Exec>\n"
        "      <Command>\"task1.exe\"</Command>\n"
        "    </Exec>\n"
        "  </Actions>\n"
        "</Task>\n";
    static WCHAR xml3[] =
        L"<TASK>\n"
        "  <RegistrationInfo>\n"
        "    <Description>\"Task1\"</Description>\n"
        "  </RegistrationInfo>\n"
        "  <Settings>\n"
        "    <Enabled>false</Enabled>\n"
        "    <Hidden>false</Hidden>\n"
        "  </Settings>\n"
        "  <Actions>\n"
        "    <Exec>\n"
        "      <Command>\"task1.exe\"</Command>\n"
        "    </Exec>\n"
        "  </Actions>\n"
        "</TASK>\n";
    static WCHAR xml4[] =
        L"<Task xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">\n"
        "  <RegistrationInfo/>\n"
        "  <Settings/>\n"
        "  <Actions>\n"
        "    <Exec>\n"
        "      <Command>\"task1.exe\"</Command>\n"
        "    </Exec>\n"
        "  </Actions>\n"
        "</Task>\n";
    static WCHAR xml5[] =
        L"<Task xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">\n"
        "  <RegistrationInfo/>\n"
        "  <Settings/>\n"
        "  <Actions/>\n"
        "</Task>\n";
    static WCHAR xml6[] =
        L"<Task xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">\n"
        "  <RegistrationInfo/>\n"
        "  <Actions>\n"
        "    <Exec>\n"
        "      <Command>\"task1.exe\"</Command>\n"
        "    </Exec>\n"
        "  </Actions>\n"
        "  <Settings>\n"
        "</Task>\n";
    static WCHAR xml7[] =
        L"<Task xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">\n"
        "  <RegistrationInfo/>\n"
        "  <Settings>\n"
        "    <Enabled>FALSE</Enabled>\n"
        "  </Settings>\n"
        "  <Actions>\n"
        "    <Exec>\n"
        "      <Command>\"task1.exe\"</Command>\n"
        "    </Exec>\n"
        "  </Actions>\n"
        "</Task>\n";
    static struct settings def_settings = { L"", L"PT72H", L"",
        0, 7, TASK_INSTANCES_IGNORE_NEW, TASK_COMPATIBILITY_V2, VARIANT_TRUE, VARIANT_TRUE,
        VARIANT_TRUE, VARIANT_TRUE, VARIANT_FALSE, VARIANT_FALSE, VARIANT_TRUE, VARIANT_FALSE,
        VARIANT_FALSE, VARIANT_FALSE };
    static struct settings new_settings = { L"P1Y", L"PT10M", L"",
        100, 1, TASK_INSTANCES_STOP_EXISTING, TASK_COMPATIBILITY_V1, VARIANT_FALSE, VARIANT_FALSE,
        VARIANT_FALSE, VARIANT_FALSE, VARIANT_TRUE, VARIANT_TRUE, VARIANT_FALSE, VARIANT_TRUE,
        VARIANT_TRUE, VARIANT_TRUE };
    ITriggerCollection *trigger_col, *trigger_col2;
    HRESULT hr;
    ITaskService *service;
    ITaskDefinition *taskdef;
    IRegistrationInfo *reginfo;
    ITrigger *trigger;
    BSTR xml, bstr;
    VARIANT var;

    hr = CoCreateInstance(&CLSID_TaskScheduler, NULL, CLSCTX_INPROC_SERVER, &IID_ITaskService, (void **)&service);
    if (hr != S_OK)
    {
        win_skip("CoCreateInstance(CLSID_TaskScheduler) error %#lx\n", hr);
        return;
    }

    hr = ITaskService_NewTask(service, 0, &taskdef);
    ok(hr == S_OK, "NewTask error %#lx\n", hr);

    test_settings_v1(taskdef, &def_settings, &def_settings);
    change_settings(taskdef, &new_settings);

    /* Action is mandatory for v1 compatibility */
    create_action(taskdef);

    hr = ITaskDefinition_get_XmlText(taskdef, &xml);
    ok(hr == S_OK, "get_XmlText error %#lx\n", hr);

    ITaskDefinition_Release(taskdef);

    hr = ITaskService_NewTask(service, 0, &taskdef);
    ok(hr == S_OK, "NewTask error %#lx\n", hr);

    hr = ITaskDefinition_put_XmlText(taskdef, xml);
    ok(hr == S_OK, "put_XmlText error %#lx\n", hr);
    SysFreeString(xml);

    /* Windows 10 fails here in seven values: it leaves those that version 1 does not have out of a version 1.1
     * text, so they are the defaults after reading. We keep them, as this test has it. */
    test_settings_v1(taskdef, &new_settings, &new_settings);

    hr = ITaskDefinition_put_XmlText(taskdef, NULL);
    ok(hr == E_INVALIDARG, "expected E_INVALIDARG, got %#lx\n", hr);

    hr = ITaskDefinition_put_XmlText(taskdef, xml1);
    ok(hr == S_OK, "put_XmlText error %#lx\n", hr);

    hr = ITaskDefinition_put_XmlText(taskdef, xml2);
    ok(hr == SCHED_E_NAMESPACE, "expected SCHED_E_NAMESPACE, got %#lx\n", hr);

    hr = ITaskDefinition_put_XmlText(taskdef, xml3);
    ok(hr == SCHED_E_UNEXPECTEDNODE, "expected SCHED_E_UNEXPECTEDNODE, got %#lx\n", hr);

    hr = ITaskDefinition_put_XmlText(taskdef, xml4);
    ok(hr == S_OK, "put_XmlText error %#lx\n", hr);

    hr = ITaskDefinition_put_XmlText(taskdef, xml5);
    ok(hr == SCHED_E_MISSINGNODE, "expected SCHED_E_MISSINGNODE, got %#lx\n", hr);

    hr = ITaskDefinition_put_XmlText(taskdef, xml6);
    ok(hr == SCHED_E_MALFORMEDXML, "expected SCHED_E_MALFORMEDXML, got %#lx\n", hr);

    hr = ITaskDefinition_put_XmlText(taskdef, xml7);
    ok(hr == SCHED_E_INVALIDVALUE, "expected SCHED_E_INVALIDVALUE, got %#lx\n", hr);

    hr = ITaskDefinition_put_XmlText(taskdef, xml0);
    ok(hr == SCHED_E_MALFORMEDXML, "expected SCHED_E_MALFORMEDXML, got %#lx\n", hr);

    /* test registration info */
    hr = ITaskDefinition_put_XmlText(taskdef, xml1);
    ok(hr == S_OK, "put_XmlText error %#lx\n", hr);
    hr = ITaskDefinition_get_RegistrationInfo(taskdef, &reginfo);
    ok(hr == S_OK, "get_RegistrationInfo error %#lx\n", hr);

    hr = IRegistrationInfo_get_Description(reginfo, &bstr);
    ok(hr == S_OK, "get_Description error %#lx\n", hr);
    ok(!lstrcmpW(bstr, L"\"Task1\""), "expected \"Task1\", got %s\n", wine_dbgstr_w(bstr));
    SysFreeString(bstr);
    hr = IRegistrationInfo_put_Description(reginfo, NULL);
    ok(hr == S_OK, "put_Description error %#lx\n", hr);
    bstr = (BSTR)0xdeadbeef;
    hr = IRegistrationInfo_get_Description(reginfo, &bstr);
    ok(hr == S_OK, "get_Description error %#lx\n", hr);
    ok(!bstr, "expected NULL, got %s\n", wine_dbgstr_w(bstr));

    hr = IRegistrationInfo_get_Author(reginfo, &bstr);
    ok(hr == S_OK, "get_Author error %#lx\n", hr);
    ok(!lstrcmpW(bstr, L"author"), "expected author, got %s\n", wine_dbgstr_w(bstr));
    SysFreeString(bstr);
    hr = IRegistrationInfo_put_Author(reginfo, NULL);
    ok(hr == S_OK, "put_Author error %#lx\n", hr);
    bstr = (BSTR)0xdeadbeef;
    hr = IRegistrationInfo_get_Author(reginfo, &bstr);
    ok(hr == S_OK, "get_Author error %#lx\n", hr);
    ok(!bstr, "expected NULL, got %s\n", wine_dbgstr_w(bstr));

    hr = IRegistrationInfo_get_Version(reginfo, &bstr);
    ok(hr == S_OK, "get_Version error %#lx\n", hr);
    ok(!lstrcmpW(bstr, L"1.0"), "expected 1.0, got %s\n", wine_dbgstr_w(bstr));
    SysFreeString(bstr);
    hr = IRegistrationInfo_put_Version(reginfo, NULL);
    ok(hr == S_OK, "put_Version error %#lx\n", hr);
    bstr = (BSTR)0xdeadbeef;
    hr = IRegistrationInfo_get_Version(reginfo, &bstr);
    ok(hr == S_OK, "get_Version error %#lx\n", hr);
    ok(!bstr, "expected NULL, got %s\n", wine_dbgstr_w(bstr));

    hr = IRegistrationInfo_get_Date(reginfo, &bstr);
    ok(hr == S_OK, "get_Date error %#lx\n", hr);
    ok(!lstrcmpW(bstr, L"2018-04-02T11:22:33"), "expected 2018-04-02T11:22:33, got %s\n", wine_dbgstr_w(bstr));
    SysFreeString(bstr);
    hr = IRegistrationInfo_put_Date(reginfo, NULL);
    ok(hr == S_OK, "put_Date error %#lx\n", hr);
    bstr = (BSTR)0xdeadbeef;
    hr = IRegistrationInfo_get_Date(reginfo, &bstr);
    ok(hr == S_OK, "get_Date error %#lx\n", hr);
    ok(!bstr, "expected NULL, got %s\n", wine_dbgstr_w(bstr));

    hr = IRegistrationInfo_get_Documentation(reginfo, &bstr);
    ok(hr == S_OK, "get_Documentation error %#lx\n", hr);
    ok(!lstrcmpW(bstr, L"doc"), "expected doc, got %s\n", wine_dbgstr_w(bstr));
    SysFreeString(bstr);
    hr = IRegistrationInfo_put_Documentation(reginfo, NULL);
    ok(hr == S_OK, "put_Documentation error %#lx\n", hr);
    bstr = (BSTR)0xdeadbeef;
    hr = IRegistrationInfo_get_Documentation(reginfo, &bstr);
    ok(hr == S_OK, "get_Documentation error %#lx\n", hr);
    ok(!bstr, "expected NULL, got %s\n", wine_dbgstr_w(bstr));

    hr = IRegistrationInfo_get_URI(reginfo, &bstr);
    ok(hr == S_OK, "get_URI error %#lx\n", hr);
    ok(!lstrcmpW(bstr, L"uri"), "expected uri, got %s\n", wine_dbgstr_w(bstr));
    SysFreeString(bstr);
    hr = IRegistrationInfo_put_URI(reginfo, NULL);
    ok(hr == S_OK, "put_URI error %#lx\n", hr);
    bstr = (BSTR)0xdeadbeef;
    hr = IRegistrationInfo_get_URI(reginfo, &bstr);
    ok(hr == S_OK, "get_URI error %#lx\n", hr);
    ok(!bstr, "expected NULL, got %s\n", wine_dbgstr_w(bstr));

    hr = IRegistrationInfo_get_Source(reginfo, &bstr);
    ok(hr == S_OK, "get_Source error %#lx\n", hr);
    ok(!lstrcmpW(bstr, L"source"), "expected source, got %s\n", wine_dbgstr_w(bstr));
    SysFreeString(bstr);
    hr = IRegistrationInfo_put_Source(reginfo, NULL);
    ok(hr == S_OK, "put_Source error %#lx\n", hr);
    bstr = (BSTR)0xdeadbeef;
    hr = IRegistrationInfo_get_Source(reginfo, &bstr);
    ok(hr == S_OK, "get_Source error %#lx\n", hr);
    ok(!bstr, "expected NULL, got %s\n", wine_dbgstr_w(bstr));

    V_VT(&var) = VT_BSTR;
    V_BSTR(&var) = NULL;
    hr = IRegistrationInfo_get_SecurityDescriptor(reginfo, &var);
    ok(hr == S_OK, "get_SecurityDescriptor error %#lx\n", hr);
    if (hr == S_OK)
        ok(V_VT(&var) == VT_EMPTY, "expected VT_EMPTY, got %u\n", V_VT(&var));

    IRegistrationInfo_Release(reginfo);

    hr = ITaskDefinition_get_Data(taskdef, &bstr);
    ok(hr == S_OK, "get_Data error %#lx\n", hr);
    ok(!lstrcmpW(bstr, L"MyTestData"), "expected \"MyTestData\", got %s\n", wine_dbgstr_w(bstr));
    SysFreeString(bstr);

    hr = ITaskDefinition_put_Data(taskdef, (BSTR) L"NewTest");
    ok(hr == S_OK, "put_Data error %#lx\n", hr);
    bstr = (BSTR)0xdeadbeef;
    hr = ITaskDefinition_get_Data(taskdef, &bstr);
    ok(!lstrcmpW(bstr, L"NewTest"), "expected \"NewTest\", got %s\n", wine_dbgstr_w(bstr));
    SysFreeString(bstr);

    hr = ITaskDefinition_put_Data(taskdef, NULL);
    ok(hr == S_OK, "put_Data error %#lx\n", hr);
    bstr = (BSTR)0xdeadbeef;
    hr = ITaskDefinition_get_Data(taskdef, &bstr);
    ok(hr == S_OK, "get_Data error %#lx\n", hr);
    ok(!bstr, "expected NULL, got %s\n", wine_dbgstr_w(bstr));

    hr = ITaskDefinition_put_XmlText(taskdef, xml4);
    ok(hr == S_OK, "put_XmlText error %#lx\n", hr);
    hr = ITaskDefinition_get_RegistrationInfo(taskdef, &reginfo);
    ok(hr == S_OK, "get_RegistrationInfo error %#lx\n", hr);

    hr = IRegistrationInfo_get_Description(reginfo, &bstr);
    ok(hr == S_OK, "get_Description error %#lx\n", hr);
    ok(!bstr, "expected NULL, got %s\n", wine_dbgstr_w(bstr));

    hr = ITaskDefinition_get_Triggers(taskdef, &trigger_col);
    ok(hr == S_OK, "get_Triggers failed: %08lx\n", hr);
    ok(trigger_col != NULL, "Triggers = NULL\n");

    hr = ITriggerCollection_Create(trigger_col, TASK_TRIGGER_DAILY, &trigger);
    ok(hr == S_OK, "Create failed: %08lx\n", hr);
    ok(trigger != NULL, "trigger = NULL\n");
    test_daily_trigger(trigger);
    ITrigger_Release(trigger);

    hr = ITriggerCollection_Create(trigger_col, TASK_TRIGGER_REGISTRATION, &trigger);
    ok(hr == S_OK, "Create failed: %08lx\n", hr);
    ok(trigger != NULL, "trigger = NULL\n");
    test_registration_trigger(trigger);
    ITrigger_Release(trigger);

    hr = ITriggerCollection_Create(trigger_col, TASK_TRIGGER_LOGON, &trigger);
    ok(hr == S_OK, "Create failed: %08lx\n", hr);
    ok(trigger != NULL, "trigger = NULL\n");
    test_logon_trigger(trigger);
    ITrigger_Release(trigger);
    ITriggerCollection_Release(trigger_col);

    hr = ITaskDefinition_get_Triggers(taskdef, &trigger_col2);
    ok(hr == S_OK, "get_Triggers failed: %08lx\n", hr);
    ok(trigger_col == trigger_col2, "Mismatched triggers\n");
    ITriggerCollection_Release(trigger_col2);

    IRegistrationInfo_Release(reginfo);
    ITaskDefinition_Release(taskdef);
    ITaskService_Release(service);
}

static void test_get_Count_and_Item(void)
{
    HRESULT hr;
    LONG num_tasks;
    VARIANT v_null, index;
    ITaskService *service;
    ITaskFolder *folder, *root;
    ITaskDefinition *task_def;
    IRegistrationInfo *reg_info;
    IActionCollection *actions;
    IAction *action;
    IExecAction *exec_action;
    IRegisteredTask *task1, *ret_task1;
    IRegisteredTaskCollection *tasks;
    BSTR ret_task1_name = NULL;

    V_VT(&v_null) = VT_NULL;

    CoCreateInstance(&CLSID_TaskScheduler, NULL, CLSCTX_INPROC_SERVER, &IID_ITaskService, (void**)&service);
    ITaskService_Connect(service, v_null, v_null, v_null, v_null);

    ITaskService_GetFolder(service, (BSTR)L"\\", &root);
    ITaskFolder_CreateFolder(root,(BSTR)L"\\Wine", v_null, &folder);

    ITaskService_NewTask(service, 0, &task_def);
    ITaskDefinition_get_RegistrationInfo(task_def, &reg_info);
    IRegistrationInfo_put_Author(reg_info, (BSTR)L"Wine Test");

    ITaskDefinition_get_Actions(task_def, &actions);
    IActionCollection_Create(actions, TASK_ACTION_EXEC, &action);
    IAction_QueryInterface(action, &IID_IExecAction, (void**)&exec_action);
    IExecAction_put_Path(exec_action, (BSTR)L"task1.exe");

    ITaskFolder_RegisterTaskDefinition(folder, (BSTR)L"Task1", task_def, TASK_CREATE, v_null, v_null, TASK_LOGON_NONE, v_null, &task1);
    ITaskFolder_GetTasks(folder, TASK_ENUM_HIDDEN, &tasks);

    /* Test get_Count */
    hr = IRegisteredTaskCollection_get_Count(tasks, NULL);
    ok(hr == E_POINTER, "expected E_POINTER, got %#lx\n", hr);

    hr = IRegisteredTaskCollection_get_Count(tasks, &num_tasks);
    ok(hr == S_OK, "expected S_OK, got %#lx\n", hr);
    ok(num_tasks == 1, "expected 1 task, got %ld\n", num_tasks);

    /* Test get_Item */
    VariantInit(&index);
    index.vt = VT_UI4;
    index.uiVal = 1;

    hr = IRegisteredTaskCollection_get_Item(tasks, index, NULL);
    ok(hr == E_POINTER, "expected E_POINTER, got %#lx\n", hr);

    index.uiVal = 0;
    hr = IRegisteredTaskCollection_get_Item(tasks, index, &ret_task1);
    ok(hr == E_INVALIDARG, "expected E_INVALIDARG, got %#lx\n", hr);

    index.uiVal = 2;
    hr = IRegisteredTaskCollection_get_Item(tasks, index, &ret_task1);
    ok(hr == E_INVALIDARG, "expected E_INVALIDARG, got %#lx\n", hr);

    index.uiVal = 1;
    hr = IRegisteredTaskCollection_get_Item(tasks, index, &ret_task1);
    ok(hr == S_OK || broken(hr == E_INVALIDARG) /* Win7 */, "expected S_OK, got %#lx\n", hr);

    if (hr == S_OK)
    {
        IRegisteredTask_get_Name(ret_task1, &ret_task1_name);
        ok(!lstrcmpW(L"Task1", ret_task1_name), "expected name \"Task1\", got %ls\n", ret_task1_name);
    }

    ITaskFolder_DeleteTask(folder, (BSTR)L"Task1", 0);
    ITaskFolder_DeleteFolder(root, (BSTR)L"\\Wine", 0);
    IRegisteredTask_Release(task1);
    ITaskFolder_Release(folder);
    ITaskFolder_Release(root);
    IExecAction_Release(exec_action);
    IRegistrationInfo_Release(reg_info);
    ITaskDefinition_Release(task_def);
    ITaskService_Release(service);
}

#define TASK_NS L"xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\""
#define ONE_ACTION L"<Actions><Exec><Command>c</Command></Exec></Actions>"
#define START_TIME L"<StartBoundary>2018-04-02T11:22:33</StartBoundary>"

static const WCHAR weekly_xml[] =
    L"<Task version=\"1.2\" " TASK_NS L"><Triggers><CalendarTrigger>" START_TIME L"<ScheduleByWeek>"
    "<WeeksInterval>2</WeeksInterval><DaysOfWeek><Monday /></DaysOfWeek></ScheduleByWeek></CalendarTrigger></Triggers>"
    ONE_ACTION L"</Task>";

static ITaskDefinition *new_task(ITaskService *service)
{
    ITaskDefinition *taskdef = NULL;
    HRESULT hr;

    hr = ITaskService_NewTask(service, 0, &taskdef);
    ok(hr == S_OK, "NewTask error %#lx\n", hr);
    return taskdef;
}

/* shows the first line that differs, because the debug functions do not show the whole of such texts */
#define check_task_xml(a, b) check_task_xml_(__LINE__, a, b)
static void check_task_xml_(int line, ITaskDefinition *taskdef, const WCHAR *expect)
{
    const WCHAR *p, *q, *start;
    BSTR xml = NULL;
    HRESULT hr;

    hr = ITaskDefinition_get_XmlText(taskdef, &xml);
    ok_(__FILE__, line)(hr == S_OK, "get_XmlText error %#lx\n", hr);
    if (hr != S_OK) return;

    for (p = start = expect, q = xml; *p && *p == *q; p++, q++) if (*p == '\n') start = p + 1;
    ok_(__FILE__, line)(*p == *q, "expected %s, got %s\n", wine_dbgstr_wn(start, min(100, wcslen(start))),
                        wine_dbgstr_wn(xml + (start - expect), min(100, wcslen(xml + (start - expect)))));
    SysFreeString(xml);
}

static void put_idle_settings(ITaskDefinition *taskdef)
{
    IIdleSettings *idle, *idle2;
    ITaskSettings *settings;
    VARIANT_BOOL value;
    HRESULT hr;
    BSTR str;

    hr = ITaskDefinition_get_Settings(taskdef, &settings);
    ok(hr == S_OK, "got %#lx\n", hr);
    /* none: the defaults again */
    hr = ITaskSettings_get_IdleSettings(settings, &idle);
    ok(hr == S_OK, "got %#lx\n", hr);
    hr = IIdleSettings_put_IdleDuration(idle, (BSTR)L"PT1M");
    ok(hr == S_OK, "got %#lx\n", hr);
    IIdleSettings_Release(idle);
    hr = ITaskSettings_put_IdleSettings(settings, NULL);
    ok(hr == S_OK, "got %#lx\n", hr);
    hr = ITaskSettings_get_IdleSettings(settings, &idle);
    ok(hr == S_OK, "got %#lx\n", hr);
    hr = IIdleSettings_get_IdleDuration(idle, &str);
    ok(hr == S_OK, "got %#lx\n", hr);
    ok(!lstrcmpW(str, L"PT10M"), "got %s\n", wine_dbgstr_w(str));
    SysFreeString(str);
    IIdleSettings_Release(idle);
    hr = ITaskSettings_get_IdleSettings(settings, &idle);
    ok(hr == S_OK, "got %#lx\n", hr);

    hr = IIdleSettings_get_IdleDuration(idle, &str);
    ok(hr == S_OK, "got %#lx\n", hr);
    ok(!lstrcmpW(str, L"PT10M"), "got %s\n", wine_dbgstr_w(str));
    SysFreeString(str);
    hr = IIdleSettings_get_WaitTimeout(idle, &str);
    ok(hr == S_OK, "got %#lx\n", hr);
    ok(!lstrcmpW(str, L"PT1H"), "got %s\n", wine_dbgstr_w(str));
    SysFreeString(str);
    value = 0xdead;
    hr = IIdleSettings_get_StopOnIdleEnd(idle, &value);
    ok(hr == S_OK, "got %#lx\n", hr);
    ok(value == VARIANT_TRUE, "got %d\n", value);
    value = 0xdead;
    hr = IIdleSettings_get_RestartOnIdle(idle, &value);
    ok(hr == S_OK, "got %#lx\n", hr);
    ok(value == VARIANT_FALSE, "got %d\n", value);

    /* it is the definition's own object */
    hr = IIdleSettings_put_IdleDuration(idle, (BSTR)L"PT3M");
    ok(hr == S_OK, "got %#lx\n", hr);
    hr = IIdleSettings_put_StopOnIdleEnd(idle, VARIANT_FALSE);
    ok(hr == S_OK, "got %#lx\n", hr);
    hr = ITaskSettings_get_IdleSettings(settings, &idle2);
    ok(hr == S_OK, "got %#lx\n", hr);
    hr = IIdleSettings_get_IdleDuration(idle2, &str);
    ok(hr == S_OK, "got %#lx\n", hr);
    ok(!lstrcmpW(str, L"PT3M"), "got %s\n", wine_dbgstr_w(str));
    SysFreeString(str);
    IIdleSettings_Release(idle2);
    IIdleSettings_Release(idle);
    ITaskSettings_Release(settings);
}

static void set_repetition(ITrigger *trigger, const WCHAR *interval, const WCHAR *duration, VARIANT_BOOL stop)
{
    IRepetitionPattern *repetition;
    HRESULT hr;

    hr = ITrigger_get_Repetition(trigger, &repetition);
    ok(hr == S_OK, "got %#lx\n", hr);
    hr = IRepetitionPattern_put_Interval(repetition, (BSTR)interval);
    ok(hr == S_OK, "got %#lx\n", hr);
    hr = IRepetitionPattern_put_Duration(repetition, (BSTR)duration);
    ok(hr == S_OK, "got %#lx\n", hr);
    hr = IRepetitionPattern_put_StopAtDurationEnd(repetition, stop);
    ok(hr == S_OK, "got %#lx\n", hr);
    IRepetitionPattern_Release(repetition);
}

static void add_action(ITaskDefinition *taskdef, const WCHAR *id, const WCHAR *path, const WCHAR *args, const WCHAR *dir)
{
    IActionCollection *actions;
    IExecAction *exec;
    IAction *action;
    HRESULT hr;

    hr = ITaskDefinition_get_Actions(taskdef, &actions);
    ok(hr == S_OK, "got %#lx\n", hr);
    hr = IActionCollection_Create(actions, TASK_ACTION_EXEC, &action);
    ok(hr == S_OK, "got %#lx\n", hr);
    hr = IAction_QueryInterface(action, &IID_IExecAction, (void **)&exec);
    ok(hr == S_OK, "got %#lx\n", hr);
    hr = IExecAction_put_Id(exec, (BSTR)id);
    ok(hr == S_OK, "got %#lx\n", hr);
    hr = IExecAction_put_Path(exec, (BSTR)path);
    ok(hr == S_OK, "got %#lx\n", hr);
    hr = IExecAction_put_Arguments(exec, (BSTR)args);
    ok(hr == S_OK, "got %#lx\n", hr);
    hr = IExecAction_put_WorkingDirectory(exec, (BSTR)dir);
    ok(hr == S_OK, "got %#lx\n", hr);
    IExecAction_Release(exec);
    IAction_Release(action);
    IActionCollection_Release(actions);
}

static void fill_triggers(ITaskDefinition *taskdef)
{
    IRegistrationTrigger *registration;
    ITriggerCollection *triggers;
    IDailyTrigger *daily;
    ILogonTrigger *logon;
    ITimeTrigger *time;
    ITrigger *trigger;
    HRESULT hr;

    hr = ITaskDefinition_get_Triggers(taskdef, &triggers);
    ok(hr == S_OK, "got %#lx\n", hr);

    hr = ITriggerCollection_Create(triggers, TASK_TRIGGER_TIME, &trigger);
    ok(hr == S_OK, "got %#lx\n", hr);
    hr = ITrigger_QueryInterface(trigger, &IID_ITimeTrigger, (void **)&time);
    ok(hr == S_OK, "got %#lx\n", hr);
    ITimeTrigger_put_Id(time, (BSTR)L"a\"&<>");
    ITimeTrigger_put_StartBoundary(time, (BSTR)L"2018-04-02T11:22:33");
    ITimeTrigger_put_EndBoundary(time, (BSTR)L"2028-04-02T11:22:33");
    ITimeTrigger_put_ExecutionTimeLimit(time, (BSTR)L"PT5M");
    ITimeTrigger_put_RandomDelay(time, (BSTR)L"PT1M");
    set_repetition(trigger, L"PT2M", L"PT1H", VARIANT_TRUE);
    ITimeTrigger_Release(time);
    ITrigger_Release(trigger);

    hr = ITriggerCollection_Create(triggers, TASK_TRIGGER_DAILY, &trigger);
    ok(hr == S_OK, "got %#lx\n", hr);
    hr = ITrigger_QueryInterface(trigger, &IID_IDailyTrigger, (void **)&daily);
    ok(hr == S_OK, "got %#lx\n", hr);
    IDailyTrigger_put_StartBoundary(daily, (BSTR)L"2018-04-02T11:22:33");
    hr = IDailyTrigger_put_DaysInterval(daily, 3);
    ok(hr == S_OK, "got %#lx\n", hr);
    IDailyTrigger_put_RandomDelay(daily, (BSTR)L"PT3M");
    IDailyTrigger_put_Enabled(daily, VARIANT_FALSE);
    /* without an interval there is no repetition */
    set_repetition(trigger, NULL, L"PT1H", VARIANT_FALSE);
    IDailyTrigger_Release(daily);
    ITrigger_Release(trigger);

    hr = ITriggerCollection_Create(triggers, TASK_TRIGGER_REGISTRATION, &trigger);
    ok(hr == S_OK, "got %#lx\n", hr);
    hr = ITrigger_QueryInterface(trigger, &IID_IRegistrationTrigger, (void **)&registration);
    ok(hr == S_OK, "got %#lx\n", hr);
    IRegistrationTrigger_put_Delay(registration, (BSTR)L"PT4M");
    IRegistrationTrigger_Release(registration);
    ITrigger_Release(trigger);

    hr = ITriggerCollection_Create(triggers, TASK_TRIGGER_LOGON, &trigger);
    ok(hr == S_OK, "got %#lx\n", hr);
    hr = ITrigger_QueryInterface(trigger, &IID_ILogonTrigger, (void **)&logon);
    ok(hr == S_OK, "got %#lx\n", hr);
    ILogonTrigger_put_UserId(logon, (BSTR)L"user");
    ILogonTrigger_put_Delay(logon, (BSTR)L"PT5M");
    set_repetition(trigger, L"PT2M", NULL, VARIANT_FALSE);
    ILogonTrigger_Release(logon);
    ITrigger_Release(trigger);

    ITriggerCollection_Release(triggers);
}

/* the definition whose text is full_xml */
static void fill_task(ITaskDefinition *taskdef)
{
    IRegistrationInfo *info;
    IActionCollection *actions;
    ITaskSettings *settings;
    IPrincipal *principal;
    VARIANT var;
    HRESULT hr;

    hr = ITaskDefinition_get_RegistrationInfo(taskdef, &info);
    ok(hr == S_OK, "got %#lx\n", hr);
    IRegistrationInfo_put_URI(info, (BSTR)L"\\uri");
    IRegistrationInfo_put_Source(info, (BSTR)L"source");
    IRegistrationInfo_put_Date(info, (BSTR)L"2018-04-02T11:22:33");
    IRegistrationInfo_put_Author(info, (BSTR)L"author");
    IRegistrationInfo_put_Version(info, (BSTR)L"1.0");
    IRegistrationInfo_put_Description(info, (BSTR)L"a & b < c > \"d\" 'e'");
    IRegistrationInfo_put_Documentation(info, (BSTR)L"doc");
    V_VT(&var) = VT_BSTR;
    V_BSTR(&var) = SysAllocString(L"D:(A;;FA;;;SY)");
    hr = IRegistrationInfo_put_SecurityDescriptor(info, var);
    ok(hr == S_OK, "got %#lx\n", hr);
    VariantClear(&var);
    hr = IRegistrationInfo_get_SecurityDescriptor(info, &var);
    ok(hr == S_OK, "got %#lx\n", hr);
    ok(V_VT(&var) == VT_BSTR, "got %u\n", V_VT(&var));
    if (V_VT(&var) == VT_BSTR)
        ok(!lstrcmpW(V_BSTR(&var), L"D:(A;;FA;;;SY)"), "got %s\n", wine_dbgstr_w(V_BSTR(&var)));
    VariantClear(&var);
    IRegistrationInfo_Release(info);

    fill_triggers(taskdef);

    hr = ITaskDefinition_get_Principal(taskdef, &principal);
    ok(hr == S_OK, "got %#lx\n", hr);
    IPrincipal_put_Id(principal, (BSTR)L"me");
    IPrincipal_put_DisplayName(principal, (BSTR)L"name");
    IPrincipal_put_UserId(principal, (BSTR)L"S-1-5-21-1-2-3-1001");
    IPrincipal_put_RunLevel(principal, TASK_RUNLEVEL_HIGHEST);
    IPrincipal_Release(principal);

    put_idle_settings(taskdef);
    hr = ITaskDefinition_get_Settings(taskdef, &settings);
    ok(hr == S_OK, "got %#lx\n", hr);
    ITaskSettings_put_MultipleInstances(settings, TASK_INSTANCES_STOP_EXISTING);
    ITaskSettings_put_DisallowStartIfOnBatteries(settings, VARIANT_FALSE);
    ITaskSettings_put_StopIfGoingOnBatteries(settings, VARIANT_FALSE);
    ITaskSettings_put_StartWhenAvailable(settings, VARIANT_TRUE);
    ITaskSettings_put_WakeToRun(settings, VARIANT_TRUE);
    ITaskSettings_put_ExecutionTimeLimit(settings, (BSTR)L"PT0S");
    ITaskSettings_put_Priority(settings, 4);
    ITaskSettings_put_RestartInterval(settings, (BSTR)L"PT2M");
    ITaskSettings_put_RestartCount(settings, 3);
    ITaskSettings_Release(settings);

    hr = ITaskDefinition_put_Data(taskdef, (BSTR)L"<x>&");
    ok(hr == S_OK, "got %#lx\n", hr);

    hr = ITaskDefinition_get_Actions(taskdef, &actions);
    ok(hr == S_OK, "got %#lx\n", hr);
    hr = IActionCollection_put_Context(actions, (BSTR)L"me");
    ok(hr == S_OK, "got %#lx\n", hr);
    IActionCollection_Release(actions);
    add_action(taskdef, L"first", L"%SystemRoot%\\a.exe", L"\"x\" & y", L"C:\\");
    add_action(taskdef, NULL, L"b.exe", NULL, NULL);
}

static void test_xml_text(void)
{
    /* texts made by Windows */
    static const WCHAR empty_xml[] =
        L"<?xml version=\"1.0\" encoding=\"UTF-16\"?>\r\n"
        "<Task version=\"1.2\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">\r\n"
        "  <RegistrationInfo />\r\n"
        "  <Triggers />\r\n"
        "  <Settings>\r\n"
        "    <MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy>\r\n"
        "    <DisallowStartIfOnBatteries>true</DisallowStartIfOnBatteries>\r\n"
        "    <StopIfGoingOnBatteries>true</StopIfGoingOnBatteries>\r\n"
        "    <AllowHardTerminate>true</AllowHardTerminate>\r\n"
        "    <StartWhenAvailable>false</StartWhenAvailable>\r\n"
        "    <RunOnlyIfNetworkAvailable>false</RunOnlyIfNetworkAvailable>\r\n"
        "    <IdleSettings>\r\n"
        "      <Duration>PT10M</Duration>\r\n"
        "      <WaitTimeout>PT1H</WaitTimeout>\r\n"
        "      <StopOnIdleEnd>true</StopOnIdleEnd>\r\n"
        "      <RestartOnIdle>false</RestartOnIdle>\r\n"
        "    </IdleSettings>\r\n"
        "    <AllowStartOnDemand>true</AllowStartOnDemand>\r\n"
        "    <Enabled>true</Enabled>\r\n"
        "    <Hidden>false</Hidden>\r\n"
        "    <RunOnlyIfIdle>false</RunOnlyIfIdle>\r\n"
        "    <WakeToRun>false</WakeToRun>\r\n"
        "    <ExecutionTimeLimit>PT72H</ExecutionTimeLimit>\r\n"
        "    <Priority>7</Priority>\r\n"
        "  </Settings>\r\n"
        "  <Actions />\r\n"
        "</Task>";
    static const WCHAR full_xml[] =
        L"<?xml version=\"1.0\" encoding=\"UTF-16\"?>\r\n"
        "<Task version=\"1.2\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">\r\n"
        "  <RegistrationInfo>\r\n"
        "    <Source>source</Source>\r\n"
        "    <Date>2018-04-02T11:22:33</Date>\r\n"
        "    <Author>author</Author>\r\n"
        "    <Version>1.0</Version>\r\n"
        "    <Description>a &amp; b &lt; c &gt; \"d\" 'e'</Description>\r\n"
        "    <Documentation>doc</Documentation>\r\n"
        "    <URI>\\uri</URI>\r\n"
        "    <SecurityDescriptor>D:(A;;FA;;;SY)</SecurityDescriptor>\r\n"
        "  </RegistrationInfo>\r\n"
        "  <Triggers>\r\n"
        "    <TimeTrigger id=\"a&quot;&amp;&lt;>\">\r\n"
        "      <Repetition>\r\n"
        "        <Interval>PT2M</Interval>\r\n"
        "        <Duration>PT1H</Duration>\r\n"
        "        <StopAtDurationEnd>true</StopAtDurationEnd>\r\n"
        "      </Repetition>\r\n"
        "      <StartBoundary>2018-04-02T11:22:33</StartBoundary>\r\n"
        "      <EndBoundary>2028-04-02T11:22:33</EndBoundary>\r\n"
        "      <ExecutionTimeLimit>PT5M</ExecutionTimeLimit>\r\n"
        "      <Enabled>true</Enabled>\r\n"
        "      <RandomDelay>PT1M</RandomDelay>\r\n"
        "    </TimeTrigger>\r\n"
        "    <CalendarTrigger>\r\n"
        "      <StartBoundary>2018-04-02T11:22:33</StartBoundary>\r\n"
        "      <Enabled>false</Enabled>\r\n"
        "      <RandomDelay>PT3M</RandomDelay>\r\n"
        "      <ScheduleByDay>\r\n"
        "        <DaysInterval>3</DaysInterval>\r\n"
        "      </ScheduleByDay>\r\n"
        "    </CalendarTrigger>\r\n"
        "    <RegistrationTrigger>\r\n"
        "      <Enabled>true</Enabled>\r\n"
        "      <Delay>PT4M</Delay>\r\n"
        "    </RegistrationTrigger>\r\n"
        "    <LogonTrigger>\r\n"
        "      <Repetition>\r\n"
        "        <Interval>PT2M</Interval>\r\n"
        "        <StopAtDurationEnd>false</StopAtDurationEnd>\r\n"
        "      </Repetition>\r\n"
        "      <Enabled>true</Enabled>\r\n"
        "      <UserId>user</UserId>\r\n"
        "      <Delay>PT5M</Delay>\r\n"
        "    </LogonTrigger>\r\n"
        "  </Triggers>\r\n"
        "  <Principals>\r\n"
        "    <Principal id=\"me\">\r\n"
        "      <UserId>S-1-5-21-1-2-3-1001</UserId>\r\n"
        "      <LogonType>InteractiveToken</LogonType>\r\n"
        "      <DisplayName>name</DisplayName>\r\n"
        "      <RunLevel>HighestAvailable</RunLevel>\r\n"
        "    </Principal>\r\n"
        "  </Principals>\r\n"
        "  <Settings>\r\n"
        "    <MultipleInstancesPolicy>StopExisting</MultipleInstancesPolicy>\r\n"
        "    <DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>\r\n"
        "    <StopIfGoingOnBatteries>false</StopIfGoingOnBatteries>\r\n"
        "    <AllowHardTerminate>true</AllowHardTerminate>\r\n"
        "    <StartWhenAvailable>true</StartWhenAvailable>\r\n"
        "    <RunOnlyIfNetworkAvailable>false</RunOnlyIfNetworkAvailable>\r\n"
        "    <IdleSettings>\r\n"
        "      <Duration>PT3M</Duration>\r\n"
        "      <WaitTimeout>PT1H</WaitTimeout>\r\n"
        "      <StopOnIdleEnd>false</StopOnIdleEnd>\r\n"
        "      <RestartOnIdle>false</RestartOnIdle>\r\n"
        "    </IdleSettings>\r\n"
        "    <AllowStartOnDemand>true</AllowStartOnDemand>\r\n"
        "    <Enabled>true</Enabled>\r\n"
        "    <Hidden>false</Hidden>\r\n"
        "    <RunOnlyIfIdle>false</RunOnlyIfIdle>\r\n"
        "    <WakeToRun>true</WakeToRun>\r\n"
        "    <ExecutionTimeLimit>PT0S</ExecutionTimeLimit>\r\n"
        "    <Priority>4</Priority>\r\n"
        "    <RestartOnFailure>\r\n"
        "      <Interval>PT2M</Interval>\r\n"
        "      <Count>3</Count>\r\n"
        "    </RestartOnFailure>\r\n"
        "  </Settings>\r\n"
        "  <Data><![CDATA[<x>&]]></Data>\r\n"
        "  <Actions Context=\"me\">\r\n"
        "    <Exec id=\"first\">\r\n"
        "      <Command>%SystemRoot%\\a.exe</Command>\r\n"
        "      <Arguments>\"x\" &amp; y</Arguments>\r\n"
        "      <WorkingDirectory>C:\\</WorkingDirectory>\r\n"
        "    </Exec>\r\n"
        "    <Exec>\r\n"
        "      <Command>b.exe</Command>\r\n"
        "    </Exec>\r\n"
        "  </Actions>\r\n"
        "</Task>";
    static const WCHAR group_xml[] =
        L"<?xml version=\"1.0\" encoding=\"UTF-16\"?>\r\n"
        "<Task version=\"1.3\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">\r\n"
        "  <RegistrationInfo />\r\n"
        "  <Triggers />\r\n"
        "  <Principals>\r\n"
        "    <Principal>\r\n"
        "      <GroupId>S-1-5-32-545</GroupId>\r\n"
        "      <RunLevel>LeastPrivilege</RunLevel>\r\n"
        "    </Principal>\r\n"
        "  </Principals>\r\n"
        "  <Settings>\r\n"
        "    <MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy>\r\n"
        "    <DisallowStartIfOnBatteries>true</DisallowStartIfOnBatteries>\r\n"
        "    <StopIfGoingOnBatteries>true</StopIfGoingOnBatteries>\r\n"
        "    <AllowHardTerminate>true</AllowHardTerminate>\r\n"
        "    <StartWhenAvailable>false</StartWhenAvailable>\r\n"
        "    <RunOnlyIfNetworkAvailable>false</RunOnlyIfNetworkAvailable>\r\n"
        "    <IdleSettings>\r\n"
        "      <Duration>PT10M</Duration>\r\n"
        "      <WaitTimeout>PT1H</WaitTimeout>\r\n"
        "      <StopOnIdleEnd>true</StopOnIdleEnd>\r\n"
        "      <RestartOnIdle>false</RestartOnIdle>\r\n"
        "    </IdleSettings>\r\n"
        "    <AllowStartOnDemand>true</AllowStartOnDemand>\r\n"
        "    <Enabled>true</Enabled>\r\n"
        "    <Hidden>false</Hidden>\r\n"
        "    <RunOnlyIfIdle>false</RunOnlyIfIdle>\r\n"
        "    <DisallowStartOnRemoteAppSession>false</DisallowStartOnRemoteAppSession>\r\n"
        "    <UseUnifiedSchedulingEngine>false</UseUnifiedSchedulingEngine>\r\n"
        "    <WakeToRun>false</WakeToRun>\r\n"
        "    <ExecutionTimeLimit>PT72H</ExecutionTimeLimit>\r\n"
        "    <Priority>7</Priority>\r\n"
        "  </Settings>\r\n"
        "  <Actions>\r\n"
        "    <Exec>\r\n"
        "      <Command>a.exe</Command>\r\n"
        "    </Exec>\r\n"
        "  </Actions>\r\n"
        "</Task>";
    static const WCHAR small_xml_read[] =
        L"<?xml version=\"1.0\" encoding=\"UTF-16\"?>\r\n"
        "<Task version=\"1.2\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">\r\n"
        "  <RegistrationInfo />\r\n"
        "  <Triggers>\r\n"
        "    <LogonTrigger>\r\n"
        "      <Enabled>true</Enabled>\r\n"
        "    </LogonTrigger>\r\n"
        "    <CalendarTrigger>\r\n"
        "      <StartBoundary>2018-04-02T11:22:33</StartBoundary>\r\n"
        "      <Enabled>true</Enabled>\r\n"
        "      <ScheduleByDay>\r\n"
        "        <DaysInterval>1</DaysInterval>\r\n"
        "      </ScheduleByDay>\r\n"
        "    </CalendarTrigger>\r\n"
        "  </Triggers>\r\n"
        "  <Principals>\r\n"
        "    <Principal>\r\n"
        "      <UserId>S-1-5-18</UserId>\r\n"
        "      <RunLevel>LeastPrivilege</RunLevel>\r\n"
        "    </Principal>\r\n"
        "  </Principals>\r\n"
        "  <Settings>\r\n"
        "    <MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy>\r\n"
        "    <DisallowStartIfOnBatteries>true</DisallowStartIfOnBatteries>\r\n"
        "    <StopIfGoingOnBatteries>true</StopIfGoingOnBatteries>\r\n"
        "    <AllowHardTerminate>true</AllowHardTerminate>\r\n"
        "    <StartWhenAvailable>false</StartWhenAvailable>\r\n"
        "    <RunOnlyIfNetworkAvailable>false</RunOnlyIfNetworkAvailable>\r\n"
        "    <IdleSettings>\r\n"
        "      <StopOnIdleEnd>true</StopOnIdleEnd>\r\n"
        "      <RestartOnIdle>false</RestartOnIdle>\r\n"
        "    </IdleSettings>\r\n"
        "    <AllowStartOnDemand>true</AllowStartOnDemand>\r\n"
        "    <Enabled>true</Enabled>\r\n"
        "    <Hidden>true</Hidden>\r\n"
        "    <RunOnlyIfIdle>false</RunOnlyIfIdle>\r\n"
        "    <WakeToRun>false</WakeToRun>\r\n"
        "    <ExecutionTimeLimit>PT72H</ExecutionTimeLimit>\r\n"
        "    <Priority>7</Priority>\r\n"
        "  </Settings>\r\n"
        "  <Actions>\r\n"
        "    <Exec>\r\n"
        "      <Command>a  b</Command>\r\n"
        "      <WorkingDirectory>w</WorkingDirectory>\r\n"
        "    </Exec>\r\n"
        "  </Actions>\r\n"
        "</Task>";
    static const WCHAR small_xml[] =
        L"<Task " TASK_NS L"><!-- c --><Actions><Exec><WorkingDirectory>w</WorkingDirectory><Command> a  b </Command></Exec>"
        "</Actions><Principals><Principal><UserId>S-1-5-18</UserId></Principal></Principals>"
        "<Triggers><LogonTrigger/><CalendarTrigger><ScheduleByDay/>" START_TIME L"</CalendarTrigger></Triggers>"
        "<Settings><Hidden> 1 </Hidden></Settings></Task>";
    static const struct
    {
        const WCHAR *xml;
        HRESULT hr;
        BOOL todo;      /* accepted here */
    }
    tests[] =
    {
        { ONE_ACTION, S_OK },
        { L"<!-- c -->" ONE_ACTION L"<!-- c -->", S_OK },
        { L"", SCHED_E_MISSINGNODE },
        { ONE_ACTION L"<Nope/>", SCHED_E_UNEXPECTEDNODE },
        { L"<Actions/>", SCHED_E_MISSINGNODE },
        { L"<Actions><Nope/></Actions>", SCHED_E_UNEXPECTEDNODE },
        { L"<Actions><Exec/></Actions>", SCHED_E_MISSINGNODE },
        { L"<Actions><Exec><Command>c</Command><Arguments/></Exec></Actions>", S_OK },
        { L"<Actions><Exec><Command>c<!-- c -->d</Command></Exec></Actions>", SCHED_E_UNEXPECTEDNODE, TRUE },
        { L"<Actions Context=\"B\"><Exec><Command>c</Command></Exec></Actions>", S_OK },
        { L"<Triggers><Nope/></Triggers>" ONE_ACTION, SCHED_E_UNEXPECTEDNODE },
        { L"<Triggers><BootTrigger/></Triggers>" ONE_ACTION, S_OK },
        { L"<Triggers><LogonTrigger/></Triggers>" ONE_ACTION, S_OK },
        { L"<Triggers><LogonTrigger><Nope/></LogonTrigger></Triggers>" ONE_ACTION, SCHED_E_UNEXPECTEDNODE },
        { L"<Triggers><TimeTrigger/></Triggers>" ONE_ACTION, SCHED_E_MISSINGNODE },
        { L"<Triggers><TimeTrigger>" START_TIME L"</TimeTrigger></Triggers>" ONE_ACTION, S_OK },
        { L"<Triggers><CalendarTrigger><ScheduleByDay/></CalendarTrigger></Triggers>" ONE_ACTION, SCHED_E_MISSINGNODE },
        { L"<Triggers><CalendarTrigger>" START_TIME L"</CalendarTrigger></Triggers>" ONE_ACTION, SCHED_E_MISSINGNODE },
        { L"<Triggers><CalendarTrigger>" START_TIME L"<ScheduleByDay><DaysInterval>0</DaysInterval></ScheduleByDay>"
          "</CalendarTrigger></Triggers>" ONE_ACTION, SCHED_E_INVALIDVALUE },
        { L"<Principals><Principal><RunLevel>Nope</RunLevel></Principal></Principals>" ONE_ACTION, SCHED_E_INVALIDVALUE },
        { L"<Principals><Principal><UserId>u</UserId><GroupId>g</GroupId></Principal></Principals>" ONE_ACTION,
          SCHED_E_UNEXPECTEDNODE },
        { L"<Principals><Principal id=\"A\"/></Principals>" ONE_ACTION, SCHED_E_MISSINGNODE, TRUE },
        { L"<Settings><Nope>1</Nope></Settings>" ONE_ACTION, SCHED_E_UNEXPECTEDNODE, TRUE },
        { L"<Settings><MultipleInstancesPolicy>Nope</MultipleInstancesPolicy></Settings>" ONE_ACTION, SCHED_E_INVALIDVALUE },
        { L"<Settings><Enabled>TRUE</Enabled></Settings>" ONE_ACTION, SCHED_E_INVALIDVALUE },
        { L"<Settings><Enabled> 1 </Enabled></Settings>" ONE_ACTION, S_OK },
        { L"<Settings><Priority>x</Priority></Settings>" ONE_ACTION, SCHED_E_INVALIDVALUE },
        { L"<Settings><Enabled>true</Enabled><Enabled>false</Enabled></Settings>" ONE_ACTION, SCHED_E_TOO_MANY_NODES, TRUE },
    };
    static const struct
    {
        const WCHAR *xml;
        TASK_LOGON_TYPE logon;
        const WCHAR *user;
    }
    principals[] =
    {
        { L"", TASK_LOGON_INTERACTIVE_TOKEN },
        { L"<UserId>u</UserId>", TASK_LOGON_INTERACTIVE_TOKEN, L"u" },
        { L"<UserId>u</UserId><LogonType>Password</LogonType>", TASK_LOGON_PASSWORD, L"u" },
        { L"<UserId>S-1-5-18</UserId>", TASK_LOGON_SERVICE_ACCOUNT, L"SYSTEM" },
        { L"<UserId>S-1-5-19</UserId>", TASK_LOGON_SERVICE_ACCOUNT, L"LOCAL SERVICE" },
        { L"<UserId>SYSTEM</UserId>", TASK_LOGON_SERVICE_ACCOUNT, L"SYSTEM" },
        { L"<UserId>S-1-5-18</UserId><LogonType>InteractiveToken</LogonType>", TASK_LOGON_SERVICE_ACCOUNT, L"SYSTEM" },
        { L"<GroupId>S-1-5-32-545</GroupId>", TASK_LOGON_GROUP },
    };
    WCHAR xml[2048];
    ITaskService *service;
    ITaskDefinition *taskdef;
    IRegistrationInfo *info;
    ITaskSettings *settings;
    IPrincipal *principal;
    TASK_LOGON_TYPE logon;
    HRESULT hr;
    BSTR str;
    int i;

    hr = CoCreateInstance(&CLSID_TaskScheduler, NULL, CLSCTX_INPROC_SERVER, &IID_ITaskService, (void **)&service);
    ok(hr == S_OK, "CoCreateInstance error %#lx\n", hr);

    taskdef = new_task(service);
    check_task_xml(taskdef, empty_xml);
    fill_task(taskdef);
    check_task_xml(taskdef, full_xml);
    ITaskDefinition_Release(taskdef);

    /* what is written can be read, and all of it is kept */
    taskdef = new_task(service);
    hr = ITaskDefinition_put_XmlText(taskdef, (BSTR)full_xml);
    ok(hr == S_OK, "got %#lx\n", hr);
    check_task_xml(taskdef, full_xml);
    ITaskDefinition_Release(taskdef);

    taskdef = new_task(service);
    hr = ITaskDefinition_get_Settings(taskdef, &settings);
    ok(hr == S_OK, "got %#lx\n", hr);
    ITaskSettings_put_Compatibility(settings, TASK_COMPATIBILITY_V2_1);
    ITaskSettings_Release(settings);
    hr = ITaskDefinition_get_Principal(taskdef, &principal);
    ok(hr == S_OK, "got %#lx\n", hr);
    IPrincipal_put_GroupId(principal, (BSTR)L"S-1-5-32-545");
    IPrincipal_Release(principal);
    add_action(taskdef, NULL, L"a.exe", NULL, NULL);
    check_task_xml(taskdef, group_xml);
    hr = ITaskDefinition_put_XmlText(taskdef, (BSTR)group_xml);
    ok(hr == S_OK, "got %#lx\n", hr);
    check_task_xml(taskdef, group_xml);

    /* another order, defaults, comments */
    hr = ITaskDefinition_put_XmlText(taskdef, (BSTR)small_xml);
    ok(hr == S_OK, "got %#lx\n", hr);
    check_task_xml(taskdef, small_xml_read);

    /* the end of a CDATA section in the data */
    hr = ITaskDefinition_put_Data(taskdef, (BSTR)L"a]]>b");
    ok(hr == S_OK, "got %#lx\n", hr);
    hr = ITaskDefinition_get_XmlText(taskdef, &str);
    ok(hr == S_OK, "got %#lx\n", hr);
    ok(!!wcsstr(str, L"<Data><![CDATA[a]]]]><![CDATA[>b]]></Data>"), "got %s\n", wine_dbgstr_w(wcsstr(str, L"<Data>")));
    hr = ITaskDefinition_put_XmlText(taskdef, str);
    ok(hr == S_OK, "got %#lx\n", hr);
    SysFreeString(str);
    hr = ITaskDefinition_get_Data(taskdef, &str);
    ok(hr == S_OK, "got %#lx\n", hr);
    ok(!lstrcmpW(str, L"a]]>b"), "got %s\n", wine_dbgstr_w(str));
    SysFreeString(str);
    ITaskDefinition_Release(taskdef);

    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        winetest_push_context("%s", wine_dbgstr_w(tests[i].xml));
        taskdef = new_task(service);
        swprintf(xml, ARRAY_SIZE(xml), L"<Task version=\"1.2\" " TASK_NS L">%s</Task>", tests[i].xml);
        hr = ITaskDefinition_put_XmlText(taskdef, xml);
        todo_wine_if(tests[i].todo)
        ok(hr == tests[i].hr, "expected %#lx, got %#lx\n", tests[i].hr, hr);
        ITaskDefinition_Release(taskdef);
        winetest_pop_context();
    }

    for (i = 0; i < ARRAY_SIZE(principals); i++)
    {
        winetest_push_context("%s", wine_dbgstr_w(principals[i].xml));
        taskdef = new_task(service);
        swprintf(xml, ARRAY_SIZE(xml), L"<Task version=\"1.2\" " TASK_NS L"><Principals><Principal>%s</Principal></Principals>"
                 ONE_ACTION L"</Task>", principals[i].xml);
        hr = ITaskDefinition_put_XmlText(taskdef, xml);
        ok(hr == S_OK, "got %#lx\n", hr);
        hr = ITaskDefinition_get_Principal(taskdef, &principal);
        ok(hr == S_OK, "got %#lx\n", hr);
        logon = 0xdead;
        hr = IPrincipal_get_LogonType(principal, &logon);
        ok(hr == S_OK, "got %#lx\n", hr);
        ok(logon == principals[i].logon, "expected %u, got %u\n", principals[i].logon, logon);
        hr = IPrincipal_get_UserId(principal, &str);
        ok(hr == S_OK, "got %#lx\n", hr);
        if (principals[i].user) ok(str && !lstrcmpW(str, principals[i].user), "got %s\n", wine_dbgstr_w(str));
        else ok(!str, "got %s\n", wine_dbgstr_w(str));
        SysFreeString(str);
        IPrincipal_Release(principal);
        ITaskDefinition_Release(taskdef);
        winetest_pop_context();
    }

    /* the principal's values that a text cannot have */
    taskdef = new_task(service);
    hr = ITaskDefinition_get_Principal(taskdef, &principal);
    ok(hr == S_OK, "got %#lx\n", hr);
    hr = IPrincipal_put_LogonType(principal, TASK_LOGON_NONE);
    ok(hr == E_INVALIDARG, "got %#lx\n", hr);
    hr = IPrincipal_put_UserId(principal, (BSTR)L"u");
    ok(hr == S_OK, "got %#lx\n", hr);
    hr = IPrincipal_put_LogonType(principal, TASK_LOGON_GROUP);
    ok(hr == S_OK, "got %#lx\n", hr);
    hr = ITaskDefinition_get_XmlText(taskdef, &str);
    ok(FAILED(hr), "got %#lx\n", hr);
    hr = IPrincipal_put_LogonType(principal, TASK_LOGON_PASSWORD);
    ok(hr == S_OK, "got %#lx\n", hr);
    hr = IPrincipal_put_GroupId(principal, (BSTR)L"g");
    ok(hr == S_OK, "got %#lx\n", hr);
    hr = ITaskDefinition_get_XmlText(taskdef, &str);
    ok(FAILED(hr), "got %#lx\n", hr);
    IPrincipal_Release(principal);
    ITaskDefinition_Release(taskdef);

    /* a change that the text does not show: the logon type without a user */
    taskdef = new_task(service);
    hr = ITaskDefinition_put_XmlText(taskdef, (BSTR)weekly_xml);
    ok(hr == S_OK, "got %#lx\n", hr);
    hr = ITaskDefinition_get_Principal(taskdef, &principal);
    ok(hr == S_OK, "got %#lx\n", hr);
    hr = ITaskDefinition_get_XmlText(taskdef, &str);
    ok(hr == S_OK, "got %#lx\n", hr);
    SysFreeString(str);
    hr = IPrincipal_put_LogonType(principal, TASK_LOGON_PASSWORD);
    ok(hr == S_OK, "got %#lx\n", hr);
    IPrincipal_Release(principal);
    str = NULL;
    hr = ITaskDefinition_get_XmlText(taskdef, &str);
    todo_wine
    ok(hr == S_OK, "got %#lx\n", hr);
    SysFreeString(str);
    ITaskDefinition_Release(taskdef);

    /* a schedule that we do not have is not lost: its text stays, or there is an error */
    taskdef = new_task(service);
    hr = ITaskDefinition_put_XmlText(taskdef, (BSTR)weekly_xml);
    ok(hr == S_OK, "got %#lx\n", hr);
    hr = ITaskDefinition_get_XmlText(taskdef, &str);
    ok(hr == S_OK, "got %#lx\n", hr);
    ok(!!wcsstr(str, L"<WeeksInterval>2</WeeksInterval>"), "got %s\n", wine_dbgstr_w(str));
    SysFreeString(str);
    hr = ITaskDefinition_get_RegistrationInfo(taskdef, &info);
    ok(hr == S_OK, "got %#lx\n", hr);
    hr = IRegistrationInfo_put_Description(info, (BSTR)L"n");
    ok(hr == S_OK, "got %#lx\n", hr);
    IRegistrationInfo_Release(info);
    str = NULL;
    hr = ITaskDefinition_get_XmlText(taskdef, &str);
    todo_wine
    ok(hr == S_OK, "got %#lx\n", hr);
    if (hr == S_OK) ok(!!wcsstr(str, L"<WeeksInterval>2</WeeksInterval>"), "got %s\n", wine_dbgstr_w(str));
    SysFreeString(str);
    ITaskDefinition_Release(taskdef);

    ITaskService_Release(service);
}

static void test_collections(void)
{
    ITrigger *trigger, *trigger2;
    ITriggerCollection *triggers;
    IActionCollection *actions;
    ITaskDefinition *taskdef;
    IAction *action, *action2;
    TASK_TRIGGER_TYPE2 type;
    ITaskService *service;
    IDailyTrigger *daily;
    IEnumVARIANT *enumvar;
    VARIANT var, vars[3];
    IUnknown *unk;
    ULONG fetched;
    LONG count;
    HRESULT hr;
    BSTR str;

    hr = CoCreateInstance(&CLSID_TaskScheduler, NULL, CLSCTX_INPROC_SERVER, &IID_ITaskService, (void **)&service);
    ok(hr == S_OK, "CoCreateInstance error %#lx\n", hr);
    taskdef = new_task(service);

    hr = ITaskDefinition_get_Triggers(taskdef, &triggers);
    ok(hr == S_OK, "got %#lx\n", hr);
    hr = ITriggerCollection_Create(triggers, TASK_TRIGGER_DAILY, &trigger);
    ok(hr == S_OK, "got %#lx\n", hr);
    hr = ITrigger_QueryInterface(trigger, &IID_IDailyTrigger, (void **)&daily);
    ok(hr == S_OK, "got %#lx\n", hr);
    hr = IDailyTrigger_put_DaysInterval(daily, 0);
    ok(hr == E_INVALIDARG, "got %#lx\n", hr);
    IDailyTrigger_Release(daily);
    hr = ITriggerCollection_Create(triggers, TASK_TRIGGER_LOGON, &trigger2);
    ok(hr == S_OK, "got %#lx\n", hr);
    ITrigger_Release(trigger2);
    count = 0xdead;
    hr = ITriggerCollection_get_Count(triggers, &count);
    ok(hr == S_OK, "got %#lx\n", hr);
    ok(count == 2, "got %ld\n", count);

    hr = ITriggerCollection_get_Item(triggers, 0, &trigger2);
    ok(hr == E_INVALIDARG, "got %#lx\n", hr);
    hr = ITriggerCollection_get_Item(triggers, 3, &trigger2);
    ok(hr == E_FAIL, "got %#lx\n", hr);
    /* the objects are kept, not only their values */
    hr = ITriggerCollection_get_Item(triggers, 1, &trigger2);
    ok(hr == S_OK, "got %#lx\n", hr);
    hr = ITrigger_put_Id(trigger2, (BSTR)L"id");
    ok(hr == S_OK, "got %#lx\n", hr);
    ITrigger_Release(trigger2);
    hr = ITrigger_get_Id(trigger, &str);
    ok(hr == S_OK, "got %#lx\n", hr);
    ok(!lstrcmpW(str, L"id"), "got %s\n", wine_dbgstr_w(str));
    SysFreeString(str);
    ITrigger_Release(trigger);

    hr = ITriggerCollection_get__NewEnum(triggers, &unk);
    ok(hr == S_OK, "got %#lx\n", hr);
    hr = IUnknown_QueryInterface(unk, &IID_IEnumVARIANT, (void **)&enumvar);
    ok(hr == S_OK, "got %#lx\n", hr);
    IUnknown_Release(unk);
    fetched = 0xdead;
    hr = IEnumVARIANT_Next(enumvar, 3, vars, &fetched);
    ok(hr == S_FALSE, "got %#lx\n", hr);
    ok(fetched == 2, "got %lu\n", fetched);
    ok(V_VT(&vars[1]) == VT_DISPATCH, "got %u\n", V_VT(&vars[1]));
    hr = IDispatch_QueryInterface(V_DISPATCH(&vars[1]), &IID_ITrigger, (void **)&trigger);
    ok(hr == S_OK, "got %#lx\n", hr);
    hr = ITrigger_get_Type(trigger, &type);
    ok(hr == S_OK, "got %#lx\n", hr);
    ok(type == TASK_TRIGGER_LOGON, "got %u\n", type);
    ITrigger_Release(trigger);
    VariantClear(&vars[0]);
    VariantClear(&vars[1]);
    hr = IEnumVARIANT_Next(enumvar, 1, vars, &fetched);
    ok(hr == S_FALSE, "got %#lx\n", hr);
    hr = IEnumVARIANT_Reset(enumvar);
    ok(hr == S_OK, "got %#lx\n", hr);
    hr = IEnumVARIANT_Skip(enumvar, 1);
    ok(hr == S_OK, "got %#lx\n", hr);
    hr = IEnumVARIANT_Next(enumvar, 1, vars, &fetched);
    ok(hr == S_OK, "got %#lx\n", hr);
    ok(fetched == 1, "got %lu\n", fetched);
    VariantClear(&vars[0]);
    IEnumVARIANT_Release(enumvar);

    V_VT(&var) = VT_I4;
    V_I4(&var) = 0;
    hr = ITriggerCollection_Remove(triggers, var);
    ok(hr == E_INVALIDARG, "got %#lx\n", hr);
    V_I4(&var) = 3;
    hr = ITriggerCollection_Remove(triggers, var);
    ok(hr == E_INVALIDARG, "got %#lx\n", hr);
    V_VT(&var) = VT_BSTR;
    V_BSTR(&var) = SysAllocString(L"1");
    hr = ITriggerCollection_Remove(triggers, var);
    ok(hr == S_OK, "got %#lx\n", hr);
    VariantClear(&var);
    hr = ITriggerCollection_get_Item(triggers, 1, &trigger);
    ok(hr == S_OK, "got %#lx\n", hr);
    hr = ITrigger_get_Type(trigger, &type);
    ok(hr == S_OK, "got %#lx\n", hr);
    ok(type == TASK_TRIGGER_LOGON, "got %u\n", type);
    ITrigger_Release(trigger);
    hr = ITriggerCollection_Clear(triggers);
    ok(hr == S_OK, "got %#lx\n", hr);
    hr = ITriggerCollection_get_Count(triggers, &count);
    ok(hr == S_OK, "got %#lx\n", hr);
    ok(!count, "got %ld\n", count);
    ITriggerCollection_Release(triggers);

    hr = ITaskDefinition_get_Actions(taskdef, &actions);
    ok(hr == S_OK, "got %#lx\n", hr);
    hr = IActionCollection_Create(actions, 1, &action);
    ok(hr == E_INVALIDARG, "got %#lx\n", hr);
    hr = IActionCollection_Create(actions, TASK_ACTION_EXEC, &action);
    ok(hr == S_OK, "got %#lx\n", hr);
    IAction_Release(action);
    hr = IActionCollection_get_Count(actions, &count);
    ok(hr == S_OK, "got %#lx\n", hr);
    ok(count == 1, "got %ld\n", count);
    hr = IActionCollection_get_Item(actions, 0, &action2);
    ok(hr == E_INVALIDARG, "got %#lx\n", hr);
    hr = IActionCollection_get_Item(actions, 2, &action2);
    ok(hr == E_FAIL, "got %#lx\n", hr);
    hr = IActionCollection_get_Item(actions, 1, &action2);
    ok(hr == S_OK, "got %#lx\n", hr);
    IAction_Release(action2);
    V_VT(&var) = VT_I4;
    V_I4(&var) = 2;
    hr = IActionCollection_Remove(actions, var);
    ok(hr == E_INVALIDARG, "got %#lx\n", hr);
    V_I4(&var) = 1;
    hr = IActionCollection_Remove(actions, var);
    ok(hr == S_OK, "got %#lx\n", hr);
    hr = IActionCollection_get_Count(actions, &count);
    ok(hr == S_OK, "got %#lx\n", hr);
    ok(!count, "got %ld\n", count);
    IActionCollection_Release(actions);

    ITaskDefinition_Release(taskdef);
    ITaskService_Release(service);
}

/* PART is in the task's text; TODO_TRIGGER: its trigger is not among the objects */
static void check_stored_task(ITaskFolder *root, const WCHAR *name, const WCHAR *path, BOOL todo_trigger, const WCHAR *part)
{
    ITriggerCollection *triggers;
    IActionCollection *actions;
    ITaskDefinition *taskdef;
    IRegisteredTask *task;
    IExecAction *exec;
    IAction *action;
    LONG count = 0;
    HRESULT hr;
    BSTR str;

    hr = ITaskFolder_GetTask(root, (BSTR)name, &task);
    ok(hr == S_OK, "GetTask error %#lx\n", hr);
    if (hr != S_OK) return;
    str = NULL;
    hr = IRegisteredTask_get_Xml(task, &str);
    ok(hr == S_OK, "got %#lx\n", hr);
    ok(str && wcsstr(str, part), "%s is not in %s\n", wine_dbgstr_w(part), wine_dbgstr_w(str));
    SysFreeString(str);
    hr = IRegisteredTask_get_Definition(task, &taskdef);
    ok(hr == S_OK, "got %#lx\n", hr);
    hr = ITaskDefinition_get_Triggers(taskdef, &triggers);
    ok(hr == S_OK, "got %#lx\n", hr);
    hr = ITriggerCollection_get_Count(triggers, &count);
    todo_wine_if(todo_trigger)
    ok(hr == S_OK, "got %#lx\n", hr);
    if (hr == S_OK) ok(count == 1, "got %ld\n", count);
    ITriggerCollection_Release(triggers);
    hr = ITaskDefinition_get_Actions(taskdef, &actions);
    ok(hr == S_OK, "got %#lx\n", hr);
    hr = IActionCollection_get_Item(actions, 1, &action);
    ok(hr == S_OK, "got %#lx\n", hr);
    if (hr == S_OK)
    {
        hr = IAction_QueryInterface(action, &IID_IExecAction, (void **)&exec);
        ok(hr == S_OK, "got %#lx\n", hr);
        hr = IExecAction_get_Path(exec, &str);
        ok(hr == S_OK, "got %#lx\n", hr);
        ok(!lstrcmpW(str, path), "got %s\n", wine_dbgstr_w(str));
        SysFreeString(str);
        IExecAction_Release(exec);
        IAction_Release(action);
    }
    IActionCollection_Release(actions);
    ITaskDefinition_Release(taskdef);
    IRegisteredTask_Release(task);
}

/* the answers of Windows 11 to texts that something is wrong with */
static void test_wrong_texts(void)
{
#define TASK(attr, xml) L"<Task version=\"1.2\" " attr TASK_NS L">" xml L"</Task>"
#define DECLARATION L"<?xml version=\"1.0\" encoding=\"UTF-16\"?>"
#define TIME_TRIGGER(attr, xml) L"<Triggers><TimeTrigger" attr L">" xml START_TIME L"</TimeTrigger></Triggers>"
    static const struct
    {
        const WCHAR *xml;
        HRESULT hr;
        BOOL todo;
    }
    tests[] =
    {
        { L"\xfeff" DECLARATION TASK(L"", ONE_ACTION), S_OK },
        { L"\xfeff" TASK(L"", ONE_ACTION), S_OK },
        { L"\r\n" TASK(L"", ONE_ACTION), S_OK },
        { L"\xfeff\xfeff" TASK(L"", ONE_ACTION), SCHED_E_MALFORMEDXML },
        { L" " DECLARATION TASK(L"", ONE_ACTION), SCHED_E_MALFORMEDXML },
        { L"<?xml version=\"1.0\" encoding=\"UTF-8\"?>" TASK(L"", ONE_ACTION), SCHED_E_MALFORMEDXML, TRUE },
        /* attributes */
        { TASK(L"xmlns:a=\"urn:a\" ", ONE_ACTION), S_OK },
        { TASK(L"", L"<Settings xmlns:a=\"urn:a\"/>" ONE_ACTION), S_OK },
        { TASK(L"", L"<Settings " TASK_NS L"/>" ONE_ACTION), S_OK },
        { TASK(L"", L"<Settings xmlns=\"urn:a\"/>" ONE_ACTION), SCHED_E_NAMESPACE },
        { TASK(L"zz=\"1\" ", ONE_ACTION), SCHED_E_UNEXPECTEDNODE },
        { TASK(L"xml:lang=\"en\" ", ONE_ACTION), SCHED_E_UNEXPECTEDNODE },
        { TASK(L"xmlns:a=\"urn:a\" a:version=\"1\" ", ONE_ACTION), SCHED_E_NAMESPACE },
        { TASK(L"xmlns:a=\"urn:a\" a:b=\"1\" ", ONE_ACTION), SCHED_E_UNEXPECTEDNODE },
        { TASK(L"", L"<Settings zz=\"1\"/>" ONE_ACTION), SCHED_E_UNEXPECTEDNODE },
        { TASK(L"", L"<Settings><IdleSettings zz=\"1\"/></Settings>" ONE_ACTION), SCHED_E_UNEXPECTEDNODE },
        { TASK(L"", L"<RegistrationInfo zz=\"1\"/>" ONE_ACTION), SCHED_E_UNEXPECTEDNODE },
        { TASK(L"", L"<RegistrationInfo><Description zz=\"1\">a</Description></RegistrationInfo>" ONE_ACTION), SCHED_E_UNEXPECTEDNODE },
        { TASK(L"", L"<Triggers zz=\"1\"/>" ONE_ACTION), SCHED_E_UNEXPECTEDNODE },
        { TASK(L"", TIME_TRIGGER(L" zz=\"1\"", L"") ONE_ACTION), SCHED_E_UNEXPECTEDNODE },
        { TASK(L"", TIME_TRIGGER(L" id=\"1\"", L"") ONE_ACTION), S_OK },
        { TASK(L"", TIME_TRIGGER(L"", L"<Repetition zz=\"1\"><Interval>PT5M</Interval></Repetition>") ONE_ACTION), SCHED_E_UNEXPECTEDNODE },
        { TASK(L"", L"<Principals zz=\"1\"/>" ONE_ACTION), SCHED_E_UNEXPECTEDNODE },
        { TASK(L"", L"<Principals><Principal zz=\"1\"/></Principals>" ONE_ACTION), SCHED_E_UNEXPECTEDNODE },
        { TASK(L"", L"<Data zz=\"1\">a</Data>" ONE_ACTION), SCHED_E_UNEXPECTEDNODE },
        { TASK(L"", L"<Actions zz=\"1\"><Exec><Command>c</Command></Exec></Actions>"), SCHED_E_UNEXPECTEDNODE },
        { TASK(L"", L"<Actions><Exec zz=\"1\"><Command>c</Command></Exec></Actions>"), SCHED_E_UNEXPECTEDNODE },
        { TASK(L"", L"<Actions><Exec><Command zz=\"1\">c</Command></Exec></Actions>"), SCHED_E_UNEXPECTEDNODE },
        /* values that need each other */
        { TASK(L"", TIME_TRIGGER(L"", L"<Repetition><Interval>PT5M</Interval></Repetition>") ONE_ACTION), S_OK },
        { TASK(L"", TIME_TRIGGER(L"", L"<Repetition/>") ONE_ACTION), SCHED_E_MISSINGNODE },
        { TASK(L"", TIME_TRIGGER(L"", L"<Repetition><Duration>PT1H</Duration></Repetition>") ONE_ACTION), SCHED_E_MISSINGNODE },
        { TASK(L"", TIME_TRIGGER(L"", L"<Repetition><StopAtDurationEnd>true</StopAtDurationEnd></Repetition>") ONE_ACTION),
          SCHED_E_MISSINGNODE },
        { TASK(L"", TIME_TRIGGER(L"", L"<Repetition><Interval/><Duration>PT1H</Duration></Repetition>") ONE_ACTION), SCHED_E_INVALIDVALUE },
        { TASK(L"", L"<Settings><RestartOnFailure/></Settings>" ONE_ACTION), SCHED_E_MISSINGNODE },
        { TASK(L"", L"<Settings><RestartOnFailure><Count>3</Count></RestartOnFailure></Settings>" ONE_ACTION), SCHED_E_MISSINGNODE },
        { TASK(L"", L"<Settings><RestartOnFailure><Interval>PT5M</Interval></RestartOnFailure></Settings>" ONE_ACTION),
          SCHED_E_MISSINGNODE },
        { TASK(L"", L"<Actions/>"), SCHED_E_MISSINGNODE },
    };
    static const WCHAR bad_action[] =
        TASK(L"", L"<RegistrationInfo><Description>new</Description></RegistrationInfo><Actions><Bad/></Actions>");
    ITaskDefinition *taskdef;
    ITaskService *service;
    ITaskFolder *root;
    VARIANT v_null;
    HRESULT hr;
    BSTR str;
    int i;

    hr = CoCreateInstance(&CLSID_TaskScheduler, NULL, CLSCTX_INPROC_SERVER, &IID_ITaskService, (void **)&service);
    ok(hr == S_OK, "CoCreateInstance error %#lx\n", hr);

    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        winetest_push_context("%d", i);
        taskdef = new_task(service);
        hr = ITaskDefinition_put_XmlText(taskdef, (BSTR)tests[i].xml);
        todo_wine_if(tests[i].todo)
        ok(hr == tests[i].hr, "got %#lx for %s\n", hr, wine_dbgstr_w(tests[i].xml));
        if (hr == S_OK)
        {
            hr = ITaskDefinition_get_XmlText(taskdef, &str);
            ok(hr == S_OK, "got %#lx\n", hr);
            ok(!wcsncmp(str, L"<?xml", 5), "got %s\n", wine_dbgstr_w(str));
            SysFreeString(str);
        }
        ITaskDefinition_Release(taskdef);
        winetest_pop_context();
    }

    /* a definition without an action has a text, but is not registered; neither is what is left after an error */
    V_VT(&v_null) = VT_NULL;
    hr = ITaskService_Connect(service, v_null, v_null, v_null, v_null);
    ok(hr == S_OK, "Connect error %#lx\n", hr);
    hr = ITaskService_GetFolder(service, (BSTR)L"\\", &root);
    ok(hr == S_OK, "GetFolder error %#lx\n", hr);
    for (i = 0; i < 2; i++)
    {
        winetest_push_context("%d", i);
        taskdef = new_task(service);
        if (i)
        {
            add_action(taskdef, NULL, L"before", NULL, NULL);
            hr = ITaskDefinition_put_XmlText(taskdef, (BSTR)bad_action);
            ok(hr == SCHED_E_UNEXPECTEDNODE, "got %#lx\n", hr);
        }
        hr = ITaskDefinition_get_XmlText(taskdef, &str);
        ok(hr == S_OK, "got %#lx\n", hr);
        ok(!!wcsstr(str, L"<Actions />"), "got %s\n", wine_dbgstr_w(str));
        SysFreeString(str);
        hr = ITaskFolder_RegisterTaskDefinition(root, (BSTR)L"Wine", taskdef, TASK_VALIDATE_ONLY, v_null, v_null,
                                                TASK_LOGON_INTERACTIVE_TOKEN, v_null, NULL);
        ok(hr == SCHED_E_MISSINGNODE, "got %#lx\n", hr);
        ITaskDefinition_Release(taskdef);
        winetest_pop_context();
    }
    ITaskFolder_Release(root);
    ITaskService_Release(service);
#undef TIME_TRIGGER
#undef TASK
}

static void test_characters(void)
{
    static const struct
    {
        const WCHAR *value, *text, *attribute;
        HRESULT hr;
    }
    tests[] =
    {
        { L"a\rb", L"a\r\nb", L"a&#xD;b" },
        { L"a\nb", L"a\r\nb", L"a&#xA;b" },
        { L"a\r\nb", L"a\r\nb", L"a&#xD;&#xA;b" },
        { L"a\n\rb", L"a\r\n\r\nb", L"a&#xA;&#xD;b" },
        { L"a\tb", L"a\tb", L"a&#x9;b" },
        { L"  a  ", L"  a  ", L"  a  " },
        { L"a\xd83d\xde00", L"a\xd83d\xde00", L"a\xd83d\xde00" },
        { L"a\x01", NULL, NULL, 0xc00cee2b /* WC_E_XMLCHARACTER */ },
        { L"a\xfffe", NULL, NULL, 0xc00cee2b },
        { L"a\xd83d", NULL, NULL, 0xc00cef0c /* WR_E_INVALIDSURROGATEPAIR */ },
    };
    IRegistrationInfo *info;
    ITaskDefinition *taskdef;
    ITaskService *service;
    WCHAR expect[64];
    HRESULT hr;
    BSTR str;
    int i, j;

    hr = CoCreateInstance(&CLSID_TaskScheduler, NULL, CLSCTX_INPROC_SERVER, &IID_ITaskService, (void **)&service);
    ok(hr == S_OK, "CoCreateInstance error %#lx\n", hr);

    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        for (j = 0; j < 3; j++)
        {
            winetest_push_context("%d, %d", i, j);
            taskdef = new_task(service);
            add_action(taskdef, j == 0 ? tests[i].value : NULL, L"c", NULL, NULL);
            if (j == 1)
            {
                hr = ITaskDefinition_get_RegistrationInfo(taskdef, &info);
                ok(hr == S_OK, "got %#lx\n", hr);
                hr = IRegistrationInfo_put_Description(info, (BSTR)tests[i].value);
                ok(hr == S_OK, "got %#lx\n", hr);
                IRegistrationInfo_Release(info);
            }
            if (j == 2)
            {
                hr = ITaskDefinition_put_Data(taskdef, (BSTR)tests[i].value);
                ok(hr == S_OK, "got %#lx\n", hr);
            }
            str = NULL;
            hr = ITaskDefinition_get_XmlText(taskdef, &str);
            ok(hr == tests[i].hr, "got %#lx\n", hr);
            if (hr == S_OK)
            {
                swprintf(expect, ARRAY_SIZE(expect), j == 0 ? L"<Exec id=\"%s\">" : j == 1 ? L"<Description>%s</Description>" :
                         L"<Data><![CDATA[%s]]></Data>", j ? tests[i].text : tests[i].attribute);
                ok(!!wcsstr(str, expect), "%s is not in %s\n", wine_dbgstr_w(expect), wine_dbgstr_w(str));
            }
            SysFreeString(str);
            ITaskDefinition_Release(taskdef);
            winetest_pop_context();
        }
    }
    ITaskService_Release(service);
}

static void test_account_names(void)
{
    static const struct
    {
        const WCHAR *name;
        const WCHAR *sid;
    }
    tests[] =
    {
        { L"system", L"S-1-5-18" },
        { L"NT AUTHORITY\\SYSTEM", L"S-1-5-18" },
        { L"LocalService", L"S-1-5-19" },
        { L"NT AUTHORITY\\LOCAL SERVICE", L"S-1-5-19" },
        { L"NETWORK SERVICE", L"S-1-5-20" },
        { L"NT AUTHORITY\\NetworkService", L"S-1-5-20" },
        { L"LocalSystem" },
        { L".\\SYSTEM" },
        { L"XX\\SYSTEM" },
    };
    ITaskDefinition *taskdef;
    ITaskService *service;
    IPrincipal *principal;
    TASK_LOGON_TYPE logon;
    WCHAR xml[512];
    HRESULT hr;
    BSTR str;
    int i;

    hr = CoCreateInstance(&CLSID_TaskScheduler, NULL, CLSCTX_INPROC_SERVER, &IID_ITaskService, (void **)&service);
    ok(hr == S_OK, "CoCreateInstance error %#lx\n", hr);
    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        winetest_push_context("%s", wine_dbgstr_w(tests[i].name));
        swprintf(xml, ARRAY_SIZE(xml), L"<Task version=\"1.2\" " TASK_NS L"><Principals><Principal><UserId>%s</UserId></Principal>"
                 "</Principals>" ONE_ACTION L"</Task>", tests[i].name);
        taskdef = new_task(service);
        hr = ITaskDefinition_put_XmlText(taskdef, xml);
        ok(hr == S_OK, "got %#lx\n", hr);
        hr = ITaskDefinition_get_Principal(taskdef, &principal);
        ok(hr == S_OK, "got %#lx\n", hr);
        logon = 0;
        hr = IPrincipal_get_LogonType(principal, &logon);
        ok(hr == S_OK, "got %#lx\n", hr);
        ok(logon == (tests[i].sid ? TASK_LOGON_SERVICE_ACCOUNT : TASK_LOGON_INTERACTIVE_TOKEN), "got %d\n", logon);
        IPrincipal_Release(principal);
        hr = ITaskDefinition_get_XmlText(taskdef, &str);
        ok(hr == S_OK, "got %#lx\n", hr);
        ok(!!wcsstr(str, tests[i].sid ? tests[i].sid : tests[i].name), "got %s\n", wine_dbgstr_w(str));
        SysFreeString(str);
        ITaskDefinition_Release(taskdef);
        winetest_pop_context();
    }
    ITaskService_Release(service);
}

/* What was there and could not be shown must not come back after a program removed or replaced it. */
static void test_unsupported_parts(void)
{
    static const struct
    {
        const WCHAR *xml;
        const WCHAR *part;
        BOOL action;
    }
    tests[] =
    {
        { L"<Triggers><CalendarTrigger>" START_TIME L"<ScheduleByWeek><WeeksInterval>2</WeeksInterval><DaysOfWeek><Monday />"
          "</DaysOfWeek></ScheduleByWeek></CalendarTrigger></Triggers>" ONE_ACTION, L"WeeksInterval" },
        { L"<Triggers><BootTrigger/></Triggers>" ONE_ACTION, L"BootTrigger" },
        { L"<Actions><ComHandler><ClassId>{11111111-2222-3333-4444-555555555555}</ClassId></ComHandler></Actions>",
          L"ComHandler", TRUE },
    };
    ITriggerCollection *triggers;
    IActionCollection *actions;
    ITaskDefinition *taskdef, *other;
    ITaskService *service;
    IEnumVARIANT *enumvar;
    IUnknown *unk;
    ITrigger *trigger;
    IAction *action;
    WCHAR xml[1024];
    LONG count;
    HRESULT hr;
    BSTR str;
    int i, j;

    hr = CoCreateInstance(&CLSID_TaskScheduler, NULL, CLSCTX_INPROC_SERVER, &IID_ITaskService, (void **)&service);
    ok(hr == S_OK, "CoCreateInstance error %#lx\n", hr);

    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        winetest_push_context("%s", wine_dbgstr_w(tests[i].part));
        swprintf(xml, ARRAY_SIZE(xml), L"<Task version=\"1.2\" " TASK_NS L">%s</Task>", tests[i].xml);

        /* 0: as it is; 1: cleared; 2: another definition's empty collection; 3: put in another definition */
        for (j = 0; j < 4; j++)
        {
            winetest_push_context("%d", j);
            taskdef = new_task(service);
            other = new_task(service);
            hr = ITaskDefinition_put_XmlText(taskdef, xml);
            ok(hr == S_OK, "got %#lx\n", hr);

            if (tests[i].action)
            {
                hr = ITaskDefinition_get_Actions(j == 2 ? other : taskdef, &actions);
                ok(hr == S_OK, "got %#lx\n", hr);
                if (!j)
                {
                    count = 0;
                    hr = IActionCollection_get_Count(actions, &count);
                    todo_wine
                    ok(hr == S_OK && count == 1, "got %#lx, %ld\n", hr, count);
                    hr = IActionCollection_get_Item(actions, 1, &action);
                    todo_wine
                    ok(hr == S_OK, "got %#lx\n", hr);
                    if (hr == S_OK) IAction_Release(action);
                }
                if (j == 1)
                {
                    hr = IActionCollection_Clear(actions);
                    ok(hr == S_OK, "got %#lx\n", hr);
                    hr = IActionCollection_get_Count(actions, &count);
                    ok(hr == S_OK, "got %#lx\n", hr);
                    ok(!count, "got %ld\n", count);
                }
                if (j > 1) hr = ITaskDefinition_put_Actions(j == 2 ? taskdef : other, actions);
                ok(hr == S_OK || !j, "got %#lx\n", hr);
                IActionCollection_Release(actions);
            }
            else
            {
                hr = ITaskDefinition_get_Triggers(j == 2 ? other : taskdef, &triggers);
                ok(hr == S_OK, "got %#lx\n", hr);
                if (!j)
                {
                    count = 0;
                    hr = ITriggerCollection_get_Count(triggers, &count);
                    todo_wine
                    ok(hr == S_OK && count == 1, "got %#lx, %ld\n", hr, count);
                    hr = ITriggerCollection_get_Item(triggers, 1, &trigger);
                    todo_wine
                    ok(hr == S_OK, "got %#lx\n", hr);
                    if (hr == S_OK) ITrigger_Release(trigger);
                    hr = ITriggerCollection_get__NewEnum(triggers, &unk);
                    todo_wine
                    ok(hr == S_OK, "got %#lx\n", hr);
                    if (hr == S_OK)
                    {
                        hr = IUnknown_QueryInterface(unk, &IID_IEnumVARIANT, (void **)&enumvar);
                        ok(hr == S_OK, "got %#lx\n", hr);
                        IEnumVARIANT_Release(enumvar);
                        IUnknown_Release(unk);
                    }
                }
                if (j == 1)
                {
                    hr = ITriggerCollection_Clear(triggers);
                    ok(hr == S_OK, "got %#lx\n", hr);
                    hr = ITriggerCollection_get_Count(triggers, &count);
                    ok(hr == S_OK, "got %#lx\n", hr);
                    ok(!count, "got %ld\n", count);
                }
                if (j > 1) hr = ITaskDefinition_put_Triggers(j == 2 ? taskdef : other, triggers);
                ok(hr == S_OK || !j, "got %#lx\n", hr);
                ITriggerCollection_Release(triggers);
            }

            str = NULL;
            hr = ITaskDefinition_get_XmlText(j == 3 ? other : taskdef, &str);
            todo_wine_if(j)
            ok(hr == S_OK, "got %#lx\n", hr);
            if (hr == S_OK)
            {
                if (j == 1 || j == 2) ok(!wcsstr(str, tests[i].part), "it is still in %s\n", wine_dbgstr_w(str));
                else ok(!!wcsstr(str, tests[i].part), "it is not in %s\n", wine_dbgstr_w(str));
            }
            SysFreeString(str);
            ITaskDefinition_Release(other);
            ITaskDefinition_Release(taskdef);
            winetest_pop_context();
        }
        winetest_pop_context();
    }
    ITaskService_Release(service);
}

/* A registered task is what the program registered, also where its text has parts that the objects do not have. */
static void test_stored_task(void)
{
    static WCHAR bslash[] = L"\\", name[] = L"Wine stored task";
    static WCHAR no_action_xml[] = L"<Task version=\"1.2\" " TASK_NS L"/>";
    ITriggerCollection *triggers;
    ITaskDefinition *taskdef;
    ITaskService *service;
    IRegisteredTask *task;
    ITrigger *trigger;
    ITaskFolder *root;
    VARIANT v_null;
    HRESULT hr;
    BSTR str;

    hr = CoCreateInstance(&CLSID_TaskScheduler, NULL, CLSCTX_INPROC_SERVER, &IID_ITaskService, (void **)&service);
    ok(hr == S_OK, "CoCreateInstance error %#lx\n", hr);
    V_VT(&v_null) = VT_NULL;
    hr = ITaskService_Connect(service, v_null, v_null, v_null, v_null);
    ok(hr == S_OK, "Connect error %#lx\n", hr);
    hr = ITaskService_GetFolder(service, bslash, &root);
    ok(hr == S_OK, "GetFolder error %#lx\n", hr);

    /* (nothing ever runs: the only trigger is switched off, or in the past with its next time unused) */
    taskdef = new_task(service);
    hr = ITaskDefinition_get_Triggers(taskdef, &triggers);
    ok(hr == S_OK, "got %#lx\n", hr);
    hr = ITriggerCollection_Create(triggers, TASK_TRIGGER_REGISTRATION, &trigger);
    ok(hr == S_OK, "got %#lx\n", hr);
    ITrigger_put_Enabled(trigger, VARIANT_FALSE);
    ITrigger_Release(trigger);
    ITriggerCollection_Release(triggers);
    add_action(taskdef, NULL, L"wine_test_a.exe", L"\"x\" & <y>", NULL);
    hr = ITaskFolder_RegisterTaskDefinition(root, name, taskdef, TASK_CREATE_OR_UPDATE, v_null, v_null,
                                            TASK_LOGON_INTERACTIVE_TOKEN, v_null, &task);
    ok(hr == S_OK || broken(hr == E_ACCESSDENIED), "got %#lx\n", hr);
    ITaskDefinition_Release(taskdef);
    if (hr != S_OK)
    {
        win_skip("no access to the tasks\n");
        ITaskFolder_Release(root);
        ITaskService_Release(service);
        return;
    }
    IRegisteredTask_Release(task);
    check_stored_task(root, name, L"wine_test_a.exe", FALSE, L"<Arguments>\"x\" &amp; &lt;y&gt;</Arguments>");

    hr = ITaskFolder_RegisterTask(root, name, (BSTR)weekly_xml, TASK_CREATE_OR_UPDATE, v_null, v_null,
                                  TASK_LOGON_INTERACTIVE_TOKEN, v_null, &task);
    ok(hr == S_OK, "got %#lx\n", hr);
    if (hr == S_OK) IRegisteredTask_Release(task);
    check_stored_task(root, name, L"c", TRUE, L"<WeeksInterval>2</WeeksInterval>");

    /* a text as it is in an exported file; and again what was opened, unchanged */
    hr = ITaskFolder_RegisterTask(root, (BSTR)L"Wine stored task 2", (BSTR)L"\xfeff" DECLARATION L"\r\n<Task version=\"1.2\" "
                                  TASK_NS L">" ONE_ACTION L"</Task>", TASK_CREATE_OR_UPDATE, v_null, v_null,
                                  TASK_LOGON_INTERACTIVE_TOKEN, v_null, &task);
    ok(hr == S_OK, "got %#lx\n", hr);
    if (hr == S_OK) IRegisteredTask_Release(task);
    hr = ITaskFolder_GetTask(root, (BSTR)L"Wine stored task 2", &task);
    ok(hr == S_OK, "got %#lx\n", hr);
    if (hr == S_OK)
    {
        hr = IRegisteredTask_get_Definition(task, &taskdef);
        ok(hr == S_OK, "got %#lx\n", hr);
        IRegisteredTask_Release(task);
        hr = ITaskFolder_RegisterTaskDefinition(root, (BSTR)L"Wine stored task 2", taskdef, TASK_CREATE_OR_UPDATE, v_null, v_null,
                                                TASK_LOGON_INTERACTIVE_TOKEN, v_null, &task);
        ok(hr == S_OK, "got %#lx\n", hr);
        if (hr == S_OK) IRegisteredTask_Release(task);
        ITaskDefinition_Release(taskdef);
        hr = ITaskFolder_GetTask(root, (BSTR)L"Wine stored task 2", &task);
        ok(hr == S_OK, "got %#lx\n", hr);
        if (hr == S_OK) IRegisteredTask_Release(task);
    }
    hr = ITaskFolder_DeleteTask(root, (BSTR)L"Wine stored task 2", 0);
    ok(hr == S_OK, "got %#lx\n", hr);

    /* registered again without its trigger: not with the text that still has it */
    hr = ITaskFolder_GetTask(root, name, &task);
    ok(hr == S_OK, "got %#lx\n", hr);
    hr = IRegisteredTask_get_Definition(task, &taskdef);
    ok(hr == S_OK, "got %#lx\n", hr);
    IRegisteredTask_Release(task);
    hr = ITaskDefinition_get_Triggers(taskdef, &triggers);
    ok(hr == S_OK, "got %#lx\n", hr);
    hr = ITriggerCollection_Clear(triggers);
    ok(hr == S_OK, "got %#lx\n", hr);
    ITriggerCollection_Release(triggers);
    hr = ITaskFolder_RegisterTaskDefinition(root, (BSTR)L"Wine stored task 2", taskdef, TASK_CREATE_OR_UPDATE, v_null, v_null,
                                            TASK_LOGON_INTERACTIVE_TOKEN, v_null, &task);
    todo_wine
    ok(hr == S_OK, "got %#lx\n", hr);
    if (hr == S_OK)
    {
        hr = IRegisteredTask_get_Xml(task, &str);
        ok(hr == S_OK, "got %#lx\n", hr);
        ok(!wcsstr(str, L"WeeksInterval"), "got %s\n", wine_dbgstr_w(str));
        SysFreeString(str);
        IRegisteredTask_Release(task);
        ITaskFolder_DeleteTask(root, (BSTR)L"Wine stored task 2", 0);
    }
    else
    {
        hr = ITaskFolder_GetTask(root, (BSTR)L"Wine stored task 2", &task);
        ok(hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND), "got %#lx\n", hr);
    }
    ITaskDefinition_Release(taskdef);

    /* one without an action is refused, and the one before it stays */
    hr = ITaskFolder_RegisterTask(root, name, no_action_xml, TASK_CREATE_OR_UPDATE, v_null, v_null,
                                  TASK_LOGON_INTERACTIVE_TOKEN, v_null, &task);
    ok(hr == SCHED_E_MISSINGNODE, "got %#lx\n", hr);
    check_stored_task(root, name, L"c", TRUE, L"<WeeksInterval>2</WeeksInterval>");

    hr = ITaskFolder_DeleteTask(root, name, 0);
    ok(hr == S_OK, "DeleteTask error %#lx\n", hr);
    ITaskFolder_Release(root);
    ITaskService_Release(service);
}

START_TEST(scheduler)
{
    OleInitialize(NULL);

    test_Connect();
    test_GetFolder();
    test_FolderCollection();
    test_GetTask();
    test_TaskDefinition();
    test_xml_text();
    test_collections();
    test_wrong_texts();
    test_characters();
    test_account_names();
    test_unsupported_parts();
    test_stored_task();
    test_get_Count_and_Item();

    OleUninitialize();
}

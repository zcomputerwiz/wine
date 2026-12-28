/*
 * Copyright 2018 Nikolay Sivov for CodeWeavers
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

#include <windows.h>
#include "initguid.h"
#include "objidl.h"
#include "objbase.h"
#include "shlwapi.h"
#include "winternl.h"
#include "appmodel.h"
#include "lmcons.h"
#include "lmerr.h"
#include "lmjoin.h"
#include "lmapibuf.h"
#include "featurestagingapi.h"
#include "winstring.h"
#include "roapi.h"
#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Storage_Streams
#include "windows.storage.streams.h"
#include "robuffer.h"
#include "shcore.h"

#include "wine/test.h"

static HRESULT (WINAPI *pSetCurrentProcessExplicitAppUserModelID)(const WCHAR *);
static HRESULT (WINAPI *pGetCurrentProcessExplicitAppUserModelID)(WCHAR **);
static HRESULT (WINAPI *pGetProcessReference)(IUnknown **);
static void (WINAPI *pSetProcessReference)(IUnknown *);
static HRESULT (WINAPI *pSHGetInstanceExplorer)(IUnknown **);
static int (WINAPI *pSHUnicodeToAnsi)(const WCHAR *, char *, int);
static int (WINAPI *pSHAnsiToUnicode)(const char *, WCHAR *, int);
static int (WINAPI *pSHAnsiToAnsi)(const char *, char *, int);
static int (WINAPI *pSHUnicodeToUnicode)(const WCHAR *, WCHAR *, int);
static HKEY (WINAPI *pSHRegDuplicateHKey)(HKEY);
static DWORD (WINAPI *pSHDeleteKeyA)(HKEY, const char *);
static DWORD (WINAPI *pSHGetValueA)(HKEY, const char *, const char *, DWORD *, void *, DWORD *);
static LSTATUS (WINAPI *pSHRegGetValueA)(HKEY, const char *, const char *, SRRF, DWORD *, void *, DWORD *);
static DWORD (WINAPI *pSHQueryValueExA)(HKEY, const char *, DWORD *, DWORD *, void *buff, DWORD *buff_len);
static DWORD (WINAPI *pSHRegGetPathA)(HKEY, const char *, const char *, char *, DWORD);
static DWORD (WINAPI *pSHCopyKeyA)(HKEY, const char *, HKEY, DWORD);
static HRESULT (WINAPI *pSHCreateStreamOnFileA)(const char *path, DWORD mode, IStream **stream);
static HRESULT (WINAPI *pIStream_Size)(IStream *stream, ULARGE_INTEGER *size);
static HRESULT (WINAPI *pCreateRandomAccessStreamOverStream)(IStream *, BSOS_OPTIONS, REFIID, void **);
static HRESULT (WINAPI *pCreateStreamOverRandomAccessStream)(IUnknown *, REFIID, void **);
static IStream * (WINAPI *pSHCreateMemStream)(const BYTE *, UINT);

/* Keys used for testing */
#define REG_TEST_KEY        "Software\\Wine\\Test"
#define REG_CURRENT_VERSION "Software\\Microsoft\\Windows\\CurrentVersion\\explorer"

static const char test_path1[] = "%LONGSYSTEMVAR%\\subdir1";
static const char test_path2[] = "%FOO%\\subdir1";

static const char * test_envvar1 = "bar";
static const char * test_envvar2 = "ImARatherLongButIndeedNeededString";
static char test_exp_path1[MAX_PATH];
static char test_exp_path2[MAX_PATH];
static DWORD exp_len2;
static const char * initial_buffer ="0123456789";

static void init(HMODULE hshcore)
{
#define X(f) p##f = (void*)GetProcAddress(hshcore, #f)
    X(SetCurrentProcessExplicitAppUserModelID);
    X(GetCurrentProcessExplicitAppUserModelID);
    X(GetProcessReference);
    X(SetProcessReference);
    X(SHUnicodeToAnsi);
    X(SHAnsiToUnicode);
    X(SHAnsiToAnsi);
    X(SHUnicodeToUnicode);
    X(SHRegDuplicateHKey);
    X(SHDeleteKeyA);
    X(SHGetValueA);
    X(SHRegGetValueA);
    X(SHQueryValueExA);
    X(SHRegGetPathA);
    X(SHCopyKeyA);
    X(SHCreateStreamOnFileA);
    X(IStream_Size);
    X(CreateRandomAccessStreamOverStream);
    X(CreateStreamOverRandomAccessStream);
    X(SHCreateMemStream);
#undef X
}

static HRESULT WINAPI unk_QI(IUnknown *iface, REFIID riid, void **obj)
{
    if (IsEqualIID(riid, &IID_IUnknown))
    {
        *obj = iface;
        IUnknown_AddRef(iface);
        return S_OK;
    }

    *obj = NULL;
    return E_NOINTERFACE;
}

struct test_unk
{
    IUnknown IUnknown_iface;
    LONG refcount;
};

static struct test_unk *impl_from_IUnknown(IUnknown *iface)
{
    return CONTAINING_RECORD(iface, struct test_unk, IUnknown_iface);
}

static ULONG WINAPI unk_AddRef(IUnknown *iface)
{
    struct test_unk *obj = impl_from_IUnknown(iface);
    return InterlockedIncrement(&obj->refcount);
}

static ULONG WINAPI unk_Release(IUnknown *iface)
{
    struct test_unk *obj = impl_from_IUnknown(iface);
    return InterlockedDecrement(&obj->refcount);
}

static const IUnknownVtbl testunkvtbl =
{
    unk_QI,
    unk_AddRef,
    unk_Release,
};

static void test_unk_init(struct test_unk *testunk)
{
    testunk->IUnknown_iface.lpVtbl = &testunkvtbl;
    testunk->refcount = 1;
}

static void test_process_reference(void)
{
    struct test_unk test_unk, test_unk2;
    IUnknown *obj;
    HMODULE hmod;
    HRESULT hr;

    obj = (void *)0xdeadbeef;
    hr = pGetProcessReference(&obj);
    ok(hr == E_FAIL, "Unexpected hr %#lx.\n", hr);
    ok(obj == NULL, "Unexpected pointer.\n");

    test_unk_init(&test_unk);
    test_unk_init(&test_unk2);

    pSetProcessReference(&test_unk.IUnknown_iface);
    ok(test_unk.refcount == 1, "Unexpected refcount %lu.\n", test_unk.refcount);
    pSetProcessReference(&test_unk2.IUnknown_iface);
    ok(test_unk.refcount == 1, "Unexpected refcount %lu.\n", test_unk.refcount);
    ok(test_unk2.refcount == 1, "Unexpected refcount %lu.\n", test_unk2.refcount);

    hr = pGetProcessReference(&obj);
    ok(hr == S_OK, "Failed to get reference, hr %#lx.\n", hr);
    ok(obj == &test_unk2.IUnknown_iface, "Unexpected pointer.\n");
    ok(test_unk2.refcount == 2, "Unexpected refcount %lu.\n", test_unk2.refcount);

    hmod = LoadLibraryA("shell32.dll");

    pSHGetInstanceExplorer = (void *)GetProcAddress(hmod, "SHGetInstanceExplorer");
    hr = pSHGetInstanceExplorer(&obj);
    ok(hr == S_OK, "Failed to get reference, hr %#lx.\n", hr);
    ok(obj == &test_unk2.IUnknown_iface, "Unexpected pointer.\n");
    ok(test_unk2.refcount == 3, "Unexpected refcount %lu.\n", test_unk2.refcount);
}

static void test_SHUnicodeToAnsi(void)
{
    char buff[16];
    int ret;

    ret = pSHUnicodeToAnsi(NULL, NULL, 0);
    ok(ret == 0, "Unexpected return value %d.\n", ret);

    strcpy(buff, "abc");
    ret = pSHUnicodeToAnsi(NULL, buff, 2);
    ok(ret == 1, "Unexpected return value %d.\n", ret);
    ok(buff[0] == 0 && buff[1] == 'b', "Unexpected buffer contents.\n");

    buff[0] = 1;
    ret = pSHUnicodeToAnsi(NULL, buff, 0);
    ok(ret == 0, "Unexpected return value %d.\n", ret);
    ok(buff[0] == 1, "Unexpected buffer contents.\n");

    buff[0] = 1;
    strcpy(buff, "test");
    ret = pSHUnicodeToAnsi(L"", buff, 1);
    ok(ret == 1, "Unexpected return value %d.\n", ret);
    ok(*buff == 0, "Unexpected buffer contents.\n");

    buff[0] = 1;
    ret = pSHUnicodeToAnsi(L"test", buff, 0);
    ok(ret == 0, "Unexpected return value %d.\n", ret);
    ok(buff[0] == 1, "Unexpected buffer contents.\n");

    buff[0] = 1;
    ret = pSHUnicodeToAnsi(L"test", buff, 1);
    ok(ret == 1, "Unexpected return value %d.\n", ret);
    ok(*buff == 0, "Unexpected buffer contents.\n");

    ret = pSHUnicodeToAnsi(L"test", buff, 16);
    ok(ret == 5, "Unexpected return value %d.\n", ret);
    ok(!strcmp(buff, "test"), "Unexpected buffer contents.\n");

    ret = pSHUnicodeToAnsi(L"test", buff, 2);
    ok(ret == 2, "Unexpected return value %d.\n", ret);
    ok(!strcmp(buff, "t"), "Unexpected buffer contents.\n");
}

static void test_SHAnsiToUnicode(void)
{
    WCHAR buffW[16];
    int ret;

    ret = pSHAnsiToUnicode(NULL, NULL, 0);
    ok(ret == 0, "Unexpected return value %d.\n", ret);

    buffW[0] = 1;
    buffW[1] = 2;
    ret = pSHAnsiToUnicode(NULL, buffW, 2);
    ok(ret == 1, "Unexpected return value %d.\n", ret);
    ok(buffW[0] == 0 && buffW[1] == 2, "Unexpected buffer contents.\n");

    buffW[0] = 1;
    ret = pSHAnsiToUnicode(NULL, buffW, 0);
    ok(ret == 0, "Unexpected return value %d.\n", ret);
    ok(buffW[0] == 1, "Unexpected buffer contents.\n");

    buffW[0] = 1;
    ret = pSHAnsiToUnicode("", buffW, 1);
    ok(ret == 1, "Unexpected return value %d.\n", ret);
    ok(*buffW == 0, "Unexpected buffer contents.\n");

    buffW[0] = 1;
    ret = pSHAnsiToUnicode("test", buffW, 0);
    ok(ret == 0, "Unexpected return value %d.\n", ret);
    ok(buffW[0] == 1, "Unexpected buffer contents.\n");

    buffW[0] = 1;
    ret = pSHAnsiToUnicode("test", buffW, 1);
    ok(ret == 1, "Unexpected return value %d.\n", ret);
    ok(*buffW == 0, "Unexpected buffer contents.\n");

    ret = pSHAnsiToUnicode("test", buffW, 16);
    ok(ret == 5, "Unexpected return value %d.\n", ret);
    ok(!lstrcmpW(buffW, L"test"), "Unexpected buffer contents.\n");

    ret = pSHAnsiToUnicode("test", buffW, 2);
    ok(ret == 2, "Unexpected return value %d.\n", ret);
    ok(buffW[0] == 't' && buffW[1] == 0, "Unexpected buffer contents.\n");
}

static void test_SHAnsiToAnsi(void)
{
    char buff[16];
    int ret;

    ret = pSHAnsiToAnsi(NULL, NULL, 0);
    ok(ret == 0, "Unexpected return value %d.\n", ret);

    strcpy(buff, "abcdefghijklm");
    ret = pSHAnsiToAnsi("test", buff, 3);
    ok(ret == 0, "Unexpected return value %d.\n", ret);
    ok(!strcmp(buff, "te"), "Unexpected buffer contents.\n");
    ok(buff[3] == 'd', "Unexpected buffer contents.\n");

    strcpy(buff, "abcdefghijklm");
    ret = pSHAnsiToAnsi("", buff, 3);
    ok(ret == 1, "Unexpected return value %d.\n", ret);
    ok(!*buff, "Unexpected buffer contents.\n");
    ok(buff[3] == 'd', "Unexpected buffer contents.\n");

    strcpy(buff, "abcdefghijklm");
    ret = pSHAnsiToAnsi("test", buff, 4);
    ok(ret == 0, "Unexpected return value %d.\n", ret);
    ok(!strcmp(buff, "tes"), "Unexpected buffer contents.\n");
    ok(buff[4] == 'e', "Unexpected buffer contents.\n");

    strcpy(buff, "abcdefghijklm");
    ret = pSHAnsiToAnsi("test", buff, 5);
    ok(ret == 5, "Unexpected return value %d.\n", ret);
    ok(!strcmp(buff, "test"), "Unexpected buffer contents.\n");
    ok(buff[5] == 'f', "Unexpected buffer contents.\n");

    strcpy(buff, "abcdefghijklm");
    ret = pSHAnsiToAnsi("test", buff, 6);
    ok(ret == 5, "Unexpected return value %d.\n", ret);
    ok(!strcmp(buff, "test"), "Unexpected buffer contents.\n");
    ok(buff[5] == 'f', "Unexpected buffer contents.\n");
}

static void test_SHUnicodeToUnicode(void)
{
    WCHAR buff[16];
    int ret;

    ret = pSHUnicodeToUnicode(NULL, NULL, 0);
    ok(ret == 0, "Unexpected return value %d.\n", ret);

    lstrcpyW(buff, L"abcdefghiklm");
    ret = pSHUnicodeToUnicode(L"test", buff, 3);
    ok(ret == 0, "Unexpected return value %d.\n", ret);
    ok(!memcmp(buff, L"test", 2 * sizeof(WCHAR)) && !buff[2], "Unexpected buffer contents.\n");
    ok(buff[3] == 'd', "Unexpected buffer contents.\n");

    lstrcpyW(buff, L"abcdefghiklm");
    ret = pSHUnicodeToUnicode(L"", buff, 3);
    ok(ret == 1, "Unexpected return value %d.\n", ret);
    ok(!*buff, "Unexpected buffer contents.\n");
    ok(buff[3] == 'd', "Unexpected buffer contents.\n");

    lstrcpyW(buff, L"abcdefghiklm");
    ret = pSHUnicodeToUnicode(L"test", buff, 4);
    ok(ret == 0, "Unexpected return value %d.\n", ret);
    ok(!memcmp(buff, L"test", 3 * sizeof(WCHAR)) && !buff[3], "Unexpected buffer contents.\n");
    ok(buff[4] == 'e', "Unexpected buffer contents.\n");

    lstrcpyW(buff, L"abcdefghiklm");
    ret = pSHUnicodeToUnicode(L"test", buff, 5);
    ok(ret == 5, "Unexpected return value %d.\n", ret);
    ok(!lstrcmpW(buff, L"test"), "Unexpected buffer contents.\n");
    ok(buff[5] == 'f', "Unexpected buffer contents.\n");

    lstrcpyW(buff, L"abcdefghiklm");
    ret = pSHUnicodeToUnicode(L"test", buff, 6);
    ok(ret == 5, "Unexpected return value %d.\n", ret);
    ok(!lstrcmpW(buff, L"test"), "Unexpected buffer contents.\n");
    ok(buff[5] == 'f', "Unexpected buffer contents.\n");
}

static void test_SHRegDuplicateHKey(void)
{
    HKEY hkey, hkey2;
    DWORD ret;

    ret = RegCreateKeyA(HKEY_CURRENT_USER, "Software\\Wine\\Test", &hkey);
    ok(!ret, "Failed to create test key, ret %ld.\n", ret);

    hkey2 = pSHRegDuplicateHKey(hkey);
    ok(hkey2 != NULL && hkey2 != hkey, "Unexpected duplicate key.\n");

    RegCloseKey(hkey2);
    RegCloseKey(hkey);

    RegDeleteKeyA(HKEY_CURRENT_USER, "Software\\Wine\\Test");
}

static void test_SHDeleteKey(void)
{
    HKEY hkey, hkey2;
    DWORD ret;

    ret = RegCreateKeyA(HKEY_CURRENT_USER, "Software\\Wine\\Test", &hkey);
    ok(!ret, "Failed to create test key, %ld.\n", ret);

    ret = RegCreateKeyA(hkey, "delete_key", &hkey2);
    ok(!ret, "Failed to create test key, %ld.\n", ret);
    RegCloseKey(hkey2);

    ret = RegDeleteKeyA(HKEY_CURRENT_USER, "Software\\Wine\\Test");
    ok(ret == ERROR_ACCESS_DENIED, "Unexpected return value %ld.\n", ret);

    ret = pSHDeleteKeyA(HKEY_CURRENT_USER, "Software\\Wine\\Test");
    ok(!ret, "Unexpected retval %lu.\n", ret);

    ret = RegCloseKey(hkey);
    ok(!ret, "Unexpected retval %lu.\n", ret);
}

static HKEY create_test_entries(void)
{
    HKEY hKey;
    DWORD ret;

    SetEnvironmentVariableA("LONGSYSTEMVAR", test_envvar1);
    SetEnvironmentVariableA("FOO", test_envvar2);

    ret = RegCreateKeyA(HKEY_CURRENT_USER, REG_TEST_KEY, &hKey);
    ok(!ret, "Unexpected retval %lu.\n", ret);

    if (hKey)
    {
        ok(!RegSetValueExA(hKey, "Test1", 0, REG_EXPAND_SZ, (BYTE *)test_path1, strlen(test_path1)+1), "RegSetValueExA failed\n");
        ok(!RegSetValueExA(hKey, "Test2", 0, REG_SZ, (BYTE *)test_path1, strlen(test_path1)+1), "RegSetValueExA failed\n");
        ok(!RegSetValueExA(hKey, "Test3", 0, REG_EXPAND_SZ, (BYTE *)test_path2, strlen(test_path2)+1), "RegSetValueExA failed\n");
    }

    ExpandEnvironmentStringsA(test_path1, test_exp_path1, sizeof(test_exp_path1));
    ExpandEnvironmentStringsA(test_path2, test_exp_path2, sizeof(test_exp_path2));

    exp_len2 = strlen(test_path2) - strlen("%FOO%") + strlen(test_envvar2) + 1;

    return hKey;
}

/* delete key and all its subkeys */
static DWORD delete_key( HKEY hkey, LPCSTR parent, LPCSTR keyname )
{
    HKEY parentKey;
    DWORD ret;

    RegCloseKey(hkey);

    /* open the parent of the key to close */
    ret = RegOpenKeyExA( HKEY_CURRENT_USER, parent, 0, KEY_ALL_ACCESS, &parentKey);
    if (ret != ERROR_SUCCESS)
        return ret;

    ret = pSHDeleteKeyA( parentKey, keyname );
    RegCloseKey(parentKey);

    return ret;
}

static void test_SHGetValue(void)
{
    DWORD size;
    DWORD type;
    DWORD ret;
    char buf[MAX_PATH];

    HKEY hkey = create_test_entries();

    strcpy(buf, initial_buffer);
    size = MAX_PATH;
    type = -1;
    ret = pSHGetValueA(HKEY_CURRENT_USER, REG_TEST_KEY, "Test1", &type, buf, &size);
    ok(!ret, "Failed to get value, ret %lu.\n", ret);

    ok(!strcmp(test_exp_path1, buf), "Unexpected value %s.\n", buf);
    ok(type == REG_SZ, "Unexpected type %ld.\n", type);

    strcpy(buf, initial_buffer);
    size = MAX_PATH;
    type = -1;
    ret = pSHGetValueA(HKEY_CURRENT_USER, REG_TEST_KEY, "Test2", &type, buf, &size);
    ok(!ret, "Failed to get value, ret %lu.\n", ret);
    ok(!strcmp(test_path1, buf), "Unexpected value %s.\n", buf);
    ok(type == REG_SZ, "Unexpected type %ld.\n", type);

    delete_key(hkey, "Software\\Wine", "Test");
}

static void test_SHRegGetValue(void)
{
    LSTATUS ret;
    DWORD size, type;
    char data[MAX_PATH];

    HKEY hkey = create_test_entries();

    size = MAX_PATH;
    ret = pSHRegGetValueA(HKEY_CURRENT_USER, REG_TEST_KEY, "Test1", SRRF_RT_REG_EXPAND_SZ, &type, data, &size);
    ok(ret == ERROR_INVALID_PARAMETER, "Unexpected retval %lu.\n", ret);

    size = MAX_PATH;
    ret = pSHRegGetValueA(HKEY_CURRENT_USER, REG_TEST_KEY, "Test1", SRRF_RT_REG_SZ, &type, data, &size);
    ok(!ret, "Unexpected retval %lu.\n", ret);
    ok(!strcmp(data, test_exp_path1), "data = %s, expected %s\n", data, test_exp_path1);
    ok(type == REG_SZ, "Unexpected type %ld.\n", type);

    size = MAX_PATH;
    ret = pSHRegGetValueA(HKEY_CURRENT_USER, REG_TEST_KEY, "Test1", SRRF_RT_REG_DWORD, &type, data, &size);
    ok(ret == ERROR_UNSUPPORTED_TYPE, "Unexpected retval %lu.\n", ret);

    size = MAX_PATH;
    ret = pSHRegGetValueA(HKEY_CURRENT_USER, REG_TEST_KEY, "Test2", SRRF_RT_REG_EXPAND_SZ, &type, data, &size);
    ok(ret == ERROR_INVALID_PARAMETER, "Unexpected retval %lu.\n", ret);

    size = MAX_PATH;
    ret = pSHRegGetValueA(HKEY_CURRENT_USER, REG_TEST_KEY, "Test2", SRRF_RT_REG_SZ, &type, data, &size);
    ok(!ret, "Unexpected retval %lu.\n", ret);
    ok(!strcmp(data, test_path1), "data = %s, expected %s\n", data, test_path1);
    ok(type == REG_SZ, "Unexpected type %ld.\n", type);

    size = MAX_PATH;
    ret = pSHRegGetValueA(HKEY_CURRENT_USER, REG_TEST_KEY, "Test2", SRRF_RT_REG_QWORD, &type, data, &size);
    ok(ret == ERROR_UNSUPPORTED_TYPE, "Unexpected retval %lu.\n", ret);

    delete_key(hkey, "Software\\Wine", "Test");
}

static void test_SHQueryValueEx(void)
{
    DWORD buffer_len1,buffer_len2;
    DWORD ret, type, size;
    char buf[MAX_PATH];
    HKEY hKey, testkey;

    testkey = create_test_entries();

    ret = RegOpenKeyExA(HKEY_CURRENT_USER, REG_TEST_KEY, 0,  KEY_QUERY_VALUE, &hKey);
    ok(!ret, "Failed to open a key, ret %lu.\n", ret);

    /****** SHQueryValueExA ******/

    buffer_len1 = max(strlen(test_exp_path1)+1, strlen(test_path1)+1);
    buffer_len2 = max(strlen(test_exp_path2)+1, strlen(test_path2)+1);

    /*
     * Case 1.1 All arguments are NULL
     */
    ret = pSHQueryValueExA( hKey, "Test1", NULL, NULL, NULL, NULL);
    ok(!ret, "Failed to query value, ret %lu.\n", ret);

    /*
     * Case 1.2 dwType is set
     */
    type = -1;
    ret = pSHQueryValueExA( hKey, "Test1", NULL, &type, NULL, NULL);
    ok(!ret, "Failed to query value, ret %lu.\n", ret);
    ok(type == REG_SZ, "Unexpected type %ld.\n", type);

    size = 6;
    ret = pSHQueryValueExA( hKey, "Test1", NULL, NULL, NULL, &size);
    ok(!ret, "Failed to query value, ret %lu.\n", ret);
    ok(size == buffer_len1, "Buffer sizes %lu and %lu are not equal\n", size, buffer_len1);

    /*
     * Expanded > unexpanded
     */
    size = 6;
    ret = pSHQueryValueExA( hKey, "Test3", NULL, NULL, NULL, &size);
    ok(!ret, "Failed to query value, ret %lu.\n", ret);
    ok(size >= buffer_len2, "Buffer size %lu should be >= %lu.\n", size, buffer_len2);

    /*
     * Case 1 string shrinks during expanding
     */
    strcpy(buf, initial_buffer);
    size = 6;
    type = -1;
    ret = pSHQueryValueExA( hKey, "Test1", NULL, &type, buf, &size);
    ok(ret == ERROR_MORE_DATA, "Unexpected retval %ld.\n", ret);
    ok(!strcmp(initial_buffer, buf), "Comparing (%s) with (%s) failed\n", buf, initial_buffer);
    ok(size == buffer_len1, "Buffer sizes %lu and %lu are not equal\n", size, buffer_len1);
    ok(type == REG_SZ, "Unexpected type %ld.\n", type);

    /*
    * string grows during expanding
    * dwSize is smaller than the size of the unexpanded string
    */
    strcpy(buf, initial_buffer);
    size = 6;
    type = -1;
    ret = pSHQueryValueExA( hKey, "Test3", NULL, &type, buf, &size);
    ok(ret == ERROR_MORE_DATA, "Unexpected retval %ld.\n", ret);
    ok(!strcmp(initial_buffer, buf), "Comparing (%s) with (%s) failed\n", buf, initial_buffer);
    ok(size >= buffer_len2, "Buffer size %lu should be >= %lu.\n", size, buffer_len2);
    ok(type == REG_SZ, "Unexpected type %ld.\n", type);

    /*
    * string grows during expanding
    * dwSize is larger than the size of the unexpanded string, but
    * smaller than the part before the backslash. If the unexpanded
    * string fits into the buffer, it can get cut when expanded.
    */
    strcpy(buf, initial_buffer);
    size = strlen(test_envvar2) - 2;
    type = -1;
    ret = pSHQueryValueExA(hKey, "Test3", NULL, &type, buf, &size);
    ok(ret == ERROR_MORE_DATA, "Unexpected retval %ld.\n", ret);

    ok(!strcmp("", buf), "Unexpanded string %s.\n", buf);

    ok(size >= buffer_len2, "Buffer size %lu should be >= %lu.\n", size, buffer_len2);
    ok(type == REG_SZ, "Unexpected type %ld.\n", type);

    /*
    * string grows during expanding
    * dwSize is larger than the size of the part before the backslash,
    * but smaller than the expanded string. If the unexpanded string fits
    * into the buffer, it can get cut when expanded.
    */
    strcpy(buf, initial_buffer);
    size = exp_len2 - 4;
    type = -1;
    ret = pSHQueryValueExA( hKey, "Test3", NULL, &type, buf, &size);
    ok(ret == ERROR_MORE_DATA, "Unexpected retval %ld.\n", ret);

    ok( !strcmp("", buf) || !strcmp(test_envvar2, buf),
    "Expected empty or first part of the string \"%s\", got \"%s\"\n", test_envvar2, buf);

    ok(size >= buffer_len2, "Buffer size %lu should be >= %lu.\n", size, buffer_len2);
    ok(type == REG_SZ, "Unexpected type %ld.\n", type);

    /*
    * The buffer is NULL but the size is set
    */
    strcpy(buf, initial_buffer);
    size = 6;
    type = -1;
    ret = pSHQueryValueExA( hKey, "Test3", NULL, &type, NULL, &size);
    ok(!ret, "Failed to query value, ret %lu.\n", ret);
    ok(size >= buffer_len2, "Buffer size %lu should be >= %lu.\n", size, buffer_len2);
    ok(type == REG_SZ, "Unexpected type %ld.\n", type);

    RegCloseKey(hKey);

    delete_key(testkey, "Software\\Wine", "Test");
}

static void test_SHRegGetPath(void)
{
    char buf[MAX_PATH];
    DWORD ret;
    HKEY hkey;

    hkey = create_test_entries();

    strcpy(buf, initial_buffer);
    ret = pSHRegGetPathA(HKEY_CURRENT_USER, REG_TEST_KEY, "Test1", buf, 0);
    ok(!ret, "Failed to get path, ret %lu.\n", ret);
    ok(!strcmp(test_exp_path1, buf), "Unexpected path %s.\n", buf);

    delete_key(hkey, "Software\\Wine", "Test");
}

static void test_SHCopyKey(void)
{
    HKEY hKeySrc, hKeyDst;
    DWORD ret;

    HKEY hkey = create_test_entries();

    /* Delete existing destination sub keys */
    hKeyDst = NULL;
    if (!RegOpenKeyA(HKEY_CURRENT_USER, REG_TEST_KEY "\\CopyDestination", &hKeyDst) && hKeyDst)
    {
        pSHDeleteKeyA(hKeyDst, NULL);
        RegCloseKey(hKeyDst);
    }

    hKeyDst = NULL;
    ret = RegCreateKeyA(HKEY_CURRENT_USER, REG_TEST_KEY "\\CopyDestination", &hKeyDst);
    ok(!ret, "Failed to create a test key, ret %ld.\n", ret);

    hKeySrc = NULL;
    ret = RegOpenKeyA(HKEY_LOCAL_MACHINE, REG_CURRENT_VERSION, &hKeySrc);
    ok(!ret, "Failed to open a test key, ret %ld.\n", ret);

    ret = pSHCopyKeyA(hKeySrc, NULL, hKeyDst, 0);
    ok(!ret, "Copy failed, ret %lu.\n", ret);

    RegCloseKey(hKeySrc);
    RegCloseKey(hKeyDst);

    /* Check we copied the sub keys, i.e. something that's on every windows system (including Wine) */
    hKeyDst = NULL;
    ret = RegOpenKeyA(HKEY_CURRENT_USER, REG_TEST_KEY "\\CopyDestination\\Shell Folders", &hKeyDst);
    ok(!ret, "Failed to open a test key, ret %ld.\n", ret);

    /* And the we copied the values too */
    ok(!pSHQueryValueExA(hKeyDst, "Common AppData", NULL, NULL, NULL, NULL), "SHQueryValueExA failed\n");

    RegCloseKey(hKeyDst);
    delete_key( hkey, "Software\\Wine", "Test" );
}

#define CHECK_FILE_SIZE(filename,exp_size) _check_file_size(filename, exp_size, __LINE__)
static void _check_file_size(const CHAR *filename, LONG exp_size, int line)
{
    HANDLE handle;
    DWORD file_size = 0xdeadbeef;
    handle = CreateFileA(filename, GENERIC_READ, 0, NULL, OPEN_EXISTING, 0, 0);
    file_size = GetFileSize(handle, NULL);
    ok_(__FILE__,line)(file_size == exp_size, "got wrong file size: %ld.\n", file_size);
    CloseHandle(handle);
}

#define CHECK_STREAM_SIZE(obj,exp_size) _check_stream_size(obj, exp_size, __LINE__)
static void _check_stream_size(IStream *obj, LONG exp_size, int line)
{
    ULARGE_INTEGER stream_size;
    STATSTG stat;
    HRESULT hr;
    stream_size.QuadPart = 0xdeadbeef;
    hr = pIStream_Size(obj, &stream_size);
    ok_(__FILE__,line)(hr == S_OK, "IStream_Size failed: hr %#lx.\n", hr);
    ok_(__FILE__,line)(stream_size.QuadPart == exp_size, "Size(): got wrong size of stream: %s.\n",
                       wine_dbgstr_longlong(stream_size.QuadPart));
    hr = IStream_Stat(obj, &stat, STATFLAG_NONAME);
    ok_(__FILE__,line)(hr == S_OK, "IStream_Stat failed: hr %#lx.\n", hr);
    ok_(__FILE__,line)(stat.cbSize.QuadPart == exp_size, "Stat(): got wrong size of stream: %s.\n",
                       wine_dbgstr_longlong(stat.cbSize.QuadPart));
}

#define CHECK_STREAM_POS(obj,exp_pos) _check_stream_pos(obj, exp_pos, __LINE__)
static void _check_stream_pos(IStream *obj, LONG exp_pos, int line)
{
    LARGE_INTEGER move;
    ULARGE_INTEGER pos;
    HRESULT hr;
    move.QuadPart = 0;
    pos.QuadPart = 0xdeadbeef;
    hr = IStream_Seek(obj, move, STREAM_SEEK_CUR, &pos);
    ok_(__FILE__,line)(hr == S_OK, "IStream_Seek failed: hr %#lx.\n", hr);
    ok_(__FILE__,line)(pos.QuadPart == exp_pos, "got wrong position: %s.\n",
                       wine_dbgstr_longlong(pos.QuadPart));
}

static void test_stream_size(void)
{
    static const byte test_data[] = {0x1,0x2,0x3,0x4,0x5,0x6};
    static const CHAR filename[] = "test_file";
    IStream *stream, *stream2;
    HANDLE handle;
    DWORD written = 0;
    ULARGE_INTEGER stream_size;
    HRESULT hr;

    handle = CreateFileA(filename, GENERIC_READ|GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, 0);
    ok(handle != INVALID_HANDLE_VALUE, "File creation failed: %lu.\n", GetLastError());
    WriteFile(handle, test_data, sizeof(test_data), &written, NULL);
    ok(written == sizeof(test_data), "Failed to write data into file.\n");
    CloseHandle(handle);

    /* in read-only mode, SetSize() will success but it has no effect on Size() and the file */
    hr = pSHCreateStreamOnFileA(filename, STGM_FAILIFTHERE|STGM_READ, &stream);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    CHECK_STREAM_SIZE(stream, sizeof(test_data));
    stream_size.QuadPart = 0;
    hr = IStream_SetSize(stream, stream_size);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    CHECK_STREAM_SIZE(stream, sizeof(test_data));
    CHECK_STREAM_POS(stream, 0);
    stream_size.QuadPart = 100;
    hr = IStream_SetSize(stream, stream_size);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    CHECK_STREAM_SIZE(stream, sizeof(test_data));
    CHECK_STREAM_POS(stream, 100);
    IStream_Release(stream);
    CHECK_FILE_SIZE(filename, sizeof(test_data));

    hr = pSHCreateStreamOnFileA(filename, STGM_FAILIFTHERE|STGM_WRITE, &stream);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    hr = pSHCreateStreamOnFileA(filename, STGM_FAILIFTHERE|STGM_READ, &stream2);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    CHECK_STREAM_SIZE(stream, sizeof(test_data));
    CHECK_STREAM_SIZE(stream2, sizeof(test_data));
    CHECK_STREAM_POS(stream, 0);
    CHECK_STREAM_POS(stream2, 0);

    stream_size.QuadPart = 0;
    hr = IStream_SetSize(stream, stream_size);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    CHECK_STREAM_SIZE(stream, 0);
    CHECK_STREAM_SIZE(stream2, 0);
    CHECK_STREAM_POS(stream, 0);
    CHECK_STREAM_POS(stream2, 0);

    stream_size.QuadPart = 100;
    hr = IStream_SetSize(stream, stream_size);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    CHECK_STREAM_SIZE(stream, 100);
    CHECK_STREAM_SIZE(stream2, 100);
    CHECK_STREAM_POS(stream, 0);
    CHECK_STREAM_POS(stream2, 0);

    stream_size.QuadPart = 90;
    hr = IStream_SetSize(stream2, stream_size);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    CHECK_STREAM_SIZE(stream, 100);
    CHECK_STREAM_SIZE(stream2, 100);
    CHECK_STREAM_POS(stream, 0);
    CHECK_STREAM_POS(stream2, 90);
    IStream_Release(stream);
    IStream_Release(stream2);
    CHECK_FILE_SIZE(filename, 100);

    DeleteFileA(filename);
}

static void test_AppUserModelID(void)
{
    WCHAR *appid;
    HRESULT hr;
    WCHAR long_id[APPLICATION_USER_MODEL_ID_MAX_LENGTH + 10];
    PEB *peb = NtCurrentTeb()->Peb;
    RTL_USER_PROCESS_PARAMETERS *params = peb->ProcessParameters;

    if (!pSetCurrentProcessExplicitAppUserModelID || !pGetCurrentProcessExplicitAppUserModelID)
    {
        win_skip("AppUserModelID functions not available.\n");
        return;
    }

    appid = NULL;
    hr = pGetCurrentProcessExplicitAppUserModelID(&appid);
    ok(hr == E_FAIL, "Got hr %#lx.\n", hr);

    params->dwFlags |= STARTF_TITLEISAPPID;
    appid = NULL;
    hr = pGetCurrentProcessExplicitAppUserModelID(&appid);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    ok( !wcscmp( appid, params->WindowTitle.Buffer ), "got %s / %s\n",
        debugstr_w(appid), debugstr_w(params->WindowTitle.Buffer) );
    CoTaskMemFree(appid);

    /* Set a valid ID */
    params->dwFlags = STARTF_TITLEISLINKNAME;
    hr = pSetCurrentProcessExplicitAppUserModelID(L"Wine.Test.AppId");
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    ok( params->dwFlags == (STARTF_TITLEISAPPID | 0x4000), "wrong flags %lx\n", params->dwFlags );
    ok( !wcscmp( params->WindowTitle.Buffer, L"Wine.Test.AppId" ), "got %s\n",
        debugstr_w(params->WindowTitle.Buffer) );

    /* Get should return the ID we set */
    appid = NULL;
    hr = pGetCurrentProcessExplicitAppUserModelID(&appid);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    ok(appid != NULL, "Expected non-NULL appid.\n");
    ok(!lstrcmpW(appid, L"Wine.Test.AppId"), "Got %s.\n", wine_dbgstr_w(appid));
    CoTaskMemFree(appid);

    /* String length validation. Native rejects strings with 128+ characters. */
    memset(long_id, 'A', sizeof(long_id));

    /* 128 chars — should fail */
    long_id[128] = 0;
    hr = pSetCurrentProcessExplicitAppUserModelID(long_id);
    ok(hr == E_INVALIDARG, "Got hr %#lx for 128-char string.\n", hr);

    /* 127 chars — should succeed */
    long_id[127] = 0;
    hr = pSetCurrentProcessExplicitAppUserModelID(long_id);
    ok(hr == S_OK, "Got hr %#lx for 127-char string.\n", hr);

    /* Set a different ID */
    hr = pSetCurrentProcessExplicitAppUserModelID(L"Wine.Test.AppId2");
    ok(hr == S_OK, "Got hr %#lx.\n", hr);

    appid = NULL;
    hr = pGetCurrentProcessExplicitAppUserModelID(&appid);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    ok(!lstrcmpW(appid, L"Wine.Test.AppId2"), "Got %s.\n", wine_dbgstr_w(appid));
    CoTaskMemFree(appid);
}

/* OS_DOMAINMEMBER follows the machine's domain join (Chromium reads it to decide whether a device is managed) */
static void test_IsOS_domain_member(HMODULE hshcore)
{
    BOOL (WINAPI *pIsOS)(DWORD) = (void *)GetProcAddress(hshcore, "IsOS");
    NETSETUP_JOIN_STATUS status = NetSetupUnknownStatus;
    WCHAR *name = NULL;
    NET_API_STATUS ret;

    if (!pIsOS)
    {
        win_skip("IsOS is not exported by name.\n");
        return;
    }
    ret = NetGetJoinInformation(NULL, &name, &status);
    ok(ret == NERR_Success, "NetGetJoinInformation returned %lu.\n", ret);
    if (ret) return;
    NetApiBufferFree(name);
    ok(!pIsOS(OS_DOMAINMEMBER) == (status != NetSetupDomainName), "IsOS(OS_DOMAINMEMBER) %d, join status %d.\n",
       pIsOS(OS_DOMAINMEMBER), status);
}

static void test_feature_variant(HMODULE hshcore)
{
    static const UINT32 ids[] = { 0, 1, 12345678, 0xffffffff };
    UINT32 (WINAPI *pGetFeatureVariant)(UINT32, FEATURE_CHANGE_TIME, UINT32 *, BOOL *);
    UINT32 variant, payload;
    BOOL notify;
    int i;

    pGetFeatureVariant = (void *)GetProcAddress(hshcore, "GetFeatureVariant");
    if (!pGetFeatureVariant)
    {
        win_skip("GetFeatureVariant is not available.\n");
        return;
    }

    /* no such feature is configured */
    for (i = 0; i < ARRAY_SIZE(ids); i++)
    {
        payload = 0xdeadbeef;
        notify = 0xcc;
        SetLastError(0xdead);
        variant = pGetFeatureVariant(ids[i], FEATURE_CHANGE_TIME_READ, &payload, &notify);
        ok(variant == 0, "%#x: got variant %u.\n", ids[i], variant);
        ok(payload == 0, "%#x: got payload %#x.\n", ids[i], payload);
        ok(notify == FALSE, "%#x: got notification %d.\n", ids[i], notify);
        ok(GetLastError() == 0xdead, "%#x: got error %lu.\n", ids[i], GetLastError());
    }
}

static void test_CreateStreamOverRandomAccessStream(void)
{
    static const WCHAR class_name[] = L"Windows.Storage.Streams.InMemoryRandomAccessStream";
    LARGE_INTEGER move;
    ULARGE_INTEGER pos, size;
    IRandomAccessStream *ras;
    IStream *stream, *clone;
    IInspectable *inspectable;
    UINT64 ras_size, ras_pos;
    char buffer[16];
    HSTRING name;
    STATSTG stat;
    ULONG count;
    HRESULT hr;

    if (!pCreateStreamOverRandomAccessStream)
    {
        win_skip("CreateStreamOverRandomAccessStream is not available.\n");
        return;
    }

    hr = RoInitialize(RO_INIT_MULTITHREADED);
    ok(hr == S_OK || hr == S_FALSE, "RoInitialize returned %#lx.\n", hr);
    WindowsCreateString(class_name, wcslen(class_name), &name);
    hr = RoActivateInstance(name, &inspectable);
    WindowsDeleteString(name);
    if (FAILED(hr))
    {
        win_skip("InMemoryRandomAccessStream is not available, hr %#lx.\n", hr);
        RoUninitialize();
        return;
    }
    hr = IInspectable_QueryInterface(inspectable, &IID_IRandomAccessStream, (void **)&ras);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    IInspectable_Release(inspectable);

    /* a NULL stream crashes on Windows */
    hr = pCreateStreamOverRandomAccessStream((IUnknown *)ras, &IID_IStream, (void **)&stream);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);

    hr = IStream_Write(stream, "hello world", 11, &count);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    ok(count == 11, "Got count %lu.\n", count);
    /* the writes reach the WinRT stream */
    hr = IRandomAccessStream_get_Size(ras, &ras_size);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    ok(ras_size == 11, "Got size %I64u.\n", ras_size);
    /* the wrapper's position is its own */
    hr = IRandomAccessStream_get_Position(ras, &ras_pos);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    ok(ras_pos == 0, "Got position %I64u.\n", ras_pos);

    memset(&stat, 0xcc, sizeof(stat));
    hr = IStream_Stat(stream, &stat, STATFLAG_NONAME);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    ok(stat.type == STGTY_STREAM, "Got type %lu.\n", stat.type);
    ok(stat.cbSize.QuadPart == 11, "Got size %I64u.\n", stat.cbSize.QuadPart);

    move.QuadPart = 0;
    hr = IStream_Seek(stream, move, STREAM_SEEK_SET, &pos);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    ok(pos.QuadPart == 0, "Got position %I64u.\n", pos.QuadPart);
    memset(buffer, 0, sizeof(buffer));
    hr = IStream_Read(stream, buffer, 5, &count);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    ok(count == 5 && !memcmp(buffer, "hello", 5), "Got %lu bytes %s.\n", count, debugstr_an(buffer, count));

    move.QuadPart = 1;
    hr = IStream_Seek(stream, move, STREAM_SEEK_CUR, &pos);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    ok(pos.QuadPart == 6, "Got position %I64u.\n", pos.QuadPart);
    move.QuadPart = -3;
    hr = IStream_Seek(stream, move, STREAM_SEEK_END, &pos);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    ok(pos.QuadPart == 8, "Got position %I64u.\n", pos.QuadPart);
    /* a read past the end returns what there is */
    memset(buffer, 0, sizeof(buffer));
    hr = IStream_Read(stream, buffer, sizeof(buffer), &count);
    ok(hr == S_OK || hr == S_FALSE, "Got hr %#lx.\n", hr);
    ok(count == 3 && !memcmp(buffer, "rld", 3), "Got %lu bytes %s.\n", count, debugstr_an(buffer, count));
    count = 0xdeadbeef;
    hr = IStream_Read(stream, buffer, sizeof(buffer), &count);
    ok(hr == S_FALSE, "Got hr %#lx.\n", hr);
    ok(!count, "Got %lu bytes.\n", count);

    size.QuadPart = 4;
    hr = IStream_SetSize(stream, size);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = IRandomAccessStream_get_Size(ras, &ras_size);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    ok(ras_size == 4, "Got size %I64u.\n", ras_size);

    /* Commit flushes the stream */
    hr = IStream_Commit(stream, STGC_DEFAULT);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);

    clone = NULL;
    hr = IStream_Clone(stream, &clone);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    if (clone)
    {
        move.QuadPart = 0;
        IStream_Seek(clone, move, STREAM_SEEK_SET, NULL);
        memset(buffer, 0, sizeof(buffer));
        hr = IStream_Read(clone, buffer, sizeof(buffer), &count);
        ok(hr == S_OK || hr == S_FALSE, "Got hr %#lx.\n", hr);
        ok(count == 4 && !memcmp(buffer, "hell", 4), "Got %lu bytes %s.\n", count, debugstr_an(buffer, count));
        IStream_Release(clone);
    }

    IStream_Release(stream);

    /* a new wrapper starts at 0 whatever the stream's position, and its seeks and reads leave the stream's alone */
    hr = IRandomAccessStream_Seek(ras, 2);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = pCreateStreamOverRandomAccessStream((IUnknown *)ras, &IID_IStream, (void **)&stream);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    move.QuadPart = 0;
    hr = IStream_Seek(stream, move, STREAM_SEEK_CUR, &pos);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    ok(pos.QuadPart == 0, "Got position %I64u.\n", pos.QuadPart);
    move.QuadPart = 3;
    hr = IStream_Seek(stream, move, STREAM_SEEK_SET, &pos);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    IRandomAccessStream_get_Position(ras, &ras_pos);
    ok(ras_pos == 2, "Got position %I64u.\n", ras_pos);
    memset(buffer, 0, sizeof(buffer));
    hr = IStream_Read(stream, buffer, 1, &count);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    ok(count == 1 && buffer[0] == 'l', "Got %lu bytes %s.\n", count, debugstr_an(buffer, count));
    IRandomAccessStream_get_Position(ras, &ras_pos);
    ok(ras_pos == 2, "Got position %I64u.\n", ras_pos);
    IRandomAccessStream_Seek(ras, 0);
    move.QuadPart = 0;
    hr = IStream_Seek(stream, move, STREAM_SEEK_CUR, &pos);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    ok(pos.QuadPart == 4, "Got position %I64u.\n", pos.QuadPart);
    IStream_Release(stream);

    IRandomAccessStream_Release(ras);
    RoUninitialize();
}

#define check_class(obj, name) check_class_(__LINE__, (IInspectable *)(obj), name)
static void check_class_(unsigned int line, IInspectable *obj, const WCHAR *expected)
{
    HSTRING name = NULL;
    HRESULT hr;

    hr = IInspectable_GetRuntimeClassName(obj, &name);
    ok_(__FILE__, line)(hr == S_OK, "Got hr %#lx.\n", hr);
    ok_(__FILE__, line)(!wcscmp(WindowsGetStringRawBuffer(name, NULL), expected), "Got class %s.\n", debugstr_hstring(name));
    WindowsDeleteString(name);
}

static BYTE *buffer_bytes(IBuffer *buffer)
{
    IBufferByteAccess *access;
    BYTE *bytes = NULL;
    HRESULT hr;

    hr = IBuffer_QueryInterface(buffer, &IID_IBufferByteAccess, (void **)&access);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    IBufferByteAccess_Buffer(access, &bytes);
    IBufferByteAccess_Release(access);
    return bytes;
}

static HRESULT wait_async(IInspectable *operation)
{
    AsyncStatus status = Started;
    IAsyncInfo *info;
    HRESULT hr;
    int i;

    hr = IInspectable_QueryInterface(operation, &IID_IAsyncInfo, (void **)&info);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    for (i = 0; i < 500; i++)
    {
        IAsyncInfo_get_Status(info, &status);
        if (status != Started) break;
        Sleep(10);
    }
    ok(status == Completed || status == Error, "Got status %d.\n", status);
    IAsyncInfo_get_ErrorCode(info, &hr);
    IAsyncInfo_Release(info);
    return hr;
}

#define check_read(input, buffer, count, expected, expected_hr) check_read_(__LINE__, input, buffer, count, expected, expected_hr)
static void check_read_(unsigned int line, IInputStream *input, IBuffer *buffer, UINT32 count, const char *expected,
                        HRESULT expected_hr)
{
    IAsyncOperationWithProgress_IBuffer_UINT32 *operation = NULL;
    UINT32 length = 0xdead;
    IBuffer *result = NULL;
    HRESULT hr;

    hr = IInputStream_ReadAsync(input, buffer, count, InputStreamOptions_None, &operation);
    ok_(__FILE__, line)(hr == S_OK && operation, "Got hr %#lx, operation %p.\n", hr, operation);
    if (!operation) return;
    hr = wait_async((IInspectable *)operation);
    ok_(__FILE__, line)(hr == expected_hr, "Got hr %#lx.\n", hr);
    hr = IAsyncOperationWithProgress_IBuffer_UINT32_GetResults(operation, &result);
    ok_(__FILE__, line)(hr == expected_hr, "Got hr %#lx.\n", hr);
    if (SUCCEEDED(hr))
    {
        ok_(__FILE__, line)(result == buffer, "Got another buffer.\n");
        IBuffer_get_Length(result, &length);
        ok_(__FILE__, line)(length == strlen(expected) && !memcmp(buffer_bytes(result), expected, length),
                            "Got %u bytes %s.\n", length, debugstr_an((char *)buffer_bytes(result), length));
        IBuffer_Release(result);
    }
    IAsyncOperationWithProgress_IBuffer_UINT32_Release(operation);
}

static void write_text(IOutputStream *output, IBuffer *buffer, const char *text)
{
    IAsyncOperationWithProgress_UINT32_UINT32 *operation = NULL;
    UINT32 written = 0;
    HRESULT hr;

    memcpy(buffer_bytes(buffer), text, strlen(text));
    IBuffer_put_Length(buffer, strlen(text));
    hr = IOutputStream_WriteAsync(output, buffer, &operation);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = wait_async((IInspectable *)operation);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = IAsyncOperationWithProgress_UINT32_UINT32_GetResults(operation, &written);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    ok(written == strlen(text), "Got %u.\n", written);
    IAsyncOperationWithProgress_UINT32_UINT32_Release(operation);
}

static void test_CreateRandomAccessStreamOverStream(void)
{
    static const WCHAR buffer_name[] = L"Windows.Storage.Streams.Buffer";
    IAsyncOperationWithProgress_IBuffer_UINT32 *operation;
    IAsyncOperationProgressHandler_IBuffer_UINT32 *progress;
    IAsyncOperation_boolean *flush;
    IRandomAccessStream *ras, *clone;
    IBufferFactory *factory;
    IOutputStream *output, *output_at;
    IInputStream *input, *input_at;
    IClosable *closable;
    IBuffer *buffer, *buffer4;
    LARGE_INTEGER move;
    IStream *stream;
    IUnknown *unk;
    IAsyncInfo *info;
    boolean flag;
    HSTRING name;
    UINT64 value;
    HRESULT hr;

    if (!pCreateRandomAccessStreamOverStream || !pSHCreateMemStream)
    {
        win_skip("CreateRandomAccessStreamOverStream is not available.\n");
        return;
    }

    hr = RoInitialize(RO_INIT_MULTITHREADED);
    ok(hr == S_OK || hr == S_FALSE, "RoInitialize returned %#lx.\n", hr);
    WindowsCreateString(buffer_name, wcslen(buffer_name), &name);
    hr = RoGetActivationFactory(name, &IID_IBufferFactory, (void **)&factory);
    WindowsDeleteString(name);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    IBufferFactory_Create(factory, 20, &buffer);
    IBufferFactory_Create(factory, 4, &buffer4);
    IBufferFactory_Release(factory);

    stream = pSHCreateMemStream((const BYTE *)"0123456789", 10);
    move.QuadPart = 6;
    IStream_Seek(stream, move, STREAM_SEEK_SET, NULL);

    /* a NULL stream crashes on Windows */
    unk = (void *)0xdeadbeef;
    hr = pCreateRandomAccessStreamOverStream(stream, BSOS_DEFAULT, &IID_IStream, (void **)&unk);
    ok(hr == E_NOINTERFACE, "Got hr %#lx.\n", hr);
    ok(!unk, "Got %p.\n", unk);
    hr = pCreateRandomAccessStreamOverStream(stream, BSOS_DEFAULT, &IID_IRandomAccessStream, (void **)&ras);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    check_class(ras, L"Windows.Storage.Streams.RandomAccessStreamOverStream");
    hr = IRandomAccessStream_QueryInterface(ras, &IID_IRandomAccessStreamWithContentType, (void **)&unk);
    ok(hr == E_NOINTERFACE, "Got hr %#lx.\n", hr);
    hr = IRandomAccessStream_QueryInterface(ras, &IID_IAgileObject, (void **)&unk);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    IUnknown_Release(unk);
    hr = IRandomAccessStream_QueryInterface(ras, &IID_IInputStream, (void **)&input);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = IRandomAccessStream_QueryInterface(ras, &IID_IOutputStream, (void **)&output);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = IRandomAccessStream_QueryInterface(ras, &IID_IClosable, (void **)&closable);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);

    flag = FALSE;
    hr = IRandomAccessStream_get_CanRead(ras, &flag);
    ok(hr == S_OK && flag, "Got hr %#lx, flag %d.\n", hr, flag);
    flag = FALSE;
    hr = IRandomAccessStream_get_CanWrite(ras, &flag);
    ok(hr == S_OK && flag, "Got hr %#lx, flag %d.\n", hr, flag);
    hr = IRandomAccessStream_get_Size(ras, &value);
    ok(hr == S_OK && value == 10, "Got hr %#lx, size %I64u.\n", hr, value);

    /* its own position, wherever the stream is */
    hr = IRandomAccessStream_get_Position(ras, &value);
    ok(hr == S_OK && !value, "Got hr %#lx, position %I64u.\n", hr, value);
    check_read(input, buffer, 4, "0123", S_OK);
    move.QuadPart = 1;
    IStream_Seek(stream, move, STREAM_SEEK_SET, NULL);
    check_read(input, buffer, 2, "45", S_OK);
    IRandomAccessStream_get_Position(ras, &value);
    ok(value == 6, "Got position %I64u.\n", value);

    hr = IRandomAccessStream_GetInputStreamAt(ras, 2, &input_at);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    check_class(input_at, L"Windows.Storage.Streams.InputStreamOverStream");
    hr = IInputStream_QueryInterface(input_at, &IID_IRandomAccessStream, (void **)&unk);
    ok(hr == E_NOINTERFACE, "Got hr %#lx.\n", hr);
    check_read(input_at, buffer, 3, "234", S_OK);
    hr = IRandomAccessStream_CloneStream(ras, &clone);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    check_class(clone, L"Windows.Storage.Streams.RandomAccessStreamOverStream");
    IRandomAccessStream_get_Position(clone, &value);
    ok(!value, "Got position %I64u.\n", value);
    IRandomAccessStream_get_Position(ras, &value);
    ok(value == 6, "Got position %I64u.\n", value);

    /* the end, and too much for the buffer */
    hr = IRandomAccessStream_Seek(ras, 100);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    check_read(input, buffer, 4, "", S_OK);
    IRandomAccessStream_Seek(ras, 8);
    check_read(input, buffer, 20, "89", S_OK);
    check_read(input, buffer4, 9, NULL, E_INVALIDARG);
    operation = (void *)0xdeadbeef;
    hr = IInputStream_ReadAsync(input, NULL, 4, InputStreamOptions_None, &operation);
    ok(hr == E_POINTER, "Got hr %#lx.\n", hr);

    /* the operation */
    hr = IInputStream_ReadAsync(input, buffer4, 0, InputStreamOptions_None, &operation);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    check_class(operation, L"Windows.Foundation.IAsyncOperationWithProgress`2<Windows.Storage.Streams.IBuffer, UInt32>");
    hr = IAsyncOperationWithProgress_IBuffer_UINT32_put_Progress(operation, NULL);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = IAsyncOperationWithProgress_IBuffer_UINT32_put_Progress(operation, NULL);
    ok(hr == E_ILLEGAL_DELEGATE_ASSIGNMENT, "Got hr %#lx.\n", hr);
    progress = (void *)0xdeadbeef;
    hr = IAsyncOperationWithProgress_IBuffer_UINT32_get_Progress(operation, &progress);
    ok(hr == S_OK && !progress, "Got hr %#lx, handler %p.\n", hr, progress);
    hr = IAsyncOperationWithProgress_IBuffer_UINT32_put_Completed(operation, NULL);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    IAsyncOperationWithProgress_IBuffer_UINT32_QueryInterface(operation, &IID_IAsyncInfo, (void **)&info);
    IAsyncInfo_Close(info);
    IAsyncInfo_Release(info);
    hr = IAsyncOperationWithProgress_IBuffer_UINT32_put_Progress(operation, NULL);
    ok(hr == E_ILLEGAL_METHOD_CALL, "Got hr %#lx.\n", hr);
    IAsyncOperationWithProgress_IBuffer_UINT32_Release(operation);

    /* writing */
    IRandomAccessStream_Seek(ras, 3);
    write_text(output, buffer, "XYZ");
    IRandomAccessStream_get_Position(ras, &value);
    ok(value == 6, "Got position %I64u.\n", value);
    hr = IRandomAccessStream_GetOutputStreamAt(ras, 1, &output_at);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    check_class(output_at, L"Windows.Storage.Streams.OutputStreamOverStream");
    write_text(output_at, buffer, "ab");
    IRandomAccessStream_Seek(ras, 0);
    check_read(input, buffer, 20, "0abXYZ6789", S_OK);
    hr = IOutputStream_FlushAsync(output, &flush);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = wait_async((IInspectable *)flush);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    flag = FALSE;
    hr = IAsyncOperation_boolean_GetResults(flush, &flag);
    ok(hr == S_OK && flag, "Got hr %#lx, flag %d.\n", hr, flag);
    IAsyncOperation_boolean_Release(flush);
    hr = IRandomAccessStream_put_Size(ras, 5);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = IRandomAccessStream_get_Size(ras, &value);
    ok(hr == S_OK && value == 5, "Got hr %#lx, size %I64u.\n", hr, value);
    IRandomAccessStream_get_Position(ras, &value);
    ok(value == 10, "Got position %I64u.\n", value);

    /* closed: the streams made from it go on */
    hr = IClosable_Close(closable);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = IClosable_Close(closable);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = IRandomAccessStream_get_Size(ras, &value);
    ok(hr == RO_E_CLOSED, "Got hr %#lx.\n", hr);
    hr = IRandomAccessStream_put_Size(ras, 1);
    ok(hr == RO_E_CLOSED, "Got hr %#lx.\n", hr);
    hr = IRandomAccessStream_get_Position(ras, &value);
    ok(hr == RO_E_CLOSED, "Got hr %#lx.\n", hr);
    hr = IRandomAccessStream_Seek(ras, 1);
    ok(hr == RO_E_CLOSED, "Got hr %#lx.\n", hr);
    hr = IRandomAccessStream_get_CanWrite(ras, &flag);
    ok(hr == S_OK && flag, "Got hr %#lx, flag %d.\n", hr, flag);
    hr = IInputStream_ReadAsync(input, buffer4, 4, InputStreamOptions_None, &operation);
    ok(hr == RO_E_CLOSED, "Got hr %#lx.\n", hr);
    hr = IOutputStream_FlushAsync(output, &flush);
    ok(hr == RO_E_CLOSED, "Got hr %#lx.\n", hr);
    IInputStream_Release(input);
    hr = IRandomAccessStream_QueryInterface(clone, &IID_IInputStream, (void **)&input);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    check_read(input, buffer, 20, "0abXY", S_OK);

    IInputStream_Release(input);
    IInputStream_Release(input_at);
    IOutputStream_Release(output);
    IOutputStream_Release(output_at);
    IClosable_Release(closable);
    ok(!IRandomAccessStream_Release(clone), "The clone is still referenced.\n");
    ok(!IRandomAccessStream_Release(ras), "The stream is still referenced.\n");
    ok(!IStream_Release(stream), "The memory stream is still referenced.\n");
    IBuffer_Release(buffer);
    IBuffer_Release(buffer4);
    RoUninitialize();
}

START_TEST(shcore)
{
    HMODULE hshcore = LoadLibraryA("shcore.dll");

    if (!hshcore)
    {
        win_skip("Shcore.dll is not available.\n");
        return;
    }

    init(hshcore);

    test_AppUserModelID();
    test_process_reference();
    test_SHUnicodeToAnsi();
    test_SHAnsiToUnicode();
    test_SHAnsiToAnsi();
    test_SHUnicodeToUnicode();
    test_SHRegDuplicateHKey();
    test_SHDeleteKey();
    test_SHGetValue();
    test_SHRegGetValue();
    test_SHQueryValueEx();
    test_SHRegGetPath();
    test_SHCopyKey();
    test_stream_size();
    test_IsOS_domain_member(hshcore);
    test_feature_variant(hshcore);
    test_CreateStreamOverRandomAccessStream();
    test_CreateRandomAccessStreamOverStream();
}

/*
 * Unit test suite for userenv functions
 *
 * Copyright 2008 Google (Lei Zhang)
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

#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>

#include "windef.h"
#include "winbase.h"
#include "winnls.h"
#include "winreg.h"

#include "userenv.h"
#include "sddl.h"
#include "objbase.h"

#include "wine/test.h"

#define expect(EXPECTED,GOT) ok((GOT)==(EXPECTED), "Expected %d, got %d\n", (EXPECTED), (GOT))
#define expect_env(EXPECTED,GOT,VAR) ok((GOT)==(EXPECTED), "Expected %d, got %d for %s (%d)\n", (EXPECTED), (GOT), (VAR), j)
#define expect_gle(EXPECTED) ok(GetLastError() == (EXPECTED), "Expected %d, got %ld\n", (EXPECTED), GetLastError())

static BOOL (WINAPI *pIsWow64Process)(HANDLE,PBOOL);

struct profile_item
{
    const char * name;
};

/* Helper function for retrieving environment variables */
static BOOL get_env(const WCHAR * env, const char * var, char ** result)
{
    const WCHAR * p = env;
    int envlen, varlen, buflen;
    char buf[256];

    if (!env || !var || !result) return FALSE;

    varlen = strlen(var);
    do
    {
        if (!WideCharToMultiByte( CP_ACP, 0, p, -1, buf, sizeof(buf), NULL, NULL )) buf[sizeof(buf)-1] = 0;
        envlen = strlen(buf);
        if (CompareStringA(GetThreadLocale(), NORM_IGNORECASE|LOCALE_USE_CP_ACP, buf, min(envlen, varlen), var, varlen) == CSTR_EQUAL)
        {
            if (buf[varlen] == '=')
            {
                buflen = strlen(buf);
                *result = HeapAlloc(GetProcessHeap(), 0, buflen + 1);
                if (!*result) return FALSE;
                memcpy(*result, buf, buflen + 1);
                return TRUE;
            }
        }
        while (*p) p++;
        p++;
    } while (*p);
    return FALSE;
}

static void test_create_env(void)
{
    BOOL r, is_wow64 = FALSE;
    HANDLE htok;
    WCHAR * env[4];
    char * st, systemroot[100], programdata[100], allusersprofile[100];
    int i, j;

    static const struct profile_item common_vars[] = {
        { "ComSpec" },
        { "COMPUTERNAME" },
        { "NUMBER_OF_PROCESSORS" },
        { "OS" },
        { "PROCESSOR_ARCHITECTURE" },
        { "PROCESSOR_IDENTIFIER" },
        { "PROCESSOR_LEVEL" },
        { "PROCESSOR_REVISION" },
        { "SystemDrive" },
        { "SystemRoot" },
        { "windir" }
    };
    static const struct profile_item common_post_nt4_vars[] = {
        { "ALLUSERSPROFILE" },
        { "ProgramData" },
        { "TEMP" },
        { "TMP" },
        { "CommonProgramFiles" },
        { "ProgramFiles" },
        { "PATH" },
        { "USERPROFILE" }
    };
    static const struct profile_item common_win64_vars[] = {
        { "ProgramFiles(x86)" },
        { "CommonProgramFiles(x86)" },
        { "ProgramW6432" },
        { "CommonProgramW6432" }
    };

    r = SetEnvironmentVariableA("WINE_XYZZY", "ZZYZX");
    expect(TRUE, r);

    r = GetEnvironmentVariableA("SystemRoot", systemroot, sizeof(systemroot));
    ok(r != 0, "GetEnvironmentVariable failed (%ld)\n", GetLastError());

    r = SetEnvironmentVariableA("SystemRoot", "overwrite");
    expect(TRUE, r);

    r = GetEnvironmentVariableA("ProgramData", programdata, sizeof(programdata));
    ok(r != 0, "GetEnvironmentVariable failed (%ld)\n", GetLastError());

    r = SetEnvironmentVariableA("ProgramData", "overwrite");
    expect(TRUE, r);

    if (0)
    {
        /* Crashes on NT4 */
        r = CreateEnvironmentBlock(NULL, NULL, FALSE);
        expect(FALSE, r);
    }

    r = OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY|TOKEN_DUPLICATE, &htok);
    expect(TRUE, r);

    if (0)
    {
        /* Crashes on NT4 */
        r = CreateEnvironmentBlock(NULL, htok, FALSE);
        expect(FALSE, r);
    }

    r = CreateEnvironmentBlock((LPVOID) &env[0], NULL, FALSE);
    expect(TRUE, r);

    r = CreateEnvironmentBlock((LPVOID) &env[1], htok, FALSE);
    expect(TRUE, r);

    r = CreateEnvironmentBlock((LPVOID) &env[2], NULL, TRUE);
    expect(TRUE, r);

    r = CreateEnvironmentBlock((LPVOID) &env[3], htok, TRUE);
    expect(TRUE, r);

    r = SetEnvironmentVariableA("SystemRoot", systemroot);
    expect(TRUE, r);

    r = SetEnvironmentVariableA("ProgramData", programdata);
    expect(TRUE, r);

    for(i=0; i<4; i++)
    {
        r = get_env(env[i], "SystemRoot", &st);
        ok(!strcmp(st, "SystemRoot=overwrite"), "%s\n", st);
        expect(TRUE, r);
        HeapFree(GetProcessHeap(), 0, st);

        r = get_env(env[i], "ProgramData", &st);
        ok(strcmp(st, "ProgramData=overwrite"), "%s\n", st);
        expect(TRUE, r);
        HeapFree(GetProcessHeap(), 0, st);
    }

    /* Test for common environment variables (NT4 and higher) */
    for (i = 0; i < ARRAY_SIZE(common_vars); i++)
    {
        for (j = 0; j < 4; j++)
        {
            r = get_env(env[j], common_vars[i].name, &st);
            expect_env(TRUE, r, common_vars[i].name);
            if (r) HeapFree(GetProcessHeap(), 0, st);
        }
    }

    /* Test for common environment variables (post NT4) */
    if (!GetEnvironmentVariableA("ALLUSERSPROFILE", allusersprofile, sizeof(allusersprofile)))
    {
        win_skip("Some environment variables are not present on NT4\n");
    }
    else
    {
        for (i = 0; i < ARRAY_SIZE(common_post_nt4_vars); i++)
        {
            for (j = 0; j < 4; j++)
            {
                r = get_env(env[j], common_post_nt4_vars[i].name, &st);
                expect_env(TRUE, r, common_post_nt4_vars[i].name);
                if (!strcmp(common_post_nt4_vars[i].name, "ALLUSERSPROFILE") ||
                        !strcmp(common_post_nt4_vars[i].name, "ProgramData"))
                    ok(!strcmp(st + strlen(common_post_nt4_vars[i].name) + 1, allusersprofile), "%s\n", st);
                if (r) HeapFree(GetProcessHeap(), 0, st);
            }
        }
    }

    if(pIsWow64Process)
        pIsWow64Process(GetCurrentProcess(), &is_wow64);
    if (sizeof(void*)==8 || is_wow64)
    {
        for (i = 0; i < ARRAY_SIZE(common_win64_vars); i++)
        {
            for (j=0; j<4; j++)
            {
                r = get_env(env[j], common_win64_vars[i].name, &st);
                ok(r || broken(!r)/* Vista,2k3,XP */, "Expected 1, got 0 for %s\n", common_win64_vars[i].name);
                if (r) HeapFree(GetProcessHeap(), 0, st);
            }
        }
    }

    r = get_env(env[0], "WINE_XYZZY", &st);
    expect(FALSE, r);

    r = get_env(env[1], "WINE_XYZZY", &st);
    expect(FALSE, r);

    r = get_env(env[2], "WINE_XYZZY", &st);
    expect(TRUE, r);
    if (r) HeapFree(GetProcessHeap(), 0, st);

    r = get_env(env[3], "WINE_XYZZY", &st);
    expect(TRUE, r);
    if (r) HeapFree(GetProcessHeap(), 0, st);

    for (i = 0; i < ARRAY_SIZE(env); i++)
    {
        r = DestroyEnvironmentBlock(env[i]);
        expect(TRUE, r);
    }
}

static void test_profile_list_env(void)
{
    static const WCHAR path[] = L"C:\\winetest_userenv_profile";
    static const WCHAR expand[] = L"%USERPROFILE%\\AppData\\Local\\Temp";
    char *st, expected[200];
    WCHAR *sidW, key_name[MAX_PATH], old_path[MAX_PATH];
    HKEY pkey, ekey;
    TOKEN_USER *user;
    DWORD len, old_size, old_type, ret;
    BOOL had_old = FALSE;
    HANDLE htok;
    WCHAR *env;
    BOOL r;
    DWORD disposition;
    WCHAR profile_dir[MAX_PATH];

    /* the profile list as a source of the profile path is what Windows does too, but this test rewrites a machine
     * key that a real system's services read: Wine's lab machines only */
    if (!GetProcAddress( GetModuleHandleA( "ntdll.dll" ), "wine_get_version" ))
    {
        skip( "not on Wine\n" );
        return;
    }

    r = OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE, &htok );
    ok( r, "OpenProcessToken failed %lu\n", GetLastError() );
    GetTokenInformation( htok, TokenUser, NULL, 0, &len );
    user = HeapAlloc( GetProcessHeap(), 0, len );
    r = GetTokenInformation( htok, TokenUser, user, len, &len );
    ok( r, "GetTokenInformation failed %lu\n", GetLastError() );
    r = ConvertSidToStringSidW( user->User.Sid, &sidW );
    ok( r, "ConvertSidToStringSid failed %lu\n", GetLastError() );
    HeapFree( GetProcessHeap(), 0, user );

    wcscpy( key_name, L"Software\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList\\" );
    wcscat( key_name, sidW );
    LocalFree( sidW );

    ret = RegCreateKeyExW( HKEY_LOCAL_MACHINE, key_name, 0, NULL, 0, KEY_READ | KEY_WRITE, NULL, &pkey, &disposition );
    if (ret)
    {
        skip( "cannot write the profile list (%lu)\n", ret );
        CloseHandle( htok );
        return;
    }
    old_size = sizeof(old_path);
    had_old = !RegQueryValueExW( pkey, L"ProfileImagePath", NULL, &old_type, (BYTE *)old_path, &old_size );
    ret = RegSetValueExW( pkey, L"ProfileImagePath", 0, REG_EXPAND_SZ, (const BYTE *)path, sizeof(path) );
    ok( !ret, "RegSetValueEx failed %lu\n", ret );

    ret = RegCreateKeyExW( HKEY_CURRENT_USER, L"Environment", 0, NULL, 0, KEY_WRITE, NULL, &ekey, NULL );
    ok( !ret, "RegCreateKeyEx failed %lu\n", ret );
    ret = RegSetValueExW( ekey, L"WINETEST_PROFILE_TEMP", 0, REG_EXPAND_SZ, (const BYTE *)expand, sizeof(expand) );
    ok( !ret, "RegSetValueEx failed %lu\n", ret );

    /* the profile path comes from the profile list entry of the token's SID, and the user's own expand strings use it */
    r = CreateEnvironmentBlock( (void **)&env, htok, FALSE );
    ok( r, "CreateEnvironmentBlock failed %lu\n", GetLastError() );
    if (r)
    {
        /* USERPROFILE itself may be overridden by the user's Volatile Environment, the expand string is not */
        strcpy( expected, "WINETEST_PROFILE_TEMP=C:\\winetest_userenv_profile\\AppData\\Local\\Temp" );
        r = get_env( env, "WINETEST_PROFILE_TEMP", &st );
        ok( r, "WINETEST_PROFILE_TEMP not set\n" );
        if (r)
        {
            ok( !strcmp( st, expected ), "got %s\n", st );
            HeapFree( GetProcessHeap(), 0, st );
        }
        DestroyEnvironmentBlock( env );
    }

    /* GetUserProfileDirectory finds the same entry */
    len = ARRAY_SIZE(profile_dir);
    r = GetUserProfileDirectoryW( htok, profile_dir, &len );
    ok( r, "GetUserProfileDirectory failed %lu\n", GetLastError() );
    if (r) ok( !wcscmp( profile_dir, path ), "got %s\n", wine_dbgstr_w( profile_dir ) );

    RegDeleteValueW( ekey, L"WINETEST_PROFILE_TEMP" );
    RegCloseKey( ekey );
    if (had_old) RegSetValueExW( pkey, L"ProfileImagePath", 0, old_type, (BYTE *)old_path, old_size );
    else RegDeleteValueW( pkey, L"ProfileImagePath" );
    RegCloseKey( pkey );
    if (disposition == REG_CREATED_NEW_KEY) RegDeleteKeyW( HKEY_LOCAL_MACHINE, key_name );
    CloseHandle( htok );
}

static void test_get_profiles_dir(void)
{
    static const char ProfileListA[] = "Software\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList";
    static const char ProfilesDirectory[] = "ProfilesDirectory";
    BOOL r;
    DWORD cch, profiles_len;
    LONG l;
    HKEY key;
    char *profiles_dir, *buf, small_buf[1];

    l = RegOpenKeyExA(HKEY_LOCAL_MACHINE, ProfileListA, 0, KEY_READ, &key);
    ok(!l, "RegOpenKeyExA failed: %ld\n", GetLastError());

    l = RegQueryValueExA(key, ProfilesDirectory, NULL, NULL, NULL, &cch);
    if (l)
    {
        win_skip("No ProfilesDirectory value (NT4), skipping tests\n");
        return;
    }
    buf = HeapAlloc(GetProcessHeap(), 0, cch);
    RegQueryValueExA(key, ProfilesDirectory, NULL, NULL, (BYTE *)buf, &cch);
    RegCloseKey(key);
    profiles_len = ExpandEnvironmentStringsA(buf, NULL, 0);
    profiles_dir = HeapAlloc(GetProcessHeap(), 0, profiles_len);
    ExpandEnvironmentStringsA(buf, profiles_dir, profiles_len);
    HeapFree(GetProcessHeap(), 0, buf);

    SetLastError(0xdeadbeef);
    r = GetProfilesDirectoryA(NULL, NULL);
    expect(FALSE, r);
    expect_gle(ERROR_INVALID_PARAMETER);
    SetLastError(0xdeadbeef);
    r = GetProfilesDirectoryA(NULL, &cch);
    expect(FALSE, r);
    expect_gle(ERROR_INVALID_PARAMETER);
    SetLastError(0xdeadbeef);
    cch = 1;
    r = GetProfilesDirectoryA(small_buf, &cch);
    expect(FALSE, r);
    expect_gle(ERROR_INSUFFICIENT_BUFFER);
    /* MSDN claims the returned character count includes the NULL terminator
     * when the buffer is too small, but that's not in fact what gets returned.
     */
    ok(cch == profiles_len - 1, "expected %ld, got %ld\n", profiles_len - 1, cch);
    /* Allocate one more character than the return value to prevent a buffer
     * overrun.
     */
    buf = HeapAlloc(GetProcessHeap(), 0, cch + 1);
    r = GetProfilesDirectoryA(buf, &cch);
    /* Rather than a BOOL, the return value is also the number of characters
     * stored in the buffer.
     */
    ok(profiles_len - 1 == r, "expected %ld, got %d\n", profiles_len - 1, r);
    ok(!strcmp(buf, profiles_dir), "expected %s, got %s\n", profiles_dir, buf);
    ok(strlen(buf) + 1 == cch, "String length is %Iu, but cch is %lu\n", strlen(buf), cch);
    ok(strlen(buf) + 1 == r, "String length is %Iu, but returned count is %u\n", strlen(buf), r);

    HeapFree(GetProcessHeap(), 0, buf);
    HeapFree(GetProcessHeap(), 0, profiles_dir);

    SetLastError(0xdeadbeef);
    r = GetProfilesDirectoryW(NULL, NULL);
    expect(FALSE, r);
    expect_gle(ERROR_INVALID_PARAMETER);

    cch = 0;
    SetLastError(0xdeadbeef);
    r = GetProfilesDirectoryW(NULL, &cch);
    expect(FALSE, r);
    expect_gle(ERROR_INSUFFICIENT_BUFFER);
    ok(cch, "expected cch > 0\n");

    SetLastError(0xdeadbeef);
    r = GetProfilesDirectoryW(NULL, &cch);
    expect(FALSE, r);
    expect_gle(ERROR_INSUFFICIENT_BUFFER);
}

static void test_get_user_profile_dir(void)
{
    BOOL ret;
    DWORD error, len, len2;
    HANDLE token;
    char *dirA;
    WCHAR *dirW;

    if (!GetEnvironmentVariableA( "ALLUSERSPROFILE", NULL, 0 ))
    {
        win_skip("Skipping tests on NT4\n");
        return;
    }

    ret = OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &token );
    ok(ret, "expected success %lu\n", GetLastError());

    SetLastError( 0xdeadbeef );
    ret = GetUserProfileDirectoryA( NULL, NULL, NULL );
    error = GetLastError();
    ok(!ret, "expected failure\n");
    ok(error == ERROR_INVALID_PARAMETER, "expected ERROR_INVALID_PARAMETER, got %lu\n", error);

    SetLastError( 0xdeadbeef );
    ret = GetUserProfileDirectoryA( token, NULL, NULL );
    error = GetLastError();
    ok(!ret, "expected failure\n");
    ok(error == ERROR_INVALID_PARAMETER, "expected ERROR_INVALID_PARAMETER, got %lu\n", error);

    dirA = HeapAlloc( GetProcessHeap(), 0, 32 );
    SetLastError( 0xdeadbeef );
    ret = GetUserProfileDirectoryA( token, dirA, NULL );
    error = GetLastError();
    ok(!ret, "expected failure\n");
    ok(error == ERROR_INVALID_PARAMETER, "expected ERROR_INVALID_PARAMETER, got %lu\n", error);
    HeapFree( GetProcessHeap(), 0, dirA );

    len = 0;
    SetLastError( 0xdeadbeef );
    ret = GetUserProfileDirectoryA( token, NULL, &len );
    error = GetLastError();
    ok(!ret, "expected failure\n");
    ok(error == ERROR_INVALID_PARAMETER, "expected ERROR_INVALID_PARAMETER, got %lu\n", error);
    ok(!len, "expected 0, got %lu\n", len);

    len = SHRT_MAX;
    SetLastError( 0xdeadbeef );
    ret = GetUserProfileDirectoryA( token, NULL, &len );
    error = GetLastError();
    ok(!ret, "expected failure\n");
    ok(error == ERROR_INVALID_PARAMETER, "expected ERROR_INVALID_PARAMETER, got %lu\n", error);
    ok(len == SHRT_MAX, "expected SHRT_MAX, got %lu\n", len);

    len = 0;
    dirA = HeapAlloc( GetProcessHeap(), HEAP_ZERO_MEMORY, 32 );
    SetLastError( 0xdeadbeef );
    ret = GetUserProfileDirectoryA( token, dirA, &len );
    error = GetLastError();
    ok(!ret, "expected failure\n");
    HeapFree( GetProcessHeap(), 0, dirA );
    if (error == ERROR_INSUFFICIENT_BUFFER)
    {
        ok(len, "expected len > 0\n");

        dirA = HeapAlloc( GetProcessHeap(), HEAP_ZERO_MEMORY, len );
        SetLastError( 0xdeadbeef );
        ret = GetUserProfileDirectoryA( token, dirA, &len );
        ok(ret, "expected success %lu\n", GetLastError());
        ok(len, "expected len > 0\n");
        ok(lstrlenA( dirA ) == len - 1, "length mismatch %d != %ld - 1\n", lstrlenA( dirA ), len );
        trace("%s\n", dirA);
        HeapFree( GetProcessHeap(), 0, dirA );
    }
    else
        ok(broken(error == ERROR_INVALID_PARAMETER) /* win10 1809+ */,
           "unexpected error %lu\n", error);

    SetLastError( 0xdeadbeef );
    ret = GetUserProfileDirectoryW( NULL, NULL, NULL );
    error = GetLastError();
    ok(!ret, "expected failure\n");
    todo_wine ok(error == ERROR_INVALID_HANDLE, "expected ERROR_INVALID_HANDLE, got %lu\n", error);

    SetLastError( 0xdeadbeef );
    ret = GetUserProfileDirectoryW( token, NULL, NULL );
    error = GetLastError();
    ok(!ret, "expected failure\n");
    ok(error == ERROR_INVALID_PARAMETER, "expected ERROR_INVALID_PARAMETER, got %lu\n", error);

    dirW = HeapAlloc( GetProcessHeap(), 0, 32 );
    SetLastError( 0xdeadbeef );
    ret = GetUserProfileDirectoryW( token, dirW, NULL );
    error = GetLastError();
    ok(!ret, "expected failure\n");
    ok(error == ERROR_INVALID_PARAMETER, "expected ERROR_INVALID_PARAMETER, got %lu\n", error);
    HeapFree( GetProcessHeap(), 0, dirW );

    len = 0;
    SetLastError( 0xdeadbeef );
    ret = GetUserProfileDirectoryW( token, NULL, &len );
    error = GetLastError();
    ok(!ret, "expected failure\n");
    ok(error == ERROR_INSUFFICIENT_BUFFER, "expected ERROR_INSUFFICIENT_BUFFER, got %lu\n", error);
    ok(len, "expected len > 0\n");

    len = SHRT_MAX;
    SetLastError( 0xdeadbeef );
    ret = GetUserProfileDirectoryW( token, NULL, &len );
    error = GetLastError();
    ok(!ret, "expected failure\n");
    ok(error == ERROR_INSUFFICIENT_BUFFER, "expected ERROR_INSUFFICIENT_BUFFER, got %lu\n", error);
    ok(len != SHRT_MAX, "expected not SHRT_MAX, got %lu\n", len);

    dirW = HeapAlloc( GetProcessHeap(), HEAP_ZERO_MEMORY, len * sizeof(WCHAR) );
    SetLastError( 0xdeadbeef );
    ret = GetUserProfileDirectoryW( token, dirW, &len );
    ok(ret, "expected success %lu\n", GetLastError());
    ok(len, "expected len > 0\n");
    ok(lstrlenW( dirW ) == len - 1, "length mismatch %d != %ld - 1\n", lstrlenW( dirW ), len );
    HeapFree( GetProcessHeap(), 0, dirW );

    len2 = 0;
    dirW = HeapAlloc( GetProcessHeap(), HEAP_ZERO_MEMORY, 32 * sizeof(WCHAR) );
    SetLastError( 0xdeadbeef );
    ret = GetUserProfileDirectoryW( token, dirW, &len2 );
    error = GetLastError();
    ok(!ret, "expected failure\n");
    HeapFree( GetProcessHeap(), 0, dirW );
    if (error == ERROR_INSUFFICIENT_BUFFER)
        ok(len2 == len, "expected %ld, got %ld\n", len, len2);
    else
        ok(broken(error == ERROR_INVALID_PARAMETER) /* win10 1809+ */,
           "unexpected error %lu\n", error);

    CloseHandle( token );
}

static void test_appcontainer_sid(void)
{
    static const struct
    {
        const WCHAR *name;
        const char *sid;
    } cases[] =
    {
        { L"test", "S-1-15-2-1980125950-1037672881-421768107-1949737198-2922275827-507320043-1582245000" },
        { L"TEST", "S-1-15-2-1980125950-1037672881-421768107-1949737198-2922275827-507320043-1582245000" },
        { L"WineExplorer.MixedCase_01", "S-1-15-2-3520518378-1338609999-3243366982-3993260403-3393427587-956535139-1620658767" },
        { L"wineexplorer.mixedcase_01", "S-1-15-2-3520518378-1338609999-3243366982-3993260403-3393427587-956535139-1620658767" },
        { L"W\x00e4ne\x03a3", "S-1-15-2-1925959860-2464893839-2425465101-3504107519-2374159773-1197180585-2285453026" },
        { L"a/b:*? ", "S-1-15-2-4173701422-852867342-4044399721-1874327424-3122796747-664920408-875619919" }
    };
    SID_IDENTIFIER_AUTHORITY authority = { SECURITY_APP_PACKAGE_AUTHORITY };
    HRESULT (WINAPI *derive)(PCWSTR, PSID *);
    WCHAR name[66], path[MAX_PATH];
    PSID sid, again, other;
    unsigned int i, length;
    HRESULT hr;
    char *text;
    BOOL ret;

    derive = (void *)GetProcAddress( GetModuleHandleW(L"userenv.dll"), "DeriveAppContainerSidFromAppContainerName" );
    if (!derive)
    {
        win_skip("DeriveAppContainerSidFromAppContainerName is not available\n");
        return;
    }
    GetModuleFileNameW( GetModuleHandleW(L"userenv.dll"), path, ARRAY_SIZE(path) );
    trace("Testing userenv from %s\n", wine_dbgstr_w(path));
    sid = (PSID)0xdeadbeef;
    hr = derive( NULL, &sid );
    ok(hr == E_INVALIDARG && sid == (PSID)0xdeadbeef, "NULL name: %#lx, %p\n", hr, sid);
    hr = derive( L"", &sid );
    ok(hr == E_INVALIDARG && sid == (PSID)0xdeadbeef, "Empty name: %#lx, %p\n", hr, sid);
    hr = derive( L"test", NULL );
    ok(hr == E_INVALIDARG, "NULL output: %#lx\n", hr);
    for (i = 0; i < ARRAY_SIZE(cases); ++i)
    {
        winetest_push_context("case %u", i);
        sid = NULL;
        hr = derive( cases[i].name, &sid );
        ok(hr == S_OK && sid != NULL, "derive returned %#lx, %p\n", hr, sid);
        if (hr == S_OK && sid)
        {
            ok(IsValidSid(sid), "Invalid SID\n");
            ok(*GetSidSubAuthorityCount(sid) == 8, "Wrong subauthority count\n");
            ok(!memcmp(GetSidIdentifierAuthority(sid), &authority, sizeof(authority)), "Wrong authority\n");
            ok(*GetSidSubAuthority(sid, 0) == SECURITY_APP_PACKAGE_BASE_RID, "Wrong base RID\n");
            text = NULL;
            ret = ConvertSidToStringSidA( sid, &text );
            ok(ret, "ConvertSidToStringSidA failed: %lu\n", GetLastError());
            if (ret) ok(!strcmp(text, cases[i].sid), "SID %s != %s\n", text, cases[i].sid);
            LocalFree( text );
            again = NULL;
            hr = derive( cases[i].name, &again );
            ok(hr == S_OK && again != NULL, "Repeat failed: %#lx\n", hr);
            if (again) { ok(EqualSid(sid, again), "Repeat differs\n"); FreeSid(again); }
            ok(!FreeSid(sid), "FreeSid failed\n");
        }
        winetest_pop_context();
    }
    sid = other = NULL;
    hr = derive( L"test", &sid );
    ok(hr == S_OK, "test failed %#lx\n", hr);
    hr = derive( L"other", &other );
    ok(hr == S_OK, "other failed %#lx\n", hr);
    if (sid && other) ok(!EqualSid(sid, other), "Different names returned same SID\n");
    FreeSid(sid); FreeSid(other);
    for (length = 1; length <= 65; ++length)
    {
        if (length != 1 && length != 63 && length != 64 && length != 65) continue;
        for (i = 0; i < length; ++i) name[i] = 'A';
        name[length] = 0;
        sid = (PSID)0xdeadbeef;
        hr = derive( name, &sid );
        if (length == 65)
            ok(hr == E_INVALIDARG && sid == (PSID)0xdeadbeef, "Length65: %#lx, %p\n", hr, sid);
        else
        {
            ok(hr == S_OK && sid != (PSID)0xdeadbeef && sid, "Length%u: %#lx, %p\n", length, hr, sid);
            if (hr == S_OK && sid) FreeSid(sid);
        }
    }
}

static void test_appcontainer_profile(void)
{
    WCHAR test_name[64];
    static const WCHAR test_display[] = L"WineExplorer Test Container";
    static const WCHAR test_desc[] = L"Test container description";
    HRESULT (WINAPI *pCreateAppContainerProfile)(PCWSTR, PCWSTR, PCWSTR, SID_AND_ATTRIBUTES *, DWORD, PSID *);
    HRESULT (WINAPI *pDeleteAppContainerProfile)(PCWSTR);
    HRESULT (WINAPI *pGetAppContainerFolderPath)(PCWSTR, PWSTR *);
    WCHAR key_path[512];
    WCHAR moniker[256];
    WCHAR local_app_data[MAX_PATH];
    WCHAR expected_folder[MAX_PATH];
    PSID sid = NULL, sid2 = NULL;
    PWSTR folder_path = NULL;
    DWORD type, size, len;
    HKEY hkey;
    HRESULT hr;
    LSTATUS status;
    WCHAR *sid_str_w = NULL;
    DWORD attr;

    pCreateAppContainerProfile = (void *)GetProcAddress( GetModuleHandleW(L"userenv.dll"), "CreateAppContainerProfile" );
    pDeleteAppContainerProfile = (void *)GetProcAddress( GetModuleHandleW(L"userenv.dll"), "DeleteAppContainerProfile" );
    pGetAppContainerFolderPath = (void *)GetProcAddress( GetModuleHandleW(L"userenv.dll"), "GetAppContainerFolderPath" );

    if (!pCreateAppContainerProfile || !pDeleteAppContainerProfile)
    {
        win_skip("CreateAppContainerProfile / DeleteAppContainerProfile not available\n");
        return;
    }

    /* Never remove a profile from a prior run. A duplicate is left untouched. */
    swprintf( test_name, ARRAY_SIZE(test_name), L"WexProfile_%lu_%lu", GetCurrentProcessId(), GetTickCount() );
    len = GetEnvironmentVariableW( L"LOCALAPPDATA", local_app_data, ARRAY_SIZE(local_app_data) );
    if (!len || len >= ARRAY_SIZE(local_app_data))
    {
        skip("LOCALAPPDATA unavailable or too long; profile tests skipped\n");
        return;
    }
    if (swprintf( expected_folder, ARRAY_SIZE(expected_folder), L"%s\\Packages\\%s", local_app_data, test_name ) <= 0)
    {
        skip("Generated profile path is too long\n");
        return;
    }
    attr = GetFileAttributesW( expected_folder );
    if (attr != INVALID_FILE_ATTRIBUTES || (GetLastError() != ERROR_FILE_NOT_FOUND && GetLastError() != ERROR_PATH_NOT_FOUND))
    {
        skip("Generated profile path exists or cannot be inspected; leaving it untouched\n");
        return;
    }

    /* Parameter validation */
    sid = (PSID)0xdeadbeef;
    hr = pCreateAppContainerProfile( NULL, test_display, test_desc, NULL, 0, &sid );
    ok(hr == E_INVALIDARG && sid == (PSID)0xdeadbeef, "NULL name: %#lx, %p\n", hr, sid);

    hr = pCreateAppContainerProfile( L"", test_display, test_desc, NULL, 0, &sid );
    ok(hr == E_INVALIDARG && sid == (PSID)0xdeadbeef, "empty name: %#lx, %p\n", hr, sid);

    hr = pCreateAppContainerProfile( test_name, test_display, test_desc, NULL, 0, NULL );
    ok(hr == E_INVALIDARG, "NULL sid out: %#lx\n", hr);

    /* Traversal and separator validation */
    hr = pCreateAppContainerProfile( L"../invalid", test_display, test_desc, NULL, 0, &sid );
    ok(hr == HRESULT_FROM_WIN32(ERROR_INVALID_NAME), "expected ERROR_INVALID_NAME for ../, got %#lx\n", hr);

    hr = pCreateAppContainerProfile( L"invalid/name", test_display, test_desc, NULL, 0, &sid );
    ok(hr == HRESULT_FROM_WIN32(ERROR_INVALID_NAME), "expected ERROR_INVALID_NAME for /, got %#lx\n", hr);

    hr = pCreateAppContainerProfile( L"invalid\\name", test_display, test_desc, NULL, 0, &sid );
    ok(hr == HRESULT_FROM_WIN32(ERROR_INVALID_NAME), "expected ERROR_INVALID_NAME for \\, got %#lx\n", hr);

    hr = pDeleteAppContainerProfile( L"../invalid" );
    ok(hr == HRESULT_FROM_WIN32(ERROR_INVALID_NAME), "expected ERROR_INVALID_NAME on delete ../, got %#lx\n", hr);

    /* Valid creation */
    sid = NULL;
    hr = pCreateAppContainerProfile( test_name, test_display, test_desc, NULL, 0, &sid );
    if (hr == HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS))
    {
        skip("Generated profile name already exists; leaving it untouched\n");
        if (sid) FreeSid( sid );
        return;
    }
    ok(hr == S_OK && sid != NULL, "CreateAppContainerProfile failed: %#lx, %p\n", hr, sid);
    if (FAILED(hr)) return;
    if (!sid)
    {
        pDeleteAppContainerProfile( test_name ); /* successful creation belongs to this test */
        return;
    }

    ok(IsValidSid(sid), "Invalid SID returned\n");

    ConvertSidToStringSidW( sid, &sid_str_w );
    ok(sid_str_w != NULL, "ConvertSidToStringSidW failed\n");

    /* Verify registry mapping under HKCU\Software\Classes\Local Settings\... */
    swprintf( key_path, ARRAY_SIZE(key_path),
              L"Software\\Classes\\Local Settings\\Software\\Microsoft\\Windows\\CurrentVersion\\AppContainer\\Mappings\\%s",
              sid_str_w );
    status = RegOpenKeyExW( HKEY_CURRENT_USER, key_path, 0, KEY_READ, &hkey );
    ok(status == ERROR_SUCCESS, "Registry mapping key not found: %ld\n", status);
    if (status == ERROR_SUCCESS)
    {
        size = sizeof(moniker);
        status = RegQueryValueExW( hkey, L"Moniker", NULL, &type, (BYTE *)moniker, &size );
        ok(status == ERROR_SUCCESS, "RegQueryValueExW(Moniker) failed: %ld\n", status);
        ok(!wcsicmp(moniker, test_name), "Moniker mismatch: %s != %s\n", wine_dbgstr_w(moniker), wine_dbgstr_w(test_name));
        RegCloseKey( hkey );
    }

    /* Verify folder creation on disk */
    len = GetEnvironmentVariableW( L"LOCALAPPDATA", local_app_data, ARRAY_SIZE(local_app_data) );
    if (len && len < ARRAY_SIZE(local_app_data))
    {
        swprintf( expected_folder, ARRAY_SIZE(expected_folder), L"%s\\Packages\\%s\\AC", local_app_data, test_name );
        attr = GetFileAttributesW( expected_folder );
        ok(attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY),
           "Expected folder does not exist: %s (attr=%lx)\n", wine_dbgstr_w(expected_folder), attr);

        /* AC carries a Low label that what is in it inherits (measured on Windows 11) */
        {
            union { SECURITY_DESCRIPTOR_RELATIVE sd; char buf[512]; } u;
            SYSTEM_MANDATORY_LABEL_ACE *ace = NULL;
            BOOL present = FALSE, defaulted;
            DWORD needed, rid = 0;
            PACL sacl = NULL;
            HANDLE dir = CreateFileW( expected_folder, READ_CONTROL, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                      NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL );

            if (dir != INVALID_HANDLE_VALUE &&
                GetKernelObjectSecurity( dir, LABEL_SECURITY_INFORMATION, &u, sizeof(u), &needed ) &&
                GetSecurityDescriptorSacl( &u, &present, &sacl, &defaulted ) && present && sacl && sacl->AceCount &&
                GetAce( sacl, 0, (void **)&ace ) && ace->Header.AceType == SYSTEM_MANDATORY_LABEL_ACE_TYPE)
                rid = *GetSidSubAuthority( &ace->SidStart, *GetSidSubAuthorityCount( &ace->SidStart ) - 1 );
            if (dir != INVALID_HANDLE_VALUE) CloseHandle( dir );
            ok(rid == SECURITY_MANDATORY_LOW_RID && (ace->Header.AceFlags & (OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE)) ==
               (OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE), "AC: label %#lx flags %#x\n", rid, ace ? ace->Header.AceFlags : 0);
        }
    }

    /* Duplicate creation must fail with ERROR_ALREADY_EXISTS */
    sid2 = NULL;
    hr = pCreateAppContainerProfile( test_name, test_display, test_desc, NULL, 0, &sid2 );
    ok(hr == HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS), "expected ERROR_ALREADY_EXISTS on duplicate, got %#lx\n", hr);
    if (sid2) FreeSid(sid2);

    /* Test GetAppContainerFolderPath */
    if (pGetAppContainerFolderPath)
    {
        folder_path = NULL;
        hr = pGetAppContainerFolderPath( NULL, &folder_path );
        ok(hr == E_INVALIDARG, "NULL sid to GetAppContainerFolderPath: %#lx\n", hr);

        hr = pGetAppContainerFolderPath( sid_str_w, NULL );
        ok(hr == E_INVALIDARG, "NULL path out to GetAppContainerFolderPath: %#lx\n", hr);

        hr = pGetAppContainerFolderPath( L"invalid_sid", &folder_path );
        ok(hr == HRESULT_FROM_WIN32(ERROR_INVALID_SID), "invalid SID: %#lx\n", hr);

        hr = pGetAppContainerFolderPath( L"S-1-15-2-999999-999999", &folder_path );
        ok(hr == HRESULT_FROM_WIN32(4250 /* ERROR_NOT_APPCONTAINER */), "nonexistent SID: %#lx\n", hr);

        folder_path = NULL;
        hr = pGetAppContainerFolderPath( sid_str_w, &folder_path );
        ok(hr == S_OK && folder_path != NULL, "GetAppContainerFolderPath failed: %#lx, %p\n", hr, folder_path);
        if (hr == S_OK && folder_path)
        {
            ok(!wcsicmp(folder_path, expected_folder), "Folder path mismatch: %s != %s\n",
               wine_dbgstr_w(folder_path), wine_dbgstr_w(expected_folder));
            CoTaskMemFree( folder_path );
        }

        /* Test GetAppContainerFolderPath with corrupt registry data */
        {
            WCHAR mock_name[64], mock_key[512];
            WCHAR *mock_sid = NULL;
            PSID mock_sid_value = NULL;
            DWORD disposition;
            HRESULT (WINAPI *pDerive)(PCWSTR, PSID *);
            HKEY hmock;
            BYTE corrupt_bytes[] = { 'b', 'a', 'd' }; /* odd length, not WCHAR aligned */
            WCHAR unterminated[] = { 'b', 'a', 'd', '!', 'x' }; /* not NUL-terminated */
            WCHAR traversal_moniker[] = L"..\\traversal";

            swprintf( mock_name, ARRAY_SIZE(mock_name), L"WexMock_%lu_%lu", GetCurrentProcessId(), GetTickCount() );
            pDerive = (void *)GetProcAddress( GetModuleHandleW(L"userenv.dll"), "DeriveAppContainerSidFromAppContainerName" );
            if (pDerive && pDerive( mock_name, &mock_sid_value ) == S_OK &&
                ConvertSidToStringSidW( mock_sid_value, &mock_sid ))
            {
                swprintf( mock_key, ARRAY_SIZE(mock_key),
                          L"Software\\Classes\\Local Settings\\Software\\Microsoft\\Windows\\CurrentVersion\\AppContainer\\Mappings\\%s",
                          mock_sid );
                status = RegCreateKeyExW( HKEY_CURRENT_USER, mock_key, 0, NULL, 0, KEY_READ | KEY_WRITE, NULL, &hmock, &disposition );
                if (status == ERROR_SUCCESS && disposition == REG_OPENED_EXISTING_KEY)
                {
                    RegCloseKey( hmock );
                    skip("Generated mock mapping already exists; leaving it untouched\n");
                }
                else if (status == ERROR_SUCCESS)
                {
                    /* Odd byte count / unaligned */
                    RegSetValueExW( hmock, L"Moniker", 0, REG_SZ, corrupt_bytes, sizeof(corrupt_bytes) );
                    folder_path = NULL;
                    hr = pGetAppContainerFolderPath( mock_sid, &folder_path );
                    ok(hr == HRESULT_FROM_WIN32(ERROR_INVALID_DATA), "expected ERROR_INVALID_DATA for odd bytes, got %#lx\n", hr);

                    /* Corrupt: REG_BINARY instead of REG_SZ */
                    RegSetValueExW( hmock, L"Moniker", 0, REG_BINARY, corrupt_bytes, 2 );
                    folder_path = NULL;
                    hr = pGetAppContainerFolderPath( mock_sid, &folder_path );
                    ok(hr == HRESULT_FROM_WIN32(ERROR_INVALID_DATA), "expected ERROR_INVALID_DATA for REG_BINARY, got %#lx\n", hr);

                    /* Corrupt: unterminated string */
                    RegSetValueExW( hmock, L"Moniker", 0, REG_SZ, (BYTE *)unterminated, 4 * sizeof(WCHAR) );
                    folder_path = NULL;
                    hr = pGetAppContainerFolderPath( mock_sid, &folder_path );
                    ok(hr == HRESULT_FROM_WIN32(ERROR_INVALID_DATA), "expected ERROR_INVALID_DATA for unterminated, got %#lx\n", hr);

                    /* Traversal in stored moniker */
                    RegSetValueExW( hmock, L"Moniker", 0, REG_SZ, (BYTE *)traversal_moniker, (wcslen(traversal_moniker) + 1) * sizeof(WCHAR) );
                    folder_path = NULL;
                    hr = pGetAppContainerFolderPath( mock_sid, &folder_path );
                    ok(hr == HRESULT_FROM_WIN32(ERROR_INVALID_NAME), "expected ERROR_INVALID_NAME for traversal moniker, got %#lx\n", hr);

                    RegCloseKey( hmock );
                    RegDeleteKeyW( HKEY_CURRENT_USER, mock_key );
                }
                else ok(0, "Failed to create mock mapping: %ld\n", status);
            }
            else ok(0, "Failed to derive mock SID\n");
            LocalFree( mock_sid );
            if (mock_sid_value) FreeSid( mock_sid_value );
        }
    }
    else
    {
        win_skip("GetAppContainerFolderPath not available\n");
    }

    /* Test DeleteAppContainerProfile */
    hr = pDeleteAppContainerProfile( NULL );
    ok(hr == E_INVALIDARG, "NULL name to DeleteAppContainerProfile: %#lx\n", hr);

    hr = pDeleteAppContainerProfile( test_name );
    ok(hr == S_OK, "DeleteAppContainerProfile failed: %#lx\n", hr);

    /* Verify registry mapping removed */
    status = RegOpenKeyExW( HKEY_CURRENT_USER, key_path, 0, KEY_READ, &hkey );
    ok(status == ERROR_FILE_NOT_FOUND, "Registry mapping should be deleted: %ld\n", status);
    if (status == ERROR_SUCCESS) RegCloseKey( hkey );

    LocalFree( sid_str_w );
    FreeSid( sid );

    /* P1: Deleting a missing profile must preserve unowned directories and sentinel files on disk */
    {
        WCHAR unreg_name[64];
        WCHAR unreg_pkg[MAX_PATH], unreg_ac[MAX_PATH], unreg_sentinel[MAX_PATH];
        HANDLE hfile;
        HRESULT (WINAPI *pDerive)(PCWSTR, PSID *);
        PSID unreg_sid = NULL;
        WCHAR *unreg_sid_str = NULL;
        WCHAR unreg_key[512];
        BOOL mapping_missing = FALSE;
        BOOL created_pkg = FALSE;
        BOOL created_ac = FALSE;
        BOOL created_sentinel = FALSE;

        swprintf( unreg_name, ARRAY_SIZE(unreg_name), L"WexUnreg_%lu_%lu", GetCurrentProcessId(), GetTickCount() );
        swprintf( unreg_pkg, ARRAY_SIZE(unreg_pkg), L"%s\\Packages\\%s", local_app_data, unreg_name );
        swprintf( unreg_ac, ARRAY_SIZE(unreg_ac), L"%s\\Packages\\%s\\AC", local_app_data, unreg_name );
        swprintf( unreg_sentinel, ARRAY_SIZE(unreg_sentinel), L"%s\\Packages\\%s\\sentinel.txt", local_app_data, unreg_name );

        pDerive = (void *)GetProcAddress( GetModuleHandleW(L"userenv.dll"), "DeriveAppContainerSidFromAppContainerName" );
        if (pDerive && pDerive( unreg_name, &unreg_sid ) == S_OK && ConvertSidToStringSidW( unreg_sid, &unreg_sid_str ))
        {
            swprintf( unreg_key, ARRAY_SIZE(unreg_key),
                      L"Software\\Classes\\Local Settings\\Software\\Microsoft\\Windows\\CurrentVersion\\AppContainer\\Mappings\\%s", unreg_sid_str );
            status = RegOpenKeyExW( HKEY_CURRENT_USER, unreg_key, 0, KEY_READ, &hkey );
            if (status == ERROR_FILE_NOT_FOUND || status == ERROR_PATH_NOT_FOUND) mapping_missing = TRUE;
            else if (status == ERROR_SUCCESS) RegCloseKey( hkey );
        }
        if (!mapping_missing) skip("Generated missing-profile mapping exists or cannot be inspected; leaving it untouched\n");
        LocalFree( unreg_sid_str );
        if (unreg_sid) FreeSid( unreg_sid );

        attr = GetFileAttributesW( unreg_pkg );
        if (attr != INVALID_FILE_ATTRIBUTES)
        {
            skip( "Target test directory %s already exists; failing closed to protect existing data\n", wine_dbgstr_w(unreg_pkg) );
        }
        else
        {
            if (CreateDirectoryW( unreg_pkg, NULL ))
                created_pkg = TRUE;
            else
                ok( 0, "Failed to create unreg_pkg dir: %lu\n", GetLastError() );

            if (created_pkg && CreateDirectoryW( unreg_ac, NULL ))
                created_ac = TRUE;
            else if (created_pkg)
                ok( 0, "Failed to create unreg_ac dir: %lu\n", GetLastError() );

            if (created_pkg)
            {
                hfile = CreateFileW( unreg_sentinel, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL );
                if (hfile != INVALID_HANDLE_VALUE)
                {
                    created_sentinel = TRUE;
                    CloseHandle( hfile );
                }
                else
                    ok( 0, "Failed to create sentinel file with CREATE_NEW: %lu\n", GetLastError() );
            }

            if (created_pkg && created_ac && created_sentinel && mapping_missing)
            {
                hr = pDeleteAppContainerProfile( unreg_name );
                ok(hr == S_OK, "DeleteAppContainerProfile missing profile failed: %#lx\n", hr);

                attr = GetFileAttributesW( unreg_pkg );
                ok(attr != INVALID_FILE_ATTRIBUTES || broken(attr == INVALID_FILE_ATTRIBUTES /* win8+ */),
                   "Unowned profile directory should be preserved: %s (attr=%lu)\n", wine_dbgstr_w(unreg_pkg), attr);

                attr = GetFileAttributesW( unreg_ac );
                ok(attr != INVALID_FILE_ATTRIBUTES || broken(attr == INVALID_FILE_ATTRIBUTES /* win8+ */),
                   "Unowned empty AC directory should be preserved: %s (attr=%lu)\n", wine_dbgstr_w(unreg_ac), attr);

                attr = GetFileAttributesW( unreg_sentinel );
                ok(attr != INVALID_FILE_ATTRIBUTES || broken(attr == INVALID_FILE_ATTRIBUTES /* win8+ */),
                   "Unowned sentinel file should be preserved: %s (attr=%lu)\n", wine_dbgstr_w(unreg_sentinel), attr);
            }

            /* Cleanup only positively owned artifacts */
            if (created_sentinel) DeleteFileW( unreg_sentinel );
            if (created_ac) RemoveDirectoryW( unreg_ac );
            if (created_pkg) RemoveDirectoryW( unreg_pkg );
        }
    }

    /* P2: CreateAppContainerProfile with file collision at AC directory (hardened isolated test) */
    {
        WCHAR collision_name[64];
        WCHAR coll_pkg[MAX_PATH], coll_ac[MAX_PATH], coll_key[512];
        HRESULT (WINAPI *pDerive)(PCWSTR, PSID *);
        PSID sid_coll = NULL, derived_sid = NULL;
        WCHAR *derived_sid_str = NULL;
        HANDLE hfile;
        BOOL created_pkg = FALSE;
        BOOL created_coll_file = FALSE;
        BOOL profile_registered = FALSE;

        swprintf( collision_name, ARRAY_SIZE(collision_name), L"WexColl_%lu_%lu", GetCurrentProcessId(), GetTickCount() );
        swprintf( coll_pkg, ARRAY_SIZE(coll_pkg), L"%s\\Packages\\%s", local_app_data, collision_name );
        swprintf( coll_ac, ARRAY_SIZE(coll_ac), L"%s\\Packages\\%s\\AC", local_app_data, collision_name );

        attr = GetFileAttributesW( coll_pkg );
        if (attr != INVALID_FILE_ATTRIBUTES)
        {
            skip( "Target collision test directory %s already exists; failing closed to protect existing data\n", wine_dbgstr_w(coll_pkg) );
        }
        else
        {
            if (CreateDirectoryW( coll_pkg, NULL ))
                created_pkg = TRUE;
            else
                ok( 0, "Failed to create coll_pkg dir: %lu\n", GetLastError() );

            if (created_pkg)
            {
                hfile = CreateFileW( coll_ac, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL );
                if (hfile != INVALID_HANDLE_VALUE)
                {
                    created_coll_file = TRUE;
                    CloseHandle( hfile );
                }
                else
                    ok( 0, "Failed to create collision file with CREATE_NEW: %lu\n", GetLastError() );
            }

            if (created_pkg && created_coll_file)
            {
                hr = pCreateAppContainerProfile( collision_name, test_display, test_desc, NULL, 0, &sid_coll );
                ok(FAILED(hr) || broken(hr == S_OK /* win8+ replaces file */),
                   "CreateAppContainerProfile should fail on file collision: %#lx\n", hr);
                if (SUCCEEDED(hr))
                {
                    profile_registered = TRUE;
                    if (sid_coll) FreeSid( sid_coll );
                }

                /* File must be preserved, not converted to directory or deleted */
                attr = GetFileAttributesW( coll_ac );
                ok((attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY)) ||
                   broken(attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_DIRECTORY) /* win8+ */),
                   "Collision file should remain a regular file: %s (attr=%lu)\n", wine_dbgstr_w(coll_ac), attr);

                /* Verify registration was rolled back / not present */
                pDerive = (void *)GetProcAddress( GetModuleHandleW(L"userenv.dll"), "DeriveAppContainerSidFromAppContainerName" );
                if (pDerive && pDerive( collision_name, &derived_sid ) == S_OK)
                {
                    if (ConvertSidToStringSidW( derived_sid, &derived_sid_str ))
                    {
                        swprintf( coll_key, ARRAY_SIZE(coll_key),
                                  L"Software\\Classes\\Local Settings\\Software\\Microsoft\\Windows\\CurrentVersion\\AppContainer\\Mappings\\%s",
                                  derived_sid_str );
                        status = RegOpenKeyExW( HKEY_CURRENT_USER, coll_key, 0, KEY_READ, &hkey );
                        ok(status == ERROR_FILE_NOT_FOUND || broken(status == ERROR_SUCCESS /* win8+ */),
                           "Registration should be rolled back on failure: %ld\n", status);
                        if (status == ERROR_SUCCESS) RegCloseKey( hkey );
                        LocalFree( derived_sid_str );
                    }
                    FreeSid( derived_sid );
                }
            }

            /* Cleanup only positively owned artifacts */
            if (profile_registered) pDeleteAppContainerProfile( collision_name );
            if (created_coll_file) DeleteFileW( coll_ac );
            if (created_pkg) RemoveDirectoryW( coll_pkg );
        }
    }
}

START_TEST(userenv)
{
    pIsWow64Process = (void*)GetProcAddress(GetModuleHandleA("kernel32.dll"), "IsWow64Process");

    test_create_env();
    test_profile_list_env();
    test_get_profiles_dir();
    test_get_user_profile_dir();
    test_appcontainer_sid();
    test_appcontainer_profile();
}

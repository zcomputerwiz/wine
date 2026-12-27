/*
 * Implementation of userenv.dll
 *
 * Copyright 2006 Mike McCormack for CodeWeavers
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

#include "ntstatus.h"
#include "windef.h"
#include "winbase.h"
#include "winreg.h"
#include "winternl.h"
#include "winnls.h"
#include "sddl.h"
#include "objbase.h"
#include "userenv.h"
#include "bcrypt.h"
#include "lmcons.h"

#include "wine/debug.h"
#include "wine/server.h"
#include "wine/wex_profile.h"

WINE_DEFAULT_DEBUG_CHANNEL( userenv );

/* kernelbase AppContainer registration APIs, resolved at load time so userenv does not take a
 * hard link-time dependency on kernelbase for these calls (and matches how the fork's own
 * security tests reference them). kernelbase is always present in a running session. */
static HRESULT (WINAPI *pAppContainerRegisterSid)( PSID sid, LPCWSTR moniker, LPCWSTR display_name );
static HRESULT (WINAPI *pAppContainerUnregisterSid)( PSID sid );
static INIT_ONCE reg_procs_once = INIT_ONCE_STATIC_INIT;

static BOOL WINAPI init_reg_procs( INIT_ONCE *once, void *param, void **context )
{
    HMODULE h = GetModuleHandleW( L"kernelbase.dll" );
    if (h)
    {
        pAppContainerRegisterSid   = (HRESULT (WINAPI *)( PSID, LPCWSTR, LPCWSTR ))
                                       GetProcAddress( h, "AppContainerRegisterSid" );
        pAppContainerUnregisterSid = (HRESULT (WINAPI *)( PSID ))
                                       GetProcAddress( h, "AppContainerUnregisterSid" );
    }
    return TRUE;
}

static void load_appcontainer_reg_procs(void)
{
    InitOnceExecuteOnce( &reg_procs_once, init_reg_procs, NULL, NULL );
}

/***********************************************************************
 * DeriveAppContainerSidFromAppContainerName (USERENV.@)
 */
HRESULT WINAPI DeriveAppContainerSidFromAppContainerName( const WCHAR *name, PSID *sid )
{
    SID_IDENTIFIER_AUTHORITY authority = { SECURITY_APP_PACKAGE_AUTHORITY };
    BCRYPT_ALG_HANDLE algorithm = NULL;
    BCRYPT_HASH_HANDLE hash = NULL;
    WCHAR lower[64];
    BYTE digest[32];
    DWORD values[7];
    unsigned int length, i;
    NTSTATUS status;
    PSID result;

    if (!name || !sid) return E_INVALIDARG;
    for (length = 0; length < ARRAY_SIZE(lower) && name[length]; ++length)
        lower[length] = RtlDowncaseUnicodeChar( name[length] );
    if (!length || name[length]) return E_INVALIDARG;

    status = BCryptOpenAlgorithmProvider( &algorithm, BCRYPT_SHA256_ALGORITHM, NULL, 0 );
    if (!status) status = BCryptCreateHash( algorithm, &hash, NULL, 0, NULL, 0, 0 );
    if (!status) status = BCryptHashData( hash, (BYTE *)lower, length * sizeof(WCHAR), 0 );
    if (!status) status = BCryptFinishHash( hash, digest, sizeof(digest), 0 );
    if (hash) BCryptDestroyHash( hash );
    if (algorithm) BCryptCloseAlgorithmProvider( algorithm, 0 );
    if (status) return HRESULT_FROM_NT( status );

    for (i = 0; i < ARRAY_SIZE(values); ++i)
        values[i] = digest[4 * i] | (DWORD)digest[4 * i + 1] << 8 |
                    (DWORD)digest[4 * i + 2] << 16 | (DWORD)digest[4 * i + 3] << 24;
    if (!AllocateAndInitializeSid( &authority, SECURITY_APP_PACKAGE_RID_COUNT,
                                  SECURITY_APP_PACKAGE_BASE_RID, values[0], values[1], values[2],
                                  values[3], values[4], values[5], values[6], &result ))
        return HRESULT_FROM_WIN32( GetLastError() );
    *sid = result;
    return S_OK;
}

static BOOL get_reg_value(WCHAR *env, HKEY hkey, const WCHAR *name, WCHAR *val, DWORD size)
{
    DWORD type, res_size=0;

    if (RegQueryValueExW(hkey, name, 0, &type, NULL, &res_size) != ERROR_SUCCESS)
        return FALSE;

    if (type == REG_SZ)
    {
        if (res_size > size)
            return FALSE;

        return RegQueryValueExW(hkey, name, 0, NULL, (BYTE*)val, &size) == ERROR_SUCCESS;
    }
    else if (type == REG_EXPAND_SZ)
    {
        UNICODE_STRING us_buf, us_expanded;
        WCHAR *buf = HeapAlloc(GetProcessHeap(), 0, res_size);
        if (!buf)
            return FALSE;

        if (RegQueryValueExW(hkey, name, 0, NULL, (BYTE*)buf, &res_size) != ERROR_SUCCESS)
        {
            HeapFree(GetProcessHeap(), 0, buf);
            return FALSE;
        }

        RtlInitUnicodeString(&us_buf, buf);
        us_expanded.Buffer = val;
        us_expanded.MaximumLength = size;
        if (RtlExpandEnvironmentStrings_U(env, &us_buf, &us_expanded, &size) != STATUS_SUCCESS)
        {
            HeapFree(GetProcessHeap(), 0, buf);
            return FALSE;
        }

        HeapFree(GetProcessHeap(), 0, buf);
        return TRUE;
    }

    return FALSE;
}

static void set_env_var( WCHAR **env, const WCHAR *name, const WCHAR *val )
{
    UNICODE_STRING nameW, valW;

    RtlInitUnicodeString( &nameW, name );
    RtlInitUnicodeString( &valW, val );
    RtlSetEnvironmentVariable( env, &nameW, &valW );
}

static void set_registry_variables(WCHAR **env, HKEY hkey, DWORD type, BOOL set_path)
{
    UNICODE_STRING us_name, us_value;
    WCHAR name[1024], value[1024];
    DWORD ret, index, size;

    for (index = 0; ; index++)
    {
        size = ARRAY_SIZE(name);
        ret = RegEnumValueW(hkey, index, name, &size, NULL, NULL, NULL, NULL);
        if (ret != ERROR_SUCCESS)
            break;

        if (!wcsicmp(name, L"SystemRoot")) continue;
        if (!wcsicmp(name, L"SystemDrive")) continue;

        RtlInitUnicodeString(&us_name, name);
        us_value.Buffer = value;
        us_value.MaximumLength = sizeof(value);
        if (!wcsicmp(name, L"PATH") &&
                !RtlQueryEnvironmentVariable_U(*env, &us_name, &us_value))
        {
            if (!set_path)
                continue;

            size = lstrlenW(value)+1;
            if (!get_reg_value(*env, hkey, name, value+size,
                        sizeof(value)-size*sizeof(WCHAR)))
                continue;

            value[size] = ';';
            set_env_var(env, name, value);
            continue;
        }

        if (get_reg_value(*env, hkey, name, value, sizeof(value)) && value[0])
            set_env_var(env, name, value);
    }
}

static void set_wow64_environment(WCHAR **env)
{
    WCHAR buf[64];
    HKEY hkey;
    BOOL is_win64 = (sizeof(void *) > sizeof(int));
    BOOL is_wow64;

    IsWow64Process( GetCurrentProcess(), &is_wow64 );

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"Software\\Microsoft\\Windows\\CurrentVersion",
            0, KEY_READ|KEY_WOW64_64KEY, &hkey))
        return;

    /* set the ProgramFiles variables */

    if (get_reg_value(*env, hkey, L"ProgramFilesDir", buf, sizeof(buf)))
    {
        if (is_win64 || is_wow64) set_env_var(env, L"ProgramW6432", buf);
        if (is_win64 || !is_wow64) set_env_var(env, L"ProgramFiles", buf);
    }
    if (get_reg_value(*env, hkey, L"ProgramFilesDir (x86)", buf, sizeof(buf)))
    {
        if (is_win64 || is_wow64) set_env_var(env, L"ProgramFiles(x86)", buf);
        if (is_wow64) set_env_var(env, L"ProgramFiles", buf);
    }

    /* set the CommonProgramFiles variables */

    if (get_reg_value(*env, hkey, L"CommonFilesDir", buf, sizeof(buf)))
    {
        if (is_win64 || is_wow64) set_env_var(env, L"CommonProgramW6432", buf);
        if (is_win64 || !is_wow64) set_env_var(env, L"CommonProgramFiles", buf);
    }
    if (get_reg_value(*env, hkey, L"CommonFilesDir (x86)", buf, sizeof(buf)))
    {
        if (is_win64 || is_wow64) set_env_var(env, L"CommonProgramFiles(x86)", buf);
        if (is_wow64) set_env_var(env, L"CommonProgramFiles", buf);
    }

    RegCloseKey(hkey);
}

/* The profile directory of a SID by HKLM\Software\Microsoft\Windows NT\CurrentVersion\ProfileList\<sid>\
 * ProfileImagePath, as Windows' GetUserProfileDirectory and CreateEnvironmentBlock find it. SIZE is in bytes. */
static BOOL get_profile_list_path( WCHAR *env, const WCHAR *sid_str, WCHAR *path, DWORD size )
{
    WCHAR key_name[MAX_PATH];
    HKEY key;
    BOOL ret;

    lstrcpyW( key_name, L"Software\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList\\" );
    lstrcatW( key_name, sid_str );
    if (RegOpenKeyExW( HKEY_LOCAL_MACHINE, key_name, 0, KEY_READ, &key )) return FALSE;
    ret = get_reg_value( env, key, L"ProfileImagePath", path, size ) && path[0];
    RegCloseKey( key );
    return ret;
}

BOOL WINAPI CreateEnvironmentBlock( LPVOID* lpEnvironment,
                     HANDLE hToken, BOOL bInherit )
{
    static const WCHAR env_keyW[] = L"System\\CurrentControlSet\\Control\\Session Manager\\Environment";
    static const WCHAR profile_keyW[] = L"Software\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList";

    WCHAR *env, buf[UNICODE_STRING_MAX_CHARS], profiles_dir[MAX_PATH], username[UNLEN + 1];
    DWORD len;
    HKEY hkey, hsubkey;
    HANDLE tok = hToken;
    HANDLE eff_to_close = NULL;
    BOOL is_managed = FALSE, have_profile = FALSE;

    TRACE("%p %p %d\n", lpEnvironment, hToken, bInherit );

    if (!lpEnvironment)
        return FALSE;

#ifdef WEX_E1S13_HKU_TEST
    {
        HANDLE unused;
        ULONG managed = 0;
        ULONGLONG gen = 0;
        if (!tok)
        {
            if (!OpenThreadToken( GetCurrentThread(), TOKEN_QUERY, TRUE, &eff_to_close ))
                OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &eff_to_close );
            tok = eff_to_close;
        }
        typedef NTSTATUS (WINAPI *query_fn)(ULONG,HANDLE,HANDLE,ACCESS_MASK,const void*,ULONG,HANDLE*,ULONG*,ULONGLONG*);
        query_fn query = (query_fn)GetProcAddress( GetModuleHandleW( L"ntdll.dll" ), "NtLoadWexProfileEx" );
        if (query && query( WEX_HKU_QUERY, NULL, tok, 0, NULL, 0, &unused, &managed, &gen ) == STATUS_SUCCESS && managed)
        {
            if (gen == 0)
            {
                if (eff_to_close) CloseHandle( eff_to_close );
                SetLastError( ERROR_NOT_READY );
                return FALSE;
            }
            bInherit = FALSE;
            is_managed = TRUE;
        }
        if (!is_managed && eff_to_close)
        {
            CloseHandle( eff_to_close );
            eff_to_close = NULL;
            tok = NULL;
        }
    }
#endif

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, env_keyW, 0, KEY_READ, &hkey) != ERROR_SUCCESS)
    {
        if (eff_to_close) CloseHandle( eff_to_close );
        return FALSE;
    }

    if (RtlCreateEnvironment(bInherit, &env) != STATUS_SUCCESS)
    {
        if (eff_to_close) CloseHandle( eff_to_close );
        RegCloseKey(hkey);
        return FALSE;
    }

    if (!GetEnvironmentVariableW(L"SystemRoot", buf, UNICODE_STRING_MAX_CHARS))
    {
        if (!get_reg_value(env, hkey, L"SystemRoot", buf, UNICODE_STRING_MAX_CHARS))
        {
            buf[0] = 0;
            WARN("SystemRoot variable not set\n");
        }
    }
    set_env_var(&env, L"SystemRoot", buf);

    if (!GetEnvironmentVariableW(L"SystemDrive", buf, UNICODE_STRING_MAX_CHARS))
    {
        if (!get_reg_value(env, hkey, L"SystemDrive", buf, UNICODE_STRING_MAX_CHARS))
        {
            buf[0] = 0;
            WARN("SystemDrive variable not set\n");
        }
    }
    set_env_var(&env, L"SystemDrive", buf);

    set_registry_variables(&env, hkey, REG_SZ, !bInherit);
    set_registry_variables(&env, hkey, REG_EXPAND_SZ, !bInherit);

    if (RegOpenKeyExW(hkey, L"Environment", 0, KEY_READ, &hsubkey) == ERROR_SUCCESS)
    {
        set_registry_variables(&env, hsubkey, REG_SZ, !bInherit);
        set_registry_variables(&env, hsubkey, REG_EXPAND_SZ, !bInherit);
        RegCloseKey(hsubkey);
    }

    if (RegOpenKeyExW(hkey, L"Volatile Environment", 0, KEY_READ, &hsubkey) == ERROR_SUCCESS)
    {
        set_registry_variables(&env, hsubkey, REG_SZ, !bInherit);
        set_registry_variables(&env, hsubkey, REG_EXPAND_SZ, !bInherit);
        RegCloseKey(hsubkey);
    }
    RegCloseKey(hkey);

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, profile_keyW, 0, KEY_READ, &hkey) == ERROR_SUCCESS)
    {
        if (get_reg_value(env, hkey, L"ProfilesDirectory", profiles_dir, MAX_PATH - sizeof(WCHAR)))
        {
            len = lstrlenW(profiles_dir);
            if (profiles_dir[len-1] != '\\')
            {
                profiles_dir[len++] = '\\';
                profiles_dir[len] = '\0';
            }

            if (get_reg_value(env, hkey, L"ProgramData", buf, UNICODE_STRING_MAX_CHARS))
            {
                set_env_var(&env, L"ALLUSERSPROFILE", buf);
                set_env_var(&env, L"ProgramData", buf);
            }
        }
        else
        {
            profiles_dir[0] = 0;
        }

        RegCloseKey(hkey);
    }

    len = ARRAY_SIZE(buf);
    if (GetComputerNameW(buf, &len))
        set_env_var(&env, L"COMPUTERNAME", buf);

    set_wow64_environment(&env);

    if (!tok)
    {
        if (profiles_dir[0])
        {
            len = lstrlenW(profiles_dir);
            if (len * sizeof(WCHAR) + sizeof(L"Default") < sizeof(buf))
            {
                wcscpy(buf, profiles_dir);
                wcscat(buf, L"Default");
                set_env_var(&env, L"USERPROFILE", buf);
            }
        }

        wcscpy(buf, L".Default");
    }
    else
    {
        TOKEN_USER *token_user = NULL;
        SID_NAME_USE use;
        WCHAR *sidW, domain[MAX_PATH];
        DWORD size, domain_size = ARRAY_SIZE(domain);

        if (GetTokenInformation(tok, TokenUser, NULL, 0, &len) ||
                GetLastError()!=ERROR_INSUFFICIENT_BUFFER ||
                !(token_user = HeapAlloc(GetProcessHeap(), 0, len)) ||
                !GetTokenInformation(tok, TokenUser, token_user, len, &len) ||
                !ConvertSidToStringSidW(token_user->User.Sid, &sidW))
        {
            HeapFree(GetProcessHeap(), 0, token_user);
            RtlDestroyEnvironment(env);
            if (eff_to_close) CloseHandle( eff_to_close );
            return FALSE;
        }

        /* As on Windows, the profile of a token is where HKLM\...\ProfileList\<sid>\ProfileImagePath says: a process
         * that cannot name the account (a service building the block of another user's token) still finds it, and
         * the user's own Environment values (TEMP is %USERPROFILE%\AppData\Local\Temp) expand against it. */
        {
            WCHAR image[MAX_PATH];

            if (get_profile_list_path( env, sidW, image, sizeof(image) ))
            {
                set_env_var( &env, L"USERPROFILE", image );
                have_profile = TRUE;
            }
        }

        size = ARRAY_SIZE(username);
        if (LookupAccountSidW(NULL, token_user->User.Sid, username, &size, domain, &domain_size, &use))
        {
            BOOL is_local_system, is_local_service, is_network_service;
#ifdef WEX_E1S13_HKU_TEST
            WCHAR prof_dir[MAX_PATH];
            DWORD cch = ARRAY_SIZE(prof_dir);
#endif

            set_env_var(&env, L"USERNAME", username);

            is_local_system = IsWellKnownSid(token_user->User.Sid, WinLocalSystemSid);
            is_local_service = IsWellKnownSid(token_user->User.Sid, WinLocalServiceSid);
            is_network_service = IsWellKnownSid(token_user->User.Sid, WinNetworkServiceSid);
            if (is_local_system || is_local_service || is_network_service)
            {
                GetWindowsDirectoryW(profiles_dir, ARRAY_SIZE(profiles_dir));
                if (is_local_system)
                    wcscat(profiles_dir, L"\\system32\\config\\systemprofile");
                else if (is_local_service)
                    wcscat(profiles_dir, L"\\ServiceProfiles\\LocalService");
                else
                    wcscat(profiles_dir, L"\\ServiceProfiles\\NetworkService");
                set_env_var(&env, L"USERPROFILE", profiles_dir);

                wcscpy(buf, profiles_dir);
                wcscat(buf, L"\\AppData\\Roaming");
                set_env_var(&env, L"APPDATA", buf);

                wcscpy(buf, profiles_dir);
                wcscat(buf, L"\\AppData\\Local");
                set_env_var(&env, L"LOCALAPPDATA", buf);
            }
#ifdef WEX_E1S13_HKU_TEST
            else if (is_managed && GetUserProfileDirectoryW( tok, prof_dir, &cch ))
            {
                WCHAR sub[MAX_PATH];
                set_env_var(&env, L"USERPROFILE", prof_dir);
                if (prof_dir[0] && prof_dir[1] == ':')
                {
                    WCHAR drv[3] = { prof_dir[0], ':', 0 };
                    set_env_var(&env, L"HOMEDRIVE", drv);
                    set_env_var(&env, L"HOMEPATH", prof_dir + 2);
                }
                set_env_var(&env, L"USERDOMAIN", L"WINEHOST");
                lstrcpyW(sub, prof_dir);
                lstrcatW(sub, L"\\AppData\\Roaming");
                set_env_var(&env, L"APPDATA", sub);
                lstrcpyW(sub, prof_dir);
                lstrcatW(sub, L"\\AppData\\Local");
                set_env_var(&env, L"LOCALAPPDATA", sub);
                lstrcpyW(sub, prof_dir);
                lstrcatW(sub, L"\\AppData\\Local\\Temp");
                set_env_var(&env, L"TEMP", sub);
                set_env_var(&env, L"TMP", sub);
            }
#endif
            else if (!have_profile && profiles_dir[0])
            {
                wcscpy(buf, profiles_dir);
                wcscat(buf, username);
                set_env_var(&env, L"USERPROFILE", buf);
            }
        }

        HeapFree(GetProcessHeap(), 0, token_user);
        lstrcpyW(buf, sidW);
        LocalFree(sidW);
        if (eff_to_close)
        {
            CloseHandle( eff_to_close );
            eff_to_close = NULL;
        }
    }

    if (RegOpenKeyExW(HKEY_USERS, buf, 0, KEY_READ, &hkey) == ERROR_SUCCESS)
    {
        if (RegOpenKeyExW(hkey, L"Environment", 0, KEY_READ, &hsubkey) == ERROR_SUCCESS)
        {
            set_registry_variables(&env, hsubkey, REG_SZ, !bInherit);
            set_registry_variables(&env, hsubkey, REG_EXPAND_SZ, !bInherit);
            RegCloseKey(hsubkey);
        }

        if (RegOpenKeyExW(hkey, L"Volatile Environment", 0, KEY_READ, &hsubkey) == ERROR_SUCCESS)
        {
            set_registry_variables(&env, hsubkey, REG_SZ, !bInherit);
            set_registry_variables(&env, hsubkey, REG_EXPAND_SZ, !bInherit);
            RegCloseKey(hsubkey);
        }
        RegCloseKey(hkey);
    }

    *lpEnvironment = env;
    return TRUE;
}

BOOL WINAPI DestroyEnvironmentBlock(LPVOID lpEnvironment)
{
    NTSTATUS r;

    TRACE("%p\n", lpEnvironment);
    r = RtlDestroyEnvironment(lpEnvironment);
    if (r == STATUS_SUCCESS)
        return TRUE;
    return FALSE;
}

BOOL WINAPI ExpandEnvironmentStringsForUserA( HANDLE hToken, LPCSTR lpSrc,
                     LPSTR lpDest, DWORD dwSize )
{
    BOOL ret;

    TRACE("%p %s %p %ld\n", hToken, debugstr_a(lpSrc), lpDest, dwSize);

#ifdef WEX_E1S13_HKU_TEST
    {
        HANDLE unused;
        ULONG managed = 0;
        ULONGLONG gen = 0;
        typedef NTSTATUS (WINAPI *query_fn)(ULONG,HANDLE,HANDLE,ACCESS_MASK,const void*,ULONG,HANDLE*,ULONG*,ULONGLONG*);
        query_fn query = (query_fn)GetProcAddress( GetModuleHandleW( L"ntdll.dll" ), "NtLoadWexProfileEx" );
        if (query && query( WEX_HKU_QUERY, NULL, hToken, 0, NULL, 0, &unused, &managed, &gen ) == STATUS_SUCCESS && managed)
        {
            int lenW = MultiByteToWideChar( CP_ACP, 0, lpSrc, -1, NULL, 0 );
            WCHAR *srcW = HeapAlloc( GetProcessHeap(), 0, lenW * sizeof(WCHAR) );
            WCHAR destW[MAX_PATH];
            BOOL success = FALSE;
            if (srcW)
            {
                MultiByteToWideChar( CP_ACP, 0, lpSrc, -1, srcW, lenW );
                success = ExpandEnvironmentStringsForUserW( hToken, srcW, destW, ARRAY_SIZE(destW) );
                HeapFree( GetProcessHeap(), 0, srcW );
            }
            if (success)
            {
                int outLen = WideCharToMultiByte( CP_ACP, 0, destW, -1, lpDest, dwSize, NULL, NULL );
                return (outLen > 0);
            }
            return FALSE;
        }
    }
#endif

    ret = ExpandEnvironmentStringsA( lpSrc, lpDest, dwSize );
    TRACE("<- %s\n", debugstr_a(lpDest));
    return ret;
}

BOOL WINAPI ExpandEnvironmentStringsForUserW( HANDLE hToken, LPCWSTR lpSrc,
                     LPWSTR lpDest, DWORD dwSize )
{
    BOOL ret;

    TRACE("%p %s %p %ld\n", hToken, debugstr_w(lpSrc), lpDest, dwSize);

#ifdef WEX_E1S13_HKU_TEST
    {
        HANDLE unused;
        ULONG managed = 0;
        ULONGLONG gen = 0;
        typedef NTSTATUS (WINAPI *query_fn)(ULONG,HANDLE,HANDLE,ACCESS_MASK,const void*,ULONG,HANDLE*,ULONG*,ULONGLONG*);
        query_fn query = (query_fn)GetProcAddress( GetModuleHandleW( L"ntdll.dll" ), "NtLoadWexProfileEx" );
        if (query && query( WEX_HKU_QUERY, NULL, hToken, 0, NULL, 0, &unused, &managed, &gen ) == STATUS_SUCCESS && managed)
        {
            LPVOID env = NULL;
            if (gen == 0)
            {
                SetLastError( ERROR_NOT_READY );
                return FALSE;
            }
            if (CreateEnvironmentBlock( &env, hToken, FALSE ))
            {
                UNICODE_STRING us_src, us_dst;
                ULONG needed = 0;
                NTSTATUS status;
                RtlInitUnicodeString( &us_src, lpSrc );
                us_dst.Buffer = lpDest;
                us_dst.Length = 0;
                us_dst.MaximumLength = dwSize * sizeof(WCHAR);
                status = RtlExpandEnvironmentStrings_U( env, &us_src, &us_dst, &needed );
                DestroyEnvironmentBlock( env );
                if (status == STATUS_BUFFER_TOO_SMALL)
                {
                    SetLastError( ERROR_INSUFFICIENT_BUFFER );
                    return FALSE;
                }
                if (status != STATUS_SUCCESS)
                {
                    SetLastError( RtlNtStatusToDosError( status ) );
                    return FALSE;
                }
                return TRUE;
            }
            SetLastError( ERROR_NOT_READY );
            return FALSE;
        }
    }
#endif

    ret = ExpandEnvironmentStringsW( lpSrc, lpDest, dwSize );
    TRACE("<- %s\n", debugstr_w(lpDest));
    return ret;
}

BOOL WINAPI GetDefaultUserProfileDirectoryA( LPSTR lpProfileDir, LPDWORD lpcchSize )
{
    FIXME("%p %p\n", lpProfileDir, lpcchSize );
    return FALSE;
}

BOOL WINAPI GetDefaultUserProfileDirectoryW( LPWSTR lpProfileDir, LPDWORD lpcchSize )
{
    FIXME("%p %p\n", lpProfileDir, lpcchSize );
    return FALSE;
}

BOOL WINAPI GetUserProfileDirectoryA( HANDLE hToken, LPSTR lpProfileDir,
                     LPDWORD lpcchSize )
{
    BOOL ret;
    WCHAR *dirW = NULL;

    TRACE( "%p %p %p\n", hToken, lpProfileDir, lpcchSize );

    if (!lpProfileDir || !lpcchSize)
    {
        SetLastError( ERROR_INVALID_PARAMETER );
        return FALSE;
    }
    if (!(dirW = HeapAlloc( GetProcessHeap(), 0, *lpcchSize * sizeof(WCHAR) )))
        return FALSE;

    if ((ret = GetUserProfileDirectoryW( hToken, dirW, lpcchSize )))
        WideCharToMultiByte( CP_ACP, 0, dirW, *lpcchSize, lpProfileDir, *lpcchSize, NULL, NULL );

    HeapFree( GetProcessHeap(), 0, dirW );
    return ret;
}

BOOL WINAPI GetUserProfileDirectoryW( HANDLE hToken, LPWSTR lpProfileDir,
                     LPDWORD lpcchSize )
{
    TOKEN_USER *t;
    WCHAR *userW = NULL, *dirW = NULL, *domainW = NULL;
    DWORD len, dir_len, domain_len;
    SID_NAME_USE use;
    BOOL ret = FALSE;

    TRACE( "%p %p %p\n", hToken, lpProfileDir, lpcchSize );

    if (!lpcchSize)
    {
        SetLastError( ERROR_INVALID_PARAMETER );
        return FALSE;
    }

#ifdef WEX_E1S13_HKU_TEST
    {
        HANDLE unused;
        ULONG managed = 0;
        ULONGLONG gen = 0;
        typedef NTSTATUS (WINAPI *query_fn)(ULONG,HANDLE,HANDLE,ACCESS_MASK,const void*,ULONG,HANDLE*,ULONG*,ULONGLONG*);
        query_fn query = (query_fn)GetProcAddress( GetModuleHandleW( L"ntdll.dll" ), "NtLoadWexProfileEx" );
        if (query && query( WEX_HKU_QUERY, NULL, hToken, 0, NULL, 0, &unused, &managed, &gen ) == STATUS_SUCCESS && managed)
        {
            HKEY hkey = NULL;
            DWORD type, bytes = 0;
            WCHAR prof_buf[MAX_PATH];
            DWORD prof_chars;

            if (gen == 0)
            {
                SetLastError( ERROR_NOT_READY );
                return FALSE;
            }

            if (RegOpenKeyExW( HKEY_CURRENT_USER, L"Volatile Environment", 0, KEY_READ, &hkey ) != ERROR_SUCCESS)
            {
                if (hToken && ImpersonateLoggedOnUser( hToken ))
                {
                    RegOpenKeyExW( HKEY_CURRENT_USER, L"Volatile Environment", 0, KEY_READ, &hkey );
                    RevertToSelf();
                }
            }

            if (!hkey)
            {
                TOKEN_USER *tuser = NULL;
                WCHAR *sidW = NULL;
                DWORD tlen = 0;
                HANDLE eff_tok = hToken;
                HANDLE to_close = NULL;
                if (!eff_tok)
                {
                    if (!OpenThreadToken( GetCurrentThread(), TOKEN_QUERY, TRUE, &to_close ))
                        OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &to_close );
                    eff_tok = to_close;
                }
                if (eff_tok)
                {
                    GetTokenInformation( eff_tok, TokenUser, NULL, 0, &tlen );
                    if (GetLastError() == ERROR_INSUFFICIENT_BUFFER && (tuser = HeapAlloc( GetProcessHeap(), 0, tlen )))
                    {
                        if (GetTokenInformation( eff_tok, TokenUser, tuser, tlen, &tlen ) &&
                            ConvertSidToStringSidW( tuser->User.Sid, &sidW ))
                        {
                            WCHAR subpath[256];
                            lstrcpyW( subpath, sidW );
                            lstrcatW( subpath, L"\\Volatile Environment" );
                            RegOpenKeyExW( HKEY_USERS, subpath, 0, KEY_READ, &hkey );
                            LocalFree( sidW );
                        }
                        HeapFree( GetProcessHeap(), 0, tuser );
                    }
                    if (to_close) CloseHandle( to_close );
                }
            }

            if (!hkey)
            {
                SetLastError( ERROR_NOT_READY );
                return FALSE;
            }

            bytes = sizeof(prof_buf);
            if (RegQueryValueExW( hkey, L"USERPROFILE", NULL, &type, (LPBYTE)prof_buf, &bytes ) != ERROR_SUCCESS || type != REG_SZ)
            {
                RegCloseKey( hkey );
                SetLastError( ERROR_NOT_READY );
                return FALSE;
            }
            RegCloseKey( hkey );

            prof_chars = lstrlenW( prof_buf ) + 1;
            if (*lpcchSize < prof_chars || !lpProfileDir)
            {
                *lpcchSize = prof_chars;
                SetLastError( ERROR_INSUFFICIENT_BUFFER );
                return FALSE;
            }

            lstrcpyW( lpProfileDir, prof_buf );
            *lpcchSize = prof_chars;
            return TRUE;
        }
    }
#endif

    len = 0;
    GetTokenInformation( hToken, TokenUser, NULL, 0, &len );
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER) return FALSE;
    if (!(t = HeapAlloc( GetProcessHeap(), 0, len ))) return FALSE;
    if (!GetTokenInformation( hToken, TokenUser, t, len, &len )) goto done;

    {
        WCHAR *sid_str, listed[MAX_PATH];
        BOOL found = FALSE;

        if (ConvertSidToStringSidW( t->User.Sid, &sid_str ))
        {
            found = get_profile_list_path( NULL, sid_str, listed, sizeof(listed) );
            LocalFree( sid_str );
        }
        if (found)
        {
            len = lstrlenW( listed ) + 1;
            if (*lpcchSize < len || !lpProfileDir)
            {
                SetLastError( ERROR_INSUFFICIENT_BUFFER );
                *lpcchSize = len;
                goto done;
            }
            lstrcpyW( lpProfileDir, listed );
            *lpcchSize = len;
            ret = TRUE;
            goto done;
        }
    }

    len = domain_len = 0;
    LookupAccountSidW( NULL, t->User.Sid, NULL, &len, NULL, &domain_len, NULL );
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER) goto done;
    if (!(userW = HeapAlloc( GetProcessHeap(), 0, len * sizeof(WCHAR) ))) goto done;
    if (!(domainW = HeapAlloc( GetProcessHeap(), 0, domain_len * sizeof(WCHAR) ))) goto done;
    if (!LookupAccountSidW( NULL, t->User.Sid, userW, &len, domainW, &domain_len, &use )) goto done;

    dir_len = 0;
    GetProfilesDirectoryW( NULL, &dir_len );
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER) goto done;
    if (!(dirW = HeapAlloc( GetProcessHeap(), 0, (dir_len + 1) * sizeof(WCHAR) ))) goto done;
    if (!GetProfilesDirectoryW( dirW, &dir_len )) goto done;

    len += dir_len + 2;
    if (*lpcchSize < len || !lpProfileDir)
    {
        SetLastError( ERROR_INSUFFICIENT_BUFFER );
        *lpcchSize = len;
        goto done;
    }
    lstrcpyW( lpProfileDir, dirW );
    lstrcatW( lpProfileDir, L"\\" );
    lstrcatW( lpProfileDir, userW );
    *lpcchSize = len;
    ret = TRUE;

done:
    HeapFree( GetProcessHeap(), 0, t );
    HeapFree( GetProcessHeap(), 0, domainW );
    HeapFree( GetProcessHeap(), 0, userW );
    HeapFree( GetProcessHeap(), 0, dirW );
    return ret;
}

static const char ProfileListA[] = "Software\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList";

BOOL WINAPI GetProfilesDirectoryA( LPSTR lpProfilesDir, LPDWORD lpcchSize )
{
    static const char ProfilesDirectory[] = "ProfilesDirectory";
    LONG l;
    HKEY key;
    BOOL ret = FALSE;
    DWORD len = 0, expanded_len;
    LPSTR unexpanded_profiles_dir = NULL;

    TRACE("%p %p\n", lpProfilesDir, lpcchSize );

    if (!lpProfilesDir || !lpcchSize)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    l = RegOpenKeyExA(HKEY_LOCAL_MACHINE, ProfileListA, 0, KEY_READ, &key);
    if (l)
    {
        SetLastError(l);
        return FALSE;
    }
    l = RegQueryValueExA(key, ProfilesDirectory, NULL, NULL, NULL, &len);
    if (l)
    {
        SetLastError(l);
        goto end;
    }
    unexpanded_profiles_dir = HeapAlloc(GetProcessHeap(), 0, len);
    if (!unexpanded_profiles_dir)
    {
        SetLastError(ERROR_OUTOFMEMORY);
        goto end;
    }
    l = RegQueryValueExA(key, ProfilesDirectory, NULL, NULL,
                             (BYTE *)unexpanded_profiles_dir, &len);
    if (l)
    {
        SetLastError(l);
        goto end;
    }
    expanded_len = ExpandEnvironmentStringsA(unexpanded_profiles_dir, NULL, 0);
    /* The returned length doesn't include the NULL terminator. */
    if (*lpcchSize < expanded_len - 1)
    {
        *lpcchSize = expanded_len - 1;
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        goto end;
    }
    *lpcchSize = expanded_len - 1;
    /* The return value is also the expected length. */
    ret = ExpandEnvironmentStringsA(unexpanded_profiles_dir, lpProfilesDir, expanded_len);
end:
    HeapFree(GetProcessHeap(), 0, unexpanded_profiles_dir);
    RegCloseKey(key);
    return ret;
}

BOOL WINAPI GetProfilesDirectoryW( LPWSTR lpProfilesDir, LPDWORD lpcchSize )
{
    LONG l;
    HKEY key;
    BOOL ret = FALSE;
    DWORD len = 0, expanded_len;
    LPWSTR unexpanded_profiles_dir = NULL;

    TRACE("%p %p\n", lpProfilesDir, lpcchSize );

    if (!lpcchSize)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    l = RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                      L"Software\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList",
                      0, KEY_READ, &key);
    if (l)
    {
        SetLastError(l);
        return FALSE;
    }
    l = RegQueryValueExW(key, L"ProfilesDirectory", NULL, NULL, NULL, &len);
    if (l)
    {
        SetLastError(l);
        goto end;
    }
    unexpanded_profiles_dir = HeapAlloc(GetProcessHeap(), 0, len);
    if (!unexpanded_profiles_dir)
    {
        SetLastError(ERROR_OUTOFMEMORY);
        goto end;
    }
    l = RegQueryValueExW(key, L"ProfilesDirectory", NULL, NULL,
                             (BYTE *)unexpanded_profiles_dir, &len);
    if (l)
    {
        SetLastError(l);
        goto end;
    }
    expanded_len = ExpandEnvironmentStringsW(unexpanded_profiles_dir, NULL, 0);
    /* The returned length doesn't include the NULL terminator. */
    if (*lpcchSize < expanded_len - 1 || !lpProfilesDir)
    {
        *lpcchSize = expanded_len - 1;
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        goto end;
    }
    *lpcchSize = expanded_len - 1;
    /* The return value is also the expected length. */
    ret = ExpandEnvironmentStringsW(unexpanded_profiles_dir, lpProfilesDir,
                                    expanded_len) - 1;
end:
    HeapFree(GetProcessHeap(), 0, unexpanded_profiles_dir);
    RegCloseKey(key);
    return ret;
}

BOOL WINAPI GetAllUsersProfileDirectoryA( LPSTR lpProfileDir, LPDWORD lpcchSize )
{
    FIXME("%p %p\n", lpProfileDir, lpcchSize);
    return FALSE;
}

BOOL WINAPI GetAllUsersProfileDirectoryW( LPWSTR lpProfileDir, LPDWORD lpcchSize )
{
    FIXME("%p %p\n", lpProfileDir, lpcchSize);
    return FALSE;
}

BOOL WINAPI GetProfileType( DWORD *pdwFlags )
{
    FIXME("%p\n", pdwFlags );
    *pdwFlags = 0;
    return TRUE;
}

/* GPL-2.0-or-later S13: registration is an explicit broker preparation step.
 * LoadUserProfile can open it only through the same broker gate; it neither
 * infers an S12 reference from a path/name nor bypasses the one-shot load. */
static NTSTATUS e1s_load_profile( ULONG op, HANDLE token, ACCESS_MASK access, HANDLE *key, ULONG *managed )
{
    typedef NTSTATUS (WINAPI *load_fn)(ULONG,HANDLE,HANDLE,ACCESS_MASK,const void*,ULONG,HANDLE*,ULONG*);
    load_fn load = (load_fn)GetProcAddress( GetModuleHandleW( L"ntdll.dll" ), "NtLoadWexProfile" );
    if (!load) { *key = NULL; *managed = 0; return STATUS_NOT_SUPPORTED; }
    return load( op, NULL, token, access, NULL, 0, key, managed );
}

static BOOL load_managed_profile( HANDLE token, HANDLE *profile, BOOL valid_size )
{
    HANDLE key;
    ULONG managed;
    NTSTATUS status = e1s_load_profile( WEX_HKU_QUERY, token, 0, &key, &managed );
    if (status == STATUS_NOT_SUPPORTED || (!status && !managed))
    { *profile = HKEY_CURRENT_USER; return TRUE; }
    *profile = NULL;
    if (!status && !valid_size) { SetLastError( ERROR_INVALID_PARAMETER ); return FALSE; }
    if (!status) status = e1s_load_profile( WEX_HKU_OPEN, token, KEY_ALL_ACCESS, &key, &managed );
    if (status) { SetLastError( RtlNtStatusToDosError( status ) ); return FALSE; }
    *profile = key;
    return TRUE;
}

BOOL WINAPI LoadUserProfileA( HANDLE hToken, LPPROFILEINFOA lpProfileInfo )
{
    FIXME("%p %p\n", hToken, lpProfileInfo );
    if (!lpProfileInfo) { SetLastError( ERROR_INVALID_PARAMETER ); return FALSE; }
    return load_managed_profile( hToken, &lpProfileInfo->hProfile, lpProfileInfo->dwSize == sizeof(*lpProfileInfo) );
}

BOOL WINAPI LoadUserProfileW( HANDLE hToken, LPPROFILEINFOW lpProfileInfo )
{
    FIXME("%p %p\n", hToken, lpProfileInfo );
    if (!lpProfileInfo) { SetLastError( ERROR_INVALID_PARAMETER ); return FALSE; }
    return load_managed_profile( hToken, &lpProfileInfo->hProfile, lpProfileInfo->dwSize == sizeof(*lpProfileInfo) );
}

BOOL WINAPI UnloadUserProfile( HANDLE hToken, HANDLE hProfile )
{
    HANDLE unused;
    ULONG managed;
    NTSTATUS status = e1s_load_profile( WEX_HKU_QUERY, hToken, 0, &unused, &managed );
    if (!status && managed)
    {
        typedef NTSTATUS (WINAPI *unload_fn)(ULONG,HANDLE,HANDLE,ACCESS_MASK,const void*,ULONG,HANDLE*,ULONG*);
        unload_fn unload = (unload_fn)GetProcAddress( GetModuleHandleW( L"ntdll.dll" ), "NtLoadWexProfile" );
        if (!hProfile || !unload) { SetLastError( ERROR_INVALID_HANDLE ); return FALSE; }
        status = unload( WEX_HKU_UNLOAD_S14, hProfile, hToken, 0, NULL, 0, &unused, &managed );
        SetLastError( RtlNtStatusToDosError( status ) );
        if (status) return FALSE;
        return !NtClose( hProfile );
    }
    FIXME("(%p, %p): stub\n", hToken, hProfile);
    return FALSE;
}

/* WineExplorer: the applied GPO list. The policy writer of session 0 (wexpolicy) records the objects it applied per
 * extension, in the order they were applied, as Windows does:
 * HKLM\Software\Microsoft\Windows\CurrentVersion\Group Policy\History\{extension}\<n> for the machine and
 * ...\Group Policy\<SID>\History\{extension}\<n> for a user (Windows reads the user's from the user's hive; here
 * the machine registry's copy is the one only session 0 writes). */
static const WCHAR gp_key[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Group Policy";

static WCHAR *gp_query_string( HKEY key, const WCHAR *name )
{
    DWORD size = 0, type;
    WCHAR *str;

    if (RegQueryValueExW( key, name, NULL, &type, NULL, &size ) || (type != REG_SZ && type != REG_EXPAND_SZ)) size = 0;
    if (!(str = malloc( size + sizeof(WCHAR) ))) return NULL;
    if (size && RegQueryValueExW( key, name, NULL, NULL, (BYTE *)str, &size )) size = 0;
    str[size / sizeof(WCHAR)] = 0;
    return str;
}

static DWORD gp_query_dword( HKEY key, const WCHAR *name )
{
    DWORD value = 0, size = sizeof(value), type;

    if (RegQueryValueExW( key, name, NULL, &type, (BYTE *)&value, &size ) || type != REG_DWORD) value = 0;
    return value;
}

/* one object of the list as one LocalAlloc block: the structure, then its strings */
static GROUP_POLICY_OBJECTW *gp_read_object( HKEY key )
{
    WCHAR *ds = gp_query_string( key, L"DSPath" ), *fs = gp_query_string( key, L"FileSysPath" );
    WCHAR *display = gp_query_string( key, L"DisplayName" ), *name = gp_query_string( key, L"GPOName" );
    WCHAR *ext = gp_query_string( key, L"Extensions" ), *link = gp_query_string( key, L"Link" );
    GROUP_POLICY_OBJECTW *gpo = NULL;

    if (ds && fs && display && name && ext && link)
    {
        size_t len = wcslen( ds ) + wcslen( fs ) + wcslen( display ) + wcslen( ext ) + wcslen( link ) + 5;
        if ((gpo = LocalAlloc( LPTR, sizeof(*gpo) + len * sizeof(WCHAR) )))
        {
            WCHAR *p = (WCHAR *)(gpo + 1);
            gpo->dwOptions = gp_query_dword( key, L"Options" );
            gpo->dwVersion = gp_query_dword( key, L"Version" );
            gpo->GPOLink = gp_query_dword( key, L"GPOLink" );
            gpo->lParam = gp_query_dword( key, L"lParam" );
            lstrcpynW( gpo->szGPOName, name, ARRAY_SIZE(gpo->szGPOName) );
            gpo->lpDSPath = p;      wcscpy( p, ds );      p += wcslen( p ) + 1;
            gpo->lpFileSysPath = p; wcscpy( p, fs );      p += wcslen( p ) + 1;
            gpo->lpDisplayName = p; wcscpy( p, display ); p += wcslen( p ) + 1;
            gpo->lpExtensions = p;  wcscpy( p, ext );     p += wcslen( p ) + 1;
            gpo->lpLink = p;        wcscpy( p, link );
        }
    }
    free( ds ); free( fs ); free( display ); free( name ); free( ext ); free( link );
    return gpo;
}

DWORD WINAPI GetAppliedGPOListW(DWORD dwFlags, LPCWSTR pMachineName, PSID pSidUser, GUID *pGuidExtension,
        PGROUP_POLICY_OBJECTW *ppGPOList)
{
    WCHAR path[384], guid[39], index[16], *sid = NULL;
    GROUP_POLICY_OBJECTW *first = NULL, *last = NULL, *gpo;
    HKEY list, key;
    DWORD i, err;

    TRACE("(%lx %s %p %s %p)\n", dwFlags, debugstr_w(pMachineName), pSidUser, debugstr_guid(pGuidExtension), ppGPOList);

    if (!ppGPOList || !pGuidExtension) return ERROR_INVALID_PARAMETER;
    *ppGPOList = NULL;
    if (pMachineName && pMachineName[0])
    {
        FIXME("remote machine %s not supported\n", debugstr_w(pMachineName));
        return ERROR_NOT_SUPPORTED;
    }
    if (!(dwFlags & GPO_LIST_FLAG_MACHINE))
    {
        if (!pSidUser || !ConvertSidToStringSidW( pSidUser, &sid )) return ERROR_INVALID_PARAMETER;
    }
    StringFromGUID2( pGuidExtension, guid, ARRAY_SIZE(guid) );
    if (sid) swprintf( path, ARRAY_SIZE(path), L"%s\\%s\\History\\%s", gp_key, sid, guid );
    else swprintf( path, ARRAY_SIZE(path), L"%s\\History\\%s", gp_key, guid );
    LocalFree( sid );

    /* nothing applied: an empty list */
    if (RegOpenKeyExW( HKEY_LOCAL_MACHINE, path, 0, KEY_READ | KEY_WOW64_64KEY, &list )) return ERROR_SUCCESS;
    for (i = 0; ; i++)
    {
        swprintf( index, ARRAY_SIZE(index), L"%lu", i );
        if (RegOpenKeyExW( list, index, 0, KEY_READ, &key )) break;
        gpo = gp_read_object( key );
        RegCloseKey( key );
        if (!gpo)
        {
            err = ERROR_NOT_ENOUGH_MEMORY;
            goto failed;
        }
        gpo->pPrev = last;
        if (last) last->pNext = gpo;
        else first = gpo;
        last = gpo;
    }
    RegCloseKey( list );
    *ppGPOList = first;
    return ERROR_SUCCESS;

failed:
    RegCloseKey( list );
    while (first) { gpo = first->pNext; LocalFree( first ); first = gpo; }
    return err;
}

/* the strings of an object, converted, after the structure */
DWORD WINAPI GetAppliedGPOListA(DWORD dwFlags, LPCSTR pMachineName, PSID pSidUser, GUID *pGuidExtension,
        PGROUP_POLICY_OBJECTA *ppGPOList)
{
    GROUP_POLICY_OBJECTW *listW = NULL, *w;
    GROUP_POLICY_OBJECTA *first = NULL, *last = NULL, *a;
    DWORD err;

    if (!ppGPOList) return ERROR_INVALID_PARAMETER;
    *ppGPOList = NULL;
    if (pMachineName && pMachineName[0])
    {
        FIXME("remote machine %s not supported\n", debugstr_a(pMachineName));
        return ERROR_NOT_SUPPORTED;
    }
    if ((err = GetAppliedGPOListW( dwFlags, NULL, pSidUser, pGuidExtension, &listW ))) return err;
    for (w = listW; w; w = w->pNext)
    {
        const WCHAR *strs[5] = { w->lpDSPath, w->lpFileSysPath, w->lpDisplayName, w->lpExtensions, w->lpLink };
        int lens[5], total = 0, k;
        char *p;

        for (k = 0; k < 5; k++) total += (lens[k] = WideCharToMultiByte( CP_ACP, 0, strs[k], -1, NULL, 0, NULL, NULL ));
        if (!(a = LocalAlloc( LPTR, sizeof(*a) + total )))
        {
            err = ERROR_NOT_ENOUGH_MEMORY;
            break;
        }
        a->dwOptions = w->dwOptions;
        a->dwVersion = w->dwVersion;
        a->GPOLink = w->GPOLink;
        a->lParam = w->lParam;
        a->lParam2 = w->lParam2;
        WideCharToMultiByte( CP_ACP, 0, w->szGPOName, -1, a->szGPOName, sizeof(a->szGPOName), NULL, NULL );
        p = (char *)(a + 1);
        for (k = 0; k < 5; k++)
        {
            WideCharToMultiByte( CP_ACP, 0, strs[k], -1, p, lens[k], NULL, NULL );
            switch (k)
            {
            case 0: a->lpDSPath = p; break;
            case 1: a->lpFileSysPath = p; break;
            case 2: a->lpDisplayName = p; break;
            case 3: a->lpExtensions = p; break;
            case 4: a->lpLink = p; break;
            }
            p += lens[k];
        }
        a->pPrev = last;
        if (last) last->pNext = a;
        else first = a;
        last = a;
    }
    FreeGPOListW( listW );
    if (err)
    {
        FreeGPOListA( first );
        return err;
    }
    *ppGPOList = first;
    return ERROR_SUCCESS;
}

BOOL WINAPI FreeGPOListW(PGROUP_POLICY_OBJECTW pGPOList)
{
    GROUP_POLICY_OBJECTW *next;

    while (pGPOList)
    {
        next = pGPOList->pNext;
        LocalFree( pGPOList );
        pGPOList = next;
    }
    return TRUE;
}

BOOL WINAPI FreeGPOListA(PGROUP_POLICY_OBJECTA pGPOList)
{
    GROUP_POLICY_OBJECTA *next;

    while (pGPOList)
    {
        next = pGPOList->pNext;
        LocalFree( pGPOList );
        pGPOList = next;
    }
    return TRUE;
}

/******************************************************************************
 *              USERENV.138
 *
 * Create .lnk file
 *
 * PARAMETERS
 *   int     csidl               [in] well-known directory location to create link in
 *   LPCSTR lnk_dir              [in] directory (relative to directory specified by csidl) to create link in
 *   LPCSTR lnk_filename         [in] filename of the link file without .lnk extension
 *   LPCSTR lnk_target           [in] file/directory pointed to by link
 *   LPCSTR lnk_iconfile         [in] link icon resource filename
 *   DWORD   lnk_iconid          [in] link icon resource id in file referred by lnk_iconfile
 *   LPCSTR work_directory       [in] link target's work directory
 *   WORD    hotkey              [in] link hotkey (virtual key id)
 *   DWORD   win_state           [in] initial window size (SW_SHOWMAXIMIZED to start maximized,
 *                                     SW_SHOWMINNOACTIVE to start minimized, everything else is default state)
 *   LPCSTR comment              [in] comment - link's comment
 *   LPCSTR loc_filename_resfile [in] resource file which holds localized filename for this link file
 *   DWORD   loc_filename_resid  [in] resource id for this link file's localized filename
 *
 * RETURNS
 *    TRUE:  Link file was successfully created
 *    FALSE: Link file was not created
 */
BOOL WINAPI USERENV_138( int csidl, LPCSTR lnk_dir, LPCSTR lnk_filename,
            LPCSTR lnk_target, LPCSTR lnk_iconfile, DWORD lnk_iconid,
            LPCSTR work_directory, WORD hotkey, DWORD win_state, LPCSTR comment,
            LPCSTR loc_filename_resfile, DWORD loc_filename_resid)
{
    FIXME("(%d,%s,%s,%s,%s,%ld,%s,0x%x,%ld,%s,%s,%ld) - stub\n", csidl, debugstr_a(lnk_dir),
            debugstr_a(lnk_filename), debugstr_a(lnk_target), debugstr_a(lnk_iconfile),
            lnk_iconid, debugstr_a(work_directory), hotkey, win_state,
            debugstr_a(comment), debugstr_a(loc_filename_resfile), loc_filename_resid );

    return FALSE;
}

static BOOL is_valid_container_name( const WCHAR *name )
{
    const WCHAR *p;
    DWORD len;

    if (!name || !*name) return FALSE;
    len = wcslen( name );
    if (len > 64) return FALSE;

    /* Reject path separators, colons, and directory traversal */
    if (wcsstr( name, L".." )) return FALSE;
    for (p = name; *p; p++)
    {
        if (*p == L'/' || *p == L'\\' || *p == L':')
            return FALSE;
    }
    return TRUE;
}

static BOOL ensure_directory( const WCHAR *path )
{
    DWORD attr;

    if (CreateDirectoryW( path, NULL )) return TRUE;
    if (GetLastError() != ERROR_ALREADY_EXISTS && GetLastError() != ERROR_FILE_EXISTS)
        return FALSE;

    attr = GetFileAttributesW( path );
    if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY))
    {
        SetLastError( ERROR_ALREADY_EXISTS );
        return FALSE;
    }
    return TRUE;
}

HRESULT WINAPI CreateAppContainerProfile(PCWSTR container_name, PCWSTR display_name, PCWSTR description,
                                         SID_AND_ATTRIBUTES *capabilities, DWORD capability_count,
                                         SID **container_sid)
{
    WCHAR local_app_data[MAX_PATH];
    WCHAR path[MAX_PATH];
    PSID sid = NULL;
    DWORD len;
    HRESULT hr;

    TRACE("(%s, %s, %s, %p, %ld, %p)\n", debugstr_w(container_name), debugstr_w(display_name),
          debugstr_w(description), capabilities, capability_count, container_sid);

    if (!container_name || !*container_name || !container_sid) return E_INVALIDARG;
    *container_sid = NULL;

    if (!is_valid_container_name( container_name ))
        return HRESULT_FROM_WIN32( ERROR_INVALID_NAME );

    len = GetEnvironmentVariableW( L"LOCALAPPDATA", local_app_data, ARRAY_SIZE(local_app_data) );
    if (!len || len >= ARRAY_SIZE(local_app_data))
        return E_FAIL;

    hr = DeriveAppContainerSidFromAppContainerName( container_name, &sid );
    if (FAILED(hr)) return hr;

    load_appcontainer_reg_procs();
    if (!pAppContainerRegisterSid)
    {
        FreeSid( sid );
        return E_NOTIMPL;
    }

    hr = pAppContainerRegisterSid( sid, container_name,
                                   display_name ? display_name : container_name );
    if (FAILED(hr))
    {
        FreeSid( sid );
        return hr;
    }

    /* Create the profile directory hierarchy under %LOCALAPPDATA%\Packages\<container_name>\AC */
    if (swprintf( path, ARRAY_SIZE(path), L"%s\\Packages", local_app_data ) <= 0)
        goto err_fs;
    if (!ensure_directory( path ))
        goto err_fs;

    if (swprintf( path, ARRAY_SIZE(path), L"%s\\Packages\\%s", local_app_data, container_name ) <= 0)
        goto err_fs;
    if (!ensure_directory( path ))
        goto err_fs;

    if (swprintf( path, ARRAY_SIZE(path), L"%s\\Packages\\%s\\AC", local_app_data, container_name ) <= 0)
        goto err_fs;
    if (!ensure_directory( path ))
        goto err_fs;

    /* WineExplorer B369 step 3: AC and AC\Temp carry the Low label, as on Windows 11 (measured); the server sets it,
     * walking from the package's folder (docs/STORED_FILE_DESCRIPTORS.md, known folders) */
    if (swprintf( path, ARRAY_SIZE(path), L"%s\\Packages\\%s\\AC\\Temp", local_app_data, container_name ) > 0)
        ensure_directory( path );
    if (swprintf( path, ARRAY_SIZE(path), L"%s\\Packages\\%s", local_app_data, container_name ) > 0)
    {
        HANDLE dir = CreateFileW( path, FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                  NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL );

        if (dir != INVALID_HANDLE_VALUE)
        {
            SERVER_START_REQ( set_low_folders )
            {
                req->handle = wine_server_obj_handle( dir );
                req->package = 1;
                wine_server_call( req );
            }
            SERVER_END_REQ;
            CloseHandle( dir );
        }
    }

    *container_sid = sid;
    return S_OK;

err_fs:
    hr = HRESULT_FROM_WIN32( GetLastError() );
    if (SUCCEEDED(hr)) hr = E_FAIL;
    if (pAppContainerUnregisterSid) pAppContainerUnregisterSid( sid );
    FreeSid( sid );
    return hr;
}

HRESULT WINAPI DeleteAppContainerProfile(PCWSTR container_name)
{
    WCHAR local_app_data[MAX_PATH];
    PSID sid = NULL;
    DWORD len;
    HRESULT hr;
    BOOL unregister_succeeded;

    TRACE("(%s)\n", debugstr_w(container_name));

    if (!container_name || !*container_name) return E_INVALIDARG;

    if (!is_valid_container_name( container_name ))
        return HRESULT_FROM_WIN32( ERROR_INVALID_NAME );

    hr = DeriveAppContainerSidFromAppContainerName( container_name, &sid );
    if (FAILED(hr)) return hr;

    load_appcontainer_reg_procs();
    if (pAppContainerUnregisterSid)
        hr = pAppContainerUnregisterSid( sid );
    else
        hr = E_NOTIMPL;

    FreeSid( sid );

    unregister_succeeded = (hr == S_OK);

    /* If unregister returned file-not-found, Windows maps that to S_OK */
    if (hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)) hr = S_OK;

    /* Clean up the profile directory under %LOCALAPPDATA%\Packages\<container_name> only on success */
    if (unregister_succeeded)
    {
        len = GetEnvironmentVariableW( L"LOCALAPPDATA", local_app_data, ARRAY_SIZE(local_app_data) );
        if (len && len < ARRAY_SIZE(local_app_data))
        {
            WCHAR path[MAX_PATH];
            /* WineExplorer B369: CreateAppContainerProfile makes AC\Temp too */
            if (swprintf( path, ARRAY_SIZE(path), L"%s\\Packages\\%s\\AC\\Temp", local_app_data, container_name ) > 0)
                RemoveDirectoryW( path );
            if (swprintf( path, ARRAY_SIZE(path), L"%s\\Packages\\%s\\AC", local_app_data, container_name ) > 0)
                RemoveDirectoryW( path );
            if (swprintf( path, ARRAY_SIZE(path), L"%s\\Packages\\%s", local_app_data, container_name ) > 0)
                RemoveDirectoryW( path );
        }
    }

    return hr;
}

HRESULT WINAPI GetAppContainerFolderPath(PCWSTR app_container_sid, PWSTR *path)
{
    WCHAR local_app_data[MAX_PATH];
    WCHAR key_path[512];
    WCHAR moniker[256];
    DWORD len, type, size;
    PSID sid = NULL;
    HKEY hkey;
    PWSTR ret_path;
    int path_len;
    LSTATUS status;

    TRACE("(%s, %p)\n", debugstr_w(app_container_sid), path);

    if (!app_container_sid || !path) return E_INVALIDARG;
    *path = NULL;

    if (!ConvertStringSidToSidW( app_container_sid, &sid ))
        return HRESULT_FROM_WIN32( ERROR_INVALID_SID );
    LocalFree( sid );

    swprintf( key_path, ARRAY_SIZE(key_path),
              L"Software\\Classes\\Local Settings\\Software\\Microsoft\\Windows\\CurrentVersion\\AppContainer\\Mappings\\%s",
              app_container_sid );

    status = RegOpenKeyExW( HKEY_CURRENT_USER, key_path, 0, KEY_READ, &hkey );
    if (status != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32( ERROR_NOT_APPCONTAINER );

    size = sizeof(moniker);
    status = RegQueryValueExW( hkey, L"Moniker", NULL, &type, (BYTE *)moniker, &size );
    RegCloseKey( hkey );
    if (status != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32( ERROR_NOT_APPCONTAINER );

    if (type != REG_SZ)
        return HRESULT_FROM_WIN32( ERROR_INVALID_DATA );

    /* Validate stored REG_SZ: at least 1 WCHAR, even byte count, bounded size, and NUL-terminated */
    if (size < sizeof(WCHAR) || (size % sizeof(WCHAR)) != 0 || size > sizeof(moniker))
        return HRESULT_FROM_WIN32( ERROR_INVALID_DATA );

    if (moniker[size / sizeof(WCHAR) - 1] != L'\0')
        return HRESULT_FROM_WIN32( ERROR_INVALID_DATA );

    /* Reject traversal or path separators in moniker */
    if (!is_valid_container_name( moniker ))
        return HRESULT_FROM_WIN32( ERROR_INVALID_NAME );

    len = GetEnvironmentVariableW( L"LOCALAPPDATA", local_app_data, ARRAY_SIZE(local_app_data) );
    if (!len || len >= ARRAY_SIZE(local_app_data))
        return E_FAIL;

    path_len = swprintf( NULL, 0, L"%s\\Packages\\%s\\AC", local_app_data, moniker );
    if (path_len <= 0) return E_FAIL;

    ret_path = CoTaskMemAlloc( (path_len + 1) * sizeof(WCHAR) );
    if (!ret_path) return E_OUTOFMEMORY;

    swprintf( ret_path, path_len + 1, L"%s\\Packages\\%s\\AC", local_app_data, moniker );
    *path = ret_path;
    return S_OK;
}

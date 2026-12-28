/*
 * Custom Action processing for the Microsoft Installer (msi.dll)
 *
 * Copyright 2005 Aric Stewart for CodeWeavers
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
#include <stdio.h>

#include "ntstatus.h"
#include "windef.h"
#include "winbase.h"
#include "winerror.h"
#include "msidefs.h"
#include "winuser.h"
#include "objbase.h"
#include "oleauto.h"
#include "sddl.h"
#include "winternl.h"

#include "msipriv.h"
#include "winemsi.h"
#include "resource.h"
#include "wine/wex_msisys.h"
#include "wine/asm.h"
#include "wine/debug.h"
#include "wine/exception.h"

WINE_DEFAULT_DEBUG_CHANNEL(msi);

#define CUSTOM_ACTION_TYPE_MASK 0x3F

struct running_action
{
    struct list entry;
    HANDLE handle;
    BOOL   process;
    LPWSTR name;
};

typedef UINT (WINAPI *MsiCustomActionEntryPoint)( MSIHANDLE );

static CRITICAL_SECTION custom_action_cs;
static CRITICAL_SECTION_DEBUG custom_action_cs_debug =
{
    0, 0, &custom_action_cs,
    { &custom_action_cs_debug.ProcessLocksList,
      &custom_action_cs_debug.ProcessLocksList },
      0, 0, { (DWORD_PTR)(__FILE__ ": custom_action_cs") }
};
static CRITICAL_SECTION custom_action_cs = { &custom_action_cs_debug, -1, 0, 0, 0, 0 };

static struct list pending_custom_actions = LIST_INIT( pending_custom_actions );

void  __RPC_FAR * __RPC_USER MIDL_user_allocate(SIZE_T len)
{
    return malloc(len);
}

void __RPC_USER MIDL_user_free(void __RPC_FAR * ptr)
{
    free(ptr);
}

LONG WINAPI rpc_filter(EXCEPTION_POINTERS *eptr)
{
    return I_RpcExceptionFilter(eptr->ExceptionRecord->ExceptionCode);
}

UINT msi_schedule_action( MSIPACKAGE *package, UINT script, const WCHAR *action )
{
    UINT count;
    WCHAR **newbuf = NULL;

    if (script >= SCRIPT_MAX)
    {
        FIXME("Unknown script requested %u\n", script);
        return ERROR_FUNCTION_FAILED;
    }
    TRACE("Scheduling action %s in script %u\n", debugstr_w(action), script);

    count = package->script_actions_count[script];
    package->script_actions_count[script]++;
    if (count != 0) newbuf = realloc( package->script_actions[script],
                                      package->script_actions_count[script] * sizeof(WCHAR *) );
    else newbuf = malloc( sizeof(WCHAR *) );

    newbuf[count] = wcsdup( action );
    package->script_actions[script] = newbuf;
    return ERROR_SUCCESS;
}

UINT msi_register_unique_action( MSIPACKAGE *package, const WCHAR *action )
{
    UINT count;
    WCHAR **newbuf = NULL;

    TRACE("Registering %s as unique action\n", debugstr_w(action));

    count = package->unique_actions_count;
    package->unique_actions_count++;
    if (count != 0) newbuf = realloc( package->unique_actions,
                                      package->unique_actions_count * sizeof(WCHAR *) );
    else newbuf = malloc( sizeof(WCHAR *) );

    newbuf[count] = wcsdup( action );
    package->unique_actions = newbuf;
    return ERROR_SUCCESS;
}

BOOL msi_action_is_unique( const MSIPACKAGE *package, const WCHAR *action )
{
    UINT i;

    for (i = 0; i < package->unique_actions_count; i++)
    {
        if (!wcscmp( package->unique_actions[i], action )) return TRUE;
    }
    return FALSE;
}

static BOOL check_execution_scheduling_options(MSIPACKAGE *package, LPCWSTR action, UINT options)
{
    if ((options & msidbCustomActionTypeClientRepeat) ==
            msidbCustomActionTypeClientRepeat)
    {
        if (!(package->InWhatSequence & SEQUENCE_UI &&
            package->InWhatSequence & SEQUENCE_EXEC))
        {
            TRACE("Skipping action due to dbCustomActionTypeClientRepeat option.\n");
            return FALSE;
        }
    }
    else if (options & msidbCustomActionTypeFirstSequence)
    {
        if (package->InWhatSequence & SEQUENCE_UI &&
            package->InWhatSequence & SEQUENCE_EXEC )
        {
            TRACE("Skipping action due to msidbCustomActionTypeFirstSequence option.\n");
            return FALSE;
        }
    }
    else if (options & msidbCustomActionTypeOncePerProcess)
    {
        if (msi_action_is_unique(package, action))
        {
            TRACE("Skipping action due to msidbCustomActionTypeOncePerProcess option.\n");
            return FALSE;
        }
        else
            msi_register_unique_action(package, action);
    }

    return TRUE;
}

/* stores the following properties before the action:
 *
 *    [CustomActionData<=>UserSID<=>ProductCode]Action
 */
static WCHAR *get_deferred_action(const WCHAR *action, const WCHAR *actiondata, const WCHAR *usersid,
                                  const WCHAR *prodcode)
{
    LPWSTR deferred;
    DWORD len;

    if (!usersid || !prodcode) return NULL;
    if (!actiondata) return wcsdup(action);

    len = lstrlenW(action) + lstrlenW(actiondata) + lstrlenW(usersid) + lstrlenW(prodcode) +
          lstrlenW(L"[%s<=>%s<=>%s]%s") - 7;
    if (!(deferred = malloc(len * sizeof(WCHAR)))) return NULL;

    swprintf(deferred, len, L"[%s<=>%s<=>%s]%s", actiondata, usersid, prodcode, action);
    return deferred;
}

static void set_deferred_action_props( MSIPACKAGE *package, const WCHAR *deferred_data )
{
    const WCHAR *end, *beg = deferred_data + 1;

    end = wcsstr(beg, L"<=>");
    msi_set_property( package->db, L"CustomActionData", beg, end - beg );
    beg = end + 3;

    end = wcsstr(beg, L"<=>");
    msi_set_property( package->db, L"UserSID", beg, end - beg );
    beg = end + 3;

    end = wcschr(beg, ']');
    msi_set_property( package->db, L"ProductCode", beg, end - beg );
}

WCHAR *msi_create_temp_file( MSIDATABASE *db )
{
    WCHAR *ret;

    if (!db->tempfolder)
    {
        WCHAR tmp[MAX_PATH];
        DWORD len = ARRAY_SIZE( tmp );

        if (msi_get_property( db, L"TempFolder", tmp, &len ) ||
            GetFileAttributesW( tmp ) != FILE_ATTRIBUTE_DIRECTORY)
        {
            GetTempPathW( MAX_PATH, tmp );
        }
        if (!(db->tempfolder = wcsdup( tmp ))) return NULL;
    }

    if ((ret = malloc( (wcslen( db->tempfolder ) + 20) * sizeof(WCHAR) )))
    {
        if (!GetTempFileNameW( db->tempfolder, L"msi", 0, ret ))
        {
            free( ret );
            return NULL;
        }
    }

    return ret;
}

BOOL msi_install_is_elevated(void)
{
    TOKEN_ELEVATION elevation;
    DWORD size;

    return GetTokenInformation( GetCurrentProcessToken(), TokenElevation, &elevation, sizeof(elevation), &size ) &&
           elevation.TokenIsElevated;
}

/* WineExplorer (BXSRV-24): a file for something of the package that is going to run or to be installed. An elevated
 * install's is in %windir%\Installer, as on Windows (its MSI*.tmp): the temporary folder is the user's, and a program of
 * the user that is not elevated could put its own file there in the place of this one. msi_create_temp_file otherwise */
WCHAR *msi_create_program_file( MSIPACKAGE *package )
{
    WCHAR *path;

    if (!msi_install_is_elevated()) return msi_create_temp_file( package->db );

    if (!(path = malloc( MAX_PATH * sizeof(WCHAR) ))) return NULL;
    if (msi_create_empty_local_file( path, L".tmp" ))
    {
        ERR( "cannot make a file in the Installer folder: %lu\n", GetLastError() );
        free( path );
        return NULL;
    }
    return path;
}

/* That folder keeps others from adding and renaming files, but this process has the user's uid, so the file itself is
 * the user's, and a program that is not elevated may open it for writing. So an elevated install keeps it open without
 * sharing that, from before it is checked until the install ends. NULL when that fails: somebody has it open */
static HANDLE guard_program_file( const WCHAR *path )
{
    HANDLE file = CreateFileW( path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL );

    if (file != INVALID_HANDLE_VALUE) return file;
    ERR( "cannot keep %s from being changed: %lu\n", debugstr_w(path), GetLastError() );
    return NULL;
}

/* is the guarded file still what was written to it: the stream in the row's second field? */
static BOOL is_same_as_stream( HANDLE file, MSIRECORD *row )
{
    static const DWORD chunk = 65536;
    LARGE_INTEGER start = { .QuadPart = 0 };
    IStream *stream;
    BYTE *buf;
    ULONG want;
    DWORD got;
    BOOL ret = FALSE;

    if (MSI_RecordGetIStream( row, 2, &stream )) return FALSE;
    if ((buf = malloc( 2 * chunk )) && SUCCEEDED(IStream_Seek( stream, start, STREAM_SEEK_SET, NULL )))
    {
        do
        {
            if (FAILED(IStream_Read( stream, buf, chunk, &want ))) break;
            if (!ReadFile( file, buf + chunk, chunk, &got, NULL ) || got != want || memcmp( buf, buf + chunk, got )) break;
            ret = !want;
        } while (want);
    }
    free( buf );
    IStream_Release( stream );
    return ret;
}

static MSIBINARY *create_temp_binary(MSIPACKAGE *package, LPCWSTR source)
{
    MSIRECORD *row;
    MSIBINARY *binary = NULL;
    HANDLE file;
    CHAR buffer[1024];
    WCHAR *tmpfile;
    DWORD sz, write;
    UINT r;

    if (!(tmpfile = msi_create_program_file( package ))) return NULL;

    if (!(row = MSI_QueryGetRecord( package->db, L"SELECT * FROM `Binary` WHERE `Name` = '%s'", source ))) goto error;
    if (!(binary = calloc( 1, sizeof(MSIBINARY) ))) goto error;

    file = CreateFileW( tmpfile, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL );
    if (file == INVALID_HANDLE_VALUE) goto error;

    do
    {
        sz = sizeof(buffer);
        r = MSI_RecordReadStream( row, 2, buffer, &sz );
        if (r != ERROR_SUCCESS)
        {
            ERR("Failed to get stream\n");
            break;
        }
        WriteFile( file, buffer, sz, &write, NULL );
    } while (sz == sizeof buffer);

    CloseHandle( file );
    if (r != ERROR_SUCCESS) goto error;

    if (msi_install_is_elevated())
    {
        if (!(binary->guard = guard_program_file( tmpfile ))) goto error;
        if (!is_same_as_stream( binary->guard, row ))
        {
            ERR( "%s is not what was written to it\n", debugstr_w(tmpfile) );
            CloseHandle( binary->guard );
            goto error;
        }
    }

    binary->source = wcsdup( source );
    binary->tmpfile = tmpfile;
    list_add_tail( &package->binaries, &binary->entry );

    msiobj_release( &row->hdr );
    return binary;

error:
    if (row) msiobj_release( &row->hdr );
    DeleteFileW( tmpfile );
    free( tmpfile );
    free( binary );
    return NULL;
}

static MSIBINARY *get_temp_binary(MSIPACKAGE *package, LPCWSTR source)
{
    MSIBINARY *binary;

    LIST_FOR_EACH_ENTRY( binary, &package->binaries, MSIBINARY, entry )
    {
        if (!wcscmp( binary->source, source ))
            return binary;
    }

    return create_temp_binary(package, source);
}

static void file_running_action(MSIPACKAGE* package, HANDLE Handle,
                                BOOL process, LPCWSTR name)
{
    struct running_action *action;

    action = malloc( sizeof(*action) );

    action->handle = Handle;
    action->process = process;
    action->name = wcsdup(name);

    list_add_tail( &package->RunningActions, &action->entry );
}

static UINT custom_get_process_return( HANDLE process )
{
    DWORD rc = 0;

    GetExitCodeProcess( process, &rc );
    TRACE( "exit code is %lu\n", rc );
    if (rc != 0)
        return ERROR_FUNCTION_FAILED;
    return ERROR_SUCCESS;
}

static UINT custom_get_thread_return( MSIPACKAGE *package, HANDLE thread )
{
    DWORD rc = 0;

    GetExitCodeThread( thread, &rc );

    switch (rc)
    {
    case ERROR_FUNCTION_NOT_CALLED:
    case ERROR_SUCCESS:
    case ERROR_INSTALL_USEREXIT:
    case ERROR_INSTALL_FAILURE:
    case ERROR_NO_MORE_ITEMS:
        return rc;
    case ERROR_INSTALL_SUSPEND:
        ACTION_ForceReboot( package );
        return ERROR_SUCCESS;
    default:
        ERR( "invalid Return Code %lu\n", rc );
        return ERROR_INSTALL_FAILURE;
    }
}

static UINT wait_process_handle(MSIPACKAGE* package, UINT type,
                           HANDLE ProcessHandle, LPCWSTR name)
{
    UINT rc = ERROR_SUCCESS;

    if (!(type & msidbCustomActionTypeAsync))
    {
        TRACE("waiting for %s\n", debugstr_w(name));

        msi_dialog_check_messages(ProcessHandle);

        if (!(type & msidbCustomActionTypeContinue))
            rc = custom_get_process_return(ProcessHandle);

        CloseHandle(ProcessHandle);
    }
    else
    {
        TRACE("%s running in background\n", debugstr_w(name));

        if (!(type & msidbCustomActionTypeContinue))
            file_running_action(package, ProcessHandle, TRUE, name);
        else
            CloseHandle(ProcessHandle);
    }

    return rc;
}

typedef struct
{
    struct list entry;
    MSIPACKAGE *package;
    LPWSTR source;
    LPWSTR target;
    HANDLE handle;
    LPWSTR action;
    INT type;
    GUID guid;
    DWORD arch;
    BOOL syshost;  /* WineExplorer: runs as SYSTEM in session 0 (syshost.c) */
} custom_action_info;

static void free_custom_action_data( custom_action_info *info )
{
    EnterCriticalSection( &custom_action_cs );

    list_remove( &info->entry );
    if (info->handle)
        CloseHandle( info->handle );
    free( info->action );
    free( info->source );
    free( info->target );
    msiobj_release( &info->package->hdr );
    free( info );

    LeaveCriticalSection( &custom_action_cs );
}

static UINT wait_thread_handle( custom_action_info *info )
{
    UINT rc = ERROR_SUCCESS;

    if (!(info->type & msidbCustomActionTypeAsync))
    {
        TRACE("waiting for %s\n", debugstr_w( info->action ));

        msi_dialog_check_messages( info->handle );

        if (!(info->type & msidbCustomActionTypeContinue))
            rc = custom_get_thread_return( info->package, info->handle );

        free_custom_action_data( info );
    }
    else
    {
        TRACE("%s running in background\n", debugstr_w( info->action ));
    }

    return rc;
}

static custom_action_info *find_action_by_guid( const GUID *guid )
{
    custom_action_info *info;
    BOOL found = FALSE;

    EnterCriticalSection( &custom_action_cs );

    LIST_FOR_EACH_ENTRY( info, &pending_custom_actions, custom_action_info, entry )
    {
        if (IsEqualGUID( &info->guid, guid ))
        {
            found = TRUE;
            break;
        }
    }

    LeaveCriticalSection( &custom_action_cs );

    if (!found)
        return NULL;

    return info;
}

static void handle_msi_break( const WCHAR *action )
{
    const WCHAR fmt[] = L"To debug your custom action, attach your debugger to process %u (0x%x) and press OK";
    WCHAR val[MAX_PATH], msg[100];

    if (!GetEnvironmentVariableW( L"MsiBreak", val, MAX_PATH ) || wcscmp( val, action )) return;

    swprintf( msg, ARRAY_SIZE(msg), fmt, GetCurrentProcessId(), GetCurrentProcessId() );
    MessageBoxW( NULL, msg, L"Windows Installer", MB_OK );
    DebugBreak();
}

#ifdef __i386__
/* wrapper for apps that don't declare the thread function correctly */
extern UINT custom_proc_wrapper( MsiCustomActionEntryPoint entry, MSIHANDLE hinst );
__ASM_GLOBAL_FUNC(custom_proc_wrapper,
                  "pushl %ebp\n\t"
                  __ASM_CFI(".cfi_adjust_cfa_offset 4\n\t")
                  __ASM_CFI(".cfi_rel_offset %ebp,0\n\t")
                  "movl %esp,%ebp\n\t"
                  __ASM_CFI(".cfi_def_cfa_register %ebp\n\t")
                  "subl $4,%esp\n\t"
                  "pushl 12(%ebp)\n\t"
                  "call *8(%ebp)\n\t"
                  "leave\n\t"
                  __ASM_CFI(".cfi_def_cfa %esp,4\n\t")
                  __ASM_CFI(".cfi_same_value %ebp\n\t")
                  "ret" )
#else
static UINT custom_proc_wrapper( MsiCustomActionEntryPoint entry, MSIHANDLE hinst )
{
    return entry(hinst);
}
#endif

UINT CDECL __wine_msi_call_dll_function(DWORD client_pid, const GUID *guid)
{
    WCHAR endpoint[MSI_CUSTOM_ENDPOINT_LEN];

    swprintf(endpoint, ARRAY_SIZE(endpoint), MSI_CUSTOM_ENDPOINT, client_pid);
    return custom_call_dll_function(endpoint, guid, NULL);
}

/* WineExplorer: the SYSTEM host (syshost.c) names its own endpoint, a relay to the client, and loads the copy of
 * the DLL it wrote itself, not the client's path that remote_GetActionInfo returns */
UINT custom_call_dll_function(const WCHAR *endpoint, const GUID *guid, const WCHAR *dll_override)
{
    MsiCustomActionEntryPoint fn;
    MSIHANDLE remote_package = 0;
    RPC_WSTR binding_str;
    MSIHANDLE hPackage;
    RPC_STATUS status;
    WCHAR *dll = NULL, *action = NULL;
    LPSTR proc = NULL;
    HANDLE hModule;
    INT type;
    UINT r;

    TRACE("%s\n", debugstr_guid( guid ));

    if (!rpc_handle)
    {
        status = RpcStringBindingComposeW(NULL, (WCHAR *)L"ncalrpc", NULL, (WCHAR *)endpoint, NULL, &binding_str);
        if (status != RPC_S_OK)
        {
            ERR("RpcStringBindingCompose failed: %#lx\n", status);
            return status;
        }
        status = RpcBindingFromStringBindingW(binding_str, &rpc_handle);
        if (status != RPC_S_OK)
        {
            ERR("RpcBindingFromStringBinding failed: %#lx\n", status);
            return status;
        }
        RpcStringFreeW(&binding_str);
    }

    r = remote_GetActionInfo(guid, &action, &type, &dll, &proc, &remote_package);
    if (r != ERROR_SUCCESS)
        return r;

    hPackage = alloc_msi_remote_handle( remote_package );
    if (!hPackage)
    {
        ERR( "failed to create handle for %#lx\n", remote_package );
        midl_user_free( action );
        midl_user_free( dll );
        midl_user_free( proc );
        return ERROR_INSTALL_FAILURE;
    }

    hModule = LoadLibraryW( dll_override ? dll_override : dll );
    if (!hModule)
    {
        ERR( "failed to load dll %s (%lu)\n", debugstr_w( dll_override ? dll_override : dll ), GetLastError() );
        midl_user_free( action );
        midl_user_free( dll );
        midl_user_free( proc );
        MsiCloseHandle( hPackage );
        return ERROR_SUCCESS;
    }

    fn = (MsiCustomActionEntryPoint) GetProcAddress( hModule, proc );
    if (!fn) WARN( "GetProcAddress(%s) failed\n", debugstr_a(proc) );
    else
    {
        handle_msi_break(action);

        __TRY
        {
            r = custom_proc_wrapper( fn, hPackage );
        }
        __EXCEPT_ALL
        {
            ERR( "Custom action (%s:%s) caused an exception: %#lx\n",
                 debugstr_w(dll), debugstr_a(proc), GetExceptionCode() );
            r = ERROR_INSTALL_FAILURE;
        }
        __ENDTRY;
    }

    FreeLibrary(hModule);

    midl_user_free(action);
    midl_user_free(dll);
    midl_user_free(proc);

    MsiCloseAllHandles();
    return r;
}

/* The elevation switch (HKLM\Software\Wine\Elevation\Helper) as the server enforces it (B84: one source). While
 * enforced, a linked token is never used, the elevation broker starts elevated programs
 * (docs/ELEVATION_CALLERS_WORKORDER.md, E4). */
BOOL msi_elevation_helper_unset(void)
{
    return !__wine_elevation_enforced();
}

static HANDLE get_admin_token(void)
{
    TOKEN_ELEVATION_TYPE type;
    TOKEN_LINKED_TOKEN linked;
    DWORD size;

    /* Under enforcement the custom action server runs with the caller's own token; a per-machine install has
     * been handed to the broker already (msi_install_through_broker). */
    if (!msi_elevation_helper_unset()) return NULL;

    if (!GetTokenInformation(GetCurrentThreadEffectiveToken(), TokenElevationType, &type, sizeof(type), &size)
            || type == TokenElevationTypeFull)
        return NULL;

    if (!GetTokenInformation(GetCurrentThreadEffectiveToken(), TokenLinkedToken, &linked, sizeof(linked), &size))
        return NULL;
    return linked.LinkedToken;
}

typedef DWORD (WINAPI *WEXELEVATERUN)(const WCHAR *, const WCHAR *, const WCHAR *, const WCHAR *, DWORD, DWORD,
                                      DWORD, HANDLE *, DWORD *);

/* The broker's refusal of an image on a file system that gives no read leases (UDF). Defined in wexelevate.h in
 * the WineExplorer tree; every consumer maps it back to ERROR_NOT_SUPPORTED. The image here is always msiexec in
 * the system directory, so this value cannot actually arrive. */
#define WEXELEVATE_E_NO_IMAGE_LEASE 0x20150

/* path as the elevated msiexec can open it: that one runs in the machine root, whose C: is not the caller's (a limited
 * user's own prefix), so a package on the caller's C: (the Desktop, Downloads) would name a file that is not there,
 * and the broker, which opens the package to freeze it, refuses the request. The Unix root, Z:, is the same for both:
 * the result is the file's Z: path, or NULL when it has none (the caller then keeps the path as it is). */
static WCHAR *path_for_broker(const WCHAR *path)
{
    WCHAR full[MAX_PATH], *ret, *q;
    char *unix_name;
    DWORD len;
    int n;

    len = GetFullPathNameW(path, ARRAY_SIZE(full), full, NULL);
    if (!len || len >= ARRAY_SIZE(full)) return NULL;
    if (!(unix_name = wine_get_unix_file_name(full))) return NULL;
    ret = NULL;
    if (unix_name[0] == '/' && (n = MultiByteToWideChar(CP_UNIXCP, 0, unix_name, -1, NULL, 0)) > 0 &&
            n + 2 <= MAX_PATH && (ret = malloc((n + 2) * sizeof(WCHAR))))
    {
        ret[0] = 'Z';
        ret[1] = ':';
        MultiByteToWideChar(CP_UNIXCP, 0, unix_name, -1, ret + 2, n);
        for (q = ret + 2; *q; q++) if (*q == '/') *q = '\\';
        /* the path goes on a command line in quotes */
        if (wcschr(ret, '"')) { free(ret); ret = NULL; }
    }
    HeapFree(GetProcessHeap(), 0, unix_name);
    return ret;
}

#define BROKER_WAIT 15000

/* The broker refuses every request with ERROR_NOT_SUPPORTED when it has not got the system role, which can be so for a while after
 * a logon (B51). It says that before it asks for consent, so the request is made again for a short time. A refusal after a
 * consent has taken longer (only the first request may, when it starts the service): repeated, it would ask again. */
static DWORD run_through_broker(WEXELEVATERUN run, const WCHAR *image, const WCHAR *cmd, const WCHAR *cwd, HANDLE *process, DWORD *pid)
{
    ULONGLONG start = GetTickCount64(), before;
    DWORD err;

    for (before = start;; before = GetTickCount64())
    {
        err = run(image, cmd, cwd, NULL, 0, SW_SHOWNORMAL, 1 /* WEXELEVATE_WANT_HANDLE */, process, pid);
        if (err != ERROR_NOT_SUPPORTED || GetTickCount64() - start >= BROKER_WAIT) return err;
        if (before != start && GetTickCount64() - before > 1000) return err;
        WARN("the elevation broker is not ready, trying again\n");
        Sleep(1000);
    }
}

/* Says in the log and, where the user interface shows messages, in a message box that the broker cannot be used. */
static void report_broker_refusal(const WCHAR *package, DWORD level)
{
    char line[3 * MAX_PATH + 128], name[3 * MAX_PATH];
    WCHAR text[512], title[64];
    DWORD len, written;
    HANDLE log;

    WARN("the elevation broker cannot be used, %s is not installed\n", debugstr_w(package));
    if (gszLogFile && (log = CreateFileW(gszLogFile, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                                         OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL)) != INVALID_HANDLE_VALUE)
    {
        if (!WideCharToMultiByte(CP_ACP, 0, package, -1, name, sizeof(name), NULL, NULL)) name[0] = 0;
        len = snprintf(line, sizeof(line), "MSI (c): the elevation broker is not ready (error %u); %s was not installed\n",
                       ERROR_NOT_SUPPORTED, name);
        WriteFile(log, line, min(len, sizeof(line) - 1), &written, NULL);
        CloseHandle(log);
    }
    /* /qn, and /qb- which shows no modal dialogs */
    if ((level & INSTALLUILEVEL_MASK) == INSTALLUILEVEL_NONE || (level & INSTALLUILEVEL_PROGRESSONLY)) return;
    LoadStringW(msi_hInstance, IDS_BROKER_REFUSED, text, ARRAY_SIZE(text));
    LoadStringW(msi_hInstance, IDS_WINDOWS_INSTALLER, title, ARRAY_SIZE(title));
    MessageBoxW(gUIhwnd, text, title, MB_OK | MB_ICONERROR);
}

/* A per-machine install by a limited administrator, while elevation is enforced (the caller decides that it is
 * per-machine): start the same msiexec command line once through the elevation broker (one consent). The elevated msiexec runs the whole install, deferred
 * custom actions included, with the full token. Returns FALSE when this is not such an install (the caller goes
 * on as before); otherwise TRUE and *result is the exit code of the elevated msiexec, or the error of the broker
 * (cancel is ERROR_INSTALL_USEREXIT). */
BOOL msi_install_through_broker(const WCHAR *package, const WCHAR *props, DWORD level, UINT *result)
{
    static const WCHAR *ui_names[] = { L"", L"", L" /qn", L" /qb", L" /qr", L"" };
    TOKEN_ELEVATION_TYPE type;
    WEXELEVATERUN run;
    HMODULE wexhost;
    HANDLE process = NULL;
    WCHAR *cmd, *log = NULL, *pkg = NULL, *logfile = NULL, *dir = NULL, image[MAX_PATH], cwd[MAX_PATH], ui[16];
    DWORD size, err, code = 0, pid;

    if (!package || !package[0]) return FALSE;
    if (msi_elevation_helper_unset()) return FALSE;
    if (!GetTokenInformation(GetCurrentThreadEffectiveToken(), TokenElevationType, &type, sizeof(type), &size)
            || type != TokenElevationTypeLimited)
        return FALSE;
    /* a package file, or the code of a registered product ("{...}": removal, repair, patches) */
    if (package[0] != '{' && GetFileAttributesW(package) == INVALID_FILE_ATTRIBUTES) return FALSE;

    wcscpy(ui, ui_names[(level & INSTALLUILEVEL_MASK) <= 5 ? (level & INSTALLUILEVEL_MASK) : 5]);
    if ((level & INSTALLUILEVEL_MASK) == INSTALLUILEVEL_BASIC || (level & INSTALLUILEVEL_MASK) == INSTALLUILEVEL_NONE)
    {
        if (level & INSTALLUILEVEL_ENDDIALOG) wcscat(ui, L"+");
        if ((level & INSTALLUILEVEL_MASK) == INSTALLUILEVEL_BASIC)
        {
            if (level & INSTALLUILEVEL_PROGRESSONLY) wcscat(ui, L"-");
            if (level & INSTALLUILEVEL_HIDECANCEL) wcscat(ui, L"!");
        }
    }

    /* the package, the log file and the directory as the elevated msiexec in the machine root finds them */
    if (package[0] != '{' && (pkg = path_for_broker(package))) package = pkg;
    if (gszLogFile && (logfile = path_for_broker(gszLogFile))) TRACE("log file %s\n", debugstr_w(logfile));

    /* the caller's log file (msiexec /l*v) would be lost: the elevated msiexec appends to it */
    if (gszLogFile)
    {
        const WCHAR *name = logfile ? logfile : gszLogFile;

        if ((log = malloc((lstrlenW(name) + 16) * sizeof(WCHAR))))
            swprintf(log, lstrlenW(name) + 16, L" /l+*v \"%s\"", name);
    }
    free(logfile);

    swprintf(image, ARRAY_SIZE(image), L"%s\\msiexec.exe", sysdir);
    size = lstrlenW(image) + lstrlenW(package) + lstrlenW(ui) + (log ? lstrlenW(log) : 0) + (props ? lstrlenW(props) : 0) + 32;
    if (!(cmd = malloc(size * sizeof(WCHAR)))) { free(log); free(pkg); *result = ERROR_OUTOFMEMORY; return TRUE; }
    swprintf(cmd, size, L"\"%s\" /i \"%s\"%s%s %s", image, package, ui, log ? log : L"", props ? props : L"");
    free(log);

    if (!GetCurrentDirectoryW(ARRAY_SIZE(cwd), cwd)) cwd[0] = 0;
    else if ((dir = path_for_broker(cwd)))
    {
        lstrcpynW(cwd, dir, ARRAY_SIZE(cwd));
        free(dir);
    }
    /* no environment block: the elevated msiexec gets the administrator's default environment, as on Windows, where
     * the installer service never runs with the requester's (B260) */

    TRACE("per-machine install by a limited token, asking the broker: %s\n", debugstr_w(cmd));
    if (!(wexhost = LoadLibraryExW(L"wexhost.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32))
            || !(run = (WEXELEVATERUN)GetProcAddress(wexhost, "WexElevateRun")))
    {
        err = ERROR_NOT_SUPPORTED;
        if (wexhost) FreeLibrary(wexhost);
    }
    else
    {
        err = run_through_broker(run, image, cmd, cwd, &process, &pid);
        FreeLibrary(wexhost);
    }
    if (!err)
    {
        WaitForSingleObject(process, INFINITE);
        if (!GetExitCodeProcess(process, &code)) code = GetLastError();
        CloseHandle(process);
    }
    else if (err == ERROR_CANCELLED) code = ERROR_INSTALL_USEREXIT;
    else if (err == WEXELEVATE_E_NO_IMAGE_LEASE) code = ERROR_NOT_SUPPORTED;
    else code = err;
    if (err == ERROR_NOT_SUPPORTED) report_broker_refusal(package, level);

    free(pkg);
    free(cmd);
    *result = code;
    return TRUE;
}

/* The descriptor of the custom action endpoint: this process's user and SYSTEM only. The custom action hosts it
 * starts run as that user (custom_start_server), so they connect; another account, a session's user reaching an
 * install in session 0 included, does not. NULL if it cannot be built (the caller then fails, closed). */
static PSECURITY_DESCRIPTOR custom_endpoint_sd(void)
{
    BYTE buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    PSECURITY_DESCRIPTOR sd = NULL;
    WCHAR sddl[256], *user;
    HANDLE token;
    DWORD size;
    BOOL ok;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return NULL;
    ok = GetTokenInformation(token, TokenUser, buffer, sizeof(buffer), &size);
    CloseHandle(token);
    if (!ok || !ConvertSidToStringSidW(((TOKEN_USER *)buffer)->User.Sid, &user)) return NULL;
    swprintf(sddl, ARRAY_SIZE(sddl), L"O:%sD:(A;;GA;;;%s)(A;;GA;;;SY)", user, user);
    LocalFree(user);
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &sd, NULL))
        WARN("cannot build the custom action endpoint's descriptor: %lu\n", GetLastError());
    return sd;
}

static DWORD custom_start_server(MSIPACKAGE *package, DWORD arch, USHORT machine)
{
    WCHAR path[MAX_PATH], cmdline[MAX_PATH + 23], buffer[24];
    PROCESS_INFORMATION pi = {0};
    STARTUPINFOEXW si = { .StartupInfo.cb = sizeof(si) };
    HANDLE token;
    void *cookie;
    HANDLE pipe;
    SIZE_T size = 1024;
    USHORT process_machine, native_machine;
    DWORD flags = 0;

    if ((arch == SCS_32BIT_BINARY && package->custom_server_32_process) ||
        (arch == SCS_64BIT_BINARY && package->custom_server_64_process))
        return ERROR_SUCCESS;

    swprintf(buffer, ARRAY_SIZE(buffer), L"\\\\.\\pipe\\msica_%x_%d",
             GetCurrentProcessId(), arch == SCS_32BIT_BINARY ? 32 : 64);
    pipe = CreateNamedPipeW(buffer, PIPE_ACCESS_DUPLEX, 0, 1, sizeof(DWORD64), sizeof(GUID), 0, NULL);
    if (pipe == INVALID_HANDLE_VALUE)
    {
        ERR("failed to create custom action client pipe: %lu\n", GetLastError());
        return GetLastError();
    }

    if ((sizeof(void *) == 8 || is_wow64) && arch == SCS_32BIT_BINARY)
        GetSystemWow64DirectoryW(path, MAX_PATH - ARRAY_SIZE(L"\\msiexec.exe"));
    else
        wcscpy(path, sysdir);
    lstrcatW(path, L"\\msiexec.exe");
    swprintf(cmdline, ARRAY_SIZE(cmdline), L"%s -Embedding %d", path, GetCurrentProcessId());

    token = get_admin_token();
    IsWow64Process2(GetCurrentProcess(), &process_machine, &native_machine);

    if (machine == IMAGE_FILE_MACHINE_AMD64 && native_machine != IMAGE_FILE_MACHINE_AMD64)
    {
        si.lpAttributeList = malloc(size);
        InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &size);
        UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_MACHINE_TYPE, &machine, sizeof(machine), NULL, NULL);
        flags = EXTENDED_STARTUPINFO_PRESENT;
    }

    if (is_wow64 && arch == SCS_64BIT_BINARY)
    {
        Wow64DisableWow64FsRedirection(&cookie);
        CreateProcessAsUserW(token, path, cmdline, NULL, NULL, FALSE, flags, NULL, NULL, &si.StartupInfo, &pi);
        Wow64RevertWow64FsRedirection(cookie);
    }
    else
        CreateProcessAsUserW(token, path, cmdline, NULL, NULL, FALSE, flags, NULL, NULL, &si.StartupInfo, &pi);

    if (token) CloseHandle(token);
    free(si.lpAttributeList);
    CloseHandle(pi.hThread);

    if (arch == SCS_32BIT_BINARY)
    {
        package->custom_server_32_process = pi.hProcess;
        package->custom_server_32_pipe = pipe;
    }
    else
    {
        package->custom_server_64_process = pi.hProcess;
        package->custom_server_64_pipe = pipe;
    }

    if (!ConnectNamedPipe(pipe, NULL))
    {
        ERR("failed to connect to custom action server: %lu\n", GetLastError());
        return GetLastError();
    }

    return ERROR_SUCCESS;
}

void custom_stop_server(HANDLE process, HANDLE pipe)
{
    DWORD size;

    WriteFile(pipe, &GUID_NULL, sizeof(GUID_NULL), &size, NULL);
    WaitForSingleObject(process, INFINITE);
    CloseHandle(process);
    CloseHandle(pipe);
}

static DWORD WINAPI custom_client_thread(void *arg)
{
    custom_action_info *info = arg;
    DWORD64 thread64;
    HANDLE process;
    HANDLE thread;
    HANDLE pipe;
    DWORD size;
    DWORD rc;

    CoInitializeEx(NULL, COINIT_MULTITHREADED); /* needed to marshal streams */

    if (info->arch == SCS_32BIT_BINARY)
    {
        process = info->package->custom_server_32_process;
        pipe = info->package->custom_server_32_pipe;
    }
    else
    {
        process = info->package->custom_server_64_process;
        pipe = info->package->custom_server_64_pipe;
    }

    EnterCriticalSection(&custom_action_cs);

    if (!WriteFile(pipe, &info->guid, sizeof(info->guid), &size, NULL) ||
        size != sizeof(info->guid))
    {
        ERR("failed to write to custom action client pipe: %lu\n", GetLastError());
        LeaveCriticalSection(&custom_action_cs);
        return GetLastError();
    }
    if (!ReadFile(pipe, &thread64, sizeof(thread64), &size, NULL) || size != sizeof(thread64))
    {
        ERR("failed to read from custom action client pipe: %lu\n", GetLastError());
        LeaveCriticalSection(&custom_action_cs);
        return GetLastError();
    }

    LeaveCriticalSection(&custom_action_cs);

    if (DuplicateHandle(process, (HANDLE)(DWORD_PTR)thread64, GetCurrentProcess(),
        &thread, 0, FALSE, DUPLICATE_SAME_ACCESS | DUPLICATE_CLOSE_SOURCE))
    {
        WaitForSingleObject(thread, INFINITE);
        GetExitCodeThread(thread, &rc);
        CloseHandle(thread);
    }
    else
        rc = GetLastError();

    CoUninitialize();
    return rc;
}

/* based on kernel32.GetBinaryTypeW() */
static BOOL get_binary_type( const WCHAR *name, DWORD *type, USHORT *machine )
{
    HANDLE hfile, mapping;
    NTSTATUS status;

    hfile = CreateFileW( name, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, 0 );
    if (hfile == INVALID_HANDLE_VALUE)
        return FALSE;

    status = NtCreateSection( &mapping, STANDARD_RIGHTS_REQUIRED | SECTION_QUERY, NULL, NULL, PAGE_READONLY,
                              SEC_IMAGE, hfile );
    CloseHandle( hfile );

    switch (status)
    {
    case STATUS_SUCCESS:
        {
            SECTION_IMAGE_INFORMATION info;

            status = NtQuerySection( mapping, SectionImageInformation, &info, sizeof(info), NULL );
            CloseHandle( mapping );
            if (status) return FALSE;

            switch ((*machine = info.Machine))
            {
            case IMAGE_FILE_MACHINE_I386:
            case IMAGE_FILE_MACHINE_ARMNT:
                *type = SCS_32BIT_BINARY;
                return TRUE;
            case IMAGE_FILE_MACHINE_AMD64:
            case IMAGE_FILE_MACHINE_ARM64:
                *type = SCS_64BIT_BINARY;
                return TRUE;
            default:
                return FALSE;
            }
        }
    case STATUS_INVALID_IMAGE_WIN_64:
        *machine = IMAGE_FILE_MACHINE_UNKNOWN;
        *type = SCS_64BIT_BINARY;
        return TRUE;
    default:
        return FALSE;
    }
}

static BOOL custom_start_rpc_server( MSIPACKAGE *package )
{
    PSECURITY_DESCRIPTOR sd;
    RPC_STATUS status;
    WCHAR endpoint[MSI_CUSTOM_ENDPOINT_LEN];

    if (package->rpc_server_started) return TRUE;

    /* fail closed: without its descriptor the endpoint would admit everyone */
    if (!(sd = custom_endpoint_sd()))
    {
        ERR("no descriptor for the custom action endpoint\n");
        return FALSE;
    }
    swprintf(endpoint, ARRAY_SIZE(endpoint), MSI_CUSTOM_ENDPOINT, GetCurrentProcessId());
    status = RpcServerUseProtseqEpW((WCHAR *)L"ncalrpc", RPC_C_PROTSEQ_MAX_REQS_DEFAULT, endpoint, sd);
    LocalFree(sd);
    if (status != RPC_S_OK)
    {
        ERR("RpcServerUseProtseqEp failed: %#lx\n", status);
        return FALSE;
    }

    status = RpcServerRegisterIfEx(s_IWineMsiRemote_v0_0_s_ifspec, NULL, NULL,
        RPC_IF_AUTOLISTEN, RPC_C_LISTEN_MAX_CALLS_DEFAULT, NULL);
    if (status != RPC_S_OK)
    {
        ERR("RpcServerRegisterIfEx failed: %#lx\n", status);
        return FALSE;
    }

    package->rpc_server_started = 1;
    return TRUE;
}

static custom_action_info *new_custom_action_info( MSIPACKAGE *package, INT type, LPCWSTR source, LPCWSTR target,
                                                   LPCWSTR action )
{
    custom_action_info *info;

    if (!(info = calloc( 1, sizeof(*info) ))) return NULL;

    msiobj_addref( &package->hdr );
    info->package = package;
    info->type = type;
    info->target = wcsdup( target );
    info->source = wcsdup( source );
    info->action = wcsdup( action );
    CoCreateGuid( &info->guid );

    EnterCriticalSection( &custom_action_cs );
    list_add_tail( &pending_custom_actions, &info->entry );
    LeaveCriticalSection( &custom_action_cs );
    return info;
}

static custom_action_info *do_msidbCustomActionTypeDll(
    MSIPACKAGE *package, INT type, LPCWSTR source, LPCWSTR target, LPCWSTR action )
{
    custom_action_info *info;
    USHORT machine = IMAGE_FILE_MACHINE_UNKNOWN;
    BOOL ret;

    if (!(info = new_custom_action_info( package, type, source, target, action ))) return NULL;

    if (!custom_start_rpc_server( package ))
    {
        free_custom_action_data( info );
        return NULL;
    }

    ret = get_binary_type(source, &info->arch, &machine);
    if (!ret)
        info->arch = (sizeof(void *) == 8 ? SCS_64BIT_BINARY : SCS_32BIT_BINARY);

    if (info->arch == SCS_64BIT_BINARY && sizeof(void *) == 4 && !is_wow64)
    {
        ERR("Attempt to run a 64-bit custom action inside a 32-bit WINEPREFIX.\n");
        free_custom_action_data( info );
        return NULL;
    }

    custom_start_server(package, info->arch, machine);

    info->handle = CreateThread(NULL, 0, custom_client_thread, info, 0, NULL);
    if (!info->handle)
    {
        free_custom_action_data( info );
        return NULL;
    }

    return info;
}

/* WineExplorer: a deferred action without impersonation of an elevated per-machine install runs as SYSTEM in
 * session 0 (syshost.c; docs/MSI_NOIMPERSONATE_SYSTEM.md). Its binary goes there straight from the package. The
 * action's thread here waits for the host's answer; its exit code is what the action returned, as for a DLL that runs
 * in the ordinary custom action server. */
struct syshost_dll
{
    struct msi_syshost_run *run;
    const WCHAR *action;    /* the action's info has it, which outlives the thread */
};

static DWORD WINAPI syshost_dll_thread( void *arg )
{
    struct syshost_dll dll = *(struct syshost_dll *)arg;
    UINT code = ERROR_INSTALL_FAILURE, r;

    free( arg );
    if ((r = msi_syshost_wait( dll.run, &code )))
    {
        ERR( "SYSTEM custom action %s did not run: %u\n", debugstr_w(dll.action), r );
        return ERROR_INSTALL_FAILURE;
    }
    return code;
}

/* a binary of the package's Binary table */
static IStream *open_binary_stream( MSIPACKAGE *package, const WCHAR *source )
{
    IStream *stream = NULL;
    MSIRECORD *row;

    if (!(row = MSI_QueryGetRecord( package->db, L"SELECT * FROM `Binary` WHERE `Name` = '%s'", source ))) return NULL;
    if (MSI_RecordGetIStream( row, 2, &stream )) stream = NULL;
    msiobj_release( &row->hdr );
    return stream;
}

static BOOL read_stream_at( IStream *stream, LONGLONG pos, void *buffer, ULONG size )
{
    LARGE_INTEGER offset = { .QuadPart = pos };
    ULONG got;

    return SUCCEEDED(IStream_Seek( stream, offset, STREAM_SEEK_SET, NULL )) &&
           SUCCEEDED(IStream_Read( stream, buffer, size, &got )) && got == size;
}

/* the host's bitness for a binary: its header's, as get_binary_type does for a file */
static DWORD stream_arch( IStream *stream )
{
    struct
    {
        DWORD signature;
        IMAGE_FILE_HEADER file;
    } nt;
    IMAGE_DOS_HEADER dos;

    if (read_stream_at( stream, 0, &dos, sizeof(dos) ) && dos.e_magic == IMAGE_DOS_SIGNATURE && dos.e_lfanew > 0 &&
        read_stream_at( stream, dos.e_lfanew, &nt, sizeof(nt) ) && nt.signature == IMAGE_NT_SIGNATURE)
    {
        switch (nt.file.Machine)
        {
        case IMAGE_FILE_MACHINE_I386:
        case IMAGE_FILE_MACHINE_ARMNT:
            return SCS_32BIT_BINARY;
        case IMAGE_FILE_MACHINE_AMD64:
        case IMAGE_FILE_MACHINE_ARM64:
            return SCS_64BIT_BINARY;
        }
    }
    return sizeof(void *) == 8 ? SCS_64BIT_BINARY : SCS_32BIT_BINARY;
}

BOOL custom_action_runs_in_syshost( const GUID *guid )
{
    custom_action_info *info = find_action_by_guid( guid );

    return info && info->syshost;
}

/* NULL with *fallback set: no host (no session 0); the action then runs as the user, as before */
static custom_action_info *do_syshost_dll( MSIPACKAGE *package, INT type, LPCWSTR source, LPCWSTR target,
                                           LPCWSTR action, BOOL *fallback )
{
    struct syshost_dll *dll = NULL;
    custom_action_info *info = NULL;
    IStream *stream;
    DWORD arch;
    UINT r, code;

    *fallback = FALSE;
    if (!(stream = open_binary_stream( package, source ))) return NULL;
    arch = stream_arch( stream );
    if ((r = msi_syshost_connect( package, arch )))
    {
        /* only a prefix without session 0 runs the action as the user (msi_syshost_connect says so in
         * syshost_unavailable, not in its return value); any other failure fails it */
        *fallback = package->syshost_unavailable;
        if (!*fallback) ERR( "SYSTEM custom action %s cannot run: %u\n", debugstr_w(action), r );
        goto failed;
    }
    if (!custom_start_rpc_server( package )) goto failed;
    if (!(dll = calloc( 1, sizeof(*dll) ))) goto failed;
    if (!(info = new_custom_action_info( package, type, source, target, action ))) goto failed;
    info->arch = arch;
    info->syshost = TRUE;
    dll->action = info->action;
    if ((r = msi_syshost_start( package, arch, WEX_MSISYS_KIND_DLL, &info->guid, info->action, stream, info->target,
                                FALSE, &dll->run )))
    {
        ERR( "SYSTEM custom action %s did not run: %u\n", debugstr_w(action), r );
        goto failed;
    }
    if (!(info->handle = CreateThread( NULL, 0, syshost_dll_thread, dll, 0, NULL )))
    {
        msi_syshost_wait( dll->run, &code );  /* it runs already: not left behind */
        goto failed;
    }
    IStream_Release( stream );
    return info;

failed:
    if (info) free_custom_action_data( info );
    free( dll );
    IStream_Release( stream );
    return NULL;
}

/* EXE actions: the host starts the process; here a thread waits for its answer (the exit code) */
struct syshost_exe
{
    struct msi_syshost_run *run;
    UINT code;
    UINT status;
};

static DWORD WINAPI syshost_exe_thread( void *arg )
{
    struct syshost_exe *exe = arg;

    exe->status = msi_syshost_wait( exe->run, &exe->code );
    return 0;
}

/* TRUE when the action ran in the host (*rc is its result); FALSE: the caller runs it as before */
static BOOL syshost_exe( MSIPACKAGE *package, const WCHAR *source, const WCHAR *arg, INT type, const WCHAR *action,
                         UINT *rc )
{
    BOOL async = !!(type & msidbCustomActionTypeAsync);
    struct syshost_exe exe = { 0 };
    IStream *stream;
    HANDLE thread;
    DWORD arch;
    GUID guid;
    UINT r;

    if (!msi_syshost_wanted( package, type )) return FALSE;
    if (!(stream = open_binary_stream( package, source )))
    {
        *rc = ERROR_FUNCTION_FAILED;
        return TRUE;
    }
    arch = stream_arch( stream );
    if ((r = msi_syshost_connect( package, arch )))
    {
        IStream_Release( stream );
        /* only a prefix without session 0 (syshost_unavailable) runs the action as the user; any other failure fails
         * it (the install rolls back) */
        if (package->syshost_unavailable) return FALSE;
        ERR( "SYSTEM custom action %s cannot run: %u\n", debugstr_w(action), r );
        *rc = ERROR_INSTALL_FAILURE;
        return TRUE;
    }

    TRACE( "running %s as SYSTEM in session 0\n", debugstr_w(action) );
    CoCreateGuid( &guid );
    exe.status = msi_syshost_start( package, arch, WEX_MSISYS_KIND_EXE, &guid, action, stream, arg ? arg : L"", async,
                                    &exe.run );
    IStream_Release( stream );
    if (!exe.status)
    {
        if ((thread = CreateThread( NULL, 0, syshost_exe_thread, &exe, 0, NULL )))
        {
            msi_dialog_check_messages( thread );
            CloseHandle( thread );
        }
        else exe.status = msi_syshost_wait( exe.run, &exe.code );
    }

    *rc = ERROR_SUCCESS;
    if (exe.status)
    {
        /* the host could not run it, or went away: the action fails (never run again as the user) */
        ERR( "SYSTEM custom action %s did not run: %u\n", debugstr_w(action), exe.status );
        *rc = ERROR_INSTALL_FAILURE;
    }
    else if (!async && !(type & msidbCustomActionTypeContinue) && exe.code)
    {
        TRACE( "exit code is %u\n", exe.code );
        *rc = ERROR_FUNCTION_FAILED;
    }
    return TRUE;
}

static UINT HANDLE_CustomType1( MSIPACKAGE *package, const WCHAR *source, const WCHAR *target,
                                INT type, const WCHAR *action )
{
    custom_action_info *info;
    MSIBINARY *binary;
    BOOL fallback;

    if (msi_syshost_wanted( package, type ))
    {
        TRACE("Calling function %s from %s as SYSTEM in session 0\n", debugstr_w(target), debugstr_w(source));
        if ((info = do_syshost_dll( package, type, source, target, action, &fallback )))
            return wait_thread_handle( info );
        if (!fallback) return ERROR_FUNCTION_FAILED;
    }

    if (!(binary = get_temp_binary(package, source)))
        return ERROR_FUNCTION_FAILED;

    TRACE("Calling function %s from %s\n", debugstr_w(target), debugstr_w(binary->tmpfile));

    if (!(info = do_msidbCustomActionTypeDll( package, type, binary->tmpfile, target, action )))
        return ERROR_FUNCTION_FAILED;
    return wait_thread_handle( info );
}

static HANDLE execute_command( const WCHAR *app, WCHAR *arg, const WCHAR *dir )
{
    STARTUPINFOW si;
    PROCESS_INFORMATION info;
    WCHAR *exe = NULL, *cmd = NULL, *p;
    BOOL ret;

    if (app)
    {
        int len_arg = 0;
        DWORD len_exe;

        if (!(exe = malloc( MAX_PATH * sizeof(WCHAR) ))) return INVALID_HANDLE_VALUE;
        len_exe = SearchPathW( NULL, app, L".exe", MAX_PATH, exe, NULL );
        if (len_exe >= MAX_PATH)
        {
            free( exe );
            if (!(exe = malloc( len_exe * sizeof(WCHAR) ))) return INVALID_HANDLE_VALUE;
            len_exe = SearchPathW( NULL, app, L".exe", len_exe, exe, NULL );
        }
        if (!len_exe)
        {
            ERR("can't find executable %lu\n", GetLastError());
            free( exe );
            return INVALID_HANDLE_VALUE;
        }

        if (arg) len_arg = lstrlenW( arg );
        if (!(cmd = malloc( (len_exe + len_arg + 4) * sizeof(WCHAR) )))
        {
            free( exe );
            return INVALID_HANDLE_VALUE;
        }
        p = cmd;
        if (wcschr( exe, ' ' ))
        {
            *p++ = '\"';
            memcpy( p, exe, len_exe * sizeof(WCHAR) );
            p += len_exe;
            *p++ = '\"';
            *p = 0;
        }
        else
        {
            lstrcpyW( p, exe );
            p += len_exe;
        }
        if (arg)
        {
            *p++ = ' ';
            memcpy( p, arg, len_arg * sizeof(WCHAR) );
            p[len_arg] = 0;
        }
    }
    memset( &si, 0, sizeof(STARTUPINFOW) );
    ret = CreateProcessW( exe, exe ? cmd : arg, NULL, NULL, FALSE, 0, NULL, dir, &si, &info );
    free( cmd );
    free( exe );
    if (!ret)
    {
        ERR("unable to execute command %lu\n", GetLastError());
        return INVALID_HANDLE_VALUE;
    }
    CloseHandle( info.hThread );
    return info.hProcess;
}

static UINT HANDLE_CustomType2( MSIPACKAGE *package, const WCHAR *source, const WCHAR *target,
                                INT type, const WCHAR *action )
{
    MSIBINARY *binary;
    HANDLE handle;
    WCHAR *arg;
    UINT rc;

    deformat_string( package, target, &arg );
    if (syshost_exe( package, source, arg, type, action, &rc ))
    {
        free( arg );
        return rc;
    }

    if (!(binary = get_temp_binary(package, source)))
    {
        free( arg );
        return ERROR_FUNCTION_FAILED;
    }
    TRACE("exe %s arg %s\n", debugstr_w(binary->tmpfile), debugstr_w(arg));
    handle = execute_command( binary->tmpfile, arg, L"C:\\" );
    free( arg );
    if (handle == INVALID_HANDLE_VALUE) return ERROR_SUCCESS;
    return wait_process_handle( package, type, handle, action );
}

static UINT HANDLE_CustomType17( MSIPACKAGE *package, const WCHAR *source, const WCHAR *target,
                                 INT type, const WCHAR *action )
{
    custom_action_info *info;
    MSIFILE *file;

    TRACE("%s %s\n", debugstr_w(source), debugstr_w(target));

    file = msi_get_loaded_file( package, source );
    if (!file)
    {
        ERR("invalid file key %s\n", debugstr_w( source ));
        return ERROR_FUNCTION_FAILED;
    }

    if (!(info = do_msidbCustomActionTypeDll( package, type, file->TargetPath, target, action )))
        return ERROR_FUNCTION_FAILED;
    return wait_thread_handle( info );
}

static UINT HANDLE_CustomType18( MSIPACKAGE *package, const WCHAR *source, const WCHAR *target,
                                 INT type, const WCHAR *action )
{
    MSIFILE *file;
    HANDLE handle;
    WCHAR *arg;

    if (!(file = msi_get_loaded_file( package, source ))) return ERROR_FUNCTION_FAILED;

    deformat_string( package, target, &arg );
    TRACE("exe %s arg %s\n", debugstr_w(file->TargetPath), debugstr_w(arg));

    handle = execute_command( file->TargetPath, arg, L"C:\\" );
    free( arg );
    if (handle == INVALID_HANDLE_VALUE) return ERROR_SUCCESS;
    return wait_process_handle( package, type, handle, action );
}

static UINT HANDLE_CustomType19( MSIPACKAGE *package, const WCHAR *source, const WCHAR *target,
                                 INT type, const WCHAR *action )
{
    MSIRECORD *row = 0;
    LPWSTR deformated = NULL;

    deformat_string( package, target, &deformated );

    /* first try treat the error as a number */
    row = MSI_QueryGetRecord( package->db, L"SELECT `Message` FROM `Error` WHERE `Error` = '%s'", deformated );
    if( row )
    {
        LPCWSTR error = MSI_RecordGetString( row, 1 );
        if ((package->ui_level & INSTALLUILEVEL_MASK) != INSTALLUILEVEL_NONE)
            MessageBoxW( NULL, error, NULL, MB_OK );
        msiobj_release( &row->hdr );
    }
    else if ((package->ui_level & INSTALLUILEVEL_MASK) != INSTALLUILEVEL_NONE)
        MessageBoxW( NULL, deformated, NULL, MB_OK );

    free( deformated );

    return ERROR_INSTALL_FAILURE;
}

static WCHAR *build_msiexec_args( const WCHAR *filename, const WCHAR *params )
{
    UINT len_filename = wcslen( filename ), len_params = 0;
    UINT len = ARRAY_SIZE(L"/qb /i ") - 1;
    WCHAR *ret;

    if (params) len_params = wcslen( params );
    if (!(ret = malloc( (len + len_filename + len_params + 4) * sizeof(WCHAR) ))) return NULL;

    memcpy( ret, L"/qb /i ", sizeof(L"/qb /i ") );
    ret[len++] = '"';
    memcpy( ret + len, filename, len_filename * sizeof(WCHAR) );
    len += len_filename;
    ret[len++] = '"';
    if (params)
    {
        ret[len++] = ' ';
        wcscpy( ret + len, params );
    }
    return ret;
}

static UINT HANDLE_CustomType23( MSIPACKAGE *package, const WCHAR *source, const WCHAR *target,
                                 INT type, const WCHAR *action )
{
    WCHAR *dir, *filename, *args, *p;
    UINT len_dir, len_source = lstrlenW( source );
    HANDLE handle;

    if (!(dir = msi_dup_property( package->db, L"OriginalDatabase" ))) return ERROR_OUTOFMEMORY;
    if (!(p = wcsrchr( dir, '\\' )) && !(p = wcsrchr( dir, '/' )))
    {
        free( dir );
        return ERROR_FUNCTION_FAILED;
    }
    *p = 0;
    len_dir = p - dir;
    if (!(filename = malloc( (len_dir + len_source + 2) * sizeof(WCHAR) )))
    {
        free( dir );
        return ERROR_OUTOFMEMORY;
    }
    memcpy( filename, dir, len_dir * sizeof(WCHAR) );
    filename[len_dir++] = '\\';
    memcpy( filename + len_dir, source, len_source * sizeof(WCHAR) );
    filename[len_dir + len_source] = 0;

    if (!(args = build_msiexec_args( filename, target )))
    {
        free( dir );
        free( filename );
        return ERROR_OUTOFMEMORY;
    }

    TRACE("installing %s concurrently\n", debugstr_w(source));

    handle = execute_command( L"msiexec", args, dir );
    free( dir );
    free( filename );
    free( args );
    if (handle == INVALID_HANDLE_VALUE) return ERROR_SUCCESS;
    return wait_process_handle( package, type, handle, action );
}

static UINT write_substorage_to_file( MSIPACKAGE *package, const WCHAR *source, const WCHAR *filename )
{
    IStorage *src = NULL, *dst = NULL;
    UINT r = ERROR_FUNCTION_FAILED;
    HRESULT hr;

    hr = StgCreateDocfile( filename, STGM_CREATE|STGM_TRANSACTED|STGM_WRITE|STGM_SHARE_EXCLUSIVE, 0, &dst );
    if (FAILED( hr ))
    {
        WARN( "can't open destination storage %s (%#lx)\n", debugstr_w(filename), hr );
        goto done;
    }

    hr = IStorage_OpenStorage( package->db->storage, source, NULL, STGM_SHARE_EXCLUSIVE, NULL, 0, &src );
    if (FAILED( hr ))
    {
        WARN( "can't open source storage %s (%#lx)\n", debugstr_w(source), hr );
        goto done;
    }

    hr = IStorage_CopyTo( src, 0, NULL, NULL, dst );
    if (FAILED( hr ))
    {
        ERR( "failed to copy storage %s (%#lx)\n", debugstr_w(source), hr );
        goto done;
    }

    hr = IStorage_Commit( dst, 0 );
    if (FAILED( hr ))
        ERR( "failed to commit storage (%#lx)\n", hr );
    else
        r = ERROR_SUCCESS;

done:
    if (src) IStorage_Release( src );
    if (dst) IStorage_Release( dst );
    return r;
}

static UINT HANDLE_CustomType7( MSIPACKAGE *package, const WCHAR *source, const WCHAR *target,
                                INT type, const WCHAR *action )
{
    WCHAR *tmpfile, *args;
    MSIBINARY *binary = NULL;
    HANDLE handle;
    UINT r;

    if (!(tmpfile = msi_create_program_file( package ))) return ERROR_FUNCTION_FAILED;

    r = write_substorage_to_file( package, source, tmpfile );
    if (r != ERROR_SUCCESS)
        goto error;

    if (!(binary = calloc( 1, sizeof(*binary) ))) goto error;
    if (msi_install_is_elevated() && !(binary->guard = guard_program_file( tmpfile )))
    {
        free( binary );
        goto error;
    }
    binary->source  = NULL;
    binary->tmpfile = tmpfile;
    list_add_tail( &package->binaries, &binary->entry );

    if (!(args = build_msiexec_args( tmpfile, target ))) return ERROR_OUTOFMEMORY;

    TRACE("installing %s concurrently\n", debugstr_w(source));

    handle = execute_command( L"msiexec", args, L"C:\\" );
    free( args );
    if (handle == INVALID_HANDLE_VALUE) return ERROR_SUCCESS;
    return wait_process_handle( package, type, handle, action );

error:
    DeleteFileW( tmpfile );
    free( tmpfile );
    return ERROR_FUNCTION_FAILED;
}

static UINT HANDLE_CustomType50( MSIPACKAGE *package, const WCHAR *source, const WCHAR *target,
                                 INT type, const WCHAR *action )
{
    WCHAR *exe, *arg;
    HANDLE handle;

    if (!(exe = msi_dup_property( package->db, source ))) return ERROR_SUCCESS;

    deformat_string( package, target, &arg );
    TRACE("exe %s arg %s\n", debugstr_w(exe), debugstr_w(arg));

    handle = execute_command( exe, arg, L"C:\\" );
    free( exe );
    free( arg );
    if (handle == INVALID_HANDLE_VALUE) return ERROR_SUCCESS;
    return wait_process_handle( package, type, handle, action );
}

static UINT HANDLE_CustomType34( MSIPACKAGE *package, const WCHAR *source, const WCHAR *target,
                                 INT type, const WCHAR *action )
{
    const WCHAR *workingdir = NULL;
    HANDLE handle;
    WCHAR *cmd;

    if (source)
    {
        workingdir = msi_get_target_folder( package, source );
        if (!workingdir) return ERROR_FUNCTION_FAILED;
    }
    deformat_string( package, target, &cmd );
    if (!cmd) return ERROR_FUNCTION_FAILED;

    TRACE("cmd %s dir %s\n", debugstr_w(cmd), debugstr_w(workingdir));

    handle = execute_command( NULL, cmd, workingdir );
    free( cmd );
    if (handle == INVALID_HANDLE_VALUE) return ERROR_SUCCESS;
    return wait_process_handle( package, type, handle, action );
}

static DWORD ACTION_CallScript( const GUID *guid )
{
    custom_action_info *info;
    MSIHANDLE hPackage;
    UINT r = ERROR_FUNCTION_FAILED;

    info = find_action_by_guid( guid );
    if (!info)
    {
        ERR("failed to find action %s\n", debugstr_guid( guid) );
        return ERROR_FUNCTION_FAILED;
    }

    TRACE("function %s, script %s\n", debugstr_w( info->target ), debugstr_w( info->source ) );

    hPackage = alloc_msihandle( &info->package->hdr );
    if (hPackage)
    {
        r = call_script( hPackage, info->type, info->source, info->target, info->action );
        TRACE("script returned %u\n", r);
        MsiCloseHandle( hPackage );
    }
    else
        ERR("failed to create handle for %p\n", info->package );

    return r;
}

static DWORD WINAPI ScriptThread( LPVOID arg )
{
    LPGUID guid = arg;
    DWORD rc;

    TRACE("custom action (%#lx) started\n", GetCurrentThreadId() );

    rc = ACTION_CallScript( guid );

    TRACE("custom action (%#lx) returned %lu\n", GetCurrentThreadId(), rc );

    MsiCloseAllHandles();
    return rc;
}

static custom_action_info *do_msidbCustomActionTypeScript(
    MSIPACKAGE *package, INT type, LPCWSTR script, LPCWSTR function, LPCWSTR action )
{
    custom_action_info *info;

    info = malloc( sizeof *info );
    if (!info)
        return NULL;

    msiobj_addref( &package->hdr );
    info->package = package;
    info->type = type;
    info->target = wcsdup( function );
    info->source = wcsdup( script );
    info->action = wcsdup( action );
    CoCreateGuid( &info->guid );

    EnterCriticalSection( &custom_action_cs );
    list_add_tail( &pending_custom_actions, &info->entry );
    LeaveCriticalSection( &custom_action_cs );

    info->handle = CreateThread( NULL, 0, ScriptThread, &info->guid, 0, NULL );
    if (!info->handle)
    {
        free_custom_action_data( info );
        return NULL;
    }

    return info;
}

static UINT HANDLE_CustomType37_38( MSIPACKAGE *package, const WCHAR *source, const WCHAR *target,
                                    INT type, const WCHAR *action )
{
    custom_action_info *info;

    TRACE("%s %s\n", debugstr_w(source), debugstr_w(target));

    info = do_msidbCustomActionTypeScript( package, type, target, NULL, action );
    return wait_thread_handle( info );
}

static UINT HANDLE_CustomType5_6( MSIPACKAGE *package, const WCHAR *source, const WCHAR *target,
                                  INT type, const WCHAR *action )
{
    MSIRECORD *row = NULL;
    custom_action_info *info;
    CHAR *buffer = NULL;
    WCHAR *bufferw = NULL;
    DWORD sz = 0;
    UINT r;

    TRACE("%s %s\n", debugstr_w(source), debugstr_w(target));

    row = MSI_QueryGetRecord(package->db, L"SELECT * FROM `Binary` WHERE `Name` = '%s'", source);
    if (!row)
        return ERROR_FUNCTION_FAILED;

    r = MSI_RecordReadStream(row, 2, NULL, &sz);
    if (r != ERROR_SUCCESS) goto done;

    buffer = malloc( sz + 1 );
    if (!buffer)
    {
       r = ERROR_FUNCTION_FAILED;
       goto done;
    }

    r = MSI_RecordReadStream(row, 2, buffer, &sz);
    if (r != ERROR_SUCCESS)
        goto done;

    buffer[sz] = 0;
    bufferw = strdupAtoW(buffer);
    if (!bufferw)
    {
        r = ERROR_FUNCTION_FAILED;
        goto done;
    }

    info = do_msidbCustomActionTypeScript( package, type, bufferw, target, action );
    r = wait_thread_handle( info );

done:
    free(bufferw);
    free(buffer);
    msiobj_release(&row->hdr);
    return r;
}

static UINT HANDLE_CustomType21_22( MSIPACKAGE *package, const WCHAR *source, const WCHAR *target,
                                    INT type, const WCHAR *action )
{
    custom_action_info *info;
    MSIFILE *file;
    HANDLE hFile;
    DWORD sz, szHighWord = 0, read;
    CHAR *buffer=NULL;
    WCHAR *bufferw=NULL;
    BOOL bRet;
    UINT r;

    TRACE("%s %s\n", debugstr_w(source), debugstr_w(target));

    file = msi_get_loaded_file(package, source);
    if (!file)
    {
        ERR("invalid file key %s\n", debugstr_w(source));
        return ERROR_FUNCTION_FAILED;
    }

    hFile = msi_create_file( package, file->TargetPath, GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING, 0 );
    if (hFile == INVALID_HANDLE_VALUE) return ERROR_FUNCTION_FAILED;

    sz = GetFileSize(hFile, &szHighWord);
    if (sz == INVALID_FILE_SIZE || szHighWord != 0)
    {
        CloseHandle(hFile);
        return ERROR_FUNCTION_FAILED;
    }
    buffer = malloc( sz + 1 );
    if (!buffer)
    {
        CloseHandle(hFile);
        return ERROR_FUNCTION_FAILED;
    }
    bRet = ReadFile(hFile, buffer, sz, &read, NULL);
    CloseHandle(hFile);
    if (!bRet)
    {
        r = ERROR_FUNCTION_FAILED;
        goto done;
    }
    buffer[read] = 0;
    bufferw = strdupAtoW(buffer);
    if (!bufferw)
    {
        r = ERROR_FUNCTION_FAILED;
        goto done;
    }
    info = do_msidbCustomActionTypeScript( package, type, bufferw, target, action );
    r = wait_thread_handle( info );

done:
    free(bufferw);
    free(buffer);
    return r;
}

static UINT HANDLE_CustomType53_54( MSIPACKAGE *package, const WCHAR *source, const WCHAR *target,
                                    INT type, const WCHAR *action )
{
    custom_action_info *info;
    WCHAR *prop;

    TRACE("%s %s\n", debugstr_w(source), debugstr_w(target));

    prop = msi_dup_property( package->db, source );
    if (!prop) return ERROR_SUCCESS;

    info = do_msidbCustomActionTypeScript( package, type, prop, NULL, action );
    free(prop);
    return wait_thread_handle( info );
}

static BOOL action_type_matches_script( UINT type, UINT script )
{
    switch (script)
    {
    case SCRIPT_NONE:
        return FALSE;
    case SCRIPT_INSTALL:
        return !(type & msidbCustomActionTypeCommit) && !(type & msidbCustomActionTypeRollback);
    case SCRIPT_COMMIT:
        return (type & msidbCustomActionTypeCommit);
    case SCRIPT_ROLLBACK:
        return (type & msidbCustomActionTypeRollback);
    default:
        ERR("unhandled script %u\n", script);
    }
    return FALSE;
}

static UINT defer_custom_action( MSIPACKAGE *package, const WCHAR *action, UINT type )
{
    WCHAR *actiondata = msi_dup_property( package->db, action );
    WCHAR *usersid = msi_dup_property( package->db, L"UserSID" );
    WCHAR *prodcode = msi_dup_property( package->db, L"ProductCode" );
    WCHAR *deferred = get_deferred_action( action, actiondata, usersid, prodcode );

    if (!deferred)
    {
        free( actiondata );
        free( usersid );
        free( prodcode );
        return ERROR_OUTOFMEMORY;
    }
    if (type & msidbCustomActionTypeCommit)
    {
        TRACE("deferring commit action\n");
        msi_schedule_action( package, SCRIPT_COMMIT, deferred );
    }
    else if (type & msidbCustomActionTypeRollback)
    {
        TRACE("deferring rollback action\n");
        msi_schedule_action( package, SCRIPT_ROLLBACK, deferred );
    }
    else
    {
        TRACE("deferring install action\n");
        msi_schedule_action( package, SCRIPT_INSTALL, deferred );
    }

    free( actiondata );
    free( usersid );
    free( prodcode );
    free( deferred );
    return ERROR_SUCCESS;
}

UINT ACTION_CustomAction(MSIPACKAGE *package, const WCHAR *action)
{
    UINT rc = ERROR_SUCCESS;
    MSIRECORD *row;
    UINT type;
    const WCHAR *source, *target, *ptr, *deferred_data = NULL;
    WCHAR *deformated = NULL;
    int len;

    /* deferred action: [properties]Action */
    if ((ptr = wcsrchr(action, ']')))
    {
        deferred_data = action;
        action = ptr + 1;
    }

    row = MSI_QueryGetRecord( package->db, L"SELECT * FROM `CustomAction` WHERE `Action` = '%s'", action );
    if (!row)
        return ERROR_FUNCTION_NOT_CALLED;

    type = MSI_RecordGetInteger(row,2);
    source = MSI_RecordGetString(row,3);
    target = MSI_RecordGetString(row,4);

    TRACE("Handling custom action %s (%x %s %s)\n",debugstr_w(action),type,
          debugstr_w(source), debugstr_w(target));

    /* handle some of the deferred actions */
    if (type & msidbCustomActionTypeTSAware)
        FIXME("msidbCustomActionTypeTSAware not handled\n");

    if (type & msidbCustomActionTypeInScript)
    {
        /* WineExplorer: DLL and Binary-table EXE actions of an elevated per-machine install run as SYSTEM in
         * session 0 when its service is there (syshost.c); the rest still runs as the installing user */
        if ((type & msidbCustomActionTypeNoImpersonate) && !msi_syshost_wanted( package, type ))
            WARN("msidbCustomActionTypeNoImpersonate not handled\n");
        else if ((type & msidbCustomActionTypeNoImpersonate) && (type & CUSTOM_ACTION_TYPE_MASK) != 1 &&
                 (type & CUSTOM_ACTION_TYPE_MASK) != 2)
            FIXME("custom action %s (type %u) without impersonation runs as the installing user\n",
                  debugstr_w(action), type & CUSTOM_ACTION_TYPE_MASK);

        if (!action_type_matches_script(type, package->script))
        {
            rc = defer_custom_action( package, action, type );
            goto end;
        }
        else
        {
            LPWSTR actiondata = msi_dup_property( package->db, action );

            if (type & msidbCustomActionTypeInScript)
                package->scheduled_action_running = TRUE;

            if (type & msidbCustomActionTypeCommit)
                package->commit_action_running = TRUE;

            if (type & msidbCustomActionTypeRollback)
                package->rollback_action_running = TRUE;

            if (deferred_data)
                set_deferred_action_props(package, deferred_data);
            else if (actiondata)
                msi_set_property( package->db, L"CustomActionData", actiondata, -1 );
            else
                msi_set_property( package->db, L"CustomActionData", L"", -1 );

            free(actiondata);
        }
    }
    else if (!check_execution_scheduling_options(package,action,type))
    {
        rc = ERROR_SUCCESS;
        goto end;
    }

    switch (type & CUSTOM_ACTION_TYPE_MASK)
    {
    case 1: /* DLL file stored in a Binary table stream */
        rc = HANDLE_CustomType1( package, source, target, type, action );
        break;
    case 2: /* EXE file stored in a Binary table stream */
        rc = HANDLE_CustomType2( package, source, target, type, action );
        break;
    case 5:
    case 6: /* JScript/VBScript file stored in a Binary table stream */
        rc = HANDLE_CustomType5_6( package, source, target, type, action );
        break;
    case 7: /* Concurrent install from substorage */
        deformat_string( package, target, &deformated );
        rc = HANDLE_CustomType7( package, source, deformated, type, action );
        free( deformated );
        break;
    case 17:
        rc = HANDLE_CustomType17( package, source, target, type, action );
        break;
    case 18: /* EXE file installed with package */
        rc = HANDLE_CustomType18( package, source, target, type, action );
        break;
    case 19: /* Error that halts install */
        rc = HANDLE_CustomType19( package, source, target, type, action );
        break;
    case 21: /* JScript/VBScript file installed with the product */
    case 22:
        rc = HANDLE_CustomType21_22( package, source, target, type, action );
        break;
    case 23: /* Installs another package in the source tree */
        deformat_string( package, target, &deformated );
        rc = HANDLE_CustomType23( package, source, deformated, type, action );
        free( deformated );
        break;
    case 34: /* EXE to be run in specified directory */
        rc = HANDLE_CustomType34( package, source, target, type, action );
        break;
    case 35: /* Directory set with formatted text */
        deformat_string( package, target, &deformated );
        MSI_SetTargetPathW( package, source, deformated );
        free( deformated );
        break;
    case 37: /* JScript/VBScript text stored in target column */
    case 38:
        rc = HANDLE_CustomType37_38( package, source, target, type, action );
        break;
    case 50: /* EXE file specified by a property value */
        rc = HANDLE_CustomType50( package, source, target, type, action );
        break;
    case 51: /* Property set with formatted text */
        if (!source) break;
        len = deformat_string( package, target, &deformated );
        rc = msi_set_property( package->db, source, deformated, len );
        if (rc == ERROR_SUCCESS && !wcscmp( source, L"SourceDir" )) msi_reset_source_folders( package );
        free( deformated );
        break;
    case 53: /* JScript/VBScript text specified by a property value */
    case 54:
        rc = HANDLE_CustomType53_54( package, source, target, type, action );
        break;
    default:
        FIXME( "unhandled action type %u (%s %s)\n", type & CUSTOM_ACTION_TYPE_MASK, debugstr_w(source),
               debugstr_w(target) );
    }

end:
    package->scheduled_action_running = FALSE;
    package->commit_action_running = FALSE;
    package->rollback_action_running = FALSE;
    msiobj_release(&row->hdr);
    return rc;
}

void ACTION_FinishCustomActions(const MSIPACKAGE* package)
{
    struct list *item;
    HANDLE *wait_handles;
    unsigned int handle_count, i;
    custom_action_info *info, *cursor;

    while ((item = list_head( &package->RunningActions )))
    {
        struct running_action *action = LIST_ENTRY( item, struct running_action, entry );

        list_remove( &action->entry );

        TRACE("waiting for %s\n", debugstr_w( action->name ) );
        msi_dialog_check_messages( action->handle );

        CloseHandle( action->handle );
        free( action->name );
        free( action );
    }

    EnterCriticalSection( &custom_action_cs );

    handle_count = list_count( &pending_custom_actions );
    wait_handles = malloc( handle_count * sizeof(HANDLE) );

    handle_count = 0;
    LIST_FOR_EACH_ENTRY_SAFE( info, cursor, &pending_custom_actions, custom_action_info, entry )
    {
        if (info->package == package )
        {
            if (DuplicateHandle(GetCurrentProcess(), info->handle, GetCurrentProcess(), &wait_handles[handle_count], SYNCHRONIZE, FALSE, 0))
                handle_count++;
        }
    }

    LeaveCriticalSection( &custom_action_cs );

    for (i = 0; i < handle_count; i++)
    {
        msi_dialog_check_messages( wait_handles[i] );
        CloseHandle( wait_handles[i] );
    }
    free( wait_handles );

    EnterCriticalSection( &custom_action_cs );
    LIST_FOR_EACH_ENTRY_SAFE( info, cursor, &pending_custom_actions, custom_action_info, entry )
    {
        if (info->package == package)
            free_custom_action_data( info );
    }
    LeaveCriticalSection( &custom_action_cs );
}

UINT __cdecl s_remote_GetActionInfo(const GUID *guid, WCHAR **name, int *type, WCHAR **dll, char **func, MSIHANDLE *hinst)
{
    custom_action_info *info;

    info = find_action_by_guid(guid);
    if (!info)
        return ERROR_INVALID_DATA;

    *name = wcsdup(info->action);
    *type = info->type;
    /* WineExplorer: a SYSTEM action gets a deferred action's view of the package (syshost.c) */
    *hinst = info->syshost ? alloc_msihandle_restricted(&info->package->hdr) : alloc_msihandle(&info->package->hdr);
    *dll = wcsdup(info->source);
    *func = strdupWtoA(info->target);

    return ERROR_SUCCESS;
}

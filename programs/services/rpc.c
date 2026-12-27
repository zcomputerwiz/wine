/*
 * Services.exe - RPC functions
 *
 * Copyright 2007 Google (Mikolaj Zalewski)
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

#define WIN32_LEAN_AND_MEAN

#include <stdarg.h>
#include <ntstatus.h>
#include <windows.h>
#include <winternl.h>
#include <winsvc.h>
#include <ddk/ntddk.h>
#include <ntsecapi.h>
#include <sddl.h>
#include <rpc.h>
#include <rpcdcep.h>

#include "wine/list.h"
#include "wine/debug.h"
#include "wine/wex_pipe.h"

#include "services.h"
#include "svcctl.h"
#include "forward.h"

WINE_DEFAULT_DEBUG_CHANNEL(service);

static const GENERIC_MAPPING g_scm_generic =
{
    (STANDARD_RIGHTS_READ | SC_MANAGER_ENUMERATE_SERVICE | SC_MANAGER_QUERY_LOCK_STATUS),
    (STANDARD_RIGHTS_WRITE | SC_MANAGER_CREATE_SERVICE | SC_MANAGER_MODIFY_BOOT_CONFIG),
    (STANDARD_RIGHTS_EXECUTE | SC_MANAGER_CONNECT | SC_MANAGER_LOCK),
    SC_MANAGER_ALL_ACCESS
};

static const GENERIC_MAPPING g_svc_generic =
{
    (STANDARD_RIGHTS_READ | SERVICE_QUERY_CONFIG | SERVICE_QUERY_STATUS | SERVICE_INTERROGATE | SERVICE_ENUMERATE_DEPENDENTS),
    (STANDARD_RIGHTS_WRITE | SERVICE_CHANGE_CONFIG),
    (STANDARD_RIGHTS_EXECUTE | SERVICE_START | SERVICE_STOP | SERVICE_PAUSE_CONTINUE | SERVICE_USER_DEFINED_CONTROL),
    SERVICE_ALL_ACCESS
};

/* Native default descriptors (Microsoft, "Service Security and Access Rights"). The SCM lets Authenticated Users
 * connect, enumerate and read, LocalSystem also modify the boot configuration, and Administrators do anything.
 * A service lets Authenticated Users query, enumerate dependents, interrogate and send user-defined controls,
 * LocalSystem also start, stop and pause, and Administrators do anything. Wine's SERVICE_SET_STATUS (0x8000) is
 * added for LocalSystem: winedevice.exe loads a driver service (ZwLoadDriver) and reports its status, and no
 * services.exe process record names that process for the driver. */
static const WCHAR scm_sddl[] = L"O:SYG:SYD:(A;;0x20015;;;AU)(A;;0x20035;;;SY)(A;;0xf003f;;;BA)";
static const WCHAR svc_sddl[] = L"O:SYG:SYD:(A;;0x2018d;;;AU)(A;;0x2a1fd;;;SY)(A;;0xf01ff;;;BA)";

static INIT_ONCE sd_once = INIT_ONCE_STATIC_INIT;
static PSECURITY_DESCRIPTOR scm_sd, svc_sd;

static BOOL CALLBACK init_default_sds(INIT_ONCE *once, void *param, void **ctx)
{
    ConvertStringSecurityDescriptorToSecurityDescriptorW(scm_sddl, SDDL_REVISION_1, &scm_sd, NULL);
    ConvertStringSecurityDescriptorToSecurityDescriptorW(svc_sddl, SDDL_REVISION_1, &svc_sd, NULL);
    return TRUE;
}

/* Access checks are on while elevation is enforced: the server's answer, the one source for every reader (B84). */
static BOOL access_checks_enforced(void)
{
    return __wine_elevation_enforced();
}

/* The end of RpcImpersonateClient. A thread that keeps the client's identity would serve the next caller with it: when neither
 * rpcrt4 nor advapi32 can end the impersonation, the process ends (wex_pipe.h). */
void revert_client(void)
{
    if (RpcRevertToSelf() != RPC_S_OK) wex_revert_to_self();
}

/* BWO-10: whether the RPC client is SYSTEM or an enabled member of Administrators (while access checks are off,
 * every client is, as for check_client_access). Anything that cannot be checked is not. */
static BOOL caller_is_administrator(void)
{
    BYTE admins[SECURITY_MAX_SID_SIZE], system[SECURITY_MAX_SID_SIZE];
    DWORD admins_size = sizeof(admins), system_size = sizeof(system);
    BOOL is_admin = FALSE, is_system = FALSE, have_token;
    HANDLE token;

    if (!access_checks_enforced()) return TRUE;
    if (!CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, admins, &admins_size) ||
        !CreateWellKnownSid(WinLocalSystemSid, NULL, system, &system_size))
        return FALSE;
    if (RpcImpersonateClient(NULL) != RPC_S_OK) return FALSE;
    have_token = OpenThreadToken(GetCurrentThread(), TOKEN_QUERY | TOKEN_DUPLICATE, TRUE, &token);
    revert_client();
    if (!have_token) return FALSE;
    if (!CheckTokenMembership(token, admins, &is_admin)) is_admin = FALSE;
    if (!CheckTokenMembership(token, system, &is_system)) is_system = FALSE;
    CloseHandle(token);
    return is_admin || is_system;
}

/* While enforced, check the access the client asks for against a default descriptor, using the client's token.
 * On success *access holds the granted rights. Anything that cannot be checked is denied. */
static DWORD check_client_access(struct service_entry *entry, BOOL service, const GENERIC_MAPPING *mapping, DWORD *access)
{
    PRIVILEGE_SET privs;
    DWORD privs_size = sizeof(privs), granted;
    BOOL ok = FALSE, have_token;
    HANDLE token;

    if (!access_checks_enforced()) return ERROR_SUCCESS;

    InitOnceExecuteOnce(&sd_once, init_default_sds, NULL, NULL);
    if (!scm_sd || !svc_sd) return ERROR_ACCESS_DENIED;

    if (RpcImpersonateClient(NULL) != RPC_S_OK) return ERROR_ACCESS_DENIED;
    have_token = OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &token);
    revert_client();
    if (!have_token) return ERROR_ACCESS_DENIED;

    /* AccessCheck takes specific rights only: GENERIC_READ, GENERIC_ALL and the others are mapped first, as the
     * service manager on Windows does (a GENERIC_ALL open of the manager is SC_MANAGER_ALL_ACCESS) */
    MapGenericMask(access, (GENERIC_MAPPING *)mapping);
    if (entry) service_lock(entry);
    if (AccessCheck(service ? (entry && entry->security ? entry->security : svc_sd) : scm_sd, token, *access,
                    (GENERIC_MAPPING *)mapping, &privs, &privs_size, &granted, &ok) && ok)
        *access = granted;
    else
        ok = FALSE;
    if (entry) service_unlock(entry);
    CloseHandle(token);
    return ok ? ERROR_SUCCESS : ERROR_ACCESS_DENIED;
}

/* A service process may open its own service to report status and read it back, whatever the descriptor says.
 * The client is identified by the process id the SCM recorded when it started the process.
 * shortcut: RpcSs is openable for start and status by anyone, upgrade when the system role starts it at boot. */
static BOOL own_process_access(const struct service_entry *entry, DWORD *access)
{
    static const DWORD allowed = SERVICE_SET_STATUS | SERVICE_QUERY_STATUS | SERVICE_QUERY_CONFIG |
                                 SERVICE_INTERROGATE | READ_CONTROL;
    ULONG pid;
    BOOL ok;

    RtlMapGenericMask(access, &g_svc_generic);
    /* Wine starts RpcSs when the first COM client needs it, where Windows has it running from boot. */
    if (!wcscmp(entry->name, L"RpcSs") && !(*access & ~(SERVICE_START | SERVICE_QUERY_STATUS | READ_CONTROL)))
        return TRUE;
    if (*access & ~allowed) return FALSE;
    if (I_RpcBindingInqLocalClientPID(NULL, &pid) != RPC_S_OK) return FALSE;
    ok = entry->process && entry->process->process_id == pid;
    return ok;
}

typedef enum
{
    SC_HTYPE_DONT_CARE = 0,
    SC_HTYPE_MANAGER,
    SC_HTYPE_SERVICE,
    SC_HTYPE_LOCK,
    SC_HTYPE_NOTIFY,
    SC_HTYPE_REMOTE     /* WineExplorer T5.4: a service of session 0's service manager */
} SC_HANDLE_TYPE;

struct sc_handle
{
    SC_HANDLE_TYPE type;
    DWORD access;
};

struct sc_manager_handle       /* service control manager handle */
{
    struct sc_handle hdr;
    struct scmdatabase *db;
    DWORD requested;           /* T5.4: the access asked for, asked again of session 0 */
    SC_RPC_HANDLE remote;      /* T5.4: session 0's manager handle, opened at the first call that needs it */
    DWORD remote_error;
};

/* WineExplorer system tier T5.4: in a session whose server reaches session 0 (forward_mode), the services that
 * are not the session's own (is_session_service) are session 0's: their calls go there (forward.c) on handles of
 * this type */
struct sc_remote_handle
{
    struct sc_handle hdr;
    SC_RPC_HANDLE remote;
    struct sc_notify_handle *notify;  /* a status notification waiting (remote_notify_thread), under remote_notify_cs */
    BOOL notified;                    /* a notification was given for notified_state */
    DWORD notified_state;
};

/* the notifications of session 0's services: the wrapped handles' notify links, and their remote handles while a
 * watcher queries them, so that a handle is never closed under a query */
static CRITICAL_SECTION remote_notify_cs;
static CRITICAL_SECTION_DEBUG remote_notify_cs_debug =
{
    0, 0, &remote_notify_cs,
    { &remote_notify_cs_debug.ProcessLocksList, &remote_notify_cs_debug.ProcessLocksList },
      0, 0, { (DWORD_PTR)(__FILE__ ": remote_notify_cs") }
};
static CRITICAL_SECTION remote_notify_cs = { &remote_notify_cs_debug, -1, 0, 0, 0, 0 };

BOOL forward_mode;

static SC_RPC_HANDLE remote_of(SC_RPC_HANDLE handle)
{
    struct sc_handle *hdr = handle;
    return hdr && hdr->type == SC_HTYPE_REMOTE ? ((struct sc_remote_handle *)hdr)->remote : NULL;
}

/* session 0's manager handle for a manager handle of this session. It is opened with the manager handle, as its
 * opener (svcctl_OpenSCManagerW), so whoever uses the handle has the opener's access, as on Windows */
static DWORD manager_remote(struct sc_manager_handle *manager, SC_RPC_HANDLE *remote)
{
    SC_RPC_HANDLE fresh;
    DWORD err;

    /* F1: session 0's service manager was not reachable when the handle was opened (it does not wait then): a call
     * that needs it connects now, waiting for it as forward_open_manager does, as this call's caller. That is the
     * opener's process in practice (an RPC context handle belongs to the client's connection); at worst another
     * thread of it that impersonates differently, whose own token session 0 then checks. */
    if (!manager->remote && forward_mode && manager->remote_error == RPC_S_SERVER_UNAVAILABLE)
    {
        if ((err = forward_open_manager(manager->requested, &fresh, TRUE))) return err;
        if (InterlockedCompareExchangePointer((void **)&manager->remote, fresh, NULL)) forward_close(&fresh);
    }
    *remote = manager->remote;
    return manager->remote ? ERROR_SUCCESS : manager->remote_error;
}

static DWORD wrap_remote(SC_RPC_HANDLE remote, SC_RPC_HANDLE *handle)
{
    struct sc_remote_handle *wrapped;

    if (!(wrapped = malloc(sizeof(*wrapped))))
    {
        forward_close(&remote);
        return ERROR_NOT_ENOUGH_SERVER_MEMORY;
    }
    wrapped->hdr.type = SC_HTYPE_REMOTE;
    wrapped->hdr.access = 0;  /* session 0 checks the access */
    wrapped->remote = remote;
    wrapped->notify = NULL;
    wrapped->notified = FALSE;
    wrapped->notified_state = 0;
    *handle = &wrapped->hdr;
    return ERROR_SUCCESS;
}

struct sc_service_handle;
static DWORD session0_service_open(struct sc_service_handle *service, SC_RPC_HANDLE *remote);

struct sc_notify_handle
{
    struct sc_handle hdr;
    HANDLE event;
    DWORD notify_mask;
    LONG ref;
    SC_RPC_NOTIFY_PARAMS_LIST *params_list;
    struct sc_remote_handle *watched;  /* T5.4: the session 0 service watched, under remote_notify_cs */
};

struct sc_service_handle       /* service handle */
{
    struct sc_handle hdr;
    struct list entry;
    BOOL status_notified;
    struct service_entry *service_entry;
    struct sc_notify_handle *notify;
};

struct sc_lock_handle
{
    struct sc_handle hdr;
};

/* F1: a session's own service (a driver, a built-in session service) is configured in session 0, as the caller:
 * the same service there, opened with the access this session's handle holds; session 0 checks the caller against
 * its own descriptor and writes the key itself */
static DWORD session0_service_open(struct sc_service_handle *service, SC_RPC_HANDLE *remote)
{
    SC_RPC_HANDLE manager;
    DWORD err;

    *remote = NULL;
    if ((err = forward_open_manager(SC_MANAGER_CONNECT, &manager, TRUE))) return err;
    err = forward_OpenServiceW(manager, service->service_entry->name, service->hdr.access, remote);
    forward_close(&manager);
    return err;
}

static void sc_notify_retain(struct sc_notify_handle *notify)
{
    InterlockedIncrement(&notify->ref);
}

static void sc_notify_release(struct sc_notify_handle *notify)
{
    ULONG r = InterlockedDecrement(&notify->ref);
    if (r == 0)
    {
        CloseHandle(notify->event);
        if (notify->params_list)
            free(notify->params_list->NotifyParamsArray[0].params);
        free(notify->params_list);
        free(notify);
    }
}

struct sc_lock
{
    struct scmdatabase *db;
};

static PTP_CLEANUP_GROUP cleanup_group;
HANDLE exit_event;

static void CALLBACK group_cancel_callback(void *object, void *userdata)
{
    struct process_entry *process = object;
    release_process(process);
}

static void CALLBACK terminate_callback(TP_CALLBACK_INSTANCE *instance, void *context,
                                        TP_WAIT *wait, TP_WAIT_RESULT result)
{
    struct process_entry *process = context;
    if (result == WAIT_TIMEOUT) process_terminate(process);
    release_process(process);
    CloseThreadpoolWait(wait);
}

static void terminate_after_timeout(struct process_entry *process, DWORD timeout)
{
    TP_CALLBACK_ENVIRON environment;
    LARGE_INTEGER timestamp;
    TP_WAIT *wait;
    FILETIME ft;

    memset(&environment, 0, sizeof(environment));
    environment.Version = 1;
    environment.CleanupGroup = cleanup_group;
    environment.CleanupGroupCancelCallback = group_cancel_callback;

    timestamp.QuadPart = (ULONGLONG)timeout * -10000;
    ft.dwLowDateTime   = timestamp.u.LowPart;
    ft.dwHighDateTime  = timestamp.u.HighPart;

    if ((wait = CreateThreadpoolWait(terminate_callback, grab_process(process), &environment)))
        SetThreadpoolWait(wait, process->process, &ft);
    else
        release_process(process);
}

static void CALLBACK shutdown_callback(TP_CALLBACK_INSTANCE *instance, void *context)
{
    struct process_entry *process = context;
    DWORD result;

    result = WaitForSingleObject(process->control_mutex, 30000);
    if (result == WAIT_OBJECT_0)
    {
        process_send_control(process, FALSE, L"", SERVICE_CONTROL_STOP, NULL, 0, &result);
        ReleaseMutex(process->control_mutex);
    }

    release_process(process);
}

static void shutdown_shared_process(struct process_entry *process)
{
    TP_CALLBACK_ENVIRON environment;
    struct service_entry *service;
    struct scmdatabase *db = process->db;

    scmdatabase_lock(db);
    LIST_FOR_EACH_ENTRY(service, &db->services, struct service_entry, entry)
    {
        if (service->process != process) continue;
        service->status.dwCurrentState = SERVICE_STOP_PENDING;
    }
    scmdatabase_unlock(db);

    memset(&environment, 0, sizeof(environment));
    environment.Version = 1;
    environment.CleanupGroup = cleanup_group;
    environment.CleanupGroupCancelCallback = group_cancel_callback;

    if (!TrySubmitThreadpoolCallback(shutdown_callback, grab_process(process), &environment))
        release_process(process);
}

static void free_service_strings(struct service_entry *old, struct service_entry *new)
{
    QUERY_SERVICE_CONFIGW *old_cfg = &old->config;
    QUERY_SERVICE_CONFIGW *new_cfg = &new->config;

    if (old_cfg->lpBinaryPathName != new_cfg->lpBinaryPathName)
        free(old_cfg->lpBinaryPathName);

    if (old_cfg->lpLoadOrderGroup != new_cfg->lpLoadOrderGroup)
        free(old_cfg->lpLoadOrderGroup);

    if (old_cfg->lpServiceStartName != new_cfg->lpServiceStartName)
        free(old_cfg->lpServiceStartName);

    if (old_cfg->lpDisplayName != new_cfg->lpDisplayName)
        free(old_cfg->lpDisplayName);

    if (old->dependOnServices != new->dependOnServices)
        free(old->dependOnServices);

    if (old->dependOnGroups != new->dependOnGroups)
        free(old->dependOnGroups);
}

/* Check if the given handle is of the required type and allows the requested access. */
static DWORD validate_context_handle(SC_RPC_HANDLE handle, DWORD type, DWORD needed_access, struct sc_handle **out_hdr)
{
    struct sc_handle *hdr = handle;

    if (type != SC_HTYPE_DONT_CARE && hdr->type != type)
    {
        WINE_ERR("Handle is of an invalid type (%d, %ld)\n", hdr->type, type);
        return ERROR_INVALID_HANDLE;
    }

    if ((needed_access & hdr->access) != needed_access)
    {
        WINE_ERR("Access denied - handle created with access %lx, needed %lx\n", hdr->access, needed_access);
        return ERROR_ACCESS_DENIED;
    }

    *out_hdr = hdr;
    return ERROR_SUCCESS;
}

static DWORD validate_scm_handle(SC_RPC_HANDLE handle, DWORD needed_access, struct sc_manager_handle **manager)
{
    struct sc_handle *hdr;
    DWORD err = validate_context_handle(handle, SC_HTYPE_MANAGER, needed_access, &hdr);
    if (err == ERROR_SUCCESS)
        *manager = (struct sc_manager_handle *)hdr;
    return err;
}

static DWORD validate_service_handle(SC_RPC_HANDLE handle, DWORD needed_access, struct sc_service_handle **service)
{
    struct sc_handle *hdr;
    DWORD err = validate_context_handle(handle, SC_HTYPE_SERVICE, needed_access, &hdr);
    if (err == ERROR_SUCCESS)
        *service = (struct sc_service_handle *)hdr;
    return err;
}

static DWORD validate_notify_handle(SC_RPC_HANDLE handle, DWORD needed_access, struct sc_notify_handle **notify)
{
    struct sc_handle *hdr;
    DWORD err = validate_context_handle(handle, SC_HTYPE_NOTIFY, needed_access, &hdr);
    if (err == ERROR_SUCCESS)
        *notify = (struct sc_notify_handle *)hdr;
    return err;
}

static DWORD validate_lock_handle(SC_RPC_HANDLE handle, struct sc_lock_handle **lock)
{
    struct sc_handle *hdr = handle;

    if (hdr->type != SC_HTYPE_LOCK)
        return ERROR_INVALID_SERVICE_LOCK;

    *lock = (struct sc_lock_handle *)hdr;
    return ERROR_SUCCESS;
}

DWORD __cdecl svcctl_OpenSCManagerW(
    MACHINE_HANDLEW MachineName, /* Note: this parameter is ignored */
    LPCWSTR DatabaseName,
    DWORD dwAccessMask,
    SC_RPC_HANDLE *handle)
{
    struct sc_manager_handle *manager;
    DWORD err, requested;

    WINE_TRACE("(%s, %s, %lx)\n", wine_dbgstr_w(MachineName), wine_dbgstr_w(DatabaseName), dwAccessMask);

    if (DatabaseName != NULL && DatabaseName[0])
    {
        if (lstrcmpW(DatabaseName, SERVICES_FAILED_DATABASEW) == 0)
            return ERROR_DATABASE_DOES_NOT_EXIST;
        if (lstrcmpW(DatabaseName, SERVICES_ACTIVE_DATABASEW) != 0)
            return ERROR_INVALID_NAME;
    }

    requested = dwAccessMask;
    if (dwAccessMask && (err = check_client_access(NULL, FALSE, &g_scm_generic, &dwAccessMask)))
        return err;

    if (!(manager = malloc(sizeof(*manager))))
        return ERROR_NOT_ENOUGH_SERVER_MEMORY;

    manager->hdr.type = SC_HTYPE_MANAGER;
    manager->requested = requested;
    manager->remote = NULL;
    /* T5.4: session 0's part of the handle, as this caller; this session's own services work without it */
    manager->remote_error = forward_mode ? forward_open_manager(requested, &manager->remote, FALSE)
                                         : ERROR_SERVICE_DOES_NOT_EXIST;

    if (dwAccessMask & MAXIMUM_ALLOWED)
        dwAccessMask |= SC_MANAGER_ALL_ACCESS;
    manager->hdr.access = dwAccessMask;
    RtlMapGenericMask(&manager->hdr.access, &g_scm_generic);
    manager->db = active_database;
    *handle = &manager->hdr;

    return ERROR_SUCCESS;
}

static void SC_RPC_HANDLE_destroy(SC_RPC_HANDLE handle)
{
    struct sc_handle *hdr = handle;
    switch (hdr->type)
    {
        case SC_HTYPE_MANAGER:
        {
            struct sc_manager_handle *manager = (struct sc_manager_handle *)hdr;
            forward_close(&manager->remote);
            free(manager);
            break;
        }
        case SC_HTYPE_REMOTE:
        {
            struct sc_remote_handle *remote = (struct sc_remote_handle *)hdr;
            struct sc_notify_handle *notify;

            /* a waiting notification ends without a result, as for a service of this session */
            EnterCriticalSection(&remote_notify_cs);
            if ((notify = remote->notify))
            {
                notify->watched = NULL;
                remote->notify = NULL;
                SetEvent(notify->event);
            }
            LeaveCriticalSection(&remote_notify_cs);
            if (notify) sc_notify_release(notify);
            forward_close(&remote->remote);
            free(remote);
            break;
        }
        case SC_HTYPE_SERVICE:
        {
            struct sc_service_handle *service = (struct sc_service_handle *)hdr;
            service_lock(service->service_entry);
            list_remove(&service->entry);
            if (service->notify)
            {
                SetEvent(service->notify->event);
                sc_notify_release(service->notify);
            }
            service_unlock(service->service_entry);
            release_service(service->service_entry);
            free(service);
            break;
        }
        case SC_HTYPE_LOCK:
        {
            struct sc_lock_handle *lock = (struct sc_lock_handle *)hdr;
            free(lock);
            break;
        }
        default:
            WINE_ERR("invalid handle type %d\n", hdr->type);
            RpcRaiseException(ERROR_INVALID_HANDLE);
    }
}

DWORD __cdecl svcctl_GetServiceDisplayNameW(
    SC_RPC_HANDLE hSCManager,
    LPCWSTR lpServiceName,
    WCHAR *lpBuffer,
    DWORD *cchBufSize)
{
    struct sc_manager_handle *manager;
    struct service_entry *entry;
    DWORD err;

    WINE_TRACE("(%s, %ld)\n", wine_dbgstr_w(lpServiceName), *cchBufSize);

    if ((err = validate_scm_handle(hSCManager, 0, &manager)) != ERROR_SUCCESS)
        return err;

    scmdatabase_lock(manager->db);

    entry = scmdatabase_find_service(manager->db, lpServiceName);
    if (service_is_session0s(entry))
    {
        SC_RPC_HANDLE remote;

        scmdatabase_unlock(manager->db);
        if ((err = manager_remote(manager, &remote))) return err;
        return forward_GetServiceDisplayNameW(remote, lpServiceName, lpBuffer, cchBufSize);
    }
    if (entry != NULL)
    {
        LPCWSTR name;
        int len;
        name = get_display_name(entry);
        len = lstrlenW(name);
        if (len <= *cchBufSize)
        {
            err = ERROR_SUCCESS;
            memcpy(lpBuffer, name, (len + 1)*sizeof(*name));
        }
        else
            err = ERROR_INSUFFICIENT_BUFFER;
        *cchBufSize = len;
    }
    else
        err = ERROR_SERVICE_DOES_NOT_EXIST;

    scmdatabase_unlock(manager->db);

    if (err != ERROR_SUCCESS)
        lpBuffer[0] = 0;

    return err;
}

DWORD __cdecl svcctl_GetServiceKeyNameW(
    SC_RPC_HANDLE hSCManager,
    LPCWSTR lpServiceDisplayName,
    WCHAR *lpBuffer,
    DWORD *cchBufSize)
{
    struct service_entry *entry;
    struct sc_manager_handle *manager;
    DWORD err;

    WINE_TRACE("(%s, %ld)\n", wine_dbgstr_w(lpServiceDisplayName), *cchBufSize);

    if ((err = validate_scm_handle(hSCManager, 0, &manager)) != ERROR_SUCCESS)
        return err;

    scmdatabase_lock(manager->db);

    entry = scmdatabase_find_service_by_displayname(manager->db, lpServiceDisplayName);
    if (service_is_session0s(entry))
    {
        SC_RPC_HANDLE remote;

        scmdatabase_unlock(manager->db);
        if ((err = manager_remote(manager, &remote))) return err;
        return forward_GetServiceKeyNameW(remote, lpServiceDisplayName, lpBuffer, cchBufSize);
    }
    if (entry != NULL)
    {
        int len;
        len = lstrlenW(entry->name);
        if (len <= *cchBufSize)
        {
            err = ERROR_SUCCESS;
            memcpy(lpBuffer, entry->name, (len + 1)*sizeof(*entry->name));
        }
        else
            err = ERROR_INSUFFICIENT_BUFFER;
        *cchBufSize = len;
    }
    else
        err = ERROR_SERVICE_DOES_NOT_EXIST;

    scmdatabase_unlock(manager->db);

    if (err != ERROR_SUCCESS)
        lpBuffer[0] = 0;

    return err;
}

static DWORD create_handle_for_service(struct service_entry *entry, DWORD dwDesiredAccess, SC_RPC_HANDLE *phService)
{
    struct sc_service_handle *service;

    if (!(service = malloc(sizeof(*service))))
    {
        release_service(entry);
        return ERROR_NOT_ENOUGH_SERVER_MEMORY;
    }

    if (dwDesiredAccess & MAXIMUM_ALLOWED)
        dwDesiredAccess |= SERVICE_ALL_ACCESS;

    service->hdr.type = SC_HTYPE_SERVICE;
    service->hdr.access = dwDesiredAccess;
    service->notify = NULL;
    service->status_notified = FALSE;
    RtlMapGenericMask(&service->hdr.access, &g_svc_generic);

    service_lock(entry);
    service->service_entry = entry;
    list_add_tail(&entry->handles, &service->entry);
    service_unlock(entry);

    *phService = &service->hdr;
    return ERROR_SUCCESS;
}

DWORD __cdecl svcctl_OpenServiceW(
    SC_RPC_HANDLE hSCManager,
    LPCWSTR lpServiceName,
    DWORD dwDesiredAccess,
    SC_RPC_HANDLE *phService)
{
    struct sc_manager_handle *manager;
    struct service_entry *entry;
    DWORD err;

    WINE_TRACE("(%s, 0x%lx)\n", wine_dbgstr_w(lpServiceName), dwDesiredAccess);

    if ((err = validate_scm_handle(hSCManager, 0, &manager)) != ERROR_SUCCESS)
        return err;
    if (!validate_service_name(lpServiceName))
        return ERROR_INVALID_NAME;

    scmdatabase_lock(manager->db);
    entry = grab_service(scmdatabase_find_service(manager->db, lpServiceName));
    scmdatabase_unlock(manager->db);

    /* T5.4: a service that is not the session's own, or one this session does not know (made since it started),
     * is session 0's */
    if (service_is_session0s(entry))
    {
        SC_RPC_HANDLE remote_manager, remote_service = NULL;

        if (entry) release_service(entry);
        if ((err = manager_remote(manager, &remote_manager))) return err;
        if ((err = forward_OpenServiceW(remote_manager, lpServiceName, dwDesiredAccess, &remote_service))) return err;
        return wrap_remote(remote_service, phService);
    }
    if (entry == NULL)
        return ERROR_SERVICE_DOES_NOT_EXIST;

    /* F1: this session's instance is checked against session 0's descriptor, as it is now */
    if (forward_mode) service_reload_config(entry);
    else service_reload_security(entry);

    if (dwDesiredAccess && (err = check_client_access(entry, TRUE, &g_svc_generic, &dwDesiredAccess)))
    {
        service_lock(entry);
        if (own_process_access(entry, &dwDesiredAccess)) err = ERROR_SUCCESS;
        service_unlock(entry);
        if (err)
        {
            release_service(entry);
            return err;
        }
    }

    return create_handle_for_service(entry, dwDesiredAccess, phService);
}

static DWORD parse_dependencies(const WCHAR *dependencies, struct service_entry *entry)
{
    WCHAR *services = NULL, *groups, *s;
    DWORD len, len_services = 0, len_groups = 0;
    const WCHAR *ptr = dependencies;

    if (!dependencies || !dependencies[0])
    {
        entry->dependOnServices = NULL;
        entry->dependOnGroups = NULL;
        return ERROR_SUCCESS;
    }

    while (*ptr)
    {
        len = lstrlenW(ptr) + 1;
        if (ptr[0] == '+' && ptr[1])
            len_groups += len - 1;
        else
            len_services += len;
        ptr += len;
    }
    if (!len_services) entry->dependOnServices = NULL;
    else
    {
        services = malloc((len_services + 1) * sizeof(WCHAR));
        if (!services)
            return ERROR_OUTOFMEMORY;

        s = services;
        ptr = dependencies;
        while (*ptr)
        {
            len = lstrlenW(ptr) + 1;
            if (*ptr != '+')
            {
                lstrcpyW(s, ptr);
                s += len;
            }
            ptr += len;
        }
        *s = 0;
        entry->dependOnServices = services;
    }
    if (!len_groups) entry->dependOnGroups = NULL;
    else
    {
        groups = malloc((len_groups + 1) * sizeof(WCHAR));
        if (!groups)
        {
            free(services);
            return ERROR_OUTOFMEMORY;
        }
        s = groups;
        ptr = dependencies;
        while (*ptr)
        {
            len = lstrlenW(ptr) + 1;
            if (ptr[0] == '+' && ptr[1])
            {
                lstrcpyW(s, ptr + 1);
                s += len - 1;
            }
            ptr += len;
        }
        *s = 0;
        entry->dependOnGroups = groups;
    }

    return ERROR_SUCCESS;
}

static DWORD create_serviceW(
    SC_RPC_HANDLE hSCManager,
    LPCWSTR lpServiceName,
    LPCWSTR lpDisplayName,
    DWORD dwDesiredAccess,
    DWORD dwServiceType,
    DWORD dwStartType,
    DWORD dwErrorControl,
    LPCWSTR lpBinaryPathName,
    LPCWSTR lpLoadOrderGroup,
    DWORD *lpdwTagId,
    const BYTE *lpDependencies,
    DWORD dwDependenciesSize,
    LPCWSTR lpServiceStartName,
    const BYTE *lpPassword,
    DWORD dwPasswordSize,
    SC_RPC_HANDLE *phService,
    BOOL is_wow64)
{
    struct service_entry *entry, *found;
    struct sc_manager_handle *manager;
    DWORD err;

    WINE_TRACE("(%s, %s, 0x%lx, %s)\n", wine_dbgstr_w(lpServiceName), wine_dbgstr_w(lpDisplayName), dwDesiredAccess, wine_dbgstr_w(lpBinaryPathName));

    if ((err = validate_scm_handle(hSCManager, SC_MANAGER_CREATE_SERVICE, &manager)) != ERROR_SUCCESS)
        return err;

    /* T5.4: a new service that is not a session's own is made in session 0, which checks the caller again */
    if (forward_mode && lpServiceName && !is_session_service(lpServiceName, dwServiceType, SESSION_SERVICE_DEFAULT))
    {
        SC_RPC_HANDLE remote_manager, remote_service = NULL;

        if ((err = manager_remote(manager, &remote_manager))) return err;
        if ((err = forward_CreateServiceW(remote_manager, lpServiceName, lpDisplayName, dwDesiredAccess,
                                          dwServiceType, dwStartType, dwErrorControl, lpBinaryPathName,
                                          lpLoadOrderGroup, lpdwTagId, lpDependencies, dwDependenciesSize,
                                          lpServiceStartName, lpPassword, dwPasswordSize, is_wow64,
                                          &remote_service)))
            return err;
        return wrap_remote(remote_service, phService);
    }

    /* F1: a session's own service (a driver, a built-in session service) is made by session 0 too, as the caller,
     * which writes its key; this session then loads it from there to run its instance, and the caller gets a handle
     * of this session's instance with the access it asked for (as the maker, like any CreateService) */
    if (forward_mode)
    {
        SC_RPC_HANDLE remote_manager, remote_service = NULL;

        if (!lpServiceName) return ERROR_INVALID_NAME;
        if ((err = manager_remote(manager, &remote_manager))) return err;
        if ((err = forward_CreateServiceW(remote_manager, lpServiceName, lpDisplayName, dwDesiredAccess,
                                          dwServiceType, dwStartType, dwErrorControl, lpBinaryPathName,
                                          lpLoadOrderGroup, lpdwTagId, lpDependencies, dwDependenciesSize,
                                          lpServiceStartName, lpPassword, dwPasswordSize, is_wow64,
                                          &remote_service)))
            return err;
        forward_close(&remote_service);
        scmdatabase_lock(manager->db);
        err = scmdatabase_load_service(manager->db, lpServiceName, &entry);
        scmdatabase_unlock(manager->db);
        if (err) return err;
        return create_handle_for_service(entry, dwDesiredAccess, phService);
    }

    if (dwDesiredAccess && (err = check_client_access(NULL, TRUE, &g_svc_generic, &dwDesiredAccess)))
        return err;

    if (!validate_service_name(lpServiceName))
        return ERROR_INVALID_NAME;
    if (!check_multisz((LPCWSTR)lpDependencies, dwDependenciesSize) || !lpServiceName[0] || !lpBinaryPathName[0])
        return ERROR_INVALID_PARAMETER;

    if (lpPassword)
        WINE_FIXME("Don't know how to add a password\n");   /* I always get ERROR_GEN_FAILURE */

    err = service_create(lpServiceName, &entry);
    if (err != ERROR_SUCCESS)
        return err;

    err = parse_dependencies((LPCWSTR)lpDependencies, entry);
    if (err != ERROR_SUCCESS) {
        free_service_entry(entry);
        return err;
    }

    if (lpDisplayName && !*lpDisplayName) lpDisplayName = NULL;

    entry->is_wow64 = is_wow64;
    entry->config.dwServiceType = entry->status.dwServiceType = dwServiceType;
    entry->config.dwStartType = dwStartType;
    entry->config.dwErrorControl = dwErrorControl;
    entry->config.lpBinaryPathName = wcsdup(lpBinaryPathName);
    entry->config.lpLoadOrderGroup = wcsdup(lpLoadOrderGroup);
    entry->config.lpServiceStartName = wcsdup(lpServiceStartName);
    entry->config.lpDisplayName = wcsdup(lpDisplayName);

    if (lpdwTagId)      /* TODO: In most situations a non-NULL TagId will generate an ERROR_INVALID_PARAMETER. */
        entry->config.dwTagId = *lpdwTagId;
    else
        entry->config.dwTagId = 0;

    /* other fields NULL*/

    if (!validate_service_config(entry))
    {
        WINE_ERR("Invalid data while trying to create service\n");
        free_service_entry(entry);
        return ERROR_INVALID_PARAMETER;
    }

    scmdatabase_lock(manager->db);

    if ((found = scmdatabase_find_service(manager->db, lpServiceName)))
    {
        err = is_marked_for_delete(found) ? ERROR_SERVICE_MARKED_FOR_DELETE : ERROR_SERVICE_EXISTS;
        scmdatabase_unlock(manager->db);
        free_service_entry(entry);
        return err;
    }

    if (scmdatabase_find_service_by_displayname(manager->db, get_display_name(entry)))
    {
        scmdatabase_unlock(manager->db);
        free_service_entry(entry);
        return ERROR_DUPLICATE_SERVICE_NAME;
    }

    err = scmdatabase_add_service(manager->db, entry);
    if (err != ERROR_SUCCESS)
    {
        scmdatabase_unlock(manager->db);
        free_service_entry(entry);
        return err;
    }
    scmdatabase_unlock(manager->db);

    return create_handle_for_service(entry, dwDesiredAccess, phService);
}

DWORD __cdecl svcctl_CreateServiceW(
    SC_RPC_HANDLE hSCManager,
    LPCWSTR lpServiceName,
    LPCWSTR lpDisplayName,
    DWORD dwDesiredAccess,
    DWORD dwServiceType,
    DWORD dwStartType,
    DWORD dwErrorControl,
    LPCWSTR lpBinaryPathName,
    LPCWSTR lpLoadOrderGroup,
    DWORD *lpdwTagId,
    const BYTE *lpDependencies,
    DWORD dwDependenciesSize,
    LPCWSTR lpServiceStartName,
    const BYTE *lpPassword,
    DWORD dwPasswordSize,
    SC_RPC_HANDLE *phService)
{
    WINE_TRACE("(%s, %s, 0x%lx, %s)\n", wine_dbgstr_w(lpServiceName), wine_dbgstr_w(lpDisplayName), dwDesiredAccess, wine_dbgstr_w(lpBinaryPathName));
    return create_serviceW(hSCManager, lpServiceName, lpDisplayName, dwDesiredAccess, dwServiceType, dwStartType,
        dwErrorControl, lpBinaryPathName, lpLoadOrderGroup, lpdwTagId, lpDependencies, dwDependenciesSize, lpServiceStartName,
        lpPassword, dwPasswordSize, phService, FALSE);
}

DWORD __cdecl svcctl_DeleteService(
    SC_RPC_HANDLE hService)
{
    struct sc_service_handle *service;
    DWORD err;

    if (remote_of(hService)) return forward_DeleteService(remote_of(hService));
    if ((err = validate_service_handle(hService, DELETE, &service)) != ERROR_SUCCESS)
        return err;

    /* F1: session 0 deletes the service and its key; this session's entry goes when its handles close */
    if (forward_mode)
    {
        SC_RPC_HANDLE remote;

        if ((err = session0_service_open(service, &remote))) return err;
        err = forward_DeleteService(remote);
        forward_close(&remote);
        if (err) return err;
    }

    service_lock(service->service_entry);

    if (!is_marked_for_delete(service->service_entry))
        err = mark_for_delete(service->service_entry);
    else
        err = ERROR_SERVICE_MARKED_FOR_DELETE;

    service_unlock(service->service_entry);

    /* a restart pending after a failure would keep the deleted service in the database until its delay ends */
    if (!err) service_cancel_restart(service->service_entry);

    return err;
}

DWORD __cdecl svcctl_QueryServiceConfigW(
        SC_RPC_HANDLE hService,
        QUERY_SERVICE_CONFIGW *config,
        DWORD buf_size,
        DWORD *needed_size)
{
    struct sc_service_handle *service;
    DWORD err;

    if (remote_of(hService)) return forward_QueryServiceConfigW(remote_of(hService), config, buf_size, needed_size);
    WINE_TRACE("(%p)\n", config);

    if ((err = validate_service_handle(hService, SERVICE_QUERY_CONFIG, &service)) != 0)
        return err;

    service_lock(service->service_entry);
    config->dwServiceType = service->service_entry->config.dwServiceType;
    config->dwStartType = service->service_entry->config.dwStartType;
    config->dwErrorControl = service->service_entry->config.dwErrorControl;
    config->lpBinaryPathName = wcsdup(service->service_entry->config.lpBinaryPathName);
    config->lpLoadOrderGroup = wcsdup(service->service_entry->config.lpLoadOrderGroup);
    config->dwTagId = service->service_entry->config.dwTagId;
    config->lpDependencies = NULL; /* TODO */
    config->lpServiceStartName = wcsdup(service->service_entry->config.lpServiceStartName);
    config->lpDisplayName = wcsdup(service->service_entry->config.lpDisplayName);
    service_unlock(service->service_entry);

    return ERROR_SUCCESS;
}

DWORD __cdecl svcctl_ChangeServiceConfigW(
        SC_RPC_HANDLE hService,
        DWORD dwServiceType,
        DWORD dwStartType,
        DWORD dwErrorControl,
        LPCWSTR lpBinaryPathName,
        LPCWSTR lpLoadOrderGroup,
        DWORD *lpdwTagId,
        const BYTE *lpDependencies,
        DWORD dwDependenciesSize,
        LPCWSTR lpServiceStartName,
        const BYTE *lpPassword,
        DWORD dwPasswordSize,
        LPCWSTR lpDisplayName)
{
    struct service_entry new_entry, *entry;
    struct sc_service_handle *service;
    DWORD err;

    if (remote_of(hService))
        return forward_ChangeServiceConfigW(remote_of(hService), dwServiceType, dwStartType, dwErrorControl,
                                            lpBinaryPathName, lpLoadOrderGroup, lpdwTagId, lpDependencies,
                                            dwDependenciesSize, lpServiceStartName, lpPassword, dwPasswordSize,
                                            lpDisplayName);
    WINE_TRACE("\n");

    if ((err = validate_service_handle(hService, SERVICE_CHANGE_CONFIG, &service)) != 0)
        return err;

    /* F1: session 0 changes the configuration, as the caller; this session takes it from session 0's key */
    if (forward_mode)
    {
        SC_RPC_HANDLE remote;

        if ((err = session0_service_open(service, &remote))) return err;
        err = forward_ChangeServiceConfigW(remote, dwServiceType, dwStartType, dwErrorControl, lpBinaryPathName,
                                           lpLoadOrderGroup, lpdwTagId, lpDependencies, dwDependenciesSize,
                                           lpServiceStartName, lpPassword, dwPasswordSize, lpDisplayName);
        forward_close(&remote);
        if (!err) service_reload_config(service->service_entry);
        return err;
    }

    if (!check_multisz((LPCWSTR)lpDependencies, dwDependenciesSize))
        return ERROR_INVALID_PARAMETER;

    /* first check if the new configuration is correct */
    service_lock(service->service_entry);

    if (is_marked_for_delete(service->service_entry))
    {
        service_unlock(service->service_entry);
        return ERROR_SERVICE_MARKED_FOR_DELETE;
    }

    if (lpDisplayName != NULL &&
        (entry = scmdatabase_find_service_by_displayname(service->service_entry->db, lpDisplayName)) &&
        (entry != service->service_entry))
    {
        service_unlock(service->service_entry);
        return ERROR_DUPLICATE_SERVICE_NAME;
    }

    new_entry = *service->service_entry;

    if (dwServiceType != SERVICE_NO_CHANGE)
        new_entry.config.dwServiceType = dwServiceType;

    if (dwStartType != SERVICE_NO_CHANGE)
        new_entry.config.dwStartType = dwStartType;

    if (dwErrorControl != SERVICE_NO_CHANGE)
        new_entry.config.dwErrorControl = dwErrorControl;

    if (lpBinaryPathName != NULL)
        new_entry.config.lpBinaryPathName = (LPWSTR)lpBinaryPathName;

    if (lpLoadOrderGroup != NULL)
        new_entry.config.lpLoadOrderGroup = (LPWSTR)lpLoadOrderGroup;

    if (lpdwTagId != NULL)
        WINE_FIXME("Changing tag id not supported\n");

    if (lpServiceStartName != NULL)
        new_entry.config.lpServiceStartName = (LPWSTR)lpServiceStartName;

    if (lpPassword != NULL)
        WINE_FIXME("Setting password not supported\n");

    if (lpDisplayName != NULL)
        new_entry.config.lpDisplayName = (LPWSTR)lpDisplayName;

    err = parse_dependencies((LPCWSTR)lpDependencies, &new_entry);
    if (err != ERROR_SUCCESS)
    {
        service_unlock(service->service_entry);
        return err;
    }

    if (!validate_service_config(&new_entry))
    {
        WINE_ERR("The configuration after the change wouldn't be valid\n");
        service_unlock(service->service_entry);
        return ERROR_INVALID_PARAMETER;
    }

    /* configuration OK. The strings needs to be duplicated */
    if (lpBinaryPathName != NULL)
        new_entry.config.lpBinaryPathName = wcsdup(lpBinaryPathName);

    if (lpLoadOrderGroup != NULL)
        new_entry.config.lpLoadOrderGroup = wcsdup(lpLoadOrderGroup);

    if (lpServiceStartName != NULL)
        new_entry.config.lpServiceStartName = wcsdup(lpServiceStartName);

    if (lpDisplayName != NULL)
        new_entry.config.lpDisplayName = wcsdup(lpDisplayName);

    /* try to save to Registry, commit or rollback depending on success */
    err = save_service_config(&new_entry);
    if (ERROR_SUCCESS == err)
    {
        free_service_strings(service->service_entry, &new_entry);
        *service->service_entry = new_entry;
    }
    else free_service_strings(&new_entry, service->service_entry);
    service_unlock(service->service_entry);

    return err;
}

static void fill_status_process(SERVICE_STATUS_PROCESS *status, struct service_entry *service)
{
    struct process_entry *process = service->process;
    memcpy(status, &service->status, sizeof(service->status));
    status->dwProcessId = 0;
    if (process && !(service->status.dwServiceType & SERVICE_DRIVER))
        status->dwProcessId = process->process_id;
    status->dwServiceFlags  = 0;
}

/* the notification's result: the status, or the error that ended the watch */
static void fill_notify_status(struct sc_notify_handle *notify, const SERVICE_STATUS_PROCESS *status, DWORD error)
{
    SC_RPC_NOTIFY_PARAMS_LIST *list;
    SERVICE_NOTIFY_STATUS_CHANGE_PARAMS_2 *cparams;

    list = calloc(1, sizeof(SC_RPC_NOTIFY_PARAMS_LIST));
    if (!list)
        return;
    if (!(cparams = calloc(1, sizeof(SERVICE_NOTIFY_STATUS_CHANGE_PARAMS_2))))
    {
        free(list);
        return;
    }

    cparams->dwNotifyMask = notify->notify_mask;
    cparams->ServiceStatus = *status;
    cparams->dwNotificationStatus = error;
    cparams->dwNotificationTriggered = error ? 0 : 1 << (cparams->ServiceStatus.dwCurrentState - SERVICE_STOPPED);
    cparams->pszServiceNames = NULL;

    list->cElements = 1;

    list->NotifyParamsArray[0].dwInfoLevel = 2;
    list->NotifyParamsArray[0].params = cparams;

    InterlockedExchangePointer((void**)&notify->params_list, list);

    SetEvent(notify->event);
}

static void fill_notify(struct sc_notify_handle *notify, struct service_entry *service)
{
    SERVICE_STATUS_PROCESS status;

    fill_status_process(&status, service);
    fill_notify_status(notify, &status, ERROR_SUCCESS);
}

void notify_service_state(struct service_entry *service)
{
    struct sc_service_handle *service_handle;
    DWORD mask;

    mask = 1 << (service->status.dwCurrentState - SERVICE_STOPPED);
    LIST_FOR_EACH_ENTRY(service_handle, &service->handles, struct sc_service_handle, entry)
    {
        struct sc_notify_handle *notify = service_handle->notify;
        if (notify && (notify->notify_mask & mask))
        {
            fill_notify(notify, service);
            sc_notify_release(notify);
            service_handle->notify = NULL;
            service_handle->status_notified = TRUE;
        }
        else
            service_handle->status_notified = FALSE;
    }
}

DWORD __cdecl svcctl_SetServiceStatus(SC_RPC_HANDLE handle, SERVICE_STATUS *status)
{
    struct sc_service_handle *service;
    struct process_entry *process;
    DWORD err;

    WINE_TRACE("(%p, %p)\n", handle, status);

    if ((err = validate_service_handle(handle, SERVICE_SET_STATUS, &service)) != 0)
        return err;

    service_lock(service->service_entry);

    /* FIXME: be a bit more discriminant about what parts of the status we set
     * and check that fields are valid */
    service->service_entry->status.dwCurrentState = status->dwCurrentState;
    service->service_entry->status.dwControlsAccepted = status->dwControlsAccepted;
    service->service_entry->status.dwWin32ExitCode = status->dwWin32ExitCode;
    service->service_entry->status.dwServiceSpecificExitCode = status->dwServiceSpecificExitCode;
    service->service_entry->status.dwCheckPoint = status->dwCheckPoint;
    service->service_entry->status.dwWaitHint = status->dwWaitHint;
    SetEvent(service->service_entry->status_changed_event);

    if ((process = service->service_entry->process) &&
        status->dwCurrentState == SERVICE_STOPPED)
    {
        service->service_entry->process = NULL;
        if (!--process->use_count)
            terminate_after_timeout(process, service_kill_timeout);
        if (service->service_entry->shared_process && process->use_count <= 1)
            shutdown_shared_process(process);
        release_process(process);
    }

    notify_service_state(service->service_entry);
    service_unlock(service->service_entry);

    return ERROR_SUCCESS;
}

DWORD __cdecl svcctl_ChangeServiceConfig2W( SC_RPC_HANDLE hService, SC_RPC_CONFIG_INFOW config )
{
    struct sc_service_handle *service;
    DWORD err;

    if (remote_of(hService)) return forward_ChangeServiceConfig2W(remote_of(hService), config);
    if ((err = validate_service_handle(hService, SERVICE_CHANGE_CONFIG, &service)) != 0)
        return err;

    /* F1: session 0 changes it, as the caller; this session takes the result from session 0's key */
    if (forward_mode)
    {
        SC_RPC_HANDLE remote;

        if ((err = session0_service_open(service, &remote))) return err;
        err = forward_ChangeServiceConfig2W(remote, config);
        forward_close(&remote);
        if (!err) service_reload_config(service->service_entry);
        return err;
    }

    switch (config.dwInfoLevel)
    {
    case SERVICE_CONFIG_DESCRIPTION:
        {
            WCHAR *descr = NULL;

            if (!config.descr->lpDescription)
                break;

            if (config.descr->lpDescription[0])
            {
                if (!(descr = wcsdup( config.descr->lpDescription )))
                    return ERROR_NOT_ENOUGH_MEMORY;
            }

            WINE_TRACE( "changing service %p descr to %s\n", service, wine_dbgstr_w(descr) );
            service_lock( service->service_entry );
            free( service->service_entry->description );
            service->service_entry->description = descr;
            save_service_config( service->service_entry );
            service_unlock( service->service_entry );
        }
        break;
    case SERVICE_CONFIG_FAILURE_ACTIONS:
        {
            SERVICE_FAILURE_ACTIONSW *fa = config.actions;
            WCHAR *msg = NULL, *cmd = NULL;
            SC_ACTION *actions = NULL;
            DWORD i;

            if (!fa) return ERROR_INVALID_PARAMETER;
            /* lpsaActions NULL: the actions and the reset period stay as they are */
            if (fa->lpsaActions)
            {
                /* more would not fit in the value, and would be lost at the next start */
                if (fa->cActions > MAX_FAILURE_ACTIONS) return ERROR_INVALID_PARAMETER;
                for (i = 0; i < fa->cActions; i++)
                {
                    if (fa->lpsaActions[i].Type > SC_ACTION_RUN_COMMAND) return ERROR_INVALID_PARAMETER;
                    /* a restart action needs a handle that may start the service, as on Windows */
                    if (fa->lpsaActions[i].Type == SC_ACTION_RESTART && !(service->hdr.access & SERVICE_START))
                        return ERROR_ACCESS_DENIED;
                    if (fa->lpsaActions[i].Type == SC_ACTION_REBOOT)
                        WINE_FIXME( "SC_ACTION_REBOOT: the caller's SeShutdownPrivilege is not checked\n" );
                }
                if (fa->cActions && !(actions = malloc( fa->cActions * sizeof(*actions) )))
                    return ERROR_NOT_ENOUGH_MEMORY;
                if (fa->cActions) memcpy( actions, fa->lpsaActions, fa->cActions * sizeof(*actions) );
            }
            /* a NULL string stays as it is, an empty one is removed */
            if (fa->lpRebootMsg && fa->lpRebootMsg[0] && !(msg = wcsdup( fa->lpRebootMsg ))) goto failure_oom;
            if (fa->lpCommand && fa->lpCommand[0] && !(cmd = wcsdup( fa->lpCommand ))) goto failure_oom;

            service_lock( service->service_entry );
            if (fa->lpRebootMsg)
            {
                free( service->service_entry->reboot_msg );
                service->service_entry->reboot_msg = msg;
            }
            if (fa->lpCommand)
            {
                free( service->service_entry->failure_command );
                service->service_entry->failure_command = cmd;
            }
            if (fa->lpsaActions)
            {
                free( service->service_entry->failure_actions );
                service->service_entry->failure_actions = actions;
                service->service_entry->failure_actions_count = fa->cActions;
                service->service_entry->failure_reset_period = fa->cActions ? fa->dwResetPeriod : 0;
                service->service_entry->failure_count = 0;
            }
            err = save_service_config( service->service_entry );
            service_unlock( service->service_entry );
            break;

        failure_oom:
            free( actions );
            free( msg );
            free( cmd );
            return ERROR_NOT_ENOUGH_MEMORY;
        }
    case SERVICE_CONFIG_PRESHUTDOWN_INFO:
        WINE_TRACE( "changing service %p preshutdown timeout to %ld\n",
                service, config.preshutdown->dwPreshutdownTimeout );
        service_lock( service->service_entry );
        service->service_entry->preshutdown_timeout = config.preshutdown->dwPreshutdownTimeout;
        save_service_config( service->service_entry );
        service_unlock( service->service_entry );
        break;
    case SERVICE_CONFIG_DELAYED_AUTO_START_INFO:
        WINE_TRACE( "SERVICE_CONFIG_DELAYED_AUTO_START_INFO: fDelayedAutostart %d\n",
                    config.delayedstart->fDelayedAutostart);

        if (config.delayedstart->fDelayedAutostart && config.delayedstart->fDelayedAutostart != 1)
            return ERROR_INVALID_PARAMETER;

        service_lock( service->service_entry );
        service->service_entry->delayed_autostart = config.delayedstart->fDelayedAutostart;
        save_service_config( service->service_entry );
        service_unlock( service->service_entry );
        break;
    case SERVICE_CONFIG_SERVICE_SID_INFO:
        /* WineExplorer (B114): an own-process service of a system account whose type is not NONE gets
         * NT SERVICE\name in its token; RESTRICTED is kept but its token is not write-restricted */
        if (config.sid->dwServiceSidType != SERVICE_SID_TYPE_NONE &&
            config.sid->dwServiceSidType != SERVICE_SID_TYPE_UNRESTRICTED &&
            config.sid->dwServiceSidType != SERVICE_SID_TYPE_RESTRICTED)
            return ERROR_INVALID_PARAMETER;
        if (config.sid->dwServiceSidType == SERVICE_SID_TYPE_RESTRICTED)
            WINE_FIXME( "SERVICE_SID_TYPE_RESTRICTED: the token is not write-restricted\n" );
        service_lock( service->service_entry );
        service->service_entry->sid_type = config.sid->dwServiceSidType;
        save_service_config( service->service_entry );
        service_unlock( service->service_entry );
        break;
    case SERVICE_CONFIG_LAUNCH_PROTECTED:
        /* WineExplorer (BWO-10): the protection a service's process is started with; set by administrators only,
         * whatever the service's descriptor grants, and the service starts protected in session 0 only */
        if (config.launchprotected->dwLaunchProtected > SERVICE_LAUNCH_PROTECTED_ANTIMALWARE_LIGHT)
            return ERROR_INVALID_PARAMETER;
        if (!caller_is_administrator()) return ERROR_ACCESS_DENIED;
        service_lock( service->service_entry );
        service->service_entry->launch_protected = config.launchprotected->dwLaunchProtected;
        save_service_config( service->service_entry );
        service_unlock( service->service_entry );
        break;
    default:
        WINE_FIXME("level %lu not implemented\n", config.dwInfoLevel);
        err = ERROR_INVALID_LEVEL;
        break;
    }
    return err;
}

DWORD __cdecl svcctl_QueryServiceConfig2W( SC_RPC_HANDLE hService, DWORD level,
                                           BYTE *buffer, DWORD size, LPDWORD needed )
{
    struct sc_service_handle *service;
    DWORD err;

    if (remote_of(hService)) return forward_QueryServiceConfig2W(remote_of(hService), level, buffer, size, needed);
    memset(buffer, 0, size);

    if ((err = validate_service_handle(hService, SERVICE_QUERY_CONFIG, &service)) != 0)
        return err;

    switch (level)
    {
    case SERVICE_CONFIG_DESCRIPTION:
    {
        struct service_description *desc = (struct service_description *)buffer;
        DWORD total_size = sizeof(*desc);

        service_lock(service->service_entry);
        if (service->service_entry->description)
            total_size += lstrlenW(service->service_entry->description) * sizeof(WCHAR);

        *needed = total_size;
        if (size >= total_size)
        {
            if (service->service_entry->description)
            {
                lstrcpyW( desc->description, service->service_entry->description );
                desc->size = total_size - FIELD_OFFSET(struct service_description, description);
            }
            else
            {
                desc->description[0] = 0;
                desc->size           = 0;
            }
        }
        else err = ERROR_INSUFFICIENT_BUFFER;
        service_unlock(service->service_entry);
    }
    break;

    case SERVICE_CONFIG_FAILURE_ACTIONS:
    {
        /* the wire layout of struct service_failure_actions (svcctl.idl); sechost makes the caller's structure */
        struct service_failure_actions *fa = (struct service_failure_actions *)buffer;
        struct service_entry *entry = service->service_entry;
        DWORD msg_size, cmd_size, actions_size;
        BYTE *p;

        service_lock(entry);
        msg_size = entry->reboot_msg ? (lstrlenW(entry->reboot_msg) + 1) * sizeof(WCHAR) : 0;
        cmd_size = entry->failure_command ? (lstrlenW(entry->failure_command) + 1) * sizeof(WCHAR) : 0;
        actions_size = entry->failure_actions_count * sizeof(SC_ACTION);
        *needed = sizeof(*fa) + actions_size + msg_size + cmd_size;
        if (size >= *needed)
        {
            fa->reset_period = entry->failure_reset_period;
            fa->reboot_msg_size = msg_size;
            fa->command_size = cmd_size;
            fa->actions_count = entry->failure_actions_count;
            p = (BYTE *)(fa + 1);
            if (actions_size) memcpy(p, entry->failure_actions, actions_size);
            p += actions_size;
            if (msg_size) memcpy(p, entry->reboot_msg, msg_size);
            p += msg_size;
            if (cmd_size) memcpy(p, entry->failure_command, cmd_size);
        }
        else err = ERROR_INSUFFICIENT_BUFFER;
        service_unlock(entry);
        break;
    }

    case SERVICE_CONFIG_PRESHUTDOWN_INFO:
        service_lock(service->service_entry);

        *needed = sizeof(SERVICE_PRESHUTDOWN_INFO);
        if (size >= *needed)
            ((LPSERVICE_PRESHUTDOWN_INFO)buffer)->dwPreshutdownTimeout =
                service->service_entry->preshutdown_timeout;
        else err = ERROR_INSUFFICIENT_BUFFER;

        service_unlock(service->service_entry);
        break;

    case SERVICE_CONFIG_DELAYED_AUTO_START_INFO:
        service_lock(service->service_entry);

        *needed = sizeof(SERVICE_DELAYED_AUTO_START_INFO);
        if (size >= *needed)
            ((SERVICE_DELAYED_AUTO_START_INFO *)buffer)->fDelayedAutostart =
                service->service_entry->delayed_autostart;
        else err = ERROR_INSUFFICIENT_BUFFER;

        service_unlock(service->service_entry);
        break;

    case SERVICE_CONFIG_SERVICE_SID_INFO:
        service_lock(service->service_entry);

        *needed = sizeof(SERVICE_SID_INFO);
        if (size >= *needed)
            ((SERVICE_SID_INFO *)buffer)->dwServiceSidType = service->service_entry->sid_type;
        else err = ERROR_INSUFFICIENT_BUFFER;

        service_unlock(service->service_entry);
        break;

    case SERVICE_CONFIG_LAUNCH_PROTECTED:
        service_lock(service->service_entry);

        *needed = sizeof(SERVICE_LAUNCH_PROTECTED_INFO);
        if (size >= *needed)
            ((SERVICE_LAUNCH_PROTECTED_INFO *)buffer)->dwLaunchProtected = service->service_entry->launch_protected;
        else err = ERROR_INSUFFICIENT_BUFFER;

        service_unlock(service->service_entry);
        break;

    default:
        WINE_FIXME("level %lu not implemented\n", level);
        err = ERROR_INVALID_LEVEL;
        break;
    }
    return err;
}

DWORD __cdecl svcctl_QueryServiceStatusEx(
    SC_RPC_HANDLE hService,
    SC_STATUS_TYPE InfoLevel,
    BYTE *lpBuffer,
    DWORD cbBufSize,
    LPDWORD pcbBytesNeeded)
{
    struct sc_service_handle *service;
    DWORD err;
    LPSERVICE_STATUS_PROCESS pSvcStatusData;

    /* session 0's process ids come from its own block (R6 of docs/SESSION0_SPLIT_REVIEW.md): one names no process of
     * this session's server, so it is reported as it is (B85 zeroed it while ids were per server) */
    if (remote_of(hService))
        return forward_QueryServiceStatusEx(remote_of(hService), InfoLevel, lpBuffer, cbBufSize, pcbBytesNeeded);
    memset(lpBuffer, 0, cbBufSize);

    if ((err = validate_service_handle(hService, SERVICE_QUERY_STATUS, &service)) != 0)
        return err;

    if (InfoLevel != SC_STATUS_PROCESS_INFO)
        return ERROR_INVALID_LEVEL;

    pSvcStatusData = (LPSERVICE_STATUS_PROCESS) lpBuffer;
    if (pSvcStatusData == NULL)
        return ERROR_INVALID_PARAMETER;

    if (cbBufSize < sizeof(SERVICE_STATUS_PROCESS))
    {
        if( pcbBytesNeeded != NULL)
            *pcbBytesNeeded = sizeof(SERVICE_STATUS_PROCESS);

        return ERROR_INSUFFICIENT_BUFFER;
    }

    service_lock(service->service_entry);
    fill_status_process(pSvcStatusData, service->service_entry);
    service_unlock(service->service_entry);

    return ERROR_SUCCESS;
}

/******************************************************************************
 * service_accepts_control
 */
static BOOL service_accepts_control(const struct service_entry *service, DWORD dwControl)
{
    DWORD a = service->status.dwControlsAccepted;

    if (dwControl >= 128 && dwControl <= 255)
        return TRUE;

    switch (dwControl)
    {
    case SERVICE_CONTROL_INTERROGATE:
        return TRUE;
    case SERVICE_CONTROL_STOP:
        if (a&SERVICE_ACCEPT_STOP)
            return TRUE;
        break;
    case SERVICE_CONTROL_SHUTDOWN:
        if (a&SERVICE_ACCEPT_SHUTDOWN)
            return TRUE;
        break;
    case SERVICE_CONTROL_PAUSE:
    case SERVICE_CONTROL_CONTINUE:
        if (a&SERVICE_ACCEPT_PAUSE_CONTINUE)
            return TRUE;
        break;
    case SERVICE_CONTROL_PARAMCHANGE:
        if (a&SERVICE_ACCEPT_PARAMCHANGE)
            return TRUE;
        break;
    case SERVICE_CONTROL_NETBINDADD:
    case SERVICE_CONTROL_NETBINDREMOVE:
    case SERVICE_CONTROL_NETBINDENABLE:
    case SERVICE_CONTROL_NETBINDDISABLE:
        if (a&SERVICE_ACCEPT_NETBINDCHANGE)
            return TRUE;
    case SERVICE_CONTROL_HARDWAREPROFILECHANGE:
        if (a&SERVICE_ACCEPT_HARDWAREPROFILECHANGE)
            return TRUE;
        break;
    case SERVICE_CONTROL_POWEREVENT:
        if (a&SERVICE_ACCEPT_POWEREVENT)
            return TRUE;
        break;
    case SERVICE_CONTROL_SESSIONCHANGE:
        if (a&SERVICE_ACCEPT_SESSIONCHANGE)
            return TRUE;
        break;
    }
    return FALSE;
}

/******************************************************************************
 * process_send_command
 */
static BOOL process_send_command(struct process_entry *process, const void *data, DWORD size, DWORD *result)
{
    OVERLAPPED overlapped;
    DWORD count, ret;
    BOOL r;

    overlapped.Offset = 0;
    overlapped.OffsetHigh = 0;
    overlapped.hEvent = process->overlapped_event;
    r = WriteFile(process->control_pipe, data, size, &count, &overlapped);
    if (!r && GetLastError() == ERROR_IO_PENDING)
    {
        ret = WaitForSingleObject(process->overlapped_event, service_pipe_timeout);
        if (ret == WAIT_TIMEOUT)
        {
            WINE_ERR("sending command timed out\n");
            *result = ERROR_SERVICE_REQUEST_TIMEOUT;
            return FALSE;
        }
        r = GetOverlappedResult(process->control_pipe, &overlapped, &count, FALSE);
    }
    if (!r || count != size)
    {
        WINE_ERR("service protocol error - failed to write pipe!\n");
        *result  = (!r ? GetLastError() : ERROR_WRITE_FAULT);
        return FALSE;
    }
    r = ReadFile(process->control_pipe, result, sizeof *result, &count, &overlapped);
    if (!r && GetLastError() == ERROR_IO_PENDING)
    {
        ret = WaitForSingleObject(process->overlapped_event, service_pipe_timeout);
        if (ret == WAIT_TIMEOUT)
        {
            WINE_ERR("receiving command result timed out\n");
            *result = ERROR_SERVICE_REQUEST_TIMEOUT;
            return FALSE;
        }
        r = GetOverlappedResult(process->control_pipe, &overlapped, &count, FALSE);
    }
    if (!r || count != sizeof *result)
    {
        WINE_ERR("service protocol error - failed to read pipe "
            "r = %d  count = %ld!\n", r, count);
        *result = (!r ? GetLastError() : ERROR_READ_FAULT);
        return FALSE;
    }

    return TRUE;
}

/******************************************************************************
 * process_send_control
 */
BOOL process_send_control(struct process_entry *process, BOOL shared_process, const WCHAR *name,
                          DWORD control, const BYTE *data, DWORD data_size, DWORD *result)
{
    service_start_info *ssi;
    DWORD len;
    BOOL r;

    if (shared_process)
    {
        control |= SERVICE_CONTROL_FORWARD_FLAG;
        data = (BYTE *)name;
        data_size = (lstrlenW(name) + 1) * sizeof(WCHAR);
        name = L"";
    }

    /* calculate how much space we need to send the startup info */
    len = (lstrlenW(name) + 1) * sizeof(WCHAR) + data_size;

    ssi = malloc(FIELD_OFFSET(service_start_info, data[len]));
    ssi->magic = SERVICE_PROTOCOL_MAGIC;
    ssi->control = control;
    ssi->total_size = FIELD_OFFSET(service_start_info, data[len]);
    ssi->name_size = lstrlenW(name) + 1;
    lstrcpyW((WCHAR *)ssi->data, name);
    if (data_size) memcpy(&ssi->data[ssi->name_size * sizeof(WCHAR)], data, data_size);

    r = process_send_command(process, ssi, ssi->total_size, result);
    free(ssi);
    return r;
}

/* whether the caller is a service's process of this service manager */
static BOOL called_by_service(struct scmdatabase *db)
{
    struct process_entry *process;
    BOOL ret = FALSE;
    ULONG pid;

    if (I_RpcBindingInqLocalClientPID(NULL, &pid) != RPC_S_OK) return FALSE;
    scmdatabase_lock(db);
    LIST_FOR_EACH_ENTRY(process, &db->processes, struct process_entry, entry)
        if ((ret = process->process_id == pid)) break;
    scmdatabase_unlock(db);
    return ret;
}

/* what StartService refuses, asked before the wait for the services that are being started and after it */
static DWORD check_service_start(struct service_entry *service)
{
    BOOL disabled, deleted;

    service_lock(service);
    disabled = service->config.dwStartType == SERVICE_DISABLED;
    deleted = is_marked_for_delete(service);
    service_unlock(service);

    if (disabled) return ERROR_SERVICE_DISABLED;
    /* as on Windows; services.exe's own winedevice hosts are marked for delete from the start and not started here */
    if (deleted) return ERROR_SERVICE_MARKED_FOR_DELETE;
    /* WineExplorer Safe Mode (services.c, safeboot_allows) */
    if (!safeboot_allows(service))
    {
        WINE_TRACE("%s is not a Safe Mode service\n", wine_dbgstr_w(service->name));
        return ERROR_NOT_SAFEBOOT_SERVICE;
    }
    /* A service that runs is answered at once, as on Windows, also while others are being started */
    if (service_is_running(service)) return ERROR_SERVICE_ALREADY_RUNNING;
    return ERROR_SUCCESS;
}

DWORD __cdecl svcctl_StartServiceW(
    SC_RPC_HANDLE hService,
    DWORD dwNumServiceArgs,
    LPCWSTR *lpServiceArgVectors)
{
    struct sc_service_handle *service;
    DWORD err;

    if (remote_of(hService)) return forward_StartServiceW(remote_of(hService), dwNumServiceArgs, lpServiceArgVectors);
    WINE_TRACE("(%p, %ld, %p)\n", hService, dwNumServiceArgs, lpServiceArgVectors);

    if ((err = validate_service_handle(hService, SERVICE_START, &service)) != 0)
        return err;

    if ((err = check_service_start(service->service_entry))) return err;

    /* A service may start another one in its own start, which holds the lock: it cannot wait for itself. Nor can one that
     * runs and does it for the one that starts. */
    if ((err = scmdatabase_lock_startup(service->service_entry->db,
                                        called_by_service(service->service_entry->db) ? 3000 : INFINITE)))
        return err;

    /* it may have been started, disabled or deleted during the wait */
    if (!(err = check_service_start(service->service_entry)))
        err = service_start(service->service_entry, dwNumServiceArgs, lpServiceArgVectors);

    scmdatabase_unlock_startup(service->service_entry->db);
    return err;
}

DWORD __cdecl svcctl_ControlService(
    SC_RPC_HANDLE hService,
    DWORD dwControl,
    SERVICE_STATUS *lpServiceStatus)
{
    DWORD access_required;
    struct sc_service_handle *service;
    struct process_entry *process;
    BOOL shared_process;
    DWORD result;

    if (remote_of(hService)) return forward_ControlService(remote_of(hService), dwControl, lpServiceStatus);
    WINE_TRACE("(%p, %ld, %p)\n", hService, dwControl, lpServiceStatus);

    switch (dwControl)
    {
    case SERVICE_CONTROL_CONTINUE:
    case SERVICE_CONTROL_NETBINDADD:
    case SERVICE_CONTROL_NETBINDDISABLE:
    case SERVICE_CONTROL_NETBINDENABLE:
    case SERVICE_CONTROL_NETBINDREMOVE:
    case SERVICE_CONTROL_PARAMCHANGE:
    case SERVICE_CONTROL_PAUSE:
        access_required = SERVICE_PAUSE_CONTINUE;
        break;
    case SERVICE_CONTROL_INTERROGATE:
        access_required = SERVICE_INTERROGATE;
        break;
    case SERVICE_CONTROL_STOP:
        access_required = SERVICE_STOP;
        break;
    default:
        if (dwControl >= 128 && dwControl <= 255)
            access_required = SERVICE_USER_DEFINED_CONTROL;
        else
            return ERROR_INVALID_PARAMETER;
    }

    if ((result = validate_service_handle(hService, access_required, &service)) != 0)
        return result;

    service_lock(service->service_entry);

    result = ERROR_SUCCESS;
    switch (service->service_entry->status.dwCurrentState)
    {
    case SERVICE_STOPPED:
        result = ERROR_SERVICE_NOT_ACTIVE;
        break;
    case SERVICE_START_PENDING:
        if (dwControl==SERVICE_CONTROL_STOP)
            break;
        /* fall through */
    case SERVICE_STOP_PENDING:
        result = ERROR_SERVICE_CANNOT_ACCEPT_CTRL;
        break;
    }

    if (result == ERROR_SUCCESS && service->service_entry->force_shutdown)
    {
        result = ERROR_SERVICE_CANNOT_ACCEPT_CTRL;
        if ((process = service->service_entry->process))
        {
            service->service_entry->process = NULL;
            if (!--process->use_count) process_terminate(process);
            release_process(process);
        }
    }

    if (result != ERROR_SUCCESS)
    {
        if (lpServiceStatus) *lpServiceStatus = service->service_entry->status;
        service_unlock(service->service_entry);
        return result;
    }

    if (!service_accepts_control(service->service_entry, dwControl))
    {
        service_unlock(service->service_entry);
        return ERROR_INVALID_SERVICE_CONTROL;
    }

    /* Remember that we tried to shutdown this service. When the service is
     * still running on the second invocation, it will be forcefully killed. */
    if (dwControl == SERVICE_CONTROL_STOP)
        service->service_entry->force_shutdown = TRUE;

    /* Hold a reference to the process while sending the command. */
    process = grab_process(service->service_entry->process);
    shared_process = service->service_entry->shared_process;
    service_unlock(service->service_entry);

    if (!process)
        return ERROR_SERVICE_CANNOT_ACCEPT_CTRL;

    result = WaitForSingleObject(process->control_mutex, 30000);
    if (result != WAIT_OBJECT_0)
    {
        release_process(process);
        return ERROR_SERVICE_REQUEST_TIMEOUT;
    }

    if (process_send_control(process, shared_process, service->service_entry->name,
                             dwControl, NULL, 0, &result))
        result = ERROR_SUCCESS;

    if (lpServiceStatus)
    {
        service_lock(service->service_entry);
        *lpServiceStatus = service->service_entry->status;
        service_unlock(service->service_entry);
    }

    ReleaseMutex(process->control_mutex);
    release_process(process);
    return result;
}

DWORD __cdecl svcctl_CloseServiceHandle(
    SC_RPC_HANDLE *handle)
{
    WINE_TRACE("(&%p)\n", *handle);

    SC_RPC_HANDLE_destroy(*handle);
    *handle = NULL;

    return ERROR_SUCCESS;
}

void __RPC_USER SC_RPC_LOCK_rundown(SC_RPC_LOCK hLock)
{
}

DWORD __cdecl svcctl_LockServiceDatabase(SC_RPC_HANDLE hmngr, SC_RPC_LOCK *handle)
{
    DWORD err;
    struct sc_manager_handle *manager;
    struct sc_lock_handle *lock;

    TRACE("(%p, %p)\n", hmngr, handle);

    if ((err = validate_scm_handle(hmngr, SC_MANAGER_LOCK, &manager)) != ERROR_SUCCESS)
        return err;

    if (!(lock = malloc(sizeof(*lock))))
        return ERROR_NOT_ENOUGH_SERVER_MEMORY;

    lock->hdr.type = SC_HTYPE_LOCK;
    lock->hdr.access = 0;

    *handle = &lock->hdr;

    return ERROR_SUCCESS;
}

DWORD __cdecl svcctl_UnlockServiceDatabase(SC_RPC_LOCK *handle)
{
    DWORD err;
    struct sc_lock_handle *lock;

    TRACE("(&%p)\n", *handle);

    if ((err = validate_lock_handle(*handle, &lock)) != ERROR_SUCCESS)
        return err;

    SC_RPC_HANDLE_destroy(*handle);
    *handle = NULL;

    return ERROR_SUCCESS;
}

static BOOL map_state(DWORD state, DWORD mask)
{
    switch (state)
    {
    case SERVICE_START_PENDING:
    case SERVICE_STOP_PENDING:
    case SERVICE_RUNNING:
    case SERVICE_CONTINUE_PENDING:
    case SERVICE_PAUSE_PENDING:
    case SERVICE_PAUSED:
        if (SERVICE_ACTIVE & mask) return TRUE;
        break;
    case SERVICE_STOPPED:
        if (SERVICE_INACTIVE & mask) return TRUE;
        break;
    default:
        WINE_ERR("unknown state %lu\n", state);
        break;
    }
    return FALSE;
}

/* T5.4: an enumeration in forward mode is the session's own services and session 0's other services */
struct enum_item
{
    WCHAR *name;
    WCHAR *display;
    SERVICE_STATUS_PROCESS status;
};

static BOOL match_group(const WCHAR *g1, const WCHAR *g2);

static BOOL add_enum_item(struct enum_item **items, DWORD *count, DWORD *capacity, const WCHAR *name,
                          const WCHAR *display, const SERVICE_STATUS_PROCESS *status)
{
    struct enum_item *item;

    if (*count == *capacity)
    {
        DWORD grow = *capacity ? *capacity * 2 : 32;
        if (!(item = realloc(*items, grow * sizeof(**items)))) return FALSE;
        *items = item;
        *capacity = grow;
    }
    item = &(*items)[*count];
    if (!(item->name = wcsdup(name))) return FALSE;
    item->display = display ? wcsdup(display) : NULL;
    if (display && !item->display)
    {
        free(item->name);
        return FALSE;
    }
    item->status = *status;
    (*count)++;
    return TRUE;
}

/* a string of session 0's enumeration: inside the buffer and terminated there */
static const WCHAR *enum_string(const BYTE *buffer, DWORD size, DWORD offset)
{
    const WCHAR *str = (const WCHAR *)(buffer + offset);
    DWORD i, len;

    if (!offset || offset >= size || offset % sizeof(WCHAR)) return NULL;
    len = (size - offset) / sizeof(WCHAR);
    for (i = 0; i < len; i++) if (!str[i]) return str;
    return NULL;
}

static DWORD enum_merged(struct sc_manager_handle *manager, BOOL ex, DWORD type, DWORD state, LPCWSTR group,
                         BYTE *buffer, DWORD size, DWORD *needed, DWORD *returned)
{
    const DWORD record = ex ? sizeof(struct enum_service_status_process) : sizeof(struct enum_service_status);
    struct enum_item *items = NULL;
    DWORD count = 0, capacity = 0, total, offset, sz, i, err = ERROR_SUCCESS, rsize = 8192, rneeded, rcount = 0;
    BOOL group_found = !group;
    struct service_entry *service;
    SC_RPC_HANDLE remote;
    BYTE *rbuf = NULL;

    *returned = 0;
    *needed = 0;
    scmdatabase_lock(manager->db);
    LIST_FOR_EACH_ENTRY(service, &manager->db->services, struct service_entry, entry)
    {
        SERVICE_STATUS_PROCESS status;

        if (!service_is_session_service(service)) continue;
        if (group && service->config.lpLoadOrderGroup && !wcsicmp(group, service->config.lpLoadOrderGroup))
            group_found = TRUE;
        if (!(service->status.dwServiceType & type) || !map_state(service->status.dwCurrentState, state)) continue;
        if (ex && !match_group(service->config.lpLoadOrderGroup, group)) continue;
        fill_status_process(&status, service);
        if (!add_enum_item(&items, &count, &capacity, service->name, service->config.lpDisplayName, &status))
        {
            err = ERROR_NOT_ENOUGH_SERVER_MEMORY;
            break;
        }
    }
    scmdatabase_unlock(manager->db);

    /* session 0's services: a list without them is not given as complete (T5 review) */
    if (!err && !(err = manager_remote(manager, &remote)))
    {
        DWORD remote_err = ERROR_NOT_ENOUGH_SERVER_MEMORY;

        for (;;)
        {
            if (!(rbuf = malloc(rsize))) break;
            rneeded = rcount = 0;
            remote_err = ex ? forward_EnumServicesStatusExW(remote, type, state, rbuf, rsize, &rneeded, &rcount, group)
                            : forward_EnumServicesStatusW(remote, type, state, rbuf, rsize, &rneeded, &rcount);
            if (remote_err != ERROR_MORE_DATA || rneeded <= rsize || rneeded > 64 * 1024 * 1024) break;
            free(rbuf);
            rbuf = NULL;
            rsize = rneeded;
        }
        if (rbuf && !remote_err)
        {
            group_found = TRUE;
            for (i = 0; i < rcount && (i + 1) * record <= rsize && !err; i++)
            {
                const struct enum_service_status_process *rex = (const void *)(rbuf + i * record);
                const struct enum_service_status *rplain = (const void *)(rbuf + i * record);
                const WCHAR *name = enum_string(rbuf, rsize, rex->service_name);
                const WCHAR *display = rex->display_name ? enum_string(rbuf, rsize, rex->display_name) : NULL;
                SERVICE_STATUS_PROCESS status;

                if (!name) continue;
                memset(&status, 0, sizeof(status));
                if (ex) status = rex->service_status_process;
                else memcpy(&status, &rplain->service_status, sizeof(rplain->service_status));
                if (is_session_service_name(manager->db, name, status.dwServiceType)) continue;  /* session 0's own copy */
                if (!add_enum_item(&items, &count, &capacity, name, display, &status))
                    err = ERROR_NOT_ENOUGH_SERVER_MEMORY;
            }
        }
        else if (!rbuf || !group || remote_err != ERROR_SERVICE_DOES_NOT_EXIST)
            err = remote_err;  /* only a group that session 0 does not have is no error */
        free(rbuf);
    }

    if (!err && !group_found) err = ERROR_SERVICE_DOES_NOT_EXIST;
    if (!err)
    {
        total = count * record;
        for (i = 0; i < count; i++)
        {
            total += (lstrlenW(items[i].name) + 1) * sizeof(WCHAR);
            if (items[i].display) total += (lstrlenW(items[i].display) + 1) * sizeof(WCHAR);
        }
        *needed = total;
        if (total > size) err = ERROR_MORE_DATA;
    }
    if (!err)
    {
        offset = count * record;
        for (i = 0; i < count; i++)
        {
            struct enum_service_status_process *sex = (void *)(buffer + i * record);
            struct enum_service_status *splain = (void *)(buffer + i * record);

            sz = (lstrlenW(items[i].name) + 1) * sizeof(WCHAR);
            memcpy(buffer + offset, items[i].name, sz);
            sex->service_name = offset;
            offset += sz;
            if (!items[i].display) sex->display_name = 0;
            else
            {
                sz = (lstrlenW(items[i].display) + 1) * sizeof(WCHAR);
                memcpy(buffer + offset, items[i].display, sz);
                sex->display_name = offset;
                offset += sz;
            }
            if (ex) sex->service_status_process = items[i].status;
            else memcpy(&splain->service_status, &items[i].status, sizeof(splain->service_status));
        }
        *returned = count;
        *needed = 0;
    }
    for (i = 0; i < count; i++)
    {
        free(items[i].name);
        free(items[i].display);
    }
    free(items);
    return err;
}

DWORD __cdecl svcctl_EnumServicesStatusW(
    SC_RPC_HANDLE hmngr,
    DWORD type,
    DWORD state,
    BYTE *buffer,
    DWORD size,
    LPDWORD needed,
    LPDWORD returned,
    LPDWORD resume)
{
    DWORD err, sz, total_size, num_services, offset;
    struct sc_manager_handle *manager;
    struct service_entry *service;
    struct enum_service_status *s;

    WINE_TRACE("(%p, 0x%lx, 0x%lx, %p, %lu, %p, %p, %p)\n", hmngr, type, state, buffer, size, needed, returned, resume);

    if (!type || !state)
        return ERROR_INVALID_PARAMETER;

    if ((err = validate_scm_handle(hmngr, SC_MANAGER_ENUMERATE_SERVICE, &manager)) != ERROR_SUCCESS)
        return err;
    if (forward_mode) return enum_merged(manager, FALSE, type, state, NULL, buffer, size, needed, returned);

    if (resume)
        WINE_FIXME("resume index not supported\n");

    scmdatabase_lock(manager->db);

    total_size = num_services = 0;
    LIST_FOR_EACH_ENTRY(service, &manager->db->services, struct service_entry, entry)
    {
        if ((service->status.dwServiceType & type) && map_state(service->status.dwCurrentState, state))
        {
            total_size += sizeof(*s);
            total_size += (lstrlenW(service->name) + 1) * sizeof(WCHAR);
            if (service->config.lpDisplayName)
            {
                total_size += (lstrlenW(service->config.lpDisplayName) + 1) * sizeof(WCHAR);
            }
            num_services++;
        }
    }
    *returned = 0;
    *needed = total_size;
    if (total_size > size)
    {
        scmdatabase_unlock(manager->db);
        return ERROR_MORE_DATA;
    }
    s = (struct enum_service_status *)buffer;
    offset = num_services * sizeof(struct enum_service_status);
    LIST_FOR_EACH_ENTRY(service, &manager->db->services, struct service_entry, entry)
    {
        if ((service->status.dwServiceType & type) && map_state(service->status.dwCurrentState, state))
        {
            sz = (lstrlenW(service->name) + 1) * sizeof(WCHAR);
            memcpy(buffer + offset, service->name, sz);
            s->service_name = offset;
            offset += sz;

            if (!service->config.lpDisplayName) s->display_name = 0;
            else
            {
                sz = (lstrlenW(service->config.lpDisplayName) + 1) * sizeof(WCHAR);
                memcpy(buffer + offset, service->config.lpDisplayName, sz);
                s->display_name = offset;
                offset += sz;
            }
            s->service_status = service->status;
            s++;
        }
    }
    *returned = num_services;
    *needed = 0;
    scmdatabase_unlock(manager->db);
    return ERROR_SUCCESS;
}

static struct service_entry *find_service_by_group(struct scmdatabase *db, const WCHAR *group)
{
    struct service_entry *service;
    LIST_FOR_EACH_ENTRY(service, &db->services, struct service_entry, entry)
    {
        if (service->config.lpLoadOrderGroup && !wcsicmp(group, service->config.lpLoadOrderGroup))
            return service;
    }
    return NULL;
}

static BOOL match_group(const WCHAR *g1, const WCHAR *g2)
{
    if (!g2) return TRUE;
    if (!g2[0] && (!g1 || !g1[0])) return TRUE;
    if (g1 && !lstrcmpW(g1, g2)) return TRUE;
    return FALSE;
}

DWORD __cdecl svcctl_EnumServicesStatusExA(
    SC_RPC_HANDLE scmanager,
    SC_ENUM_TYPE info_level,
    DWORD service_type,
    DWORD service_state,
    BYTE *buffer,
    DWORD buf_size,
    DWORD *needed_size,
    DWORD *services_count,
    DWORD *resume_index,
    LPCSTR groupname)
{
    WINE_FIXME("\n");
    return ERROR_CALL_NOT_IMPLEMENTED;
}

DWORD __cdecl svcctl_EnumServicesStatusExW(
    SC_RPC_HANDLE hmngr,
    SC_ENUM_TYPE info_level,
    DWORD type,
    DWORD state,
    BYTE *buffer,
    DWORD size,
    LPDWORD needed,
    LPDWORD returned,
    DWORD *resume_handle,
    LPCWSTR group)
{
    DWORD err, sz, total_size, num_services;
    DWORD_PTR offset;
    struct sc_manager_handle *manager;
    struct service_entry *service;
    struct enum_service_status_process *s;

    WINE_TRACE("(%p, 0x%lx, 0x%lx, %p, %lu, %p, %p, %s)\n", hmngr, type, state, buffer, size,
               needed, returned, wine_dbgstr_w(group));

    if (resume_handle)
        FIXME("resume handle not supported\n");

    if (!type || !state)
        return ERROR_INVALID_PARAMETER;

    if ((err = validate_scm_handle(hmngr, SC_MANAGER_ENUMERATE_SERVICE, &manager)) != ERROR_SUCCESS)
        return err;
    if (forward_mode) return enum_merged(manager, TRUE, type, state, group, buffer, size, needed, returned);

    scmdatabase_lock(manager->db);

    if (group && !find_service_by_group(manager->db, group))
    {
        scmdatabase_unlock(manager->db);
        return ERROR_SERVICE_DOES_NOT_EXIST;
    }

    total_size = num_services = 0;
    LIST_FOR_EACH_ENTRY(service, &manager->db->services, struct service_entry, entry)
    {
        if ((service->status.dwServiceType & type) && map_state(service->status.dwCurrentState, state)
            && match_group(service->config.lpLoadOrderGroup, group))
        {
            total_size += sizeof(*s);
            total_size += (lstrlenW(service->name) + 1) * sizeof(WCHAR);
            if (service->config.lpDisplayName)
            {
                total_size += (lstrlenW(service->config.lpDisplayName) + 1) * sizeof(WCHAR);
            }
            num_services++;
        }
    }
    *returned = 0;
    *needed = total_size;
    if (total_size > size)
    {
        scmdatabase_unlock(manager->db);
        return ERROR_MORE_DATA;
    }
    s = (struct enum_service_status_process *)buffer;
    offset = num_services * sizeof(*s);
    LIST_FOR_EACH_ENTRY(service, &manager->db->services, struct service_entry, entry)
    {
        if ((service->status.dwServiceType & type) && map_state(service->status.dwCurrentState, state)
            && match_group(service->config.lpLoadOrderGroup, group))
        {
            sz = (lstrlenW(service->name) + 1) * sizeof(WCHAR);
            memcpy(buffer + offset, service->name, sz);
            s->service_name = offset;
            offset += sz;

            if (!service->config.lpDisplayName) s->display_name = 0;
            else
            {
                sz = (lstrlenW(service->config.lpDisplayName) + 1) * sizeof(WCHAR);
                memcpy(buffer + offset, service->config.lpDisplayName, sz);
                s->display_name = offset;
                offset += sz;
            }
            fill_status_process(&s->service_status_process, service);
            s++;
        }
    }
    *returned = num_services;
    *needed = 0;
    scmdatabase_unlock(manager->db);
    return ERROR_SUCCESS;
}

DWORD __cdecl svcctl_unknown43(void)
{
    WINE_FIXME("\n");
    return ERROR_CALL_NOT_IMPLEMENTED;
}

DWORD __cdecl svcctl_CreateServiceWOW64A(
    SC_RPC_HANDLE scmanager,
    LPCSTR servicename,
    LPCSTR displayname,
    DWORD accessmask,
    DWORD service_type,
    DWORD start_type,
    DWORD error_control,
    LPCSTR imagepath,
    LPCSTR loadordergroup,
    DWORD *tagid,
    const BYTE *dependencies,
    DWORD depend_size,
    LPCSTR start_name,
    const BYTE *password,
    DWORD password_size,
    SC_RPC_HANDLE *service)
{
    WINE_FIXME("\n");
    return ERROR_CALL_NOT_IMPLEMENTED;
}

DWORD __cdecl svcctl_CreateServiceWOW64W(
    SC_RPC_HANDLE scmanager,
    LPCWSTR servicename,
    LPCWSTR displayname,
    DWORD accessmask,
    DWORD service_type,
    DWORD start_type,
    DWORD error_control,
    LPCWSTR imagepath,
    LPCWSTR loadordergroup,
    DWORD *tagid,
    const BYTE *dependencies,
    DWORD depend_size,
    LPCWSTR start_name,
    const BYTE *password,
    DWORD password_size,
    SC_RPC_HANDLE *service)
{
    WINE_TRACE("(%s, %s, 0x%lx, %s)\n", wine_dbgstr_w(servicename), wine_dbgstr_w(displayname), accessmask, wine_dbgstr_w(imagepath));
    return create_serviceW(scmanager, servicename, displayname, accessmask, service_type, start_type, error_control, imagepath,
        loadordergroup, tagid, dependencies, depend_size, start_name, password, password_size, service, TRUE);
}

DWORD __cdecl svcctl_unknown46(void)
{
    WINE_FIXME("\n");
    return ERROR_CALL_NOT_IMPLEMENTED;
}

/* WineExplorer T5.4: a status notification for a service of session 0. Session 0's service manager changes the
 * status, not this one, so a thread of this one watches it through the forwarded status query and gives the
 * notification when the state is one asked for, as notify_service_state does for this session's services: once per
 * registration, and not again for the state already notified on the same handle. An error of the query ends the
 * watch with that error. */
#define REMOTE_NOTIFY_INTERVAL 250  /* milliseconds between two queries */

static DWORD WINAPI remote_notify_thread(void *arg)
{
    struct sc_notify_handle *notify = arg;
    struct sc_remote_handle *watched;
    SERVICE_STATUS_PROCESS status;
    DWORD err, needed, mask;

    for (;;)
    {
        EnterCriticalSection(&remote_notify_cs);
        if (!(watched = notify->watched))  /* the service handle was closed */
        {
            LeaveCriticalSection(&remote_notify_cs);
            break;
        }
        err = forward_QueryServiceStatusEx(watched->remote, SC_STATUS_PROCESS_INFO, (BYTE *)&status, sizeof(status),
                                           &needed);
        mask = err ? 0 : 1 << (status.dwCurrentState - SERVICE_STOPPED);
        if (err || ((notify->notify_mask & mask) &&
                    (!watched->notified || watched->notified_state != status.dwCurrentState)))
        {
            if (err) memset(&status, 0, sizeof(status));
            else
            {
                watched->notified = TRUE;
                watched->notified_state = status.dwCurrentState;
            }
            watched->notify = NULL;
            notify->watched = NULL;
            fill_notify_status(notify, &status, err);
            LeaveCriticalSection(&remote_notify_cs);
            sc_notify_release(notify);  /* the service handle's link */
            break;
        }
        LeaveCriticalSection(&remote_notify_cs);
        /* B52: a close of the service handle sets the event, so the watch ends at once instead of after the interval
         * (the thread's reference keeps the event) */
        WaitForSingleObject(notify->event, REMOTE_NOTIFY_INTERVAL);
    }
    sc_notify_release(notify);  /* the thread's */
    return 0;
}

static DWORD remote_notify(struct sc_remote_handle *wrapped, DWORD notify_mask, SC_NOTIFY_RPC_HANDLE *hNotify)
{
    struct sc_notify_handle *notify;
    SERVICE_STATUS_PROCESS status;
    DWORD err, needed;
    HANDLE thread;

    /* the caller needs SERVICE_QUERY_STATUS, which session 0 checks */
    if ((err = forward_QueryServiceStatusEx(wrapped->remote, SC_STATUS_PROCESS_INFO, (BYTE *)&status,
                                            sizeof(status), &needed)))
        return err;
    if (!(notify = calloc(1, sizeof(*notify)))) return ERROR_NOT_ENOUGH_SERVER_MEMORY;
    notify->hdr.type = SC_HTYPE_NOTIFY;
    notify->hdr.access = 0;
    notify->notify_mask = notify_mask;
    if (!(notify->event = CreateEventW(NULL, TRUE, FALSE, NULL)))
    {
        free(notify);
        return GetLastError();
    }
    notify->ref = 3;  /* the returned handle, the service handle's link and the thread */

    EnterCriticalSection(&remote_notify_cs);
    if (wrapped->notify)
    {
        LeaveCriticalSection(&remote_notify_cs);
        CloseHandle(notify->event);
        free(notify);
        return ERROR_ALREADY_REGISTERED;
    }
    wrapped->notify = notify;
    notify->watched = wrapped;
    if (!(thread = CreateThread(NULL, 0, remote_notify_thread, notify, 0, NULL)))
    {
        err = GetLastError();
        wrapped->notify = NULL;
        notify->watched = NULL;
        LeaveCriticalSection(&remote_notify_cs);
        CloseHandle(notify->event);
        free(notify);
        return err;
    }
    LeaveCriticalSection(&remote_notify_cs);
    CloseHandle(thread);
    *hNotify = &notify->hdr;
    return ERROR_SUCCESS;
}

DWORD __cdecl svcctl_NotifyServiceStatusChange(
    SC_RPC_HANDLE handle,
    SC_RPC_NOTIFY_PARAMS params,
    GUID *clientprocessguid,
    GUID *scmprocessguid,
    BOOL *createremotequeue,
    SC_NOTIFY_RPC_HANDLE *hNotify)
{
    DWORD err, mask;
    struct sc_manager_handle *manager = NULL;
    struct sc_service_handle *service = NULL;
    struct sc_notify_handle *notify;
    struct sc_handle *hdr = handle;

    WINE_TRACE("(%p, NotifyMask: 0x%lx, %p, %p, %p, %p)\n", handle,
            params.params->dwNotifyMask, clientprocessguid, scmprocessguid,
            createremotequeue, hNotify);

    if (remote_of(handle)) return remote_notify(handle, params.params->dwNotifyMask, hNotify);
    switch (hdr->type)
    {
    case SC_HTYPE_SERVICE:
        err = validate_service_handle(handle, SERVICE_QUERY_STATUS, &service);
        break;
    case SC_HTYPE_MANAGER:
        err = validate_scm_handle(handle, SC_MANAGER_ENUMERATE_SERVICE, &manager);
        break;
    default:
        err = ERROR_INVALID_HANDLE;
        break;
    }

    if (err != ERROR_SUCCESS)
        return err;

    if (manager)
    {
        WARN("Need support for service creation/deletion notifications\n");
        return ERROR_CALL_NOT_IMPLEMENTED;
    }

    notify = calloc(1, sizeof(*notify));
    if (!notify)
        return ERROR_NOT_ENOUGH_SERVER_MEMORY;

    notify->hdr.type = SC_HTYPE_NOTIFY;
    notify->hdr.access = 0;

    notify->event = CreateEventW(NULL, TRUE, FALSE, NULL);

    notify->notify_mask = params.params->dwNotifyMask;

    service_lock(service->service_entry);

    if (service->notify)
    {
        service_unlock(service->service_entry);
        sc_notify_release(notify);
        return ERROR_ALREADY_REGISTERED;
    }

    mask = 1 << (service->service_entry->status.dwCurrentState - SERVICE_STOPPED);
    if (!service->status_notified && (notify->notify_mask & mask))
    {
        fill_notify(notify, service->service_entry);
        service->status_notified = TRUE;
    }
    else
    {
        sc_notify_retain(notify);
        service->notify = notify;
    }

    sc_notify_retain(notify);
    *hNotify = &notify->hdr;

    service_unlock(service->service_entry);

    return ERROR_SUCCESS;
}

DWORD __cdecl svcctl_GetNotifyResults(
    SC_NOTIFY_RPC_HANDLE hNotify,
    SC_RPC_NOTIFY_PARAMS_LIST **pList)
{
    DWORD err;
    struct sc_notify_handle *notify;

    WINE_TRACE("(%p, %p)\n", hNotify, pList);

    if (!pList)
        return ERROR_INVALID_PARAMETER;

    *pList = NULL;

    if ((err = validate_notify_handle(hNotify, 0, &notify)) != 0)
        return err;

    sc_notify_retain(notify);
    /* block until there is a result */
    err = WaitForSingleObject(notify->event, INFINITE);

    if (err != WAIT_OBJECT_0)
    {
        sc_notify_release(notify);
        return err;
    }

    *pList = InterlockedExchangePointer((void**)&notify->params_list, NULL);
    if (!*pList)
    {
        sc_notify_release(notify);
        return ERROR_REQUEST_ABORTED;
    }

    sc_notify_release(notify);

    return ERROR_SUCCESS;
}

DWORD __cdecl svcctl_CloseNotifyHandle(
    SC_NOTIFY_RPC_HANDLE *hNotify,
    BOOL *apc_fired)
{
    struct sc_notify_handle *notify;
    DWORD err;

    WINE_TRACE("(%p, %p)\n", hNotify, apc_fired);

    if ((err = validate_notify_handle(*hNotify, 0, &notify)) != 0)
        return err;

    sc_notify_release(notify);

    return ERROR_SUCCESS;
}

DWORD __cdecl svcctl_ControlServiceExA(
    SC_RPC_HANDLE service,
    DWORD control,
    DWORD info_level,
    SC_RPC_SERVICE_CONTROL_IN_PARAMSA *in_params,
    SC_RPC_SERVICE_CONTROL_OUT_PARAMSA *out_params)
{
    WINE_FIXME("\n");
    return ERROR_CALL_NOT_IMPLEMENTED;
}

DWORD __cdecl svcctl_ControlServiceExW(
    SC_RPC_HANDLE service,
    DWORD control,
    DWORD info_level,
    SC_RPC_SERVICE_CONTROL_IN_PARAMSW *in_params,
    SC_RPC_SERVICE_CONTROL_OUT_PARAMSW *out_params)
{
    WINE_FIXME("\n");
    return ERROR_CALL_NOT_IMPLEMENTED;
}

DWORD __cdecl svcctl_unknown52(void)
{
    WINE_FIXME("\n");
    return ERROR_CALL_NOT_IMPLEMENTED;
}

DWORD __cdecl svcctl_unknown53(void)
{
    WINE_FIXME("\n");
    return ERROR_CALL_NOT_IMPLEMENTED;
}

DWORD __cdecl svcctl_unknown54(void)
{
    WINE_FIXME("\n");
    return ERROR_CALL_NOT_IMPLEMENTED;
}

DWORD __cdecl svcctl_unknown55(void)
{
    WINE_FIXME("\n");
    return ERROR_CALL_NOT_IMPLEMENTED;
}

DWORD __cdecl svcctl_QueryServiceConfigEx(
    SC_RPC_HANDLE service,
    DWORD info_level,
    SC_RPC_CONFIG_INFOW *info)
{
    WINE_FIXME("\n");
    return ERROR_CALL_NOT_IMPLEMENTED;
}

/* the descriptor of a service: the one stored in its "Security" subkey, else the native default (valid under service_lock) */
static const SECURITY_DESCRIPTOR *service_descriptor(struct service_entry *entry)
{
    InitOnceExecuteOnce(&sd_once, init_default_sds, NULL, NULL);
    return entry->security ? (const SECURITY_DESCRIPTOR *)entry->security : svc_sd;
}

/* a self-relative copy of the owner, group and DACL of old (the parts named in info) with dacl in place of its DACL */
static BYTE *build_service_descriptor(const SECURITY_DESCRIPTOR *old, SECURITY_INFORMATION info, ACL *dacl, DWORD *size)
{
    SECURITY_DESCRIPTOR absolute;
    SID *owner = NULL, *group = NULL;
    BOOL present, defaulted;
    BYTE *sd;

    *size = 0;
    if (!InitializeSecurityDescriptor(&absolute, SECURITY_DESCRIPTOR_REVISION)) return NULL;
    if ((info & OWNER_SECURITY_INFORMATION) && GetSecurityDescriptorOwner((void *)old, (void **)&owner, &defaulted))
        SetSecurityDescriptorOwner(&absolute, owner, FALSE);
    if ((info & GROUP_SECURITY_INFORMATION) && GetSecurityDescriptorGroup((void *)old, (void **)&group, &defaulted))
        SetSecurityDescriptorGroup(&absolute, group, FALSE);
    if (info & DACL_SECURITY_INFORMATION)
    {
        if (!dacl && (!GetSecurityDescriptorDacl((void *)old, &present, &dacl, &defaulted) || !present)) dacl = NULL;
        SetSecurityDescriptorDacl(&absolute, TRUE, dacl, FALSE);
    }
    MakeSelfRelativeSD(&absolute, NULL, size);
    if (!*size || !(sd = malloc(*size))) return NULL;
    if (!MakeSelfRelativeSD(&absolute, sd, size))
    {
        free(sd);
        return NULL;
    }
    return sd;
}

DWORD __cdecl svcctl_QueryServiceObjectSecurity(
    SC_RPC_HANDLE service,
    SECURITY_INFORMATION info,
    BYTE *descriptor,
    DWORD buf_size,
    DWORD *needed_size)
{
    struct sc_service_handle *handle;
    BYTE *sd;
    DWORD err, size;

    if (remote_of(service))
        return forward_QueryServiceObjectSecurity(remote_of(service), info, descriptor, buf_size, needed_size);
    WINE_TRACE("(%p, 0x%lx)\n", service, info);

    if (!(info & (OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION)) ||
        (info & ~(OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION)))
        return ERROR_INVALID_PARAMETER;
    if ((err = validate_service_handle(service, READ_CONTROL, &handle)) != ERROR_SUCCESS)
        return err;

    /* F1: the descriptor is session 0's (one descriptor for the service and this session's instance) */
    if (forward_mode) service_reload_config(handle->service_entry);

    service_lock(handle->service_entry);
    sd = build_service_descriptor(service_descriptor(handle->service_entry), info, NULL, &size);
    service_unlock(handle->service_entry);
    if (!sd) return ERROR_NOT_ENOUGH_SERVER_MEMORY;

    *needed_size = size;
    if (size > buf_size) err = ERROR_INSUFFICIENT_BUFFER;
    else
    {
        memcpy(descriptor, sd, size);
        err = ERROR_SUCCESS;
    }
    free(sd);
    return err;
}

/* shortcut: only the DACL can be set (it needs WRITE_DAC); upgrade with the owner and the SACL when something needs them */
DWORD __cdecl svcctl_SetServiceObjectSecurity(
    SC_RPC_HANDLE service,
    SECURITY_INFORMATION info,
    BYTE *descriptor,
    DWORD buf_size)
{
    struct sc_service_handle *handle;
    struct service_entry *entry;
    BOOL present, defaulted;
    BYTE *sd, *old;
    DWORD err, size;
    ACL *dacl;
    HKEY service_key, key;

    if (remote_of(service)) return forward_SetServiceObjectSecurity(remote_of(service), info, descriptor, buf_size);
    WINE_TRACE("(%p, 0x%lx)\n", service, info);

    if (info != DACL_SECURITY_INFORMATION) return ERROR_INVALID_PARAMETER;
    if ((err = validate_service_handle(service, WRITE_DAC, &handle)) != ERROR_SUCCESS)
        return err;

    /* F1: session 0 sets the descriptor, as the caller; this session's instance then checks against it */
    if (forward_mode)
    {
        SC_RPC_HANDLE remote;

        if ((err = session0_service_open(handle, &remote))) return err;
        err = forward_SetServiceObjectSecurity(remote, info, descriptor, buf_size);
        forward_close(&remote);
        if (!err) service_reload_config(handle->service_entry);
        return err;
    }
    if (buf_size < sizeof(SECURITY_DESCRIPTOR_RELATIVE) || !IsValidSecurityDescriptor(descriptor))
        return ERROR_INVALID_PARAMETER;
    if (!GetSecurityDescriptorDacl(descriptor, &present, &dacl, &defaulted) || !present)
        return ERROR_INVALID_PARAMETER;

    entry = handle->service_entry;
    service_lock(entry);
    sd = build_service_descriptor(service_descriptor(entry), OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION |
                                  DACL_SECURITY_INFORMATION, dacl, &size);
    if (!sd)
    {
        service_unlock(entry);
        return ERROR_NOT_ENOUGH_SERVER_MEMORY;
    }
    if (!(err = RegOpenKeyExW(entry->db->root_key, entry->name, 0, KEY_READ | KEY_CREATE_SUB_KEY, &service_key)))
    {
        if (!(err = open_service_security_key(service_key, TRUE, &key)))
        {
            err = RegSetValueExW(key, L"Security", 0, REG_BINARY, sd, size);
            RegCloseKey(key);
        }
        RegCloseKey(service_key);
    }
    if (err)
        free(sd);
    else
    {
        old = entry->security;
        entry->security = sd;
        entry->security_size = size;
        free(old);
    }
    service_unlock(entry);
    return err;
}

DWORD __cdecl svcctl_QueryServiceStatus(
    SC_RPC_HANDLE service,
    SERVICE_STATUS *status)
{
    WINE_FIXME("\n");
    return ERROR_CALL_NOT_IMPLEMENTED;
}

DWORD __cdecl svcctl_NotifyBootConfigStatus(
    SVCCTL_HANDLEW machinename,
    DWORD boot_acceptable)
{
    WINE_FIXME("\n");
    return ERROR_CALL_NOT_IMPLEMENTED;
}

DWORD __cdecl svcctl_SCSetServiceBitsW(void)
{
    WINE_FIXME("\n");
    return ERROR_CALL_NOT_IMPLEMENTED;
}

DWORD __cdecl svcctl_EnumDependentServicesW(
    SC_RPC_HANDLE service,
    DWORD state,
    BYTE *services,
    DWORD buf_size,
    DWORD *needed_size,
    DWORD *services_ret)
{
    WINE_FIXME("\n");
    return ERROR_CALL_NOT_IMPLEMENTED;
}

DWORD __cdecl svcctl_QueryServiceLockStatusW(
    SC_RPC_HANDLE scmanager,
    QUERY_SERVICE_LOCK_STATUSW *status,
    DWORD buf_size,
    DWORD *needed_size)
{
    WINE_FIXME("\n");
    return ERROR_CALL_NOT_IMPLEMENTED;
}

DWORD __cdecl svcctl_SCSetServiceBitsA(void)
{
    WINE_FIXME("\n");
    return ERROR_CALL_NOT_IMPLEMENTED;
}

DWORD __cdecl svcctl_ChangeServiceConfigA(
    SC_RPC_HANDLE service,
    DWORD service_type,
    DWORD start_type,
    DWORD error_control,
    LPSTR binarypath,
    LPSTR loadordergroup,
    DWORD *tagid,
    BYTE *dependencies,
    DWORD depend_size,
    LPSTR startname,
    BYTE *password,
    DWORD password_size,
    LPSTR displayname)
{
    WINE_FIXME("\n");
    return ERROR_CALL_NOT_IMPLEMENTED;
}

DWORD __cdecl svcctl_CreateServiceA(
    SC_RPC_HANDLE scmanager,
    LPCSTR servicename,
    LPCSTR displayname,
    DWORD desiredaccess,
    DWORD service_type,
    DWORD start_type,
    DWORD error_control,
    LPCSTR binarypath,
    LPCSTR loadordergroup,
    DWORD *tagid,
    const BYTE *dependencies,
    DWORD depend_size,
    LPCSTR startname,
    const BYTE *password,
    DWORD password_size,
    SC_RPC_HANDLE *service)
{
    WINE_FIXME("\n");
    return ERROR_CALL_NOT_IMPLEMENTED;
}

DWORD __cdecl svcctl_EnumDependentServicesA(
    SC_RPC_HANDLE service,
    DWORD state,
    BYTE *services,
    DWORD buf_size,
    DWORD *needed_size,
    DWORD *services_ret)
{
    WINE_FIXME("\n");
    return ERROR_CALL_NOT_IMPLEMENTED;
}

DWORD __cdecl svcctl_EnumServicesStatusA(
    SC_RPC_HANDLE hmngr,
    DWORD type,
    DWORD state,
    BYTE *buffer,
    DWORD size,
    DWORD *needed,
    DWORD *returned,
    DWORD *resume)
{
    WINE_FIXME("\n");
    return ERROR_CALL_NOT_IMPLEMENTED;
}

DWORD __cdecl svcctl_OpenSCManagerA(
    MACHINE_HANDLEA MachineName,
    LPCSTR DatabaseName,
    DWORD dwAccessMask,
    SC_RPC_HANDLE *handle)
{
    WINE_FIXME("\n");
    return ERROR_CALL_NOT_IMPLEMENTED;
}

DWORD __cdecl svcctl_OpenServiceA(
    SC_RPC_HANDLE hSCManager,
    LPCSTR lpServiceName,
    DWORD dwDesiredAccess,
    SC_RPC_HANDLE *phService)
{
    WINE_FIXME("\n");
    return ERROR_CALL_NOT_IMPLEMENTED;
}

DWORD __cdecl svcctl_QueryServiceConfigA(
    SC_RPC_HANDLE hService,
    QUERY_SERVICE_CONFIGA *config,
    DWORD buf_size,
    DWORD *needed_size)
{
    WINE_FIXME("\n");
    return ERROR_CALL_NOT_IMPLEMENTED;
}

DWORD __cdecl svcctl_QueryServiceLockStatusA(
    SC_RPC_HANDLE scmanager,
    QUERY_SERVICE_LOCK_STATUSA *status,
    DWORD buf_size,
    DWORD *needed_size)
{
    WINE_FIXME("\n");
    return ERROR_CALL_NOT_IMPLEMENTED;
}

DWORD __cdecl svcctl_StartServiceA(
    SC_RPC_HANDLE service,
    DWORD argc,
    LPCSTR *args)
{
    WINE_FIXME("\n");
    return ERROR_CALL_NOT_IMPLEMENTED;
}

DWORD __cdecl svcctl_GetServiceDisplayNameA(
    SC_RPC_HANDLE hSCManager,
    LPCSTR servicename,
    CHAR buffer[],
    DWORD *buf_size)
{
    WINE_FIXME("\n");
    return ERROR_CALL_NOT_IMPLEMENTED;
}

DWORD __cdecl svcctl_GetServiceKeyNameA(
    SC_RPC_HANDLE hSCManager,
    LPCSTR servicename,
    CHAR buffer[],
    DWORD *buf_size)
{
    WINE_FIXME("\n");
    return ERROR_CALL_NOT_IMPLEMENTED;
}

DWORD __cdecl svcctl_GetCurrentGroupStateW(void)
{
    WINE_FIXME("\n");
    return ERROR_CALL_NOT_IMPLEMENTED;
}

DWORD __cdecl svcctl_EnumServiceGroupW(
    SC_RPC_HANDLE scmanager,
    DWORD service_type,
    DWORD service_state,
    BYTE *buffer,
    DWORD buf_size,
    DWORD *needed_size,
    DWORD *returned_size,
    DWORD *resume_index,
    LPCWSTR groupname)
{
    WINE_FIXME("\n");
    return ERROR_CALL_NOT_IMPLEMENTED;
}

DWORD __cdecl svcctl_ChangeServiceConfig2A(
    SC_RPC_HANDLE service,
    SC_RPC_CONFIG_INFOA info)
{
    WINE_FIXME("\n");
    return ERROR_CALL_NOT_IMPLEMENTED;
}

DWORD __cdecl svcctl_QueryServiceConfig2A(
    SC_RPC_HANDLE service,
    DWORD info_level,
    BYTE *buffer,
    DWORD buf_size,
    DWORD *needed_size)
{
    WINE_FIXME("\n");
    return ERROR_CALL_NOT_IMPLEMENTED;
}

DWORD RPC_Init(void)
{
    WCHAR transport[] = SVCCTL_TRANSPORT;
    WCHAR endpoint[] = SVCCTL_ENDPOINT;
    DWORD err;

    if (!(cleanup_group = CreateThreadpoolCleanupGroup()))
    {
        WINE_ERR("CreateThreadpoolCleanupGroup failed with error %lu\n", GetLastError());
        return GetLastError();
    }

    if ((err = RpcServerUseProtseqEpW(transport, 0, endpoint, NULL)) != ERROR_SUCCESS)
    {
        WINE_ERR("RpcServerUseProtseq failed with error %lu\n", err);
        return err;
    }

    if ((err = RpcServerRegisterIf(svcctl_v2_0_s_ifspec, 0, 0)) != ERROR_SUCCESS)
    {
        WINE_ERR("RpcServerRegisterIf failed with error %lu\n", err);
        return err;
    }

    if ((err = RpcServerListen(1, RPC_C_LISTEN_MAX_CALLS_DEFAULT, TRUE)) != ERROR_SUCCESS)
    {
        WINE_ERR("RpcServerListen failed with error %lu\n", err);
        return err;
    }

    NtSetInformationProcess( GetCurrentProcess(), ProcessWineMakeProcessSystem,
                             &exit_event, sizeof(HANDLE *) );
    return ERROR_SUCCESS;
}

void RPC_Stop(void)
{
    RpcMgmtStopServerListening(NULL);
    RpcServerUnregisterIf(svcctl_v2_0_s_ifspec, NULL, TRUE);
    RpcMgmtWaitServerListen();

    CloseThreadpoolCleanupGroupMembers(cleanup_group, TRUE, NULL);
    CloseThreadpoolCleanupGroup(cleanup_group);
    CloseHandle(exit_event);
}

void __RPC_USER SC_RPC_HANDLE_rundown(SC_RPC_HANDLE handle)
{
    SC_RPC_HANDLE_destroy(handle);
}

void __RPC_USER SC_NOTIFY_RPC_HANDLE_rundown(SC_NOTIFY_RPC_HANDLE handle)
{
}

void  __RPC_FAR * __RPC_USER MIDL_user_allocate(SIZE_T len)
{
    return malloc(len);
}

void __RPC_USER MIDL_user_free(void __RPC_FAR * ptr)
{
    free(ptr);
}

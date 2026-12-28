/*
 * Services - controls services keeps track of their state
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
#include <stdio.h>
#include <assert.h>
#include <wctype.h>
#include <windows.h>
#include <winsvc.h>
#include <winternl.h>
#include <sddl.h>
#include <rpc.h>
#include <userenv.h>
#include <setupapi.h>

#include "wine/debug.h"
#include "wine/internal_lock.h"
#define WEX_CALLER_CONSTANTS_ONLY
#include "wine/wex_caller.h"
#include "svcctl.h"
#include "forward.h"

#include "services.h"

#define MAX_SERVICE_NAME 260

WINE_DEFAULT_DEBUG_CHANNEL(service);

struct scmdatabase *active_database;

DWORD service_pipe_timeout = 30000;  /* as Windows */
DWORD service_kill_timeout = 60000;
static DWORD default_preshutdown_timeout = 180000;
static DWORD autostart_delay = 120000;
static void *environment = NULL;
static HKEY service_current_key = NULL;
static HANDLE job_object, job_completion_port;

static const BOOL is_win64 = (sizeof(void *) > sizeof(int));

/* Set when the server gave this services.exe the system role (SYSTEM token, ELEVATION_SYSTEM_ROLE_WORKORDER.md C3).
 * Only then are services started with the token of their account; otherwise they run with the caller's token. */
static BOOL system_role;
BOOL in_session0;          /* WineExplorer: this service manager is session 0's own (session 0, with the system role) */

static BOOL has_system_role(void)
{
    char buf[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    HANDLE token;
    DWORD len;
    BOOL ret = FALSE;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return FALSE;
    if (GetTokenInformation(token, TokenUser, buf, sizeof(buf), &len))
        ret = IsWellKnownSid(((TOKEN_USER *)buf)->User.Sid, WinLocalSystemSid);
    CloseHandle(token);
    return ret;
}

/* Objects that services.exe creates without a descriptor would get the SYSTEM default DACL (SYSTEM and
 * Administrators only). The RPC endpoint \pipe\svcctl has to be reachable by every user, so give the process
 * the default DACL that grants authenticated users read and write. */
static void set_default_dacl(void)
{
    TOKEN_DEFAULT_DACL info;
    PSECURITY_DESCRIPTOR sd;
    BOOL present, defaulted;
    HANDLE token;

    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;GRGWGX;;;AU)",
                                                              SDDL_REVISION_1, &sd, NULL)) return;
    if (GetSecurityDescriptorDacl(sd, &present, &info.DefaultDacl, &defaulted) && present &&
        OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_DEFAULT, &token))
    {
        SetTokenInformation(token, TokenDefaultDacl, &info, sizeof(info));
        CloseHandle(token);
    }
    LocalFree(sd);
}

/* WineExplorer: the per-session services whose process keeps the system group, and so the raised access to the machine
 * root's files. Every other one has the user's own access to files: it does what a program of the user asks for, and the
 * raised access belongs to the process, so a service that impersonates its caller still has it. A service belongs
 * here only when its work cannot be done without; each name has its reason:
 * - wexelevate, the elevation broker: a program that it starts elevated gets the system group from it, and only a process
 *   with the group may make the linked token and bind the consent prompt's pipe
 * - Schedule: it keeps the machine's tasks (system32\tasks, windows\tasks), and an administrator must be able to register
 *   one. It checks its caller itself (wex_rpc_caller_is_administrator): only an elevated administrator may add, change or
 *   delete tasks, and only session 0's instance runs them.
 * Each of these has a process of its own (only drivers share one), so no other service gets the group with it. */
static BOOL session_service_keeps_group(const WCHAR *name)
{
    static const WCHAR * const names[] = { L"Schedule", L"wexelevate" };
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(names); i++) if (!wcsicmp(name, names[i])) return TRUE;
    return FALSE;
}

/* The token of the account that ObjectName names. An empty name or LocalSystem is the SYSTEM token. Other accounts
 * (a user name needs a logon) are refused for now. *sddl is the security descriptor of the control pipe. A service
 * whose SID type is not NONE gets its SID, NT SERVICE\name, as a group (B114). A per-session service's token gets
 * the marker group (WEX_SERVICE_TOKEN_PER_SESSION): session 0's bridge never forwards its endpoints to a session, and its
 * process loses the system group unless it is on the list above. */
static DWORD get_service_token(const WCHAR *account, const WCHAR *name, DWORD sid_type, BOOL per_session,
                               HANDLE *token, const WCHAR **sddl)
{
    struct
    {
        HANDLE handle;
        BYTE sid[SECURITY_MAX_SID_SIZE];
    } params;
    UNICODE_STRING name_str;
    DWORD sid_size = 0;
    NTSTATUS status;
    int type;

    *token = NULL;
    *sddl = NULL;
    if (!system_role) return ERROR_SUCCESS;

    if (!account || !*account || !lstrcmpiW(account, L"LocalSystem"))
    {
        type = 0;
        *sddl = L"D:(A;;GA;;;SY)";
    }
    else if (!lstrcmpiW(account, L"NT AUTHORITY\\LocalService"))
    {
        type = 1;
        *sddl = L"D:(A;;GA;;;SY)(A;;GA;;;LS)";
    }
    else if (!lstrcmpiW(account, L"NT AUTHORITY\\NetworkService"))
    {
        type = 2;
        *sddl = L"D:(A;;GA;;;SY)(A;;GA;;;NS)";
    }
    else return ERROR_SERVICE_LOGON_FAILED;

    if (per_session) type |= WEX_SERVICE_TOKEN_PER_SESSION;
    if (per_session && session_service_keeps_group(name)) type |= WEX_SERVICE_TOKEN_KEEPS_GROUP;
    params.handle = (HANDLE)(ULONG_PTR)type;
    if (sid_type != SERVICE_SID_TYPE_NONE)
    {
        RtlInitUnicodeString(&name_str, name);
        sid_size = sizeof(params.sid);
        if ((status = RtlCreateServiceSid(&name_str, params.sid, &sid_size)))
            return RtlNtStatusToDosError(status);
    }
    if ((status = NtSetInformationProcess(GetCurrentProcess(), ProcessWineCreateServiceToken, &params,
                                          sizeof(params.handle) + sid_size)))
        return RtlNtStatusToDosError(status);
    *token = params.handle;
    return ERROR_SUCCESS;
}

static DWORD process_create(const WCHAR *name, const WCHAR *sddl, struct process_entry **entry)
{
    SECURITY_ATTRIBUTES sa = { sizeof(sa) };
    DWORD err;

    *entry = calloc(1, sizeof(**entry));
    if (!*entry)
        return ERROR_NOT_ENOUGH_SERVER_MEMORY;
    (*entry)->ref_count = 1;
    (*entry)->control_mutex = CreateMutexW(NULL, TRUE, NULL);
    if (!(*entry)->control_mutex)
        goto error;
    (*entry)->overlapped_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!(*entry)->overlapped_event)
        goto error;
    if (sddl && !ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &sa.lpSecurityDescriptor, NULL))
        goto error;
    /* the first instance, or none (ERROR_ACCESS_DENIED): our service must not find somebody else's */
    (*entry)->control_pipe = CreateNamedPipeW(name, PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
                                              PIPE_TYPE_BYTE|PIPE_WAIT, 1, 256, 256, 10000, sddl ? &sa : NULL);
    if (sddl) LocalFree(sa.lpSecurityDescriptor);
    if ((*entry)->control_pipe == INVALID_HANDLE_VALUE)
        goto error;
    /* all other fields are zero */
    return ERROR_SUCCESS;

error:
    err = GetLastError();
    if ((*entry)->control_mutex)
        CloseHandle((*entry)->control_mutex);
    if ((*entry)->overlapped_event)
        CloseHandle((*entry)->overlapped_event);
    free(*entry);
    return err;
}

static void free_process_entry(struct process_entry *entry)
{
    CloseHandle(entry->process);
    CloseHandle(entry->control_mutex);
    CloseHandle(entry->control_pipe);
    CloseHandle(entry->overlapped_event);
    free(entry);
}

DWORD service_create(LPCWSTR name, struct service_entry **entry)
{
    *entry = calloc(1, sizeof(**entry));
    if (!*entry)
        return ERROR_NOT_ENOUGH_SERVER_MEMORY;
    (*entry)->name = wcsdup(name);
    list_init(&(*entry)->handles);
    if (!(*entry)->name)
    {
        free(*entry);
        return ERROR_NOT_ENOUGH_SERVER_MEMORY;
    }
    (*entry)->status_changed_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!(*entry)->status_changed_event)
    {
        free((*entry)->name);
        free(*entry);
        return GetLastError();
    }
    (*entry)->ref_count = 1;
    (*entry)->status.dwCurrentState = SERVICE_STOPPED;
    (*entry)->status.dwWin32ExitCode = ERROR_SERVICE_NEVER_STARTED;
    (*entry)->preshutdown_timeout = default_preshutdown_timeout;
    /* all other fields are zero */
    return ERROR_SUCCESS;
}

void free_service_entry(struct service_entry *entry)
{
    assert(list_empty(&entry->handles));
    CloseHandle(entry->status_changed_event);
    free(entry->name);
    free(entry->config.lpBinaryPathName);
    free(entry->config.lpDependencies);
    free(entry->config.lpLoadOrderGroup);
    free(entry->config.lpServiceStartName);
    free(entry->config.lpDisplayName);
    free(entry->description);
    free(entry->dependOnServices);
    free(entry->dependOnGroups);
    free(entry->security);
    free(entry->reboot_msg);
    free(entry->failure_command);
    free(entry->failure_actions);
    if (entry->process) release_process(entry->process);
    free(entry);
}

/* The "FailureActions" value, as Windows writes it: a SERVICE_FAILURE_ACTIONS header of five 32-bit fields (reset
 * period, two unused pointer slots, the number of actions, the offset of the actions from the start of the value),
 * then the SC_ACTIONs. A value that does not fit is ignored, and so are the actions of an unknown type. */
#define FAILURE_ACTIONS_HEADER 20

static void load_failure_actions(HKEY hKey, struct service_entry *entry)
{
    DWORD type, size = 0, count, offset, i;
    BYTE *data;

    if (load_reg_string(hKey, L"RebootMessage", TRUE, &entry->reboot_msg)) entry->reboot_msg = NULL;
    if (load_reg_string(hKey, L"FailureCommand", TRUE, &entry->failure_command)) entry->failure_command = NULL;

    if (RegQueryValueExW(hKey, L"FailureActions", NULL, &type, NULL, &size) || type != REG_BINARY ||
        size < FAILURE_ACTIONS_HEADER || size > 0x10000) return;
    if (!(data = malloc(size))) return;
    if (!RegQueryValueExW(hKey, L"FailureActions", NULL, &type, data, &size) && size >= FAILURE_ACTIONS_HEADER)
    {
        memcpy(&count, data + 12, sizeof(count));
        memcpy(&offset, data + 16, sizeof(offset));
        if (count && offset >= FAILURE_ACTIONS_HEADER && offset <= size &&
            count <= (size - offset) / sizeof(SC_ACTION) && (entry->failure_actions = malloc(count * sizeof(SC_ACTION))))
        {
            memcpy(entry->failure_actions, data + offset, count * sizeof(SC_ACTION));
            entry->failure_actions_count = count;
            for (i = 0; i < count; i++)
                if (entry->failure_actions[i].Type > SC_ACTION_RUN_COMMAND)
                    entry->failure_actions[i].Type = SC_ACTION_NONE;
        }
        if (entry->failure_actions_count || !count) memcpy(&entry->failure_reset_period, data, sizeof(DWORD));
    }
    free(data);
}

static DWORD save_failure_actions(HKEY hKey, const struct service_entry *entry)
{
    DWORD err, size, header[5];
    BYTE *data;

    if (!entry->failure_actions_count && !entry->failure_reset_period)
    {
        err = RegDeleteValueW(hKey, L"FailureActions");
        return err == ERROR_FILE_NOT_FOUND ? ERROR_SUCCESS : err;
    }
    if (entry->failure_actions_count > MAX_FAILURE_ACTIONS) return ERROR_INVALID_PARAMETER;
    size = FAILURE_ACTIONS_HEADER + entry->failure_actions_count * sizeof(SC_ACTION);
    if (!(data = malloc(size))) return ERROR_NOT_ENOUGH_MEMORY;
    header[0] = entry->failure_reset_period;
    header[1] = header[2] = 0;
    header[3] = entry->failure_actions_count;
    header[4] = entry->failure_actions_count ? FAILURE_ACTIONS_HEADER : 0;
    memcpy(data, header, sizeof(header));
    if (entry->failure_actions_count)
        memcpy(data + FAILURE_ACTIONS_HEADER, entry->failure_actions, entry->failure_actions_count * sizeof(SC_ACTION));
    err = RegSetValueExW(hKey, L"FailureActions", 0, REG_BINARY, data, size);
    free(data);
    return err;
}

static BOOL is_privileged_sid(PSID sid)
{
    return IsWellKnownSid(sid, WinLocalSystemSid) || IsWellKnownSid(sid, WinBuiltinAdministratorsSid);
}

/* B333: whether a service's "Security" subkey may decide who uses the service: SYSTEM or Administrators own it, and
 * nobody else may change it. The right to create subkeys on a service's key, or to write to one of its other subkeys,
 * is not the right to change the service. */
static BOOL security_key_trusted(HKEY key)
{
    static const ACCESS_MASK change = KEY_SET_VALUE | KEY_CREATE_SUB_KEY | KEY_CREATE_LINK | DELETE | WRITE_DAC |
                                      WRITE_OWNER | GENERIC_WRITE | GENERIC_ALL | MAXIMUM_ALLOWED;
    SECURITY_INFORMATION info = OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION;
    BOOL present, defaulted, ret = FALSE;
    SECURITY_DESCRIPTOR *sd = NULL;
    ACCESS_ALLOWED_ACE *ace;
    DWORD i, size = 0;
    ACL *dacl = NULL;
    PSID owner = NULL;

    if (!__wine_elevation_enforced()) return TRUE;  /* no access checks */
    if (RegGetKeySecurity(key, info, NULL, &size) != ERROR_INSUFFICIENT_BUFFER || !(sd = malloc(size))) return FALSE;
    if (RegGetKeySecurity(key, info, sd, &size)) goto done;
    if (!GetSecurityDescriptorOwner(sd, &owner, &defaulted) || !owner || !is_privileged_sid(owner)) goto done;
    if (!GetSecurityDescriptorDacl(sd, &present, &dacl, &defaulted) || !present || !dacl) goto done;
    for (i = 0; i < dacl->AceCount; i++)
    {
        if (!GetAce(dacl, i, (void **)&ace)) goto done;
        if ((ace->Header.AceFlags & INHERIT_ONLY_ACE) || ace->Header.AceType == ACCESS_DENIED_ACE_TYPE) continue;
        /* any other kind of entry is none that Windows or we put there */
        if (ace->Header.AceType != ACCESS_ALLOWED_ACE_TYPE) goto done;
        if ((ace->Mask & change) && !is_privileged_sid(&ace->SidStart)) goto done;
    }
    ret = TRUE;
done:
    free(sd);
    return ret;
}

/* The subkey "Security" of a service's key, whose value "Security" is the service's descriptor, as on Windows. A link in
 * its place is not followed, for a creation either. */
DWORD open_service_security_key(HKEY service_key, BOOL create, HKEY *ret)
{
    DWORD err, access = KEY_QUERY_VALUE | READ_CONTROL;
    HKEY key;

    if (create) err = RegCreateKeyExW(service_key, L"Security", 0, NULL, REG_OPTION_OPEN_LINK, access | KEY_SET_VALUE,
                                      NULL, &key, NULL);
    else err = RegOpenKeyExW(service_key, L"Security", REG_OPTION_OPEN_LINK, access, &key);
    if (err) return err;
    if (!security_key_trusted(key))
    {
        RegCloseKey(key);
        return ERROR_INVALID_OWNER;
    }
    *ret = key;
    return ERROR_SUCCESS;
}

static BOOL sid_in_buffer(const BYTE *data, DWORD size, DWORD offset)
{
    const SID *sid = (const SID *)(data + offset);

    return offset >= sizeof(SECURITY_DESCRIPTOR_RELATIVE) && offset <= size &&
           size - offset >= offsetof(SID, SubAuthority[0]) && sid->Revision == SID_REVISION &&
           sid->SubAuthorityCount <= SID_MAX_SUB_AUTHORITIES &&
           size - offset >= offsetof(SID, SubAuthority[sid->SubAuthorityCount]);
}

static BOOL acl_in_buffer(const BYTE *data, DWORD size, DWORD offset)
{
    const ACL *acl = (const ACL *)(data + offset);

    return offset >= sizeof(SECURITY_DESCRIPTOR_RELATIVE) && offset <= size && size - offset >= sizeof(*acl) &&
           acl->AclSize >= sizeof(*acl) && acl->AclSize <= size - offset && IsValidAcl((ACL *)acl);
}

/* Whether a stored descriptor can be used: self-relative, all of it inside the value, with an owner, a group and a DACL
 * (every one that Windows stores has them). One without a DACL would let everybody do everything. */
static BOOL valid_service_descriptor(const BYTE *data, DWORD size)
{
    const SECURITY_DESCRIPTOR_RELATIVE *sd = (const SECURITY_DESCRIPTOR_RELATIVE *)data;

    return size >= sizeof(*sd) && sd->Revision == SECURITY_DESCRIPTOR_REVISION &&
           (sd->Control & (SE_SELF_RELATIVE | SE_DACL_PRESENT)) == (SE_SELF_RELATIVE | SE_DACL_PRESENT) &&
           sid_in_buffer(data, size, sd->Owner) && sid_in_buffer(data, size, sd->Group) &&
           acl_in_buffer(data, size, sd->Dacl) &&
           (!(sd->Control & SE_SACL_PRESENT) || !sd->Sacl || acl_in_buffer(data, size, sd->Sacl));
}

/* the per-service security descriptor; the native default applies if there is none, or none that can be used */
static void load_service_security(HKEY hKey, struct service_entry *entry)
{
    DWORD err, type, size = 0;
    BYTE *sd = NULL;
    HKEY key;

    entry->security_error = 0;
    if ((err = open_service_security_key(hKey, FALSE, &key)))
    {
        if (err != ERROR_FILE_NOT_FOUND) entry->security_error = err;
        return;
    }
    if (!RegQueryValueExW(key, L"Security", NULL, &type, NULL, &size))
    {
        if (type == REG_BINARY && size && (sd = malloc(size)) &&
            !RegQueryValueExW(key, L"Security", NULL, &type, sd, &size) && type == REG_BINARY &&
            valid_service_descriptor(sd, size))
        {
            entry->security = sd;
            entry->security_size = size;
        }
        else
        {
            entry->security_error = ERROR_INVALID_SECURITY_DESCR;
            free(sd);
        }
    }
    RegCloseKey(key);
}

/* Once for each service: its descriptor is read again whenever the service is opened, and whoever may make keys below
 * the service's could fill the log otherwise. */
static void report_service_security(struct service_entry *entry)
{
    if (!entry->security_error || entry->security_reported) return;
    entry->security_reported = TRUE;
    WINE_ERR("%s: security descriptor not used, error %lu\n", wine_dbgstr_w(entry->name), entry->security_error);
}

/* Read the descriptor of a service again: somebody may have written it to the registry since the service was loaded, an
 * installer, or wine.inf when the machine is updated while session 0 runs. */
void service_reload_security(struct service_entry *entry)
{
    struct service_entry fresh = { .name = entry->name };
    HKEY key;

    service_lock(entry);  /* svcctl_SetServiceObjectSecurity writes under it */
    if (!RegOpenKeyExW(entry->db->root_key, entry->name, 0, KEY_READ, &key))
    {
        load_service_security(key, &fresh);
        RegCloseKey(key);
        free(entry->security);
        entry->security = fresh.security;
        entry->security_size = fresh.security_size;
        entry->security_error = fresh.security_error;
        report_service_security(entry);
    }
    service_unlock(entry);
}

/* B333: the descriptor used to be a value of the service's key itself. Windows does not look there, and neither do
 * we: say so once, when the services are loaded. */
static void report_misplaced_security(struct scmdatabase *db, const WCHAR *name)
{
    if (!forward_mode && !RegGetValueW(db->root_key, name, L"Security", RRF_RT_ANY, NULL, NULL, NULL))
        WINE_ERR("%s: the value Security of the service's key is not used, its place is the subkey Security\n",
                 wine_dbgstr_w(name));
}

/* WineExplorer T5.4: the service's WexSessionService value (is_session_service); a value of another type or
 * another number is reported and leaves the default */
static void load_session_service(HKEY hKey, struct service_entry *entry)
{
    DWORD type, value, size = sizeof(value);

    entry->session_service = SESSION_SERVICE_DEFAULT;
    if (RegQueryValueExW(hKey, L"WexSessionService", NULL, &type, (BYTE *)&value, &size)) return;
    if (type == REG_DWORD && size == sizeof(value) && value <= 1)
        entry->session_service = value ? SESSION_SERVICE_EVERY_SESSION : SESSION_SERVICE_SESSION0;
    else
        WINE_WARN("%s: WexSessionService is not 0 or 1, ignored\n", wine_dbgstr_w(entry->name));
}

/* WineExplorer: a service that means something only in session 0 (Local Accounts: its pipes are the bridge's and its helper
 * is the machine's) has WexStartInSession0Only (REG_DWORD) 1: it is auto-started there and nowhere else, so a plain prefix
 * and a session without session 0 do not run a copy of their own. It can still be started on demand. */
static void load_session0_start_only(HKEY hKey, struct service_entry *entry)
{
    DWORD type, value, size = sizeof(value);

    entry->session0_start_only = FALSE;
    if (!RegQueryValueExW(hKey, L"WexStartInSession0Only", NULL, &type, (BYTE *)&value, &size) &&
        type == REG_DWORD && size == sizeof(value))
        entry->session0_start_only = value != 0;
}

static DWORD load_service_config(HKEY hKey, struct service_entry *entry)
{
    DWORD err, value = 0;
    WCHAR *wptr;

    if ((err = load_reg_string(hKey, L"ImagePath",   TRUE, &entry->config.lpBinaryPathName))) return err;
    if ((err = load_reg_string(hKey, L"Group", FALSE, &entry->config.lpLoadOrderGroup))) return err;
    if ((err = load_reg_string(hKey, L"ObjectName",  TRUE, &entry->config.lpServiceStartName))) return err;
    if ((err = load_reg_string(hKey, L"DisplayName", FALSE, &entry->config.lpDisplayName))) return err;
    if ((err = load_reg_string(hKey, L"Description",  FALSE, &entry->description))) return err;
    if ((err = load_reg_multisz(hKey, L"DependOnService", TRUE, &entry->dependOnServices))) return err;
    if ((err = load_reg_multisz(hKey, L"DependOnGroup", FALSE, &entry->dependOnGroups))) return err;
    if ((err = load_reg_dword(hKey, L"Type",  &entry->config.dwServiceType))) return err;
    if ((err = load_reg_dword(hKey, L"Start", &entry->config.dwStartType))) return err;
    if ((err = load_reg_dword(hKey, L"ErrorControl", &entry->config.dwErrorControl))) return err;
    if ((err = load_reg_dword(hKey, L"Tag", &entry->config.dwTagId))) return err;
    if ((err = load_reg_dword(hKey, L"PreshutdownTimeout", &entry->preshutdown_timeout))) return err;

    load_service_security(hKey, entry);
    load_failure_actions(hKey, entry);
    if (load_reg_dword(hKey, L"WOW64", &value) == 0 && value == 1)
        entry->is_wow64 = TRUE;
    if (load_reg_dword(hKey, L"DelayedAutoStart", &value) == 0 && value == 1)
        entry->delayed_autostart = TRUE;
    if (load_reg_dword(hKey, L"ServiceSidType", &value) == 0 &&
        (value == SERVICE_SID_TYPE_UNRESTRICTED || value == SERVICE_SID_TYPE_RESTRICTED))
        entry->sid_type = value;
    if (load_reg_dword(hKey, L"LaunchProtected", &value) == 0 && value <= SERVICE_LAUNCH_PROTECTED_ANTIMALWARE_LIGHT)
        entry->launch_protected = value;
    load_session_service(hKey, entry);
    load_session0_start_only(hKey, entry);

    WINE_TRACE("Image path           = %s\n", wine_dbgstr_w(entry->config.lpBinaryPathName) );
    WINE_TRACE("Group                = %s\n", wine_dbgstr_w(entry->config.lpLoadOrderGroup) );
    WINE_TRACE("Service account name = %s\n", wine_dbgstr_w(entry->config.lpServiceStartName) );
    WINE_TRACE("Display name         = %s\n", wine_dbgstr_w(entry->config.lpDisplayName) );
    WINE_TRACE("Service dependencies : %s\n", entry->dependOnServices[0] ? "" : "(none)");
    for (wptr = entry->dependOnServices; *wptr; wptr += lstrlenW(wptr) + 1)
        WINE_TRACE("    * %s\n", wine_dbgstr_w(wptr));
    WINE_TRACE("Group dependencies   : %s\n", entry->dependOnGroups[0] ? "" : "(none)");
    for (wptr = entry->dependOnGroups; *wptr; wptr += lstrlenW(wptr) + 1)
        WINE_TRACE("    * %s\n", wine_dbgstr_w(wptr));

    return ERROR_SUCCESS;
}

static DWORD reg_set_string_value(HKEY hKey, LPCWSTR value_name, LPCWSTR string, BOOL expand)
{
    if (!string)
    {
        DWORD err;
        err = RegDeleteValueW(hKey, value_name);
        if (err != ERROR_FILE_NOT_FOUND)
            return err;

        return ERROR_SUCCESS;
    }

    return RegSetValueExW(hKey, value_name, 0, expand ? REG_EXPAND_SZ : REG_SZ,
            (const BYTE*)string, sizeof(WCHAR)*(lstrlenW(string) + 1));
}

static DWORD reg_set_multisz_value(HKEY hKey, LPCWSTR value_name, LPCWSTR string)
{
    const WCHAR *ptr;

    if (!string)
    {
        DWORD err;
        err = RegDeleteValueW(hKey, value_name);
        if (err != ERROR_FILE_NOT_FOUND)
            return err;

        return ERROR_SUCCESS;
    }

    ptr = string;
    while (*ptr) ptr += lstrlenW(ptr) + 1;
    return RegSetValueExW(hKey, value_name, 0, REG_MULTI_SZ, (const BYTE*)string, sizeof(WCHAR)*(ptr - string + 1));
}

static DWORD reg_set_dword_value(HKEY hKey, LPCWSTR value_name, DWORD val)
{
    return RegSetValueExW(hKey, value_name, 0, REG_DWORD, (const BYTE *)&val, sizeof(val));
}

DWORD save_service_config(struct service_entry *entry)
{
    DWORD err;
    HKEY hKey = NULL;

    /* F1: a session that forwards never writes a service's configuration: session 0's service manager does, as the
     * caller (rpc.c sends every configuration call there). A write from here would land in session 0's machine
     * registry as this session's system role. */
    if (forward_mode)
    {
        WINE_ERR("%s: configuration not saved here, session 0's service manager keeps it\n",
                 wine_dbgstr_w(entry->name));
        return ERROR_ACCESS_DENIED;
    }

    err = RegCreateKeyW(entry->db->root_key, entry->name, &hKey);
    if (err != ERROR_SUCCESS)
        goto cleanup;

    if ((err = reg_set_string_value(hKey, L"DisplayName", entry->config.lpDisplayName, FALSE))) goto cleanup;
    if ((err = reg_set_string_value(hKey, L"ImagePath", entry->config.lpBinaryPathName, TRUE))) goto cleanup;
    if ((err = reg_set_string_value(hKey, L"Group", entry->config.lpLoadOrderGroup, FALSE))) goto cleanup;
    if ((err = reg_set_string_value(hKey, L"ObjectName", entry->config.lpServiceStartName, FALSE))) goto cleanup;
    if ((err = reg_set_string_value(hKey, L"Description", entry->description, FALSE))) goto cleanup;
    if ((err = reg_set_multisz_value(hKey, L"DependOnService", entry->dependOnServices))) goto cleanup;
    if ((err = reg_set_multisz_value(hKey, L"DependOnGroup", entry->dependOnGroups))) goto cleanup;
    if ((err = reg_set_dword_value(hKey, L"Start", entry->config.dwStartType))) goto cleanup;
    if ((err = reg_set_dword_value(hKey, L"ErrorControl", entry->config.dwErrorControl))) goto cleanup;
    if ((err = reg_set_dword_value(hKey, L"Type", entry->config.dwServiceType))) goto cleanup;
    if ((err = reg_set_dword_value(hKey, L"PreshutdownTimeout", entry->preshutdown_timeout))) goto cleanup;
    if ((err = reg_set_string_value(hKey, L"RebootMessage", entry->reboot_msg, FALSE))) goto cleanup;
    if ((err = reg_set_string_value(hKey, L"FailureCommand", entry->failure_command, FALSE))) goto cleanup;
    if ((err = save_failure_actions(hKey, entry))) goto cleanup;

    if (entry->delayed_autostart)
        err = reg_set_dword_value(hKey, L"DelayedAutoStart", entry->delayed_autostart);
    else
        err = RegDeleteValueW(hKey, L"DelayedAutoStart");
    if (err != 0 && err != ERROR_FILE_NOT_FOUND)
        goto cleanup;

    if (entry->sid_type)
        err = reg_set_dword_value(hKey, L"ServiceSidType", entry->sid_type);
    else
        err = RegDeleteValueW(hKey, L"ServiceSidType");
    if (err != 0 && err != ERROR_FILE_NOT_FOUND)
        goto cleanup;

    if (entry->launch_protected)
        err = reg_set_dword_value(hKey, L"LaunchProtected", entry->launch_protected);
    else
        err = RegDeleteValueW(hKey, L"LaunchProtected");
    if (err != 0 && err != ERROR_FILE_NOT_FOUND)
        goto cleanup;

    if (entry->is_wow64)
    {
        if ((err = reg_set_dword_value(hKey, L"WOW64", TRUE))) goto cleanup;
    }

    if (entry->config.dwTagId)
        err = reg_set_dword_value(hKey, L"Tag", entry->config.dwTagId);
    else
        err = RegDeleteValueW(hKey, L"Tag");

    if (err != 0 && err != ERROR_FILE_NOT_FOUND)
        goto cleanup;

    err = ERROR_SUCCESS;
cleanup:
    RegCloseKey(hKey);
    return err;
}

static void scmdatabase_add_process(struct scmdatabase *db, struct process_entry *process)
{
    process->db = db;
    list_add_tail(&db->processes, &process->entry);
}

static void scmdatabase_remove_process(struct scmdatabase *db, struct process_entry *process)
{
    list_remove(&process->entry);
    process->entry.next = process->entry.prev = NULL;
}

DWORD scmdatabase_add_service(struct scmdatabase *db, struct service_entry *service)
{
    int err;
    service->db = db;
    if ((err = save_service_config(service)) != ERROR_SUCCESS)
    {
        WINE_ERR("Couldn't store service configuration: error %u\n", err);
        return ERROR_GEN_FAILURE;
    }

    list_add_tail(&db->services, &service->entry);
    return ERROR_SUCCESS;
}

/* Delete a service's key and all below it. A registry link there is deleted itself: RegDeleteTreeW deletes what it leads
 * to, as on Windows, and this program is SYSTEM. */
static DWORD delete_key_tree(HKEY parent, const WCHAR *name)
{
    WCHAR subkey[256];
    DWORD index = 0, size, err;
    HKEY key;

    if ((err = RegOpenKeyExW(parent, name, REG_OPTION_OPEN_LINK, KEY_ENUMERATE_SUB_KEYS | DELETE, &key))) return err;
    for (;;)
    {
        size = ARRAY_SIZE(subkey);
        if (RegEnumKeyExW(key, index, subkey, &size, NULL, NULL, NULL, NULL)) break;
        if (delete_key_tree(key, subkey)) index++;  /* it stays, and so does this key */
    }
    err = RtlNtStatusToDosError(NtDeleteKey(key));
    RegCloseKey(key);
    return err;
}

static void scmdatabase_remove_service(struct scmdatabase *db, struct service_entry *service)
{
    DWORD err;

    /* F1: a forwarding session's DeleteService went to session 0, which removes the key */
    if (!forward_mode && (err = delete_key_tree(db->root_key, service->name)) && err != ERROR_FILE_NOT_FOUND)
        WINE_ERR("%s: the key was not deleted completely, error %lu\n", wine_dbgstr_w(service->name), err);
    list_remove(&service->entry);
    service->entry.next = service->entry.prev = NULL;
}

static BOOL always_started(const struct service_entry *service);
static void service_process_ended(struct service_entry *service);

static int __cdecl compare_service(const void *a, const void *b)
{
    struct service_entry *service_a = *(struct service_entry **)a;
    struct service_entry *service_b = *(struct service_entry **)b;
    /* the services that always run (always_started: SamSs, a demand-start service) before the auto-start ones,
     * whose start-up may need them (B44) */
    if (always_started(service_a) != always_started(service_b))
        return always_started(service_a) ? -1 : 1;
    if (service_a->config.dwStartType != service_b->config.dwStartType)
        return service_a->config.dwStartType - service_b->config.dwStartType;
    return service_a->config.dwTagId - service_b->config.dwTagId;
}

static PTP_CLEANUP_GROUP delayed_autostart_cleanup;

struct delayed_autostart_params
{
    unsigned int count;
    struct service_entry **services;
};

static void CALLBACK delayed_autostart_cancel_callback(void *object, void *userdata)
{
    struct delayed_autostart_params *params = object;
    while(params->count--)
        release_service(params->services[params->count]);
    free(params->services);
    free(params);
}

static void CALLBACK delayed_autostart_callback(TP_CALLBACK_INSTANCE *instance, void *context,
                                                TP_TIMER *timer)
{
    struct delayed_autostart_params *params = context;
    struct service_entry *service;
    unsigned int i;
    DWORD err;

    for (i = 0; i < params->count; i++)
    {
        service = params->services[i];
        if (service->status.dwCurrentState == SERVICE_STOPPED)
        {
            TRACE("Starting delayed auto-start service %s\n", debugstr_w(service->name));
            err = service_start(service, 0, NULL, START_CHECKED | START_WAIT_STATUS);
            if (err != ERROR_SUCCESS && err != ERROR_SERVICE_ALREADY_RUNNING && err != ERROR_SHUTDOWN_IN_PROGRESS)
                FIXME("Delayed auto-start service %s failed to start: %ld\n",
                      wine_dbgstr_w(service->name), err);
        }
        release_service(service);
    }

    free(params->services);
    free(params);
    CloseThreadpoolTimer(timer);
}

static BOOL schedule_delayed_autostart(struct service_entry **services, unsigned int count)
{
    struct delayed_autostart_params *params;
    TP_CALLBACK_ENVIRON environment;
    LARGE_INTEGER timestamp;
    TP_TIMER *timer;
    FILETIME ft;

    if (!(delayed_autostart_cleanup = CreateThreadpoolCleanupGroup()))
    {
        ERR("CreateThreadpoolCleanupGroup failed with error %lu\n", GetLastError());
        return FALSE;
    }

    if (!(params = malloc(sizeof(*params)))) return FALSE;
    params->count = count;
    params->services = services;

    memset(&environment, 0, sizeof(environment));
    environment.Version = 1;
    environment.CleanupGroup = delayed_autostart_cleanup;
    environment.CleanupGroupCancelCallback = delayed_autostart_cancel_callback;

    timestamp.QuadPart = (ULONGLONG)autostart_delay * -10000;
    ft.dwLowDateTime   = timestamp.u.LowPart;
    ft.dwHighDateTime  = timestamp.u.HighPart;

    if (!(timer = CreateThreadpoolTimer(delayed_autostart_callback, params, &environment)))
    {
        ERR("CreateThreadpoolWait failed: %lu\n", GetLastError());
        free(params);
        return FALSE;
    }

    SetThreadpoolTimer(timer, &ft, 0, 0);
    return TRUE;
}

/* WineExplorer Safe Mode: in Safe Mode (SafeBoot\Option's OptionValue 1) only what SafeBoot\Minimal lists may
 * start, with Networking (2) what SafeBoot\Network lists: a service by its name or its load order group, as on
 * Windows. Without a list (a prefix older than the lists) nothing is held back. Checked where a service is asked
 * to start (automatic start, StartService's START_CHECKED), not for the internal Winedevice hosts that run the
 * drivers, which no list names. */
static HKEY safeboot_list;

static void load_safeboot_list(void)
{
    DWORD option = 0, size = sizeof(option), type;
    HKEY key;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"System\\CurrentControlSet\\Control\\SafeBoot\\Option", 0,
                      KEY_QUERY_VALUE, &key))
        return;
    if (RegQueryValueExW(key, L"OptionValue", NULL, &type, (BYTE *)&option, &size) || type != REG_DWORD)
        option = 0;
    RegCloseKey(key);
    if (option != 1 && option != 2) return;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, option == 2 ? L"System\\CurrentControlSet\\Control\\SafeBoot\\Network"
                      : L"System\\CurrentControlSet\\Control\\SafeBoot\\Minimal", 0, KEY_READ, &safeboot_list))
        WINE_WARN("Safe Mode %lu without a SafeBoot list; every service may start\n", option);
}

static BOOL safeboot_listed(const WCHAR *name)
{
    HKEY key;

    if (!name || !name[0] || RegOpenKeyExW(safeboot_list, name, 0, KEY_QUERY_VALUE, &key)) return FALSE;
    RegCloseKey(key);
    return TRUE;
}

static BOOL safeboot_allows(const struct service_entry *service)
{
    return !safeboot_list || safeboot_listed(service->name) || safeboot_listed(service->config.lpLoadOrderGroup);
}

static BOOL is_root_pnp_service(HDEVINFO set, const struct service_entry *service)
{
    SP_DEVINFO_DATA device = {sizeof(device)};
    WCHAR name[MAX_SERVICE_NAME];
    unsigned int i;

    for (i = 0; SetupDiEnumDeviceInfo(set, i, &device); ++i)
    {
        if (SetupDiGetDeviceRegistryPropertyW(set, &device, SPDRP_SERVICE, NULL,
                                              (BYTE *)name, sizeof(name), NULL)
                && !wcsicmp(name, service->name))
        {
            return TRUE;
        }
    }

    return FALSE;
}

/* WineExplorer system tier (B44): every session's service manager with the system role (session 0's and a user
 * session's, where SamSs is one of the session's own services) runs the Security Accounts Manager (lsass) from the
 * start, as Windows does: a standard user's program may not start a service at all (secur32's start_samss), so its
 * authentication packages would fail. */
static BOOL always_started(const struct service_entry *service)
{
    return system_role && !wcsicmp(service->name, L"SamSs");
}

static void scmdatabase_autostart_services(struct scmdatabase *db)
{
    struct service_entry **services_list;
    unsigned int i = 0;
    unsigned int size = 32;
    unsigned int delayed_cnt = 0;
    struct service_entry *service;
    HDEVINFO set;

    services_list = malloc(size * sizeof(services_list[0]));
    if (!services_list)
        return;

    if ((set = SetupDiGetClassDevsW( NULL, L"ROOT", NULL, DIGCF_ALLCLASSES )) == INVALID_HANDLE_VALUE)
        WINE_ERR("Failed to enumerate devices, error %#lx.\n", GetLastError());

    scmdatabase_lock(db);

    LIST_FOR_EACH_ENTRY(service, &db->services, struct service_entry, entry)
    {
        if (service->config.dwStartType == SERVICE_BOOT_START ||
            service->config.dwStartType == SERVICE_SYSTEM_START ||
            service->config.dwStartType == SERVICE_AUTO_START || always_started(service) ||
            (set != INVALID_HANDLE_VALUE && is_root_pnp_service(set, service)))
        {
            if (i+1 >= size)
            {
                struct service_entry **slist_new;
                size *= 2;
                slist_new = realloc(services_list, size * sizeof(services_list[0]));
                if (!slist_new)
                    break;
                services_list = slist_new;
            }
            services_list[i++] = grab_service(service);
        }
    }
    size = i;

    scmdatabase_unlock(db);
    qsort(services_list, size, sizeof(services_list[0]), compare_service);

    for (i = 0; i < size; i++)
    {
        DWORD err;
        service = services_list[i];
        if (!safeboot_allows(service))
        {
            TRACE("not starting %s in Safe Mode\n", wine_dbgstr_w(service->name));
            release_service(service);
            continue;
        }
        if (service->session0_start_only && !in_session0)
        {
            TRACE("%s is started in session 0 only\n", wine_dbgstr_w(service->name));
            release_service(service);
            continue;
        }
        if (service_is_session0s(service))
        {
            TRACE("%s is session 0's\n", wine_dbgstr_w(service->name));
            release_service(service);
            continue;
        }
        if (service->delayed_autostart)
        {
            TRACE("delayed starting %s\n", wine_dbgstr_w(service->name));
            services_list[delayed_cnt++] = service;
            continue;
        }
        /* (one of the services before it can have started it) */
        err = service_start(service, 0, NULL, START_WAIT_STATUS);
        if (err != ERROR_SUCCESS && err != ERROR_SERVICE_ALREADY_RUNNING)
            WINE_FIXME("Auto-start service %s failed to start: %ld\n",
                       wine_dbgstr_w(service->name), err);
        release_service(service);
    }

    if (!delayed_cnt || !schedule_delayed_autostart(services_list, delayed_cnt))
        free(services_list);
    SetupDiDestroyDeviceInfoList(set);
}

static void scmdatabase_wait_terminate(struct scmdatabase *db)
{
    struct list pending = LIST_INIT(pending);
    void *ptr;

    scmdatabase_lock(db);
    list_move_tail(&pending, &db->processes);
    while ((ptr = list_head(&pending)))
    {
        struct process_entry *process = grab_process(LIST_ENTRY(ptr, struct process_entry, entry));

        process_terminate(process);
        scmdatabase_unlock(db);
        WaitForSingleObject(process->process, INFINITE);
        scmdatabase_lock(db);

        list_remove(&process->entry);
        list_add_tail(&db->processes, &process->entry);
        release_process(process);
    }
    scmdatabase_unlock(db);
}

BOOL validate_service_name(LPCWSTR name)
{
    return (name && name[0] && !wcschr(name, '/') && !wcschr(name, '\\'));
}

BOOL validate_service_config(struct service_entry *entry)
{
    if (entry->config.dwServiceType & SERVICE_WIN32 && (entry->config.lpBinaryPathName == NULL || !entry->config.lpBinaryPathName[0]))
    {
        WINE_ERR("Service %s is Win32 but has no image path set\n", wine_dbgstr_w(entry->name));
        return FALSE;
    }

    switch (entry->config.dwServiceType)
    {
    case SERVICE_KERNEL_DRIVER:
    case SERVICE_FILE_SYSTEM_DRIVER:
    case SERVICE_WIN32_OWN_PROCESS:
    case SERVICE_WIN32_SHARE_PROCESS:
        /* No problem */
        break;
    case SERVICE_WIN32_OWN_PROCESS | SERVICE_INTERACTIVE_PROCESS:
    case SERVICE_WIN32_SHARE_PROCESS | SERVICE_INTERACTIVE_PROCESS:
        /* These can be only run as LocalSystem */
        if (entry->config.lpServiceStartName &&
            wcsicmp(entry->config.lpServiceStartName, L"LocalSystem") != 0 &&
            wcsicmp(entry->config.lpServiceStartName, L".\\LocalSystem") != 0)
        {
            WINE_ERR("Service %s is interactive but has the disallowed account name %s\n",
                     wine_dbgstr_w(entry->name), wine_dbgstr_w(entry->config.lpServiceStartName));
            return FALSE;
        }
        break;
    default:
        WINE_ERR("Service %s has an unknown service type (0x%lx)\n", wine_dbgstr_w(entry->name), entry->config.dwServiceType);
        return FALSE;
    }

    /* StartType can only be a single value (if several values are mixed the result is probably not what was intended) */
    if (entry->config.dwStartType > SERVICE_DISABLED)
    {
        WINE_ERR("Service %s has an unknown start type\n", wine_dbgstr_w(entry->name));
        return FALSE;
    }

    /* SERVICE_BOOT_START and SERVICE_SYSTEM_START are only allowed for driver services */
    if (((entry->config.dwStartType == SERVICE_BOOT_START) || (entry->config.dwStartType == SERVICE_SYSTEM_START)) &&
        ((entry->config.dwServiceType & SERVICE_WIN32_OWN_PROCESS) || (entry->config.dwServiceType & SERVICE_WIN32_SHARE_PROCESS)))
    {
        WINE_ERR("Service %s - SERVICE_BOOT_START and SERVICE_SYSTEM_START are only allowed for driver services\n", wine_dbgstr_w(entry->name));
        return FALSE;
    }

    if (entry->config.lpServiceStartName == NULL)
        entry->config.lpServiceStartName = wcsdup(L"LocalSystem");

    return TRUE;
}


struct service_entry *scmdatabase_find_service(struct scmdatabase *db, LPCWSTR name)
{
    struct service_entry *service;

    LIST_FOR_EACH_ENTRY(service, &db->services, struct service_entry, entry)
    {
        if (wcsicmp(name, service->name) == 0)
            return service;
    }

    return NULL;
}

struct service_entry *scmdatabase_find_service_by_displayname(struct scmdatabase *db, LPCWSTR name)
{
    struct service_entry *service;

    LIST_FOR_EACH_ENTRY(service, &db->services, struct service_entry, entry)
    {
        if (service->config.lpDisplayName && wcsicmp(name, service->config.lpDisplayName) == 0)
            return service;
    }

    return NULL;
}

struct process_entry *grab_process(struct process_entry *process)
{
    if (process)
        InterlockedIncrement(&process->ref_count);
    return process;
}

void release_process(struct process_entry *process)
{
    struct scmdatabase *db = process->db;

    scmdatabase_lock(db);
    if (InterlockedDecrement(&process->ref_count) == 0)
    {
        scmdatabase_remove_process(db, process);
        free_process_entry(process);
    }
    scmdatabase_unlock(db);
}

struct service_entry *grab_service(struct service_entry *service)
{
    if (service)
        InterlockedIncrement(&service->ref_count);
    return service;
}

void release_service(struct service_entry *service)
{
    struct scmdatabase *db = service->db;

    scmdatabase_lock(db);
    if (InterlockedDecrement(&service->ref_count) == 0 && is_marked_for_delete(service))
    {
        scmdatabase_remove_service(db, service);
        free_service_entry(service);
    }
    scmdatabase_unlock(db);
}

static DWORD scmdatabase_create(struct scmdatabase **db)
{
    DWORD err;

    *db = malloc(sizeof(**db));
    if (!*db)
        return ERROR_NOT_ENOUGH_SERVER_MEMORY;

    (*db)->starting = 0;
    (*db)->stopping = FALSE;
    list_init(&(*db)->processes);
    list_init(&(*db)->services);

    InitializeCriticalSectionEx(&(*db)->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO);
    (*db)->cs.DebugInfo->Spare[0] = (DWORD_PTR)(__FILE__ ": scmdatabase");

    err = RegCreateKeyExW(HKEY_LOCAL_MACHINE, L"System\\CurrentControlSet\\Services", 0, NULL,
                          REG_OPTION_NON_VOLATILE, MAXIMUM_ALLOWED, NULL,
                          &(*db)->root_key, NULL);
    if (err != ERROR_SUCCESS)
        free(*db);

    return err;
}

static void scmdatabase_destroy(struct scmdatabase *db)
{
    RegCloseKey(db->root_key);
    db->cs.DebugInfo->Spare[0] = 0;
    DeleteCriticalSection(&db->cs);
    free(db);
}

/* a service's entry as its key holds it (in a session that uses session 0, session 0's key: Services is not a
 * session-local key); ERROR_FILE_NOT_FOUND for a key that is not a valid service. The entry is not in the database. */
static DWORD load_one_service(struct scmdatabase *db, const WCHAR *name, struct service_entry **ret)
{
    struct service_entry *entry;
    HKEY hServiceKey;
    DWORD err;

    *ret = NULL;
    if ((err = service_create(name, &entry)) != ERROR_SUCCESS) return err;

    WINE_TRACE("Loading service %s\n", wine_dbgstr_w(name));
    err = RegOpenKeyExW(db->root_key, name, 0, KEY_READ, &hServiceKey);
    if (err == ERROR_SUCCESS)
    {
        err = load_service_config(hServiceKey, entry);
        RegCloseKey(hServiceKey);
    }

    if (err != ERROR_SUCCESS)
    {
        WINE_ERR("Error %ld reading registry key for service %s - skipping\n", err, wine_dbgstr_w(name));
        free_service_entry(entry);
        return ERROR_FILE_NOT_FOUND;
    }

    if (entry->config.dwServiceType == 0)
    {
        /* Maybe an application only wrote some configuration in the service key. Continue silently */
        WINE_TRACE("Even the service type not set for service %s - skipping\n", wine_dbgstr_w(name));
        free_service_entry(entry);
        return ERROR_FILE_NOT_FOUND;
    }

    if (!validate_service_config(entry))
    {
        WINE_ERR("Invalid configuration of service %s - skipping\n", wine_dbgstr_w(name));
        free_service_entry(entry);
        return ERROR_FILE_NOT_FOUND;
    }

    entry->status.dwServiceType = entry->config.dwServiceType;
    entry->db = db;
    *ret = entry;
    return ERROR_SUCCESS;
}

static DWORD scmdatabase_load_services(struct scmdatabase *db)
{
    DWORD err;
    int i;

    for (i = 0; TRUE; i++)
    {
        WCHAR szName[MAX_SERVICE_NAME];
        struct service_entry *entry;

        err = RegEnumKeyW(db->root_key, i, szName, MAX_SERVICE_NAME);
        if (err == ERROR_NO_MORE_ITEMS)
            break;

        if (err != 0)
        {
            WINE_ERR("Error %ld reading key %d name - skipping\n", err, i);
            continue;
        }

        err = load_one_service(db, szName, &entry);
        if (err == ERROR_FILE_NOT_FOUND) continue;
        if (err != ERROR_SUCCESS) break;

        report_misplaced_security(db, szName);
        report_service_security(entry);
        list_add_tail(&db->services, &entry->entry);
        release_service(entry);
    }
    return ERROR_SUCCESS;
}

/* F1: a session's own service (a driver, a built-in session service) that session 0's service manager has just made
 * for the caller: this session loads it from session 0's key, to run its instance here. With the database locked;
 * the entry returned holds a reference. */
DWORD scmdatabase_load_service(struct scmdatabase *db, const WCHAR *name, struct service_entry **ret)
{
    DWORD err;

    *ret = NULL;
    if (scmdatabase_find_service(db, name)) return ERROR_SERVICE_EXISTS;
    if ((err = load_one_service(db, name, ret))) return err == ERROR_FILE_NOT_FOUND ? ERROR_SERVICE_DOES_NOT_EXIST : err;
    list_add_tail(&db->services, &(*ret)->entry);
    report_service_security(*ret);
    return ERROR_SUCCESS;
}

/* F1: after session 0's service manager changed a session service's configuration or security for the caller, and
 * before an access check of this session's instance: take the configuration and the security descriptor from
 * session 0's key again, so that one descriptor (session 0's) governs both. The running state is kept. */
DWORD service_reload_config(struct service_entry *entry)
{
    struct service_entry *fresh;
    QUERY_SERVICE_CONFIGW config;
    DWORD err;

#define SWAP(field) do { void *tmp_ = (void *)entry->field; entry->field = fresh->field; fresh->field = tmp_; } while (0)
#define TAKE(field) (entry->field = fresh->field)

    if ((err = load_one_service(entry->db, entry->name, &fresh))) return err;
    service_lock(entry);
    config = entry->config;
    entry->config = fresh->config;
    fresh->config = config;
    SWAP(description);
    SWAP(dependOnServices);
    SWAP(dependOnGroups);
    SWAP(reboot_msg);
    SWAP(failure_command);
    SWAP(failure_actions);
    SWAP(security);
    TAKE(failure_actions_count);
    TAKE(failure_reset_period);
    TAKE(preshutdown_timeout);
    TAKE(is_wow64);
    TAKE(delayed_autostart);
    TAKE(sid_type);
    TAKE(launch_protected);
    TAKE(session_service);
    TAKE(session0_start_only);
    TAKE(security_size);
    TAKE(security_error);
    report_service_security(entry);
    if (entry->status.dwCurrentState == SERVICE_STOPPED) entry->status.dwServiceType = entry->config.dwServiceType;
    service_unlock(entry);
    free_service_entry(fresh);  /* now holding the old values */
    return ERROR_SUCCESS;

#undef SWAP
#undef TAKE
}

void scmdatabase_lock(struct scmdatabase *db)
{
    EnterCriticalSection(&db->cs);
}

void scmdatabase_unlock(struct scmdatabase *db)
{
    LeaveCriticalSection(&db->cs);
}

void service_lock(struct service_entry *service)
{
    EnterCriticalSection(&service->db->cs);
}

void service_unlock(struct service_entry *service)
{
    LeaveCriticalSection(&service->db->cs);
}

/* The name of the next service's pipe, valid under the database lock. Several services can be starting, so the service's
 * program gets it in its environment (SERVICE_PIPE_VARIABLE); the registry has the name of the latest one. */
static LPWSTR service_get_pipe_name(void)
{
    static WCHAR name[ARRAY_SIZE(L"\\\\.\\pipe\\net\\NtControlPipe") + 10]; /* lstrlenW("4294967295") */
    static DWORD service_current = 0;
    DWORD len, value = -1;
    LONG ret;
    DWORD type;

    len = sizeof(value);
    ret = RegQueryValueExW(service_current_key, NULL, NULL, &type,
        (BYTE *)&value, &len);
    if (ret == ERROR_SUCCESS && type == REG_DWORD)
        service_current = max(service_current, value + 1);
    RegSetValueExW(service_current_key, NULL, 0, REG_DWORD,
        (BYTE *)&service_current, sizeof(service_current));
    swprintf(name, ARRAY_SIZE(name), L"\\\\.\\pipe\\net\\NtControlPipe%u", service_current);
    service_current++;
    return name;
}

static DWORD get_service_binary_path(const struct service_entry *service_entry, WCHAR **path)
{
    DWORD size = ExpandEnvironmentStringsW(service_entry->config.lpBinaryPathName, NULL, 0);

    *path = malloc(size * sizeof(WCHAR));
    if (!*path)
        return ERROR_NOT_ENOUGH_SERVER_MEMORY;

    ExpandEnvironmentStringsW(service_entry->config.lpBinaryPathName, *path, size);

    /* if service image is configured to systemdir, redirect it to wow64 systemdir */
    if (service_entry->is_wow64 && !(service_entry->config.dwServiceType & (SERVICE_FILE_SYSTEM_DRIVER | SERVICE_KERNEL_DRIVER)))
    {
        WCHAR system_dir[MAX_PATH], *redirected;
        DWORD len;

        GetSystemDirectoryW( system_dir, MAX_PATH );
        len = lstrlenW( system_dir );

        if (wcsnicmp( system_dir, *path, len ))
            return ERROR_SUCCESS;

        GetSystemWow64DirectoryW( system_dir, MAX_PATH );

        redirected = malloc( (wcslen( *path ) + wcslen( system_dir )) * sizeof(WCHAR) );
        if (!redirected)
        {
            free( *path );
            return ERROR_NOT_ENOUGH_SERVER_MEMORY;
        }

        lstrcpyW( redirected, system_dir );
        lstrcatW( redirected, &(*path)[len] );
        free( *path );
        *path = redirected;
        TRACE("redirected to %s\n", debugstr_w(redirected));
    }

    return ERROR_SUCCESS;
}

static WCHAR *get_windir_path( const WCHAR *path )
{
    WCHAR buffer[MAX_PATH];
    int len = GetWindowsDirectoryW( buffer, MAX_PATH );
    int len2 = wcslen( path );
    WCHAR *ret = malloc( (len + len2 + 2) * sizeof(WCHAR) );
    swprintf( ret, len + len2 + 2, L"%s\\%s", buffer, path );
    return ret;
}

static BOOL get_binary_type(WCHAR *path, DWORD *type)
{
    BOOL ret = FALSE;
    WCHAR *str = NULL;

    if (!wcsnicmp( path, L"\\SystemRoot\\", 12 ))
    {
        path = str = get_windir_path( path + 12 );
    }
    else if (RtlDetermineDosPathNameType_U( path ) == RtlPathTypeRelative)
    {
        path = str = get_windir_path( path );
    }
    else if (!wcsncmp( path, L"\\??\\", 4 ))
        path = path + 4;

    ret = GetBinaryTypeW(path, type);
    free(str);
    return ret;
}

static DWORD get_winedevice_binary_path(struct service_entry *service_entry, WCHAR **path, BOOL *is_wow64)
{
    WCHAR system_dir[MAX_PATH];
    DWORD type;

    if (!is_win64)
        *is_wow64 = FALSE;
    else if (get_binary_type(*path, &type))
        *is_wow64 = (type == SCS_32BIT_BINARY);
    else
        *is_wow64 = service_entry->is_wow64;

    GetSystemDirectoryW(system_dir, MAX_PATH);
    free(*path);
    if (!(*path = malloc(wcslen(system_dir) * sizeof(WCHAR) + sizeof(L"\\winedevice.exe"))))
       return ERROR_NOT_ENOUGH_SERVER_MEMORY;

    lstrcpyW(*path, system_dir);
    lstrcatW(*path, L"\\winedevice.exe");
    return ERROR_SUCCESS;
}

static struct process_entry *get_winedevice_process(struct service_entry *service_entry, WCHAR *path, BOOL is_wow64)
{
    struct service_entry *winedevice_entry;

    if (!service_entry->config.lpLoadOrderGroup)
        return NULL;

    LIST_FOR_EACH_ENTRY(winedevice_entry, &service_entry->db->services, struct service_entry, entry)
    {
        if (winedevice_entry->status.dwCurrentState != SERVICE_START_PENDING &&
            winedevice_entry->status.dwCurrentState != SERVICE_RUNNING) continue;
        if (!winedevice_entry->process) continue;

        if (winedevice_entry->is_wow64 != is_wow64) continue;
        if (!winedevice_entry->config.lpBinaryPathName) continue;
        if (lstrcmpW(winedevice_entry->config.lpBinaryPathName, path)) continue;

        if (!winedevice_entry->config.lpLoadOrderGroup) continue;
        if (lstrcmpW(winedevice_entry->config.lpLoadOrderGroup, service_entry->config.lpLoadOrderGroup)) continue;

        return grab_process(winedevice_entry->process);
    }

    return NULL;
}

static DWORD add_winedevice_service(const struct service_entry *service, WCHAR *path, BOOL is_wow64,
                                    struct service_entry **entry)
{
    static WCHAR name[ARRAY_SIZE(L"Winedevice") + 10]; /* lstrlenW("4294967295") */
    WCHAR display[ARRAY_SIZE(L"Wine Driver Host ") + 10];
    static DWORD current = 0;
    struct scmdatabase *db = service->db;
    DWORD err;

    for (;;)
    {
        swprintf(name, ARRAY_SIZE(name), L"Winedevice%u", ++current);
        if (!scmdatabase_find_service(db, name)) break;
    }

    err = service_create(name, entry);
    if (err != ERROR_SUCCESS)
        return err;

    (*entry)->is_wow64                  = is_wow64;
    (*entry)->config.dwServiceType      = SERVICE_WIN32_OWN_PROCESS;
    (*entry)->config.dwStartType        = SERVICE_DEMAND_START;
    (*entry)->status.dwServiceType      = (*entry)->config.dwServiceType;

    if (!((*entry)->config.lpBinaryPathName = wcsdup(path)))
        goto error;
    if (!((*entry)->config.lpServiceStartName = wcsdup(L"LocalSystem")))
        goto error;
    swprintf(display, ARRAY_SIZE(display), L"Wine Driver Host %u", current);
    if (!((*entry)->config.lpDisplayName = wcsdup(display)))
        goto error;
    if (!((*entry)->description = wcsdup(L"Runs the device drivers of Wine and of Windows programs. Wine starts it when a driver is needed.")))
        goto error;
    if (service->config.lpLoadOrderGroup &&
        !((*entry)->config.lpLoadOrderGroup = wcsdup(service->config.lpLoadOrderGroup)))
        goto error;

    (*entry)->db = db;

    list_add_tail(&db->services, &(*entry)->entry);
    mark_for_delete(*entry);
    return ERROR_SUCCESS;

error:
    free_service_entry(*entry);
    return ERROR_NOT_ENOUGH_SERVER_MEMORY;
}

static BOOL create_service_environment(HANDLE token, void **block)
{
    WCHAR bootstrap[16];

    if (!CreateEnvironmentBlock(block, token, FALSE)) return FALSE;
    if (GetEnvironmentVariableW(L"WINEBOOTSTRAPMODE", bootstrap, ARRAY_SIZE(bootstrap)))
    {
        UNICODE_STRING name = RTL_CONSTANT_STRING(L"WINEBOOTSTRAPMODE"), value;

        RtlInitUnicodeString(&value, bootstrap);
        RtlSetEnvironmentVariable((WCHAR **)block, &name, &value);
    }
    /* WineExplorer: session 0's services trace with the channels session 0's unit was given (an administrator's
     * /etc/wineexplorer/session0.env); the block from the token has none */
    if (in_session0)
    {
        WCHAR debug[512];
        DWORD len = GetEnvironmentVariableW(L"WINEDEBUG", debug, ARRAY_SIZE(debug));

        if (len && len < ARRAY_SIZE(debug))
        {
            UNICODE_STRING name = RTL_CONSTANT_STRING(L"WINEDEBUG"), value;

            RtlInitUnicodeString(&value, debug);
            RtlSetEnvironmentVariable((WCHAR **)block, &name, &value);
        }
    }
    return TRUE;
}

/* BWO-10: start a launch-protected service's process at the level its LaunchProtected value names, through the
 * protection attribute of the process creation, as any protected creator does */
static BOOL create_protected_service_process(HANDLE token, WCHAR *path, void *environment, const STARTUPINFOW *si,
                                             DWORD launch_protected, PROCESS_INFORMATION *pi)
{
    static const DWORD levels[] =
    {
        0,
        PROTECTION_LEVEL_WINDOWS,           /* SERVICE_LAUNCH_PROTECTED_WINDOWS */
        PROTECTION_LEVEL_WINDOWS_LIGHT,     /* SERVICE_LAUNCH_PROTECTED_WINDOWS_LIGHT */
        PROTECTION_LEVEL_ANTIMALWARE_LIGHT, /* SERVICE_LAUNCH_PROTECTED_ANTIMALWARE_LIGHT */
    };
    const DWORD flags = CREATE_UNICODE_ENVIRONMENT | DETACHED_PROCESS | CREATE_PROTECTED_PROCESS |
                        EXTENDED_STARTUPINFO_PRESENT;
    STARTUPINFOEXW six;
    DWORD level, err;
    SIZE_T size = 0;
    BOOL r;

    if (!launch_protected || launch_protected >= ARRAY_SIZE(levels))
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    level = levels[launch_protected];

    memset(&six, 0, sizeof(six));
    six.StartupInfo = *si;
    six.StartupInfo.cb = sizeof(six);
    InitializeProcThreadAttributeList(NULL, 1, 0, &size);
    if (!(six.lpAttributeList = malloc(size)))
    {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }
    if (!InitializeProcThreadAttributeList(six.lpAttributeList, 1, 0, &size) ||
        !UpdateProcThreadAttribute(six.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_PROTECTION_LEVEL, &level,
                                   sizeof(level), NULL, NULL))
    {
        err = GetLastError();
        free(six.lpAttributeList);
        SetLastError(err);
        return FALSE;
    }
    if (token)
        r = CreateProcessAsUserW(token, NULL, path, NULL, NULL, FALSE, flags, environment, NULL,
                                 &six.StartupInfo, pi);
    else
        r = CreateProcessW(NULL, path, NULL, NULL, FALSE, flags, environment, NULL, &six.StartupInfo, pi);
    err = GetLastError();
    DeleteProcThreadAttributeList(six.lpAttributeList);
    free(six.lpAttributeList);
    SetLastError(err);
    return r;
}

struct protected_exit_watch
{
    HANDLE process;
    DWORD pid;
};

static void CALLBACK protected_exit_callback(TP_CALLBACK_INSTANCE *instance, void *context, TP_WAIT *wait,
                                             TP_WAIT_RESULT result)
{
    struct protected_exit_watch *watch = context;

    /* the same message the job posts for its processes (process_monitor_thread_proc) */
    PostQueuedCompletionStatus(job_completion_port, JOB_OBJECT_MSG_EXIT_PROCESS, (ULONG_PTR)job_object,
                               (OVERLAPPED *)(ULONG_PTR)watch->pid);
    CloseHandle(watch->process);
    free(watch);
    CloseThreadpoolWait(wait);
}

/* BWO-10: report a protected service process's exit as the job does for the others; the wait has its own handle, so
 * that the process entry may close its handle first. An error if the wait cannot be set up: the caller then ends the
 * process and fails the start, since an exit nobody reports would leave the service RUNNING for good */
static DWORD watch_protected_exit(HANDLE process, DWORD pid)
{
    struct protected_exit_watch *watch;
    TP_WAIT *wait;
    DWORD err;

    if (!(watch = malloc(sizeof(*watch)))) return ERROR_NOT_ENOUGH_MEMORY;
    watch->pid = pid;
    if (!DuplicateHandle(GetCurrentProcess(), process, GetCurrentProcess(), &watch->process, SYNCHRONIZE, FALSE, 0))
    {
        err = GetLastError();
        free(watch);
        return err;
    }
    if (!(wait = CreateThreadpoolWait(protected_exit_callback, watch, NULL)))
    {
        err = GetLastError();
        CloseHandle(watch->process);
        free(watch);
        return err;
    }
    SetThreadpoolWait(wait, watch->process, NULL);
    return ERROR_SUCCESS;
}

/* a copy of an environment block (NULL: this process's) with ENTRY ("NAME=value") in place of any of that name */
static WCHAR *copy_environment(const WCHAR *block, const WCHAR *entry)
{
    size_t len = 0, name_len = wcschr(entry, '=') + 1 - entry;
    WCHAR *ret, *q, *own = NULL;
    const WCHAR *p;

    if (!block && !(block = own = GetEnvironmentStringsW())) return NULL;
    for (p = block; *p; p += lstrlenW(p) + 1) len += lstrlenW(p) + 1;
    if ((ret = malloc((len + lstrlenW(entry) + 2) * sizeof(WCHAR))))
    {
        for (p = block, q = ret; *p; p += lstrlenW(p) + 1)
        {
            if (!wcsnicmp(p, entry, name_len)) continue;
            wcscpy(q, p);
            q += lstrlenW(p) + 1;
        }
        wcscpy(q, entry);
        q[lstrlenW(entry) + 1] = 0;
    }
    if (own) FreeEnvironmentStringsW(own);
    return ret;
}

/* WineExplorer: in session 0, each service's debug output (its stderr: ntdll's WINEDEBUGLOG) goes to
 * /var/log/wineexplorer/services/NAME.log (the installed machine's tmpfiles.d makes the folder, session 0's account's
 * only). Where the folder is not there, the service cannot open the file and keeps the stderr it inherits (the
 * session 0 unit's). A copy of BLOCK (the one the service would get) with that variable, or NULL to use the block as
 * it is. Names that differ only in replaced characters share a file (same account). An existing WINEDEBUGLOG is
 * dropped in any case spelling; ntdll takes only the exact one, and only under /var/log/wineexplorer/ (process.c). */
static WCHAR *service_log_environment(const WCHAR *name, const WCHAR *block)
{
    static const WCHAR var[] = L"WINEDEBUGLOG=";
    WCHAR entry[MAX_PATH];
    int i, n;

    if (!in_session0) return NULL;

    /* the name as a file name: letters, digits, '-', '_' and '.', nothing else */
    n = swprintf(entry, ARRAY_SIZE(entry), L"%s/var/log/wineexplorer/services/", var);
    for (i = 0; name[i] && n < ARRAY_SIZE(entry) - 8; i++)
        entry[n++] = (iswalnum(name[i]) || name[i] == '-' || name[i] == '_' || name[i] == '.') ? name[i] : '_';
    if (!i || name[0] == '.') return NULL;
    wcscpy(entry + n, L".log");
    /* (no block from the token, as CreateEnvironmentBlock fails for session 0's SYSTEM: then a copy of this process's) */
    return copy_environment(block, entry);
}

/* One winedevice host for each load order group: who looks for one, and makes it when there is none, does so alone.
 * Taken before the database lock, never while waiting for a host's drivers. */
static CRITICAL_SECTION driver_host_cs;
static CRITICAL_SECTION_DEBUG driver_host_cs_debug =
{
    0, 0, &driver_host_cs, { &driver_host_cs_debug.ProcessLocksList, &driver_host_cs_debug.ProcessLocksList },
    0, 0, { (DWORD_PTR)(__FILE__ ": driver_host_cs") }
};
static CRITICAL_SECTION driver_host_cs = { &driver_host_cs_debug, -1, 0, 0, 0, 0 };

/* the process that will run the driver */
static DWORD driver_start_process(struct service_entry *service_entry, struct process_entry **new_process)
{
    struct service_entry *winedevice_entry;
    struct process_entry *process = NULL;
    BOOL is_wow64 = FALSE;
    WCHAR *path, *group;
    HANDLE handles[2];
    DWORD err;

    EnterCriticalSection(&driver_host_cs);
    service_lock(service_entry);
    if (!(err = get_service_binary_path(service_entry, &path)))
    {
        err = get_winedevice_binary_path(service_entry, &path, &is_wow64);
        if (!err && !(process = get_winedevice_process(service_entry, path, is_wow64)))
        {
            if (!(err = add_winedevice_service(service_entry, path, is_wow64, &winedevice_entry)))
            {
                group = wcsdup(winedevice_entry->config.lpLoadOrderGroup);
                service_unlock(service_entry);
                err = service_start(winedevice_entry, group != NULL, (const WCHAR **)&group, START_WAIT_STATUS);
                free(group);
                service_lock(service_entry);
                if (!err && !(process = grab_process(winedevice_entry->process))) err = ERROR_SERVICE_REQUEST_TIMEOUT;
                release_service(winedevice_entry);
            }
        }
        free(path);
    }
    if (!err)
    {
        service_entry->process = grab_process(process);
        service_entry->shared_process = TRUE;
        process->use_count++;
    }
    service_unlock(service_entry);
    LeaveCriticalSection(&driver_host_cs);
    if (err) return err;

    /* another driver of this host can be starting */
    handles[0] = process->control_mutex;
    handles[1] = process->process;
    if (WaitForMultipleObjects(2, handles, FALSE, 30000) != WAIT_OBJECT_0)
    {
        release_process(process);
        return ERROR_SERVICE_REQUEST_TIMEOUT;
    }
    *new_process = process;
    return ERROR_SUCCESS;
}

/* the service's own new process */
static DWORD service_start_process(struct service_entry *service_entry, struct process_entry **new_process)
{
    struct process_entry *process;
    PROCESS_INFORMATION pi;
    STARTUPINFOW si;
    HANDLE token, service_token = NULL;
    const WCHAR *sddl;
    void *service_environment = NULL, *block;
    WCHAR *path, *pipe_name, *service_env, *pipe_env, pipe_entry[ARRAY_SIZE(SERVICE_PIPE_VARIABLE) + 48];
    DWORD launch_protected;
    DWORD err;
    int tries;
    BOOL r;

    service_lock(service_entry);

    if ((err = get_service_binary_path(service_entry, &path)))
    {
        service_unlock(service_entry);
        return err;
    }

    /* BWO-10: a protected service starts in session 0 only (B238 scope); elsewhere it fails as a refused
     * protection request does */
    if ((launch_protected = service_entry->launch_protected) && !in_session0)
    {
        WINE_ERR("%s is launch-protected: started in session 0 only\n", wine_dbgstr_w(service_entry->name));
        service_unlock(service_entry);
        free(path);
        return ERROR_INVALID_IMAGE_HASH;
    }

    if ((err = get_service_token(service_entry->config.lpServiceStartName, service_entry->name,
                                 service_entry->sid_type, service_is_session_service(service_entry),
                                 &service_token, &sddl)))
    {
        WINE_ERR("cannot start %s as %s, error = %lu\n", wine_dbgstr_w(service_entry->name),
                 wine_dbgstr_w(service_entry->config.lpServiceStartName), err);
        service_unlock(service_entry);
        free(path);
        return err;
    }

    /* the account's own environment; if it cannot be built, the service starts with the SCM's, as before */
    if (service_token && !create_service_environment(service_token, &service_environment))
    {
        WINE_WARN("cannot build the environment of %s for its account %s, error = %lu: it gets the SCM's\n",
                  wine_dbgstr_w(service_entry->name), wine_dbgstr_w(service_entry->config.lpServiceStartName),
                  GetLastError());
        service_environment = NULL;
    }

    for (tries = 0; tries < 100; tries++)
    {
        pipe_name = service_get_pipe_name();
        err = process_create(pipe_name, sddl, &process);
        if (err != ERROR_ACCESS_DENIED && err != ERROR_PIPE_BUSY) break;
        WINE_ERR("the pipe %s is there already, error = %lu: taking the next name\n", wine_dbgstr_w(pipe_name), err);
    }
    swprintf(pipe_entry, ARRAY_SIZE(pipe_entry), L"%s=%s", SERVICE_PIPE_VARIABLE, pipe_name);   /* the name that worked */
    if (err)
    {
        WINE_ERR("failed to create process object for %s, error = %lu\n",
                 wine_dbgstr_w(service_entry->name), err);
        service_unlock(service_entry);
        free(path);
        if (service_token) CloseHandle(service_token);
        if (service_environment) DestroyEnvironmentBlock(service_environment);
        return err;
    }

    ZeroMemory(&si, sizeof(STARTUPINFOW));
    si.cb = sizeof(STARTUPINFOW);
    if (!(service_entry->config.dwServiceType & SERVICE_INTERACTIVE_PROCESS))
    {
        si.lpDesktop = (WCHAR *)L"__wineservice_winstation\\Default";
    }

    if (!service_environment && !environment &&
        OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE, &token))
    {
        create_service_environment(token, &environment);
        CloseHandle(token);
    }

    scmdatabase_add_process(service_entry->db, process);
    service_entry->process = grab_process(process);
    service_entry->shared_process = FALSE;
    process->use_count++;
    service_unlock(service_entry);

    /* the block the service gets: its account's, else the SCM's; in session 0 with its own WINEDEBUGLOG */
    block = service_environment ? service_environment : environment;
    service_env = service_log_environment(service_entry->name, block);
    if (service_env) block = service_env;
    /* and the name of its pipe (without memory for that it takes the latest one, as a program without the variable does) */
    pipe_env = copy_environment(block, pipe_entry);
    if (pipe_env) block = pipe_env;
    if (launch_protected)
    {
        /* BWO-10: the protection level goes to the process creation, which decides (a shipped server refuses
         * every level with 577; lab servers grant it) */
        r = create_protected_service_process(service_token, path, block, &si, launch_protected, &pi);
    }
    else if (service_token)
        r = CreateProcessAsUserW(service_token, NULL, path, NULL, NULL, FALSE,
                                 CREATE_UNICODE_ENVIRONMENT | DETACHED_PROCESS, block, NULL, &si, &pi);
    else
        r = CreateProcessW(NULL, path, NULL, NULL, FALSE, CREATE_UNICODE_ENVIRONMENT | DETACHED_PROCESS, block, NULL, &si, &pi);
    if (!r) err = GetLastError();
    free(pipe_env);
    free(service_env);
    if (service_environment) DestroyEnvironmentBlock(service_environment);
    if (service_token) CloseHandle(service_token);
    free(path);
    if (!r)
    {
        WINE_ERR("cannot start %s, error = %lu\n", wine_dbgstr_w(service_entry->name), err);
        ReleaseMutex(process->control_mutex);
        release_process(process);
        return err;
    }
    /* the creator's handle to a protected process has no SET_QUOTA, so it cannot join the job that reports exits:
     * its exit is reported by a wait on the handle instead (SYNCHRONIZE stays) */
    service_lock(service_entry);
    process->process_id = pi.dwProcessId;
    process->process = pi.hProcess;
    service_unlock(service_entry);
    CloseHandle( pi.hThread );
    if (launch_protected)
    {
        if ((err = watch_protected_exit(pi.hProcess, pi.dwProcessId)))
        {
            /* the creator keeps TERMINATE on its protected child */
            WINE_ERR("cannot watch protected process %04lx of %s for its exit, error %lu: start failed\n",
                     pi.dwProcessId, wine_dbgstr_w(service_entry->name), err);
            ReleaseMutex(process->control_mutex);
            release_process(process);
            return err;
        }
    }
    else if (!AssignProcessToJobObject(job_object, pi.hProcess))
        WINE_ERR("Could not add object to job.\n");

    *new_process = process;
    return ERROR_SUCCESS;
}

static DWORD service_wait_for_startup(struct service_entry *service, struct process_entry *process)
{
    HANDLE handles[2] = { service->status_changed_event, process->process };
    DWORD result;

    result = WaitForMultipleObjects( 2, handles, FALSE, service_pipe_timeout );
    if (result != WAIT_OBJECT_0)
        return ERROR_SERVICE_REQUEST_TIMEOUT;

    service_lock(service);
    result = service->status.dwCurrentState;
    service_unlock(service);

    return (result == SERVICE_START_PENDING || result == SERVICE_RUNNING) ?
           ERROR_SUCCESS : ERROR_SERVICE_REQUEST_TIMEOUT;
}

/* Is this the process that was started for the service, or one that came from it (a wrapper such as cmd /c starts the
 * service's program)? An id can have been given anew, but a parent is older than its child. */
static BOOL process_is_client(const struct process_entry *process, DWORD pid)
{
    FILETIME child = { ~0u, ~0u }, created, exited, kernel, user;
    PROCESS_BASIC_INFORMATION info;
    HANDLE handle;
    unsigned int i;
    BOOL ok;

    for (i = 0; pid && i < 32; i++)
    {
        if (!(handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid))) return FALSE;
        ok = GetProcessTimes(handle, &created, &exited, &kernel, &user) && CompareFileTime(&created, &child) <= 0 &&
             !NtQueryInformationProcess(handle, ProcessBasicInformation, &info, sizeof(info), NULL);
        CloseHandle(handle);
        if (!ok) return FALSE;
        if (pid == process->process_id) return TRUE;
        child = created;
        pid = info.InheritedFromUniqueProcessId;
    }
    return FALSE;
}

/* Wait until the service's program has connected to its pipe. The pipe's name is no secret (sechost takes the latest one
 * from the registry when it has no other), and who gets the start message is the service: any other process is refused. */
static DWORD process_wait_for_client(struct process_entry *process, const WCHAR *name)
{
    ULONGLONG now, end = GetTickCount64() + service_pipe_timeout;
    HANDLE handles[2] = { process->overlapped_event, process->process };
    OVERLAPPED overlapped = { 0 };
    DWORD len, pid;

    while ((now = GetTickCount64()) < end)
    {
        overlapped.hEvent = process->overlapped_event;
        if (!ConnectNamedPipe(process->control_pipe, &overlapped))
        {
            if (GetLastError() == ERROR_IO_PENDING)
            {
                if (WaitForMultipleObjects( 2, handles, FALSE, end - now ) != WAIT_OBJECT_0)
                    CancelIo(process->control_pipe);
                if (!GetOverlappedResult(process->control_pipe, &overlapped, &len, FALSE)) break;
            }
            else if (GetLastError() != ERROR_PIPE_CONNECTED && GetLastError() != ERROR_NO_DATA /* gone again */)
            {
                WINE_ERR("pipe connect failed\n");
                return ERROR_SERVICE_REQUEST_TIMEOUT;
            }
        }
        if (!GetNamedPipeClientProcessId(process->control_pipe, &pid)) pid = 0;
        if (process_is_client(process, pid)) return ERROR_SUCCESS;
        /* (often why the service itself gets error 1053: its program does not have the variable and took another pipe) */
        WINE_ERR("process %04lx is not the program of service %s, which is process %04lx: refused\n", pid,
                 wine_dbgstr_w(name), GetProcessId(process->process));
        DisconnectNamedPipe(process->control_pipe);
    }
    WINE_ERR("service %s failed to start\n", wine_dbgstr_w(name));
    return ERROR_SERVICE_REQUEST_TIMEOUT;
}

/******************************************************************************
 * process_send_start_message
 */
static DWORD process_send_start_message(struct process_entry *process, BOOL shared_process,
                                        const WCHAR *name, const WCHAR **argv, DWORD argc)
{
    DWORD i, len, result;
    WCHAR *str, *p;

    WINE_TRACE("%p %s %p %ld\n", process, wine_dbgstr_w(name), argv, argc);

    /* (the pipe of a driver host that runs already has its client) */
    if (!process->connected)
    {
        if ((result = process_wait_for_client(process, name))) return result;
        process->connected = TRUE;
    }

    len = lstrlenW(name) + 1;
    for (i = 0; i < argc; i++)
        len += lstrlenW(argv[i])+1;
    len = (len + 1) * sizeof(WCHAR);

    if (!(str = malloc(len)))
        return ERROR_NOT_ENOUGH_SERVER_MEMORY;

    p = str;
    lstrcpyW(p, name);
    p += lstrlenW(name) + 1;
    for (i = 0; i < argc; i++)
    {
        lstrcpyW(p, argv[i]);
        p += lstrlenW(p) + 1;
    }
    *p = 0;

    if (!process_send_control(process, shared_process, name,
                              SERVICE_CONTROL_START, (const BYTE *)str, len, &result))
        result = ERROR_SERVICE_REQUEST_TIMEOUT;

    free(str);
    return result;
}

/* the service has no process any more; under the database lock */
static void service_leave_process(struct service_entry *service)
{
    struct process_entry *process = service->process;

    if (!process) return;
    service->process = NULL;
    if (!--process->use_count) process_terminate(process);
    release_process(process);
}

static BOOL service_is_driver(const struct service_entry *service)
{
    return service->config.dwServiceType == SERVICE_KERNEL_DRIVER ||
           service->config.dwServiceType == SERVICE_FILE_SYSTEM_DRIVER;
}

/* a process that has not been made yet counts: another thread is making it */
static BOOL process_has_ended(const struct process_entry *process)
{
    return process->process && WaitForSingleObject(process->process, 0) != WAIT_TIMEOUT;
}

DWORD service_start(struct service_entry *service, DWORD service_argc, LPCWSTR *service_argv, DWORD flags)
{
    struct scmdatabase *db = service->db;
    struct process_entry *process = NULL;
    ULONGLONG end = GetTickCount64() + 30000;
    BOOL driver, told = FALSE;
    DWORD err = ERROR_SUCCESS;

    service_lock(service);
    /* Who starts a driver uses it right away, without a look at its state (httpapi, setupapi): the second one waits until
     * the first has it loaded. Not for ever, since a driver can ask for itself. */
    while (service->starter && service_is_driver(service) && GetTickCount64() < end)
    {
        service_unlock(service);
        Sleep(10);
        service_lock(service);
    }
    /* services.exe's own winedevice hosts are marked for delete from the start (add_winedevice_service) and started
     * without START_CHECKED */
    if ((flags & START_CHECKED) && service->config.dwStartType == SERVICE_DISABLED) err = ERROR_SERVICE_DISABLED;
    else if ((flags & START_CHECKED) && is_marked_for_delete(service)) err = ERROR_SERVICE_MARKED_FOR_DELETE;
    else if ((flags & START_CHECKED) && !safeboot_allows(service)) err = ERROR_NOT_SAFEBOOT_SERVICE;
    else if (db->stopping) err = ERROR_SHUTDOWN_IN_PROGRESS;
    /* (one that has stopped again already can be started, though its last start has not returned yet) */
    else if (service->starter && service->status.dwCurrentState != SERVICE_STOPPED) err = ERROR_SERVICE_ALREADY_RUNNING;
    else if (service->process && !process_has_ended(service->process)) err = ERROR_SERVICE_ALREADY_RUNNING;
    if (err)
    {
        service_unlock(service);
        return err;
    }
    service_leave_process(service);
    db->starting++;
    service->starter = &process;   /* only this call's as long as it lasts */
    service->force_shutdown = FALSE;
    service->status.dwCurrentState = SERVICE_START_PENDING;
    service->status.dwControlsAccepted = 0;
    service->status.dwCheckPoint = 0;
    service->status.dwWaitHint = 2000;
    ResetEvent(service->status_changed_event);
    driver = service_is_driver(service);
    service_unlock(service);

    /* From here on without the lock: others start their services meanwhile. The control mutex of the process is ours. */
    err = driver ? driver_start_process(service, &process) : service_start_process(service, &process);
    if (err == ERROR_SUCCESS)
    {
        err = process_send_start_message(process, driver, service->name, service_argv, service_argc);
        told = err == ERROR_SUCCESS;
        if (told && (driver || (flags & START_WAIT_STATUS)))
            err = service_wait_for_startup(service, process);
        ReleaseMutex(process->control_mutex);
    }

    service_lock(service);
    if (service->starter == &process)
    {
        service->starter = NULL;
        /* The monitor left a process that ended before now to us. It is a failure like any later one, once the service has
         * been told to start, also for who waits for its first status. */
        if (told && service->process && process_has_ended(service->process)) service_process_ended(service);
        else if (err)
        {
            /* (a driver that failed has reported it) */
            BOOL reported = service->status.dwCurrentState == SERVICE_STOPPED;

            service->status.dwCurrentState = SERVICE_STOPPED;
            service->status.dwControlsAccepted = 0;
            service_leave_process(service);
            if (!reported)
            {
                SetEvent(service->status_changed_event);
                notify_service_state(service);
            }
        }
    }
    db->starting--;
    service_unlock(service);
    if (process) release_process(process);

    WINE_TRACE("returning %ld\n", err);
    return err;
}

void process_terminate(struct process_entry *process)
{
    struct scmdatabase *db = process->db;
    struct service_entry *service;

    scmdatabase_lock(db);
    TerminateProcess(process->process, 0);
    LIST_FOR_EACH_ENTRY(service, &db->services, struct service_entry, entry)
    {
        if (service->process != process) continue;
        service->status.dwCurrentState = SERVICE_STOPPED;
        service->process = NULL;
        process->use_count--;
        release_process(process);
    }
    scmdatabase_unlock(db);
}

static void load_registry_parameters(void)
{
    HKEY key;
    WCHAR buffer[64];
    DWORD type, count, val;

    if (RegOpenKeyW( HKEY_LOCAL_MACHINE, L"System\\CurrentControlSet\\Control", &key )) return;

    /* a REG_DWORD on Windows */
    count = sizeof(val);
    if (!RegQueryValueExW( key, L"ServicesPipeTimeout", NULL, &type, (BYTE *)&val, &count ) &&
        type == REG_DWORD && val)
        service_pipe_timeout = val;

    count = sizeof(buffer);
    if (!RegQueryValueExW( key, L"ServicesPipeTimeout", NULL, &type, (BYTE *)buffer, &count ) &&
        type == REG_SZ && (val = wcstol( buffer, NULL, 10 )))
        service_pipe_timeout = val;

    count = sizeof(buffer);
    if (!RegQueryValueExW( key, L"WaitToKillServiceTimeout", NULL, &type, (BYTE *)buffer, &count ) &&
        type == REG_SZ && (val = wcstol( buffer, NULL, 10 )))
        service_kill_timeout = val;

    count = sizeof(val);
    if (!RegQueryValueExW( key, L"AutoStartDelay", NULL, &type, (BYTE *)&val, &count ) && type == REG_DWORD)
        autostart_delay = val;

    RegCloseKey( key );
}

/* SERVICE_CONFIG_FAILURE_ACTIONS: an action, once its delay has passed. A service has at most one pending action,
 * its restart_timer, which holds a reference to it and is taken out of it under the database lock by whoever ends
 * it: this callback, or service_cancel_restart (DeleteService, the end of services.exe), which then closes it. */
/* Under the database lock: the number of callbacks that took their timer and still run, which the end of services.exe
 * waits for before the database is torn down. */
static LONG restarts_running;

/* The failure command as it is run: every %1% is the number of the failure, as in the "/fail=%1%" that Windows' Services
 * console appends. */
static WCHAR *expand_failure_command(const WCHAR *command, DWORD failure)
{
    static const WCHAR var[] = L"%1%";
    WCHAR number[11], *ret, *p;
    const WCHAR *next;
    DWORD len = lstrlenW(command) + 1, count = 0;

    swprintf(number, ARRAY_SIZE(number), L"%lu", failure);
    for (next = command; (next = wcsstr(next, var)); next += ARRAY_SIZE(var) - 1) count++;
    if (!(ret = malloc((len + count * lstrlenW(number)) * sizeof(WCHAR)))) return NULL;
    for (p = ret; (next = wcsstr(command, var)); command = next + ARRAY_SIZE(var) - 1)
    {
        memcpy(p, command, (next - command) * sizeof(WCHAR));
        p += next - command;
        p += swprintf(p, ARRAY_SIZE(number), L"%s", number);
    }
    lstrcpyW(p, command);
    return ret;
}

/* SC_ACTION_RUN_COMMAND: the command runs under the same account as the service (SERVICE_FAILURE_ACTIONS), so with the
 * token, the environment and the desktop that the service itself is started with. Nobody waits for it. */
static void run_failure_command(struct service_entry *service, DWORD failure)
{
    void *account_environment = NULL;
    HANDLE token = NULL;
    PROCESS_INFORMATION pi;
    STARTUPINFOW si = { sizeof(si) };
    const WCHAR *sddl;
    WCHAR *command = NULL;
    DWORD err;
    BOOL ret;

    service_lock(service);
    if (is_marked_for_delete(service) || !service->failure_command)
    {
        if (!service->failure_command) WINE_WARN("%s failed: it has no command to run\n", wine_dbgstr_w(service->name));
        service_unlock(service);
        return;
    }
    if (!(command = expand_failure_command(service->failure_command, failure))) err = ERROR_OUTOFMEMORY;
    else err = get_service_token(service->config.lpServiceStartName, service->name, service->sid_type,
                                 service_is_session_service(service), &token, &sddl);
    if (!(service->config.dwServiceType & SERVICE_INTERACTIVE_PROCESS))
        si.lpDesktop = (WCHAR *)L"__wineservice_winstation\\Default";
    service_unlock(service);

    if (!err)
    {
        if (token && !create_service_environment(token, &account_environment)) account_environment = NULL;
        if (token)
            ret = CreateProcessAsUserW(token, NULL, command, NULL, NULL, FALSE, CREATE_UNICODE_ENVIRONMENT | DETACHED_PROCESS,
                                       account_environment, NULL, &si, &pi);
        else
            ret = CreateProcessW(NULL, command, NULL, NULL, FALSE, CREATE_UNICODE_ENVIRONMENT | DETACHED_PROCESS,
                                 NULL, NULL, &si, &pi);
        if (ret)
        {
            WINE_TRACE("%s failed: running %s, pid %04lx\n", wine_dbgstr_w(service->name), wine_dbgstr_w(command), pi.dwProcessId);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
        else err = GetLastError();
        if (account_environment) DestroyEnvironmentBlock(account_environment);
        if (token) CloseHandle(token);
    }
    if (err)
    {
        /* the command's arguments can hold what is not for the log: they are in the trace only */
        WINE_ERR("%s failed: its failure command cannot be run, error %lu\n", wine_dbgstr_w(service->name), err);
        WINE_TRACE("the command: %s\n", wine_dbgstr_w(command));
    }
    free(command);
}

/* SC_ACTION_REBOOT: the message is for everybody at the computer. It goes to the log, which session 0's unit writes to the
 * journal; the computer is not restarted (a service that fails at each start would do that without end, and nothing here
 * could stop it). */
static void report_failure_reboot(struct service_entry *service)
{
    service_lock(service);
    WINE_ERR("%s failed: a restart of the computer is set for this, which is not done. The message: %s\n",
             wine_dbgstr_w(service->name), service->reboot_msg ? wine_dbgstr_w(service->reboot_msg) : "none");
    service_unlock(service);
}

static void CALLBACK failure_action_callback(TP_CALLBACK_INSTANCE *instance, void *context, TP_TIMER *timer)
{
    struct service_entry *service = context;
    struct scmdatabase *db = service->db;
    SC_ACTION_TYPE action = SC_ACTION_NONE;
    DWORD err, failure = 0;
    BOOL mine;

    scmdatabase_lock(db);
    if ((mine = service->restart_timer == timer))
    {
        service->restart_timer = NULL;
        action = service->pending_action;
        failure = service->pending_failure;
        restarts_running++;
    }
    scmdatabase_unlock(db);
    if (!mine) return;  /* cancelled: the canceller waits for this, then closes the timer and releases the service */

    if (action != SC_ACTION_RESTART)
    {
        if (action == SC_ACTION_RUN_COMMAND) run_failure_command(service, failure);
        else report_failure_reboot(service);
        goto done;
    }

    /* not a service deleted or disabled meanwhile, or started by someone */
    WINE_TRACE("restarting %s after its failure\n", wine_dbgstr_w(service->name));
    if ((err = service_start(service, 0, NULL, START_CHECKED | START_WAIT_STATUS)))
        WINE_WARN("%s did not restart after its failure: %lu\n", wine_dbgstr_w(service->name), err);
done:
    CloseThreadpoolTimer(timer);
    release_service(service);
    scmdatabase_lock(db);
    restarts_running--;
    scmdatabase_unlock(db);
}

void service_cancel_restart(struct service_entry *service)
{
    TP_TIMER *timer;

    scmdatabase_lock(service->db);
    timer = service->restart_timer;
    service->restart_timer = NULL;
    scmdatabase_unlock(service->db);
    if (!timer) return;
    SetThreadpoolTimer(timer, NULL, 0, 0);
    WaitForThreadpoolTimerCallbacks(timer, TRUE);
    CloseThreadpoolTimer(timer);
    release_service(service);
}

/* The end of services.exe: no service starts any more, and those that are being started end with their programs. */
static void scmdatabase_end_starts(struct scmdatabase *db)
{
    struct service_entry *service;
    LONG starting;

    for (;;)
    {
        scmdatabase_lock(db);
        db->stopping = TRUE;
        if ((starting = db->starting))
        {
            LIST_FOR_EACH_ENTRY(service, &db->services, struct service_entry, entry)
                if (service->starter && service->process) TerminateProcess(service->process->process, 0);
        }
        scmdatabase_unlock(db);
        if (!starting) break;
        Sleep(10);
    }
}

/* the end of services.exe, before the database is torn down: the pending restarts are cancelled, and the ones already
 * running are waited for */
static void scmdatabase_cancel_restarts(struct scmdatabase *db)
{
    struct service_entry *service, *found;
    LONG running;

    for (;;)
    {
        found = NULL;
        scmdatabase_lock(db);
        LIST_FOR_EACH_ENTRY(service, &db->services, struct service_entry, entry)
        {
            if (!service->restart_timer) continue;
            found = grab_service(service);
            break;
        }
        scmdatabase_unlock(db);
        if (!found) break;
        service_cancel_restart(found);
        release_service(found);
    }
    for (;;)
    {
        scmdatabase_lock(db);
        running = restarts_running;
        scmdatabase_unlock(db);
        if (!running) break;
        Sleep(10);
    }
}

/* The service failed (its process ended while it ran): count the failure, restarting the count when the reset
 * period has passed since the last one, and take the action for this failure (the last action repeats, and then a
 * restart waits for a second at least: with a delay of 0 there would be a row of processes without an end). Called
 * with the database locked. */
static void service_failed(struct service_entry *service)
{
    ULONGLONG now = GetTickCount64();
    LARGE_INTEGER due;
    SC_ACTION action;
    TP_TIMER *timer;
    FILETIME ft;
    DWORD index, last;

    if (!service->failure_actions_count || is_marked_for_delete(service) || service->db->stopping) return;
    last = min(service->failure_count, service->failure_actions_count);
    if (service->failure_count && service->failure_reset_period != INFINITE &&
        now - service->last_failure > (ULONGLONG)service->failure_reset_period * 1000)
        service->failure_count = 0;
    service->failure_count++;
    service->last_failure = now;
    index = min(service->failure_count, service->failure_actions_count);
    action = service->failure_actions[index - 1];
    if (index == last && action.Delay < 1000) action.Delay = 1000;

    switch (action.Type)
    {
    case SC_ACTION_RESTART:
    case SC_ACTION_RUN_COMMAND:
    case SC_ACTION_REBOOT:
        /* one pending action per service, never set again: its timer may have expired with the callback waiting
         * for the lock we hold, and a second expiry would run the callback once more after the first released it */
        if (service->restart_timer) break;
        if (!(timer = CreateThreadpoolTimer(failure_action_callback, grab_service(service), NULL)))
        {
            release_service(service);
            break;
        }
        service->restart_timer = timer;
        service->pending_action = action.Type;
        service->pending_failure = service->failure_count;
        due.QuadPart = -(LONGLONG)action.Delay * 10000;
        ft.dwLowDateTime = due.u.LowPart;
        ft.dwHighDateTime = due.u.HighPart;
        SetThreadpoolTimer(timer, &ft, 0, 0);
        break;
    default:
        break;
    }
}

/* The service's process ended without a word from the service. Called with the database locked. */
static void service_process_ended(struct service_entry *service)
{
    struct process_entry *process = service->process;

    WINE_TRACE("Stopping service %s.\n", debugstr_w(service->config.lpBinaryPathName));
    service->status.dwCurrentState = SERVICE_STOPPED;
    service->status.dwControlsAccepted = 0;
    service->status.dwWin32ExitCode = ERROR_PROCESS_ABORTED;
    service->status.dwServiceSpecificExitCode = 0;
    service->status.dwCheckPoint = 0;
    service->status.dwWaitHint = 0;
    SetEvent(service->status_changed_event);

    service->process = NULL;
    process->use_count--;
    release_process(process);
    notify_service_state(service);
    service_failed(service);
}

static DWORD WINAPI process_monitor_thread_proc( void *arg )
{
    struct scmdatabase *db = active_database;
    struct service_entry *service;
    OVERLAPPED *overlapped;
    ULONG_PTR value;
    DWORD key, pid;

    while (GetQueuedCompletionStatus(job_completion_port, &key, &value, &overlapped, INFINITE))
    {
        if (!key)
            break;
        if (key != JOB_OBJECT_MSG_EXIT_PROCESS)
            continue;
        pid = (ULONG_PTR)overlapped;
        WINE_TRACE("pid %04lx exited.\n", pid);
        scmdatabase_lock(db);
        LIST_FOR_EACH_ENTRY(service, &db->services, struct service_entry, entry)
        {
            if (!service->process || service->process->process_id != pid) continue;
            /* still starting: service_start sees it */
            if (service->starter) continue;
            /* (StartService does not wait for the first status, so the service can have ended before it reported RUNNING) */
            if (service->status.dwCurrentState != SERVICE_RUNNING &&
                service->status.dwCurrentState != SERVICE_START_PENDING) continue;
            service_process_ended(service);
        }
        scmdatabase_unlock(db);
    }
    WINE_TRACE("Terminating.\n");
    return 0;
}

/* WineExplorer system tier T5.4. The services that act for one session: drivers and their hosts (each server loads its own),
 * and Wine's services that work on the session's devices, desktop, processes or user (printing, scanners, smart
 * cards, WMI, terminal services, scheduled tasks and transfers run as the user, msiexec's installs, E1's broker
 * until T6). Session 0 runs them for itself too. Every other service, in practice those that programs install,
 * runs once, in session 0.
 *
 * A service's own key can say otherwise: WexSessionService (REG_DWORD) 1 makes it a service of every session, 0 one
 * of session 0 only; without the value the defaults below decide. A program's service that has to share process ids
 * or handles with that program's processes, which session 0 cannot (each server numbers its own), may be set to 1.
 * Office's ClickToRunSvc is not such a service: it works in session 0, and a copy in a session conflicts with session
 * 0's over its global objects (B76). The value lives with the service in the machine registry (only administrators can write a
 * service's key), goes with it when it is deleted, and is read when the service manager loads the service. Drivers
 * and their hosts are always the session's: each server loads its own. */
static BOOL default_session_service(const WCHAR *name)
{
    static const WCHAR * const session_services[] =
    {
        L"BITS", L"FontCache", L"FontCache3.0.0.0", L"LanmanServer", L"MSIServer", L"PlugPlay",
        L"RpcSs", L"SamSs", L"scardsvr", L"Schedule", L"Spooler", L"StiSvc", L"TermService", L"Winmgmt",
        L"wexelevate",
    };
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(session_services); i++)
        if (!wcsicmp(name, session_services[i])) return TRUE;
    return FALSE;
}

/* configured: the service's WexSessionService value (SESSION_SERVICE_*) */
BOOL is_session_service(const WCHAR *name, DWORD type, int configured)
{
    if (type & (SERVICE_KERNEL_DRIVER | SERVICE_FILE_SYSTEM_DRIVER)) return TRUE;
    if (!wcsnicmp(name, L"Winedevice", 10)) return TRUE;  /* the driver hosts (add_winedevice_service) */
    if (configured != SESSION_SERVICE_DEFAULT) return configured == SESSION_SERVICE_EVERY_SESSION;
    return default_session_service(name);
}

BOOL service_is_session_service(const struct service_entry *entry)
{
    return is_session_service(entry->name, entry->config.dwServiceType, entry->session_service);
}

/* the calls on a service go to session 0: this session forwards, and the service is not its own, or this session
 * does not know it (entry NULL: made since it started) */
BOOL service_is_session0s(const struct service_entry *entry)
{
    return forward_mode && (!entry || !service_is_session_service(entry));
}

/* a service known by name (and type) only: this session's entry of that name decides, when there is one */
BOOL is_session_service_name(struct scmdatabase *db, const WCHAR *name, DWORD type)
{
    struct service_entry *entry;
    int configured = SESSION_SERVICE_DEFAULT;

    scmdatabase_lock(db);
    if ((entry = scmdatabase_find_service(db, name))) configured = entry->session_service;
    scmdatabase_unlock(db);
    return is_session_service(name, type, configured);
}

/* a session whose server uses session 0 forwards (F1: whether session 0's service manager answers yet or not);
 * session 0 and a machine without it serve everything here */
static void init_forward_mode(void)
{
    DWORD session = 0;

    if (!ProcessIdToSessionId(GetCurrentProcessId(), &session)) session = 0;
    in_session0 = !session && system_role;
    if (!session) return;
    if ((forward_mode = forward_available()))
        WINE_TRACE("services that are not the session's are session 0's\n");
}

int __cdecl main(int argc, char *argv[])
{
    static const WCHAR svcctl_started_event[] = SVCCTL_STARTED_EVENT;
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION job_limit;
    JOBOBJECT_ASSOCIATE_COMPLETION_PORT port_info;
    HANDLE started_event, process_monitor_thread, instance;
    DWORD err;

    job_object = CreateJobObjectW(NULL, NULL);
    job_limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_BREAKAWAY_OK | JOB_OBJECT_LIMIT_SILENT_BREAKAWAY_OK;
    if (!SetInformationJobObject(job_object, JobObjectExtendedLimitInformation, &job_limit, sizeof(job_limit)))
    {
        WINE_ERR("Failed to initialized job object, err %lu.\n", GetLastError());
        return GetLastError();
    }
    job_completion_port = CreateIoCompletionPort(INVALID_HANDLE_VALUE, NULL, 0, 1);
    port_info.CompletionPort = job_completion_port;
    port_info.CompletionKey = job_object;
    if (!SetInformationJobObject(job_object, JobObjectAssociateCompletionPortInformation,
            &port_info, sizeof(port_info)))
    {
        WINE_ERR("Failed to set completion port for job, err %lu.\n", GetLastError());
        return GetLastError();
    }

    if ((system_role = has_system_role())) set_default_dacl();

    started_event = CreateEventW(NULL, TRUE, FALSE, svcctl_started_event);

    /* A WoW64 prefix runs a 64-bit and a 32-bit wineboot --init, which can start two services.exe within milliseconds
     * of each other, before either sets the started event. Each would keep its own service database, so a service
     * created through one could not be opened by a service process talking to the other. Only the first one serves;
     * a duplicate waits until it is up (so its wineboot sees the event) and leaves. The first one owns the mutex: the
     * duplicate waits for as long as it lives, since its services may take any time to start. */
    instance = wine_create_internal_mutex(TRUE, L"__wine_SvcctlInstance");
    if (instance && GetLastError() == ERROR_ALREADY_EXISTS)
    {
        HANDLE handles[2] = { started_event, instance };

        WaitForMultipleObjects(2, handles, FALSE, INFINITE);
        return 0;
    }

    err = RegCreateKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\ServiceCurrent", 0,
        NULL, REG_OPTION_VOLATILE, KEY_SET_VALUE | KEY_QUERY_VALUE, NULL,
        &service_current_key, NULL);
    if (err != ERROR_SUCCESS)
        return err;

    load_registry_parameters();
    load_safeboot_list();
    init_forward_mode();
    err = scmdatabase_create(&active_database);
    if (err != ERROR_SUCCESS)
        return err;
    if ((err = scmdatabase_load_services(active_database)) != ERROR_SUCCESS)
        return err;
    if ((err = RPC_Init()) == ERROR_SUCCESS)
    {
        /* WineExplorer B216 step 2: a session's own service manager starts what session 0's services launch here */
        if (forward_mode && system_role) start_launch_collector();
        /* (first: programs can start services while the list is being started) */
        process_monitor_thread = CreateThread(NULL, 0, process_monitor_thread_proc, NULL, 0, NULL);
        scmdatabase_autostart_services(active_database);
        SetEvent(started_event);
        WaitForSingleObject(exit_event, INFINITE);
        PostQueuedCompletionStatus(job_completion_port, 0, 0, NULL);
        WaitForSingleObject(process_monitor_thread, INFINITE);
        scmdatabase_end_starts(active_database);
        scmdatabase_cancel_restarts(active_database);  /* no new failure can arm one now */
        scmdatabase_wait_terminate(active_database);
        if (delayed_autostart_cleanup)
        {
            CloseThreadpoolCleanupGroupMembers(delayed_autostart_cleanup, TRUE, NULL);
            CloseThreadpoolCleanupGroup(delayed_autostart_cleanup);
        }
        RPC_Stop();
    }
    scmdatabase_destroy(active_database);
    if (environment)
        DestroyEnvironmentBlock(environment);

    WINE_TRACE("services.exe exited with code %ld\n", err);
    return err;
}

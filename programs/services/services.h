/*
 * Services.exe - include file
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

#ifndef WINE_PROGRAMS_UTILS_H_
#define WINE_PROGRAMS_UTILS_H_

#include "wine/list.h"

struct scmdatabase
{
    HKEY root_key;
    LONG starting;                     /* starts under way, and */
    BOOL stopping;                     /* no more of them (the end of services.exe): both under the database lock */
    struct list processes;
    struct list services;
    CRITICAL_SECTION cs;
};

struct process_entry
{
    struct list entry;
    struct scmdatabase *db;
    LONG ref_count;
    LONG use_count;
    DWORD process_id;
    BOOL connected;           /* the service's program has the other end of control_pipe */
    HANDLE process;
    HANDLE control_mutex;
    HANDLE control_pipe;
    HANDLE overlapped_event;
};

struct service_entry
{
    struct list entry;
    struct scmdatabase *db;
    LONG ref_count;                    /* number of references - if goes to zero and the service is deleted the structure will be freed */
    LPWSTR name;
    SERVICE_STATUS status;
    HANDLE status_changed_event;
    QUERY_SERVICE_CONFIGW config;
    DWORD preshutdown_timeout;
    LPWSTR description;
    LPWSTR dependOnServices;
    LPWSTR dependOnGroups;
    struct process_entry *process;
    BOOL shared_process;
    const void *starter;               /* the start under way (service_start), under the database lock */
    BOOL force_shutdown;
    BOOL marked_for_delete;
    BOOL is_wow64;
    BOOL delayed_autostart;
    DWORD failure_reset_period;        /* SERVICE_CONFIG_FAILURE_ACTIONS: seconds after which the failure count restarts */
    WCHAR *reboot_msg;                 /* the "RebootMessage" value, or NULL */
    WCHAR *failure_command;            /* the "FailureCommand" value, or NULL */
    DWORD failure_actions_count;
    SC_ACTION *failure_actions;        /* the actions of the "FailureActions" value, or NULL */
    DWORD failure_count;               /* failures counted since the last reset */
    ULONGLONG last_failure;            /* GetTickCount64() of the last failure */
    TP_TIMER *restart_timer;           /* a failure action waiting for its delay (holds a reference), under the database lock */
    SC_ACTION_TYPE pending_action;     /* the action restart_timer waits for, and the failure it is for */
    DWORD pending_failure;
    DWORD sid_type;                    /* WineExplorer (B114): SERVICE_SID_TYPE_*, the ServiceSidType value */
    DWORD launch_protected;            /* WineExplorer (BWO-10): SERVICE_LAUNCH_PROTECTED_*, the LaunchProtected value */
    int session_service;               /* WineExplorer: the WexSessionService value, SESSION_SERVICE_* */
    BOOL session0_start_only;          /* WineExplorer: the WexStartInSession0Only value: auto-started only in session 0 */
    BYTE *security;                    /* self-relative security descriptor from the "Security" subkey, NULL for the native default */
    DWORD security_size;
    DWORD security_error;              /* why the subkey's descriptor is not used, 0 if it is or there is none */
    BOOL security_reported;            /* that is in the log already */
    struct list handles;
};

extern struct scmdatabase *active_database;

/* SCM database functions */

struct service_entry *scmdatabase_find_service(struct scmdatabase *db, LPCWSTR name);
struct service_entry *scmdatabase_find_service_by_displayname(struct scmdatabase *db, LPCWSTR name);
DWORD scmdatabase_add_service(struct scmdatabase *db, struct service_entry *entry);
DWORD scmdatabase_load_service(struct scmdatabase *db, const WCHAR *name, struct service_entry **entry);
DWORD service_reload_config(struct service_entry *entry);
void service_reload_security(struct service_entry *entry);
DWORD open_service_security_key(HKEY service_key, BOOL create, HKEY *key);

void scmdatabase_lock(struct scmdatabase *db);
void scmdatabase_unlock(struct scmdatabase *db);

/* Service functions */

DWORD service_create(LPCWSTR name, struct service_entry **entry);
BOOL validate_service_name(LPCWSTR name);
BOOL validate_service_config(struct service_entry *entry);
DWORD save_service_config(struct service_entry *entry);
void free_service_entry(struct service_entry *entry);
struct service_entry *grab_service(struct service_entry *service);
void release_service(struct service_entry *service);
/* SERVICE_CONFIG_FAILURE_ACTIONS: at most this many actions, so that the "FailureActions" value stays under 64 KiB */
#define MAX_FAILURE_ACTIONS ((0x10000 - 20) / sizeof(SC_ACTION))
/* cancel a pending restart after a failure; called without the database and service locks */
void service_cancel_restart(struct service_entry *service);
void service_lock(struct service_entry *service);
void service_unlock(struct service_entry *service);
/* Starts of different services run side by side. A start waits for the service's own program, until its dispatcher has
 * taken the service; a second start of the same service is refused meanwhile (1056). */
#define START_CHECKED       1   /* not a service that is disabled, marked for delete or not of Safe Mode */
#define START_WAIT_STATUS   2   /* until the service has reported its first status, too */
DWORD service_start(struct service_entry *service, DWORD service_argc, LPCWSTR *service_argv, DWORD flags);
/* WineExplorer system tier T5.4: services that every session (session 0 included) runs for itself; the others
 * are session 0's while a session forwards (forward_mode). A service's WexSessionService value overrides the
 * default (services.c). */
#define SESSION_SERVICE_DEFAULT        0   /* no value: by type and the built-in names */
#define SESSION_SERVICE_SESSION0       1   /* 0: session 0's only */
#define SESSION_SERVICE_EVERY_SESSION  2   /* 1: every session runs it */
BOOL is_session_service(const WCHAR *name, DWORD type, int configured);
BOOL service_is_session_service(const struct service_entry *entry);
BOOL service_is_session0s(const struct service_entry *entry);
BOOL is_session_service_name(struct scmdatabase *db, const WCHAR *name, DWORD type);
extern BOOL forward_mode;
extern BOOL in_session0;
void notify_service_state(struct service_entry *service);

/* Process functions */

struct process_entry *grab_process(struct process_entry *process);
void release_process(struct process_entry *process);
BOOL process_send_control(struct process_entry *process, BOOL winedevice, const WCHAR *name,
                          DWORD control, const BYTE *data, DWORD data_size, DWORD *result);
void process_terminate(struct process_entry *process);

extern DWORD service_pipe_timeout;
extern DWORD service_kill_timeout;
extern HANDLE exit_event;

DWORD RPC_Init(void);
void RPC_Stop(void);

/* WineExplorer B216 step 2 (launch.c): a session's service manager starts session 0's launches */
void start_launch_collector(void);

/* from utils.c */

BOOL check_multisz(LPCWSTR lpMultiSz, DWORD cbSize);

DWORD load_reg_string(HKEY hKey, LPCWSTR szValue, BOOL bExpand, LPWSTR *output);
DWORD load_reg_multisz(HKEY hKey, LPCWSTR szValue, BOOL bAllowSingle, LPWSTR *output);
DWORD load_reg_dword(HKEY hKey, LPCWSTR szValue, DWORD *output);

static inline LPCWSTR get_display_name(struct service_entry *service)
{
    return service->config.lpDisplayName ? service->config.lpDisplayName : service->name;
}

static inline BOOL is_marked_for_delete(struct service_entry *service)
{
    return service->marked_for_delete;
}

static inline DWORD mark_for_delete(struct service_entry *service)
{
    service->marked_for_delete = TRUE;
    return ERROR_SUCCESS;
}

#endif /*WINE_PROGRAMS_UTILS_H_*/

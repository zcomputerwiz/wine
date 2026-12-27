/*
 * Copyright 2007 Tim Schwartz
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

#include <stdlib.h>
#include <windows.h>
#include <lm.h>
#include <wine/debug.h>

#include "resources.h"

WINE_DEFAULT_DEBUG_CHANNEL(net);

#define NET_START 0001
#define NET_STOP  0002

static int output_write(const WCHAR* str, int len)
{
    DWORD count;
    if (!WriteConsoleW(GetStdHandle(STD_OUTPUT_HANDLE), str, len, &count, NULL))
    {
        DWORD lenA;
        char* strA;

        /* On Windows WriteConsoleW() fails if the output is redirected. So fall
         * back to WriteFile() with OEM code page.
         */
        lenA = WideCharToMultiByte(GetOEMCP(), 0, str, len,
                                   NULL, 0, NULL, NULL);
        strA = HeapAlloc(GetProcessHeap(), 0, lenA);
        if (!strA)
            return 0;

        WideCharToMultiByte(GetOEMCP(), 0, str, len, strA, lenA, NULL, NULL);
        WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), strA, lenA, &count, FALSE);
        HeapFree(GetProcessHeap(), 0, strA);
    }
    return count;
}

static int output_vprintf(const WCHAR* fmt, va_list va_args)
{
    WCHAR str[8192];
    int len;

    len = FormatMessageW(FORMAT_MESSAGE_FROM_STRING, fmt, 0, 0, str, ARRAY_SIZE(str), &va_args);
    if (len == 0 && GetLastError() != ERROR_NO_WORK_DONE)
        WINE_FIXME("Could not format string: le=%lu, fmt=%s\n", GetLastError(), wine_dbgstr_w(fmt));
    else
        output_write(str, len);
    return 0;
}

static int WINAPIV output_printf(const WCHAR* fmt, ...)
{
    va_list arguments;

    va_start(arguments, fmt);
    output_vprintf(fmt, arguments);
    va_end(arguments);
    return 0;
}

static int WINAPIV output_string(int msg, ...)
{
    WCHAR fmt[8192];
    va_list arguments;

    LoadStringW(GetModuleHandleW(NULL), msg, fmt, ARRAY_SIZE(fmt));
    va_start(arguments, msg);
    output_vprintf(fmt, arguments);
    va_end(arguments);
    return 0;
}

static BOOL output_error_string(DWORD error)
{
    LPWSTR pBuffer;
    if (FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM |
            FORMAT_MESSAGE_IGNORE_INSERTS | FORMAT_MESSAGE_ALLOCATE_BUFFER,
            NULL, error, 0, (LPWSTR)&pBuffer, 0, NULL))
    {
        output_write(pBuffer, lstrlenW(pBuffer));
        LocalFree(pBuffer);
        return TRUE;
    }
    return FALSE;
}

static BOOL net_use(int argc, const WCHAR* argv[])
{
    USE_INFO_2 *buffer, *connection;
    DWORD read, total, resume_handle, rc, i;
    WCHAR* status[STRING_RECONN-STRING_OK+1];
    resume_handle = 0;
    buffer = NULL;

    if(argc<3)
    {
        HMODULE hmod = GetModuleHandleW(NULL);

        /* Load the status strings */
        for (i = 0; i < ARRAY_SIZE(status); i++)
        {
            status[i] = HeapAlloc(GetProcessHeap(), 0, 1024 * sizeof(**status));
            LoadStringW(hmod, STRING_OK+i, status[i], 1024);
        }

        do {
            rc = NetUseEnum(NULL, 2, (BYTE **) &buffer, 2048, &read, &total, &resume_handle);
            if (rc != ERROR_MORE_DATA && rc != ERROR_SUCCESS)
            {
                break;
            }

	    if(total == 0)
	    {
	        output_string(STRING_NO_ENTRIES);
		break;
	    }

            output_string(STRING_USE_HEADER);
            for (i = 0, connection = buffer; i < read; ++i, ++connection)
                output_string(STRING_USE_ENTRY, status[connection->ui2_status], connection->ui2_local,
				connection->ui2_remote, connection->ui2_refcount);

            if (buffer != NULL) NetApiBufferFree(buffer);
        } while (rc == ERROR_MORE_DATA);

        /* Release the status strings */
        for (i = 0; i < ARRAY_SIZE(status); i++)
            HeapFree(GetProcessHeap(), 0, status[i]);

	return TRUE;
    }

    return FALSE;
}

static BOOL net_enum_services(void)
{
    SC_HANDLE SCManager;
    LPENUM_SERVICE_STATUS_PROCESSW services;
    DWORD size, i, count, resume;
    BOOL success = FALSE;

    SCManager = OpenSCManagerW(NULL, NULL, SC_MANAGER_ALL_ACCESS);
    if(!SCManager)
    {
        output_string(STRING_NO_SCM);
        return FALSE;
    }

    EnumServicesStatusExW(SCManager, SC_ENUM_PROCESS_INFO, SERVICE_WIN32, SERVICE_ACTIVE, NULL, 0, &size, &count, NULL, NULL);
    if(GetLastError() != ERROR_MORE_DATA)
    {
        output_error_string(GetLastError());
        goto end;
    }
    services = HeapAlloc(GetProcessHeap(), 0, size);
    resume = 0;
    if(!EnumServicesStatusExW(SCManager, SC_ENUM_PROCESS_INFO, SERVICE_WIN32, SERVICE_ACTIVE, (LPBYTE)services, size, &size, &count, &resume, NULL))
    {
        output_error_string(GetLastError());
        goto end;
    }
    output_string(STRING_RUNNING_HEADER);
    for(i = 0; i < count; i++)
    {
        output_printf(L"    %1\n", services[i].lpDisplayName);
        WINE_TRACE("service=%s state=%ld controls=%lx\n",
                   wine_dbgstr_w(services[i].lpServiceName),
                   services[i].ServiceStatusProcess.dwCurrentState,
                   services[i].ServiceStatusProcess.dwControlsAccepted);
    }
    success = TRUE;

 end:
    CloseServiceHandle(SCManager);
    return success;
}

static BOOL StopService(SC_HANDLE SCManager, SC_HANDLE serviceHandle)
{
    LPENUM_SERVICE_STATUSW dependencies = NULL;
    DWORD buffer_size = 0;
    DWORD count = 0, counter;
    BOOL result;
    SC_HANDLE dependent_serviceHandle;
    SERVICE_STATUS_PROCESS ssp;

    result = EnumDependentServicesW(serviceHandle, SERVICE_ACTIVE, dependencies, buffer_size, &buffer_size, &count);

    if(!result && (GetLastError() == ERROR_MORE_DATA))
    {
        dependencies = HeapAlloc(GetProcessHeap(), 0, buffer_size);
        if(EnumDependentServicesW(serviceHandle, SERVICE_ACTIVE, dependencies, buffer_size, &buffer_size, &count))
        {
            for(counter = 0; counter < count; counter++)
            {
                output_string(STRING_STOP_DEP, dependencies[counter].lpDisplayName);
                dependent_serviceHandle = OpenServiceW(SCManager, dependencies[counter].lpServiceName, SC_MANAGER_ALL_ACCESS);
                if(dependent_serviceHandle)
                {
                    result = StopService(SCManager, dependent_serviceHandle);
                    CloseServiceHandle(dependent_serviceHandle);
                }
                if(!result) output_string(STRING_CANT_STOP, dependencies[counter].lpDisplayName);
           }
        }
    }

    if(result) result = ControlService(serviceHandle, SERVICE_CONTROL_STOP, (LPSERVICE_STATUS)&ssp);
    HeapFree(GetProcessHeap(), 0, dependencies);
    return result;
}

/* WineExplorer: StartService returns before the service's first report, as on Windows; whether it runs is known once it is no longer
 * starting. It has 30 seconds, and again after each step that it reports. */
static BOOL wait_for_start(SC_HANDLE service)
{
    ULONGLONG since = GetTickCount64();
    SERVICE_STATUS status;
    DWORD check_point = 0;

    for (;;)
    {
        if (!QueryServiceStatus(service, &status)) return FALSE;
        if (status.dwCurrentState != SERVICE_START_PENDING) break;
        if (status.dwCheckPoint != check_point)
        {
            check_point = status.dwCheckPoint;
            since = GetTickCount64();
        }
        if (GetTickCount64() - since > 30000)
        {
            SetLastError(ERROR_SERVICE_REQUEST_TIMEOUT);
            return FALSE;
        }
        Sleep(100);
    }
    if (status.dwCurrentState != SERVICE_STOPPED) return TRUE;
    SetLastError(status.dwWin32ExitCode ? status.dwWin32ExitCode : ERROR_SERVICE_NOT_ACTIVE);
    return FALSE;
}

static BOOL net_service(int operation, const WCHAR* service_name)
{
    SC_HANDLE SCManager, serviceHandle;
    BOOL result = FALSE;
    WCHAR service_display_name[4096];
    DWORD buffer_size;

    SCManager = OpenSCManagerW(NULL, NULL, SC_MANAGER_ALL_ACCESS);
    if(!SCManager)
    {
        output_string(STRING_NO_SCM);
        return FALSE;
    }
    serviceHandle = OpenServiceW(SCManager, service_name, SC_MANAGER_ALL_ACCESS);
    if(!serviceHandle)
    {
        output_string(STRING_NO_SVCHANDLE);
        CloseServiceHandle(SCManager);
        return FALSE;
    }

    buffer_size = ARRAY_SIZE(service_display_name);
    GetServiceDisplayNameW(SCManager, service_name, service_display_name, &buffer_size);
    if (!service_display_name[0]) lstrcpyW(service_display_name, service_name);

    switch(operation)
    {
    case NET_START:
        output_string(STRING_START_SVC, service_display_name);
        result = StartServiceW(serviceHandle, 0, NULL) && wait_for_start(serviceHandle);

        if(result) output_string(STRING_START_SVC_SUCCESS, service_display_name);
        else
        {
            if (!output_error_string(GetLastError()))
                output_string(STRING_START_SVC_FAIL, service_display_name);
        }
        break;
    case NET_STOP:
        output_string(STRING_STOP_SVC, service_display_name);
        result = StopService(SCManager, serviceHandle);

        if(result) output_string(STRING_STOP_SVC_SUCCESS, service_display_name);
        else
        {
            if (!output_error_string(GetLastError()))
                output_string(STRING_STOP_SVC_FAIL, service_display_name);
        }
        break;
    }

    CloseServiceHandle(serviceHandle);
    CloseServiceHandle(SCManager);
    return result;
}

static BOOL arg_is(const WCHAR* str1, const WCHAR* str2)
{
    return CompareStringW(LOCALE_USER_DEFAULT, NORM_IGNORECASE, str1, -1, str2, -1) == CSTR_EQUAL;
}

/* WineExplorer: "net accounts" (NetUserModals levels 0, 1 and 3):
 * /forcelogoff:{minutes|NO}, /minpwage:days, /maxpwage:{days|UNLIMITED}, /minpwlen:N, /uniquepw:N,
 * /lockoutthreshold:N (0 or NEVER: no lockout), /lockoutduration:minutes, /lockoutwindow:minutes.
 * /sync and /domain are for domain controllers: refused here. The password settings are kept, and shown, but
 * nothing enforces them: the host's PAM owns password length and age. */
static BOOL net_accounts(int argc, const WCHAR* argv[])
{
    static const WCHAR *names[] =
    {
        L"/lockoutthreshold:", L"/lockoutduration:", L"/lockoutwindow:",
        L"/forcelogoff:", L"/minpwage:", L"/maxpwage:", L"/minpwlen:", L"/uniquepw:"
    };
    enum { LOCK_THRESHOLD, LOCK_DURATION, LOCK_WINDOW, FORCE_LOGOFF, MIN_AGE, MAX_AGE, MIN_LEN, UNIQUE };
    static const DWORD limits[] = { 99999, 99999, 99999, 99999, 998, 999, 14, 24 };
    USER_MODALS_INFO_0 *info0, set0;
    USER_MODALS_INFO_1 *info1;
    USER_MODALS_INFO_3 *info, set;
    NET_API_STATUS status;
    BOOL change = FALSE, change0 = FALSE, change3 = FALSE;
    WCHAR line[256], *end;
    DWORD parm = 0;
    int i, j;

    if ((status = NetUserModalsGet(NULL, 3, (BYTE **)&info)))
    {
        output_error_string(status);
        return FALSE;
    }
    set = *info;
    NetApiBufferFree(info);
    if ((status = NetUserModalsGet(NULL, 0, (BYTE **)&info0)))
    {
        output_error_string(status);
        return FALSE;
    }
    set0 = *info0;
    NetApiBufferFree(info0);

    for (i = 2; i < argc; i++)
    {
        const WCHAR *value = NULL;
        DWORD number;

        if (arg_is(argv[i], L"/sync") || arg_is(argv[i], L"/domain"))
        {
            output_error_string(ERROR_NOT_SUPPORTED);
            return FALSE;
        }
        for (j = 0; j < ARRAY_SIZE(names); j++)
            if (!wcsnicmp(argv[i], names[j], lstrlenW(names[j]))) break;
        if (j < ARRAY_SIZE(names)) value = argv[i] + lstrlenW(names[j]);
        if (value && ((j == LOCK_THRESHOLD && arg_is(value, L"never")) || (j == FORCE_LOGOFF && arg_is(value, L"no")) ||
                      (j == MAX_AGE && arg_is(value, L"unlimited"))))
            number = j == LOCK_THRESHOLD ? 0 : 0xffffffff;
        else
        {
            number = value ? wcstoul(value, &end, 10) : 0;
            if (!value || end == value || *end || number > limits[j] || (j == MAX_AGE && !number) ||
                (j == FORCE_LOGOFF && !number))
            {
                output_string(STRING_USAGE);
                return FALSE;
            }
        }
        change = TRUE;
        switch (j)
        {
        case LOCK_THRESHOLD: set.usrmod3_lockout_threshold = number; change3 = TRUE; break;
        case LOCK_DURATION: set.usrmod3_lockout_duration = number ? number * 60 : 0xffffffff; change3 = TRUE; break;
        case LOCK_WINDOW: set.usrmod3_lockout_observation_window = number * 60; change3 = TRUE; break;
        case FORCE_LOGOFF: set0.usrmod0_force_logoff = number == 0xffffffff ? number : number * 60; change0 = TRUE; break;
        case MIN_AGE: set0.usrmod0_min_passwd_age = number * 86400; change0 = TRUE; break;
        case MAX_AGE: set0.usrmod0_max_passwd_age = number == 0xffffffff ? number : number * 86400; change0 = TRUE; break;
        case MIN_LEN: set0.usrmod0_min_passwd_len = number; change0 = TRUE; break;
        case UNIQUE: set0.usrmod0_password_hist_len = number; change0 = TRUE; break;
        }
    }

    if (change)
    {
        if (change0 && (status = NetUserModalsSet(NULL, 0, (BYTE *)&set0, &parm)))
        {
            output_error_string(status);
            return FALSE;
        }
        if (change3 && (status = NetUserModalsSet(NULL, 3, (BYTE *)&set, NULL)))
        {
            output_error_string(status);
            return FALSE;
        }
    }
    else
    {
        if (set0.usrmod0_force_logoff != 0xffffffff)
            swprintf(line, ARRAY_SIZE(line), L"Force user logoff how long after time expires?:       %u\n",
                     set0.usrmod0_force_logoff / 60);
        else
            swprintf(line, ARRAY_SIZE(line), L"Force user logoff how long after time expires?:       Never\n");
        output_write(line, lstrlenW(line));
        swprintf(line, ARRAY_SIZE(line), L"Minimum password age (days):                          %u\n",
                 set0.usrmod0_min_passwd_age / 86400);
        output_write(line, lstrlenW(line));
        if (set0.usrmod0_max_passwd_age != 0xffffffff)
            swprintf(line, ARRAY_SIZE(line), L"Maximum password age (days):                          %u\n",
                     set0.usrmod0_max_passwd_age / 86400);
        else
            swprintf(line, ARRAY_SIZE(line), L"Maximum password age (days):                          Unlimited\n");
        output_write(line, lstrlenW(line));
        swprintf(line, ARRAY_SIZE(line), L"Minimum password length:                              %u\n",
                 set0.usrmod0_min_passwd_len);
        output_write(line, lstrlenW(line));
        if (set0.usrmod0_password_hist_len)
            swprintf(line, ARRAY_SIZE(line), L"Length of password history maintained:                %u\n",
                     set0.usrmod0_password_hist_len);
        else
            swprintf(line, ARRAY_SIZE(line), L"Length of password history maintained:                None\n");
        output_write(line, lstrlenW(line));
        if (set.usrmod3_lockout_threshold)
            swprintf(line, ARRAY_SIZE(line), L"Lockout threshold:                                    %u\n",
                     set.usrmod3_lockout_threshold);
        else
            swprintf(line, ARRAY_SIZE(line), L"Lockout threshold:                                    Never\n");
        output_write(line, lstrlenW(line));
        if (set.usrmod3_lockout_duration != 0xffffffff)
            swprintf(line, ARRAY_SIZE(line), L"Lockout duration (minutes):                           %u\n",
                     set.usrmod3_lockout_duration / 60);
        else
            swprintf(line, ARRAY_SIZE(line), L"Lockout duration (minutes):                           Never\n");
        output_write(line, lstrlenW(line));
        swprintf(line, ARRAY_SIZE(line), L"Lockout observation window (minutes):                 %u\n",
                 set.usrmod3_lockout_observation_window / 60);
        output_write(line, lstrlenW(line));
        if (!(status = NetUserModalsGet(NULL, 1, (BYTE **)&info1)))
        {
            swprintf(line, ARRAY_SIZE(line), L"Computer role:                                        %s\n",
                     info1->usrmod1_role == 3 ? L"PRIMARY" : info1->usrmod1_role == 2 ? L"BACKUP" : L"WORKSTATION");
            output_write(line, lstrlenW(line));
            NetApiBufferFree(info1);
        }
    }
    swprintf(line, ARRAY_SIZE(line), L"The command completed successfully.\n\n");
    output_write(line, lstrlenW(line));
    return TRUE;
}

int __cdecl wmain(int argc, const WCHAR* argv[])
{
    BOOL switch_yes = FALSE;
    BOOL switch_no = FALSE;
    int i;

    for (i = 1; i < argc; i++)
    {
        if (arg_is(argv[i], L"/y") || arg_is(argv[i], L"/ye") || arg_is(argv[i], L"/yes"))
            switch_yes = TRUE;
        else if (arg_is(argv[i], L"/n") || arg_is(argv[i], L"/no"))
            switch_no = TRUE;
        else
            continue;

        /* remove the argument */
        memmove( &argv[i], &argv[i + 1], (argc - i) * sizeof(*argv) );
        i--;
        argc--;
    }

    if (switch_yes && switch_no)
    {
        output_string(STRING_CONFLICT_SWITCHES);
        return 1;
    }

    if (argc < 2)
    {
        output_string(STRING_USAGE);
        return 1;
    }

    if(arg_is(argv[1], L"help"))
    {
        if(argc > 3)
        {
            output_string(STRING_USAGE);
            return 1;
        }
        if(argc == 2)
            output_string(STRING_USAGE);
        else if(arg_is(argv[2], L"start"))
            output_string(STRING_START_USAGE);
        else if(arg_is(argv[2], L"stop"))
            output_string(STRING_STOP_USAGE);
        else
            output_string(STRING_USAGE);
    }
    else if(arg_is(argv[1], L"start"))
    {
        if(argc > 3)
        {
            output_string(STRING_START_USAGE);
            return 1;
        }
        if (argc == 2)
        {
            if (!net_enum_services())
                return 1;
        }
        else if(arg_is(argv[2], L"/help"))
            output_string(STRING_START_USAGE);
        else if(!net_service(NET_START, argv[2]))
            return 1;
    }
    else if(arg_is(argv[1], L"stop"))
    {
        if(argc != 3)
        {
            output_string(STRING_STOP_USAGE);
            return 1;
        }
        if(arg_is(argv[2], L"/help"))
            output_string(STRING_STOP_USAGE);
        else if(!net_service(NET_STOP, argv[2]))
            return 2;
    }
    else if(arg_is(argv[1], L"use"))
    {
        if(!net_use(argc, argv)) return 1;
    }
    else if(arg_is(argv[1], L"accounts"))
    {
        if(!net_accounts(argc, argv)) return 2;
    }
    else
        output_string(STRING_USAGE);

    return 0;
}

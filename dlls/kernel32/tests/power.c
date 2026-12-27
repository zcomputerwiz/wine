/*
 * Unit tests for power management functions
 *
 * Copyright (c) 2019 Alex Henrie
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

#include "ntstatus.h"
#define WIN32_NO_STATUS
#include "wine/test.h"
#include "winternl.h"

#ifndef ES_AWAYMODE_REQUIRED
#define ES_AWAYMODE_REQUIRED 0x00000040
#endif

static NTSTATUS (WINAPI *pNtPowerInformation)( POWER_INFORMATION_LEVEL, PVOID, ULONG, PVOID, ULONG );
static NTSTATUS (WINAPI *pNtSetThreadExecutionState)( EXECUTION_STATE, EXECUTION_STATE * );
static HANDLE (WINAPI *pPowerCreateRequest)( REASON_CONTEXT * );
static BOOL (WINAPI *pPowerSetRequest)( HANDLE, POWER_REQUEST_TYPE );
static BOOL (WINAPI *pPowerClearRequest)( HANDLE, POWER_REQUEST_TYPE );

static ULONG get_system_exec_state(void)
{
    ULONG state = 0xdeadbeef;
    NTSTATUS status;

    if (!pNtPowerInformation) return 0;
    status = pNtPowerInformation( SystemExecutionState, NULL, 0, &state, sizeof(state) );
    ok( !status, "NtPowerInformation(SystemExecutionState) failed: %#lx\n", status );
    /* S2: ES_USER_PRESENT stays set in SystemExecutionState for .NET callers */
    ok( (state & ES_USER_PRESENT) != 0, "expected ES_USER_PRESENT in %#lx\n", state );
    return state;
}

static DWORD WINAPI exec_state_thread( void *arg )
{
    HANDLE *events = arg;
    EXECUTION_STATE prev;

    prev = SetThreadExecutionState( ES_CONTINUOUS | ES_DISPLAY_REQUIRED );
    ok( prev == ES_CONTINUOUS, "thread initial state %#lx, expected ES_CONTINUOUS\n", prev );
    SetEvent( events[0] );
    WaitForSingleObject( events[1], 5000 );
    return 0;
}

static DWORD WINAPI power_req_thread( void *arg )
{
    HANDLE req = arg;
    BOOL ret;

    ret = pPowerSetRequest( req, PowerRequestDisplayRequired );
    ok( ret, "PowerSetRequest failed: %lu\n", GetLastError() );
    return 0;
}

static void test_SetThreadExecutionState(void)
{
    EXECUTION_STATE prev, old;
    HANDLE events[2], thread, req;
    REASON_CONTEXT ctx;
    NTSTATUS status;
    ULONG sys_state;
    BOOL ret;

    /* initial state is ES_CONTINUOUS */
    prev = SetThreadExecutionState( ES_CONTINUOUS | ES_DISPLAY_REQUIRED );
    ok( prev == ES_CONTINUOUS, "initial state %#lx, expected ES_CONTINUOUS\n", prev );
    sys_state = get_system_exec_state();
    ok( (sys_state & ES_DISPLAY_REQUIRED) != 0, "expected ES_DISPLAY_REQUIRED in %#lx\n", sys_state );

    /* replacing continuous state returns previous state and clears display */
    prev = SetThreadExecutionState( ES_CONTINUOUS | ES_SYSTEM_REQUIRED );
    ok( prev == (ES_CONTINUOUS | ES_DISPLAY_REQUIRED), "got %#lx\n", prev );
    sys_state = get_system_exec_state();
    ok( (sys_state & ES_SYSTEM_REQUIRED) != 0, "expected ES_SYSTEM_REQUIRED in %#lx\n", sys_state );
    ok( (sys_state & ES_DISPLAY_REQUIRED) == 0, "unexpected ES_DISPLAY_REQUIRED in %#lx\n", sys_state );

    /* one-shot without ES_CONTINUOUS returns current continuous state and does not change it */
    prev = SetThreadExecutionState( ES_DISPLAY_REQUIRED );
    ok( prev == (ES_CONTINUOUS | ES_SYSTEM_REQUIRED), "got %#lx\n", prev );
    sys_state = get_system_exec_state();
    ok( (sys_state & ES_SYSTEM_REQUIRED) != 0, "expected ES_SYSTEM_REQUIRED in %#lx\n", sys_state );
    ok( (sys_state & ES_DISPLAY_REQUIRED) == 0, "one-shot must not hold ES_DISPLAY_REQUIRED: %#lx\n", sys_state );

    /* clear */
    prev = SetThreadExecutionState( ES_CONTINUOUS );
    ok( prev == (ES_CONTINUOUS | ES_SYSTEM_REQUIRED), "got %#lx\n", prev );
    sys_state = get_system_exec_state();
    ok( (sys_state & (ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED)) == 0, "expected cleared state, got %#lx\n", sys_state );

    /* 0 changes nothing and tells the state */
    prev = SetThreadExecutionState( 0 );
    ok( prev == ES_CONTINUOUS, "got %#lx\n", prev );

    /* invalid values fail */
    SetLastError( 0xdeadbeef );
    prev = SetThreadExecutionState( 0x100 );
    ok( prev == 0, "expected 0 for invalid bit, got %#lx\n", prev );
    ok( GetLastError() == ERROR_INVALID_PARAMETER, "got error %lu\n", GetLastError() );
    prev = SetThreadExecutionState( ES_CONTINUOUS | ES_USER_PRESENT );
    ok( prev == 0, "expected 0 for ES_USER_PRESENT, got %#lx\n", prev );
    prev = SetThreadExecutionState( ES_CONTINUOUS | 0x100 );
    ok( prev == 0, "expected 0 for continuous invalid bit, got %#lx\n", prev );
    prev = SetThreadExecutionState( ES_AWAYMODE_REQUIRED );
    ok( prev == 0, "expected 0 for ES_AWAYMODE_REQUIRED without ES_CONTINUOUS, got %#lx\n", prev );

    if (pNtSetThreadExecutionState)
    {
        old = 0xdeadbeef;
        status = pNtSetThreadExecutionState( 0, &old );
        ok( !status, "got %#lx\n", status );
        ok( old == ES_CONTINUOUS, "got %#lx\n", old );
        status = pNtSetThreadExecutionState( 0x100, &old );
        ok( status == STATUS_INVALID_PARAMETER, "got %#lx\n", status );
        status = pNtSetThreadExecutionState( ES_CONTINUOUS, NULL );
        ok( status == STATUS_INVALID_PARAMETER || status == STATUS_ACCESS_VIOLATION, "got %#lx\n", status );
    }

    /* thread scoping: cleared automatically when the thread ends */
    events[0] = CreateEventW( NULL, TRUE, FALSE, NULL );
    events[1] = CreateEventW( NULL, TRUE, FALSE, NULL );
    thread = CreateThread( NULL, 0, exec_state_thread, events, 0, NULL );
    ok( thread != NULL, "CreateThread failed\n" );
    WaitForSingleObject( events[0], 5000 );
    sys_state = get_system_exec_state();
    ok( (sys_state & ES_DISPLAY_REQUIRED) != 0, "expected thread hold in %#lx\n", sys_state );
    SetEvent( events[1] );
    WaitForSingleObject( thread, 5000 );
    CloseHandle( thread );
    CloseHandle( events[0] );
    CloseHandle( events[1] );
    sys_state = get_system_exec_state();
    ok( (sys_state & ES_DISPLAY_REQUIRED) == 0, "ended thread must release ES_DISPLAY_REQUIRED, got %#lx\n", sys_state );

    /* PowerCreateRequest / PowerSetRequest / PowerClearRequest survive requesting thread exit */
    if (pPowerCreateRequest && pPowerSetRequest && pPowerClearRequest)
    {
        memset( &ctx, 0, sizeof(ctx) );
        ctx.Version = POWER_REQUEST_CONTEXT_VERSION;
        SetLastError( 0xdeadbeef );
        req = pPowerCreateRequest( &ctx );
        ok( req == INVALID_HANDLE_VALUE, "got %p for a context without flags\n", req );
        ok( GetLastError() == ERROR_INVALID_PARAMETER, "got error %lu\n", GetLastError() );
        ctx.Flags = POWER_REQUEST_CONTEXT_SIMPLE_STRING;
        ctx.Reason.SimpleReasonString = (WCHAR *)L"test";
        req = pPowerCreateRequest( &ctx );
        ok( req != INVALID_HANDLE_VALUE && req != NULL, "PowerCreateRequest failed: %lu\n", GetLastError() );
        if (req && req != INVALID_HANDLE_VALUE)
        {
            SetLastError( 0xdeadbeef );
            ret = pPowerClearRequest( req, PowerRequestDisplayRequired );
            ok( !ret, "cleared a request that was not set\n" );
            ok( GetLastError() == ERROR_NOT_SUPPORTED, "got error %lu\n", GetLastError() );
            thread = CreateThread( NULL, 0, power_req_thread, req, 0, NULL );
            ok( thread != NULL, "CreateThread failed\n" );
            WaitForSingleObject( thread, 5000 );
            CloseHandle( thread );
            sys_state = get_system_exec_state();
            ok( (sys_state & ES_DISPLAY_REQUIRED) != 0, "PowerRequest must survive thread exit, got %#lx\n", sys_state );
            ret = pPowerClearRequest( req, PowerRequestDisplayRequired );
            ok( ret, "PowerClearRequest failed: %lu\n", GetLastError() );
            sys_state = get_system_exec_state();
            ok( (sys_state & ES_DISPLAY_REQUIRED) == 0, "PowerClearRequest must release, got %#lx\n", sys_state );
            ret = pPowerSetRequest( req, PowerRequestSystemRequired );
            ok( ret, "PowerSetRequest failed: %lu\n", GetLastError() );
            sys_state = get_system_exec_state();
            ok( (sys_state & ES_SYSTEM_REQUIRED) != 0, "expected ES_SYSTEM_REQUIRED, got %#lx\n", sys_state );
            CloseHandle( req );
            sys_state = get_system_exec_state();
            ok( (sys_state & ES_SYSTEM_REQUIRED) == 0, "CloseHandle must release PowerRequest, got %#lx\n", sys_state );
        }
    }
    else
        win_skip( "Power*Request not available\n" );
}

static void test_child_kill_releases_state( char *argv0 )
{
    HANDLE ready;
    PROCESS_INFORMATION pi;
    STARTUPINFOA si = { sizeof(si) };
    char cmd[MAX_PATH + 64];
    ULONG sys_state;
    DWORD wait;

    ready = CreateEventA( NULL, TRUE, FALSE, "Local\\wex_exec_state_child_ready" );
    ok( ready != NULL, "CreateEventA failed\n" );
    sprintf( cmd, "\"%s\" power hold_exec", argv0 );
    if (!CreateProcessA( NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi ))
    {
        skip( "CreateProcessA failed: %lu\n", GetLastError() );
        CloseHandle( ready );
        return;
    }
    wait = WaitForSingleObject( ready, 5000 );
    ok( wait == WAIT_OBJECT_0, "child did not signal ready (%lu)\n", wait );
    sys_state = get_system_exec_state();
    ok( (sys_state & (ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED)) == (ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED),
        "expected child hold in %#lx\n", sys_state );
    TerminateProcess( pi.hProcess, 1 );
    WaitForSingleObject( pi.hProcess, 5000 );
    CloseHandle( pi.hProcess );
    CloseHandle( pi.hThread );
    CloseHandle( ready );
    sys_state = get_system_exec_state();
    ok( (sys_state & (ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED)) == 0,
        "killed child must release state, got %#lx\n", sys_state );
}

void test_GetSystemPowerStatus(void)
{
    SYSTEM_POWER_STATUS ps;
    BOOL ret;
    BYTE capacity_flags, expected_capacity_flags;

    if (0) /* crashes */
        GetSystemPowerStatus(NULL);

    memset(&ps, 0x23, sizeof(ps));
    ret = GetSystemPowerStatus(&ps);
    ok(ret == TRUE, "expected TRUE\n");

    if (ps.BatteryFlag == BATTERY_FLAG_UNKNOWN)
    {
        skip("GetSystemPowerStatus not implemented or not working\n");
        return;
    }
    else if (ps.BatteryFlag != BATTERY_FLAG_NO_BATTERY)
    {
        trace("battery detected\n");
        expected_capacity_flags = 0;
        if (ps.BatteryLifePercent > 66)
            expected_capacity_flags |= BATTERY_FLAG_HIGH;
        if (ps.BatteryLifePercent < 33)
            expected_capacity_flags |= BATTERY_FLAG_LOW;
        if (ps.BatteryLifePercent < 5)
            expected_capacity_flags |= BATTERY_FLAG_CRITICAL;
        capacity_flags = (ps.BatteryFlag & ~BATTERY_FLAG_CHARGING);
        ok(capacity_flags == expected_capacity_flags,
           "expected %u%%-charged battery to have capacity flags 0x%02x, got 0x%02x\n",
           ps.BatteryLifePercent, expected_capacity_flags, capacity_flags);
        ok(ps.BatteryLifeTime <= ps.BatteryFullLifeTime,
           "expected BatteryLifeTime %lu to be less than or equal to BatteryFullLifeTime %lu\n",
           ps.BatteryLifeTime, ps.BatteryFullLifeTime);
        if (ps.BatteryFlag & BATTERY_FLAG_CHARGING)
        {
            ok(ps.BatteryLifeTime == BATTERY_LIFE_UNKNOWN,
               "expected BatteryLifeTime to be -1 when charging, got %lu\n", ps.BatteryLifeTime);
            ok(ps.BatteryFullLifeTime == BATTERY_LIFE_UNKNOWN,
               "expected BatteryFullLifeTime to be -1 when charging, got %lu\n", ps.BatteryFullLifeTime);
        }
    }
    else
    {
        trace("no battery detected\n");
        ok(ps.ACLineStatus == AC_LINE_ONLINE,
           "expected ACLineStatus to be 1, got %u\n", ps.ACLineStatus);
        ok(ps.BatteryLifePercent == BATTERY_PERCENTAGE_UNKNOWN,
           "expected BatteryLifePercent to be -1, got %u\n", ps.BatteryLifePercent);
        ok(ps.BatteryLifeTime == BATTERY_LIFE_UNKNOWN,
           "expected BatteryLifeTime to be -1, got %lu\n", ps.BatteryLifeTime);
        ok(ps.BatteryFullLifeTime == BATTERY_LIFE_UNKNOWN,
           "expected BatteryFullLifeTime to be -1, got %lu\n", ps.BatteryFullLifeTime);
    }
}

START_TEST(power)
{
    char **argv;
    int argc;

    argc = winetest_get_mainargs( &argv );
    if (argc >= 3 && !strcmp( argv[2], "hold_exec" ))
    {
        HANDLE ready = OpenEventA( EVENT_MODIFY_STATE, FALSE, "Local\\wex_exec_state_child_ready" );
        SetThreadExecutionState( ES_CONTINUOUS | ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED );
        if (ready) { SetEvent( ready ); CloseHandle( ready ); }
        Sleep( 10000 );
        return;
    }

    pNtPowerInformation = (void *)GetProcAddress( GetModuleHandleA( "ntdll.dll" ), "NtPowerInformation" );
    pNtSetThreadExecutionState = (void *)GetProcAddress( GetModuleHandleA( "ntdll.dll" ), "NtSetThreadExecutionState" );
    pPowerCreateRequest = (void *)GetProcAddress( GetModuleHandleA( "kernel32.dll" ), "PowerCreateRequest" );
    pPowerSetRequest = (void *)GetProcAddress( GetModuleHandleA( "kernel32.dll" ), "PowerSetRequest" );
    pPowerClearRequest = (void *)GetProcAddress( GetModuleHandleA( "kernel32.dll" ), "PowerClearRequest" );

    test_GetSystemPowerStatus();
    test_SetThreadExecutionState();
    test_child_kill_releases_state( argv[0] );
}

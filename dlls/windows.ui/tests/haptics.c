/*
 * Copyright 2026 WineExplorer contributors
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
/* InputHapticsManager is UniversalApiContract 19; the same value is in ../haptics.c and ../main.c */
#define WINDOWS_FOUNDATION_UNIVERSALAPICONTRACT_VERSION 0x130000
#include <stdarg.h>

#include "windef.h"
#include "winbase.h"
#include "winstring.h"

#include "roapi.h"

#define WIDL_using_Windows_Foundation
#include "windows.foundation.h"
#define WIDL_using_Windows_Devices_Haptics
#include "windows.devices.haptics.h"

#include "wine/test.h"

/* accountssettings.c owns the module's interface identifiers (initguid.h) */
static const IID iid_statics = {0x7bb40f77, 0xe187, 0x5322, {0x84, 0x4e, 0xaa, 0x58, 0x22, 0x3c, 0x28, 0x1a}};

/* the values of a Windows 11 machine without a haptic device */
static void test_InputHapticsManager( const char *apartment )
{
    static const WCHAR *name = L"Windows.Devices.Haptics.InputHapticsManager";
    IInputHapticsManager *manager = NULL, *other = NULL;
    IInputHapticsManagerStatics *statics;
    ISimpleHapticsController *controller;
    HapticDeviceType type;
    IInspectable *agile;
    boolean value;
    HSTRING str;
    UINT32 tid;
    HRESULT hr;

    winetest_push_context( "%s", apartment );
    hr = WindowsCreateString( name, wcslen( name ), &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = RoGetActivationFactory( str, &iid_statics, (void **)&statics );
    WindowsDeleteString( str );
    ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ) /* before Windows 11 24H2 */, "got hr %#lx.\n", hr );
    if (FAILED( hr ))
    {
        win_skip( "InputHapticsManager is not available.\n" );
        winetest_pop_context();
        return;
    }

    value = 0xcc;
    hr = IInputHapticsManagerStatics_IsSupported( statics, &value );
    ok( hr == S_OK && value == TRUE, "got hr %#lx, value %u.\n", hr, value );
    value = 0xcc;
    hr = IInputHapticsManagerStatics_IsHapticDevicePresent( statics, &value );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (value) skip( "a haptic device is present.\n" );

    hr = IInputHapticsManagerStatics_GetForCurrentThread( statics, &manager );
    ok( hr == S_OK && manager, "got hr %#lx, manager %p.\n", hr, manager );
    hr = IInputHapticsManagerStatics_TryGetForThread( statics, GetCurrentThreadId(), &other );
    ok( hr == S_OK && other == manager, "got hr %#lx, manager %p, not %p.\n", hr, other, manager );
    if (other) IInputHapticsManager_Release( other );
    other = (IInputHapticsManager *)0xdeadbeef;
    hr = IInputHapticsManagerStatics_TryGetForThread( statics, 0x7fffffff, &other );
    ok( hr == S_OK && !other, "got hr %#lx, manager %p.\n", hr, other );

    if (manager)
    {
        hr = IInputHapticsManager_get_ThreadId( manager, &tid );
        ok( hr == S_OK && tid == GetCurrentThreadId(), "got hr %#lx, thread %#x.\n", hr, tid );
        if (!value)
        {
            hr = IInputHapticsManager_get_CurrentHapticsControllerDeviceType( manager, &type );
            ok( hr == S_OK && type == HapticDeviceType_None, "got hr %#lx, type %d.\n", hr, type );
            controller = (ISimpleHapticsController *)0xdeadbeef;
            hr = IInputHapticsManager_get_CurrentHapticsController( manager, &controller );
            ok( hr == S_OK && !controller, "got hr %#lx, controller %p.\n", hr, controller );
            value = 0xcc;
            hr = IInputHapticsManager_TrySendHapticWaveform( manager, 0x1013, 0x1013, &value );
            ok( hr == S_OK && value == FALSE, "got hr %#lx, value %u.\n", hr, value );
        }
        hr = IInputHapticsManager_QueryInterface( manager, &IID_IAgileObject, (void **)&agile );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        if (SUCCEEDED( hr )) IInspectable_Release( agile );
        IInputHapticsManager_Release( manager );
    }
    IInputHapticsManagerStatics_Release( statics );
    winetest_pop_context();
}

static IInputHapticsManagerStatics *exit_statics;
static IInputHapticsManager *exit_manager;

static DWORD WINAPI exit_thread( void *arg )
{
    HRESULT hr;

    RoInitialize( RO_INIT_MULTITHREADED );
    hr = IInputHapticsManagerStatics_GetForCurrentThread( exit_statics, &exit_manager );
    ok( hr == S_OK && exit_manager, "got hr %#lx, manager %p.\n", hr, exit_manager );
    RoUninitialize();
    return 0;
}

/* a thread that has exited has no manager, also while a caller holds the one it had */
static void test_exited_thread(void)
{
    static const WCHAR *name = L"Windows.Devices.Haptics.InputHapticsManager";
    IInputHapticsManager *manager = (IInputHapticsManager *)0xdeadbeef;
    HANDLE thread;
    HSTRING str;
    UINT32 tid;
    DWORD id;
    HRESULT hr;

    WindowsCreateString( name, wcslen( name ), &str );
    hr = RoGetActivationFactory( str, &iid_statics, (void **)&exit_statics );
    WindowsDeleteString( str );
    if (FAILED( hr ))
    {
        win_skip( "InputHapticsManager is not available.\n" );
        return;
    }
    thread = CreateThread( NULL, 0, exit_thread, NULL, 0, &id );
    WaitForSingleObject( thread, INFINITE );
    CloseHandle( thread );
    if (exit_manager)
    {
        hr = IInputHapticsManager_get_ThreadId( exit_manager, &tid );
        ok( hr == S_OK && tid == id, "got hr %#lx, thread %#x.\n", hr, tid );
    }
    hr = IInputHapticsManagerStatics_TryGetForThread( exit_statics, id, &manager );
    ok( hr == S_OK && !manager, "got hr %#lx, manager %p.\n", hr, manager );
    if (exit_manager) IInputHapticsManager_Release( exit_manager );
    IInputHapticsManagerStatics_Release( exit_statics );
}

static DWORD WINAPI sta_thread( void *arg )
{
    RoInitialize( RO_INIT_SINGLETHREADED );
    test_InputHapticsManager( "STA" );
    RoUninitialize();
    return 0;
}

START_TEST(haptics)
{
    HANDLE thread;

    RoInitialize( RO_INIT_MULTITHREADED );
    test_InputHapticsManager( "MTA" );
    thread = CreateThread( NULL, 0, sta_thread, NULL, 0, NULL );
    WaitForSingleObject( thread, INFINITE );
    CloseHandle( thread );
    test_exited_thread();
    RoUninitialize();
}

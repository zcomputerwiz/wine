/*
 * Copyright 2026 Zhiyi Zhang for CodeWeavers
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
#define COBJMACROS
#include "initguid.h"
#include "windef.h"
#include "winbase.h"
#include "winstring.h"
#include "roapi.h"
#include "winuser.h"
#include "wine/test.h"
#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Graphics_Display
#include "windows.graphics.display.h"
#define WIDL_using_Windows_UI_Core
#include "windows.ui.core.h"
#include "windows.ui.core.corewindow.interop.h"

#define check_interface( obj, iid, supported ) _check_interface( __LINE__, obj, iid, supported )
static void _check_interface( unsigned int line, void *obj, const IID *iid, BOOL supported )
{
    IUnknown *iface = obj, *unknown;
    HRESULT hr;

    hr = IUnknown_QueryInterface( iface, iid, (void **)&unknown );
    ok_(__FILE__, line)( hr == S_OK || (!supported && hr == E_NOINTERFACE), "Got unexpected hr %#lx.\n", hr );
    if (SUCCEEDED( hr ))
        IUnknown_Release( unknown );
}

static void test_DisplayInformationStatics(void)
{
    IDisplayInformationStatics *statics;
    DisplayOrientations orientations;
    IDisplayInformation *display;
    IActivationFactory *factory;
    HSTRING str = NULL;
    HRESULT hr;
    LONG ref;

    hr = WindowsCreateString( RuntimeClass_Windows_Graphics_Display_DisplayInformation,
                              wcslen( RuntimeClass_Windows_Graphics_Display_DisplayInformation ), &str );
    ok( hr == S_OK, "Got unexpected hr %#lx.\n", hr );
    hr = RoGetActivationFactory( str, &IID_IActivationFactory, (void **)&factory );
    WindowsDeleteString( str );
    ok( hr == S_OK || broken(hr == REGDB_E_CLASSNOTREG), "got hr %#lx.\n", hr );
    if (hr == REGDB_E_CLASSNOTREG)
    {
        win_skip( "%s runtimeclass not registered, skipping tests.\n",
                  wine_dbgstr_w(RuntimeClass_Windows_Graphics_Display_DisplayInformation) );
        return;
    }

    check_interface( factory, &IID_IUnknown, TRUE );
    check_interface( factory, &IID_IInspectable, TRUE );
    check_interface( factory, &IID_IActivationFactory, TRUE );
    check_interface( factory, &IID_IDisplayInformationStatics, TRUE );
    check_interface( factory, &IID_IAgileObject, FALSE );

    hr = IActivationFactory_QueryInterface( factory, &IID_IDisplayInformationStatics, (void **)&statics );
    ok( hr == S_OK, "Got unexpected hr %#lx.\n", hr );
    /* no view on this thread */
    display = (void *)0xdeadbeef;
    hr = IDisplayInformationStatics_GetForCurrentView( statics, &display );
    ok( hr == HRESULT_FROM_WIN32( ERROR_NOT_FOUND ), "Got unexpected hr %#lx.\n", hr );
    ok( !display, "Got unexpected display %p.\n", display );
    orientations = 0xdeadbeef;
    hr = IDisplayInformationStatics_get_AutoRotationPreferences( statics, &orientations );
    ok( hr == S_OK, "Got unexpected hr %#lx.\n", hr );
    ok( orientations == DisplayOrientations_None, "Got unexpected orientations %#x.\n", orientations );
    IDisplayInformationStatics_Release( statics );

    ref = IActivationFactory_Release( factory );
    ok(ref == 1, "Got unexpected refcount %ld.\n", ref);
}

struct display_event_handler
{
    ITypedEventHandler_DisplayInformation_IInspectable ITypedEventHandler_DisplayInformation_IInspectable_iface;
    LONG ref;
    LONG count;
    DWORD last_tid;
};

static HRESULT WINAPI display_handler_QueryInterface(
        ITypedEventHandler_DisplayInformation_IInspectable *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_ITypedEventHandler_DisplayInformation_IInspectable ))
    {
        *out = iface;
        ITypedEventHandler_DisplayInformation_IInspectable_AddRef( iface );
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI display_handler_AddRef( ITypedEventHandler_DisplayInformation_IInspectable *iface )
{
    struct display_event_handler *impl = CONTAINING_RECORD( iface, struct display_event_handler,
                                                            ITypedEventHandler_DisplayInformation_IInspectable_iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI display_handler_Release( ITypedEventHandler_DisplayInformation_IInspectable *iface )
{
    struct display_event_handler *impl = CONTAINING_RECORD( iface, struct display_event_handler,
                                                            ITypedEventHandler_DisplayInformation_IInspectable_iface );
    return InterlockedDecrement( &impl->ref );
}

static HRESULT WINAPI display_handler_Invoke( ITypedEventHandler_DisplayInformation_IInspectable *iface,
        IDisplayInformation *sender, IInspectable *args )
{
    struct display_event_handler *impl = CONTAINING_RECORD( iface, struct display_event_handler,
                                                            ITypedEventHandler_DisplayInformation_IInspectable_iface );
    InterlockedIncrement( &impl->count );
    impl->last_tid = GetCurrentThreadId();
    return S_OK;
}

static const ITypedEventHandler_DisplayInformation_IInspectableVtbl display_handler_vtbl =
{
    display_handler_QueryInterface,
    display_handler_AddRef,
    display_handler_Release,
    display_handler_Invoke,
};

static DWORD WINAPI display_events_thread( void *arg )
{
    HRESULT (WINAPI *create)( ICoreWindow ** ) = arg;
    struct display_event_handler dpi_handler = { { &display_handler_vtbl }, 1, 0, 0 };
    struct display_event_handler orient_handler = { { &display_handler_vtbl }, 1, 0, 0 };
    IDisplayInformationStatics *statics = NULL;
    IDisplayInformation *display = NULL;
    ICoreWindowInterop *interop = NULL;
    ICoreWindow *window = NULL;
    EventRegistrationToken dpi_tok = { 0 }, orient_tok = { 0 };
    RECT rc = { 0, 0, 200, 200 };
    HWND hwnd = NULL;
    HSTRING str = NULL;
    HRESULT hr;

    hr = RoInitialize( RO_INIT_SINGLETHREADED );
    ok( hr == S_OK, "RoInitialize(STA) failed: %#lx\n", hr );
    hr = create( &window );
    ok( hr == S_OK && window, "WineUICreateIslandCoreWindow failed: %#lx\n", hr );
    if (FAILED(hr) || !window) { RoUninitialize(); return 0; }

    hr = ICoreWindow_QueryInterface( window, &IID_ICoreWindowInterop, (void **)&interop );
    ok( hr == S_OK, "QI(ICoreWindowInterop) failed: %#lx\n", hr );
    ICoreWindowInterop_get_WindowHandle( interop, &hwnd );
    ICoreWindowInterop_Release( interop );
    ok( hwnd != NULL, "expected CoreWindow HWND\n" );

    hr = WindowsCreateString( RuntimeClass_Windows_Graphics_Display_DisplayInformation,
                              wcslen( RuntimeClass_Windows_Graphics_Display_DisplayInformation ), &str );
    hr = RoGetActivationFactory( str, &IID_IDisplayInformationStatics, (void **)&statics );
    WindowsDeleteString( str );
    ok( hr == S_OK, "RoGetActivationFactory failed: %#lx\n", hr );
    hr = IDisplayInformationStatics_GetForCurrentView( statics, &display );
    ok( hr == S_OK && display, "GetForCurrentView failed: %#lx\n", hr );

    hr = IDisplayInformation_add_DpiChanged( display,
            &dpi_handler.ITypedEventHandler_DisplayInformation_IInspectable_iface, &dpi_tok );
    ok( hr == S_OK && dpi_tok.value != 0, "add_DpiChanged failed: %#lx\n", hr );
    hr = IDisplayInformation_add_OrientationChanged( display,
            &orient_handler.ITypedEventHandler_DisplayInformation_IInspectable_iface, &orient_tok );
    ok( hr == S_OK && orient_tok.value != 0, "add_OrientationChanged failed: %#lx\n", hr );

    /* Sending WM_DPICHANGED with a different DPI must raise DpiChanged on the view thread */
    SendMessageW( hwnd, WM_DPICHANGED, MAKEWPARAM( 144, 144 ), (LPARAM)&rc );
    ok( dpi_handler.count == 1, "expected DpiChanged count 1, got %ld\n", dpi_handler.count );
    ok( dpi_handler.last_tid == GetCurrentThreadId(),
        "expected DpiChanged on thread %lu, got %lu\n", GetCurrentThreadId(), dpi_handler.last_tid );

    /* Same DPI again must not raise a duplicate DpiChanged */
    SendMessageW( hwnd, WM_DPICHANGED, MAKEWPARAM( 144, 144 ), (LPARAM)&rc );
    ok( dpi_handler.count == 1, "expected no duplicate DpiChanged, got %ld\n", dpi_handler.count );

    /* After remove_DpiChanged, handler must not be called again */
    hr = IDisplayInformation_remove_DpiChanged( display, dpi_tok );
    ok( hr == S_OK, "remove_DpiChanged failed: %#lx\n", hr );
    SendMessageW( hwnd, WM_DPICHANGED, MAKEWPARAM( 192, 192 ), (LPARAM)&rc );
    ok( dpi_handler.count == 1, "expected DpiChanged not called after remove, got %ld\n", dpi_handler.count );

    IDisplayInformation_remove_OrientationChanged( display, orient_tok );
    IDisplayInformation_Release( display );
    IDisplayInformationStatics_Release( statics );
    ICoreWindow_Release( window );
    RoUninitialize();
    return 0;
}

static void test_DisplayInformationEvents(void)
{
    HMODULE module = LoadLibraryW( L"windows.ui.dll" );
    HRESULT (WINAPI *create)( ICoreWindow ** );
    HANDLE thread;

    if (!module || !(create = (void *)GetProcAddress( module, "WineUICreateIslandCoreWindow" )))
    {
        if (module) FreeLibrary( module );
        win_skip( "WineUICreateIslandCoreWindow not found.\n" );
        return;
    }
    thread = CreateThread( NULL, 0, display_events_thread, create, 0, NULL );
    WaitForSingleObject( thread, 10000 );
    CloseHandle( thread );
    FreeLibrary( module );
}

START_TEST(graphics)
{
    HRESULT hr;

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( hr == S_OK, "RoInitialize failed, hr %#lx\n", hr );

    test_DisplayInformationStatics();
    test_DisplayInformationEvents();

    RoUninitialize();
}

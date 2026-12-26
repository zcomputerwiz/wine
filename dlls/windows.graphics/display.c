/* WinRT Windows.Graphics.Display.DisplayInformation Implementation
 *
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

#include "private.h"
#include "wingdi.h"
#include "winuser.h"
#include "roapi.h"
#include "shellscalingapi.h"

#include "initguid.h"
#define WIDL_using_Windows_UI_Core
#include "windows.ui.core.h"
#include "windows.ui.core.corewindow.interop.h"

WINE_DEFAULT_DEBUG_CHANNEL(display);

struct display_handler
{
    struct list entry;
    EventRegistrationToken token;
    ITypedEventHandler_DisplayInformation_IInspectable *handler;
};

/* The display of a view: values are read from the view's window, which is subclassed to raise events on the view's
 * own thread when DPI, monitor, or orientation changes. */
struct display_info
{
    IDisplayInformation IDisplayInformation_iface;
    IDisplayInformation2 IDisplayInformation2_iface;
    IDisplayInformation3 IDisplayInformation3_iface;
    IDisplayInformation4 IDisplayInformation4_iface;
    LONG ref;
    DWORD thread_id;
    HWND hwnd;
    struct list entry;
    CRITICAL_SECTION cs;
    struct list orientation_handlers;
    struct list dpi_handlers;
    struct list stereo_handlers;
    struct list color_profile_handlers;
    WNDPROC orig_proc;
    BOOL subclassed;
    UINT last_dpi;
    DisplayOrientations last_orientation;
    HMONITOR last_monitor;
};

static const WCHAR display_info_prop[] = L"WineDisplayInformation";

static CRITICAL_SECTION display_infos_cs;
static CRITICAL_SECTION_DEBUG display_infos_cs_debug =
{
    0, 0, &display_infos_cs,
    { &display_infos_cs_debug.ProcessLocksList, &display_infos_cs_debug.ProcessLocksList },
    0, 0, { (DWORD_PTR)(__FILE__ ": display_infos_cs") }
};
static CRITICAL_SECTION display_infos_cs = { &display_infos_cs_debug, -1, 0, 0, 0, 0 };
static struct list display_infos = LIST_INIT( display_infos );

static LONG64 next_token;

HRESULT display_info_add_handler( EventRegistrationToken *token )
{
    token->value = InterlockedIncrement64( &next_token );
    return S_OK;
}

static inline struct display_info *impl_from_IDisplayInformation( IDisplayInformation *iface )
{
    return CONTAINING_RECORD( iface, struct display_info, IDisplayInformation_iface );
}

static HRESULT WINAPI display_info_QueryInterface( IDisplayInformation *iface, REFIID iid, void **out )
{
    struct display_info *impl = impl_from_IDisplayInformation( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown )
        || IsEqualGUID( iid, &IID_IInspectable )
        || IsEqualGUID( iid, &IID_IAgileObject )
        || IsEqualGUID( iid, &IID_IDisplayInformation ))
        *out = &impl->IDisplayInformation_iface;
    else if (IsEqualGUID( iid, &IID_IDisplayInformation2 ))
        *out = &impl->IDisplayInformation2_iface;
    else if (IsEqualGUID( iid, &IID_IDisplayInformation3 ))
        *out = &impl->IDisplayInformation3_iface;
    else if (IsEqualGUID( iid, &IID_IDisplayInformation4 ))
        *out = &impl->IDisplayInformation4_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }

    IUnknown_AddRef( (IUnknown *)*out );
    return S_OK;
}

static ULONG WINAPI display_info_AddRef( IDisplayInformation *iface )
{
    struct display_info *impl = impl_from_IDisplayInformation( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p, ref %lu.\n", iface, ref );
    return ref;
}

/* the list holds a reference for the life of the process */
static ULONG WINAPI display_info_Release( IDisplayInformation *iface )
{
    struct display_info *impl = impl_from_IDisplayInformation( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    TRACE( "iface %p, ref %lu.\n", iface, ref );
    return ref;
}

static HRESULT WINAPI display_info_GetIids( IDisplayInformation *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI display_info_GetRuntimeClassName( IDisplayInformation *iface, HSTRING *class_name )
{
    static const WCHAR *name = RuntimeClass_Windows_Graphics_Display_DisplayInformation;
    return WindowsCreateString( name, wcslen( name ), class_name );
}

static HRESULT WINAPI display_info_GetTrustLevel( IDisplayInformation *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static BOOL get_display_mode( struct display_info *impl, DEVMODEW *mode )
{
    MONITORINFOEXW info = {.cbSize = sizeof(info)};

    memset( mode, 0, sizeof(*mode) );
    mode->dmSize = sizeof(*mode);
    if (!GetMonitorInfoW( MonitorFromWindow( impl->hwnd, MONITOR_DEFAULTTOPRIMARY ), (MONITORINFO *)&info )) return FALSE;
    return EnumDisplaySettingsExW( info.szDevice, ENUM_CURRENT_SETTINGS, mode, 0 );
}

static UINT get_view_dpi( struct display_info *impl )
{
    UINT dpi = GetDpiForWindow( impl->hwnd );
    return dpi ? dpi : USER_DEFAULT_SCREEN_DPI;
}

static void get_orientations( struct display_info *impl, DisplayOrientations *native, DisplayOrientations *current )
{
    static const DisplayOrientations landscape[] =
    {
        DisplayOrientations_Landscape, DisplayOrientations_Portrait,
        DisplayOrientations_LandscapeFlipped, DisplayOrientations_PortraitFlipped,
    };
    static const DisplayOrientations portrait[] =
    {
        DisplayOrientations_Portrait, DisplayOrientations_Landscape,
        DisplayOrientations_PortraitFlipped, DisplayOrientations_LandscapeFlipped,
    };
    DEVMODEW mode;
    DWORD rotation;
    BOOL wide;

    *native = *current = DisplayOrientations_Landscape;
    if (!get_display_mode( impl, &mode )) return;
    rotation = mode.dmDisplayOrientation & 3;
    wide = mode.dmPelsWidth >= mode.dmPelsHeight;
    if (rotation & 1) wide = !wide;
    *native = wide ? DisplayOrientations_Landscape : DisplayOrientations_Portrait;
    *current = wide ? landscape[rotation] : portrait[rotation];
}

static HRESULT WINAPI display_info_get_CurrentOrientation( IDisplayInformation *iface, DisplayOrientations *value )
{
    DisplayOrientations native;
    TRACE( "iface %p, value %p.\n", iface, value );
    get_orientations( impl_from_IDisplayInformation( iface ), &native, value );
    return S_OK;
}

static HRESULT WINAPI display_info_get_NativeOrientation( IDisplayInformation *iface, DisplayOrientations *value )
{
    DisplayOrientations current;
    TRACE( "iface %p, value %p.\n", iface, value );
    get_orientations( impl_from_IDisplayInformation( iface ), value, &current );
    return S_OK;
}

static HRESULT WINAPI display_info_get_ResolutionScale( IDisplayInformation *iface, ResolutionScale *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = MulDiv( get_view_dpi( impl_from_IDisplayInformation( iface ) ), 100, USER_DEFAULT_SCREEN_DPI );
    return S_OK;
}

static HRESULT WINAPI display_info_get_LogicalDpi( IDisplayInformation *iface, FLOAT *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = get_view_dpi( impl_from_IDisplayInformation( iface ) );
    return S_OK;
}

static HRESULT get_raw_dpi( struct display_info *impl, UINT *x, UINT *y )
{
    *x = *y = 0;
    GetDpiForMonitor( MonitorFromWindow( impl->hwnd, MONITOR_DEFAULTTOPRIMARY ), MDT_RAW_DPI, x, y );
    return S_OK;   /* 0: not known */
}

static HRESULT WINAPI display_info_get_RawDpiX( IDisplayInformation *iface, FLOAT *value )
{
    UINT x, y;
    TRACE( "iface %p, value %p.\n", iface, value );
    get_raw_dpi( impl_from_IDisplayInformation( iface ), &x, &y );
    *value = x;
    return S_OK;
}

static HRESULT WINAPI display_info_get_RawDpiY( IDisplayInformation *iface, FLOAT *value )
{
    UINT x, y;
    TRACE( "iface %p, value %p.\n", iface, value );
    get_raw_dpi( impl_from_IDisplayInformation( iface ), &x, &y );
    *value = y;
    return S_OK;
}

static HRESULT WINAPI display_info_get_StereoEnabled( IDisplayInformation *iface, boolean *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = FALSE;
    return S_OK;
}

static HRESULT WINAPI display_info_GetColorProfileAsync( IDisplayInformation *iface, IAsyncOperation_IRandomAccessStream **async_info )
{
    FIXME( "iface %p, async_info %p stub!\n", iface, async_info );
    *async_info = NULL;
    return E_NOTIMPL;
}

static void display_info_raise( struct display_info *impl, struct list *handlers )
{
    ITypedEventHandler_DisplayInformation_IInspectable **copy = NULL;
    struct display_handler *item;
    unsigned int count = 0, i = 0;

    EnterCriticalSection( &impl->cs );
    LIST_FOR_EACH_ENTRY( item, handlers, struct display_handler, entry )
        count++;
    if (count && (copy = malloc( count * sizeof(*copy) )))
    {
        LIST_FOR_EACH_ENTRY( item, handlers, struct display_handler, entry )
        {
            ITypedEventHandler_DisplayInformation_IInspectable_AddRef( item->handler );
            copy[i++] = item->handler;
        }
    }
    LeaveCriticalSection( &impl->cs );

    for (i = 0; copy && i < count; i++)
    {
        ITypedEventHandler_DisplayInformation_IInspectable_Invoke( copy[i], &impl->IDisplayInformation_iface, NULL );
        ITypedEventHandler_DisplayInformation_IInspectable_Release( copy[i] );
    }
    free( copy );
}

static void display_info_check_changes( struct display_info *impl, UINT hint_dpi )
{
    DisplayOrientations native, orient;
    HMONITOR monitor = MonitorFromWindow( impl->hwnd, MONITOR_DEFAULTTOPRIMARY );
    UINT dpi = hint_dpi ? hint_dpi : get_view_dpi( impl );
    BOOL dpi_changed = FALSE, orient_changed = FALSE;

    get_orientations( impl, &native, &orient );

    EnterCriticalSection( &impl->cs );
    if (dpi && dpi != impl->last_dpi)
    {
        impl->last_dpi = dpi;
        dpi_changed = TRUE;
    }
    if (orient != impl->last_orientation)
    {
        impl->last_orientation = orient;
        orient_changed = TRUE;
    }
    impl->last_monitor = monitor;
    LeaveCriticalSection( &impl->cs );

    if (dpi_changed) display_info_raise( impl, &impl->dpi_handlers );
    if (orient_changed) display_info_raise( impl, &impl->orientation_handlers );
}

static LRESULT CALLBACK display_info_wndproc( HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam )
{
    struct display_info *impl = GetPropW( hwnd, display_info_prop );
    WNDPROC orig = impl ? impl->orig_proc : DefWindowProcW;
    LRESULT ret;

    if (msg == WM_NCDESTROY && impl)
    {
        RemovePropW( hwnd, display_info_prop );
        SetWindowLongPtrW( hwnd, GWLP_WNDPROC, (LONG_PTR)orig );
        EnterCriticalSection( &impl->cs );
        impl->subclassed = FALSE;
        impl->orig_proc = NULL;
        LeaveCriticalSection( &impl->cs );
        return CallWindowProcW( orig, hwnd, msg, wparam, lparam );
    }

    ret = CallWindowProcW( orig, hwnd, msg, wparam, lparam );
    if (impl)
    {
        if (msg == WM_DPICHANGED)
            display_info_check_changes( impl, HIWORD( wparam ) );
        else if (msg == WM_DISPLAYCHANGE || msg == WM_MOVE || msg == WM_WINDOWPOSCHANGED || msg == WM_SETTINGCHANGE)
            display_info_check_changes( impl, 0 );
    }
    return ret;
}

static void display_info_ensure_subclass( struct display_info *impl )
{
    DisplayOrientations native, orient;
    HMONITOR monitor;
    UINT dpi;

    EnterCriticalSection( &impl->cs );
    if (impl->subclassed || !IsWindow( impl->hwnd ))
    {
        LeaveCriticalSection( &impl->cs );
        return;
    }
    monitor = MonitorFromWindow( impl->hwnd, MONITOR_DEFAULTTOPRIMARY );
    dpi = get_view_dpi( impl );
    get_orientations( impl, &native, &orient );
    impl->last_monitor = monitor;
    impl->last_dpi = dpi;
    impl->last_orientation = orient;
    SetPropW( impl->hwnd, display_info_prop, impl );
    impl->orig_proc = (WNDPROC)SetWindowLongPtrW( impl->hwnd, GWLP_WNDPROC, (LONG_PTR)display_info_wndproc );
    impl->subclassed = TRUE;
    LeaveCriticalSection( &impl->cs );
}

static HRESULT display_info_subscribe( struct display_info *impl, struct list *handlers,
        ITypedEventHandler_DisplayInformation_IInspectable *handler, EventRegistrationToken *token )
{
    struct display_handler *entry;

    if (!handler || !token) return E_POINTER;
    if (!(entry = malloc( sizeof(*entry) ))) return E_OUTOFMEMORY;
    display_info_add_handler( token );
    entry->token = *token;
    entry->handler = handler;
    ITypedEventHandler_DisplayInformation_IInspectable_AddRef( handler );

    display_info_ensure_subclass( impl );
    EnterCriticalSection( &impl->cs );
    list_add_tail( handlers, &entry->entry );
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT display_info_unsubscribe( struct display_info *impl, struct list *handlers,
        EventRegistrationToken token )
{
    struct display_handler *entry, *next;
    ITypedEventHandler_DisplayInformation_IInspectable *release = NULL;

    EnterCriticalSection( &impl->cs );
    LIST_FOR_EACH_ENTRY_SAFE( entry, next, handlers, struct display_handler, entry )
    {
        if (entry->token.value == token.value)
        {
            list_remove( &entry->entry );
            release = entry->handler;
            free( entry );
            break;
        }
    }
    LeaveCriticalSection( &impl->cs );
    if (release) ITypedEventHandler_DisplayInformation_IInspectable_Release( release );
    return S_OK;
}

#define DISPLAY_INFO_EVENT( name, field )                                                          \
    static HRESULT WINAPI display_info_add_##name( IDisplayInformation *iface,                     \
            ITypedEventHandler_DisplayInformation_IInspectable *handler, EventRegistrationToken *token ) \
    {                                                                                              \
        struct display_info *impl = impl_from_IDisplayInformation( iface );                        \
        TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );                       \
        return display_info_subscribe( impl, &impl->field, handler, token );                       \
    }                                                                                              \
    static HRESULT WINAPI display_info_remove_##name( IDisplayInformation *iface, EventRegistrationToken token ) \
    {                                                                                              \
        struct display_info *impl = impl_from_IDisplayInformation( iface );                        \
        TRACE( "iface %p, token %I64x.\n", iface, token.value );                                   \
        return display_info_unsubscribe( impl, &impl->field, token );                              \
    }

DISPLAY_INFO_EVENT( OrientationChanged, orientation_handlers )
DISPLAY_INFO_EVENT( DpiChanged, dpi_handlers )
DISPLAY_INFO_EVENT( StereoEnabledChanged, stereo_handlers )
DISPLAY_INFO_EVENT( ColorProfileChanged, color_profile_handlers )

static const struct IDisplayInformationVtbl display_info_vtbl =
{
    display_info_QueryInterface,
    display_info_AddRef,
    display_info_Release,
    /* IInspectable methods */
    display_info_GetIids,
    display_info_GetRuntimeClassName,
    display_info_GetTrustLevel,
    /* IDisplayInformation methods */
    display_info_get_CurrentOrientation,
    display_info_get_NativeOrientation,
    display_info_add_OrientationChanged,
    display_info_remove_OrientationChanged,
    display_info_get_ResolutionScale,
    display_info_get_LogicalDpi,
    display_info_get_RawDpiX,
    display_info_get_RawDpiY,
    display_info_add_DpiChanged,
    display_info_remove_DpiChanged,
    display_info_get_StereoEnabled,
    display_info_add_StereoEnabledChanged,
    display_info_remove_StereoEnabledChanged,
    display_info_GetColorProfileAsync,
    display_info_add_ColorProfileChanged,
    display_info_remove_ColorProfileChanged,
};

DEFINE_IINSPECTABLE( display_info2, IDisplayInformation2, struct display_info, IDisplayInformation_iface )

static HRESULT WINAPI display_info2_get_RawPixelsPerViewPixel( IDisplayInformation2 *iface, DOUBLE *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = (double)get_view_dpi( impl_from_IDisplayInformation2( iface ) ) / USER_DEFAULT_SCREEN_DPI;
    return S_OK;
}

static const struct IDisplayInformation2Vtbl display_info2_vtbl =
{
    display_info2_QueryInterface,
    display_info2_AddRef,
    display_info2_Release,
    /* IInspectable methods */
    display_info2_GetIids,
    display_info2_GetRuntimeClassName,
    display_info2_GetTrustLevel,
    /* IDisplayInformation2 methods */
    display_info2_get_RawPixelsPerViewPixel,
};

DEFINE_IINSPECTABLE( display_info3, IDisplayInformation3, struct display_info, IDisplayInformation_iface )

static HRESULT WINAPI display_info3_get_DiagonalSizeInInches( IDisplayInformation3 *iface, IReference_DOUBLE **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = NULL;   /* not known */
    return S_OK;
}

static const struct IDisplayInformation3Vtbl display_info3_vtbl =
{
    display_info3_QueryInterface,
    display_info3_AddRef,
    display_info3_Release,
    /* IInspectable methods */
    display_info3_GetIids,
    display_info3_GetRuntimeClassName,
    display_info3_GetTrustLevel,
    /* IDisplayInformation3 methods */
    display_info3_get_DiagonalSizeInInches,
};

DEFINE_IINSPECTABLE( display_info4, IDisplayInformation4, struct display_info, IDisplayInformation_iface )

static HRESULT WINAPI display_info4_get_ScreenWidthInRawPixels( IDisplayInformation4 *iface, UINT32 *value )
{
    DEVMODEW mode;
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = get_display_mode( impl_from_IDisplayInformation4( iface ), &mode ) ? mode.dmPelsWidth : 0;
    return S_OK;
}

static HRESULT WINAPI display_info4_get_ScreenHeightInRawPixels( IDisplayInformation4 *iface, UINT32 *value )
{
    DEVMODEW mode;
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = get_display_mode( impl_from_IDisplayInformation4( iface ), &mode ) ? mode.dmPelsHeight : 0;
    return S_OK;
}

static const struct IDisplayInformation4Vtbl display_info4_vtbl =
{
    display_info4_QueryInterface,
    display_info4_AddRef,
    display_info4_Release,
    /* IInspectable methods */
    display_info4_GetIids,
    display_info4_GetRuntimeClassName,
    display_info4_GetTrustLevel,
    /* IDisplayInformation4 methods */
    display_info4_get_ScreenWidthInRawPixels,
    display_info4_get_ScreenHeightInRawPixels,
};

/* the window of the calling thread's view, or NULL */
static HWND get_view_window(void)
{
    static const WCHAR *name = RuntimeClass_Windows_UI_Core_CoreWindow;
    ICoreWindowInterop *interop;
    ICoreWindowStatic *statics;
    ICoreWindow *window = NULL;
    HSTRING str;
    HWND hwnd = NULL;
    HRESULT hr;

    if (FAILED(WindowsCreateString( name, wcslen( name ), &str ))) return NULL;
    hr = RoGetActivationFactory( str, &IID_ICoreWindowStatic, (void **)&statics );
    WindowsDeleteString( str );
    if (FAILED(hr)) return NULL;
    hr = ICoreWindowStatic_GetForCurrentThread( statics, &window );
    ICoreWindowStatic_Release( statics );
    if (FAILED(hr) || !window) return NULL;
    if (SUCCEEDED(ICoreWindow_QueryInterface( window, &IID_ICoreWindowInterop, (void **)&interop )))
    {
        ICoreWindowInterop_get_WindowHandle( interop, &hwnd );
        ICoreWindowInterop_Release( interop );
    }
    ICoreWindow_Release( window );
    return hwnd;
}

HRESULT display_info_for_current_view( IDisplayInformation **out )
{
    struct display_info *impl, *found = NULL;
    HWND hwnd = get_view_window();

    *out = NULL;
    if (!hwnd) return HRESULT_FROM_WIN32( ERROR_NOT_FOUND );   /* as on Windows */

    EnterCriticalSection( &display_infos_cs );
    LIST_FOR_EACH_ENTRY( impl, &display_infos, struct display_info, entry )
        if (impl->thread_id == GetCurrentThreadId() && impl->hwnd == hwnd) { found = impl; break; }
    if (!found && (found = calloc( 1, sizeof(*found) )))
    {
        found->IDisplayInformation_iface.lpVtbl = &display_info_vtbl;
        found->IDisplayInformation2_iface.lpVtbl = &display_info2_vtbl;
        found->IDisplayInformation3_iface.lpVtbl = &display_info3_vtbl;
        found->IDisplayInformation4_iface.lpVtbl = &display_info4_vtbl;
        found->ref = 1;
        found->thread_id = GetCurrentThreadId();
        found->hwnd = hwnd;
        InitializeCriticalSection( &found->cs );
        list_init( &found->orientation_handlers );
        list_init( &found->dpi_handlers );
        list_init( &found->stereo_handlers );
        list_init( &found->color_profile_handlers );
        list_add_tail( &display_infos, &found->entry );
    }
    LeaveCriticalSection( &display_infos_cs );
    if (!found) return E_OUTOFMEMORY;

    IDisplayInformation_AddRef( (*out = &found->IDisplayInformation_iface) );
    TRACE( "created or found IDisplayInformation %p for window %p.\n", *out, hwnd );
    return S_OK;
}

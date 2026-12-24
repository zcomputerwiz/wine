/*
 * Copyright (C) 2023 Mohamad Al-Jaf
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

#include "windef.h"
#include "winbase.h"
#include "winstring.h"
#include "weakreference.h"

#include "roapi.h"

#define WIDL_using_Windows_Foundation
#include "windows.foundation.h"
#define WIDL_using_Windows_UI
#include "windows.ui.h"
#define WIDL_using_Windows_UI_ViewManagement
#include "windows.ui.viewmanagement.h"
#include "uiviewsettingsinterop.h"
#include "inputpaneinterop.h"

#include "wine/test.h"

static const WCHAR *subkey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";
static const WCHAR *name = L"AppsUseLightTheme";
static const HKEY root = HKEY_CURRENT_USER;

#define check_interface( obj, iid, exp ) check_interface_( __LINE__, obj, iid, exp )
static void check_interface_( unsigned int line, void *obj, const IID *iid, BOOL supported )
{
    IUnknown *iface = obj;
    IUnknown *unk;
    HRESULT hr, expected_hr;

    expected_hr = supported ? S_OK : E_NOINTERFACE;

    hr = IUnknown_QueryInterface( iface, iid, (void **)&unk );
    ok_( __FILE__, line )( hr == expected_hr, "Got hr %#lx, expected %#lx.\n", hr, expected_hr );
    if (SUCCEEDED(hr))
        IUnknown_Release( unk );
}

static DWORD get_app_theme(void)
{
    DWORD ret = 0, len = sizeof(ret), type;
    HKEY hkey;

    if (RegOpenKeyExW( root, subkey, 0, KEY_QUERY_VALUE, &hkey )) return 1;
    if (RegQueryValueExW( hkey, name, NULL, &type, (BYTE *)&ret, &len ) || type != REG_DWORD) ret = 1;
    RegCloseKey( hkey );
    return ret;
}

static DWORD set_app_theme( DWORD mode )
{
    DWORD ret = 1, len = sizeof(ret);
    HKEY hkey;

    if (RegOpenKeyExW( root, subkey, 0, KEY_SET_VALUE, &hkey )) return 0;
    if (RegSetValueExW( hkey, name, 0, REG_DWORD, (const BYTE *)&mode, len )) ret = 0;
    RegCloseKey( hkey );
    return ret;
}

static BOOL get_accent_palette( DWORD *colors, DWORD *len )
{
    BOOL ret = TRUE;
    DWORD type;
    HKEY hkey;

    if (RegOpenKeyExW( HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Accent", 0, KEY_QUERY_VALUE, &hkey )) return FALSE;
    if (RegQueryValueExW( hkey, L"AccentPalette", NULL, &type, (BYTE *)colors, len ) || type != REG_BINARY) ret = FALSE;
    RegCloseKey( hkey );
    return ret;
}

static BOOL delete_accent_palette(void)
{
    BOOL ret = TRUE;
    HRESULT res;
    HKEY hkey;

    res = RegOpenKeyExW( HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Accent", 0, KEY_SET_VALUE, &hkey );
    if (res != 0) return res == ERROR_FILE_NOT_FOUND;

    res = RegDeleteValueW( hkey, L"AccentPalette" );
    if (res != 0 && res != ERROR_FILE_NOT_FOUND) ret = FALSE;

    RegCloseKey( hkey );
    return ret;
}

static DWORD set_accent_palette( DWORD *colors, DWORD len )
{
    DWORD ret = 1;
    HKEY hkey;

    if (RegOpenKeyExW( HKEY_CURRENT_USER,  L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Accent", 0, KEY_SET_VALUE, &hkey )) return 0;
    if (RegSetValueExW( hkey, L"AccentPalette", 0, REG_BINARY, (const BYTE *)colors, len )) ret = 0;
    RegCloseKey( hkey );
    return ret;
}

static void reset_color( Color *value )
{
    value->A = 1;
    value->R = 1;
    value->G = 1;
    value->B = 1;
}

static BOOL compare_dword_color( Color color, DWORD dword )
{
    return (color.R == (dword & 0xFF) && color.G == ((dword >> 8) & 0xFF) && color.B == ((dword >> 16) & 0xFF));
}

static void test_single_accent( IUISettings3 *uisettings3, UIColorType type, DWORD expected )
{
    Color value;
    HRESULT hr;
    BOOL result;

    reset_color( &value );
    hr = IUISettings3_GetColorValue( uisettings3, type, &value );
    ok( hr == S_OK, "GetColorValue returned %#lx\n", hr );

    result = compare_dword_color( value, expected );
    ok( result, "got unexpected value.A == %d value.R == %d value.G == %d value.B == %d (type = %d)\n", value.A, value.R, value.G, value.B, type );
}

static void test_AccentColor( IUISettings3 *uisettings3 )
{
    DWORD default_palette[8];
    DWORD default_palette_len = sizeof(default_palette);
    DWORD accent_palette[8];
    DWORD accent_palette_len = sizeof(accent_palette);
    Color value;
    HRESULT hr;

    if (!get_accent_palette( default_palette, &default_palette_len )) default_palette_len = 0;

    /* deleting AccentPalette fills a default value */
    ok( delete_accent_palette(), "failed to delete AccentPalette key.\n");
    ok( !get_accent_palette( accent_palette, &accent_palette_len ), "AccentPalette should not be available.\n" );

    hr = IUISettings3_GetColorValue( uisettings3, UIColorType_Accent, &value );
    ok( hr == S_OK, "GetColorValue returned %#lx\n", hr );

    ok( get_accent_palette( accent_palette, &accent_palette_len ), "failed to retrieve AccentPalette key.\n" );

    test_single_accent( uisettings3, UIColorType_Accent, accent_palette[3] );
    test_single_accent( uisettings3, UIColorType_AccentDark1, accent_palette[4] );
    test_single_accent( uisettings3, UIColorType_AccentDark2, accent_palette[5] );
    test_single_accent( uisettings3, UIColorType_AccentDark3, accent_palette[6] );
    test_single_accent( uisettings3, UIColorType_AccentLight1, accent_palette[2] );
    test_single_accent( uisettings3, UIColorType_AccentLight2, accent_palette[1] );
    test_single_accent( uisettings3, UIColorType_AccentLight3, accent_palette[0] );

    if (default_palette_len) set_accent_palette( default_palette, default_palette_len );
}

/* A palette of the user's is read and stays as it is, whatever its size (Wine only: it writes the user's settings) */
static void test_user_palette( IUISettings3 *uisettings3 )
{
    static const WCHAR accent_key[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Accent";
    static const DWORD sizes[] = { 28, 32, 40, 8 };
    DWORD saved[16], saved_len = sizeof(saved), palette[10], read[10], len, type, i;
    BOOL had_palette;
    LSTATUS res;
    Color value;
    HRESULT hr;
    HKEY hkey;

    if (strcmp( winetest_platform, "wine" ))
    {
        skip( "the user's accent palette is left alone on Windows.\n" );
        return;
    }

    res = RegCreateKeyExW( HKEY_CURRENT_USER, accent_key, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &hkey, NULL );
    ok( !res, "RegCreateKeyExW failed, error %ld.\n", res );
    if (res) return;
    had_palette = !RegQueryValueExW( hkey, L"AccentPalette", NULL, &type, (BYTE *)saved, &saved_len ) && type == REG_BINARY;

    for (i = 0; i < ARRAY_SIZE(palette); i++) palette[i] = 0x00102030 + i * 0x00010101;
    for (i = 0; i < ARRAY_SIZE(sizes); i++)
    {
        winetest_push_context( "%lu bytes", sizes[i] );
        res = RegSetValueExW( hkey, L"AccentPalette", 0, REG_BINARY, (const BYTE *)palette, sizes[i] );
        ok( !res, "RegSetValueExW failed, error %ld.\n", res );
        if (sizes[i] >= 28)
        {
            test_single_accent( uisettings3, UIColorType_Accent, palette[3] );
            test_single_accent( uisettings3, UIColorType_AccentDark3, palette[6] );
            test_single_accent( uisettings3, UIColorType_AccentLight3, palette[0] );
        }
        else
        {
            hr = IUISettings3_GetColorValue( uisettings3, UIColorType_Accent, &value );
            ok( hr == S_OK, "got hr %#lx.\n", hr );
        }
        len = sizeof(read);
        res = RegQueryValueExW( hkey, L"AccentPalette", NULL, &type, (BYTE *)read, &len );
        ok( !res && type == REG_BINARY && len == sizes[i], "got error %ld, type %lu, size %lu.\n", res, type, len );
        ok( !memcmp( read, palette, min( len, sizes[i] ) ), "the palette changed.\n" );
        winetest_pop_context();
    }

    /* a value of another type is no palette */
    RegSetValueExW( hkey, L"AccentPalette", 0, REG_SZ, (const BYTE *)L"x", sizeof(L"x") );
    hr = IUISettings3_GetColorValue( uisettings3, UIColorType_Accent, &value );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    len = sizeof(read);
    res = RegQueryValueExW( hkey, L"AccentPalette", NULL, &type, (BYTE *)read, &len );
    ok( !res && type == REG_BINARY && len >= 28, "got error %ld, type %lu, size %lu.\n", res, type, len );

    if (had_palette) RegSetValueExW( hkey, L"AccentPalette", 0, REG_BINARY, (const BYTE *)saved, saved_len );
    else RegDeleteValueW( hkey, L"AccentPalette" );
    RegCloseKey( hkey );
}

static void test_UIElementColor( IUISettings *uisettings )
{
    static const struct
    {
        enum UIElementType type;
        int syscolor_index;
    }
    tests[] =
    {
        { UIElementType_ActiveCaption, COLOR_ACTIVECAPTION },
        { UIElementType_Background, COLOR_BACKGROUND },
        { UIElementType_ButtonFace, COLOR_BTNFACE },
        { UIElementType_ButtonText, COLOR_BTNTEXT },
        { UIElementType_CaptionText, COLOR_CAPTIONTEXT },
        { UIElementType_GrayText, COLOR_GRAYTEXT },
        { UIElementType_Highlight, COLOR_HIGHLIGHT },
        { UIElementType_HighlightText, COLOR_HIGHLIGHTTEXT },
        { UIElementType_Hotlight, COLOR_HOTLIGHT },
        { UIElementType_InactiveCaption, COLOR_INACTIVECAPTION },
        { UIElementType_InactiveCaptionText, COLOR_INACTIVECAPTIONTEXT },
        { UIElementType_Window, COLOR_WINDOW },
        { UIElementType_WindowText, COLOR_WINDOWTEXT },
        { UIElementType_AccentColor, -1 },
        { UIElementType_TextHigh, -1 },
        { UIElementType_TextMedium, -1 },
        { UIElementType_TextLow, -1 },
        { UIElementType_TextContrastWithHigh, -1 },
        { UIElementType_NonTextHigh, -1 },
        { UIElementType_NonTextMediumHigh, -1 },
        { UIElementType_NonTextMedium, -1 },
        { UIElementType_NonTextMediumLow, -1 },
        { UIElementType_NonTextLow, -1 },
        { UIElementType_PageBackground, -1 },
        { UIElementType_PopupBackground, -1 },
        { UIElementType_OverlayOutsidePopup, -1 },
        { (UIElementType)12345, -1 } /* Invalid UIElementType */
    };
    Color color;
    HRESULT hr;

    for (int i = 0; i < ARRAY_SIZE( tests ); i++)
    {
        winetest_push_context( "%d", i );

        memset( &color, 0xff, sizeof(color) );
        hr = IUISettings_UIElementColor( uisettings, tests[i].type, &color );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        if (tests[i].syscolor_index == -1)
        {
            ok( color.A == 0 && color.R == 0 && color.G == 0 && color.B == 0,
                "Got unexpected color %d %d %d %d.\n", color.A, color.R, color.G, color.B );
        }
        else
        {
            COLORREF colorref = GetSysColor( tests[i].syscolor_index );
            ok( color.A == 0xff && color.R == GetRValue( colorref )
                && color.G == GetGValue( colorref ) && color.B == GetBValue( colorref ),
                "Got unexpected color %d %d %d %d.\n", color.A, color.R, color.G, color.B );
        }

        winetest_pop_context();
    }

    /* Crash on Windows */
    if (0)
    {
    hr = IUISettings_UIElementColor( uisettings, UIElementType_ActiveCaption, NULL );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    }
}

static void test_AnimationsEnabled( IUISettings *uisettings )
{
    BOOL client_area_animation, ret;
    boolean enabled;
    HRESULT hr;

    /* Crash on Windows */
    if (0)
    {
    hr = IUISettings_get_AnimationsEnabled( uisettings, NULL );
    ok( hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr );
    }

    ret = SystemParametersInfoW( SPI_GETCLIENTAREAANIMATION, 0, &client_area_animation, 0 );
    ok( ret, "SystemParametersInfoW failed, error %ld.\n", GetLastError() );
    hr = IUISettings_get_AnimationsEnabled( uisettings, &enabled );
    ok( hr == S_OK, "Got unexpected hr %#lx.\n", hr );
    ok( enabled == client_area_animation, "Expected %d, got %d.\n", client_area_animation, enabled );

    ret = SystemParametersInfoW( SPI_SETCLIENTAREAANIMATION, 0, IntToPtr(!client_area_animation), 0 );
    ok( ret, "SystemParametersInfoW failed, error %ld.\n", GetLastError() );
    hr = IUISettings_get_AnimationsEnabled( uisettings, &enabled );
    ok( hr == S_OK, "Got unexpected hr %#lx.\n", hr );
    ok( enabled == !client_area_animation, "Expected %d, got %d.\n", !client_area_animation, enabled );

    ret = SystemParametersInfoW( SPI_SETCLIENTAREAANIMATION, 0, IntToPtr(client_area_animation), 0 );
    ok( ret, "SystemParametersInfoW failed, error %ld.\n", GetLastError() );
    hr = IUISettings_get_AnimationsEnabled( uisettings, &enabled );
    ok( hr == S_OK, "Got unexpected hr %#lx.\n", hr );
    ok( enabled == client_area_animation, "Expected %d, got %d.\n", client_area_animation, enabled );
}

static void test_UISettings(void)
{
    static const WCHAR *uisettings_name = L"Windows.UI.ViewManagement.UISettings";
    IActivationFactory *factory;
    IUISettings2 *uisettings2;
    IUISettings3 *uisettings3;
    IInspectable *inspectable;
    DOUBLE text_scale_factor;
    IUISettings *uisettings;
    DWORD default_theme;
    UIColorType type;
    Color value;
    HSTRING str;
    HRESULT hr;
    LONG ref;

    hr = WindowsCreateString( uisettings_name, wcslen( uisettings_name ), &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    hr = RoGetActivationFactory( str, &IID_IActivationFactory, (void **)&factory );
    ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ), "got hr %#lx.\n", hr );
    if (hr == REGDB_E_CLASSNOTREG)
    {
        win_skip( "%s runtimeclass not registered, skipping tests.\n", wine_dbgstr_w( uisettings_name ) );
        return;
    }

    check_interface( factory, &IID_IUnknown, TRUE );
    check_interface( factory, &IID_IInspectable, TRUE );
    check_interface( factory, &IID_IAgileObject, FALSE );
    check_interface( factory, &IID_IUISettings3, FALSE );

    hr = RoActivateInstance( str, &inspectable );
    ok( hr == S_OK, "Got unexpected hr %#lx.\n", hr );
    WindowsDeleteString( str );

    hr = IInspectable_QueryInterface( inspectable, &IID_IUISettings3, (void **)&uisettings3 );
    ok( hr == S_OK || broken( hr == E_NOINTERFACE ), "Got unexpected hr %#lx.\n", hr );
    if (FAILED(hr))
    {
        win_skip( "IUISettings3 not supported.\n" );
        goto skip_uisettings3;
    }

    check_interface( inspectable, &IID_IInspectable, TRUE );
    check_interface( inspectable, &IID_IAgileObject, TRUE );
    check_interface( inspectable, &IID_IUISettings, TRUE );
    check_interface( inspectable, &IID_IUISettings2, TRUE );
    check_interface( inspectable, &IID_IUISettings3, TRUE );
    check_interface( inspectable, &IID_IWeakReferenceSource, TRUE );
    check_interface( inspectable, &IID_IWeakReference, FALSE );

    hr = IInspectable_QueryInterface( inspectable, &IID_IUISettings, (void **)&uisettings );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInspectable_QueryInterface( inspectable, &IID_IUISettings2, (void **)&uisettings2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    text_scale_factor = 12345.6;
    hr = IUISettings2_get_TextScaleFactor( uisettings2, &text_scale_factor );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( text_scale_factor >= 1.0 && text_scale_factor <= 2.25, "got text_scale_factor %f.\n", text_scale_factor );

    IUISettings2_Release( uisettings2 );

    test_AnimationsEnabled( uisettings );
    test_AccentColor( uisettings3 );
    test_user_palette( uisettings3 );

    default_theme = get_app_theme();

    /* Light Theme */
    if (!set_app_theme( 1 )) goto done;

    test_UIElementColor( uisettings );

    reset_color( &value );
    type = UIColorType_Foreground;
    hr = IUISettings3_GetColorValue( uisettings3, type, &value );
    ok( hr == S_OK, "GetColorValue returned %#lx\n", hr );
    ok( value.A == 255 && value.R == 0 && value.G == 0 && value.B == 0,
        "got unexpected value.A == %d value.R == %d value.G == %d value.B == %d\n", value.A, value.R, value.G, value.B );

    reset_color( &value );
    type = UIColorType_Background;
    hr = IUISettings3_GetColorValue( uisettings3, type, &value );
    ok( hr == S_OK, "GetColorValue returned %#lx\n", hr );
    ok( value.A == 255 && value.R == 255 && value.G == 255 && value.B == 255,
        "got unexpected value.A == %d value.R == %d value.G == %d value.B == %d\n", value.A, value.R, value.G, value.B );

    /* Dark Theme */
    if (!set_app_theme( 0 )) goto done;

    test_UIElementColor( uisettings );

    reset_color( &value );
    type = UIColorType_Foreground;
    hr = IUISettings3_GetColorValue( uisettings3, type, &value );
    ok( hr == S_OK, "GetColorValue returned %#lx\n", hr );
    ok( value.A == 255 && value.R == 255 && value.G == 255 && value.B == 255,
        "got unexpected value.A == %d value.R == %d value.G == %d value.B == %d\n", value.A, value.R, value.G, value.B );

    reset_color( &value );
    type = UIColorType_Background;
    hr = IUISettings3_GetColorValue( uisettings3, type, &value );
    ok( hr == S_OK, "GetColorValue returned %#lx\n", hr );
    ok( value.A == 255 && value.R == 0 && value.G == 0 && value.B == 0,
        "got unexpected value.A == %d value.R == %d value.G == %d value.B == %d\n", value.A, value.R, value.G, value.B );

done:
    set_app_theme( default_theme );
    IUISettings_Release( uisettings );
    IUISettings3_Release( uisettings3 );

skip_uisettings3:
    IInspectable_Release( inspectable );
    ref = IActivationFactory_Release( factory );
    ok( ref == 1, "got ref %ld.\n", ref );
}

static void test_UISettings_weak_ref(void)
{
    static const WCHAR *uisettings_name = L"Windows.UI.ViewManagement.UISettings";
    IWeakReferenceSource *weak_reference_source;
    IInspectable *inspectable, *inspectable2;
    IWeakReference *weak_reference;
    IActivationFactory *factory;
    IUISettings *uisettings;
    IUnknown *unknown;
    HSTRING str;
    HRESULT hr;
    LONG ref;

    hr = WindowsCreateString( uisettings_name, wcslen( uisettings_name ), &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    hr = RoGetActivationFactory( str, &IID_IActivationFactory, (void **)&factory );
    ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ), "got hr %#lx.\n", hr );
    if (hr == REGDB_E_CLASSNOTREG)
    {
        win_skip( "%s runtimeclass not registered, skipping tests.\n", wine_dbgstr_w( uisettings_name ) );
        return;
    }

    hr = RoActivateInstance( str, &inspectable );
    ok( hr == S_OK, "Got unexpected hr %#lx.\n", hr );
    WindowsDeleteString( str );

    hr = IInspectable_QueryInterface( inspectable, &IID_IWeakReferenceSource, (void **)&weak_reference_source );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IWeakReferenceSource_GetWeakReference( weak_reference_source, &weak_reference );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IWeakReferenceSource_Release( weak_reference_source );

    check_interface( weak_reference, &IID_IUnknown, TRUE );
    check_interface( weak_reference, &IID_IWeakReference, TRUE );
    check_interface( weak_reference, &IID_IInspectable, FALSE );
    check_interface( weak_reference, &IID_IAgileObject, FALSE );
    check_interface( weak_reference, &IID_IUISettings, FALSE );

    hr = IWeakReference_Resolve( weak_reference, &IID_IUnknown, (IInspectable **)&unknown );
    ok( hr == S_OK && unknown, "got hr %#lx.\n", hr );
    hr = IWeakReference_Resolve( weak_reference, &IID_IInspectable, &inspectable2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( (void *)inspectable2 == (void *)unknown, "Interfaces are not the same.\n" );
    IInspectable_Release( inspectable2 );
    hr = IWeakReference_Resolve( weak_reference, &IID_IUISettings, (IInspectable **)&uisettings );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( (void *)uisettings == (void *)unknown, "Interfaces are not the same.\n" );
    IUISettings_Release( uisettings );
    IUnknown_Release( unknown );

    /* Free inspectable, weak reference should fail to resolve now */
    IInspectable_Release( inspectable );

    inspectable2 = (void *)0xdeadbeef;
    hr = IWeakReference_Resolve( weak_reference, &IID_IInspectable, &inspectable2 );
    ok( hr == S_OK && !inspectable2, "got hr %#lx.\n", hr );

    IWeakReference_Release( weak_reference );
    ref = IActivationFactory_Release( factory );
    ok( ref == 1, "got ref %ld.\n", ref );
}

static HRESULT WINAPI contrast_handler_QueryInterface( ITypedEventHandler_AccessibilitySettings_IInspectable *iface,
                                                       REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_ITypedEventHandler_AccessibilitySettings_IInspectable ))
    {
        *out = iface;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI contrast_handler_AddRef( ITypedEventHandler_AccessibilitySettings_IInspectable *iface ) { return 2; }
static ULONG WINAPI contrast_handler_Release( ITypedEventHandler_AccessibilitySettings_IInspectable *iface ) { return 1; }

static HRESULT WINAPI contrast_handler_Invoke( ITypedEventHandler_AccessibilitySettings_IInspectable *iface,
                                               IAccessibilitySettings *sender, IInspectable *args )
{
    return S_OK;
}

static const ITypedEventHandler_AccessibilitySettings_IInspectableVtbl contrast_handler_vtbl =
{
    contrast_handler_QueryInterface,
    contrast_handler_AddRef,
    contrast_handler_Release,
    contrast_handler_Invoke,
};

static ITypedEventHandler_AccessibilitySettings_IInspectable contrast_handler = {&contrast_handler_vtbl};

static void test_AccessibilitySettings(void)
{
    EventRegistrationToken token;
    static const WCHAR *class_name = RuntimeClass_Windows_UI_ViewManagement_AccessibilitySettings;
    HIGHCONTRASTW high_contrast = {0};
    IWeakReferenceSource *weak_source;
    IWeakReference *weak;
    IUnknown *resolved;
    IAccessibilitySettings *settings;
    IActivationFactory *factory;
    IInspectable *inspectable;
    boolean value;
    HSTRING str;
    HRESULT hr;
    BOOL ret;
    LONG ref;

    hr = WindowsCreateString( class_name, wcslen( class_name ), &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    hr = RoGetActivationFactory( str, &IID_IActivationFactory, (void **)&factory );
    ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ), "got hr %#lx.\n", hr );
    if (FAILED( hr ))
    {
        win_skip( "%s runtimeclass not registered, skipping tests.\n", wine_dbgstr_w( class_name ) );
        WindowsDeleteString( str );
        return;
    }

    check_interface( factory, &IID_IUnknown, TRUE );
    check_interface( factory, &IID_IInspectable, TRUE );
    check_interface( factory, &IID_IActivationFactory, TRUE );
    check_interface( factory, &IID_IAgileObject, FALSE );
    check_interface( factory, &IID_IAccessibilitySettings, FALSE );

    hr = RoActivateInstance( str, &inspectable );
    ok( hr == S_OK, "Got unexpected hr %#lx.\n", hr );
    WindowsDeleteString( str );

    hr = IInspectable_QueryInterface( inspectable, &IID_IAccessibilitySettings, (void **)&settings );
    ok( hr == S_OK, "Got unexpected hr %#lx.\n", hr );

    check_interface( inspectable, &IID_IUnknown, TRUE );
    check_interface( inspectable, &IID_IInspectable, TRUE );
    check_interface( inspectable, &IID_IAgileObject, TRUE );
    check_interface( inspectable, &IID_IAccessibilitySettings, TRUE );
    check_interface( inspectable, &IID_IWeakReferenceSource, TRUE );

    hr = IAccessibilitySettings_get_HighContrast( settings, &value );
    ok( hr == S_OK, "Got unexpected hr %#lx.\n", hr );

    high_contrast.cbSize = sizeof(high_contrast);
    ret = SystemParametersInfoW( SPI_GETHIGHCONTRAST, sizeof(high_contrast), &high_contrast, 0 );
    ok( ret, "SystemParametersInfoW failed, error %lu.\n", GetLastError() );
    ok( value == !!(high_contrast.dwFlags & HCF_HIGHCONTRASTON), "Got unexpected high contrast value.\n" );
    hr = IAccessibilitySettings_get_HighContrastScheme( settings, &str );
    ok( hr == S_OK, "Got unexpected hr %#lx.\n", hr );
    ok( !wcscmp( WindowsGetStringRawBuffer( str, NULL ), high_contrast.lpszDefaultScheme ? high_contrast.lpszDefaultScheme : L"" ),
        "got %s, expected %s.\n", wine_dbgstr_w( WindowsGetStringRawBuffer( str, NULL ) ), wine_dbgstr_w( high_contrast.lpszDefaultScheme ) );
    WindowsDeleteString( str );

    /* a thread without a core window cannot subscribe; unsubscribing always succeeds */
    token.value = 0;
    hr = IAccessibilitySettings_add_HighContrastChanged( settings, &contrast_handler, &token );
    ok( hr == HRESULT_FROM_WIN32(ERROR_NOT_FOUND), "Got unexpected hr %#lx.\n", hr );
    ok( !token.value, "got token %#I64x.\n", token.value );
    hr = IAccessibilitySettings_remove_HighContrastChanged( settings, token );
    ok( hr == S_OK, "Got unexpected hr %#lx.\n", hr );
    hr = IAccessibilitySettings_add_HighContrastChanged( settings, NULL, &token );
    ok( hr == HRESULT_FROM_WIN32(ERROR_NOT_FOUND), "Got unexpected hr %#lx.\n", hr );

    hr = IInspectable_QueryInterface( inspectable, &IID_IWeakReferenceSource, (void **)&weak_source );
    ok( hr == S_OK, "Got unexpected hr %#lx.\n", hr );
    hr = IWeakReferenceSource_GetWeakReference( weak_source, &weak );
    ok( hr == S_OK, "Got unexpected hr %#lx.\n", hr );
    IWeakReferenceSource_Release( weak_source );
    resolved = NULL;
    hr = IWeakReference_Resolve( weak, &IID_IUnknown, (IInspectable **)&resolved );
    ok( hr == S_OK && resolved, "Got unexpected hr %#lx, %p.\n", hr, resolved );
    if (resolved) IUnknown_Release( resolved );
    IAccessibilitySettings_Release( settings );
    IInspectable_Release( inspectable );
    ref = IActivationFactory_Release( factory );
    ok( ref == 1, "got ref %ld.\n", ref );
    resolved = (IUnknown *)0xdeadbeef;
    hr = IWeakReference_Resolve( weak, &IID_IUnknown, (IInspectable **)&resolved );
    ok( hr == S_OK && !resolved, "Got unexpected hr %#lx, %p.\n", hr, resolved );
    IWeakReference_Release( weak );
}

static void test_UIViewSettings(void)
{
    static const WCHAR *class_name = RuntimeClass_Windows_UI_ViewManagement_UIViewSettings;
    enum UserInteractionMode mode;
    IUIViewSettingsInterop *interop;
    IUIViewSettings *settings;
    HSTRING str;
    HRESULT hr;
    HWND hwnd;

    hr = WindowsCreateString( class_name, wcslen( class_name ), &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = RoGetActivationFactory( str, &IID_IUIViewSettingsInterop, (void **)&interop );
    WindowsDeleteString( str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (FAILED(hr)) return;

    hwnd = CreateWindowExW( 0, L"static", L"uiviewsettings", WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, NULL, NULL, NULL, NULL );
    ok( !!hwnd, "CreateWindowExW failed, error %lu.\n", GetLastError() );
    hr = IUIViewSettingsInterop_GetForWindow( interop, hwnd, &IID_IUIViewSettings, (void **)&settings );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        /* a desktop without tablet mode */
        mode = 0xdeadbeef;
        hr = IUIViewSettings_get_UserInteractionMode( settings, &mode );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ok( mode == UserInteractionMode_Mouse, "got mode %d.\n", mode );
        IUIViewSettings_Release( settings );
    }
    DestroyWindow( hwnd );
    IUIViewSettingsInterop_Release( interop );
}

static HRESULT WINAPI pane_handler_QueryInterface( ITypedEventHandler_InputPane_InputPaneVisibilityEventArgs *iface, REFIID iid, void **out )
{
    *out = NULL;
    if (!IsEqualGUID( iid, &IID_IUnknown ) && !IsEqualGUID( iid, &IID_IAgileObject )) return E_NOINTERFACE;
    *out = iface;
    return S_OK;
}

static ULONG WINAPI pane_handler_AddRef( ITypedEventHandler_InputPane_InputPaneVisibilityEventArgs *iface )
{
    return 2;
}

static ULONG WINAPI pane_handler_Release( ITypedEventHandler_InputPane_InputPaneVisibilityEventArgs *iface )
{
    return 1;
}

static HRESULT WINAPI pane_handler_Invoke( ITypedEventHandler_InputPane_InputPaneVisibilityEventArgs *iface, IInputPane *sender,
                                           IInputPaneVisibilityEventArgs *args )
{
    ok( 0, "unexpected call.\n" );
    return S_OK;
}

static const ITypedEventHandler_InputPane_InputPaneVisibilityEventArgsVtbl pane_handler_vtbl =
{
    pane_handler_QueryInterface,
    pane_handler_AddRef,
    pane_handler_Release,
    pane_handler_Invoke,
};

static void test_InputPane(void)
{
    static const IID iid_interop = {0x75cf2c57, 0x9195, 0x4931, {0x83, 0x32, 0xf0, 0xb4, 0x09, 0xe9, 0x16, 0xaf}};
    static const WCHAR *class_name = RuntimeClass_Windows_UI_ViewManagement_InputPane;
    ITypedEventHandler_InputPane_InputPaneVisibilityEventArgs handler = {&pane_handler_vtbl};
    EventRegistrationToken showing = {0}, hiding = {0};
    IInputPaneInterop *interop;
    IInputPane *pane = NULL;
    HSTRING str;
    HRESULT hr;
    HWND hwnd;
    Rect rect;

    hr = WindowsCreateString( class_name, wcslen( class_name ), &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = RoGetActivationFactory( str, &iid_interop, (void **)&interop );
    WindowsDeleteString( str );
    ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ) /* w8 */, "got hr %#lx.\n", hr );
    if (FAILED(hr)) return;

    hwnd = CreateWindowExW( 0, L"static", L"inputpane", WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, NULL, NULL, NULL, NULL );
    ok( !!hwnd, "CreateWindowExW failed, error %lu.\n", GetLastError() );
    hr = IInputPaneInterop_GetForWindow( interop, hwnd, &IID_IInputPane, (void **)&pane );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        hr = IInputPane_add_Showing( pane, &handler, &showing );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ok( !!showing.value, "got no token.\n" );
        hr = IInputPane_add_Hiding( pane, &handler, &hiding );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ok( !!hiding.value, "got no token.\n" );
        memset( &rect, 0xcc, sizeof(rect) );
        hr = IInputPane_get_OccludedRect( pane, &rect );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ok( !rect.X && !rect.Y && !rect.Width && !rect.Height, "got (%f, %f) %fx%f.\n", rect.X, rect.Y, rect.Width, rect.Height );
        hr = IInputPane_remove_Showing( pane, showing );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = IInputPane_remove_Hiding( pane, hiding );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        IInputPane_Release( pane );
    }
    DestroyWindow( hwnd );
    IInputPaneInterop_Release( interop );
}

START_TEST(uisettings)
{
    HRESULT hr;

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( hr == S_OK, "RoInitialize failed, hr %#lx\n", hr );

    test_UISettings();
    test_UISettings_weak_ref();
    test_AccessibilitySettings();
    test_UIViewSettings();
    test_InputPane();

    RoUninitialize();
}

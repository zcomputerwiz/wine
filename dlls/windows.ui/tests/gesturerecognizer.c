/*
 * Windows.UI.Input.GestureRecognizer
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

/* accountssettings.c owns the module's interface identifiers (initguid.h) */
#define COBJMACROS
#include <stdarg.h>

#include "windef.h"
#include "winbase.h"
#include "winstring.h"

#include "roapi.h"
#include "weakreference.h"

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#include "windows.foundation.h"
#define WIDL_using_Windows_Devices_Input
#define WIDL_using_Windows_UI_Input
#include "windows.ui.input.h"

#include "wine/test.h"

static HRESULT WINAPI handler_QueryInterface( ITypedEventHandler_GestureRecognizer_TappedEventArgs *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_ITypedEventHandler_GestureRecognizer_TappedEventArgs ))
    {
        *out = iface;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI handler_AddRef( ITypedEventHandler_GestureRecognizer_TappedEventArgs *iface )
{
    return 2;
}

static ULONG WINAPI handler_Release( ITypedEventHandler_GestureRecognizer_TappedEventArgs *iface )
{
    return 1;
}

static HRESULT WINAPI handler_Invoke( ITypedEventHandler_GestureRecognizer_TappedEventArgs *iface, IGestureRecognizer *sender, ITappedEventArgs *args )
{
    ok( 0, "unexpected call.\n" );
    return S_OK;
}

static const ITypedEventHandler_GestureRecognizer_TappedEventArgsVtbl handler_vtbl =
{
    handler_QueryInterface, handler_AddRef, handler_Release, handler_Invoke,
};

static ITypedEventHandler_GestureRecognizer_TappedEventArgs tapped_handler = { &handler_vtbl };

/* pointer points cannot be made by a program, so this has what a recognizer says without any */
static void test_settings(void)
{
    static const WCHAR *name = L"Windows.UI.Input.GestureRecognizer";
    CrossSlideThresholds thresholds = {1.0f, 2.0f, 3.0f, 4.0f};
    IWeakReferenceSource *weak_source;
    IMouseWheelParameters *wheel, *wheel2;
    IGestureRecognizer2 *recognizer2;
    IGestureRecognizer *recognizer;
    IActivationFactory *factory;
    EventRegistrationToken token;
    IInspectable *inspectable;
    IWeakReference *weak_ref;
    GestureSettings settings;
    TimeSpan delay;
    boolean flag;
    UINT32 count;
    FLOAT value;
    Point point;
    HSTRING str;
    HRESULT hr;
    LONG ref;

    WindowsCreateString( name, wcslen( name ), &str );
    hr = RoGetActivationFactory( str, &IID_IActivationFactory, (void **)&factory );
    WindowsDeleteString( str );
    ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ), "got hr %#lx.\n", hr );
    if (hr != S_OK) return;
    hr = IActivationFactory_QueryInterface( factory, &IID_IWeakReferenceSource, (void **)&weak_source );
    ok( hr == E_NOINTERFACE, "got hr %#lx.\n", hr );
    hr = IActivationFactory_ActivateInstance( factory, &inspectable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IActivationFactory_Release( factory );
    hr = IInspectable_QueryInterface( inspectable, &IID_IGestureRecognizer, (void **)&recognizer );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IInspectable_Release( inspectable );
    hr = IGestureRecognizer_QueryInterface( recognizer, &IID_IWeakReferenceSource, (void **)&weak_source );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IWeakReferenceSource_GetWeakReference( weak_source, &weak_ref );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IWeakReferenceSource_Release( weak_source );

    settings = 0xdeadbeef;
    hr = IGestureRecognizer_get_GestureSettings( recognizer, &settings );
    ok( hr == S_OK && settings == GestureSettings_None, "got hr %#lx, %#x.\n", hr, settings );
    hr = IGestureRecognizer_put_GestureSettings( recognizer, GestureSettings_Tap | GestureSettings_Hold );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IGestureRecognizer_get_GestureSettings( recognizer, &settings );
    ok( hr == S_OK && settings == (GestureSettings_Tap | GestureSettings_Hold), "got hr %#lx, %#x.\n", hr, settings );
#define check_flag( name, expect ) \
    flag = 2; \
    hr = IGestureRecognizer_get_##name( recognizer, &flag ); \
    ok( hr == S_OK && flag == expect, #name ": got hr %#lx, %d.\n", hr, flag );
    check_flag( IsActive, FALSE );
    check_flag( IsInertial, FALSE );
    check_flag( ShowGestureFeedback, TRUE );
    check_flag( ManipulationExact, FALSE );
    check_flag( CrossSlideHorizontally, FALSE );
    check_flag( CrossSlideExact, FALSE );
    check_flag( AutoProcessInertia, TRUE );
    hr = IGestureRecognizer_put_AutoProcessInertia( recognizer, FALSE );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_flag( AutoProcessInertia, FALSE );
    value = 1.0f;
    hr = IGestureRecognizer_get_InertiaTranslationDeceleration( recognizer, &value );
    ok( hr == S_OK && !value, "got hr %#lx, %f.\n", hr, value );
    hr = IGestureRecognizer_get_CrossSlideThresholds( recognizer, &thresholds );
    ok( hr == S_OK && !thresholds.SelectionStart && !thresholds.RearrangeStart, "got hr %#lx, %f, %f.\n", hr, thresholds.SelectionStart, thresholds.RearrangeStart );

    /* without an own reference count */
    hr = IGestureRecognizer_get_MouseWheelParameters( recognizer, &wheel );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IGestureRecognizer_get_MouseWheelParameters( recognizer, &wheel2 );
    ok( hr == S_OK && wheel == wheel2, "got hr %#lx, %p, %p.\n", hr, wheel, wheel2 );
    IMouseWheelParameters_Release( wheel2 );
    hr = IMouseWheelParameters_get_CharTranslation( wheel, &point );
    ok( hr == S_OK && point.X == 16.0f && point.Y == 16.0f, "got hr %#lx, %f, %f.\n", hr, point.X, point.Y );
    hr = IMouseWheelParameters_get_PageTranslation( wheel, &point );
    ok( hr == S_OK && point.X == 16.0f && point.Y == 16.0f, "got hr %#lx, %f, %f.\n", hr, point.X, point.Y );
    hr = IMouseWheelParameters_get_DeltaScale( wheel, &value );
    ok( hr == S_OK && value == 1.1f, "got hr %#lx, %f.\n", hr, value );
    hr = IMouseWheelParameters_get_DeltaRotationAngle( wheel, &value );
    ok( hr == S_OK && value == 15.0f, "got hr %#lx, %f.\n", hr, value );
    IMouseWheelParameters_Release( wheel );

    hr = IGestureRecognizer_QueryInterface( recognizer, &IID_IGestureRecognizer2, (void **)&recognizer2 );
    ok( hr == S_OK || broken( hr == E_NOINTERFACE ), "got hr %#lx.\n", hr );
    if (hr == S_OK)
    {
        count = 1;
        hr = IGestureRecognizer2_get_TapMinContactCount( recognizer2, &count );
        ok( hr == S_OK && !count, "got hr %#lx, %u.\n", hr, count );
        delay.Duration = 1;
        hr = IGestureRecognizer2_get_HoldStartDelay( recognizer2, &delay );
        ok( hr == S_OK && !delay.Duration, "got hr %#lx, %I64d.\n", hr, delay.Duration );
        IGestureRecognizer2_Release( recognizer2 );
    }

    hr = IGestureRecognizer_add_Tapped( recognizer, &tapped_handler, &token );
    ok( hr == S_OK && token.value, "got hr %#lx, %#I64x.\n", hr, token.value );
    hr = IGestureRecognizer_CompleteGesture( recognizer );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IGestureRecognizer_ProcessInertia( recognizer );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IGestureRecognizer_remove_Tapped( recognizer, token );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IGestureRecognizer_remove_Tapped( recognizer, token );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    ref = IGestureRecognizer_Release( recognizer );
    ok( !ref, "got ref %ld.\n", ref );
    inspectable = (void *)0xdeadbeef;
    hr = IWeakReference_Resolve( weak_ref, &IID_IInspectable, &inspectable );
    ok( hr == S_OK && !inspectable, "got hr %#lx, %p.\n", hr, inspectable );
    IWeakReference_Release( weak_ref );
}

START_TEST(gesturerecognizer)
{
    HRESULT hr;

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    test_settings();
    RoUninitialize();
}

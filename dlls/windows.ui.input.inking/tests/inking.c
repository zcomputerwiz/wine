/*
 * Copyright (C) 2026 WineExplorer contributors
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
#include "initguid.h"
#include <stdarg.h>
#include <string.h>

#include "windef.h"
#include "winbase.h"
#include "winerror.h"
#include "winstring.h"

#include "roapi.h"

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Numerics
#define WIDL_using_Windows_UI
#define WIDL_using_Windows_UI_Input_Inking
#include "windows.foundation.h"
#include "windows.ui.input.inking.h"

#include "wine/test.h"

#define check_interface( obj, iid, supported ) check_interface_( __LINE__, obj, iid, supported )
static void check_interface_( unsigned int line, void *obj, const IID *iid, BOOL supported )
{
    IUnknown *iface = obj, *unk;
    HRESULT hr, expected_hr = supported ? S_OK : E_NOINTERFACE;

    hr = IUnknown_QueryInterface( iface, iid, (void **)&unk );
    ok_(__FILE__, line)( hr == expected_hr, "got hr %#lx.\n", hr );
    if (SUCCEEDED(hr)) IUnknown_Release( unk );
}

static void check_defaults( IInkDrawingAttributes *attributes, InkDrawingAttributesKind expect_kind )
{
    IInkDrawingAttributesPencilProperties *pencil, *pencil2;
    IInkModelerAttributes *modeler, *modeler2;
    IInkModelerAttributes2 *modeler_2;
    IInkDrawingAttributes2 *attributes2;
    IInkDrawingAttributes3 *attributes3;
    IInkDrawingAttributes4 *attributes4;
    IInkDrawingAttributes5 *attributes5;
    InkDrawingAttributesKind kind;
    Matrix3x2 transform;
    PenTipShape tip;
    TimeSpan time;
    boolean flag;
    Color color;
    FLOAT scale;
    DOUBLE opacity;
    Size size;
    HRESULT hr;

    hr = IInkDrawingAttributes_get_Color( attributes, &color );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( color.A == 0xff && !color.R && !color.G && !color.B, "got color %02x%02x%02x%02x.\n", color.A, color.R, color.G, color.B );
    hr = IInkDrawingAttributes_get_PenTip( attributes, &tip );
    ok( hr == S_OK && tip == PenTipShape_Circle, "got hr %#lx, tip %d.\n", hr, tip );
    hr = IInkDrawingAttributes_get_Size( attributes, &size );
    ok( hr == S_OK && size.Width == 2 && size.Height == 2, "got hr %#lx, size %f x %f.\n", hr, size.Width, size.Height );
    hr = IInkDrawingAttributes_get_IgnorePressure( attributes, &flag );
    ok( hr == S_OK && !flag, "got hr %#lx, flag %d.\n", hr, flag );
    hr = IInkDrawingAttributes_get_FitToCurve( attributes, &flag );
    ok( hr == S_OK && flag, "got hr %#lx, flag %d.\n", hr, flag );

    hr = IInkDrawingAttributes_QueryInterface( attributes, &IID_IInkDrawingAttributes2, (void **)&attributes2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkDrawingAttributes2_get_PenTipTransform( attributes2, &transform );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( transform.M11 == 1 && !transform.M12 && !transform.M21 && transform.M22 == 1 && !transform.M31 && !transform.M32,
        "got transform {%f %f %f %f %f %f}.\n", transform.M11, transform.M12, transform.M21, transform.M22, transform.M31, transform.M32 );
    hr = IInkDrawingAttributes2_get_DrawAsHighlighter( attributes2, &flag );
    ok( hr == S_OK && !flag, "got hr %#lx, flag %d.\n", hr, flag );
    IInkDrawingAttributes2_Release( attributes2 );

    hr = IInkDrawingAttributes_QueryInterface( attributes, &IID_IInkDrawingAttributes3, (void **)&attributes3 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkDrawingAttributes3_get_Kind( attributes3, &kind );
    ok( hr == S_OK && kind == expect_kind, "got hr %#lx, kind %d.\n", hr, kind );
    pencil = (void *)0xdeadbeef;
    hr = IInkDrawingAttributes3_get_PencilProperties( attributes3, &pencil );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (expect_kind == InkDrawingAttributesKind_Default) ok( !pencil, "got pencil %p.\n", pencil );
    else
    {
        ok( !!pencil, "got no pencil properties.\n" );
        check_interface( pencil, &IID_IAgileObject, TRUE );
        hr = IInkDrawingAttributes3_get_PencilProperties( attributes3, &pencil2 );
        ok( hr == S_OK && pencil2 == pencil, "got hr %#lx, %p and %p.\n", hr, pencil, pencil2 );
        IInkDrawingAttributesPencilProperties_Release( pencil2 );
        hr = IInkDrawingAttributesPencilProperties_get_Opacity( pencil, &opacity );
        ok( hr == S_OK && opacity == 1.0, "got hr %#lx, opacity %f.\n", hr, opacity );
        IInkDrawingAttributesPencilProperties_Release( pencil );
    }
    IInkDrawingAttributes3_Release( attributes3 );

    hr = IInkDrawingAttributes_QueryInterface( attributes, &IID_IInkDrawingAttributes4, (void **)&attributes4 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkDrawingAttributes4_get_IgnoreTilt( attributes4, &flag );
    ok( hr == S_OK && flag, "got hr %#lx, flag %d.\n", hr, flag );
    IInkDrawingAttributes4_Release( attributes4 );

    hr = IInkDrawingAttributes_QueryInterface( attributes, &IID_IInkDrawingAttributes5, (void **)&attributes5 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkDrawingAttributes5_get_ModelerAttributes( attributes5, &modeler );
    ok( hr == S_OK && !!modeler, "got hr %#lx, modeler %p.\n", hr, modeler );
    hr = IInkDrawingAttributes5_get_ModelerAttributes( attributes5, &modeler2 );
    ok( hr == S_OK && modeler2 == modeler, "got hr %#lx, %p and %p.\n", hr, modeler, modeler2 );
    IInkModelerAttributes_Release( modeler2 );
    hr = IInkModelerAttributes_get_PredictionTime( modeler, &time );
    ok( hr == S_OK && time.Duration == 150000, "got hr %#lx, time %I64d.\n", hr, time.Duration );
    hr = IInkModelerAttributes_get_ScalingFactor( modeler, &scale );
    ok( hr == S_OK && scale > 26.458 && scale < 26.459, "got hr %#lx, scale %f.\n", hr, scale );
    hr = IInkModelerAttributes_QueryInterface( modeler, &IID_IInkModelerAttributes2, (void **)&modeler_2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkModelerAttributes2_get_UseVelocityBasedPressure( modeler_2, &flag );
    ok( hr == S_OK && !flag, "got hr %#lx, flag %d.\n", hr, flag );
    IInkModelerAttributes2_Release( modeler_2 );
    IInkModelerAttributes_Release( modeler );
    IInkDrawingAttributes5_Release( attributes5 );
}

static void test_setters( IInkDrawingAttributes *attributes )
{
    static const Matrix3x2 scale = { 2, 0, 0, 3, 0, 0 }, rotate = { 0, 1, -1, 0, 0, 0 }, singular = { 0 };
    static const Matrix3x2 moved_x = { 1, 0, 0, 1, 1, 0 }, moved_y = { 1, 0, 0, 1, 0, 1 };
    static const struct { INT64 set, get; } times[] =
    {
        { -1, 0 }, { 0, 0 }, { 9999, 9990 }, { 10000, 10000 }, { 19999, 19990 }, { 199999, 199990 },
        { 200001, 200000 }, { 1000000, 200000 },
    };
    IInkModelerAttributes *modeler;
    IInkDrawingAttributes2 *attributes2;
    IInkDrawingAttributes4 *attributes4;
    IInkDrawingAttributes5 *attributes5;
    Matrix3x2 transform;
    Color color = { 0x80, 0x10, 0x20, 0x30 };
    PenTipShape tip;
    TimeSpan time;
    FLOAT factor;
    boolean flag;
    Size size;
    HRESULT hr;
    UINT i;

    size.Width = -1;
    size.Height = 2;
    hr = IInkDrawingAttributes_put_Size( attributes, size );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkDrawingAttributes_get_Size( attributes, &size );
    ok( hr == S_OK && size.Width == -1 && size.Height == 2, "got hr %#lx, size %f x %f.\n", hr, size.Width, size.Height );
    size.Width = size.Height = 0;
    hr = IInkDrawingAttributes_put_Size( attributes, size );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    hr = IInkDrawingAttributes_put_PenTip( attributes, 7 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkDrawingAttributes_get_PenTip( attributes, &tip );
    ok( hr == S_OK && tip == 7, "got hr %#lx, tip %d.\n", hr, tip );

    hr = IInkDrawingAttributes_put_Color( attributes, color );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    memset( &color, 0, sizeof(color) );
    hr = IInkDrawingAttributes_get_Color( attributes, &color );
    ok( hr == S_OK && color.A == 0x80 && color.R == 0x10 && color.G == 0x20 && color.B == 0x30, "got hr %#lx.\n", hr );

    hr = IInkDrawingAttributes_put_IgnorePressure( attributes, TRUE );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkDrawingAttributes_put_FitToCurve( attributes, FALSE );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkDrawingAttributes_get_FitToCurve( attributes, &flag );
    ok( hr == S_OK && !flag, "got hr %#lx, flag %d.\n", hr, flag );

    hr = IInkDrawingAttributes_QueryInterface( attributes, &IID_IInkDrawingAttributes2, (void **)&attributes2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkDrawingAttributes2_put_PenTipTransform( attributes2, scale );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkDrawingAttributes2_get_PenTipTransform( attributes2, &transform );
    ok( hr == S_OK && transform.M11 == 2 && transform.M22 == 3, "got hr %#lx.\n", hr );
    hr = IInkDrawingAttributes2_put_PenTipTransform( attributes2, rotate );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkDrawingAttributes2_put_PenTipTransform( attributes2, moved_x );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    hr = IInkDrawingAttributes2_put_PenTipTransform( attributes2, moved_y );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    hr = IInkDrawingAttributes2_get_PenTipTransform( attributes2, &transform );
    ok( hr == S_OK && !transform.M11 && transform.M12 == 1 && transform.M21 == -1 && !transform.M22, "got hr %#lx.\n", hr );
    hr = IInkDrawingAttributes2_put_PenTipTransform( attributes2, singular );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkDrawingAttributes2_put_DrawAsHighlighter( attributes2, TRUE );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkDrawingAttributes2_get_DrawAsHighlighter( attributes2, &flag );
    ok( hr == S_OK && flag, "got hr %#lx, flag %d.\n", hr, flag );
    IInkDrawingAttributes2_Release( attributes2 );

    hr = IInkDrawingAttributes_QueryInterface( attributes, &IID_IInkDrawingAttributes4, (void **)&attributes4 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkDrawingAttributes4_put_IgnoreTilt( attributes4, FALSE );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkDrawingAttributes4_get_IgnoreTilt( attributes4, &flag );
    ok( hr == S_OK && !flag, "got hr %#lx, flag %d.\n", hr, flag );
    IInkDrawingAttributes4_Release( attributes4 );

    hr = IInkDrawingAttributes_QueryInterface( attributes, &IID_IInkDrawingAttributes5, (void **)&attributes5 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkDrawingAttributes5_get_ModelerAttributes( attributes5, &modeler );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    for (i = 0; i < ARRAY_SIZE(times); i++)
    {
        time.Duration = times[i].set;
        hr = IInkModelerAttributes_put_PredictionTime( modeler, time );
        ok( hr == S_OK, "%u: got hr %#lx.\n", i, hr );
        hr = IInkModelerAttributes_get_PredictionTime( modeler, &time );
        ok( hr == S_OK && time.Duration == times[i].get, "%u: got hr %#lx, time %I64d.\n", i, hr, time.Duration );
    }
    hr = IInkModelerAttributes_put_ScalingFactor( modeler, 3 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkModelerAttributes_put_ScalingFactor( modeler, -1 );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    hr = IInkModelerAttributes_put_ScalingFactor( modeler, 0 );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    hr = IInkModelerAttributes_get_ScalingFactor( modeler, &factor );
    ok( hr == S_OK && factor == 3, "got hr %#lx, factor %f.\n", hr, factor );
    IInkModelerAttributes_Release( modeler );
    IInkDrawingAttributes5_Release( attributes5 );
}

static void test_pencil( IInkDrawingAttributes *attributes )
{
    static const Matrix3x2 identity = { 1, 0, 0, 1, 0, 0 };
    IInkDrawingAttributesPencilProperties *pencil;
    IInkDrawingAttributes2 *attributes2;
    IInkDrawingAttributes3 *attributes3;
    Size size = { 9, 9 };
    PenTipShape tip;
    DOUBLE opacity;
    HRESULT hr;

    hr = IInkDrawingAttributes_put_PenTip( attributes, PenTipShape_Rectangle );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    hr = IInkDrawingAttributes_put_PenTip( attributes, PenTipShape_Circle );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    hr = IInkDrawingAttributes_get_PenTip( attributes, &tip );
    ok( hr == S_OK && tip == PenTipShape_Circle, "got hr %#lx, tip %d.\n", hr, tip );
    hr = IInkDrawingAttributes_put_Size( attributes, size );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkDrawingAttributes_put_IgnorePressure( attributes, TRUE );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    hr = IInkDrawingAttributes_QueryInterface( attributes, &IID_IInkDrawingAttributes2, (void **)&attributes2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkDrawingAttributes2_put_DrawAsHighlighter( attributes2, TRUE );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    hr = IInkDrawingAttributes2_put_DrawAsHighlighter( attributes2, FALSE );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    hr = IInkDrawingAttributes2_put_PenTipTransform( attributes2, identity );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    IInkDrawingAttributes2_Release( attributes2 );

    hr = IInkDrawingAttributes_QueryInterface( attributes, &IID_IInkDrawingAttributes3, (void **)&attributes3 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkDrawingAttributes3_get_PencilProperties( attributes3, &pencil );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkDrawingAttributesPencilProperties_put_Opacity( pencil, 0 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkDrawingAttributesPencilProperties_put_Opacity( pencil, 7 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkDrawingAttributesPencilProperties_put_Opacity( pencil, -1 );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    hr = IInkDrawingAttributesPencilProperties_get_Opacity( pencil, &opacity );
    ok( hr == S_OK && opacity == 7, "got hr %#lx, opacity %f.\n", hr, opacity );
    IInkDrawingAttributesPencilProperties_Release( pencil );
    IInkDrawingAttributes3_Release( attributes3 );
}

static void test_InkDrawingAttributes(void)
{
    static const WCHAR *name = RuntimeClass_Windows_UI_Input_Inking_InkDrawingAttributes;
    IInkDrawingAttributesStatics *statics;
    IInkDrawingAttributes *attributes;
    IActivationFactory *factory;
    IInspectable *inspectable;
    HSTRING str;
    HRESULT hr;

    hr = WindowsCreateString( name, wcslen( name ), &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = RoGetActivationFactory( str, &IID_IActivationFactory, (void **)&factory );
    WindowsDeleteString( str );
    ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ), "got hr %#lx.\n", hr );
    if (hr == REGDB_E_CLASSNOTREG)
    {
        win_skip( "%s runtimeclass not registered, skipping tests.\n", wine_dbgstr_w( name ) );
        return;
    }

    check_interface( factory, &IID_IUnknown, TRUE );
    check_interface( factory, &IID_IInspectable, TRUE );
    check_interface( factory, &IID_IAgileObject, TRUE );
    check_interface( factory, &IID_IInkDrawingAttributesStatics, TRUE );

    hr = IActivationFactory_ActivateInstance( factory, &inspectable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInspectable_QueryInterface( inspectable, &IID_IInkDrawingAttributes, (void **)&attributes );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IInspectable_Release( inspectable );
    check_interface( attributes, &IID_IAgileObject, TRUE );
    hr = IInkDrawingAttributes_GetRuntimeClassName( attributes, &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !wcscmp( WindowsGetStringRawBuffer( str, NULL ), name ), "got %s.\n", wine_dbgstr_w( WindowsGetStringRawBuffer( str, NULL ) ) );
    WindowsDeleteString( str );
    check_defaults( attributes, InkDrawingAttributesKind_Default );
    test_setters( attributes );
    IInkDrawingAttributes_Release( attributes );

    hr = IActivationFactory_QueryInterface( factory, &IID_IInkDrawingAttributesStatics, (void **)&statics );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkDrawingAttributesStatics_CreateForPencil( statics, &attributes );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_defaults( attributes, InkDrawingAttributesKind_Pencil );
    test_pencil( attributes );
    IInkDrawingAttributes_Release( attributes );
    IInkDrawingAttributesStatics_Release( statics );

    IActivationFactory_Release( factory );
}

START_TEST(inking)
{
    HRESULT hr;

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    test_InkDrawingAttributes();

    RoUninitialize();
}

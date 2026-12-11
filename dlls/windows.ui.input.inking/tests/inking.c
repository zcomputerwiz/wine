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
#include <math.h>
#include <stdarg.h>
#include <string.h>

#include "windef.h"
#include "winbase.h"
#include "winerror.h"
#include "winstring.h"

#include "roapi.h"
#include "weakreference.h"

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#define WIDL_using_Windows_Foundation_Numerics
#define WIDL_using_Windows_UI
#define WIDL_using_Windows_UI_Core
#define WIDL_using_Windows_UI_Input_Inking
#define WIDL_using_Windows_UI_Input_Inking_Core
#include "windows.foundation.h"
#include "windows.ui.input.inking.h"
#include "inkrenderer.h"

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

static void check_empty_strokes( IVectorView_InkStroke *view )
{
    IIterable_InkStroke *iterable;
    IIterator_InkStroke *iterator;
    IInkStroke *stroke;
    boolean has_current;
    UINT32 size;
    HRESULT hr;

    hr = IVectorView_InkStroke_get_Size( view, &size );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( size == 0, "got size %u.\n", size );
    stroke = (IInkStroke *)0xdeadbeef;
    hr = IVectorView_InkStroke_GetAt( view, 0, &stroke );
    ok( hr == E_BOUNDS, "got hr %#lx.\n", hr );
    hr = IVectorView_InkStroke_QueryInterface( view, &IID_IIterable_InkStroke, (void **)&iterable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (FAILED(hr)) return;
    hr = IIterable_InkStroke_First( iterable, &iterator );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IIterator_InkStroke_get_HasCurrent( iterator, &has_current );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !has_current, "got has_current %d.\n", has_current );
    IIterator_InkStroke_Release( iterator );
    IIterable_InkStroke_Release( iterable );
}

static void test_InkStrokeContainer(void)
{
    static const WCHAR *name = RuntimeClass_Windows_UI_Input_Inking_InkStrokeContainer;
    IVectorView_InkRecognitionResult *results;
    IInkStrokeContainer2 *container2;
    IInkStrokeContainer *container;
    IActivationFactory *factory;
    IVectorView_InkStroke *view;
    IInspectable *inspectable;
    HSTRING str;
    UINT32 size;
    HRESULT hr;
    Rect rect;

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
    check_interface( factory, &IID_IAgileObject, FALSE );

    hr = IActivationFactory_ActivateInstance( factory, &inspectable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInspectable_QueryInterface( inspectable, &IID_IInkStrokeContainer, (void **)&container );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IInspectable_Release( inspectable );
    check_interface( container, &IID_IInkStrokeContainer2, TRUE );

    memset( &rect, 0xcc, sizeof(rect) );
    hr = IInkStrokeContainer_get_BoundingRect( container, &rect );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( rect.X == 0 && rect.Y == 0 && rect.Width == 0 && rect.Height == 0, "got rect %f,%f %fx%f.\n",
        rect.X, rect.Y, rect.Width, rect.Height );

    hr = IInkStrokeContainer_GetStrokes( container, &view );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_empty_strokes( view );
    IVectorView_InkStroke_Release( view );

    hr = IInkStrokeContainer_GetRecognitionResults( container, &results );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IVectorView_InkRecognitionResult_get_Size( results, &size );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( size == 0, "got size %u.\n", size );
    IVectorView_InkRecognitionResult_Release( results );

    memset( &rect, 0xcc, sizeof(rect) );
    hr = IInkStrokeContainer_DeleteSelected( container, &rect );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( rect.X == 0 && rect.Y == 0 && rect.Width == 0 && rect.Height == 0, "got rect %f,%f %fx%f.\n",
        rect.X, rect.Y, rect.Width, rect.Height );

    hr = IInkStrokeContainer_AddStroke( container, NULL );
    ok( hr == E_POINTER, "got hr %#lx.\n", hr );

    hr = IInkStrokeContainer_QueryInterface( container, &IID_IInkStrokeContainer2, (void **)&container2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkStrokeContainer2_AddStrokes( container2, NULL );
    ok( hr == E_POINTER, "got hr %#lx.\n", hr );
    hr = IInkStrokeContainer2_Clear( container2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IInkStrokeContainer2_Release( container2 );

    IInkStrokeContainer_Release( container );
    IActivationFactory_Release( factory );
}

/* a new ruler's settings are those of Windows 11 */
static void test_ruler( IInkPresenterRuler *ruler )
{
    IInkPresenterStencil *stencil;
    IInkPresenterRuler2 *ruler2;
    InkPresenterStencilKind kind;
    Color color;
    Matrix3x2 m;
    boolean value;
    DOUBLE d;
    HRESULT hr;

    check_interface( ruler, &IID_IWeakReferenceSource, TRUE );
    hr = IInkPresenterRuler_QueryInterface( ruler, &IID_IInkPresenterStencil, (void **)&stencil );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkPresenterStencil_get_Kind( stencil, &kind );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( kind == InkPresenterStencilKind_Ruler, "got %d.\n", kind );
    hr = IInkPresenterStencil_get_IsVisible( stencil, &value );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( value == FALSE, "got %d.\n", value );
    hr = IInkPresenterStencil_get_BackgroundColor( stencil, &color );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( color.A == 0xff && color.R == 0xe6 && color.G == 0xe6 && color.B == 0xe6, "got %02x%02x%02x%02x.\n",
        color.A, color.R, color.G, color.B );
    hr = IInkPresenterStencil_get_ForegroundColor( stencil, &color );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( color.A == 0xff && color.R == 0 && color.G == 0 && color.B == 0, "got %02x%02x%02x%02x.\n",
        color.A, color.R, color.G, color.B );
    hr = IInkPresenterStencil_get_Transform( stencil, &m );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( fabsf( m.M11 - 0.707107f ) < 1e-5 && fabsf( m.M12 - 0.707107f ) < 1e-5 && fabsf( m.M21 + 0.707107f ) < 1e-5 &&
        fabsf( m.M22 - 0.707107f ) < 1e-5 && fabsf( m.M31 + 42.4264f ) < 1e-3 && fabsf( m.M32 + 127.279f ) < 1e-3,
        "got %f %f %f %f %f %f.\n", m.M11, m.M12, m.M21, m.M22, m.M31, m.M32 );
    hr = IInkPresenterStencil_put_IsVisible( stencil, TRUE );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkPresenterStencil_get_IsVisible( stencil, &value );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( value == TRUE, "got %d.\n", value );
    IInkPresenterStencil_Release( stencil );

    hr = IInkPresenterRuler_get_Length( ruler, &d );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( d == 2001.5, "got %f.\n", d );
    hr = IInkPresenterRuler_get_Width( ruler, &d );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( d == 120, "got %f.\n", d );
    hr = IInkPresenterRuler_put_Length( ruler, -5 );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    hr = IInkPresenterRuler_put_Length( ruler, 0 );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    hr = IInkPresenterRuler_get_Length( ruler, &d );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( d == 2001.5, "got %f.\n", d );
    hr = IInkPresenterRuler_put_Width( ruler, -5 );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    hr = IInkPresenterRuler_put_Width( ruler, 1e9 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkPresenterRuler_get_Width( ruler, &d );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( d == 1e9, "got %f.\n", d );

    hr = IInkPresenterRuler_QueryInterface( ruler, &IID_IInkPresenterRuler2, (void **)&ruler2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkPresenterRuler2_get_AreTickMarksVisible( ruler2, &value );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( value == TRUE, "got %d.\n", value );
    hr = IInkPresenterRuler2_get_IsCompassVisible( ruler2, &value );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( value == TRUE, "got %d.\n", value );
    IInkPresenterRuler2_Release( ruler2 );
}

static void test_InkPresenterRuler(void)
{
    static const WCHAR *name = RuntimeClass_Windows_UI_Input_Inking_InkPresenterRuler;
    IActivationFactory *factory;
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
    check_interface( factory, &IID_IInkPresenterRulerFactory, TRUE );
    IActivationFactory_Release( factory );
}

static void test_CoreWetStrokeUpdateSource(void)
{
    static const WCHAR *name = RuntimeClass_Windows_UI_Input_Inking_Core_CoreWetStrokeUpdateSource;
    IActivationFactory *factory;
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
    check_interface( factory, &IID_ICoreWetStrokeUpdateSourceStatics, TRUE );
    IActivationFactory_Release( factory );
}

/* an event handler that is never called: there is no ink input */
static HRESULT WINAPI handler_QueryInterface( ITypedEventHandler_InkPresenter_InkStrokesCollectedEventArgs *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_ITypedEventHandler_InkPresenter_InkStrokesCollectedEventArgs ))
    {
        *out = iface;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static LONG handler_refs = 1;

static ULONG WINAPI handler_AddRef( ITypedEventHandler_InkPresenter_InkStrokesCollectedEventArgs *iface )
{
    return InterlockedIncrement( &handler_refs );
}

static ULONG WINAPI handler_Release( ITypedEventHandler_InkPresenter_InkStrokesCollectedEventArgs *iface )
{
    return InterlockedDecrement( &handler_refs );
}

static HRESULT WINAPI handler_Invoke( ITypedEventHandler_InkPresenter_InkStrokesCollectedEventArgs *iface, IInkPresenter *sender,
                                      IInkStrokesCollectedEventArgs *args )
{
    ok( 0, "unexpected call.\n" );
    return S_OK;
}

static const struct ITypedEventHandler_InkPresenter_InkStrokesCollectedEventArgsVtbl handler_vtbl =
{
    handler_QueryInterface,
    handler_AddRef,
    handler_Release,
    handler_Invoke,
};

static ITypedEventHandler_InkPresenter_InkStrokesCollectedEventArgs handler = { &handler_vtbl };

/* the InkPresenter of an InkCanvas is made by the XAML framework, through a Wine export (WineInkCreatePresenter); the
 * expected values are those of an InkCanvas's presenter on Windows 11 */
static void test_InkPresenter(void)
{
    HRESULT (WINAPI *pWineInkCreatePresenter)( IInkPresenter ** );
    IInkInputProcessingConfiguration *processing, *processing2;
    IInkInputConfiguration *input_config, *input_config2;
    IInkDrawingAttributes *attributes, *attributes2;
    IInkUnprocessedInput *unprocessed, *unprocessed2;
    IInkStrokeContainer *container, *container2;
    IInkSynchronizer *synchronizer, *synchronizer2;
    IInkStrokeInput *stroke_input, *stroke_input2;
    InkHighContrastAdjustment high_contrast;
    ICoreWetStrokeUpdateSourceStatics *wet_statics;
    ICoreWetStrokeUpdateSource *wet, *wet2;
    ICoreInkIndependentInputSourceStatics *independent_statics;
    ICoreInkIndependentInputSource *independent, *independent2;
    ICoreInkIndependentInputSource2 *independent_2;
    ICoreCursor *cursor;
    IInkPresenterRulerFactory *ruler_factory;
    IInkPresenterRuler *ruler, *ruler2;
    IWeakReferenceSource *weak_source;
    IWeakReference *weak;
    IInkPresenter *presenter, *presenter2;
    IInkPresenter2 *presenter_2;
    HSTRING str;
    IInkPresenter3 *presenter_3;
    InkInputRightDragAction right_drag;
    IVectorView_InkStroke *view;
    CoreInputDeviceTypes types;
    EventRegistrationToken token;
    InkInputProcessingMode mode;
    IInspectable *inspectable;
    boolean value;
    HMODULE module;
    HRESULT hr;
    Size size;
    int i;

    module = GetModuleHandleW( L"windows.ui.input.inking.dll" );
    if (!module) module = LoadLibraryW( L"windows.ui.input.inking.dll" );
    pWineInkCreatePresenter = module ? (void *)GetProcAddress( module, "WineInkCreatePresenter" ) : NULL;
    if (!pWineInkCreatePresenter)
    {
        win_skip( "WineInkCreatePresenter not available, skipping tests.\n" );
        return;
    }

    hr = pWineInkCreatePresenter( &presenter );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_interface( presenter, &IID_IUnknown, TRUE );
    check_interface( presenter, &IID_IInspectable, TRUE );
    check_interface( presenter, &IID_IInkPresenter2, TRUE );
    check_interface( presenter, &IID_IInkPresenter3, TRUE );

    hr = IInkPresenter_get_IsInputEnabled( presenter, &value );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( value == TRUE, "got %d.\n", value );
    hr = IInkPresenter_get_InputDeviceTypes( presenter, &types );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( types == CoreInputDeviceTypes_Pen, "got %#x.\n", types );

    /* the parts are the same object each time and know their presenter */
    hr = IInkPresenter_get_StrokeInput( presenter, &stroke_input );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkPresenter_get_StrokeInput( presenter, &stroke_input2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( stroke_input == stroke_input2, "got different objects.\n" );
    check_interface( stroke_input, &IID_IInkPresenter, FALSE );
    hr = IInkStrokeInput_get_InkPresenter( stroke_input, &presenter2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( presenter2 == presenter, "got another presenter.\n" );
    IInkPresenter_Release( presenter2 );
    IInkStrokeInput_Release( stroke_input2 );

    hr = IInkPresenter_get_UnprocessedInput( presenter, &unprocessed );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkPresenter_get_UnprocessedInput( presenter, &unprocessed2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( unprocessed == unprocessed2, "got different objects.\n" );
    hr = IInkUnprocessedInput_get_InkPresenter( unprocessed, &presenter2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( presenter2 == presenter, "got another presenter.\n" );
    IInkPresenter_Release( presenter2 );
    IInkUnprocessedInput_Release( unprocessed2 );

    hr = IInkPresenter_get_InputProcessingConfiguration( presenter, &processing );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkPresenter_get_InputProcessingConfiguration( presenter, &processing2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( processing == processing2, "got different objects.\n" );
    IInkInputProcessingConfiguration_Release( processing2 );
    hr = IInkInputProcessingConfiguration_get_Mode( processing, &mode );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( mode == InkInputProcessingMode_Inking, "got %d.\n", mode );
    hr = IInkInputProcessingConfiguration_get_RightDragAction( processing, &right_drag );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( right_drag == InkInputRightDragAction_AllowProcessing, "got %d.\n", right_drag );

    hr = IInkPresenter_QueryInterface( presenter, &IID_IInkPresenter2, (void **)&presenter_2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkPresenter2_get_HighContrastAdjustment( presenter_2, &high_contrast );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( high_contrast == InkHighContrastAdjustment_UseSystemColorsWhenNecessary, "got %d.\n", high_contrast );
    /* any value is kept */
    hr = IInkPresenter2_put_HighContrastAdjustment( presenter_2, 3 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkPresenter2_get_HighContrastAdjustment( presenter_2, &high_contrast );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( high_contrast == 3, "got %d.\n", high_contrast );
    IInkPresenter2_Release( presenter_2 );

    hr = IInkPresenter_QueryInterface( presenter, &IID_IInkPresenter3, (void **)&presenter_3 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkPresenter3_get_InputConfiguration( presenter_3, &input_config );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkPresenter3_get_InputConfiguration( presenter_3, &input_config2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( input_config == input_config2, "got different objects.\n" );
    IInkInputConfiguration_Release( input_config2 );
    check_interface( input_config, &IID_IInkInputConfiguration2, TRUE );
    hr = IInkInputConfiguration_get_IsPrimaryBarrelButtonInputEnabled( input_config, &value );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( value == TRUE, "got %d.\n", value );
    hr = IInkInputConfiguration_get_IsEraserInputEnabled( input_config, &value );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( value == TRUE, "got %d.\n", value );
    IInkInputConfiguration_Release( input_config );
    IInkPresenter3_Release( presenter_3 );

    /* device types: touch, pen and mouse only */
    for (i = 0; i < 16; i++)
    {
        winetest_push_context( "types %#x", i );
        hr = IInkPresenter_put_InputDeviceTypes( presenter, i );
        ok( hr == (i < 8 ? S_OK : E_INVALIDARG), "got hr %#lx.\n", hr );
        hr = IInkPresenter_get_InputDeviceTypes( presenter, &types );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ok( types == min( i, 7 ), "got %#x.\n", types );
        winetest_pop_context();
    }
    for (i = 0; i < 4; i++)
    {
        winetest_push_context( "mode %d", i );
        hr = IInkInputProcessingConfiguration_put_Mode( processing, i );
        ok( hr == (i < 3 ? S_OK : E_INVALIDARG), "got hr %#lx.\n", hr );
        hr = IInkInputProcessingConfiguration_get_Mode( processing, &mode );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ok( mode == min( i, 2 ), "got %d.\n", mode );
        winetest_pop_context();
    }
    for (i = 0; i < 4; i++)
    {
        winetest_push_context( "right drag %d", i );
        hr = IInkInputProcessingConfiguration_put_RightDragAction( processing, i );
        ok( hr == (i < 2 ? S_OK : E_INVALIDARG), "got hr %#lx.\n", hr );
        hr = IInkInputProcessingConfiguration_get_RightDragAction( processing, &right_drag );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ok( right_drag == min( i, 1 ), "got %d.\n", right_drag );
        winetest_pop_context();
    }
    IInkInputProcessingConfiguration_Release( processing );

    /* the default drawing attributes are kept as a copy */
    hr = IInkPresenter_CopyDefaultDrawingAttributes( presenter, &attributes );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_defaults( attributes, InkDrawingAttributesKind_Default );
    hr = IInkPresenter_CopyDefaultDrawingAttributes( presenter, &attributes2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( attributes != attributes2, "got the same object.\n" );
    IInkDrawingAttributes_Release( attributes2 );
    size.Width = 7;
    size.Height = 9;
    hr = IInkDrawingAttributes_put_Size( attributes, size );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkPresenter_UpdateDefaultDrawingAttributes( presenter, attributes );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkPresenter_CopyDefaultDrawingAttributes( presenter, &attributes2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( attributes != attributes2, "got the same object.\n" );
    hr = IInkDrawingAttributes_get_Size( attributes2, &size );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( size.Width == 7 && size.Height == 9, "got size %fx%f.\n", size.Width, size.Height );
    IInkDrawingAttributes_Release( attributes2 );
    IInkDrawingAttributes_Release( attributes );
    hr = IInkPresenter_UpdateDefaultDrawingAttributes( presenter, NULL );
    ok( hr == E_POINTER, "got hr %#lx.\n", hr );

    /* the stroke container: a null one leaves the current one */
    hr = IInkPresenter_get_StrokeContainer( presenter, &container );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkPresenter_get_StrokeContainer( presenter, &container2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( container == container2, "got different objects.\n" );
    IInkStrokeContainer_Release( container2 );
    hr = IInkStrokeContainer_GetStrokes( container, &view );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_empty_strokes( view );
    IVectorView_InkStroke_Release( view );
    hr = IInkPresenter_put_StrokeContainer( presenter, NULL );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkPresenter_get_StrokeContainer( presenter, &container2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( container == container2, "got different objects.\n" );
    IInkStrokeContainer_Release( container2 );
    IInkStrokeContainer_Release( container );

    /* custom drying: needed for SimpleMultiplePointer; BeginDry and EndDry alternate */
    hr = IInkPresenter_SetPredefinedConfiguration( presenter, InkPresenterPredefinedConfiguration_SimpleMultiplePointer );
    ok( hr == E_ILLEGAL_METHOD_CALL, "got hr %#lx.\n", hr );
    hr = IInkPresenter_SetPredefinedConfiguration( presenter, 2 );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    hr = IInkPresenter_SetPredefinedConfiguration( presenter, InkPresenterPredefinedConfiguration_SimpleSinglePointer );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkPresenter_ActivateCustomDrying( presenter, &synchronizer );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkPresenter_ActivateCustomDrying( presenter, &synchronizer2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IInkSynchronizer_Release( synchronizer2 );
    hr = IInkSynchronizer_EndDry( synchronizer );
    ok( hr == E_ILLEGAL_METHOD_CALL, "got hr %#lx.\n", hr );
    hr = IInkSynchronizer_BeginDry( synchronizer, &view );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_empty_strokes( view );
    IVectorView_InkStroke_Release( view );
    hr = IInkSynchronizer_BeginDry( synchronizer, &view );
    ok( hr == E_ILLEGAL_METHOD_CALL, "got hr %#lx.\n", hr );
    hr = IInkSynchronizer_EndDry( synchronizer );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkSynchronizer_EndDry( synchronizer );
    ok( hr == E_ILLEGAL_METHOD_CALL, "got hr %#lx.\n", hr );
    IInkSynchronizer_Release( synchronizer );
    hr = IInkPresenter_SetPredefinedConfiguration( presenter, InkPresenterPredefinedConfiguration_SimpleMultiplePointer );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    /* events: handlers are kept until removed; removing twice is accepted */
    hr = IInkPresenter_add_StrokesCollected( presenter, &handler, &token );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( handler_refs == 2, "got %ld references.\n", handler_refs );
    hr = IInkPresenter_remove_StrokesCollected( presenter, token );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( handler_refs == 1, "got %ld references.\n", handler_refs );
    hr = IInkPresenter_remove_StrokesCollected( presenter, token );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkPresenter_add_StrokesCollected( presenter, &handler, &token );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    hr = IInkPresenter_put_IsInputEnabled( presenter, FALSE );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkPresenter_get_IsInputEnabled( presenter, &value );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( value == FALSE, "got %d.\n", value );

    /* a weak reference resolves to the presenter while it lives */
    hr = IInkPresenter_QueryInterface( presenter, &IID_IWeakReferenceSource, (void **)&weak_source );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IWeakReferenceSource_GetWeakReference( weak_source, &weak );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IWeakReferenceSource_Release( weak_source );
    hr = IWeakReference_Resolve( weak, &IID_IInkPresenter, (IInspectable **)&presenter2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( presenter2 == presenter, "got another presenter.\n" );
    IInkPresenter_Release( presenter2 );

    /* a presenter's ruler: one only */
    hr = WindowsCreateString( RuntimeClass_Windows_UI_Input_Inking_InkPresenterRuler,
                              wcslen( RuntimeClass_Windows_UI_Input_Inking_InkPresenterRuler ), &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = RoGetActivationFactory( str, &IID_IInkPresenterRulerFactory, (void **)&ruler_factory );
    WindowsDeleteString( str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkPresenterRulerFactory_Create( ruler_factory, presenter, &ruler );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkPresenterRulerFactory_Create( ruler_factory, presenter, &ruler2 );
    ok( hr == E_ILLEGAL_METHOD_CALL, "got hr %#lx.\n", hr );
    IInkPresenterRulerFactory_Release( ruler_factory );
    test_ruler( ruler );
    IInkPresenterRuler_Release( ruler );

    /* the wet strokes of a presenter: the same source each time */
    hr = WindowsCreateString( RuntimeClass_Windows_UI_Input_Inking_Core_CoreWetStrokeUpdateSource,
                              wcslen( RuntimeClass_Windows_UI_Input_Inking_Core_CoreWetStrokeUpdateSource ), &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = RoGetActivationFactory( str, &IID_ICoreWetStrokeUpdateSourceStatics, (void **)&wet_statics );
    WindowsDeleteString( str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = ICoreWetStrokeUpdateSourceStatics_Create( wet_statics, presenter, &wet );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = ICoreWetStrokeUpdateSourceStatics_Create( wet_statics, presenter, &wet2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( wet == wet2, "got different objects.\n" );
    ICoreWetStrokeUpdateSource_Release( wet2 );
    hr = ICoreWetStrokeUpdateSource_get_InkPresenter( wet, &presenter2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( presenter2 == presenter, "got another presenter.\n" );
    IInkPresenter_Release( presenter2 );
    hr = ICoreWetStrokeUpdateSource_add_WetStrokeStarting( wet, (void *)&handler, &token );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = ICoreWetStrokeUpdateSource_remove_WetStrokeStarting( wet, token );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = ICoreWetStrokeUpdateSource_remove_WetStrokeStarting( wet, token );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ICoreWetStrokeUpdateSource_Release( wet );
    /* Windows 11 crashes on a null presenter */
    hr = ICoreWetStrokeUpdateSourceStatics_Create( wet_statics, NULL, &wet );
    ok( hr == E_POINTER, "got hr %#lx.\n", hr );
    ICoreWetStrokeUpdateSourceStatics_Release( wet_statics );

    /* the independent input of a presenter: the same source each time, no cursor until one is set */
    hr = WindowsCreateString( RuntimeClass_Windows_UI_Input_Inking_Core_CoreInkIndependentInputSource,
                              wcslen( RuntimeClass_Windows_UI_Input_Inking_Core_CoreInkIndependentInputSource ), &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = RoGetActivationFactory( str, &IID_ICoreInkIndependentInputSourceStatics, (void **)&independent_statics );
    WindowsDeleteString( str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = ICoreInkIndependentInputSourceStatics_Create( independent_statics, presenter, &independent );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = ICoreInkIndependentInputSourceStatics_Create( independent_statics, presenter, &independent2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( independent == independent2, "got different objects.\n" );
    ICoreInkIndependentInputSource_Release( independent2 );
    hr = ICoreInkIndependentInputSource_get_InkPresenter( independent, &presenter2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( presenter2 == presenter, "got another presenter.\n" );
    IInkPresenter_Release( presenter2 );
    hr = ICoreInkIndependentInputSource_add_PointerPressing( independent, (void *)&handler, &token );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = ICoreInkIndependentInputSource_remove_PointerPressing( independent, token );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = ICoreInkIndependentInputSource_QueryInterface( independent, &IID_ICoreInkIndependentInputSource2, (void **)&independent_2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    cursor = (ICoreCursor *)0xdeadbeef;
    hr = ICoreInkIndependentInputSource2_get_PointerCursor( independent_2, &cursor );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !cursor, "got cursor %p.\n", cursor );
    hr = ICoreInkIndependentInputSource2_put_PointerCursor( independent_2, NULL );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ICoreInkIndependentInputSource2_Release( independent_2 );
    ICoreInkIndependentInputSource_Release( independent );
    hr = ICoreInkIndependentInputSourceStatics_Create( independent_statics, NULL, &independent );
    ok( hr == E_POINTER, "got hr %#lx.\n", hr );
    ICoreInkIndependentInputSourceStatics_Release( independent_statics );

    /* the parts keep the presenter alive; the last release frees the handlers */
    IInkPresenter_Release( presenter );
    ok( handler_refs == 2, "got %ld references.\n", handler_refs );
    hr = IInkStrokeInput_QueryInterface( stroke_input, &IID_IInspectable, (void **)&inspectable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IInspectable_Release( inspectable );
    IInkUnprocessedInput_Release( unprocessed );
    IInkStrokeInput_Release( stroke_input );
    ok( handler_refs == 1, "got %ld references.\n", handler_refs );

    presenter2 = (IInkPresenter *)0xdeadbeef;
    hr = IWeakReference_Resolve( weak, &IID_IInkPresenter, (IInspectable **)&presenter2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !presenter2, "got presenter %p.\n", presenter2 );
    IWeakReference_Release( weak );
}

/* InkD2DRenderer: a COM class; its argument checks come before any drawing */
static void test_InkD2DRenderer(void)
{
    IInkD2DRenderer2 *renderer2;
    IInkD2DRenderer *renderer;
    IInkStrokeContainer *container;
    IVectorView_InkStroke *strokes;
    IInspectable *inspectable;
    HSTRING str;
    HRESULT hr;

    hr = CoCreateInstance( &CLSID_InkD2DRenderer, NULL, CLSCTX_INPROC_SERVER, &IID_IInkD2DRenderer, (void **)&renderer );
    ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ), "got hr %#lx.\n", hr );
    if (hr != S_OK)
    {
        win_skip( "InkD2DRenderer not registered, skipping tests.\n" );
        return;
    }
    check_interface( renderer, &IID_IUnknown, TRUE );
    check_interface( renderer, &IID_IInkD2DRenderer2, TRUE );
    check_interface( renderer, &IID_IInspectable, FALSE );

    hr = IInkD2DRenderer_Draw( renderer, NULL, NULL, FALSE );
    ok( hr == E_POINTER, "got hr %#lx.\n", hr );

    /* the strokes of an empty container, without a device context */
    hr = WindowsCreateString( RuntimeClass_Windows_UI_Input_Inking_InkStrokeContainer,
                              wcslen( RuntimeClass_Windows_UI_Input_Inking_InkStrokeContainer ), &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = RoActivateInstance( str, &inspectable );
    WindowsDeleteString( str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInspectable_QueryInterface( inspectable, &IID_IInkStrokeContainer, (void **)&container );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IInspectable_Release( inspectable );
    hr = IInkStrokeContainer_GetStrokes( container, &strokes );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkD2DRenderer_Draw( renderer, NULL, (IUnknown *)strokes, FALSE );
    ok( hr == E_POINTER, "got hr %#lx.\n", hr );

    hr = IInkD2DRenderer_QueryInterface( renderer, &IID_IInkD2DRenderer2, (void **)&renderer2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkD2DRenderer2_Draw( renderer2, NULL, NULL, USE_ORIGINAL_COLORS );
    ok( hr == E_POINTER, "got hr %#lx.\n", hr );
    IInkD2DRenderer2_Release( renderer2 );

    IVectorView_InkStroke_Release( strokes );
    IInkStrokeContainer_Release( container );
    IInkD2DRenderer_Release( renderer );
}

START_TEST(inking)
{
    HRESULT hr;

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    test_InkDrawingAttributes();
    test_InkStrokeContainer();
    test_InkPresenterRuler();
    test_CoreWetStrokeUpdateSource();
    test_InkPresenter();
    test_InkD2DRenderer();

    RoUninitialize();
}

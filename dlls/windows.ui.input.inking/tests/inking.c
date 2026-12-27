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
#include "d2d1.h"
#include "wincodec.h"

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

/* a handler of any typed event: counts the calls, keeps the last arguments, may cancel a wet stroke */
struct test_handler
{
    IUnknown IUnknown_iface;
    LONG calls;
    IInspectable *sender;
    IInspectable *args;
    BOOL cancel;
};

typedef struct test_handler_vtbl
{
    HRESULT (WINAPI *QueryInterface)( IUnknown *iface, REFIID iid, void **out );
    ULONG (WINAPI *AddRef)( IUnknown *iface );
    ULONG (WINAPI *Release)( IUnknown *iface );
    HRESULT (WINAPI *Invoke)( IUnknown *iface, IInspectable *sender, IInspectable *args );
} test_handler_vtbl;

static HRESULT WINAPI test_handler_QueryInterface( IUnknown *iface, REFIID iid, void **out )
{
    *out = iface;
    return S_OK;
}

static ULONG WINAPI test_handler_AddRef( IUnknown *iface ) { return 2; }
static ULONG WINAPI test_handler_Release( IUnknown *iface ) { return 1; }

static HRESULT WINAPI test_handler_Invoke( IUnknown *iface, IInspectable *sender, IInspectable *args )
{
    struct test_handler *impl = CONTAINING_RECORD( iface, struct test_handler, IUnknown_iface );
    ICoreWetStrokeUpdateEventArgs *wet_args;

    impl->calls++;
    if (impl->args) IInspectable_Release( impl->args );
    if ((impl->args = args)) IInspectable_AddRef( args );
    impl->sender = sender;
    if (impl->cancel && SUCCEEDED(IInspectable_QueryInterface( args, &IID_ICoreWetStrokeUpdateEventArgs, (void **)&wet_args )))
    {
        ICoreWetStrokeUpdateEventArgs_put_Disposition( wet_args, CoreWetStrokeDisposition_Canceled );
        ICoreWetStrokeUpdateEventArgs_Release( wet_args );
    }
    return S_OK;
}

static const test_handler_vtbl test_handler_vtbl_impl =
{
    test_handler_QueryInterface,
    test_handler_AddRef,
    test_handler_Release,
    test_handler_Invoke,
};

static void test_handler_init( struct test_handler *handler )
{
    memset( handler, 0, sizeof(*handler) );
    handler->IUnknown_iface.lpVtbl = (IUnknownVtbl *)&test_handler_vtbl_impl;
}

static void test_handler_clear( struct test_handler *handler )
{
    if (handler->args) IInspectable_Release( handler->args );
    handler->args = NULL;
    handler->calls = 0;
}

/* WineInkPresenterInput's point (presenter.c) */
struct wine_ink_input
{
    FLOAT x, y, pressure;
    UINT64 timestamp;
    UINT32 color;
    FLOAT width;
    UINT32 flags;
};

static UINT32 view_size( IVectorView_InkStroke *view )
{
    UINT32 size = 0xdeadbeef;
    HRESULT hr = IVectorView_InkStroke_get_Size( view, &size );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    return size;
}

/* pointer input of the canvas, as the XAML framework gives it: strokes are inked, raising the wet stroke updates, and
 * collected into the container, or for custom drying */
static void test_presenter_input(void)
{
    HRESULT (WINAPI *pWineInkCreatePresenter)( IInkPresenter ** );
    HRESULT (WINAPI *pWineInkPresenterInput)( IInkPresenter *, UINT32, UINT32, UINT32, struct wine_ink_input * );
    struct test_handler collected, starting, continuing, stopping, completed, canceled;
    ICoreWetStrokeUpdateSourceStatics *wet_statics;
    ICoreWetStrokeUpdateEventArgs *wet_args;
    IInkStrokesCollectedEventArgs *collected_args;
    EventRegistrationToken tokens[6];
    IInkStrokeContainer *container;
    IInkSynchronizer *synchronizer;
    IVectorView_InkStroke *strokes;
    IVector_InkPoint *points;
    ICoreWetStrokeUpdateSource *wet;
    struct wine_ink_input input;
    IInkPresenter *presenter;
    IInkStroke *stroke;
    IInkStroke2 *stroke2;
    IInkStroke3 *stroke3;
    IReference_DateTime *started;
    IReference_TimeSpan *duration;
    IVectorView_InkPoint *ink_points;
    UINT32 size, pointer_id;
    LONG calls, starting_calls;
    HMODULE module;
    HSTRING str;
    HRESULT hr;

    module = GetModuleHandleW( L"windows.ui.input.inking.dll" );
    if (!module) module = LoadLibraryW( L"windows.ui.input.inking.dll" );
    pWineInkCreatePresenter = module ? (void *)GetProcAddress( module, "WineInkCreatePresenter" ) : NULL;
    pWineInkPresenterInput = module ? (void *)GetProcAddress( module, "WineInkPresenterInput" ) : NULL;
    if (!pWineInkCreatePresenter || !pWineInkPresenterInput)
    {
        win_skip( "WineInkPresenterInput not available, skipping tests.\n" );
        return;
    }

    hr = pWineInkCreatePresenter( &presenter );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = WindowsCreateString( RuntimeClass_Windows_UI_Input_Inking_Core_CoreWetStrokeUpdateSource,
                              wcslen( RuntimeClass_Windows_UI_Input_Inking_Core_CoreWetStrokeUpdateSource ), &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = RoGetActivationFactory( str, &IID_ICoreWetStrokeUpdateSourceStatics, (void **)&wet_statics );
    WindowsDeleteString( str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = ICoreWetStrokeUpdateSourceStatics_Create( wet_statics, presenter, &wet );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ICoreWetStrokeUpdateSourceStatics_Release( wet_statics );

    test_handler_init( &collected );
    test_handler_init( &starting );
    test_handler_init( &continuing );
    test_handler_init( &stopping );
    test_handler_init( &completed );
    test_handler_init( &canceled );
    hr = IInkPresenter_add_StrokesCollected( presenter, (void *)&collected.IUnknown_iface, &tokens[0] );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ICoreWetStrokeUpdateSource_add_WetStrokeStarting( wet, (void *)&starting.IUnknown_iface, &tokens[1] );
    ICoreWetStrokeUpdateSource_add_WetStrokeContinuing( wet, (void *)&continuing.IUnknown_iface, &tokens[2] );
    ICoreWetStrokeUpdateSource_add_WetStrokeStopping( wet, (void *)&stopping.IUnknown_iface, &tokens[3] );
    ICoreWetStrokeUpdateSource_add_WetStrokeCompleted( wet, (void *)&completed.IUnknown_iface, &tokens[4] );
    ICoreWetStrokeUpdateSource_add_WetStrokeCanceled( wet, (void *)&canceled.IUnknown_iface, &tokens[5] );

    memset( &input, 0, sizeof(input) );
    input.pressure = 0.5;

    /* the presenter takes pens only */
    input.x = input.y = 10;
    hr = pWineInkPresenterInput( presenter, 0, CoreInputDeviceTypes_Mouse, 1, &input );
    ok( hr == S_FALSE, "got hr %#lx.\n", hr );
    ok( !input.flags, "got flags %#x.\n", input.flags );
    ok( !starting.calls, "got %ld calls.\n", starting.calls );
    hr = pWineInkPresenterInput( presenter, 1, CoreInputDeviceTypes_Pen, 1, &input );
    ok( hr == S_FALSE, "got hr %#lx.\n", hr );

    /* a stroke: pressed, moved, released */
    hr = pWineInkPresenterInput( presenter, 0, CoreInputDeviceTypes_Pen, 7, &input );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( input.flags == 1, "got flags %#x.\n", input.flags );
    ok( input.color == 0xff000000, "got color %#x.\n", input.color );
    ok( input.width == 2, "got width %f.\n", input.width );
    ok( starting.calls == 1, "got %ld calls.\n", starting.calls );
    ok( starting.sender == (IInspectable *)wet, "got sender %p.\n", starting.sender );
    hr = IInspectable_QueryInterface( starting.args, &IID_ICoreWetStrokeUpdateEventArgs, (void **)&wet_args );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = ICoreWetStrokeUpdateEventArgs_get_PointerId( wet_args, &pointer_id );
    ok( hr == S_OK && pointer_id == 7, "got hr %#lx, pointer id %u.\n", hr, pointer_id );
    hr = ICoreWetStrokeUpdateEventArgs_get_NewInkPoints( wet_args, &points );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IVector_InkPoint_get_Size( points, &size );
    ok( hr == S_OK && size == 1, "got hr %#lx, size %u.\n", hr, size );
    IVector_InkPoint_Release( points );
    ICoreWetStrokeUpdateEventArgs_Release( wet_args );

    input.x = 20;
    hr = pWineInkPresenterInput( presenter, 1, CoreInputDeviceTypes_Pen, 7, &input );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( continuing.calls == 1, "got %ld calls.\n", continuing.calls );
    /* another pointer's input is not the stroke's */
    hr = pWineInkPresenterInput( presenter, 1, CoreInputDeviceTypes_Pen, 8, &input );
    ok( hr == S_FALSE, "got hr %#lx.\n", hr );
    /* nor does another pointer's press (a palm under the pen) take the stroke over */
    hr = pWineInkPresenterInput( presenter, 0, CoreInputDeviceTypes_Pen, 8, &input );
    ok( hr == S_FALSE, "got hr %#lx.\n", hr );
    ok( !input.flags, "got flags %#x.\n", input.flags );
    ok( starting.calls == 1, "got %ld calls.\n", starting.calls );
    ok( !canceled.calls, "got %ld calls.\n", canceled.calls );
    input.x = 30;
    input.y = 20;
    ok( !collected.calls, "got %ld calls.\n", collected.calls );
    hr = pWineInkPresenterInput( presenter, 2, CoreInputDeviceTypes_Pen, 7, &input );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( stopping.calls == 1, "got %ld calls.\n", stopping.calls );
    ok( completed.calls == 1, "got %ld calls.\n", completed.calls );
    ok( collected.calls == 1, "got %ld calls.\n", collected.calls );
    ok( collected.sender == (IInspectable *)presenter, "got sender %p.\n", collected.sender );

    hr = IInspectable_QueryInterface( collected.args, &IID_IInkStrokesCollectedEventArgs, (void **)&collected_args );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkStrokesCollectedEventArgs_get_Strokes( collected_args, &strokes );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( view_size( strokes ) == 1, "got %u strokes.\n", view_size( strokes ) );
    hr = IVectorView_InkStroke_GetAt( strokes, 0, &stroke );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkStroke_QueryInterface( stroke, &IID_IInkStroke2, (void **)&stroke2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkStroke2_GetInkPoints( stroke2, &ink_points );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IVectorView_InkPoint_get_Size( ink_points, &size );
    ok( hr == S_OK && size == 3, "got hr %#lx, size %u.\n", hr, size );
    {
        IIterable_InkPoint *iterable = NULL;
        IIterator_InkPoint *iterator = NULL;
        IInkPoint *pts[2] = {0};
        UINT32 count = 0xdeadbeef, i;

        hr = IVectorView_InkPoint_GetMany( ink_points, 3, 2, pts, &count );
        ok( hr == S_OK && count == 0, "view GetMany at end got hr %#lx, count %u.\n", hr, count );
        hr = IVectorView_InkPoint_QueryInterface( ink_points, &IID_IIterable_InkPoint, (void **)&iterable );
        ok( hr == S_OK && iterable, "got hr %#lx.\n", hr );
        if (SUCCEEDED(hr) && iterable)
        {
            hr = IIterable_InkPoint_First( iterable, &iterator );
            ok( hr == S_OK && iterator, "got hr %#lx.\n", hr );
            if (SUCCEEDED(hr) && iterator)
            {
                count = 0xdeadbeef;
                hr = IIterator_InkPoint_GetMany( iterator, 2, pts, &count );
                ok( hr == S_OK && count == 2, "iter GetMany #1 got hr %#lx, count %u.\n", hr, count );
                if (SUCCEEDED(hr)) for (i = 0; i < count; i++) IInkPoint_Release( pts[i] );
                count = 0xdeadbeef;
                hr = IIterator_InkPoint_GetMany( iterator, 2, pts, &count );
                ok( hr == S_OK && count == 1, "iter GetMany #2 got hr %#lx, count %u.\n", hr, count );
                if (SUCCEEDED(hr)) for (i = 0; i < count; i++) IInkPoint_Release( pts[i] );
                count = 0xdeadbeef;
                hr = IIterator_InkPoint_GetMany( iterator, 2, pts, &count );
                ok( hr == S_OK && count == 0, "iter GetMany #3 got hr %#lx, count %u.\n", hr, count );
                if (SUCCEEDED(hr)) for (i = 0; i < count; i++) IInkPoint_Release( pts[i] );
                IIterator_InkPoint_Release( iterator );
            }
            IIterable_InkPoint_Release( iterable );
        }
    }
    IVectorView_InkPoint_Release( ink_points );
    IInkStroke2_Release( stroke2 );
    /* an inked stroke has a start time and a duration (a built one has neither) */
    hr = IInkStroke_QueryInterface( stroke, &IID_IInkStroke3, (void **)&stroke3 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    started = NULL;
    hr = IInkStroke3_get_StrokeStartedTime( stroke3, &started );
    ok( hr == S_OK && !!started, "got hr %#lx, started %p.\n", hr, started );
    if (started) IReference_DateTime_Release( started );
    duration = NULL;
    hr = IInkStroke3_get_StrokeDuration( stroke3, &duration );
    ok( hr == S_OK && !!duration, "got hr %#lx, duration %p.\n", hr, duration );
    if (duration) IReference_TimeSpan_Release( duration );
    IInkStroke3_Release( stroke3 );
    IInkStroke_Release( stroke );
    IVectorView_InkStroke_Release( strokes );
    IInkStrokesCollectedEventArgs_Release( collected_args );

    /* without custom drying the stroke is in the presenter's container */
    hr = IInkPresenter_get_StrokeContainer( presenter, &container );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkStrokeContainer_GetStrokes( container, &strokes );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( view_size( strokes ) == 1, "got %u strokes.\n", view_size( strokes ) );
    IVectorView_InkStroke_Release( strokes );

    /* a handler cancels the stroke */
    test_handler_clear( &collected );
    starting.cancel = TRUE;
    hr = pWineInkPresenterInput( presenter, 0, CoreInputDeviceTypes_Pen, 7, &input );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( canceled.calls == 1, "got %ld calls.\n", canceled.calls );
    hr = pWineInkPresenterInput( presenter, 2, CoreInputDeviceTypes_Pen, 7, &input );
    ok( hr == S_FALSE, "got hr %#lx.\n", hr );
    ok( !collected.calls, "got %ld calls.\n", collected.calls );
    starting.cancel = FALSE;

    /* under custom drying the strokes wait for the synchronizer */
    hr = IInkPresenter_ActivateCustomDrying( presenter, &synchronizer );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = pWineInkPresenterInput( presenter, 0, CoreInputDeviceTypes_Pen, 7, &input );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( input.flags == 3, "got flags %#x.\n", input.flags );
    hr = pWineInkPresenterInput( presenter, 2, CoreInputDeviceTypes_Pen, 7, &input );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( collected.calls == 1, "got %ld calls.\n", collected.calls );
    hr = IInkStrokeContainer_GetStrokes( container, &strokes );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( view_size( strokes ) == 1, "got %u strokes.\n", view_size( strokes ) );
    IVectorView_InkStroke_Release( strokes );
    hr = IInkSynchronizer_BeginDry( synchronizer, &strokes );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( view_size( strokes ) == 1, "got %u strokes.\n", view_size( strokes ) );
    IVectorView_InkStroke_Release( strokes );
    hr = IInkSynchronizer_EndDry( synchronizer );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkSynchronizer_BeginDry( synchronizer, &strokes );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( view_size( strokes ) == 0, "got %u strokes.\n", view_size( strokes ) );
    IVectorView_InkStroke_Release( strokes );
    IInkSynchronizer_EndDry( synchronizer );

    /* the same pointer pressed again (its release was lost): the old stroke is canceled, a new one starts */
    calls = canceled.calls;
    starting_calls = starting.calls;
    test_handler_clear( &collected );
    hr = pWineInkPresenterInput( presenter, 0, CoreInputDeviceTypes_Pen, 7, &input );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = pWineInkPresenterInput( presenter, 1, CoreInputDeviceTypes_Pen, 7, &input );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = pWineInkPresenterInput( presenter, 0, CoreInputDeviceTypes_Pen, 7, &input );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( input.flags == 3, "got flags %#x.\n", input.flags );
    ok( canceled.calls == calls + 1, "got %ld calls.\n", canceled.calls );
    ok( starting.calls == starting_calls + 2, "got %ld calls.\n", starting.calls );
    ok( !collected.calls, "got %ld calls.\n", collected.calls );
    hr = pWineInkPresenterInput( presenter, 2, CoreInputDeviceTypes_Pen, 7, &input );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( collected.calls == 1, "got %ld calls.\n", collected.calls );
    hr = IInkSynchronizer_BeginDry( synchronizer, &strokes );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( view_size( strokes ) == 1, "got %u strokes.\n", view_size( strokes ) );
    hr = IVectorView_InkStroke_GetAt( strokes, 0, &stroke );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkStroke_QueryInterface( stroke, &IID_IInkStroke2, (void **)&stroke2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkStroke2_GetInkPoints( stroke2, &ink_points );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    /* the new stroke's press and release only */
    hr = IVectorView_InkPoint_get_Size( ink_points, &size );
    ok( hr == S_OK && size == 2, "got hr %#lx, size %u.\n", hr, size );
    IVectorView_InkPoint_Release( ink_points );
    IInkStroke2_Release( stroke2 );
    IInkStroke_Release( stroke );
    IVectorView_InkStroke_Release( strokes );
    IInkSynchronizer_EndDry( synchronizer );
    IInkSynchronizer_Release( synchronizer );

    /* input disabled */
    hr = IInkPresenter_put_IsInputEnabled( presenter, FALSE );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = pWineInkPresenterInput( presenter, 0, CoreInputDeviceTypes_Pen, 7, &input );
    ok( hr == S_FALSE, "got hr %#lx.\n", hr );

    IInkStrokeContainer_Release( container );
    IInkPresenter_remove_StrokesCollected( presenter, tokens[0] );
    ICoreWetStrokeUpdateSource_remove_WetStrokeStarting( wet, tokens[1] );
    ICoreWetStrokeUpdateSource_remove_WetStrokeContinuing( wet, tokens[2] );
    ICoreWetStrokeUpdateSource_remove_WetStrokeStopping( wet, tokens[3] );
    ICoreWetStrokeUpdateSource_remove_WetStrokeCompleted( wet, tokens[4] );
    ICoreWetStrokeUpdateSource_remove_WetStrokeCanceled( wet, tokens[5] );
    test_handler_clear( &collected );
    test_handler_clear( &starting );
    test_handler_clear( &continuing );
    test_handler_clear( &stopping );
    test_handler_clear( &completed );
    test_handler_clear( &canceled );
    ICoreWetStrokeUpdateSource_Release( wet );
    IInkPresenter_Release( presenter );
}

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
    view = (void *)0xdeadbeef;
    hr = IInkSynchronizer_BeginDry( synchronizer, &view );
    ok( hr == E_ILLEGAL_METHOD_CALL, "got hr %#lx.\n", hr );
    ok( !view, "got view %p.\n", view );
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

/* an IIterable<Point> over an array; one iteration at a time */
struct point_list
{
    IIterable_Point IIterable_Point_iface;
    IIterator_Point IIterator_Point_iface;
    const Point *points;
    UINT32 count;
    UINT32 index;
};

static struct point_list *impl_from_IIterable_Point( IIterable_Point *iface )
{
    return CONTAINING_RECORD( iface, struct point_list, IIterable_Point_iface );
}

static HRESULT WINAPI point_list_QueryInterface( IIterable_Point *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IIterable_Point ))
    {
        *out = iface;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI point_list_AddRef( IIterable_Point *iface ) { return 2; }
static ULONG WINAPI point_list_Release( IIterable_Point *iface ) { return 1; }
static HRESULT WINAPI point_list_GetIids( IIterable_Point *iface, ULONG *count, IID **iids ) { return E_NOTIMPL; }
static HRESULT WINAPI point_list_GetRuntimeClassName( IIterable_Point *iface, HSTRING *name ) { return E_NOTIMPL; }
static HRESULT WINAPI point_list_GetTrustLevel( IIterable_Point *iface, TrustLevel *level ) { return E_NOTIMPL; }

static HRESULT WINAPI point_list_First( IIterable_Point *iface, IIterator_Point **value )
{
    struct point_list *impl = impl_from_IIterable_Point( iface );
    impl->index = 0;
    *value = &impl->IIterator_Point_iface;
    return S_OK;
}

static const IIterable_PointVtbl point_list_vtbl =
{
    point_list_QueryInterface,
    point_list_AddRef,
    point_list_Release,
    point_list_GetIids,
    point_list_GetRuntimeClassName,
    point_list_GetTrustLevel,
    point_list_First,
};

static struct point_list *impl_from_IIterator_Point( IIterator_Point *iface )
{
    return CONTAINING_RECORD( iface, struct point_list, IIterator_Point_iface );
}

static HRESULT WINAPI point_iter_QueryInterface( IIterator_Point *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IIterator_Point ))
    {
        *out = iface;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI point_iter_AddRef( IIterator_Point *iface ) { return 2; }
static ULONG WINAPI point_iter_Release( IIterator_Point *iface ) { return 1; }
static HRESULT WINAPI point_iter_GetIids( IIterator_Point *iface, ULONG *count, IID **iids ) { return E_NOTIMPL; }
static HRESULT WINAPI point_iter_GetRuntimeClassName( IIterator_Point *iface, HSTRING *name ) { return E_NOTIMPL; }
static HRESULT WINAPI point_iter_GetTrustLevel( IIterator_Point *iface, TrustLevel *level ) { return E_NOTIMPL; }

static HRESULT WINAPI point_iter_get_Current( IIterator_Point *iface, Point *value )
{
    struct point_list *impl = impl_from_IIterator_Point( iface );
    if (impl->index >= impl->count) return E_BOUNDS;
    *value = impl->points[impl->index];
    return S_OK;
}

static HRESULT WINAPI point_iter_get_HasCurrent( IIterator_Point *iface, boolean *value )
{
    struct point_list *impl = impl_from_IIterator_Point( iface );
    *value = impl->index < impl->count;
    return S_OK;
}

static HRESULT WINAPI point_iter_MoveNext( IIterator_Point *iface, boolean *value )
{
    struct point_list *impl = impl_from_IIterator_Point( iface );
    if (impl->index < impl->count) impl->index++;
    *value = impl->index < impl->count;
    return S_OK;
}

static HRESULT WINAPI point_iter_GetMany( IIterator_Point *iface, UINT32 size, Point *items, UINT32 *count )
{
    struct point_list *impl = impl_from_IIterator_Point( iface );
    for (*count = 0; *count < size && impl->index < impl->count; (*count)++) items[*count] = impl->points[impl->index++];
    return S_OK;
}

static const IIterator_PointVtbl point_iter_vtbl =
{
    point_iter_QueryInterface,
    point_iter_AddRef,
    point_iter_Release,
    point_iter_GetIids,
    point_iter_GetRuntimeClassName,
    point_iter_GetTrustLevel,
    point_iter_get_Current,
    point_iter_get_HasCurrent,
    point_iter_MoveNext,
    point_iter_GetMany,
};

static IIterable_Point *point_list_init( struct point_list *list, const Point *points, UINT32 count )
{
    list->IIterable_Point_iface.lpVtbl = &point_list_vtbl;
    list->IIterator_Point_iface.lpVtbl = &point_iter_vtbl;
    list->points = points;
    list->count = count;
    list->index = 0;
    return &list->IIterable_Point_iface;
}

static BOOL compare_float( FLOAT a, FLOAT b )
{
    return fabsf( a - b ) < 1e-3;
}

#define check_rect( rect, x, y, w, h ) check_rect_( __LINE__, rect, x, y, w, h )
static void check_rect_( unsigned int line, const Rect *rect, FLOAT x, FLOAT y, FLOAT w, FLOAT h )
{
    ok_(__FILE__, line)( compare_float( rect->X, x ) && compare_float( rect->Y, y ) &&
                         compare_float( rect->Width, w ) && compare_float( rect->Height, h ),
                         "got rect %f,%f %fx%f.\n", rect->X, rect->Y, rect->Width, rect->Height );
}

struct segment_data
{
    Point position, control1, control2;
    FLOAT pressure;
};

#define check_segments( stroke, expect, count ) check_segments_( __LINE__, stroke, expect, count )
static void check_segments_( unsigned int line, IInkStroke *stroke, const struct segment_data *expect, UINT32 count )
{
    IVectorView_InkStrokeRenderingSegment *segments;
    IInkStrokeRenderingSegment *segment;
    FLOAT pressure, tilt_x, tilt_y, twist;
    Point position, control1, control2;
    UINT32 i, size;
    HRESULT hr;

    hr = IInkStroke_GetRenderingSegments( stroke, &segments );
    ok_(__FILE__, line)( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IVectorView_InkStrokeRenderingSegment_get_Size( segments, &size );
    ok_(__FILE__, line)( hr == S_OK, "got hr %#lx.\n", hr );
    ok_(__FILE__, line)( size == count, "got size %u.\n", size );
    for (i = 0; i < size && i < count; i++)
    {
        hr = IVectorView_InkStrokeRenderingSegment_GetAt( segments, i, &segment );
        ok_(__FILE__, line)( hr == S_OK, "got hr %#lx.\n", hr );
        IInkStrokeRenderingSegment_get_Position( segment, &position );
        IInkStrokeRenderingSegment_get_BezierControlPoint1( segment, &control1 );
        IInkStrokeRenderingSegment_get_BezierControlPoint2( segment, &control2 );
        IInkStrokeRenderingSegment_get_Pressure( segment, &pressure );
        IInkStrokeRenderingSegment_get_TiltX( segment, &tilt_x );
        IInkStrokeRenderingSegment_get_TiltY( segment, &tilt_y );
        IInkStrokeRenderingSegment_get_Twist( segment, &twist );
        ok_(__FILE__, line)( compare_float( position.X, expect[i].position.X ) && compare_float( position.Y, expect[i].position.Y ),
                             "%u: got position %f,%f.\n", i, position.X, position.Y );
        ok_(__FILE__, line)( compare_float( control1.X, expect[i].control1.X ) && compare_float( control1.Y, expect[i].control1.Y ),
                             "%u: got control1 %f,%f.\n", i, control1.X, control1.Y );
        ok_(__FILE__, line)( compare_float( control2.X, expect[i].control2.X ) && compare_float( control2.Y, expect[i].control2.Y ),
                             "%u: got control2 %f,%f.\n", i, control2.X, control2.Y );
        ok_(__FILE__, line)( compare_float( pressure, expect[i].pressure ), "%u: got pressure %f.\n", i, pressure );
        ok_(__FILE__, line)( twist == 0, "%u: got twist %f.\n", i, twist );
        IInkStrokeRenderingSegment_Release( segment );
    }
    IVectorView_InkStrokeRenderingSegment_Release( segments );
}

static UINT32 stroke_id( IInkStroke *stroke )
{
    IInkStroke3 *stroke3;
    UINT32 id = 0;
    HRESULT hr;

    hr = IInkStroke_QueryInterface( stroke, &IID_IInkStroke3, (void **)&stroke3 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (FAILED(hr)) return 0;
    hr = IInkStroke3_get_Id( stroke3, &id );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IInkStroke3_Release( stroke3 );
    return id;
}

static IInspectable *activate( const WCHAR *name )
{
    IInspectable *inspectable = NULL;
    HSTRING str;
    HRESULT hr;

    hr = WindowsCreateString( name, wcslen( name ), &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = RoActivateInstance( str, &inspectable );
    WindowsDeleteString( str );
    ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ), "got hr %#lx.\n", hr );
    return inspectable;
}

static IInkStroke *create_stroke( IInkStrokeBuilder *builder, const Point *points, UINT32 count )
{
    struct point_list list;
    IInkStroke *stroke = NULL;
    HRESULT hr;

    hr = IInkStrokeBuilder_CreateStroke( builder, point_list_init( &list, points, count ), &stroke );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    return stroke;
}

/* values of Windows 11 (black-box): rendering segments are cubic Beziers through the B-spline of the points when the
 * stroke is fitted to a curve; bounds are the points grown by the pen, scaled by pressure */
static void test_InkStrokeBuilder(void)
{
    static const Point four[] = {{10, 10}, {40, 10}, {40, 50}, {100, 60}};
    static const Point one[] = {{5, 7}};
    static const Point two[] = {{0, 0}, {30, 0}};
    static const struct segment_data four_fit[] =
    {
        {{10, 10}, {10, 10}, {10, 10}, 0.5},
        {{35, 16.66667}, {20, 10}, {30, 10}, 0.5},
        {{50, 45}, {40, 23.33333}, {40, 36.66667}, 0.5},
        {{100, 60}, {60, 53.33334}, {80, 56.66667}, 0.5},
    };
    static const struct segment_data one_fit[] =
    {
        {{5, 7}, {5, 7}, {5, 7}, 0.5},
        {{5, 7}, {5, 7}, {5, 7}, 0.5},
    };
    static const struct segment_data two_fit[] =
    {
        {{0, 0}, {0, 0}, {0, 0}, 0.5},
        {{30, 0}, {10, 0}, {20, 0}, 0.5},
    };
    static const struct segment_data four_lines[] =
    {
        {{10, 10}, {10, 10}, {10, 10}, 0.5},
        {{40, 10}, {6.666667, 6.666667}, {3.333333, 3.333333}, 0.5},
        {{40, 50}, {0, 0}, {0, 0}, 0.5},
        {{100, 60}, {0, 0}, {0, 0}, 0.5},
    };
    static const struct segment_data transformed[] =
    {
        {{120, 220}, {120, 220}, {120, 220}, 0.5},
        {{170, 233.33333}, {140, 220}, {160, 220}, 0.5},
        {{200, 290}, {180, 246.66667}, {180, 273.33333}, 0.5},
        {{300, 320}, {220, 306.66667}, {260, 313.33334}, 0.5},
    };
    IReference_DateTime *started;
    IReference_TimeSpan *duration;
    IInkDrawingAttributes *attributes, *attributes2;
    IVectorView_InkPoint *ink_points;
    IIterable_InkPoint *iterable;
    IInkStrokeBuilder2 *builder2;
    IInkStrokeBuilder *builder;
    IInspectable *inspectable;
    IInkStroke *stroke, *clone;
    IInkStroke2 *stroke2;
    IInkStroke3 *stroke3;
    IInkStroke4 *stroke4;
    struct point_list list;
    UINT32 id, size, pointer_id;
    Matrix3x2 matrix;
    IInkPoint *point;
    boolean fit;
    Point position;
    FLOAT pressure;
    Color color;
    HRESULT hr;
    Size pen;
    Rect rect;

    if (!(inspectable = activate( RuntimeClass_Windows_UI_Input_Inking_InkStrokeBuilder )))
    {
        win_skip( "InkStrokeBuilder not registered, skipping tests.\n" );
        return;
    }
    hr = IInspectable_QueryInterface( inspectable, &IID_IInkStrokeBuilder, (void **)&builder );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IInspectable_Release( inspectable );
    check_interface( builder, &IID_IAgileObject, FALSE );
    check_interface( builder, &IID_IInkStrokeBuilder2, TRUE );
    check_interface( builder, &IID_IInkStrokeBuilder3, TRUE );

    stroke = (IInkStroke *)0xdeadbeef;
    hr = IInkStrokeBuilder_CreateStroke( builder, point_list_init( &list, four, 0 ), &stroke );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );

    /* the defaults */
    stroke = create_stroke( builder, four, ARRAY_SIZE(four) );
    check_interface( stroke, &IID_IAgileObject, TRUE );
    hr = IInkStroke_get_BoundingRect( stroke, &rect );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_rect( &rect, 9, 9, 92, 52 );
    check_segments( stroke, four_fit, ARRAY_SIZE(four_fit) );

    hr = IInkStroke_get_DrawingAttributes( stroke, &attributes );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkStroke_get_DrawingAttributes( stroke, &attributes2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( attributes != attributes2, "got the same attributes.\n" );
    IInkDrawingAttributes_Release( attributes2 );
    IInkDrawingAttributes_get_Size( attributes, &pen );
    ok( pen.Width == 2 && pen.Height == 2, "got size %fx%f.\n", pen.Width, pen.Height );
    IInkDrawingAttributes_get_Color( attributes, &color );
    ok( color.A == 255 && !color.R && !color.G && !color.B, "got color %02x%02x%02x%02x.\n", color.A, color.R, color.G, color.B );
    IInkDrawingAttributes_get_FitToCurve( attributes, &fit );
    ok( fit, "got fit %d.\n", fit );
    IInkDrawingAttributes_Release( attributes );

    hr = IInkStroke_QueryInterface( stroke, &IID_IInkStroke2, (void **)&stroke2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkStroke2_get_PointTransform( stroke2, &matrix );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( matrix.M11 == 1 && matrix.M12 == 0 && matrix.M21 == 0 && matrix.M22 == 1 && matrix.M31 == 0 && matrix.M32 == 0,
        "got matrix %f %f %f %f %f %f.\n", matrix.M11, matrix.M12, matrix.M21, matrix.M22, matrix.M31, matrix.M32 );
    hr = IInkStroke2_GetInkPoints( stroke2, &ink_points );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IVectorView_InkPoint_get_Size( ink_points, &size );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( size == 4, "got size %u.\n", size );
    hr = IVectorView_InkPoint_GetAt( ink_points, 3, &point );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IInkPoint_get_Position( point, &position );
    IInkPoint_get_Pressure( point, &pressure );
    ok( position.X == 100 && position.Y == 60, "got position %f,%f.\n", position.X, position.Y );
    ok( pressure == 0.5, "got pressure %f.\n", pressure );
    IInkPoint_Release( point );

    hr = IInkStroke_QueryInterface( stroke, &IID_IInkStroke3, (void **)&stroke3 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    started = (IReference_DateTime *)0xdeadbeef;
    hr = IInkStroke3_get_StrokeStartedTime( stroke3, &started );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !started, "got started %p.\n", started );
    duration = (IReference_TimeSpan *)0xdeadbeef;
    hr = IInkStroke3_get_StrokeDuration( stroke3, &duration );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !duration, "got duration %p.\n", duration );
    IInkStroke3_Release( stroke3 );
    hr = IInkStroke_QueryInterface( stroke, &IID_IInkStroke4, (void **)&stroke4 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    pointer_id = 0xdeadbeef;
    hr = IInkStroke4_get_PointerId( stroke4, &pointer_id );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( pointer_id == 0, "got pointer id %u.\n", pointer_id );
    IInkStroke4_Release( stroke4 );

    /* ids are given in order; a clone gets its own */
    id = stroke_id( stroke );
    ok( id != 0, "got id 0.\n" );
    hr = IInkStroke_Clone( stroke, &clone );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( stroke_id( clone ) == id + 1, "got id %u, first %u.\n", stroke_id( clone ), id );
    check_segments( clone, four_fit, ARRAY_SIZE(four_fit) );
    IInkStroke_Release( clone );

    /* points from a stroke, transformed: segments are made from the points, then transformed; the pen is not */
    hr = IVectorView_InkPoint_QueryInterface( ink_points, &IID_IIterable_InkPoint, (void **)&iterable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkStrokeBuilder_QueryInterface( builder, &IID_IInkStrokeBuilder2, (void **)&builder2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    memset( &matrix, 0, sizeof(matrix) );
    matrix.M11 = matrix.M22 = 2;
    matrix.M31 = 100;
    matrix.M32 = 200;
    hr = IInkStrokeBuilder2_CreateStrokeFromInkPoints( builder2, iterable, matrix, &clone );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkStroke_get_BoundingRect( clone, &rect );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_rect( &rect, 119, 219, 182, 102 );
    check_segments( clone, transformed, ARRAY_SIZE(transformed) );
    IInkStroke_Release( clone );
    IInkStrokeBuilder2_Release( builder2 );
    IIterable_InkPoint_Release( iterable );
    IVectorView_InkPoint_Release( ink_points );
    IInkStroke2_Release( stroke2 );
    IInkStroke_Release( stroke );

    stroke = create_stroke( builder, one, ARRAY_SIZE(one) );
    hr = IInkStroke_get_BoundingRect( stroke, &rect );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_rect( &rect, 4.5, 6.5, 1, 1 );
    check_segments( stroke, one_fit, ARRAY_SIZE(one_fit) );
    IInkStroke_Release( stroke );

    stroke = create_stroke( builder, two, ARRAY_SIZE(two) );
    hr = IInkStroke_get_BoundingRect( stroke, &rect );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_rect( &rect, -1, -1, 32, 2 );
    check_segments( stroke, two_fit, ARRAY_SIZE(two_fit) );
    IInkStroke_Release( stroke );

    /* the builder's attributes: lines, a wider pen */
    inspectable = activate( RuntimeClass_Windows_UI_Input_Inking_InkDrawingAttributes );
    hr = IInspectable_QueryInterface( inspectable, &IID_IInkDrawingAttributes, (void **)&attributes );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IInspectable_Release( inspectable );
    hr = IInkDrawingAttributes_put_FitToCurve( attributes, FALSE );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    pen.Width = pen.Height = 6;
    hr = IInkDrawingAttributes_put_Size( attributes, pen );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkStrokeBuilder_SetDefaultDrawingAttributes( builder, attributes );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    /* the builder keeps a copy */
    pen.Width = pen.Height = 20;
    IInkDrawingAttributes_put_Size( attributes, pen );
    IInkDrawingAttributes_Release( attributes );

    stroke = create_stroke( builder, four, ARRAY_SIZE(four) );
    hr = IInkStroke_get_BoundingRect( stroke, &rect );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_rect( &rect, 7, 7, 96, 56 );
    check_segments( stroke, four_lines, ARRAY_SIZE(four_lines) );
    IInkStroke_Release( stroke );

    IInkStrokeBuilder_Release( builder );
}

static void test_InkPoint(void)
{
    static const WCHAR *name = RuntimeClass_Windows_UI_Input_Inking_InkPoint;
    IInkPointFactory2 *factory2;
    IInkPointFactory *factory;
    IInkPoint2 *point2;
    IInkPoint *point;
    FLOAT pressure, tilt_x, tilt_y;
    UINT64 timestamp;
    Point position = {1, 2};
    HSTRING str;
    HRESULT hr;

    hr = WindowsCreateString( name, wcslen( name ), &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = RoGetActivationFactory( str, &IID_IInkPointFactory, (void **)&factory );
    WindowsDeleteString( str );
    ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ), "got hr %#lx.\n", hr );
    if (hr != S_OK)
    {
        win_skip( "%s runtimeclass not registered, skipping tests.\n", wine_dbgstr_w( name ) );
        return;
    }
    check_interface( factory, &IID_IAgileObject, TRUE );

    hr = IInkPointFactory_CreateInkPoint( factory, position, 0.25, &point );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_interface( point, &IID_IAgileObject, TRUE );
    IInkPoint_get_Position( point, &position );
    IInkPoint_get_Pressure( point, &pressure );
    ok( position.X == 1 && position.Y == 2, "got position %f,%f.\n", position.X, position.Y );
    ok( pressure == 0.25, "got pressure %f.\n", pressure );
    hr = IInkPoint_QueryInterface( point, &IID_IInkPoint2, (void **)&point2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IInkPoint2_get_TiltX( point2, &tilt_x );
    IInkPoint2_get_TiltY( point2, &tilt_y );
    IInkPoint2_get_Timestamp( point2, &timestamp );
    ok( tilt_x == 0 && tilt_y == 0 && timestamp == 0, "got tilt %f,%f timestamp %I64u.\n", tilt_x, tilt_y, timestamp );
    IInkPoint2_Release( point2 );
    IInkPoint_Release( point );

    /* pressure is not clamped */
    hr = IInkPointFactory_CreateInkPoint( factory, position, 1.5, &point );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IInkPoint_get_Pressure( point, &pressure );
    ok( pressure == 1.5, "got pressure %f.\n", pressure );
    IInkPoint_Release( point );
    hr = IInkPointFactory_CreateInkPoint( factory, position, -0.5, &point );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IInkPoint_Release( point );

    hr = IInkPointFactory_QueryInterface( factory, &IID_IInkPointFactory2, (void **)&factory2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkPointFactory2_CreateInkPointWithTiltAndTimestamp( factory2, position, 0.75, 10, -20, 1234, &point );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkPoint_QueryInterface( point, &IID_IInkPoint2, (void **)&point2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IInkPoint2_get_TiltX( point2, &tilt_x );
    IInkPoint2_get_TiltY( point2, &tilt_y );
    IInkPoint2_get_Timestamp( point2, &timestamp );
    ok( tilt_x == 10 && tilt_y == -20 && timestamp == 1234, "got tilt %f,%f timestamp %I64u.\n", tilt_x, tilt_y, timestamp );
    IInkPoint2_Release( point2 );
    IInkPoint_Release( point );
    IInkPointFactory2_Release( factory2 );

    IInkPointFactory_Release( factory );
}

/* draws a stroke from (8,16) to (56,16), 4 wide, into a 64x32 bitmap; returns the pixels at the stroke and away */
static BOOL draw_test_stroke( IInkD2DRenderer *renderer, IInkStroke *stroke, DWORD *on, DWORD *off )
{
    D2D1_RENDER_TARGET_PROPERTIES desc = {0};
    IInkStrokeContainer *container;
    IVectorView_InkStroke *strokes;
    IWICImagingFactory *wic;
    ID2D1RenderTarget *target;
    IInspectable *inspectable;
    ID2D1Factory *factory;
    IWICBitmap *bitmap;
    D2D1_COLOR_F white = {1, 1, 1, 1};
    DWORD pixels[64 * 32];
    HRESULT hr;

    hr = CoCreateInstance( &CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory, (void **)&wic );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (FAILED(hr)) return FALSE;
    hr = IWICImagingFactory_CreateBitmap( wic, 64, 32, &GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnDemand, &bitmap );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = D2D1CreateFactory( D2D1_FACTORY_TYPE_SINGLE_THREADED, &IID_ID2D1Factory, NULL, (void **)&factory );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    desc.type = D2D1_RENDER_TARGET_TYPE_SOFTWARE;
    desc.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
    hr = ID2D1Factory_CreateWicBitmapRenderTarget( factory, bitmap, &desc, &target );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    inspectable = activate( RuntimeClass_Windows_UI_Input_Inking_InkStrokeContainer );
    IInspectable_QueryInterface( inspectable, &IID_IInkStrokeContainer, (void **)&container );
    IInspectable_Release( inspectable );
    hr = IInkStrokeContainer_AddStroke( container, stroke );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInkStrokeContainer_GetStrokes( container, &strokes );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    ID2D1RenderTarget_BeginDraw( target );
    ID2D1RenderTarget_Clear( target, &white );
    hr = IInkD2DRenderer_Draw( renderer, (IUnknown *)target, (IUnknown *)strokes, FALSE );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = ID2D1RenderTarget_EndDraw( target, NULL, NULL );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    hr = IWICBitmap_CopyPixels( bitmap, NULL, 64 * 4, sizeof(pixels), (BYTE *)pixels );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    *on = pixels[16 * 64 + 32];
    *off = pixels[4 * 64 + 32];

    IVectorView_InkStroke_Release( strokes );
    IInkStrokeContainer_Release( container );
    ID2D1RenderTarget_Release( target );
    ID2D1Factory_Release( factory );
    IWICBitmap_Release( bitmap );
    IWICImagingFactory_Release( wic );
    return TRUE;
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

    /* a stroke of InkStrokeBuilder is drawn in its colour and width */
    if ((inspectable = activate( RuntimeClass_Windows_UI_Input_Inking_InkStrokeBuilder )))
    {
        static const Point line[] = {{8, 16}, {32, 16}, {56, 16}};
        IInkDrawingAttributes *attributes;
        IInkStrokeBuilder *builder;
        IInkStroke *stroke;
        DWORD on, off;
        Color color = {255, 255, 0, 0};
        Size pen = {4, 4};

        IInspectable_QueryInterface( inspectable, &IID_IInkStrokeBuilder, (void **)&builder );
        IInspectable_Release( inspectable );
        inspectable = activate( RuntimeClass_Windows_UI_Input_Inking_InkDrawingAttributes );
        IInspectable_QueryInterface( inspectable, &IID_IInkDrawingAttributes, (void **)&attributes );
        IInspectable_Release( inspectable );
        IInkDrawingAttributes_put_Color( attributes, color );
        IInkDrawingAttributes_put_Size( attributes, pen );
        IInkStrokeBuilder_SetDefaultDrawingAttributes( builder, attributes );
        IInkDrawingAttributes_Release( attributes );
        stroke = create_stroke( builder, line, ARRAY_SIZE(line) );
        if (draw_test_stroke( renderer, stroke, &on, &off ))
        {
            ok( on == 0xffff0000, "got pixel %#lx on the stroke.\n", on );
            ok( off == 0xffffffff, "got pixel %#lx away from the stroke.\n", off );
        }
        IInkStroke_Release( stroke );
        IInkStrokeBuilder_Release( builder );
    }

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
    test_presenter_input();
    test_InkStrokeBuilder();
    test_InkPoint();
    test_InkD2DRenderer();

    RoUninitialize();
}

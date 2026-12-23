/* Tests for Windows.UI.Composition.CompositionEffectSourceParameter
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

#define COBJMACROS
#include <stdarg.h>
#include "initguid.h"
#include "windef.h"
#include "winbase.h"
#include "winstring.h"
#include "roapi.h"

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#include "windows.foundation.h"
#define WIDL_using_Windows_Graphics_Effects
#include "windows.graphics.effects.h"
#define WIDL_using_Windows_UI_Composition
#include "windows.ui.composition.h"

#include "wine/test.h"

static void check_name( IInspectable *object, const WCHAR *expect )
{
    HSTRING str = NULL;
    HRESULT hr = IInspectable_GetRuntimeClassName( object, &str );

    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !wcscmp( WindowsGetStringRawBuffer( str, NULL ), expect ), "got %s.\n", debugstr_w( WindowsGetStringRawBuffer( str, NULL ) ) );
    WindowsDeleteString( str );
}

static void test_effect_source_parameter(void)
{
    static const WCHAR *class_name = L"Windows.UI.Composition.CompositionEffectSourceParameter";
    ICompositionEffectSourceParameterFactory *factory;
    ICompositionEffectSourceParameter *parameter, *other;
    IGraphicsEffectSource *source;
    IInspectable *inspectable;
    IActivationFactory *activation;
    IAgileObject *agile;
    IUnknown *unk, *unk2;
    TrustLevel level;
    HSTRING str, name;
    HRESULT hr;
    ULONG ref;

    WindowsCreateString( class_name, wcslen( class_name ), &str );
    hr = RoGetActivationFactory( str, &IID_IActivationFactory, (void **)&activation );
    WindowsDeleteString( str );
    if (hr == REGDB_E_CLASSNOTREG)
    {
        win_skip( "%s is not registered.\n", debugstr_w( class_name ) );
        return;
    }
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    inspectable = (IInspectable *)0xdeadbeef;
    hr = IActivationFactory_ActivateInstance( activation, &inspectable );
    ok( hr == E_NOTIMPL, "got hr %#lx.\n", hr );
    ok( !inspectable, "got %p.\n", inspectable );

    hr = IActivationFactory_QueryInterface( activation, &IID_ICompositionEffectSourceParameterFactory, (void **)&factory );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IActivationFactory_QueryInterface( activation, &IID_IAgileObject, (void **)&agile );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (hr == S_OK) IAgileObject_Release( agile );

    WindowsCreateString( L"source", 6, &str );
    hr = ICompositionEffectSourceParameterFactory_Create( factory, str, &parameter );
    WindowsDeleteString( str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = ICompositionEffectSourceParameter_get_Name( parameter, &name );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !wcscmp( WindowsGetStringRawBuffer( name, NULL ), L"source" ), "got %s.\n", debugstr_w( WindowsGetStringRawBuffer( name, NULL ) ) );
    WindowsDeleteString( name );
    check_name( (IInspectable *)parameter, class_name );
    hr = ICompositionEffectSourceParameter_GetTrustLevel( parameter, &level );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( level == BaseTrust, "got %d.\n", level );
    hr = ICompositionEffectSourceParameter_QueryInterface( parameter, &IID_IAgileObject, (void **)&agile );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (hr == S_OK) IAgileObject_Release( agile );

    hr = ICompositionEffectSourceParameter_QueryInterface( parameter, &IID_IGraphicsEffectSource, (void **)&source );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_name( (IInspectable *)source, class_name );
    IGraphicsEffectSource_QueryInterface( source, &IID_IUnknown, (void **)&unk );
    ICompositionEffectSourceParameter_QueryInterface( parameter, &IID_IUnknown, (void **)&unk2 );
    ok( unk == unk2, "got %p and %p.\n", unk, unk2 );
    IUnknown_Release( unk2 );
    IUnknown_Release( unk );
    IGraphicsEffectSource_Release( source );

    /* an empty name; every call makes an object */
    hr = ICompositionEffectSourceParameterFactory_Create( factory, NULL, &other );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (hr == S_OK)
    {
        ok( other != parameter, "got the same object.\n" );
        name = (HSTRING)0xdeadbeef;
        hr = ICompositionEffectSourceParameter_get_Name( other, &name );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ok( !name, "got %p.\n", name );
        ref = ICompositionEffectSourceParameter_Release( other );
        ok( !ref, "got ref %lu.\n", ref );
    }

    ref = ICompositionEffectSourceParameter_Release( parameter );
    ok( !ref, "got ref %lu.\n", ref );
    ICompositionEffectSourceParameterFactory_Release( factory );
    IActivationFactory_Release( activation );
}

START_TEST(compositioneffect)
{
    HRESULT hr = RoInitialize( RO_INIT_MULTITHREADED );

    ok( hr == S_OK, "RoInitialize failed, hr %#lx.\n", hr );
    test_effect_source_parameter();
    RoUninitialize();
}

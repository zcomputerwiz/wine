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
#include <stdarg.h>

#include "windef.h"
#include "winbase.h"
#include "winstring.h"

#include "roapi.h"

#define WIDL_using_Windows_Foundation
#include "windows.foundation.h"
#define WIDL_using_Windows_System
#include "windows.system.h"
#include "dispatcherqueue.h"
#define WIDL_using_Windows_UI_Composition
#include "windows.ui.composition.h"

#include "weakreference.h"
#include "wine/test.h"

static HRESULT WINAPI handler_QueryInterface( ITypedEventHandler_CompositionCapabilities_IInspectable *iface, REFIID iid, void **out )
{
    *out = iface;
    return S_OK;
}

static ULONG WINAPI handler_AddRef( ITypedEventHandler_CompositionCapabilities_IInspectable *iface )
{
    return 2;
}

static ULONG WINAPI handler_Release( ITypedEventHandler_CompositionCapabilities_IInspectable *iface )
{
    return 1;
}

static HRESULT WINAPI handler_Invoke( ITypedEventHandler_CompositionCapabilities_IInspectable *iface,
                                      ICompositionCapabilities *sender, IInspectable *args )
{
    ok( 0, "unexpected Changed event.\n" );
    return S_OK;
}

static const ITypedEventHandler_CompositionCapabilities_IInspectableVtbl handler_vtbl =
{
    handler_QueryInterface,
    handler_AddRef,
    handler_Release,
    handler_Invoke,
};

static ITypedEventHandler_CompositionCapabilities_IInspectable handler = { &handler_vtbl };

static void check_weak_reference( IActivationFactory *factory, void *instance, REFIID iid, BOOL final_release )
{
    IUnknown *object = instance, *identity, *actual, *requested;
    IWeakReference *weak, *other;
    IWeakReferenceSource *source;
    IInspectable *resolved;
    HRESULT hr;

    if (factory)
    {
        source = (void *)0xdeadbeef;
        hr = IActivationFactory_QueryInterface( factory, &IID_IWeakReferenceSource, (void **)&source );
        ok( hr == E_NOINTERFACE && !source, "Factory QueryInterface returned %#lx, %p.\n", hr, source );
        if (SUCCEEDED(hr) && source) IWeakReferenceSource_Release( source );
    }

    hr = IUnknown_QueryInterface( object, &IID_IWeakReferenceSource, (void **)&source );
    ok( hr == S_OK, "QueryInterface returned %#lx.\n", hr );
    if (FAILED(hr))
    {
        IUnknown_Release( object );
        return;
    }
    hr = IUnknown_QueryInterface( object, &IID_IUnknown, (void **)&identity );
    ok( hr == S_OK, "Object QueryInterface returned %#lx.\n", hr );
    hr = IWeakReferenceSource_QueryInterface( source, &IID_IUnknown, (void **)&actual );
    ok( hr == S_OK && actual == identity, "Source identity returned %#lx, %p, expected %p.\n", hr, actual, identity );
    if (SUCCEEDED(hr)) IUnknown_Release( actual );

    hr = IWeakReferenceSource_GetWeakReference( source, &weak );
    ok( hr == S_OK && !!weak, "GetWeakReference returned %#lx, %p.\n", hr, weak );
    if (FAILED(hr) || !weak)
    {
        IWeakReferenceSource_Release( source );
        IUnknown_Release( identity );
        IUnknown_Release( object );
        return;
    }
    hr = IWeakReferenceSource_GetWeakReference( source, &other );
    ok( hr == S_OK && other == weak, "GetWeakReference returned %#lx, %p, expected %p.\n", hr, other, weak );
    if (SUCCEEDED(hr)) IWeakReference_Release( other );
    IWeakReferenceSource_Release( source );

    hr = IUnknown_QueryInterface( object, iid, (void **)&requested );
    ok( hr == S_OK, "Requested interface QueryInterface returned %#lx.\n", hr );
    hr = IWeakReference_Resolve( weak, iid, &resolved );
    ok( hr == S_OK && resolved == (void *)requested, "Resolve returned %#lx, %p, expected %p.\n", hr, resolved, requested );
    if (requested) IUnknown_Release( requested );
    IUnknown_Release( identity );
    IUnknown_Release( object );
    if (SUCCEEDED(hr) && resolved)
    {
        hr = IWeakReference_Resolve( weak, &IID_IUnknown, (IInspectable **)&actual );
        ok( hr == S_OK && actual == identity, "Resolve identity returned %#lx, %p, expected %p.\n", hr, actual, identity );
        if (SUCCEEDED(hr) && actual) IUnknown_Release( actual );
        IInspectable_Release( resolved );
    }
    if (final_release)
    {
        resolved = (IInspectable *)0xdeadbeef;
        hr = IWeakReference_Resolve( weak, iid, &resolved );
        ok( hr == S_OK && !resolved, "Resolve after destruction returned %#lx, %p.\n", hr, resolved );
        if (SUCCEEDED(hr) && resolved && resolved != (void *)0xdeadbeef) IInspectable_Release( resolved );
    }
    IWeakReference_Release( weak );
}

static void test_CompositionCapabilities(void)
{
    static const WCHAR *name = L"Windows.UI.Composition.CompositionCapabilities";
    struct DispatcherQueueOptions options = { sizeof(options), DQTYPE_THREAD_CURRENT, DQTAT_COM_NONE };
    HRESULT (WINAPI *pCreateDispatcherQueueController)( DispatcherQueueOptions, PDISPATCHERQUEUECONTROLLER * );
    ICompositionCapabilities *caps, *caps2;
    ICompositionCapabilitiesStatics *statics;
    IDispatcherQueueController *controller = NULL;
    IActivationFactory *factory;
    EventRegistrationToken token;
    IInspectable *instance;
    boolean value;
    HSTRING str;
    HRESULT hr;

    hr = WindowsCreateString( name, wcslen( name ), &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = RoGetActivationFactory( str, &IID_IActivationFactory, (void **)&factory );
    WindowsDeleteString( str );
    ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ), "got hr %#lx.\n", hr );
    if (hr != S_OK)
    {
        win_skip( "%s runtimeclass not registered, skipping tests.\n", wine_dbgstr_w( name ) );
        return;
    }

    hr = IActivationFactory_QueryInterface( factory, &IID_ICompositionCapabilitiesStatics, (void **)&statics );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    instance = (IInspectable *)0xdeadbeef;
    hr = IActivationFactory_ActivateInstance( factory, &instance );
    ok( hr == E_NOTIMPL, "got hr %#lx.\n", hr );
    /* a thread without a DispatcherQueue is refused */
    caps = (ICompositionCapabilities *)0xdeadbeef;
    hr = ICompositionCapabilitiesStatics_GetForCurrentView( statics, &caps );
    ok( hr == E_ACCESSDENIED, "got hr %#lx.\n", hr );
    ok( !caps, "got caps %p.\n", caps );

    pCreateDispatcherQueueController = (void *)GetProcAddress( LoadLibraryW( L"coremessaging.dll" ),
                                                               "CreateDispatcherQueueController" );
    if (!pCreateDispatcherQueueController)
    {
        win_skip( "CreateDispatcherQueueController is not available.\n" );
        ICompositionCapabilitiesStatics_Release( statics );
        IActivationFactory_Release( factory );
        return;
    }
    hr = pCreateDispatcherQueueController( options, (PDISPATCHERQUEUECONTROLLER *)&controller );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (FAILED(hr))
    {
        ICompositionCapabilitiesStatics_Release( statics );
        IActivationFactory_Release( factory );
        return;
    }

    /* with one, a new object on every call */
    caps = NULL;
    hr = ICompositionCapabilitiesStatics_GetForCurrentView( statics, &caps );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (caps)
    {
        value = 0xcc;
        /* Windows on a GPU has effects; Wine's system compositor has none */
        hr = ICompositionCapabilities_AreEffectsSupported( caps, &value );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ok( value == FALSE || broken( value == TRUE ), "got %u.\n", value );
        value = 0xcc;
        hr = ICompositionCapabilities_AreEffectsFast( caps, &value );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ok( value == FALSE || broken( value == TRUE ), "got %u.\n", value );

        token.value = 0;
        hr = ICompositionCapabilities_add_Changed( caps, &handler, &token );
        ok( hr == S_OK || broken( hr == 0x80004021 ) /* Windows wants a real agile handler */, "got hr %#lx.\n", hr );
        hr = ICompositionCapabilities_remove_Changed( caps, token );
        ok( hr == S_OK, "got hr %#lx.\n", hr );

        caps2 = NULL;
        hr = ICompositionCapabilitiesStatics_GetForCurrentView( statics, &caps2 );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ok( caps2 != caps, "got the same object.\n" );
        if (caps2) ICompositionCapabilities_Release( caps2 );
        check_weak_reference( factory, caps, &IID_ICompositionCapabilities, TRUE );
    }

    if (controller) IDispatcherQueueController_Release( controller );
    ICompositionCapabilitiesStatics_Release( statics );
    IActivationFactory_Release( factory );
}

START_TEST(compositioncapabilities)
{
    HRESULT hr;

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( hr == S_OK, "RoInitialize failed, hr %#lx\n", hr );

    test_CompositionCapabilities();

    RoUninitialize();
}

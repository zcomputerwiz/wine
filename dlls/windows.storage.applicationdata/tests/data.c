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
#include "initguid.h"
#include <stdarg.h>

#include "windef.h"
#include "winbase.h"
#include "winstring.h"

#include "roapi.h"
#include "shlobj.h"
#include "appmodel.h"

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#include "windows.foundation.h"
#define WIDL_using_Windows_Storage
#include "windows.storage.h"

#include "weakreference.h"
#include "wine/test.h"

#define check_interface( obj, iid ) check_interface_( __LINE__, obj, iid )
static void check_interface_( unsigned int line, void *obj, const IID *iid )
{
    IUnknown *iface = obj;
    IUnknown *unk;
    HRESULT hr;

    hr = IUnknown_QueryInterface( iface, iid, (void **)&unk );
    ok_(__FILE__, line)( hr == S_OK, "got hr %#lx.\n", hr );
    IUnknown_Release( unk );
}

static void test_ApplicationDataStatics(void)
{
    static const WCHAR *application_data_statics_name = L"Windows.Storage.ApplicationData";
    IApplicationDataStatics *application_data_statics;
    IApplicationData *application_data = NULL;
    IActivationFactory *factory;
    HSTRING str;
    HRESULT hr;
    LONG ref;

    hr = WindowsCreateString( application_data_statics_name, wcslen( application_data_statics_name ), &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    hr = RoGetActivationFactory( str, &IID_IActivationFactory, (void **)&factory );
    WindowsDeleteString( str );
    ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ), "got hr %#lx.\n", hr );
    if (hr == REGDB_E_CLASSNOTREG)
    {
        win_skip( "%s runtimeclass not registered, skipping tests.\n", wine_dbgstr_w( application_data_statics_name ) );
        return;
    }

    check_interface( factory, &IID_IUnknown );
    check_interface( factory, &IID_IInspectable );
    check_interface( factory, &IID_IAgileObject );

    hr = IActivationFactory_QueryInterface( factory, &IID_IApplicationDataStatics, (void **)&application_data_statics );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    hr = IApplicationDataStatics_get_Current( application_data_statics, NULL );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    hr = IApplicationDataStatics_get_Current( application_data_statics, &application_data );
    ok( hr == 0x80073d54, "got hr %#lx.\n", hr );
    ok( !application_data, "got application_data %p.\n", application_data );
    if (application_data) IApplicationData_Release( application_data );

    ref = IApplicationDataStatics_Release( application_data_statics );
    ok( ref == 2, "got ref %ld.\n", ref );
    ref = IActivationFactory_Release( factory );
    ok( ref == 1, "got ref %ld.\n", ref );
}

/* a composite value (and a settings container, the same on Windows) gives null for a key never set, not E_BOUNDS */
static ULONG check_weak_reference( IActivationFactory *factory, void *instance, REFIID iid, BOOL final_release )
{
    IUnknown *object = instance, *identity, *actual, *requested = NULL;
    IWeakReference *weak = NULL, *other;
    IWeakReferenceSource *source;
    IInspectable *resolved;
    HRESULT hr;
    ULONG ref;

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
        return IUnknown_Release( object );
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
        return IUnknown_Release( object );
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
    ref = IUnknown_Release( object );
    if (SUCCEEDED(hr) && resolved)
    {
        hr = IWeakReference_Resolve( weak, &IID_IUnknown, (IInspectable **)&actual );
        ok( hr == S_OK && actual == identity, "Resolve identity returned %#lx, %p, expected %p.\n", hr, actual, identity );
        if (SUCCEEDED(hr) && actual) IUnknown_Release( actual );
        ref = IInspectable_Release( resolved );
    }
    if (final_release)
    {
        resolved = (IInspectable *)0xdeadbeef;
        hr = IWeakReference_Resolve( weak, iid, &resolved );
        ok( hr == S_OK && !resolved, "Resolve after destruction returned %#lx, %p.\n", hr, resolved );
        if (SUCCEEDED(hr) && resolved && resolved != (void *)0xdeadbeef) IInspectable_Release( resolved );
    }
    IWeakReference_Release( weak );
    return ref;
}

static void test_ApplicationDataCompositeValue(void)
{
    static const WCHAR *class_name = L"Windows.Storage.ApplicationDataCompositeValue";
    IActivationFactory *factory;
    IMap_HSTRING_IInspectable *map;
    IInspectable *inspectable, *value;
    boolean found;
    HSTRING str;
    HRESULT hr;

    hr = WindowsCreateString( class_name, wcslen( class_name ), &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = RoGetActivationFactory( str, &IID_IActivationFactory, (void **)&factory );
    WindowsDeleteString( str );
    ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ), "got hr %#lx.\n", hr );
    if (hr != S_OK) return;
    hr = IActivationFactory_ActivateInstance( factory, &inspectable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (FAILED(hr))
    {
        IActivationFactory_Release( factory );
        return;
    }
    hr = IInspectable_QueryInterface( inspectable, &IID_IMap_HSTRING_IInspectable, (void **)&map );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IInspectable_Release( inspectable );
    if (FAILED(hr))
    {
        IActivationFactory_Release( factory );
        return;
    }

    WindowsCreateString( L"never set", 9, &str );
    found = TRUE;
    hr = IMap_HSTRING_IInspectable_HasKey( map, str, &found );
    ok( hr == S_OK && !found, "got hr %#lx, found %d.\n", hr, found );
    value = (void *)0xdeadbeef;
    hr = IMap_HSTRING_IInspectable_Lookup( map, str, &value );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !value, "got value %p.\n", value );
    WindowsDeleteString( str );
    check_weak_reference( factory, map, &IID_IMap_HSTRING_IInspectable, TRUE );
    IActivationFactory_Release( factory );
}

struct map_changed_handler
{
    IMapChangedEventHandler_HSTRING_IInspectable IMapChangedEventHandler_HSTRING_IInspectable_iface;
    LONG ref;
    void *sender;
    unsigned int invoked, args_not_null, other_sender, other_thread;
    DWORD thread;
};

static inline struct map_changed_handler *impl_from_IMapChangedEventHandler( IMapChangedEventHandler_HSTRING_IInspectable *iface )
{
    return CONTAINING_RECORD( iface, struct map_changed_handler, IMapChangedEventHandler_HSTRING_IInspectable_iface );
}

static HRESULT WINAPI map_changed_handler_QueryInterface( IMapChangedEventHandler_HSTRING_IInspectable *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IMapChangedEventHandler_HSTRING_IInspectable ))
    {
        IMapChangedEventHandler_HSTRING_IInspectable_AddRef( (*out = iface) );
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI map_changed_handler_AddRef( IMapChangedEventHandler_HSTRING_IInspectable *iface )
{
    return InterlockedIncrement( &impl_from_IMapChangedEventHandler( iface )->ref );
}

static ULONG WINAPI map_changed_handler_Release( IMapChangedEventHandler_HSTRING_IInspectable *iface )
{
    return InterlockedDecrement( &impl_from_IMapChangedEventHandler( iface )->ref );
}

static HRESULT WINAPI map_changed_handler_Invoke( IMapChangedEventHandler_HSTRING_IInspectable *iface,
        IObservableMap_HSTRING_IInspectable *sender, IMapChangedEventArgs_HSTRING *args )
{
    struct map_changed_handler *impl = impl_from_IMapChangedEventHandler( iface );

    impl->invoked++;
    if (args) impl->args_not_null++;
    if ((void *)sender != impl->sender) impl->other_sender++;
    if (GetCurrentThreadId() != impl->thread) impl->other_thread++;
    return S_OK;
}

static const IMapChangedEventHandler_HSTRING_IInspectableVtbl map_changed_handler_vtbl =
{
    map_changed_handler_QueryInterface,
    map_changed_handler_AddRef,
    map_changed_handler_Release,
    map_changed_handler_Invoke,
};

static IInspectable *create_int32( INT32 value )
{
    static const WCHAR *name = L"Windows.Foundation.PropertyValue";
    IPropertyValueStatics *statics;
    IInspectable *result = NULL;
    HSTRING str;
    HRESULT hr;

    WindowsCreateString( name, wcslen( name ), &str );
    hr = RoGetActivationFactory( str, &IID_IPropertyValueStatics, (void **)&statics );
    WindowsDeleteString( str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (hr != S_OK) return NULL;
    hr = IPropertyValueStatics_CreateInt32( statics, value, &result );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IPropertyValueStatics_Release( statics );
    return result;
}

/* MapChanged of a composite value: raised at once on the caller's thread with null arguments, once per change, and
 * Clear once per entry and once more (Windows 11, x64 and x86, tests/uwp/u1_1 mode appdata) */
static void test_composite_MapChanged(void)
{
    static const WCHAR *class_name = L"Windows.Storage.ApplicationDataCompositeValue";
    struct map_changed_handler handler = {{&map_changed_handler_vtbl}, 1};
    IObservableMap_HSTRING_IInspectable *observable;
    IMap_HSTRING_IInspectable *map;
    EventRegistrationToken token;
    IInspectable *inspectable, *one, *two;
    boolean replaced, found;
    UINT32 size;
    HSTRING str, x, y;
    HRESULT hr;

    hr = WindowsCreateString( class_name, wcslen( class_name ), &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = RoActivateInstance( str, &inspectable );
    WindowsDeleteString( str );
    ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ), "got hr %#lx.\n", hr );
    if (hr != S_OK) return;
    hr = IInspectable_QueryInterface( inspectable, &IID_IMap_HSTRING_IInspectable, (void **)&map );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInspectable_QueryInterface( inspectable, &IID_IObservableMap_HSTRING_IInspectable, (void **)&observable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IInspectable_Release( inspectable );
    if (!(one = create_int32( 1 )) || !(two = create_int32( 2 ))) return;

    hr = IObservableMap_HSTRING_IInspectable_add_MapChanged( observable, NULL, &token );
    ok( hr == E_POINTER, "got hr %#lx.\n", hr );
    handler.sender = observable;
    handler.thread = GetCurrentThreadId();
    hr = IObservableMap_HSTRING_IInspectable_add_MapChanged( observable, &handler.IMapChangedEventHandler_HSTRING_IInspectable_iface, &token );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( handler.ref > 1, "the handler was not referenced.\n" );

    WindowsCreateString( L"x", 1, &x );
    WindowsCreateString( L"y", 1, &y );
    hr = IMap_HSTRING_IInspectable_Insert( map, x, one, &replaced );
    ok( hr == S_OK && !replaced, "got hr %#lx, replaced %d.\n", hr, replaced );
    ok( handler.invoked == 1, "insert: invoked %u times.\n", handler.invoked );
    hr = IMap_HSTRING_IInspectable_Insert( map, x, two, &replaced );
    ok( hr == S_OK && replaced, "got hr %#lx, replaced %d.\n", hr, replaced );
    ok( handler.invoked == 2, "replace: invoked %u times.\n", handler.invoked );
    hr = IMap_HSTRING_IInspectable_Remove( map, x );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( handler.invoked == 3, "remove: invoked %u times.\n", handler.invoked );
    hr = IMap_HSTRING_IInspectable_Remove( map, x );
    ok( hr == E_BOUNDS, "got hr %#lx.\n", hr );
    ok( handler.invoked == 3, "remove of a missing key: invoked %u times.\n", handler.invoked );

    IMap_HSTRING_IInspectable_Insert( map, x, one, &replaced );
    IMap_HSTRING_IInspectable_Insert( map, y, two, &replaced );
    handler.invoked = 0;
    hr = IMap_HSTRING_IInspectable_Clear( map );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( handler.invoked == 3, "clear of 2: invoked %u times.\n", handler.invoked );
    handler.invoked = 0;
    IMap_HSTRING_IInspectable_Clear( map );
    ok( handler.invoked == 1, "clear of 0: invoked %u times.\n", handler.invoked );
    ok( !handler.args_not_null, "%u events had arguments.\n", handler.args_not_null );
    ok( !handler.other_sender, "%u events had another sender.\n", handler.other_sender );
    ok( !handler.other_thread, "%u events came on another thread.\n", handler.other_thread );

    hr = IObservableMap_HSTRING_IInspectable_remove_MapChanged( observable, token );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( handler.ref == 1, "got ref %ld.\n", handler.ref );
    handler.invoked = 0;
    IMap_HSTRING_IInspectable_Insert( map, x, one, &replaced );
    ok( !handler.invoked, "after removal: invoked %u times.\n", handler.invoked );

    /* null takes an entry away; without one it is no error either */
    hr = IMap_HSTRING_IInspectable_Insert( map, x, NULL, &replaced );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMap_HSTRING_IInspectable_HasKey( map, x, &found );
    ok( hr == S_OK && !found, "got hr %#lx, found %d.\n", hr, found );
    replaced = TRUE;
    hr = IMap_HSTRING_IInspectable_Insert( map, y, NULL, &replaced );
    ok( hr == S_OK && !replaced, "got hr %#lx, replaced %d.\n", hr, replaced );
    hr = IMap_HSTRING_IInspectable_get_Size( map, &size );
    ok( hr == S_OK && !size, "got hr %#lx, size %u.\n", hr, size );

    WindowsDeleteString( x );
    WindowsDeleteString( y );
    IInspectable_Release( one );
    IInspectable_Release( two );
    IObservableMap_HSTRING_IInspectable_Release( observable );
    IMap_HSTRING_IInspectable_Release( map );
}

static void check_known_folder( const char *name, HSTRING value, REFKNOWNFOLDERID id )
{
    WCHAR *path = NULL;
    HRESULT hr;

    hr = SHGetKnownFolderPath( id, KF_FLAG_DONT_VERIFY, NULL, &path );
    ok( hr == S_OK, "%s: got hr %#lx.\n", name, hr );
    if (hr == S_OK)
        ok( !wcsicmp( WindowsGetStringRawBuffer( value, NULL ), path ), "%s: got %s, expected %s.\n", name,
            debugstr_w( WindowsGetStringRawBuffer( value, NULL ) ), debugstr_w( path ) );
    CoTaskMemFree( path );
}

/* an object of the program in a composite value, which waits for another thread using the value when its last reference goes */
struct waiting_value
{
    IInspectable IInspectable_iface;
    LONG ref;
    IMap_HSTRING_IInspectable *map;
    DWORD wait_result;
};

static HRESULT WINAPI waiting_value_QueryInterface( IInspectable *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IAgileObject ))
    {
        IInspectable_AddRef( iface );
        *out = iface;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI waiting_value_AddRef( IInspectable *iface )
{
    return InterlockedIncrement( &CONTAINING_RECORD( iface, struct waiting_value, IInspectable_iface )->ref );
}

static DWORD WINAPI map_size_thread( void *arg )
{
    UINT32 size;

    IMap_HSTRING_IInspectable_get_Size( (IMap_HSTRING_IInspectable *)arg, &size );
    return 0;
}

static ULONG WINAPI waiting_value_Release( IInspectable *iface )
{
    struct waiting_value *impl = CONTAINING_RECORD( iface, struct waiting_value, IInspectable_iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        HANDLE thread = CreateThread( NULL, 0, map_size_thread, impl->map, 0, NULL );

        impl->wait_result = WaitForSingleObject( thread, 2000 );
        CloseHandle( thread );
    }
    return ref;
}

static HRESULT WINAPI waiting_value_GetIids( IInspectable *iface, ULONG *count, IID **iids )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI waiting_value_GetRuntimeClassName( IInspectable *iface, HSTRING *name )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI waiting_value_GetTrustLevel( IInspectable *iface, TrustLevel *level )
{
    return E_NOTIMPL;
}

static const IInspectableVtbl waiting_value_vtbl =
{
    waiting_value_QueryInterface, waiting_value_AddRef, waiting_value_Release,
    waiting_value_GetIids, waiting_value_GetRuntimeClassName, waiting_value_GetTrustLevel,
};

static void test_composite_released_values(void)
{
    static const WCHAR *class_name = L"Windows.Storage.ApplicationDataCompositeValue";
    static const char *names[] = { "Remove", "Clear", "Insert" };
    IMap_HSTRING_IInspectable *map;
    IInspectable *object;
    HSTRING str, key;
    boolean replaced;
    unsigned int i;
    HRESULT hr;

    WindowsCreateString( class_name, wcslen( class_name ), &str );
    hr = RoActivateInstance( str, &object );
    WindowsDeleteString( str );
    if (FAILED(hr))
    {
        win_skip( "%s is not available, hr %#lx.\n", wine_dbgstr_w( class_name ), hr );
        return;
    }
    hr = IInspectable_QueryInterface( object, &IID_IMap_HSTRING_IInspectable, (void **)&map );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WindowsCreateString( L"key", 3, &key );
    for (i = 0; i < ARRAY_SIZE(names); i++)
    {
        /* static: with the fault the other thread can be there after the wait */
        static struct waiting_value values[ARRAY_SIZE(names)];
        struct waiting_value *value = &values[i];

        value->IInspectable_iface.lpVtbl = &waiting_value_vtbl;
        value->ref = 1;
        value->map = map;
        value->wait_result = 0xdeadbeef;
        hr = IMap_HSTRING_IInspectable_Insert( map, key, &value->IInspectable_iface, &replaced );
        if (FAILED(hr))
        {
            /* only what can be stored in the settings, perhaps */
            win_skip( "an object of ours is not taken, hr %#lx.\n", hr );
            break;
        }
        IInspectable_Release( &value->IInspectable_iface );
        ok( value->ref == 1, "%s: got ref %ld.\n", names[i], value->ref );
        if (i == 0) hr = IMap_HSTRING_IInspectable_Remove( map, key );
        else if (i == 1) hr = IMap_HSTRING_IInspectable_Clear( map );
        else hr = IMap_HSTRING_IInspectable_Insert( map, key, object, &replaced );
        ok( hr == S_OK, "%s: got hr %#lx.\n", names[i], hr );
        ok( !value->ref, "%s: got ref %ld.\n", names[i], value->ref );
        ok( value->wait_result == WAIT_OBJECT_0, "%s: the other thread could not use the value, wait %lu.\n", names[i], value->wait_result );
    }
    IMap_HSTRING_IInspectable_Clear( map );
    WindowsDeleteString( key );
    IMap_HSTRING_IInspectable_Release( map );
    IInspectable_Release( object );
}

static void test_AppDataPaths(void)
{
    static const WCHAR *name = L"Windows.Storage.AppDataPaths";
    static const GUID own_iid = {0x7301d60a, 0x79a2, 0x48c9, {0x9e, 0xc0, 0x3f, 0xda, 0x09, 0x2f, 0x79, 0xe1}};
    IAppDataPathsStatics *statics;
    IAppDataPaths *paths = NULL;
    IActivationFactory *factory;
    HSTRING str, value;
    UINT32 length;
    BOOL packaged;
    HRESULT hr;
    LONG ref;

    WindowsCreateString( name, wcslen( name ), &str );
    hr = RoGetActivationFactory( str, &IID_IActivationFactory, (void **)&factory );
    ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ), "got hr %#lx.\n", hr );
    if (hr == S_OK)
    {
        hr = IActivationFactory_QueryInterface( factory, &IID_IAppDataPathsStatics, (void **)&statics );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        IActivationFactory_Release( factory );
    }
    if (hr != S_OK)
    {
        win_skip( "%s is not available.\n", debugstr_w( name ) );
        WindowsDeleteString( str );
        return;
    }
    WindowsDeleteString( str );

    hr = IAppDataPathsStatics_GetDefault( statics, &paths );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_interface( paths, &IID_IUnknown );
    check_interface( paths, &IID_IInspectable );
    check_interface( paths, &IID_IAgileObject );
    /* by the id itself, as an application asks: ours was another one */
    check_interface( paths, &own_iid );

    /* the paths need a package identity */
    length = 0;
    packaged = GetCurrentPackageFullName( &length, NULL ) != APPMODEL_ERROR_NO_PACKAGE;

#define CHECK_PATH( prop, id ) \
    hr = IAppDataPaths_get_##prop( paths, &value ); \
    ok( hr == (packaged ? S_OK : HRESULT_FROM_WIN32( APPMODEL_ERROR_NO_PACKAGE )), #prop ": got hr %#lx.\n", hr ); \
    if (hr == S_OK) { check_known_folder( #prop, value, &id ); WindowsDeleteString( value ); }
    CHECK_PATH( Cookies, FOLDERID_Cookies )
    CHECK_PATH( Desktop, FOLDERID_Desktop )
    CHECK_PATH( Documents, FOLDERID_Documents )
    CHECK_PATH( Favorites, FOLDERID_Favorites )
    CHECK_PATH( History, FOLDERID_History )
    CHECK_PATH( InternetCache, FOLDERID_InternetCache )
    CHECK_PATH( LocalAppData, FOLDERID_LocalAppData )
    CHECK_PATH( ProgramData, FOLDERID_ProgramData )
    CHECK_PATH( RoamingAppData, FOLDERID_RoamingAppData )
#undef CHECK_PATH

    hr = IAppDataPaths_get_Cookies( paths, NULL );
    ok( hr == (packaged ? E_POINTER : HRESULT_FROM_WIN32( APPMODEL_ERROR_NO_PACKAGE )), "got hr %#lx.\n", hr );

    ref = IAppDataPaths_Release( paths );
    ok( !ref, "got ref %ld.\n", ref );
    IAppDataPathsStatics_Release( statics );
}

static void test_UserDataPaths(void)
{
    static const WCHAR *name = L"Windows.Storage.UserDataPaths";
    static const GUID own_iid = {0xf9c53912, 0xabc4, 0x46ff, {0x8a, 0x2b, 0xdc, 0x9d, 0x7f, 0xa6, 0xe5, 0x2f}};
    IUserDataPathsStatics *statics;
    IUserDataPaths *paths = NULL;
    IActivationFactory *factory;
    HSTRING str, value;
    HRESULT hr;
    LONG ref;

    WindowsCreateString( name, wcslen( name ), &str );
    hr = RoGetActivationFactory( str, &IID_IActivationFactory, (void **)&factory );
    ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ), "got hr %#lx.\n", hr );
    if (hr == S_OK)
    {
        hr = IActivationFactory_QueryInterface( factory, &IID_IUserDataPathsStatics, (void **)&statics );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        IActivationFactory_Release( factory );
    }
    if (hr != S_OK)
    {
        win_skip( "%s is not available.\n", debugstr_w( name ) );
        WindowsDeleteString( str );
        return;
    }
    WindowsDeleteString( str );

    hr = IUserDataPathsStatics_GetDefault( statics, &paths );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_interface( paths, &IID_IUnknown );
    check_interface( paths, &IID_IInspectable );
    check_interface( paths, &IID_IAgileObject );
    check_interface( paths, &own_iid );

#define CHECK_PATH( prop, id ) \
    hr = IUserDataPaths_get_##prop( paths, &value ); \
    ok( hr == S_OK, #prop ": got hr %#lx.\n", hr ); \
    if (hr == S_OK) { check_known_folder( #prop, value, &id ); WindowsDeleteString( value ); }
    CHECK_PATH( CameraRoll, FOLDERID_CameraRoll )
    CHECK_PATH( Cookies, FOLDERID_Cookies )
    CHECK_PATH( Desktop, FOLDERID_Desktop )
    CHECK_PATH( Documents, FOLDERID_Documents )
    CHECK_PATH( Downloads, FOLDERID_Downloads )
    CHECK_PATH( Favorites, FOLDERID_Favorites )
    CHECK_PATH( History, FOLDERID_History )
    CHECK_PATH( InternetCache, FOLDERID_InternetCache )
    CHECK_PATH( LocalAppData, FOLDERID_LocalAppData )
    CHECK_PATH( LocalAppDataLow, FOLDERID_LocalAppDataLow )
    CHECK_PATH( Music, FOLDERID_Music )
    CHECK_PATH( Pictures, FOLDERID_Pictures )
    CHECK_PATH( Profile, FOLDERID_Profile )
    CHECK_PATH( Recent, FOLDERID_Recent )
    CHECK_PATH( RoamingAppData, FOLDERID_RoamingAppData )
    CHECK_PATH( SavedPictures, FOLDERID_SavedPictures )
    CHECK_PATH( Screenshots, FOLDERID_Screenshots )
    CHECK_PATH( Templates, FOLDERID_Templates )
    CHECK_PATH( Videos, FOLDERID_Videos )
#undef CHECK_PATH

    hr = IUserDataPaths_get_Cookies( paths, NULL );
    ok( hr == E_POINTER, "got hr %#lx.\n", hr );

    ref = IUserDataPaths_Release( paths );
    ok( !ref, "got ref %ld.\n", ref );
    IUserDataPathsStatics_Release( statics );
}

START_TEST(data)
{
    HRESULT hr;

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( hr == S_OK, "RoInitialize failed, hr %#lx\n", hr );

    test_ApplicationDataStatics();
    test_AppDataPaths();
    test_UserDataPaths();
    test_ApplicationDataCompositeValue();
    test_composite_MapChanged();
    test_composite_released_values();

    RoUninitialize();
}

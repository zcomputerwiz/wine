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

/* MapChanged of a composite value: raised at once on the caller's thread with null arguments, once per change, also for the
 * removal of a name that is not there, and by Clear once per entry and once more, but not of an empty one (Windows 11, x64;
 * the first also x86, tests/uwp/u1_1 mode appdata). Insert says TRUE for a new name as well. */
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
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    handler.sender = observable;
    handler.thread = GetCurrentThreadId();
    hr = IObservableMap_HSTRING_IInspectable_add_MapChanged( observable, &handler.IMapChangedEventHandler_HSTRING_IInspectable_iface, &token );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( handler.ref > 1, "the handler was not referenced.\n" );

    WindowsCreateString( L"x", 1, &x );
    WindowsCreateString( L"y", 1, &y );
    hr = IMap_HSTRING_IInspectable_Insert( map, x, one, &replaced );
    ok( hr == S_OK && replaced, "got hr %#lx, replaced %d.\n", hr, replaced );
    ok( handler.invoked == 1, "insert: invoked %u times.\n", handler.invoked );
    hr = IMap_HSTRING_IInspectable_Insert( map, x, two, &replaced );
    ok( hr == S_OK && replaced, "got hr %#lx, replaced %d.\n", hr, replaced );
    ok( handler.invoked == 2, "replace: invoked %u times.\n", handler.invoked );
    hr = IMap_HSTRING_IInspectable_Remove( map, x );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( handler.invoked == 3, "remove: invoked %u times.\n", handler.invoked );
    hr = IMap_HSTRING_IInspectable_Remove( map, x );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( handler.invoked == 4, "remove of a missing key: invoked %u times.\n", handler.invoked );

    IMap_HSTRING_IInspectable_Insert( map, x, one, &replaced );
    IMap_HSTRING_IInspectable_Insert( map, y, two, &replaced );
    handler.invoked = 0;
    hr = IMap_HSTRING_IInspectable_Clear( map );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( handler.invoked == 3, "clear of 2: invoked %u times.\n", handler.invoked );
    handler.invoked = 0;
    IMap_HSTRING_IInspectable_Clear( map );
    ok( !handler.invoked, "clear of 0: invoked %u times.\n", handler.invoked );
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
    replaced = TRUE;
    hr = IMap_HSTRING_IInspectable_Insert( map, x, NULL, &replaced );
    ok( hr == S_OK && !replaced, "got hr %#lx, replaced %d.\n", hr, replaced );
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

/* an object of the program that is no property value */
static HRESULT WINAPI object_QueryInterface( IInspectable *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IAgileObject ))
    {
        *out = iface;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI object_AddRef( IInspectable *iface )
{
    return 2;
}

static ULONG WINAPI object_Release( IInspectable *iface )
{
    return 1;
}

static HRESULT WINAPI object_GetIids( IInspectable *iface, ULONG *count, IID **iids )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI object_GetRuntimeClassName( IInspectable *iface, HSTRING *name )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI object_GetTrustLevel( IInspectable *iface, TrustLevel *level )
{
    return E_NOTIMPL;
}

static const IInspectableVtbl object_vtbl =
{
    object_QueryInterface, object_AddRef, object_Release, object_GetIids, object_GetRuntimeClassName, object_GetTrustLevel,
};

static IInspectable *activate( const WCHAR *name )
{
    IInspectable *object = NULL;
    HSTRING str;
    HRESULT hr;

    WindowsCreateString( name, wcslen( name ), &str );
    hr = RoActivateInstance( str, &object );
    ok( hr == S_OK, "%s: got hr %#lx.\n", debugstr_w( name ), hr );
    WindowsDeleteString( str );
    return object;
}

static IInspectable *create_string( UINT32 len )
{
    static const WCHAR *name = L"Windows.Foundation.PropertyValue";
    IPropertyValueStatics *statics;
    IInspectable *result = NULL;
    WCHAR *buffer;
    HSTRING str;
    UINT32 i;

    WindowsCreateString( name, wcslen( name ), &str );
    if (SUCCEEDED(RoGetActivationFactory( str, &IID_IPropertyValueStatics, (void **)&statics )))
    {
        HSTRING text;

        buffer = malloc( len * sizeof(WCHAR) );
        for (i = 0; i < len; i++) buffer[i] = 'x';
        WindowsCreateString( buffer, len, &text );
        free( buffer );
        IPropertyValueStatics_CreateString( statics, text, &result );
        WindowsDeleteString( text );
        IPropertyValueStatics_Release( statics );
    }
    WindowsDeleteString( str );
    return result;
}

/* A composite value checks a value when it is put in, and keeps a copy of it (BXAML-182). Windows 11, x64. */
static void test_composite_values(void)
{
    static const WCHAR *class_name = L"Windows.Storage.ApplicationDataCompositeValue";
    static IInspectable own = { &object_vtbl };
    const HRESULT name_limit = HRESULT_FROM_WIN32( ERROR_STATE_SETTING_NAME_SIZE_LIMIT_EXCEEDED );
    const HRESULT value_limit = HRESULT_FROM_WIN32( ERROR_STATE_SETTING_VALUE_SIZE_LIMIT_EXCEEDED );
    const HRESULT composite_limit = HRESULT_FROM_WIN32( ERROR_STATE_COMPOSITE_SETTING_VALUE_SIZE_LIMIT_EXCEEDED );
    struct { const char *name; IInspectable *value; HRESULT hr; } refused[6];
    IInspectable *object, *one, *two, *value;
    IMap_HSTRING_IInspectable *map;
    IPropertyValue *number;
    WCHAR name[256];
    boolean replaced, found;
    HSTRING str, key;
    unsigned int i;
    UINT32 size;
    INT32 v;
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
    if (!(one = create_int32( 1 ))) return;
    WindowsCreateString( L"key", 3, &key );

    hr = IMap_HSTRING_IInspectable_Insert( map, key, one, &replaced );
    ok( hr == S_OK && replaced, "got hr %#lx, replaced %d.\n", hr, replaced );
    hr = IMap_HSTRING_IInspectable_Lookup( map, key, &value );
    ok( hr == S_OK && value, "got hr %#lx, value %p.\n", hr, value );
    ok( value != one, "the value is not a copy.\n" );
    if (value) IInspectable_Release( value );

    i = 0;
#define REFUSED( n, o, h ) refused[i].name = n; refused[i].value = o; refused[i++].hr = h
    REFUSED( "an own object", &own, E_INVALIDARG );
    REFUSED( "PropertySet", activate( L"Windows.Foundation.Collections.PropertySet" ), E_INVALIDARG );
    REFUSED( "ValueSet", activate( L"Windows.Foundation.Collections.ValueSet" ), E_INVALIDARG );
    REFUSED( "a composite value", activate( class_name ), HRESULT_FROM_WIN32( ERROR_UNSUPPORTED_TYPE ) );
    REFUSED( "itself", object, HRESULT_FROM_WIN32( ERROR_UNSUPPORTED_TYPE ) );
    REFUSED( "a string of 4096", create_string( 4096 ), value_limit );
#undef REFUSED
    for (i = 0; i < ARRAY_SIZE(refused); i++)
    {
        winetest_push_context( "%s", refused[i].name );
        if (refused[i].value)
        {
            hr = IMap_HSTRING_IInspectable_Insert( map, key, refused[i].value, &replaced );
            ok( hr == refused[i].hr, "got hr %#lx.\n", hr );
            if (refused[i].value != object) IInspectable_Release( refused[i].value );
        }
        else ok( 0, "it is not there.\n" );
        /* the old value stays */
        v = 0;
        value = NULL;
        hr = IMap_HSTRING_IInspectable_Lookup( map, key, &value );
        ok( hr == S_OK && value, "got hr %#lx, value %p.\n", hr, value );
        if (value && SUCCEEDED(IInspectable_QueryInterface( value, &IID_IPropertyValue, (void **)&number )))
        {
            IPropertyValue_GetInt32( number, &v );
            IPropertyValue_Release( number );
        }
        ok( v == 1, "got %d.\n", v );
        if (value) IInspectable_Release( value );
        winetest_pop_context();
    }
    WindowsDeleteString( key );
    IMap_HSTRING_IInspectable_Clear( map );

    /* names */
    for (i = 0; i < ARRAY_SIZE(name); i++) name[i] = 'k';
    WindowsCreateString( name, 255, &key );
    hr = IMap_HSTRING_IInspectable_Insert( map, key, one, &replaced );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WindowsDeleteString( key );
    WindowsCreateString( name, 256, &key );
    hr = IMap_HSTRING_IInspectable_Insert( map, key, one, &replaced );
    ok( hr == name_limit, "got hr %#lx.\n", hr );
    WindowsDeleteString( key );
    hr = IMap_HSTRING_IInspectable_Insert( map, NULL, one, &replaced );
    ok( hr == HRESULT_FROM_WIN32( ERROR_BAD_PATHNAME ), "got hr %#lx.\n", hr );
    hr = IMap_HSTRING_IInspectable_Insert( map, NULL, NULL, &replaced );
    ok( hr == HRESULT_FROM_WIN32( ERROR_BAD_PATHNAME ), "got hr %#lx.\n", hr );
    hr = IMap_HSTRING_IInspectable_Remove( map, NULL );
    ok( hr == HRESULT_FROM_WIN32( ERROR_BAD_PATHNAME ), "got hr %#lx.\n", hr );
    hr = IMap_HSTRING_IInspectable_Lookup( map, NULL, &value );
    ok( hr == HRESULT_FROM_WIN32( ERROR_BAD_PATHNAME ), "got hr %#lx.\n", hr );
    hr = IMap_HSTRING_IInspectable_HasKey( map, NULL, &found );
    ok( hr == HRESULT_FROM_WIN32( ERROR_BAD_PATHNAME ), "got hr %#lx.\n", hr );
    IMap_HSTRING_IInspectable_Clear( map );

    /* nothing is lost on the way */
    {
        static const WCHAR zero[] = { 'a', 0, 'b' };
        static const UINT64 nan = 0x7ff8000000001234;
        IPropertyValueStatics *statics;
        const WCHAR *buffer;
        UINT32 len = 0;
        HSTRING text;
        DOUBLE d;

        WindowsCreateString( L"n", 1, &key );
        WindowsCreateString( RuntimeClass_Windows_Foundation_PropertyValue, wcslen( RuntimeClass_Windows_Foundation_PropertyValue ), &str );
        hr = RoGetActivationFactory( str, &IID_IPropertyValueStatics, (void **)&statics );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        WindowsDeleteString( str );

        WindowsCreateString( zero, 3, &text );
        hr = IPropertyValueStatics_CreateString( statics, text, &two );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        WindowsDeleteString( text );
        hr = IMap_HSTRING_IInspectable_Insert( map, key, two, &replaced );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        IInspectable_Release( two );
        hr = IMap_HSTRING_IInspectable_Lookup( map, key, &value );
        ok( hr == S_OK && value, "got hr %#lx, value %p.\n", hr, value );
        IInspectable_QueryInterface( value, &IID_IPropertyValue, (void **)&number );
        text = NULL;
        IPropertyValue_GetString( number, &text );
        buffer = WindowsGetStringRawBuffer( text, &len );
        ok( len == 3 && !memcmp( buffer, zero, sizeof(zero) ), "got %s.\n", debugstr_wn( buffer, len ) );
        WindowsDeleteString( text );
        IPropertyValue_Release( number );
        IInspectable_Release( value );

        memcpy( &d, &nan, sizeof(d) );
        hr = IPropertyValueStatics_CreateDouble( statics, d, &two );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = IMap_HSTRING_IInspectable_Insert( map, key, two, &replaced );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        IInspectable_Release( two );
        hr = IMap_HSTRING_IInspectable_Lookup( map, key, &value );
        ok( hr == S_OK && value, "got hr %#lx, value %p.\n", hr, value );
        IInspectable_QueryInterface( value, &IID_IPropertyValue, (void **)&number );
        d = 0;
        IPropertyValue_GetDouble( number, &d );
        ok( !memcmp( &d, &nan, sizeof(d) ), "got %s.\n", wine_dbgstr_longlong( *(UINT64 *)&d ) );
        IPropertyValue_Release( number );
        IInspectable_Release( value );
        IPropertyValueStatics_Release( statics );
        WindowsDeleteString( key );
        IMap_HSTRING_IInspectable_Clear( map );
    }

    /* how much it takes: eight strings of 4000, one of them again, and after a removal another */
    two = create_string( 4000 );
    for (i = 0; i < 9; i++)
    {
        name[0] = 'n';
        name[1] = '0' + i;
        WindowsCreateString( name, 2, &key );
        hr = IMap_HSTRING_IInspectable_Insert( map, key, two, &replaced );
        ok( hr == (i < 8 ? S_OK : composite_limit), "%u: got hr %#lx.\n", i, hr );
        if (i == 7)
        {
            hr = IMap_HSTRING_IInspectable_Insert( map, key, two, &replaced );
            ok( hr == S_OK, "again: got hr %#lx.\n", hr );
        }
        if (i == 8)
        {
            HSTRING first;

            WindowsCreateString( L"n0", 2, &first );
            hr = IMap_HSTRING_IInspectable_Remove( map, first );
            ok( hr == S_OK, "got hr %#lx.\n", hr );
            WindowsDeleteString( first );
            hr = IMap_HSTRING_IInspectable_Insert( map, key, two, &replaced );
            ok( hr == S_OK, "after a removal: got hr %#lx.\n", hr );
        }
        WindowsDeleteString( key );
    }
    hr = IMap_HSTRING_IInspectable_get_Size( map, &size );
    ok( hr == S_OK && size == 8, "got hr %#lx, size %u.\n", hr, size );

    IInspectable_Release( one );
    IInspectable_Release( two );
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
    ok( hr == E_POINTER || broken( hr == E_INVALIDARG ) /* Windows 11 build 26300 */, "got hr %#lx.\n", hr );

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
    test_composite_values();

    RoUninitialize();
}

/*
 * Copyright (C) 2025 Mohamad Al-Jaf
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
#include <stdio.h>

#include "windef.h"
#include "winbase.h"
#include "winstring.h"

#include "roapi.h"

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#include "windows.foundation.h"
#define WIDL_using_Windows_Devices_Enumeration
#define WIDL_using_Windows_Media_MediaProperties
#define WIDL_using_Windows_Media
#define WIDL_using_Windows_Media_Core
#define WIDL_using_Windows_Storage
#define WIDL_using_Windows_Storage_Streams
#define WIDL_using_Windows_Media_Playback
#include "windows.media.playback.h"
#include "mferror.h"
#include "weakreference.h"

#include "wine/test.h"

#define check_interface( obj, iid, supported ) check_interface_( __LINE__, obj, iid, supported )
static void check_interface_( unsigned int line, void *obj, const IID *iid, BOOL supported )
{
    IUnknown *iface = obj;
    IUnknown *unk;
    HRESULT hr;

    hr = IUnknown_QueryInterface( iface, iid, (void **)&unk );
    ok_(__FILE__, line)( hr == S_OK || (!supported && hr == E_NOINTERFACE), "got hr %#lx.\n", hr );
    if (SUCCEEDED(hr)) IUnknown_Release( unk );
}

static void test_MediaPlayer_Statics(void)
{
    static const WCHAR *media_player_name = L"Windows.Media.Playback.MediaPlayer";
    ISystemMediaTransportControls *media_transport_controls2 = (void *)0xdeadbeef;
    ISystemMediaTransportControls *media_transport_controls = (void *)0xdeadbeef;
    IMediaPlayer2 *media_player2 = (void *)0xdeadbeef;
    IActivationFactory *factory = (void *)0xdeadbeef;
    IMediaPlayer *media_player = (void *)0xdeadbeef;
    IInspectable *inspectable = (void *)0xdeadbeef;
    HSTRING str;
    HRESULT hr;
    LONG ref;

    hr = WindowsCreateString( media_player_name, wcslen( media_player_name ), &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    hr = RoGetActivationFactory( str, &IID_IActivationFactory, (void **)&factory );
    ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ) || broken( hr == CLASS_E_CLASSNOTAVAILABLE ) /* w1064v1507 */, "got hr %#lx.\n", hr );
    if (hr == REGDB_E_CLASSNOTREG || hr == CLASS_E_CLASSNOTAVAILABLE)
    {
        WindowsDeleteString( str );
        win_skip( "%s runtimeclass not registered, skipping tests.\n", wine_dbgstr_w( media_player_name ) );
        return;
    }

    check_interface( factory, &IID_IUnknown, TRUE );
    check_interface( factory, &IID_IInspectable, TRUE );
    check_interface( factory, &IID_IAgileObject, FALSE );
    check_interface( factory, &IID_IMediaPlayer, FALSE );

    hr = RoActivateInstance( str, &inspectable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WindowsDeleteString( str );

    hr = IInspectable_QueryInterface( inspectable, &IID_IMediaPlayer, (void **)&media_player );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    check_interface( media_player, &IID_IAgileObject, TRUE );

    hr = IMediaPlayer_QueryInterface( media_player, &IID_IMediaPlayer2, (void **)&media_player2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    hr = IMediaPlayer2_get_SystemMediaTransportControls( media_player2, &media_transport_controls );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlayer2_get_SystemMediaTransportControls( media_player2, &media_transport_controls2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( media_transport_controls == media_transport_controls2, "got media_transport_controls %p, media_transport_controls2 %p.\n", media_transport_controls, media_transport_controls2 );
    ref = ISystemMediaTransportControls_Release( media_transport_controls2 );
    ok( ref == 3, "got ref %ld.\n", ref );

    ref = ISystemMediaTransportControls_Release( media_transport_controls );
    ok( ref == 2, "got ref %ld.\n", ref );
    ref = IMediaPlayer2_Release( media_player2 );
    ok( ref == 2, "got ref %ld.\n", ref );
    ref = IMediaPlayer_Release( media_player );
    ok( ref == 1, "got ref %ld.\n", ref );
    ref = IInspectable_Release( inspectable );
    ok( ref == 0, "got ref %ld.\n", ref );
    ref = IActivationFactory_Release( factory );
    ok( ref == 1, "got ref %ld.\n", ref );
}

/* Items: real ones, or these where the system has no class for them. */
struct test_item
{
    IMediaPlaybackItem IMediaPlaybackItem_iface;
    LONG ref;
};

static HRESULT WINAPI test_item_QueryInterface( IMediaPlaybackItem *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IMediaPlaybackItem ))
    {
        IMediaPlaybackItem_AddRef( (*out = iface) );
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI test_item_AddRef( IMediaPlaybackItem *iface )
{
    return InterlockedIncrement( &CONTAINING_RECORD( iface, struct test_item, IMediaPlaybackItem_iface )->ref );
}

static ULONG WINAPI test_item_Release( IMediaPlaybackItem *iface )
{
    return InterlockedDecrement( &CONTAINING_RECORD( iface, struct test_item, IMediaPlaybackItem_iface )->ref );
}

static const IMediaPlaybackItemVtbl test_item_vtbl = { test_item_QueryInterface, test_item_AddRef, test_item_Release };
static struct test_item test_items[5] = { {{&test_item_vtbl}}, {{&test_item_vtbl}}, {{&test_item_vtbl}}, {{&test_item_vtbl}}, {{&test_item_vtbl}} };

static HRESULT get_factory( const WCHAR *name, const GUID *iid, void **out )
{
    HSTRING str;
    HRESULT hr;

    WindowsCreateString( name, wcslen( name ), &str );
    hr = RoGetActivationFactory( str, iid, out );
    WindowsDeleteString( str );
    return hr;
}

/* returns whether they are the system's */
static BOOL create_items( IMediaPlaybackItem *items[5] )
{
    IMediaPlaybackItemFactory *factory = NULL;
    IUriRuntimeClassFactory *uris = NULL;
    IMediaSourceStatics *sources = NULL;
    IMediaSource2 *source;
    IUriRuntimeClass *uri;
    WCHAR text[32];
    HSTRING str;
    HRESULT hr;
    UINT32 i;

    if (FAILED(get_factory( L"Windows.Media.Playback.MediaPlaybackItem", &IID_IMediaPlaybackItemFactory, (void **)&factory )) ||
        FAILED(get_factory( L"Windows.Media.Core.MediaSource", &IID_IMediaSourceStatics, (void **)&sources )))
    {
        if (factory) IMediaPlaybackItemFactory_Release( factory );
        for (i = 0; i < 5; i++) IMediaPlaybackItem_AddRef( (items[i] = &test_items[i].IMediaPlaybackItem_iface) );
        return FALSE;
    }
    hr = get_factory( L"Windows.Foundation.Uri", &IID_IUriRuntimeClassFactory, (void **)&uris );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    for (i = 0; i < 5; i++)
    {
        swprintf( text, ARRAY_SIZE(text), L"file:///C:/none-%u.wav", i );
        WindowsCreateString( text, wcslen( text ), &str );
        hr = IUriRuntimeClassFactory_CreateUri( uris, str, &uri );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        WindowsDeleteString( str );
        /* this does not open it */
        hr = IMediaSourceStatics_CreateFromUri( sources, uri, &source );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = IMediaPlaybackItemFactory_Create( factory, source, &items[i] );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        IMediaSource2_Release( source );
        IUriRuntimeClass_Release( uri );
    }
    IUriRuntimeClassFactory_Release( uris );
    IMediaSourceStatics_Release( sources );
    IMediaPlaybackItemFactory_Release( factory );
    return TRUE;
}

struct changed_handler
{
    IVectorChangedEventHandler_MediaPlaybackItem IVectorChangedEventHandler_MediaPlaybackItem_iface;
    LONG ref;
    UINT32 count, change, index;
};

static struct changed_handler *impl_from_handler( IVectorChangedEventHandler_MediaPlaybackItem *iface )
{
    return CONTAINING_RECORD( iface, struct changed_handler, IVectorChangedEventHandler_MediaPlaybackItem_iface );
}

static HRESULT WINAPI changed_handler_QueryInterface( IVectorChangedEventHandler_MediaPlaybackItem *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IVectorChangedEventHandler_MediaPlaybackItem ))
    {
        IVectorChangedEventHandler_MediaPlaybackItem_AddRef( (*out = iface) );
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI changed_handler_AddRef( IVectorChangedEventHandler_MediaPlaybackItem *iface )
{
    return InterlockedIncrement( &impl_from_handler( iface )->ref );
}

static ULONG WINAPI changed_handler_Release( IVectorChangedEventHandler_MediaPlaybackItem *iface )
{
    return InterlockedDecrement( &impl_from_handler( iface )->ref );
}

static HRESULT WINAPI changed_handler_Invoke( IVectorChangedEventHandler_MediaPlaybackItem *iface, IObservableVector_MediaPlaybackItem *sender,
                                              IVectorChangedEventArgs *args )
{
    struct changed_handler *impl = impl_from_handler( iface );
    CollectionChange change;
    unsigned int index;
    HRESULT hr;

    hr = IVectorChangedEventArgs_get_CollectionChange( args, &change );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IVectorChangedEventArgs_get_Index( args, &index );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    impl->count++;
    impl->change = change;
    impl->index = index;
    return S_OK;
}

static const IVectorChangedEventHandler_MediaPlaybackItemVtbl changed_handler_vtbl =
{
    changed_handler_QueryInterface, changed_handler_AddRef, changed_handler_Release, changed_handler_Invoke,
};

static struct changed_handler changed_handler = { {&changed_handler_vtbl}, 1 };

#define check_change( a, b, c ) check_change_( __LINE__, a, b, c )
static void check_change_( unsigned int line, UINT32 count, UINT32 change, UINT32 index )
{
    ok_(__FILE__, line)( changed_handler.count == count, "got %u calls.\n", changed_handler.count );
    if (count) ok_(__FILE__, line)( changed_handler.change == change && changed_handler.index == index, "got change %u at %u.\n",
                                    changed_handler.change, changed_handler.index );
    changed_handler.count = 0;
}

/* the order of the vector as digits */
#define check_items( a, b, c ) check_items_( __LINE__, a, b, c )
static void check_items_( unsigned int line, IVector_MediaPlaybackItem *vector, IMediaPlaybackItem *items[5], const char *expect )
{
    IMediaPlaybackItem *item;
    UINT32 i, j, size = 0;
    char text[16] = {0};
    HRESULT hr;

    hr = IVector_MediaPlaybackItem_get_Size( vector, &size );
    ok_(__FILE__, line)( hr == S_OK, "got hr %#lx.\n", hr );
    for (i = 0; i < size && i < 10; i++)
    {
        hr = IVector_MediaPlaybackItem_GetAt( vector, i, &item );
        ok_(__FILE__, line)( hr == S_OK, "got hr %#lx.\n", hr );
        for (j = 0; j < 5 && items[j] != item; j++) ;
        text[i] = '0' + j;
        IMediaPlaybackItem_Release( item );
    }
    ok_(__FILE__, line)( !strcmp( text, expect ), "got %s, expected %s.\n", text, expect );
}

static void test_MediaPlaybackList(void)
{
    static const WCHAR *name = L"Windows.Media.Playback.MediaPlaybackList";
    IVectorChangedEventHandler_MediaPlaybackItem *handler = &changed_handler.IVectorChangedEventHandler_MediaPlaybackItem_iface;
    IObservableVector_MediaPlaybackItem *observable, *observable2;
    IMediaPlaybackItem *items[5], *item, *array[5];
    IVectorView_MediaPlaybackItem *view, *shuffled;
    IIterable_MediaPlaybackItem *iterable, *other_iterable;
    IVector_MediaPlaybackItem *vector, *other_vector;
    IIterator_MediaPlaybackItem *iterator;
    IPropertyValueStatics *values;
    IReference_TimeSpan *time_ref;
    IReference_UINT32 *uint_ref;
    IMediaPlaybackList2 *list2;
    IMediaPlaybackList3 *list3;
    IActivationFactory *factory;
    EventRegistrationToken token;
    IMediaPlaybackList *list, *other;
    IInspectable *inspectable;
    TimeSpan span = {0};
    UINT32 i, j, value;
    BOOLEAN found;
    boolean flag;
    HRESULT hr;
    LONG ref;

    hr = get_factory( name, &IID_IActivationFactory, (void **)&factory );
    ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ), "got hr %#lx.\n", hr );
    if (hr != S_OK)
    {
        win_skip( "%s runtimeclass not registered, skipping tests.\n", wine_dbgstr_w( name ) );
        return;
    }
    hr = IActivationFactory_ActivateInstance( factory, &inspectable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInspectable_QueryInterface( inspectable, &IID_IMediaPlaybackList, (void **)&list );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IInspectable_Release( inspectable );
    check_interface( list, &IID_IAgileObject, TRUE );
    check_interface( list, &IID_IMediaPlaybackSource, TRUE );
    hr = IMediaPlaybackList_QueryInterface( list, &IID_IMediaPlaybackList2, (void **)&list2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackList_QueryInterface( list, &IID_IMediaPlaybackList3, (void **)&list3 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    /* a new list */
    flag = 2;
    hr = IMediaPlaybackList_get_AutoRepeatEnabled( list, &flag );
    ok( hr == S_OK && !flag, "got hr %#lx, %d.\n", hr, flag );
    flag = 2;
    hr = IMediaPlaybackList_get_ShuffleEnabled( list, &flag );
    ok( hr == S_OK && !flag, "got hr %#lx, %d.\n", hr, flag );
    item = (void *)0xdeadbeef;
    hr = IMediaPlaybackList_get_CurrentItem( list, &item );
    ok( hr == S_OK && !item, "got hr %#lx, %p.\n", hr, item );
    hr = IMediaPlaybackList_get_CurrentItemIndex( list, &value );
    ok( hr == S_OK && value == ~0u, "got hr %#lx, %u.\n", hr, value );
    item = (void *)0xdeadbeef;
    hr = IMediaPlaybackList2_get_StartingItem( list2, &item );
    ok( hr == S_OK && !item, "got hr %#lx, %p.\n", hr, item );
    hr = IMediaPlaybackList2_get_ShuffledItems( list2, &shuffled );
    ok( hr == MF_E_INVALIDREQUEST, "got hr %#lx.\n", hr );

    /* values that can be null */
    hr = get_factory( L"Windows.Foundation.PropertyValue", &IID_IPropertyValueStatics, (void **)&values );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    time_ref = (void *)0xdeadbeef;
    hr = IMediaPlaybackList2_get_MaxPrefetchTime( list2, &time_ref );
    ok( hr == S_OK && !time_ref, "got hr %#lx, %p.\n", hr, time_ref );
    span.Duration = 50000000;
    hr = IPropertyValueStatics_CreateTimeSpan( values, span, &inspectable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInspectable_QueryInterface( inspectable, &IID_IReference_TimeSpan, (void **)&time_ref );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackList2_put_MaxPrefetchTime( list2, time_ref );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IReference_TimeSpan_Release( time_ref );
    IInspectable_Release( inspectable );
    hr = IMediaPlaybackList2_get_MaxPrefetchTime( list2, &time_ref );
    ok( hr == S_OK && time_ref, "got hr %#lx, %p.\n", hr, time_ref );
    span.Duration = 0;
    hr = IReference_TimeSpan_get_Value( time_ref, &span );
    ok( hr == S_OK && span.Duration == 50000000, "got hr %#lx, %I64d.\n", hr, span.Duration );
    IReference_TimeSpan_Release( time_ref );
    hr = IMediaPlaybackList2_put_MaxPrefetchTime( list2, NULL );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackList2_get_MaxPrefetchTime( list2, &time_ref );
    ok( hr == S_OK && !time_ref, "got hr %#lx, %p.\n", hr, time_ref );
    hr = IPropertyValueStatics_CreateUInt32( values, 3, &inspectable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInspectable_QueryInterface( inspectable, &IID_IReference_UINT32, (void **)&uint_ref );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackList3_put_MaxPlayedItemsToKeepOpen( list3, uint_ref );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IReference_UINT32_Release( uint_ref );
    IInspectable_Release( inspectable );
    hr = IMediaPlaybackList3_get_MaxPlayedItemsToKeepOpen( list3, &uint_ref );
    ok( hr == S_OK && uint_ref, "got hr %#lx, %p.\n", hr, uint_ref );
    value = 0;
    hr = IReference_UINT32_get_Value( uint_ref, &value );
    ok( hr == S_OK && value == 3, "got hr %#lx, %u.\n", hr, value );
    IReference_UINT32_Release( uint_ref );
    IPropertyValueStatics_Release( values );

    /* the items */
    hr = IMediaPlaybackList_get_Items( list, &observable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackList_get_Items( list, &observable2 );
    ok( hr == S_OK && observable == observable2, "got hr %#lx, %p, %p.\n", hr, observable, observable2 );
    IObservableVector_MediaPlaybackItem_Release( observable2 );
    hr = IObservableVector_MediaPlaybackItem_QueryInterface( observable, &IID_IVector_MediaPlaybackItem, (void **)&vector );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IObservableVector_MediaPlaybackItem_QueryInterface( observable, &IID_IIterable_MediaPlaybackItem, (void **)&iterable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IObservableVector_MediaPlaybackItem_add_VectorChanged( observable, handler, &token );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    if (!create_items( items )) trace( "no MediaPlaybackItem here, objects of the test instead\n" );
    hr = IMediaPlaybackList2_put_StartingItem( list2, items[0] );
    ok( hr == MF_E_INVALIDREQUEST, "got hr %#lx.\n", hr );
    for (i = 0; i < 3; i++)
    {
        hr = IVector_MediaPlaybackItem_Append( vector, items[i] );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        check_change( 1, CollectionChange_ItemInserted, i );
    }
    hr = IVector_MediaPlaybackItem_Append( vector, items[0] );
    ok( hr == MF_E_INVALIDREQUEST, "got hr %#lx.\n", hr );
    check_change( 0, 0, 0 );
    check_items( vector, items, "012" );

    /* nobody plays it */
    hr = IMediaPlaybackList_get_CurrentItem( list, &item );
    ok( hr == S_OK && !item, "got hr %#lx, %p.\n", hr, item );
    hr = IMediaPlaybackList_MoveNext( list, &item );
    ok( hr == MF_E_INVALIDREQUEST, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackList_MovePrevious( list, &item );
    ok( hr == MF_E_INVALIDREQUEST, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackList_MoveTo( list, 1, &item );
    ok( hr == MF_E_INVALIDREQUEST, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackList_get_CurrentItemIndex( list, &value );
    ok( hr == S_OK && value == ~0u, "got hr %#lx, %u.\n", hr, value );

    /* the first one, until another one of the list is chosen, and after that one is gone */
    hr = IMediaPlaybackList2_get_StartingItem( list2, &item );
    ok( hr == S_OK && item == items[0], "got hr %#lx, %p.\n", hr, item );
    IMediaPlaybackItem_Release( item );
    hr = IMediaPlaybackList2_put_StartingItem( list2, items[4] );
    ok( hr == MF_E_INVALIDREQUEST, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackList2_put_StartingItem( list2, items[1] );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackList2_get_StartingItem( list2, &item );
    ok( hr == S_OK && item == items[1], "got hr %#lx, %p.\n", hr, item );
    IMediaPlaybackItem_Release( item );
    hr = IVector_MediaPlaybackItem_RemoveAt( vector, 1 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_change( 1, CollectionChange_ItemRemoved, 1 );
    hr = IMediaPlaybackList2_get_StartingItem( list2, &item );
    ok( hr == S_OK && item == items[0], "got hr %#lx, %p.\n", hr, item );
    IMediaPlaybackItem_Release( item );
    check_items( vector, items, "02" );

    hr = IVector_MediaPlaybackItem_InsertAt( vector, 9, items[1] );
    ok( hr == E_BOUNDS, "got hr %#lx.\n", hr );
    hr = IVector_MediaPlaybackItem_InsertAt( vector, 1, items[1] );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_change( 1, CollectionChange_ItemInserted, 1 );
    hr = IVector_MediaPlaybackItem_InsertAt( vector, 3, items[3] );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_change( 1, CollectionChange_ItemInserted, 3 );
    check_items( vector, items, "0123" );
    hr = IVector_MediaPlaybackItem_SetAt( vector, 9, items[4] );
    ok( hr == E_BOUNDS, "got hr %#lx.\n", hr );
    hr = IVector_MediaPlaybackItem_SetAt( vector, 1, items[2] );
    ok( hr == MF_E_INVALIDREQUEST, "got hr %#lx.\n", hr );
    check_change( 0, 0, 0 );
    hr = IVector_MediaPlaybackItem_SetAt( vector, 1, items[1] );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_change( 1, CollectionChange_ItemChanged, 1 );
    hr = IVector_MediaPlaybackItem_SetAt( vector, 3, items[4] );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_change( 1, CollectionChange_ItemChanged, 3 );
    check_items( vector, items, "0124" );
    hr = IVector_MediaPlaybackItem_RemoveAtEnd( vector );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_change( 1, CollectionChange_ItemRemoved, 3 );
    hr = IVector_MediaPlaybackItem_RemoveAt( vector, 9 );
    ok( hr == E_BOUNDS, "got hr %#lx.\n", hr );
    hr = IVector_MediaPlaybackItem_GetAt( vector, 9, &item );
    ok( hr == E_BOUNDS, "got hr %#lx.\n", hr );
    hr = IVector_MediaPlaybackItem_IndexOf( vector, items[2], &value, &found );
    ok( hr == S_OK && found && value == 2, "got hr %#lx, %d, %u.\n", hr, found, value );
    hr = IVector_MediaPlaybackItem_IndexOf( vector, items[4], &value, &found );
    ok( hr == S_OK && !found && !value, "got hr %#lx, %d, %u.\n", hr, found, value );
    changed_handler.count = 0;

    /* a view and an iterator are only good until the next change */
    hr = IVector_MediaPlaybackItem_GetView( vector, &view );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IVectorView_MediaPlaybackItem_get_Size( view, &value );
    ok( hr == S_OK && value == 3, "got hr %#lx, %u.\n", hr, value );
    hr = IIterable_MediaPlaybackItem_First( iterable, &iterator );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    for (i = 0, hr = IIterator_MediaPlaybackItem_get_HasCurrent( iterator, &flag ); hr == S_OK && flag && i < 10; i++)
    {
        hr = IIterator_MediaPlaybackItem_get_Current( iterator, &item );
        ok( hr == S_OK && item == items[i], "%u: got hr %#lx, %p.\n", i, hr, item );
        IMediaPlaybackItem_Release( item );
        hr = IIterator_MediaPlaybackItem_MoveNext( iterator, &flag );
    }
    ok( hr == S_OK && i == 3, "got hr %#lx, %u items.\n", hr, i );
    IIterator_MediaPlaybackItem_Release( iterator );
    hr = IIterable_MediaPlaybackItem_First( iterable, &iterator );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IVector_MediaPlaybackItem_Append( vector, items[3] );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_change( 1, CollectionChange_ItemInserted, 3 );
    hr = IVectorView_MediaPlaybackItem_get_Size( view, &value );
    ok( hr == E_CHANGED_STATE, "got hr %#lx.\n", hr );
    IVectorView_MediaPlaybackItem_Release( view );
    hr = IIterator_MediaPlaybackItem_get_Current( iterator, &item );
    ok( hr == E_CHANGED_STATE, "got hr %#lx.\n", hr );
    IIterator_MediaPlaybackItem_Release( iterator );

    /* shuffled: the same items in an order that stays, or in one that is given */
    hr = IMediaPlaybackList2_get_ShuffledItems( list2, &shuffled );
    ok( hr == MF_E_INVALIDREQUEST, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackList_put_ShuffleEnabled( list, TRUE );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    for (j = 0; j < 2; j++)
    {
        IMediaPlaybackItem *order[5] = {0};

        hr = IMediaPlaybackList2_get_ShuffledItems( list2, &shuffled );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        value = 0;
        hr = IVectorView_MediaPlaybackItem_GetMany( shuffled, 0, 5, order, &value );
        ok( hr == S_OK && value == 4, "got hr %#lx, %u.\n", hr, value );
        for (i = 0; i < value; i++)
        {
            hr = IVectorView_MediaPlaybackItem_IndexOf( shuffled, items[i], &value, &found );
            ok( hr == S_OK && found, "item %u: got hr %#lx, %d.\n", i, hr, found );
            value = 4;
            if (!j) array[i] = order[i];
            else ok( array[i] == order[i], "%u: another order.\n", i );
            IMediaPlaybackItem_Release( order[i] );
        }
        IVectorView_MediaPlaybackItem_Release( shuffled );
    }
    /* the items in their own order are a valid one */
    hr = IMediaPlaybackList2_SetShuffledItems( list2, iterable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackList2_get_ShuffledItems( list2, &shuffled );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    for (i = 0; i < 4; i++)
    {
        hr = IVectorView_MediaPlaybackItem_GetAt( shuffled, i, &item );
        ok( hr == S_OK && item == items[i], "%u: got hr %#lx, %p.\n", i, hr, item );
        IMediaPlaybackItem_Release( item );
    }
    IVectorView_MediaPlaybackItem_Release( shuffled );

    /* an order turns shuffling on, and the first one is that of the order then; it comes from the items of a second list */
    hr = IMediaPlaybackList_put_ShuffleEnabled( list, FALSE );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IActivationFactory_ActivateInstance( factory, &inspectable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInspectable_QueryInterface( inspectable, &IID_IMediaPlaybackList, (void **)&other );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IInspectable_Release( inspectable );
    hr = IMediaPlaybackList_get_Items( other, &observable2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IObservableVector_MediaPlaybackItem_QueryInterface( observable2, &IID_IVector_MediaPlaybackItem, (void **)&other_vector );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IObservableVector_MediaPlaybackItem_QueryInterface( observable2, &IID_IIterable_MediaPlaybackItem, (void **)&other_iterable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IObservableVector_MediaPlaybackItem_Release( observable2 );
    for (i = 0; i < 4; i++)
    {
        hr = IVector_MediaPlaybackItem_Append( other_vector, items["2031"[i] - '0'] );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
    }
    hr = IMediaPlaybackList2_SetShuffledItems( list2, other_iterable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackList_get_ShuffleEnabled( list, &flag );
    ok( hr == S_OK && flag, "got hr %#lx, %d.\n", hr, flag );
    hr = IMediaPlaybackList2_get_StartingItem( list2, &item );
    ok( hr == S_OK && item == items[2], "got hr %#lx, %p.\n", hr, item );
    IMediaPlaybackItem_Release( item );
    /* an item put in the place of another one has its place in the order too */
    hr = IVector_MediaPlaybackItem_SetAt( vector, 2, items[4] );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackList2_get_StartingItem( list2, &item );
    ok( hr == S_OK && item == items[4], "got hr %#lx, %p.\n", hr, item );
    IMediaPlaybackItem_Release( item );
    hr = IMediaPlaybackList_put_ShuffleEnabled( list, FALSE );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackList2_get_StartingItem( list2, &item );
    ok( hr == S_OK && item == items[0], "got hr %#lx, %p.\n", hr, item );
    IMediaPlaybackItem_Release( item );

    /* all at once: an item that is there twice is taken once, the chosen one stays chosen while it is in the list */
    hr = IMediaPlaybackList2_put_StartingItem( list2, items[1] );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    changed_handler.count = 0;
    array[0] = array[3] = items[3];
    array[1] = array[2] = items[1];
    hr = IVector_MediaPlaybackItem_ReplaceAll( vector, 4, array );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_change( 1, CollectionChange_Reset, 0 );
    check_items( vector, items, "31" );
    hr = IMediaPlaybackList2_get_StartingItem( list2, &item );
    ok( hr == S_OK && item == items[1], "got hr %#lx, %p.\n", hr, item );
    IMediaPlaybackItem_Release( item );
    array[0] = items[4];
    array[1] = items[2];
    hr = IVector_MediaPlaybackItem_ReplaceAll( vector, 2, array );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_change( 1, CollectionChange_Reset, 0 );
    hr = IMediaPlaybackList2_get_StartingItem( list2, &item );
    ok( hr == S_OK && item == items[4], "got hr %#lx, %p.\n", hr, item );
    IMediaPlaybackItem_Release( item );
    array[0] = items[4];
    array[1] = items[1];
    hr = IVector_MediaPlaybackItem_ReplaceAll( vector, 2, array );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_change( 1, CollectionChange_Reset, 0 );
    check_items( vector, items, "41" );
    hr = IVector_MediaPlaybackItem_Clear( vector );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_change( 1, CollectionChange_Reset, 0 );
    hr = IVector_MediaPlaybackItem_Clear( vector );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_change( 0, 0, 0 );
    hr = IVector_MediaPlaybackItem_RemoveAtEnd( vector );
    ok( hr == E_BOUNDS, "got hr %#lx.\n", hr );
    hr = IVector_MediaPlaybackItem_ReplaceAll( vector, 0, array );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_change( 1, CollectionChange_Reset, 0 );

    hr = IObservableVector_MediaPlaybackItem_remove_VectorChanged( observable, token );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IVector_MediaPlaybackItem_Append( vector, items[0] );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_change( 0, 0, 0 );

    /* an order with other items. The last thing asked of this one: Windows' shuffled order cannot be read after it */
    hr = IMediaPlaybackList2_SetShuffledItems( list2, other_iterable );
    ok( hr == MF_E_INVALIDREQUEST, "got hr %#lx.\n", hr );
    IIterable_MediaPlaybackItem_Release( other_iterable );
    IVector_MediaPlaybackItem_Release( other_vector );
    ref = IMediaPlaybackList_Release( other );
    ok( !ref || broken( ref > 0 ) /* another thread of Windows still has one, at times */, "got ref %ld.\n", ref );
    IActivationFactory_Release( factory );

    IIterable_MediaPlaybackItem_Release( iterable );
    IVector_MediaPlaybackItem_Release( vector );
    IObservableVector_MediaPlaybackItem_Release( observable );
    IMediaPlaybackList3_Release( list3 );
    IMediaPlaybackList2_Release( list2 );
    ref = IMediaPlaybackList_Release( list );
    ok( !ref || broken( ref > 0 ) /* another thread of Windows still has one, at times */, "got ref %ld.\n", ref );
    for (i = 0; i < 5; i++)
    {
        ref = IMediaPlaybackItem_Release( items[i] );
        ok( !ref || broken( ref > 0 ) /* another thread of Windows still has one, at times */, "item %u: got ref %ld.\n", i, ref );
    }
}

/* The events come from another thread, one after the other. Each one leaves a letter, and what came with it. */
struct player_handler
{
    ITypedEventHandler_MediaPlayer_IInspectable ITypedEventHandler_MediaPlayer_IInspectable_iface;
    char letter;
};

static CRITICAL_SECTION events_cs;
static HANDLE events_changed;
static char events[32];
static unsigned int events_count;
static DWORD events_test_thread;
static IMediaPlayer *events_player;
static void *events_session; /* the sender for small letters */
static MediaPlayerState events_state;
static MediaPlayerError events_error;
static HRESULT events_extended;
static double events_rate;

static HRESULT WINAPI player_handler_QueryInterface( ITypedEventHandler_MediaPlayer_IInspectable *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_ITypedEventHandler_MediaPlayer_IInspectable ) ||
        IsEqualGUID( iid, &IID_ITypedEventHandler_MediaPlaybackSession_IInspectable ) ||
        IsEqualGUID( iid, &IID_ITypedEventHandler_MediaPlayer_MediaPlayerFailedEventArgs ) ||
        IsEqualGUID( iid, &IID_ITypedEventHandler_MediaPlayer_MediaPlayerRateChangedEventArgs ))
    {
        *out = iface;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI player_handler_AddRef( ITypedEventHandler_MediaPlayer_IInspectable *iface )
{
    return 2;
}

static ULONG WINAPI player_handler_Release( ITypedEventHandler_MediaPlayer_IInspectable *iface )
{
    return 1;
}

static HRESULT WINAPI player_handler_Invoke( ITypedEventHandler_MediaPlayer_IInspectable *iface, IMediaPlayer *sender, IInspectable *args )
{
    struct player_handler *impl = CONTAINING_RECORD( iface, struct player_handler, ITypedEventHandler_MediaPlayer_IInspectable_iface );
    IMediaPlayerRateChangedEventArgs *rate;
    IMediaPlayerFailedEventArgs *failed;
    HSTRING message;
    HRESULT hr;

    EnterCriticalSection( &events_cs );
    ok( GetCurrentThreadId() != events_test_thread, "%c: called on the thread of the change.\n", impl->letter );
    ok( sender == (impl->letter >= 'a' ? events_session : events_player), "%c: got sender %p.\n", impl->letter, sender );
    switch (impl->letter)
    {
    case 'S':
        hr = IMediaPlayer_get_CurrentState( sender, &events_state );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        break;
    case 'R':
    case 'r':
        hr = IInspectable_QueryInterface( args, &IID_IMediaPlayerRateChangedEventArgs, (void **)&rate );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = IMediaPlayerRateChangedEventArgs_get_NewRate( rate, &events_rate );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        IMediaPlayerRateChangedEventArgs_Release( rate );
        break;
    case 'F':
        hr = IInspectable_QueryInterface( args, &IID_IMediaPlayerFailedEventArgs, (void **)&failed );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = IMediaPlayerFailedEventArgs_get_Error( failed, &events_error );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = IMediaPlayerFailedEventArgs_get_ExtendedErrorCode( failed, &events_extended );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        message = (HSTRING)0xdeadbeef;
        hr = IMediaPlayerFailedEventArgs_get_ErrorMessage( failed, &message );
        ok( hr == S_OK && WindowsIsStringEmpty( message ), "got hr %#lx, %s.\n", hr, debugstr_hstring( message ) );
        WindowsDeleteString( message );
        IMediaPlayerFailedEventArgs_Release( failed );
        break;
    default:
        ok( !args, "%c: got args %p.\n", impl->letter, args );
        break;
    }
    if (events_count < ARRAY_SIZE(events) - 1) events[events_count++] = impl->letter;
    LeaveCriticalSection( &events_cs );
    SetEvent( events_changed );
    return S_OK;
}

static const ITypedEventHandler_MediaPlayer_IInspectableVtbl player_handler_vtbl =
{
    player_handler_QueryInterface, player_handler_AddRef, player_handler_Release, player_handler_Invoke,
};

static struct player_handler volume_handler = { {&player_handler_vtbl}, 'V' }, state_handler = { {&player_handler_vtbl}, 'S' },
                             rate_handler = { {&player_handler_vtbl}, 'R' }, failed_handler = { {&player_handler_vtbl}, 'F' },
                             muted_handler = { {&player_handler_vtbl}, 'M' }, source_handler = { {&player_handler_vtbl}, 'O' },
                             session_state_handler = { {&player_handler_vtbl}, 's' }, session_rate_handler = { {&player_handler_vtbl}, 'r' },
                             session_position_handler = { {&player_handler_vtbl}, 'p' };

/* waits for these events, and for a moment whether there are more */
#define check_events( a ) check_events_( __LINE__, a )
static void check_events_( unsigned int line, const char *expect )
{
    unsigned int count = 0;

    while (count < strlen( expect ) && !WaitForSingleObject( events_changed, 5000 ))
    {
        EnterCriticalSection( &events_cs );
        count = events_count;
        LeaveCriticalSection( &events_cs );
    }
    Sleep( 50 );
    EnterCriticalSection( &events_cs );
    ok_(__FILE__, line)( !strcmp( events, expect ), "got events %s, expected %s.\n", debugstr_a( events ), debugstr_a( expect ) );
    memset( events, 0, sizeof(events) );
    events_count = 0;
    ResetEvent( events_changed );
    LeaveCriticalSection( &events_cs );
}

static void test_MediaPlayer_settings(void)
{
    static const struct { double value, expect; const char *events; } rates[] =
    {
        {1.0, 1.0, ""}, {0.01, 0.125, "R"}, {0.1, 0.125, ""}, {0.25, 0.25, "R"}, {100.0, 8.0, "R"}, {9.0, 8.0, ""},
        {-2.0, -2.0, "R"}, {-100.0, -8.0, "R"}, {-0.01, -0.125, "R"}, {0.0, 0.0, "R"}, {2.0, 2.0, "R"},
    };
    ITypedEventHandler_MediaPlayer_IInspectable *handler = &volume_handler.ITypedEventHandler_MediaPlayer_IInspectable_iface;
    IIterable_PlaybackMediaMarker *iterable;
    IIterator_PlaybackMediaMarker *iterator;
    IPlaybackMediaMarkerSequence *markers;
    ISystemMediaTransportControls *controls;
    IWeakReferenceSource *weak_source;
    MediaPlayerAudioDeviceType device;
    MediaPlayerAudioCategory category;
    EventRegistrationToken token;
    IUriRuntimeClassFactory *uris;
    IWeakReference *weak_ref;
    IInspectable *inspectable;
    IActivationFactory *factory;
    MediaPlayerState state;
    IMediaPlayer2 *player2;
    IUriRuntimeClass *uri;
    IClosable *closable;
    IMediaPlayer *player;
    TimeSpan time;
    double value;
    UINT32 size;
    boolean flag;
    HSTRING str;
    HRESULT hr;
    LONG ref;
    int i;

    hr = get_factory( L"Windows.Media.Playback.MediaPlayer", &IID_IActivationFactory, (void **)&factory );
    ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ), "got hr %#lx.\n", hr );
    if (hr != S_OK) return;
    hr = IActivationFactory_ActivateInstance( factory, &inspectable );
    ok( hr == S_OK || broken( hr == E_NOTIMPL ), "got hr %#lx.\n", hr );
    IActivationFactory_Release( factory );
    if (hr != S_OK) return;
    hr = IInspectable_QueryInterface( inspectable, &IID_IMediaPlayer, (void **)&player );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IInspectable_Release( inspectable );
    hr = IMediaPlayer_QueryInterface( player, &IID_IMediaPlayer2, (void **)&player2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlayer_QueryInterface( player, &IID_IClosable, (void **)&closable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlayer_QueryInterface( player, &IID_IWeakReferenceSource, (void **)&weak_source );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IWeakReferenceSource_GetWeakReference( weak_source, &weak_ref );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IWeakReferenceSource_Release( weak_source );

    InitializeCriticalSection( &events_cs );
    events_changed = CreateEventW( NULL, FALSE, FALSE, NULL );
    events_test_thread = GetCurrentThreadId();
    events_player = player;
    hr = IMediaPlayer_add_VolumeChanged( player, handler, &token );
    ok( hr == S_OK && token.value, "got hr %#lx, %#I64x.\n", hr, token.value );
    hr = IMediaPlayer_add_CurrentStateChanged( player, &state_handler.ITypedEventHandler_MediaPlayer_IInspectable_iface, &token );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlayer_add_MediaPlayerRateChanged( player, (void *)&rate_handler.ITypedEventHandler_MediaPlayer_IInspectable_iface, &token );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlayer_add_MediaFailed( player, (void *)&failed_handler.ITypedEventHandler_MediaPlayer_IInspectable_iface, &token );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlayer_add_VolumeChanged( player, NULL, &token );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );

    /* a new one, without a source */
#define check_flag( name, expect ) \
    flag = 2; \
    hr = IMediaPlayer_get_##name( player, &flag ); \
    ok( hr == S_OK && flag == expect, "got hr %#lx, %d.\n", hr, flag );
    check_flag( AutoPlay, FALSE );
    check_flag( CanSeek, TRUE );
    check_flag( CanPause, TRUE );
    check_flag( IsLoopingEnabled, FALSE );
    check_flag( IsMuted, FALSE );
    hr = IMediaPlayer_get_IsProtected( player, &flag );
    ok( hr == E_FAIL, "got hr %#lx.\n", hr );
    time.Duration = -1;
    hr = IMediaPlayer_get_NaturalDuration( player, &time );
    ok( hr == S_OK && !time.Duration, "got hr %#lx, %I64d.\n", hr, time.Duration );
    time.Duration = -1;
    hr = IMediaPlayer_get_Position( player, &time );
    ok( hr == S_OK && !time.Duration, "got hr %#lx, %I64d.\n", hr, time.Duration );
    hr = IMediaPlayer_get_BufferingProgress( player, &value );
    ok( hr == S_OK && value == 1.0, "got hr %#lx, %f.\n", hr, value );
    hr = IMediaPlayer_get_PlaybackRate( player, &value );
    ok( hr == S_OK && value == 1.0, "got hr %#lx, %f.\n", hr, value );
    hr = IMediaPlayer_get_Volume( player, &value );
    ok( hr == S_OK && value == 1.0, "got hr %#lx, %f.\n", hr, value );
    hr = IMediaPlayer_get_CurrentState( player, &state );
    ok( hr == S_OK && state == MediaPlayerState_Closed, "got hr %#lx, %d.\n", hr, state );
    hr = IMediaPlayer2_get_AudioCategory( player2, &category );
    ok( hr == S_OK && category == MediaPlayerAudioCategory_Media, "got hr %#lx, %d.\n", hr, category );
    hr = IMediaPlayer2_get_AudioDeviceType( player2, &device );
    ok( hr == S_OK && device == MediaPlayerAudioDeviceType_Multimedia, "got hr %#lx, %d.\n", hr, device );
    hr = IMediaPlayer_get_PlaybackMediaMarkers( player, &markers );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IPlaybackMediaMarkerSequence_get_Size( markers, &size );
    ok( hr == S_OK && !size, "got hr %#lx, %u.\n", hr, size );
    hr = IPlaybackMediaMarkerSequence_QueryInterface( markers, &IID_IIterable_PlaybackMediaMarker, (void **)&iterable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IIterable_PlaybackMediaMarker_First( iterable, &iterator );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    flag = 2;
    hr = IIterator_PlaybackMediaMarker_get_HasCurrent( iterator, &flag );
    ok( hr == S_OK && !flag, "got hr %#lx, %d.\n", hr, flag );
    hr = IIterator_PlaybackMediaMarker_MoveNext( iterator, &flag );
    ok( hr == E_BOUNDS, "got hr %#lx.\n", hr );
    IIterator_PlaybackMediaMarker_Release( iterator );
    IIterable_PlaybackMediaMarker_Release( iterable );
    IPlaybackMediaMarkerSequence_Release( markers );
    check_events( "" );

    for (i = -1; i < 14; i++)
    {
        BOOL valid = !i || (i >= 3 && i <= 11);

        winetest_push_context( "category %d", i );
        hr = IMediaPlayer2_put_AudioCategory( player2, i );
        ok( hr == (valid ? S_OK : E_INVALIDARG), "got hr %#lx.\n", hr );
        hr = IMediaPlayer2_get_AudioCategory( player2, &category );
        ok( hr == S_OK && (category == i) == valid, "got hr %#lx, %d.\n", hr, category );
        winetest_pop_context();
    }
    hr = IMediaPlayer2_put_AudioDeviceType( player2, 99 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlayer2_get_AudioDeviceType( player2, &device );
    ok( hr == S_OK && device == 99, "got hr %#lx, %d.\n", hr, device );
    hr = IMediaPlayer_put_AutoPlay( player, TRUE );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_flag( AutoPlay, TRUE );
    hr = IMediaPlayer_put_IsLoopingEnabled( player, TRUE );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_flag( IsLoopingEnabled, TRUE );

    /* the volume is there at once, the event only if it is another one */
    hr = IMediaPlayer_put_Volume( player, 0.5 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlayer_get_Volume( player, &value );
    ok( hr == S_OK && value == 0.5, "got hr %#lx, %f.\n", hr, value );
    check_events( "V" );
    hr = IMediaPlayer_put_Volume( player, 0.5 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_events( "" );
    hr = IMediaPlayer_put_Volume( player, 1.5 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_events( "F" );
    ok( events_error == MediaPlayerError_Unknown && events_extended == 0x80700001, "got %d, %#lx.\n", events_error, events_extended );
    hr = IMediaPlayer_get_Volume( player, &value );
    ok( hr == S_OK && value == 0.5, "got hr %#lx, %f.\n", hr, value );
    hr = IMediaPlayer_put_IsMuted( player, TRUE );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_flag( IsMuted, TRUE );
    check_events( "V" );
    hr = IMediaPlayer_put_IsMuted( player, TRUE );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_events( "" );

    for (i = 0; i < ARRAY_SIZE(rates); i++)
    {
        winetest_push_context( "rate %f", rates[i].value );
        hr = IMediaPlayer_put_PlaybackRate( player, rates[i].value );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = IMediaPlayer_get_PlaybackRate( player, &value );
        ok( hr == S_OK && value == rates[i].expect, "got hr %#lx, %f.\n", hr, value );
        check_events( rates[i].events );
        if (rates[i].events[0]) ok( events_rate == rates[i].expect, "got %f.\n", events_rate );
        winetest_pop_context();
    }
    time.Duration = 50000000;
    hr = IMediaPlayer_put_Position( player, time );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    time.Duration = 0;
    hr = IMediaPlayer_get_Position( player, &time );
    ok( hr == S_OK && time.Duration == 50000000, "got hr %#lx, %I64d.\n", hr, time.Duration );
    time.Duration = -10000000;
    hr = IMediaPlayer_put_Position( player, time );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlayer_get_Position( player, &time );
    ok( hr == S_OK && !time.Duration, "got hr %#lx, %I64d.\n", hr, time.Duration );

    /* both take the rate back to 1, and there is nothing to pause before Play(), which starts nothing without a source */
    hr = IMediaPlayer_Pause( player );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_events( "R" );
    hr = IMediaPlayer_put_PlaybackRate( player, 2.0 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_events( "R" );
    hr = IMediaPlayer_Play( player );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_events( "R" );
    ok( events_rate == 1.0, "got %f.\n", events_rate );
    hr = IMediaPlayer_get_CurrentState( player, &state );
    ok( hr == S_OK && state == MediaPlayerState_Closed, "got hr %#lx, %d.\n", hr, state );
    hr = IMediaPlayer_put_PlaybackRate( player, 2.0 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_events( "R" );

    /* a source that is not there: the rate again, then opening, closed, failed */
    hr = get_factory( L"Windows.Foundation.Uri", &IID_IUriRuntimeClassFactory, (void **)&uris );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WindowsCreateString( L"file:///C:/none-at-all.wav", 26, &str );
    hr = IUriRuntimeClassFactory_CreateUri( uris, str, &uri );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WindowsDeleteString( str );
    IUriRuntimeClassFactory_Release( uris );
    hr = IMediaPlayer_SetUriSource( player, uri );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_events( "RSSF" );
    ok( events_rate == 1.0, "got %f.\n", events_rate );
    ok( events_state == MediaPlayerState_Closed, "got %d.\n", events_state );
    ok( events_error == MediaPlayerError_SourceNotSupported, "got %d.\n", events_error );
    ok( events_extended == HRESULT_FROM_WIN32( ERROR_FILE_NOT_FOUND ), "got %#lx.\n", events_extended );
    hr = IMediaPlayer_put_PlaybackRate( player, 2.0 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_events( "R" );
    /* with that one Play() does not even do that */
    hr = IMediaPlayer_Play( player );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_events( "" );
    hr = IMediaPlayer_get_PlaybackRate( player, &value );
    ok( hr == S_OK && value == 2.0, "got hr %#lx, %f.\n", hr, value );
    hr = IMediaPlayer_put_PlaybackRate( player, 1.0 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_events( "R" );

    /* another source right after it: one failure, for the second. No handler gets further than its first line until then */
    EnterCriticalSection( &events_cs );
    hr = IMediaPlayer_SetUriSource( player, uri );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlayer_SetUriSource( player, uri );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    LeaveCriticalSection( &events_cs );
    check_events( "SSF" );

    /* a source forgets the Play() for the one before */
    hr = IMediaPlayer_Play( player );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlayer_put_PlaybackRate( player, 2.0 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_events( "R" );
    hr = IMediaPlayer_SetUriSource( player, uri );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_events( "RSSF" );
    hr = IMediaPlayer_Pause( player );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_events( "" );
    hr = IMediaPlayer_get_CurrentState( player, &state );
    ok( hr == S_OK && state == MediaPlayerState_Closed, "got hr %#lx, %d.\n", hr, state );
    hr = IMediaPlayer_put_PlaybackRate( player, 2.0 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_events( "R" );
    hr = IMediaPlayer_SetUriSource( player, NULL );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_events( "R" );
    hr = IMediaPlayer_Play( player );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlayer_put_PlaybackRate( player, 2.0 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_events( "R" );
    hr = IMediaPlayer_Pause( player );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_events( "SR" );
    ok( events_state == MediaPlayerState_Paused, "got %d.\n", events_state );
    hr = IMediaPlayer_Pause( player );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_events( "" );

    /* but not the one that came when there was none */
    hr = IMediaPlayer_SetUriSource( player, NULL );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlayer_Play( player );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_events( "" );
    hr = IMediaPlayer_SetUriSource( player, uri );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_events( "SSF" );
    hr = IMediaPlayer_Pause( player );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_events( "S" );
    ok( events_state == MediaPlayerState_Paused, "got %d.\n", events_state );

    /* no failure when there is no source any more; whether Opening has been seen depends on the time */
    EnterCriticalSection( &events_cs );
    hr = IMediaPlayer_SetUriSource( player, uri );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlayer_SetUriSource( player, NULL );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    LeaveCriticalSection( &events_cs );
    Sleep( 300 );
    EnterCriticalSection( &events_cs );
    ok( !events[0] || !strcmp( events, "SS" ) || broken( !strcmp( events, "S" ) ) /* Windows can stay at Opening */, "got events %s.\n", debugstr_a( events ) );
    memset( events, 0, sizeof(events) );
    events_count = 0;
    ResetEvent( events_changed );
    LeaveCriticalSection( &events_cs );
    hr = IMediaPlayer_get_CurrentState( player, &state );
    ok( hr == S_OK && (state == MediaPlayerState_Closed || state == MediaPlayerState_Paused || broken( state == MediaPlayerState_Opening )),
        "got hr %#lx, %d.\n", hr, state );
    IUriRuntimeClass_Release( uri );

    /* closed */
    hr = IClosable_Close( closable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IClosable_Close( closable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlayer_get_Volume( player, &value );
    ok( hr == E_ABORT, "got hr %#lx.\n", hr );
    hr = IMediaPlayer_put_Volume( player, 0.2 );
    ok( hr == E_ABORT, "got hr %#lx.\n", hr );
    hr = IMediaPlayer_put_AutoPlay( player, TRUE );
    ok( hr == E_ABORT, "got hr %#lx.\n", hr );
    hr = IMediaPlayer_get_CanSeek( player, &flag );
    ok( hr == E_ABORT, "got hr %#lx.\n", hr );
    hr = IMediaPlayer_Play( player );
    ok( hr == E_ABORT, "got hr %#lx.\n", hr );
    hr = IMediaPlayer_Pause( player );
    ok( hr == E_ABORT, "got hr %#lx.\n", hr );
    hr = IMediaPlayer2_put_AudioCategory( player2, MediaPlayerAudioCategory_Media );
    ok( hr == E_ABORT, "got hr %#lx.\n", hr );
    controls = (void *)0xdeadbeef;
    hr = IMediaPlayer2_get_SystemMediaTransportControls( player2, &controls );
    ok( hr == S_OK && !controls, "got hr %#lx, %p.\n", hr, controls );
    check_events( "" );

    IClosable_Release( closable );
    IMediaPlayer2_Release( player2 );
    ref = IMediaPlayer_Release( player );
    ok( !ref, "got ref %ld.\n", ref );
    inspectable = (void *)0xdeadbeef;
    hr = IWeakReference_Resolve( weak_ref, &IID_IMediaPlayer, &inspectable );
    ok( hr == S_OK && !inspectable, "got hr %#lx, %p.\n", hr, inspectable );
    IWeakReference_Release( weak_ref );
    CloseHandle( events_changed );
    DeleteCriticalSection( &events_cs );
}

static unsigned int enabled_count;

struct enabled_handler
{
    ITypedEventHandler_MediaPlaybackCommandManagerCommandBehavior_IInspectable ITypedEventHandler_MediaPlaybackCommandManagerCommandBehavior_IInspectable_iface;
};

static HRESULT WINAPI enabled_handler_QueryInterface( ITypedEventHandler_MediaPlaybackCommandManagerCommandBehavior_IInspectable *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_ITypedEventHandler_MediaPlaybackCommandManagerCommandBehavior_IInspectable ))
    {
        *out = iface;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI enabled_handler_AddRef( ITypedEventHandler_MediaPlaybackCommandManagerCommandBehavior_IInspectable *iface )
{
    return 2;
}

static ULONG WINAPI enabled_handler_Release( ITypedEventHandler_MediaPlaybackCommandManagerCommandBehavior_IInspectable *iface )
{
    return 1;
}

static HRESULT WINAPI enabled_handler_Invoke( ITypedEventHandler_MediaPlaybackCommandManagerCommandBehavior_IInspectable *iface,
                                              IMediaPlaybackCommandManagerCommandBehavior *sender, IInspectable *args )
{
    ok( !!sender && !args, "got %p, %p.\n", sender, args );
    enabled_count++;
    return S_OK;
}

static const ITypedEventHandler_MediaPlaybackCommandManagerCommandBehavior_IInspectableVtbl enabled_handler_vtbl =
{
    enabled_handler_QueryInterface, enabled_handler_AddRef, enabled_handler_Release, enabled_handler_Invoke,
};

static struct enabled_handler enabled_handler = { {&enabled_handler_vtbl} };

static void test_PlaybackSession(void)
{
    static HRESULT (WINAPI * const *behavior_getters)( IMediaPlaybackCommandManager *, IMediaPlaybackCommandManagerCommandBehavior ** );
    IMediaPlaybackSessionOutputDegradationPolicyState *degradation;
    IMediaPlaybackCommandManagerCommandBehavior *behavior, *behavior2;
    MediaPlaybackSessionVideoConstrictionReason reason;
    IMediaPlaybackSphericalVideoProjection *projection;
    IMediaPlaybackCommandManager *manager, *manager2;
    IMediaPlaybackSource *source, *source2;
    IMediaPlaybackSession *session, *session2_same;
    IVectorView_MediaTimeRange *ranges;
    IIterable_MediaTimeRange *iterable;
    IIterator_MediaTimeRange *iterator;
    StereoscopicVideoRenderMode stereo;
    IMediaPlaybackSession2 *session2;
    IMediaPlaybackSession3 *session3;
    IMediaPlayerSource2 *source_iface;
    MediaCommandEnablingRule rule;
    IUriRuntimeClassFactory *uris;
    EventRegistrationToken token;
    IInspectable *inspectable;
    IActivationFactory *factory;
    MediaPlaybackState state;
    IDeviceInformation *device;
    IMediaBreakManager *breaks;
    MediaRotation rotation;
    IMediaPlayer *player, *player_same;
    IMediaPlayer3 *player3;
    IUriRuntimeClass *uri;
    IMediaBreak *current;
    IClosable *closable;
    TimeSpan time;
    double value;
    UINT32 size;
    boolean flag;
    Rect rect;
    HSTRING str;
    HRESULT hr;
    LONG ref;
    int i;

    hr = get_factory( L"Windows.Media.Playback.MediaPlayer", &IID_IActivationFactory, (void **)&factory );
    if (hr != S_OK) return;
    hr = IActivationFactory_ActivateInstance( factory, &inspectable );
    ok( hr == S_OK || broken( hr == E_NOTIMPL ), "got hr %#lx.\n", hr );
    IActivationFactory_Release( factory );
    if (hr != S_OK) return;
    hr = IInspectable_QueryInterface( inspectable, &IID_IMediaPlayer, (void **)&player );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IInspectable_Release( inspectable );
    hr = IMediaPlayer_QueryInterface( player, &IID_IMediaPlayer3, (void **)&player3 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlayer_QueryInterface( player, &IID_IMediaPlayerSource2, (void **)&source_iface );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlayer_QueryInterface( player, &IID_IClosable, (void **)&closable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_interface( player, &IID_IMediaPlayerSource, TRUE );

    /* one session, and it belongs to the player */
    hr = IMediaPlayer3_get_PlaybackSession( player3, &session );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlayer3_get_PlaybackSession( player3, &session2_same );
    ok( hr == S_OK && session == session2_same, "got hr %#lx, %p, %p.\n", hr, session, session2_same );
    IMediaPlaybackSession_Release( session2_same );
    hr = IMediaPlaybackSession_get_MediaPlayer( session, &player_same );
    ok( hr == S_OK && player == player_same, "got hr %#lx, %p, %p.\n", hr, player, player_same );
    IMediaPlayer_Release( player_same );
    hr = IMediaPlaybackSession_QueryInterface( session, &IID_IMediaPlaybackSession2, (void **)&session2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackSession_QueryInterface( session, &IID_IMediaPlaybackSession3, (void **)&session3 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_interface( session, &IID_IAgileObject, TRUE );
    check_interface( session, &IID_IWeakReferenceSource, TRUE );

    /* without a source */
    hr = IMediaPlaybackSession_get_PlaybackState( session, &state );
    ok( hr == S_OK && state == MediaPlaybackState_None, "got hr %#lx, %d.\n", hr, state );
    hr = IMediaPlaybackSession_get_DownloadProgress( session, &value );
    ok( hr == S_OK && value == -1.0, "got hr %#lx, %f.\n", hr, value );
    hr = IMediaPlaybackSession_get_BufferingProgress( session, &value );
    ok( hr == S_OK && value == 1.0, "got hr %#lx, %f.\n", hr, value );
    hr = IMediaPlaybackSession_get_NaturalVideoWidth( session, &size );
    ok( hr == S_OK && !size, "got hr %#lx, %u.\n", hr, size );
    hr = IMediaPlaybackSession_get_IsProtected( session, &flag );
    ok( hr == E_FAIL, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackSession_get_NormalizedSourceRect( session, &rect );
    ok( hr == S_OK && !rect.X && !rect.Y && rect.Width == 1.0f && rect.Height == 1.0f, "got hr %#lx, %f %f %f %f.\n",
        hr, rect.X, rect.Y, rect.Width, rect.Height );
    rect.Width = 0.5f;
    hr = IMediaPlaybackSession_put_NormalizedSourceRect( session, rect );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    rect.Width = 2.0f;
    hr = IMediaPlaybackSession_put_NormalizedSourceRect( session, rect );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackSession_get_NormalizedSourceRect( session, &rect );
    ok( hr == S_OK && rect.Width == 0.5f, "got hr %#lx, %f.\n", hr, rect.Width );
    flag = 2;
    hr = IMediaPlaybackSession2_IsSupportedPlaybackRateRange( session2, 1.0, 2.0, &flag );
    ok( hr == S_OK && !flag, "got hr %#lx, %d.\n", hr, flag );
    hr = IMediaPlaybackSession2_put_IsMirroring( session2, TRUE );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackSession2_get_IsMirroring( session2, &flag );
    ok( hr == S_OK && flag == TRUE, "got hr %#lx, %d.\n", hr, flag );
    hr = IMediaPlaybackSession2_GetBufferedRanges( session2, &ranges );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IVectorView_MediaTimeRange_get_Size( ranges, &size );
    ok( hr == S_OK && !size, "got hr %#lx, %u.\n", hr, size );
    hr = IVectorView_MediaTimeRange_QueryInterface( ranges, &IID_IIterable_MediaTimeRange, (void **)&iterable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IIterable_MediaTimeRange_First( iterable, &iterator );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    flag = 2;
    hr = IIterator_MediaTimeRange_get_HasCurrent( iterator, &flag );
    ok( hr == S_OK && !flag, "got hr %#lx, %d.\n", hr, flag );
    IIterator_MediaTimeRange_Release( iterator );
    IIterable_MediaTimeRange_Release( iterable );
    ref = IVectorView_MediaTimeRange_Release( ranges );
    ok( !ref, "got ref %ld.\n", ref );
    hr = IMediaPlaybackSession2_get_SphericalVideoProjection( session2, &projection );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackSphericalVideoProjection_put_IsEnabled( projection, TRUE );
    ok( hr == MF_E_INVALIDREQUEST, "got hr %#lx.\n", hr );
    IMediaPlaybackSphericalVideoProjection_Release( projection );
    hr = IMediaPlaybackSession3_put_PlaybackRotation( session3, MediaRotation_Clockwise90Degrees );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackSession3_get_PlaybackRotation( session3, &rotation );
    ok( hr == S_OK && rotation == MediaRotation_Clockwise90Degrees, "got hr %#lx, %d.\n", hr, rotation );
    hr = IMediaPlaybackSession3_put_PlaybackRotation( session3, 9 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackSession3_get_PlaybackRotation( session3, &rotation );
    ok( hr == S_OK && rotation == MediaRotation_None, "got hr %#lx, %d.\n", hr, rotation );
    hr = IMediaPlaybackSession3_GetOutputDegradationPolicyState( session3, &degradation );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackSessionOutputDegradationPolicyState_get_VideoConstrictionReason( degradation, &reason );
    ok( hr == S_OK && reason == MediaPlaybackSessionVideoConstrictionReason_None, "got hr %#lx, %d.\n", hr, reason );
    IMediaPlaybackSessionOutputDegradationPolicyState_Release( degradation );

    /* the rest of the player */
    hr = IMediaPlayer3_get_AudioBalance( player3, &value );
    ok( hr == S_OK && !value, "got hr %#lx, %f.\n", hr, value );
    hr = IMediaPlayer3_put_AudioBalance( player3, -1.0 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlayer3_put_AudioBalance( player3, 1.5 );
    ok( hr == 0x80700001, "got hr %#lx.\n", hr );
    hr = IMediaPlayer3_get_AudioBalance( player3, &value );
    ok( hr == S_OK && value == -1.0, "got hr %#lx, %f.\n", hr, value );
    hr = IMediaPlayer3_put_StereoscopicVideoRenderMode( player3, 9 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlayer3_get_StereoscopicVideoRenderMode( player3, &stereo );
    ok( hr == S_OK && stereo == 9, "got hr %#lx, %d.\n", hr, stereo );
    hr = IMediaPlayer3_put_RealTimePlayback( player3, TRUE );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlayer3_get_RealTimePlayback( player3, &flag );
    ok( hr == S_OK && flag == TRUE, "got hr %#lx, %d.\n", hr, flag );
    device = (void *)0xdeadbeef;
    hr = IMediaPlayer3_get_AudioDevice( player3, &device );
    ok( hr == S_OK && !device, "got hr %#lx, %p.\n", hr, device );
    hr = IMediaPlayer3_put_AudioDevice( player3, NULL );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    inspectable = (void *)0xdeadbeef;
    hr = IMediaPlayer3_get_TimelineController( player3, &inspectable );
    ok( hr == S_OK && !inspectable, "got hr %#lx, %p.\n", hr, inspectable );
    hr = IMediaPlayer3_StepForwardOneFrame( player3 );
    ok( hr == E_FAIL, "got hr %#lx.\n", hr );

    /* the managers */
    hr = IMediaPlayer3_get_BreakManager( player3, &breaks );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    current = (void *)0xdeadbeef;
    hr = IMediaBreakManager_get_CurrentBreak( breaks, &current );
    ok( hr == S_OK && !current, "got hr %#lx, %p.\n", hr, current );
    hr = IMediaBreakManager_SkipCurrentBreak( breaks );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlayer3_get_CommandManager( player3, &manager );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlayer3_get_CommandManager( player3, &manager2 );
    ok( hr == S_OK && manager == manager2, "got hr %#lx, %p, %p.\n", hr, manager, manager2 );
    IMediaPlaybackCommandManager_Release( manager2 );
    hr = IMediaPlaybackCommandManager_get_IsEnabled( manager, &flag );
    ok( hr == S_OK && flag == TRUE, "got hr %#lx, %d.\n", hr, flag );
    hr = IMediaPlaybackCommandManager_get_MediaPlayer( manager, &player_same );
    ok( hr == S_OK && player == player_same, "got hr %#lx, %p, %p.\n", hr, player, player_same );
    IMediaPlayer_Release( player_same );
    behavior_getters = (void *)&manager->lpVtbl->get_PlayBehavior;
    for (i = 0; i < 10; i++)
    {
        winetest_push_context( "command %d", i );
        hr = behavior_getters[i]( manager, &behavior );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = behavior_getters[i]( manager, &behavior2 );
        ok( hr == S_OK && behavior == behavior2, "got hr %#lx, %p, %p.\n", hr, behavior, behavior2 );
        IMediaPlaybackCommandManagerCommandBehavior_Release( behavior2 );
        hr = IMediaPlaybackCommandManagerCommandBehavior_get_EnablingRule( behavior, &rule );
        ok( hr == S_OK && rule == MediaCommandEnablingRule_Auto, "got hr %#lx, %d.\n", hr, rule );
        hr = IMediaPlaybackCommandManagerCommandBehavior_put_EnablingRule( behavior, MediaCommandEnablingRule_Always );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = IMediaPlaybackCommandManagerCommandBehavior_get_IsEnabled( behavior, &flag );
        ok( hr == S_OK && flag == TRUE, "got hr %#lx, %d.\n", hr, flag );
        hr = IMediaPlaybackCommandManagerCommandBehavior_put_EnablingRule( behavior, MediaCommandEnablingRule_Auto );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        flag = 2;
        hr = IMediaPlaybackCommandManagerCommandBehavior_get_IsEnabled( behavior, &flag );
        /* pause, repeat and position */
        ok( hr == S_OK && flag == (i == 1 || i == 7 || i == 8), "got hr %#lx, %d.\n", hr, flag );
        hr = IMediaPlaybackCommandManagerCommandBehavior_get_CommandManager( behavior, &manager2 );
        ok( hr == S_OK && manager == manager2, "got hr %#lx, %p, %p.\n", hr, manager, manager2 );
        IMediaPlaybackCommandManager_Release( manager2 );
        if (i < 9) IMediaPlaybackCommandManagerCommandBehavior_Release( behavior );
        winetest_pop_context();
    }

    /* a rule counts from when the manager is on again; the event comes at once */
    hr = IMediaPlaybackCommandManagerCommandBehavior_add_IsEnabledChanged( behavior, &enabled_handler.ITypedEventHandler_MediaPlaybackCommandManagerCommandBehavior_IInspectable_iface, &token );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackCommandManager_put_IsEnabled( manager, FALSE );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackCommandManagerCommandBehavior_put_EnablingRule( behavior, MediaCommandEnablingRule_Always );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackCommandManagerCommandBehavior_get_IsEnabled( behavior, &flag );
    ok( hr == S_OK && !flag, "got hr %#lx, %d.\n", hr, flag );
    ok( !enabled_count, "got %u events.\n", enabled_count );
    hr = IMediaPlaybackCommandManager_put_IsEnabled( manager, TRUE );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( enabled_count == 1, "got %u events.\n", enabled_count );
    hr = IMediaPlaybackCommandManagerCommandBehavior_get_IsEnabled( behavior, &flag );
    ok( hr == S_OK && flag == TRUE, "got hr %#lx, %d.\n", hr, flag );
    hr = IMediaPlaybackCommandManagerCommandBehavior_put_EnablingRule( behavior, MediaCommandEnablingRule_Always );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( enabled_count == 1, "got %u events.\n", enabled_count );
    hr = IMediaPlaybackCommandManager_put_IsEnabled( manager, FALSE );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackCommandManagerCommandBehavior_get_IsEnabled( behavior, &flag );
    ok( hr == S_OK && flag == TRUE, "got hr %#lx, %d.\n", hr, flag );
    hr = IMediaPlaybackCommandManager_put_IsEnabled( manager, TRUE );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    /* the events, small letters for those of the session */
    InitializeCriticalSection( &events_cs );
    events_changed = CreateEventW( NULL, FALSE, FALSE, NULL );
    events_test_thread = GetCurrentThreadId();
    events_player = player;
    events_session = session;
    IMediaPlayer_add_VolumeChanged( player, &volume_handler.ITypedEventHandler_MediaPlayer_IInspectable_iface, &token );
    IMediaPlayer_add_CurrentStateChanged( player, &state_handler.ITypedEventHandler_MediaPlayer_IInspectable_iface, &token );
    IMediaPlayer_add_MediaPlayerRateChanged( player, (void *)&rate_handler.ITypedEventHandler_MediaPlayer_IInspectable_iface, &token );
    IMediaPlayer_add_MediaFailed( player, (void *)&failed_handler.ITypedEventHandler_MediaPlayer_IInspectable_iface, &token );
    IMediaPlayer3_add_IsMutedChanged( player3, &muted_handler.ITypedEventHandler_MediaPlayer_IInspectable_iface, &token );
    IMediaPlayer3_add_SourceChanged( player3, &source_handler.ITypedEventHandler_MediaPlayer_IInspectable_iface, &token );
    IMediaPlaybackSession_add_PlaybackStateChanged( session, (void *)&session_state_handler.ITypedEventHandler_MediaPlayer_IInspectable_iface, &token );
    IMediaPlaybackSession_add_PlaybackRateChanged( session, (void *)&session_rate_handler.ITypedEventHandler_MediaPlayer_IInspectable_iface, &token );
    IMediaPlaybackSession_add_PositionChanged( session, (void *)&session_position_handler.ITypedEventHandler_MediaPlayer_IInspectable_iface, &token );

    hr = IMediaPlayer_put_IsMuted( player, TRUE );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_events( "MV" );
    time.Duration = 50000000;
    hr = IMediaPlaybackSession_put_Position( session, time );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    time.Duration = 0;
    hr = IMediaPlayer_get_Position( player, &time );
    ok( hr == S_OK && time.Duration == 50000000, "got hr %#lx, %I64d.\n", hr, time.Duration );
    hr = IMediaPlaybackSession_put_PlaybackRate( session, 100.0 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackSession_get_PlaybackRate( session, &value );
    ok( hr == S_OK && value == 8.0, "got hr %#lx, %f.\n", hr, value );
    check_events( "Rr" );
    hr = IMediaPlayer_Play( player );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_events( "Rr" );
    hr = IMediaPlaybackSession_put_PlaybackRate( session, 2.0 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_events( "Rr" );
    hr = IMediaPlayer_Pause( player );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_events( "pSsRr" );
    hr = IMediaPlaybackSession_get_PlaybackState( session, &state );
    ok( hr == S_OK && state == MediaPlaybackState_Paused, "got hr %#lx, %d.\n", hr, state );

    hr = get_factory( L"Windows.Foundation.Uri", &IID_IUriRuntimeClassFactory, (void **)&uris );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WindowsCreateString( L"file:///C:/none-at-all.wav", 26, &str );
    hr = IUriRuntimeClassFactory_CreateUri( uris, str, &uri );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WindowsDeleteString( str );
    IUriRuntimeClassFactory_Release( uris );
    hr = IMediaPlayer_SetUriSource( player, uri );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IUriRuntimeClass_Release( uri );
    check_events( "OSsSsF" );
    source = (void *)0xdeadbeef;
    hr = IMediaPlayerSource2_get_Source( source_iface, &source );
    ok( hr == S_OK && !source, "got hr %#lx, %p.\n", hr, source );
    hr = IMediaPlaybackSession_put_PlaybackRate( session, 2.0 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_events( "Rr" );
    hr = IMediaPlayer_Play( player );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlayerSource2_put_Source( source_iface, NULL );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_events( "OpRr" );
    hr = IMediaPlayer_get_Position( player, &time );
    ok( hr == S_OK && time.Duration == 50000000, "got hr %#lx, %I64d.\n", hr, time.Duration );

    /* a list without items is opened until there are some */
    hr = get_factory( L"Windows.Media.Playback.MediaPlaybackList", &IID_IActivationFactory, (void **)&factory );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IActivationFactory_ActivateInstance( factory, &inspectable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IActivationFactory_Release( factory );
    hr = IInspectable_QueryInterface( inspectable, &IID_IMediaPlaybackSource, (void **)&source );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IInspectable_Release( inspectable );
    hr = IMediaPlayerSource2_put_Source( source_iface, source );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_events( "OSs" );
    hr = IMediaPlaybackSession_get_PlaybackState( session, &state );
    ok( hr == S_OK && state == MediaPlaybackState_Opening, "got hr %#lx, %d.\n", hr, state );
    hr = IMediaPlayerSource2_get_Source( source_iface, &source2 );
    ok( hr == S_OK && source == source2, "got hr %#lx, %p, %p.\n", hr, source, source2 );
    IMediaPlaybackSource_Release( source2 );
    IMediaPlaybackSource_Release( source );
    hr = IMediaPlayerSource2_put_Source( source_iface, NULL );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_events( "SsO" );

    /* closed: the managers are still there */
    hr = IClosable_Close( closable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackSession_get_PlaybackState( session, &state );
    ok( hr == S_OK && state == MediaPlaybackState_None, "got hr %#lx, %d.\n", hr, state );
    hr = IMediaPlaybackSession_get_Position( session, &time );
    ok( hr == E_ABORT, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackSession_put_PlaybackRate( session, 2.0 );
    ok( hr == E_ABORT, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackSession_get_NormalizedSourceRect( session, &rect );
    ok( hr == E_ABORT, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackSession2_GetBufferedRanges( session2, &ranges );
    ok( hr == E_ABORT, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackSession_get_MediaPlayer( session, &player_same );
    ok( hr == E_ABORT, "got hr %#lx.\n", hr );
    hr = IMediaPlayer3_get_PlaybackSession( player3, &session2_same );
    ok( hr == E_ABORT, "got hr %#lx.\n", hr );
    hr = IMediaPlayer3_get_AudioBalance( player3, &value );
    ok( hr == E_ABORT, "got hr %#lx.\n", hr );
    hr = IMediaPlayer3_get_CommandManager( player3, &manager2 );
    ok( hr == S_OK && manager == manager2, "got hr %#lx, %p, %p.\n", hr, manager, manager2 );
    IMediaPlaybackCommandManager_Release( manager2 );
    source = (void *)0xdeadbeef;
    hr = IMediaPlayerSource2_get_Source( source_iface, &source );
    ok( hr == S_OK && !source, "got hr %#lx, %p.\n", hr, source );

    /* nothing of these keeps the player */
    IClosable_Release( closable );
    IMediaPlayerSource2_Release( source_iface );
    IMediaPlayer3_Release( player3 );
    ref = IMediaPlayer_Release( player );
    ok( !ref, "got ref %ld.\n", ref );
    hr = IMediaPlaybackSession_get_PlaybackState( session, &state );
    ok( hr == MF_E_SHUTDOWN, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackSession_get_MediaPlayer( session, &player_same );
    ok( hr == MF_E_SHUTDOWN, "got hr %#lx.\n", hr );
    hr = IMediaBreakManager_get_CurrentBreak( breaks, &current );
    ok( hr == MF_E_SHUTDOWN, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackCommandManagerCommandBehavior_put_EnablingRule( behavior, MediaCommandEnablingRule_Never );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackCommandManagerCommandBehavior_get_IsEnabled( behavior, &flag );
    ok( hr == S_OK && flag == TRUE, "got hr %#lx, %d.\n", hr, flag );
    hr = IMediaPlaybackCommandManager_get_MediaPlayer( manager, &player_same );
    ok( hr == MF_E_SHUTDOWN, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackCommandManager_get_IsEnabled( manager, &flag );
    ok( hr == S_OK && flag == TRUE, "got hr %#lx, %d.\n", hr, flag );
    ref = IMediaPlaybackCommandManager_Release( manager );
    ok( !ref, "got ref %ld.\n", ref );
    hr = IMediaPlaybackCommandManagerCommandBehavior_get_CommandManager( behavior, &manager2 );
    ok( hr == MF_E_SHUTDOWN, "got hr %#lx.\n", hr );
    ref = IMediaPlaybackCommandManagerCommandBehavior_Release( behavior );
    ok( !ref, "got ref %ld.\n", ref );
    ref = IMediaBreakManager_Release( breaks );
    ok( !ref, "got ref %ld.\n", ref );
    IMediaPlaybackSession3_Release( session3 );
    IMediaPlaybackSession2_Release( session2 );
    ref = IMediaPlaybackSession_Release( session );
    ok( !ref, "got ref %ld.\n", ref );
    CloseHandle( events_changed );
    DeleteCriticalSection( &events_cs );
}

static BOOL wait_state( IMediaPlayer *player, MediaPlayerState expected )
{
    MediaPlayerState state = MediaPlayerState_Buffering;
    UINT i;

    for (i = 0; i < 500; i++)
    {
        IMediaPlayer_get_CurrentState( player, &state );
        if (state == expected) return TRUE;
        Sleep( 10 );
    }
    return FALSE;
}

static HRESULT set_file_source( IMediaPlayer *player, const WCHAR *path )
{
    IUriRuntimeClassFactory *uris;
    IUriRuntimeClass *uri;
    WCHAR text[MAX_PATH + 8];
    HSTRING str;
    HRESULT hr;

    hr = get_factory( L"Windows.Foundation.Uri", &IID_IUriRuntimeClassFactory, (void **)&uris );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    swprintf( text, ARRAY_SIZE(text), L"file:///%s", path );
    WindowsCreateString( text, wcslen( text ), &str );
    hr = IUriRuntimeClassFactory_CreateUri( uris, str, &uri );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WindowsDeleteString( str );
    hr = IMediaPlayer_SetUriSource( player, uri );
    IUriRuntimeClass_Release( uri );
    IUriRuntimeClassFactory_Release( uris );
    return hr;
}

static void write_file( const WCHAR *path, const void *header, DWORD header_size, DWORD size )
{
    void *data = calloc( 1, size );
    DWORD written;
    HANDLE file;

    file = CreateFileW( path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL );
    ok( file != INVALID_HANDLE_VALUE, "got error %lu.\n", GetLastError() );
    WriteFile( file, header, header_size, &written, NULL );
    WriteFile( file, data, size, &written, NULL );
    CloseHandle( file );
    free( data );
}

static IMediaPlayer *create_player(void)
{
    IActivationFactory *factory;
    IInspectable *inspectable;
    IMediaPlayer *player;
    HRESULT hr;

    hr = get_factory( L"Windows.Media.Playback.MediaPlayer", &IID_IActivationFactory, (void **)&factory );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IActivationFactory_ActivateInstance( factory, &inspectable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IActivationFactory_Release( factory );
    hr = IInspectable_QueryInterface( inspectable, &IID_IMediaPlayer, (void **)&player );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IInspectable_Release( inspectable );
    hr = IMediaPlayer_put_IsMuted( player, TRUE );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    return player;
}

/* wants to be opened: then it is paused, with the duration of our file */
#define check_opens( player, source ) check_opens_( __LINE__, player, source )
static void check_opens_( unsigned int line, IMediaPlayer *player, IMediaPlaybackSource *source )
{
    IMediaPlayerSource2 *player_source;
    TimeSpan value;
    HRESULT hr;
    BOOL ret;

    hr = IMediaPlayer_QueryInterface( player, &IID_IMediaPlayerSource2, (void **)&player_source );
    ok_(__FILE__, line)( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlayerSource2_put_Source( player_source, source );
    ok_(__FILE__, line)( hr == S_OK, "got hr %#lx.\n", hr );
    IMediaPlayerSource2_Release( player_source );
    ret = wait_state( player, MediaPlayerState_Paused );
    ok_(__FILE__, line)( ret, "it does not open.\n" );
    hr = IMediaPlayer_get_NaturalDuration( player, &value );
    ok_(__FILE__, line)( hr == S_OK && value.Duration == 10000000, "got hr %#lx, %s.\n", hr, wine_dbgstr_longlong( value.Duration ) );
}

/* sources of the system, and a stream */
static void test_sources( const WCHAR *path )
{
    HRESULT (WINAPI *pCreateStreamOverRandomAccessStream)( IUnknown *, REFIID, void ** );
    IMediaPlayer *player = create_player(), *other = create_player();
    IMediaPlaybackItemFactory *items;
    IMediaPlayerSource *player_source;
    IMediaPlaybackSource *playback;
    IMediaSourceStatics *sources;
    IUriRuntimeClassFactory *uris;
    IRandomAccessStream *stream;
    IInspectable *inspectable;
    WCHAR text[MAX_PATH + 8];
    IMediaPlaybackItem *item;
    IUriRuntimeClass *uri;
    IMediaSource2 *source;
    DWORD size, count;
    IStream *writer;
    TimeSpan value;
    HANDLE file;
    HSTRING str;
    void *data;
    HRESULT hr;
    BOOL ret;

    get_factory( L"Windows.Foundation.Uri", &IID_IUriRuntimeClassFactory, (void **)&uris );
    swprintf( text, ARRAY_SIZE(text), L"file:///%s", path );
    WindowsCreateString( text, wcslen( text ), &str );
    hr = IUriRuntimeClassFactory_CreateUri( uris, str, &uri );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WindowsDeleteString( str );
    IUriRuntimeClassFactory_Release( uris );

    /* a source */
    hr = get_factory( L"Windows.Media.Core.MediaSource", &IID_IMediaSourceStatics, (void **)&sources );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaSourceStatics_CreateFromUri( sources, uri, &source );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaSource2_QueryInterface( source, &IID_IMediaPlaybackSource, (void **)&playback );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_opens( player, playback );
    hr = IMediaPlayer_Play( player );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ret = wait_state( player, MediaPlayerState_Playing );
    ok( ret, "it does not play.\n" );
    /* native fails in the second player, and after the first one let go of it, too */
    if (winetest_platform_is_wine)
    {
        check_opens( other, playback );
        hr = IMediaPlayer_Play( other );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ret = wait_state( other, MediaPlayerState_Playing );
        ok( ret, "it does not play.\n" );
        ret = wait_state( other, MediaPlayerState_Paused );
        ok( ret, "it does not end.\n" );
        hr = IMediaPlayer_get_Position( other, &value );
        ok( hr == S_OK && value.Duration == 10000000, "got hr %#lx, %s.\n", hr, wine_dbgstr_longlong( value.Duration ) );
    }
    ret = wait_state( player, MediaPlayerState_Paused );
    ok( ret, "it does not end.\n" );
    IMediaPlaybackSource_Release( playback );
    IMediaSource2_Release( source );
    IMediaPlayer_Release( player );
    player = create_player();

    /* an item of it */
    hr = get_factory( L"Windows.Media.Playback.MediaPlaybackItem", &IID_IMediaPlaybackItemFactory, (void **)&items );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaSourceStatics_CreateFromUri( sources, uri, &source );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackItemFactory_Create( items, source, &item );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackItem_QueryInterface( item, &IID_IMediaPlaybackSource, (void **)&playback );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_opens( player, playback );
    IMediaPlaybackSource_Release( playback );
    IMediaPlaybackItem_Release( item );
    IMediaPlaybackItemFactory_Release( items );
    IMediaSource2_Release( source );
    IMediaSourceStatics_Release( sources );
    IUriRuntimeClass_Release( uri );
    IMediaPlayer_Release( other );
    IMediaPlayer_Release( player );
    player = create_player();

    /* a stream */
    pCreateStreamOverRandomAccessStream = (void *)GetProcAddress( LoadLibraryW( L"shcore.dll" ), "CreateStreamOverRandomAccessStream" );
    WindowsCreateString( L"Windows.Storage.Streams.InMemoryRandomAccessStream", 50, &str );
    hr = RoActivateInstance( str, &inspectable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WindowsDeleteString( str );
    hr = IInspectable_QueryInterface( inspectable, &IID_IRandomAccessStream, (void **)&stream );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IInspectable_Release( inspectable );
    hr = pCreateStreamOverRandomAccessStream( (IUnknown *)stream, &IID_IStream, (void **)&writer );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    file = CreateFileW( path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL );
    size = GetFileSize( file, NULL );
    data = malloc( size );
    ReadFile( file, data, size, &count, NULL );
    CloseHandle( file );
    hr = IStream_Write( writer, data, size, &count );
    ok( hr == S_OK && count == size, "got hr %#lx, %lu of %lu.\n", hr, count, size );
    free( data );
    IStream_Release( writer );
    hr = IRandomAccessStream_Seek( stream, 0 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlayer_QueryInterface( player, &IID_IMediaPlayerSource, (void **)&player_source );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlayerSource_SetStreamSource( player_source, stream );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IMediaPlayerSource_Release( player_source );
    IRandomAccessStream_Release( stream );
    ret = wait_state( player, MediaPlayerState_Paused );
    ok( ret, "it does not open.\n" );
    hr = IMediaPlayer_get_NaturalDuration( player, &value );
    ok( hr == S_OK && value.Duration == 10000000, "got hr %#lx, %s.\n", hr, wine_dbgstr_longlong( value.Duration ) );
    hr = IMediaPlayer_Play( player );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ret = wait_state( player, MediaPlayerState_Playing );
    ok( ret, "it does not play.\n" );
    ret = wait_state( player, MediaPlayerState_Paused );
    ok( ret, "it does not end.\n" );
    hr = IMediaPlayer_get_Position( player, &value );
    ok( hr == S_OK && value.Duration == 10000000, "got hr %#lx, %s.\n", hr, wine_dbgstr_longlong( value.Duration ) );
    IMediaPlayer_Release( player );
}

/* What a list told, in order: "f1 " item 1 failed, "o0 " item 0 is open, "-0i " from none to item 0, "01e " from 0 to 1 at the end, "12a " because the program asked. */
static IMediaPlaybackItem *list_items[4];
static CRITICAL_SECTION list_cs;
static char list_log[512];

static char item_name( IMediaPlaybackItem *item )
{
    UINT i;

    if (!item) return '-';
    for (i = 0; i < ARRAY_SIZE(list_items) && list_items[i] != item; i++) ;
    return i < ARRAY_SIZE(list_items) ? '0' + i : '?';
}

static void add_list_event( const char *text )
{
    size_t len;

    EnterCriticalSection( &list_cs );
    len = strlen( list_log );
    /* native sometimes tells a move in two events, by way of no item: "0-a -2a " is "02a " */
    if (!winetest_platform_is_wine && len >= 4 && !strcmp( list_log + len - 3, "-a " ) && text[0] == '-' && text[2] == 'a')
        list_log[len - 3] = text[1];
    else if (len + strlen( text ) < sizeof(list_log)) strcat( list_log, text );
    LeaveCriticalSection( &list_cs );
}

/* Native opens the next items before it needs them, so what it says about opening is left out, except for the failures. */
#define check_list_log( expected ) check_list_log_( __LINE__, expected )
static void check_list_log_( unsigned int line, const char *expected )
{
    BOOL same = FALSE;
    UINT i;

    for (i = 0; i < 600 && !same; i++)
    {
        if (i) Sleep( 10 );
        EnterCriticalSection( &list_cs );
        same = !strcmp( list_log, expected );
        LeaveCriticalSection( &list_cs );
    }
    EnterCriticalSection( &list_cs );
    ok_(__FILE__, line)( same, "got \"%s\", expected \"%s\".\n", list_log, expected );
    list_log[0] = 0;
    LeaveCriticalSection( &list_cs );
}

struct list_handler
{
    ITypedEventHandler_MediaPlaybackList_CurrentMediaPlaybackItemChangedEventArgs changed_iface;
    ITypedEventHandler_MediaPlaybackList_MediaPlaybackItemFailedEventArgs failed_iface;
    LONG ref;
};

static HRESULT WINAPI list_changed_QueryInterface( ITypedEventHandler_MediaPlaybackList_CurrentMediaPlaybackItemChangedEventArgs *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_ITypedEventHandler_MediaPlaybackList_CurrentMediaPlaybackItemChangedEventArgs ))
    {
        *out = iface;
        IUnknown_AddRef( (IUnknown *)iface );
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI list_changed_AddRef( ITypedEventHandler_MediaPlaybackList_CurrentMediaPlaybackItemChangedEventArgs *iface )
{
    return InterlockedIncrement( &CONTAINING_RECORD( iface, struct list_handler, changed_iface )->ref );
}

static ULONG WINAPI list_changed_Release( ITypedEventHandler_MediaPlaybackList_CurrentMediaPlaybackItemChangedEventArgs *iface )
{
    return InterlockedDecrement( &CONTAINING_RECORD( iface, struct list_handler, changed_iface )->ref );
}

static HRESULT WINAPI list_changed_Invoke( ITypedEventHandler_MediaPlaybackList_CurrentMediaPlaybackItemChangedEventArgs *iface, IMediaPlaybackList *sender,
                                           ICurrentMediaPlaybackItemChangedEventArgs *args )
{
    static const char reasons[] = "ie?a";
    ICurrentMediaPlaybackItemChangedEventArgs2 *args2;
    MediaPlaybackItemChangedReason reason = 2;
    IMediaPlaybackItem *old_item, *new_item;
    char text[8];
    HRESULT hr;

    hr = ICurrentMediaPlaybackItemChangedEventArgs_get_OldItem( args, &old_item );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = ICurrentMediaPlaybackItemChangedEventArgs_get_NewItem( args, &new_item );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = ICurrentMediaPlaybackItemChangedEventArgs_QueryInterface( args, &IID_ICurrentMediaPlaybackItemChangedEventArgs2, (void **)&args2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = ICurrentMediaPlaybackItemChangedEventArgs2_get_Reason( args2, &reason );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ICurrentMediaPlaybackItemChangedEventArgs2_Release( args2 );
    sprintf( text, "%c%c%c ", item_name( old_item ), item_name( new_item ), reasons[reason & 3] );
    add_list_event( text );
    if (old_item) IMediaPlaybackItem_Release( old_item );
    if (new_item) IMediaPlaybackItem_Release( new_item );
    return S_OK;
}

static const ITypedEventHandler_MediaPlaybackList_CurrentMediaPlaybackItemChangedEventArgsVtbl list_changed_vtbl =
{
    list_changed_QueryInterface, list_changed_AddRef, list_changed_Release, list_changed_Invoke,
};

static HRESULT WINAPI list_failed_QueryInterface( ITypedEventHandler_MediaPlaybackList_MediaPlaybackItemFailedEventArgs *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_ITypedEventHandler_MediaPlaybackList_MediaPlaybackItemFailedEventArgs ))
    {
        *out = iface;
        IUnknown_AddRef( (IUnknown *)iface );
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI list_failed_AddRef( ITypedEventHandler_MediaPlaybackList_MediaPlaybackItemFailedEventArgs *iface )
{
    return InterlockedIncrement( &CONTAINING_RECORD( iface, struct list_handler, failed_iface )->ref );
}

static ULONG WINAPI list_failed_Release( ITypedEventHandler_MediaPlaybackList_MediaPlaybackItemFailedEventArgs *iface )
{
    return InterlockedDecrement( &CONTAINING_RECORD( iface, struct list_handler, failed_iface )->ref );
}

static HRESULT WINAPI list_failed_Invoke( ITypedEventHandler_MediaPlaybackList_MediaPlaybackItemFailedEventArgs *iface, IMediaPlaybackList *sender,
                                          IMediaPlaybackItemFailedEventArgs *args )
{
    MediaPlaybackItemErrorCode code = -1;
    IMediaPlaybackItemError *error;
    HRESULT hr, extended = S_OK;
    IMediaPlaybackItem *item;
    char text[8];

    hr = IMediaPlaybackItemFailedEventArgs_get_Item( args, &item );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackItemFailedEventArgs_get_Error( args, &error );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackItemError_get_ErrorCode( error, &code );
    ok( hr == S_OK && code == MediaPlaybackItemErrorCode_SourceNotSupportedError, "got hr %#lx, %d.\n", hr, code );
    hr = IMediaPlaybackItemError_get_ExtendedError( error, &extended );
    ok( hr == S_OK && extended == HRESULT_FROM_WIN32( ERROR_FILE_NOT_FOUND ), "got hr %#lx, %#lx.\n", hr, extended );
    IMediaPlaybackItemError_Release( error );
    sprintf( text, "f%c ", item_name( item ) );
    add_list_event( text );
    IMediaPlaybackItem_Release( item );
    return S_OK;
}

static const ITypedEventHandler_MediaPlaybackList_MediaPlaybackItemFailedEventArgsVtbl list_failed_vtbl =
{
    list_failed_QueryInterface, list_failed_AddRef, list_failed_Release, list_failed_Invoke,
};

static struct list_handler list_handler = {{&list_changed_vtbl}, {&list_failed_vtbl}, 1};

/* items of files: '.' ours, 'x' a missing one; a list of all of them */
static IMediaPlaybackList *create_list( const WCHAR *path, const char *files, IVector_MediaPlaybackItem **vector )
{
    IObservableVector_MediaPlaybackItem *observable;
    IMediaPlaybackItemFactory *factory;
    IMediaSourceStatics *sources;
    IUriRuntimeClassFactory *uris;
    EventRegistrationToken token;
    IInspectable *inspectable;
    WCHAR text[MAX_PATH + 16];
    IMediaPlaybackList *list;
    IUriRuntimeClass *uri;
    IMediaSource2 *source;
    HSTRING str;
    HRESULT hr;
    UINT i;

    WindowsCreateString( L"Windows.Media.Playback.MediaPlaybackList", 40, &str );
    hr = RoActivateInstance( str, &inspectable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WindowsDeleteString( str );
    hr = IInspectable_QueryInterface( inspectable, &IID_IMediaPlaybackList, (void **)&list );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IInspectable_Release( inspectable );
    hr = IMediaPlaybackList_add_CurrentItemChanged( list, &list_handler.changed_iface, &token );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackList_add_ItemFailed( list, &list_handler.failed_iface, &token );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackList_get_Items( list, &observable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IObservableVector_MediaPlaybackItem_QueryInterface( observable, &IID_IVector_MediaPlaybackItem, (void **)vector );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IObservableVector_MediaPlaybackItem_Release( observable );

    get_factory( L"Windows.Foundation.Uri", &IID_IUriRuntimeClassFactory, (void **)&uris );
    get_factory( L"Windows.Media.Core.MediaSource", &IID_IMediaSourceStatics, (void **)&sources );
    get_factory( L"Windows.Media.Playback.MediaPlaybackItem", &IID_IMediaPlaybackItemFactory, (void **)&factory );
    for (i = 0; i < ARRAY_SIZE(list_items); i++)
    {
        list_items[i] = NULL;
        if (i >= strlen( files )) continue;
        swprintf( text, ARRAY_SIZE(text), L"file:///%s%s", path, files[i] == 'x' ? L".none" : L"" );
        WindowsCreateString( text, wcslen( text ), &str );
        hr = IUriRuntimeClassFactory_CreateUri( uris, str, &uri );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        WindowsDeleteString( str );
        hr = IMediaSourceStatics_CreateFromUri( sources, uri, &source );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = IMediaPlaybackItemFactory_Create( factory, source, &list_items[i] );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        IMediaSource2_Release( source );
        IUriRuntimeClass_Release( uri );
        hr = IVector_MediaPlaybackItem_Append( *vector, list_items[i] );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
    }
    IMediaPlaybackItemFactory_Release( factory );
    IMediaSourceStatics_Release( sources );
    IUriRuntimeClassFactory_Release( uris );
    return list;
}

static void put_list( IMediaPlayer *player, IMediaPlaybackList *list )
{
    IMediaPlaybackSource *source = NULL;
    IMediaPlayerSource2 *player_source;
    HRESULT hr;

    if (list) IMediaPlaybackList_QueryInterface( list, &IID_IMediaPlaybackSource, (void **)&source );
    IMediaPlayer_QueryInterface( player, &IID_IMediaPlayerSource2, (void **)&player_source );
    hr = IMediaPlayerSource2_put_Source( player_source, source );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IMediaPlayerSource2_Release( player_source );
    if (source) IMediaPlaybackSource_Release( source );
}

static void release_list( IMediaPlaybackList *list, IVector_MediaPlaybackItem *vector )
{
    UINT i;

    IVector_MediaPlaybackItem_Release( vector );
    IMediaPlaybackList_Release( list );
    for (i = 0; i < ARRAY_SIZE(list_items); i++) if (list_items[i]) IMediaPlaybackItem_Release( list_items[i] );
    memset( list_items, 0, sizeof(list_items) );
}

#define check_current( list, index ) check_current_( __LINE__, list, index )
static void check_current_( unsigned int line, IMediaPlaybackList *list, UINT32 expected )
{
    IMediaPlaybackItem *item = NULL;
    UINT32 index = 77;
    HRESULT hr;

    hr = IMediaPlaybackList_get_CurrentItemIndex( list, &index );
    ok_(__FILE__, line)( hr == S_OK && index == expected, "got hr %#lx, %u.\n", hr, index );
    hr = IMediaPlaybackList_get_CurrentItem( list, &item );
    ok_(__FILE__, line)( hr == S_OK && !item == (expected == ~0u), "got hr %#lx, %p.\n", hr, item );
    if (item) IMediaPlaybackItem_Release( item );
}

static void test_playing_list( const WCHAR *path )
{
    IVector_MediaPlaybackItem *vector;
    IMediaPlayer *player;
    IMediaPlaybackItem *item;
    IMediaPlaybackList *list;
    LARGE_INTEGER frequency, from, now;
    MediaPlayerState state;
    UINT32 i, index = 0;
    HRESULT hr;
    BOOL ret;

    InitializeCriticalSection( &list_cs );

    /* one after the other; items that cannot be opened are passed over */
    player = create_player();
    list = create_list( path, "x.x.", &vector );
    put_list( player, list );
    ret = wait_state( player, MediaPlayerState_Paused );
    ok( ret, "it does not open.\n" );
    check_current( list, 1 );
    hr = IMediaPlayer_Play( player );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ret = wait_state( player, MediaPlayerState_Playing );
    ok( ret, "it does not play.\n" );
    ret = wait_state( player, MediaPlayerState_Paused );
    ok( ret, "it does not end.\n" );
    check_current( list, 3 );
    /* native has looked at the third one before it needs it, so the order of the last two differs */
    check_list_log( "f0 -1i f2 13e " );
    /* the last one again */
    hr = IMediaPlayer_Play( player );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ret = wait_state( player, MediaPlayerState_Playing );
    ok( ret, "it does not play.\n" );
    check_current( list, 3 );
    put_list( player, NULL );
    check_list_log( "3-a " );
    check_current( list, ~0u );
    hr = IMediaPlaybackList_MoveNext( list, &item );
    ok( hr == MF_E_INVALIDREQUEST, "got hr %#lx.\n", hr );
    release_list( list, vector );
    IMediaPlayer_Release( player );

    /* the program moves; at the ends it goes on at the other one */
    player = create_player();
    list = create_list( path, "...", &vector );
    put_list( player, list );
    check_list_log( "-0i " );
    hr = IMediaPlaybackList_MovePrevious( list, &item );
    ok( hr == S_OK && item == list_items[2], "got hr %#lx, %p.\n", hr, item );
    IMediaPlaybackItem_Release( item );
    check_list_log( "02a " );
    ret = wait_state( player, MediaPlayerState_Paused );
    ok( ret, "it plays.\n" );
    hr = IMediaPlayer_Play( player );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ret = wait_state( player, MediaPlayerState_Playing );
    ok( ret, "it does not play.\n" );
    hr = IMediaPlaybackList_MoveNext( list, &item );
    ok( hr == S_OK && item == list_items[0], "got hr %#lx, %p.\n", hr, item );
    IMediaPlaybackItem_Release( item );
    check_list_log( "20a " );
    ret = wait_state( player, MediaPlayerState_Playing );
    ok( ret, "it does not play.\n" );
    hr = IMediaPlaybackList_MoveTo( list, 9, &item );
    ok( hr == MF_E_INVALIDINDEX, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackList_MoveTo( list, 1, &item );
    ok( hr == S_OK && item == list_items[1], "got hr %#lx, %p.\n", hr, item );
    IMediaPlaybackItem_Release( item );
    check_list_log( "01a " );
    check_current( list, 1 );

    /* its item is removed, then all */
    hr = IVector_MediaPlaybackItem_RemoveAt( vector, 0 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_current( list, 0 );
    hr = IVector_MediaPlaybackItem_RemoveAt( vector, 0 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_list_log( "12a " );
    check_current( list, 0 );
    hr = IVector_MediaPlaybackItem_Clear( vector );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_list_log( "2-a " );
    ret = wait_state( player, MediaPlayerState_Paused );
    ok( ret, "it plays.\n" );
    /* it played, so it plays the next one that comes */
    hr = IVector_MediaPlaybackItem_Append( vector, list_items[0] );
    ok( hr == S_OK || broken(1) /* native: the source of it was used */, "got hr %#lx.\n", hr );
    if (winetest_platform_is_wine)
    {
        check_list_log( "-0a " );
        ret = wait_state( player, MediaPlayerState_Playing );
        ok( ret, "it does not play.\n" );
        hr = IVector_MediaPlaybackItem_Clear( vector );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        check_list_log( "0-a " );
    }
    ret = wait_state( player, MediaPlayerState_Paused );
    ok( ret, "it plays.\n" );
    put_list( player, NULL );
    ret = wait_state( player, MediaPlayerState_Closed );
    ok( ret, "it is not closed.\n" );
    EnterCriticalSection( &list_cs );
    list_log[0] = 0;
    LeaveCriticalSection( &list_cs );
    release_list( list, vector );
    IMediaPlayer_Release( player );

    /* no source any more while it goes from one item to the next, and after a move that is not done yet; two moves at once are one */
    player = create_player();
    list = create_list( path, "...", &vector );
    put_list( player, list );
    hr = IMediaPlayer_Play( player );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ret = wait_state( player, MediaPlayerState_Playing );
    ok( ret, "it does not play.\n" );
    hr = IMediaPlaybackList_MoveNext( list, &item );
    ok( hr == S_OK && item == list_items[1], "got hr %#lx, %p.\n", hr, item );
    IMediaPlaybackItem_Release( item );
    hr = IMediaPlaybackList_MoveNext( list, &item );
    ok( hr == S_OK && item == list_items[2], "got hr %#lx, %p.\n", hr, item );
    IMediaPlaybackItem_Release( item );
    for (i = 0; i < 300; i++)
    {
        IMediaPlaybackList_get_CurrentItemIndex( list, &index );
        if (index == 2) break;
        Sleep( 10 );
    }
    ok( index == 2, "got index %u.\n", index );
    hr = IMediaPlaybackList_MoveNext( list, &item );
    ok( hr == S_OK && item == list_items[0], "got hr %#lx, %p.\n", hr, item );
    IMediaPlaybackItem_Release( item );
    put_list( player, NULL );
    ret = wait_state( player, MediaPlayerState_Closed );
    ok( ret, "it is not closed.\n" );
    Sleep( 200 );
    hr = IMediaPlayer_get_CurrentState( player, &state );
    ok( hr == S_OK && state == MediaPlayerState_Closed, "got hr %#lx, %d.\n", hr, state );
    check_current( list, ~0u );
    EnterCriticalSection( &list_cs );
    list_log[0] = 0;
    LeaveCriticalSection( &list_cs );
    release_list( list, vector );
    IMediaPlayer_Release( player );

    /* each move goes on from the last one, also while the player is on its way to that one */
    player = create_player();
    list = create_list( path, "...", &vector );
    put_list( player, list );
    ret = wait_state( player, MediaPlayerState_Paused );
    ok( ret, "it does not open.\n" );
    QueryPerformanceFrequency( &frequency );
    for (i = 1; i <= 600; i++)
    {
        winetest_push_context( "move %u", i );
        hr = IMediaPlaybackList_MoveNext( list, &item );
        ok( hr == S_OK && item == list_items[i % 3], "got hr %#lx, %p.\n", hr, item );
        if (item) IMediaPlaybackItem_Release( item );
        winetest_pop_context();
        /* up to 3 ms, in steps too small for Sleep() */
        QueryPerformanceCounter( &from );
        do QueryPerformanceCounter( &now );
        while ((now.QuadPart - from.QuadPart) * 1000000 / frequency.QuadPart < i * 37 % 3000);
    }
    put_list( player, NULL );
    ret = wait_state( player, MediaPlayerState_Closed );
    ok( ret, "it is not closed.\n" );
    EnterCriticalSection( &list_cs );
    list_log[0] = 0;
    LeaveCriticalSection( &list_cs );
    release_list( list, vector );
    IMediaPlayer_Release( player );

    /* the list is emptied while the player is on its way to an item: that one does not play */
    for (i = 0; i < 12; i++)
    {
        winetest_push_context( "emptied after %u us", i * 100 );
        player = create_player();
        list = create_list( path, "...", &vector );
        put_list( player, list );
        hr = IMediaPlayer_Play( player );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ret = wait_state( player, MediaPlayerState_Playing );
        ok( ret, "it does not play.\n" );
        hr = IMediaPlaybackList_MoveNext( list, &item );
        ok( hr == S_OK && item == list_items[1], "got hr %#lx, %p.\n", hr, item );
        if (item) IMediaPlaybackItem_Release( item );
        QueryPerformanceCounter( &from );
        do QueryPerformanceCounter( &now );
        while ((now.QuadPart - from.QuadPart) * 1000000 / frequency.QuadPart < i * 100);
        hr = IVector_MediaPlaybackItem_Clear( vector );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        Sleep( 200 );
        hr = IMediaPlayer_get_CurrentState( player, &state );
        ok( hr == S_OK && state == MediaPlayerState_Paused, "got hr %#lx, %d.\n", hr, state );
        put_list( player, NULL );
        ret = wait_state( player, MediaPlayerState_Closed );
        ok( ret, "it is not closed.\n" );
        EnterCriticalSection( &list_cs );
        list_log[0] = 0;
        LeaveCriticalSection( &list_cs );
        release_list( list, vector );
        IMediaPlayer_Release( player );
        winetest_pop_context();
    }

    /* over and over; then an item comes after the end */
    player = create_player();
    list = create_list( path, ".", &vector );
    hr = IMediaPlaybackList_put_AutoRepeatEnabled( list, TRUE );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    put_list( player, list );
    hr = IMediaPlayer_Play( player );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_list_log( "-0i 00e " );
    hr = IMediaPlaybackList_put_AutoRepeatEnabled( list, FALSE );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ret = wait_state( player, MediaPlayerState_Paused );
    ok( ret, "it does not end.\n" );
    check_list_log( "" );
    release_list( list, vector );
    IMediaPlayer_Release( player );
    Sleep( 100 );
    ok( list_handler.ref == 1, "got ref %ld.\n", list_handler.ref );
    DeleteCriticalSection( &list_cs );
}

/* a file of 1 s */
static void test_playing_rates( const WCHAR *path )
{
    IMediaPlaybackSession2 *session2;
    IMediaPlaybackSession *session;
    IMediaPlayer *player = create_player();
    TimeSpan start, end;
    IMediaPlayer3 *player3;
    DWORD ticks;
    boolean flag;
    double rate;
    HRESULT hr;
    BOOL ret;

    hr = IMediaPlayer_QueryInterface( player, &IID_IMediaPlayer3, (void **)&player3 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlayer3_get_PlaybackSession( player3, &session );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackSession_QueryInterface( session, &IID_IMediaPlaybackSession2, (void **)&session2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IMediaPlaybackSession_Release( session );
    IMediaPlayer3_Release( player3 );

    /* the rate from before the source is gone */
    hr = IMediaPlayer_put_PlaybackRate( player, 2.0 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = set_file_source( player, path );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ret = wait_state( player, MediaPlayerState_Paused );
    ok( ret, "it does not open.\n" );
    hr = IMediaPlayer_get_PlaybackRate( player, &rate );
    ok( hr == S_OK && rate == 1.0, "got hr %#lx, %f.\n", hr, rate );
    flag = 2;
    hr = IMediaPlaybackSession2_IsSupportedPlaybackRateRange( session2, 0.125, 8.0, &flag );
    ok( hr == S_OK && flag == TRUE, "got hr %#lx, %d.\n", hr, flag );
    flag = 2;
    hr = IMediaPlaybackSession2_IsSupportedPlaybackRateRange( session2, -1.0, 1.0, &flag );
    ok( hr == S_OK && !flag, "got hr %#lx, %d.\n", hr, flag );
    IMediaPlaybackSession2_Release( session2 );

    /* it stays over Play() and Pause() */
    hr = IMediaPlayer_put_PlaybackRate( player, 0.25 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlayer_Play( player );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ret = wait_state( player, MediaPlayerState_Playing );
    ok( ret, "it does not play.\n" );
    Sleep( 200 );
    ticks = GetTickCount();
    hr = IMediaPlayer_get_Position( player, &start );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    Sleep( 400 );
    hr = IMediaPlayer_get_Position( player, &end );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ticks = GetTickCount() - ticks;
    /* a quarter of the time that passed, less on a machine that is busy; never as much as at the normal rate */
    ok( end.Duration > start.Duration && end.Duration - start.Duration < ticks * (INT64)10000 / 2, "got %s to %s in %lu ms.\n",
        wine_dbgstr_longlong( start.Duration ), wine_dbgstr_longlong( end.Duration ), ticks );
    hr = IMediaPlayer_Pause( player );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ret = wait_state( player, MediaPlayerState_Paused );
    ok( ret, "it does not stop.\n" );
    hr = IMediaPlayer_Play( player );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ret = wait_state( player, MediaPlayerState_Playing );
    ok( ret, "it does not play.\n" );
    hr = IMediaPlayer_get_PlaybackRate( player, &rate );
    ok( hr == S_OK && rate == 0.25, "got hr %#lx, %f.\n", hr, rate );

    /* to the end at the highest rate */
    hr = IMediaPlayer_put_PlaybackRate( player, 8.0 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ret = wait_state( player, MediaPlayerState_Paused );
    ok( ret, "it does not end.\n" );
    hr = IMediaPlayer_get_Position( player, &end );
    ok( hr == S_OK && end.Duration == 10000000, "got hr %#lx, %s.\n", hr, wine_dbgstr_longlong( end.Duration ) );
    hr = IMediaPlayer_get_PlaybackRate( player, &rate );
    ok( hr == S_OK && rate == 8.0, "got hr %#lx, %f.\n", hr, rate );
    IMediaPlayer_Release( player );
}

/* a second of silence, muted */
static void test_playing(void)
{
    static const TimeSpan second = {10000000}, half = {5000000};
    struct { char riff[4]; DWORD size; char wave[8]; DWORD fmt_size; WORD tag, channels; DWORD rate, bytes; WORD align, bits; char data[4]; DWORD data_size; } wav =
        { {'R','I','F','F'}, 36 + 176400, {'W','A','V','E','f','m','t',' '}, 16, 1, 2, 44100, 176400, 4, 16, {'d','a','t','a'}, 176400 };
    WCHAR path[MAX_PATH], other[MAX_PATH];
    IMediaPlayer *player = create_player(), *other_player;
    MediaPlayerState state;
    TimeSpan value;
    HRESULT hr;
    BOOL ret;
    UINT i;

    GetTempPathW( ARRAY_SIZE(path), path );
    wcscpy( other, path );
    wcscat( path, L"wine_player.wav" );
    wcscat( other, L"wine_player_text.wav" );
    write_file( path, &wav, sizeof(wav), wav.data_size );
    hr = set_file_source( player, path );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (!wait_state( player, MediaPlayerState_Paused ))
    {
        skip( "a WAV file cannot be opened here.\n" );
        goto done;
    }
    hr = IMediaPlayer_get_NaturalDuration( player, &value );
    ok( hr == S_OK && value.Duration == second.Duration, "got hr %#lx, %s.\n", hr, wine_dbgstr_longlong( value.Duration ) );
    hr = IMediaPlayer_get_Position( player, &value );
    ok( hr == S_OK && !value.Duration, "got hr %#lx, %s.\n", hr, wine_dbgstr_longlong( value.Duration ) );

    hr = IMediaPlayer_Play( player );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ret = wait_state( player, MediaPlayerState_Playing );
    ok( ret, "it does not play.\n" );
    Sleep( 200 );
    hr = IMediaPlayer_get_Position( player, &value );
    ok( hr == S_OK && value.Duration > 0 && value.Duration < second.Duration, "got hr %#lx, %s.\n", hr, wine_dbgstr_longlong( value.Duration ) );
    ret = wait_state( player, MediaPlayerState_Paused );
    ok( ret, "it does not end.\n" );
    hr = IMediaPlayer_get_Position( player, &value );
    ok( hr == S_OK && value.Duration == second.Duration, "got hr %#lx, %s.\n", hr, wine_dbgstr_longlong( value.Duration ) );

    /* a new position does not start it */
    hr = IMediaPlayer_put_Position( player, half );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    Sleep( 200 );
    hr = IMediaPlayer_get_Position( player, &value );
    ok( hr == S_OK && value.Duration == half.Duration, "got hr %#lx, %s.\n", hr, wine_dbgstr_longlong( value.Duration ) );
    ret = wait_state( player, MediaPlayerState_Paused );
    ok( ret, "it plays.\n" );

    hr = IMediaPlayer_Play( player );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ret = wait_state( player, MediaPlayerState_Playing );
    ok( ret, "it does not play.\n" );
    hr = IMediaPlayer_Pause( player );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ret = wait_state( player, MediaPlayerState_Paused );
    ok( ret, "it does not stop.\n" );

    /* AutoPlay starts it without Play(), and Pause() stops it for good */
    hr = IMediaPlayer_put_AutoPlay( player, TRUE );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = set_file_source( player, path );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ret = wait_state( player, MediaPlayerState_Playing );
    ok( ret, "it does not play.\n" );
    hr = IMediaPlayer_Pause( player );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ret = wait_state( player, MediaPlayerState_Paused );
    ok( ret, "it does not stop.\n" );
    Sleep( 200 );
    hr = IMediaPlayer_get_CurrentState( player, &state );
    ok( hr == S_OK && state == MediaPlayerState_Paused, "got hr %#lx, %d.\n", hr, state );

    /* Pause() while it opens cancels that, and a Play() before it */
    hr = set_file_source( player, path );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlayer_Play( player );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlayer_Pause( player );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ret = wait_state( player, MediaPlayerState_Paused );
    ok( ret, "it does not open.\n" );
    Sleep( 200 );
    hr = IMediaPlayer_get_CurrentState( player, &state );
    ok( hr == S_OK && state == MediaPlayerState_Paused, "got hr %#lx, %d.\n", hr, state );
    hr = IMediaPlayer_get_Position( player, &value );
    ok( hr == S_OK && !value.Duration, "got hr %#lx, %s.\n", hr, wine_dbgstr_longlong( value.Duration ) );
    hr = IMediaPlayer_put_AutoPlay( player, FALSE );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    /* a loop goes on after a second */
    hr = IMediaPlayer_put_IsLoopingEnabled( player, TRUE );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlayer_Play( player );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    Sleep( 1400 );
    hr = IMediaPlayer_get_CurrentState( player, &state );
    ok( hr == S_OK && state == MediaPlayerState_Playing, "got hr %#lx, %d.\n", hr, state );
    hr = IMediaPlayer_get_Position( player, &value );
    ok( hr == S_OK && value.Duration > 0 && value.Duration < second.Duration, "got hr %#lx, %s.\n", hr, wine_dbgstr_longlong( value.Duration ) );
    hr = IMediaPlayer_put_IsLoopingEnabled( player, FALSE );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    /* players that go away at any moment, and one more that has to open after them */
    for (i = 0; i < 40; i++)
    {
        IClosable *closable;

        other_player = create_player();
        set_file_source( other_player, path );
        IMediaPlayer_Play( other_player );
        Sleep( (i * 7) % 61 );
        if (i & 1)
        {
            IMediaPlayer_QueryInterface( other_player, &IID_IClosable, (void **)&closable );
            IClosable_Close( closable );
            IClosable_Release( closable );
        }
        IMediaPlayer_Release( other_player );
    }
    other_player = create_player();
    hr = set_file_source( other_player, path );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ret = wait_state( other_player, MediaPlayerState_Paused );
    ok( ret, "it does not open.\n" );
    IMediaPlayer_Release( other_player );

    test_sources( path );
    test_playing_list( path );
    test_playing_rates( path );

    /* a file that is no media: closed again */
    write_file( other, "This is no sound", 16, 100000 );
    hr = set_file_source( player, other );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ret = wait_state( player, MediaPlayerState_Closed );
    ok( ret, "it is open.\n" );
    hr = IMediaPlayer_get_NaturalDuration( player, &value );
    ok( hr == S_OK && !value.Duration, "got hr %#lx, %s.\n", hr, wine_dbgstr_longlong( value.Duration ) );

done:
    IMediaPlayer_Release( player );
    Sleep( 100 );
    DeleteFileW( path );
    DeleteFileW( other );
}

START_TEST(mediaplayer)
{
    HRESULT hr;

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( hr == S_OK, "RoInitialize failed, hr %#lx\n", hr );

    test_MediaPlayer_Statics();
    test_MediaPlaybackList();
    test_MediaPlayer_settings();
    test_PlaybackSession();
    test_playing();

    RoUninitialize();
}

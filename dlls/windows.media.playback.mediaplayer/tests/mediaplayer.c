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

#include "windef.h"
#include "winbase.h"
#include "winstring.h"

#include "roapi.h"

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#include "windows.foundation.h"
#define WIDL_using_Windows_Media
#define WIDL_using_Windows_Media_Playback
#include "windows.media.playback.h"
#include "mferror.h"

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

/* Items: real ones on Windows. Wine has no class for them yet, and its list only holds them, so there it gets these. */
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
    static const GUID IID_IMediaSourceStatics = {0xf77d6fa4, 0x4652, 0x410e, {0xb1, 0xd8, 0xe9, 0xa5, 0xe2, 0x45, 0xa4, 0x5c}};
    IMediaPlaybackItemFactory *factory = NULL;
    IUriRuntimeClassFactory *uris = NULL;
    IInspectable *sources = NULL, *source;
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
        /* CreateFromUri does not open it */
        HRESULT (WINAPI **create_from_uri)( void *, IUriRuntimeClass *, IInspectable ** ) = *(void **)sources;

        swprintf( text, ARRAY_SIZE(text), L"file:///C:/none-%u.wav", i );
        WindowsCreateString( text, wcslen( text ), &str );
        hr = IUriRuntimeClassFactory_CreateUri( uris, str, &uri );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        WindowsDeleteString( str );
        hr = create_from_uri[13]( sources, uri, &source );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = IMediaPlaybackItemFactory_Create( factory, source, &items[i] );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        IInspectable_Release( source );
        IUriRuntimeClass_Release( uri );
    }
    IUriRuntimeClassFactory_Release( uris );
    IInspectable_Release( sources );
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
    ok( !ref, "got ref %ld.\n", ref );
    IActivationFactory_Release( factory );

    IIterable_MediaPlaybackItem_Release( iterable );
    IVector_MediaPlaybackItem_Release( vector );
    IObservableVector_MediaPlaybackItem_Release( observable );
    IMediaPlaybackList3_Release( list3 );
    IMediaPlaybackList2_Release( list2 );
    ref = IMediaPlaybackList_Release( list );
    ok( !ref, "got ref %ld.\n", ref );
    for (i = 0; i < 5; i++)
    {
        ref = IMediaPlaybackItem_Release( items[i] );
        ok( !ref, "item %u: got ref %ld.\n", i, ref );
    }
}

START_TEST(mediaplayer)
{
    HRESULT hr;

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( hr == S_OK, "RoInitialize failed, hr %#lx\n", hr );

    test_MediaPlayer_Statics();
    test_MediaPlaybackList();

    RoUninitialize();
}

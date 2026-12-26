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
#include <stdio.h>

#include "windef.h"
#include "winbase.h"
#include "winstring.h"

#include "roapi.h"
#include "weakreference.h"

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#include "windows.foundation.h"
#define WIDL_using_Windows_Storage
#define WIDL_using_Windows_Storage_Streams
#define WIDL_using_Windows_Media
#define WIDL_using_Windows_Media_Core
#define WIDL_using_Windows_Media_Playback
#include "windows.media.playback.h"
#include "mferror.h"
#include "mfidl.h"

#include "wine/test.h"

/* the service of our own source; native has another way */
static const GUID media_source_service = {0xf09992f7, 0x9fba, 0x4c4a, {0xa3, 0x7f, 0x8c, 0x47, 0xb4, 0xe1, 0xdf, 0xe7}};

static WCHAR wav_path[MAX_PATH], text_path[MAX_PATH], missing_path[MAX_PATH];
static IMediaSourceStatics *source_statics;
static IMediaPlaybackItemFactory *item_factory;
static IRandomAccessStream *memory_stream; /* with our file in it */

#define check_interface( obj, iid, supported ) check_interface_( __LINE__, obj, iid, supported )
static void check_interface_( unsigned int line, void *obj, const IID *iid, BOOL supported )
{
    IUnknown *iface = obj, *unk;
    HRESULT hr;

    hr = IUnknown_QueryInterface( iface, iid, (void **)&unk );
    ok_(__FILE__, line)( hr == (supported ? S_OK : E_NOINTERFACE), "got hr %#lx for %s.\n", hr, debugstr_guid( iid ) );
    if (SUCCEEDED(hr)) IUnknown_Release( unk );
}

#define check_class_name( obj, name ) check_class_name_( __LINE__, obj, name )
static void check_class_name_( unsigned int line, void *obj, const WCHAR *expected )
{
    HSTRING str = NULL;
    HRESULT hr;

    hr = IInspectable_GetRuntimeClassName( (IInspectable *)obj, &str );
    ok_(__FILE__, line)( hr == S_OK, "got hr %#lx.\n", hr );
    ok_(__FILE__, line)( !wcscmp( WindowsGetStringRawBuffer( str, NULL ), expected ), "got %s.\n", debugstr_hstring( str ) );
    WindowsDeleteString( str );
}

static HRESULT get_factory( const WCHAR *name, const GUID *iid, void **out )
{
    HSTRING str;
    HRESULT hr;

    WindowsCreateString( name, wcslen( name ), &str );
    hr = RoGetActivationFactory( str, iid, out );
    WindowsDeleteString( str );
    return hr;
}

/* What the handlers were told, in order: "0>1 " a change of the state, "open 0 " the end of the opening, "done 1 " the action. */
struct handler
{
    ITypedEventHandler_MediaSource_MediaSourceStateChangedEventArgs state_iface;
    ITypedEventHandler_MediaSource_MediaSourceOpenOperationCompletedEventArgs open_iface;
    IAsyncActionCompletedHandler action_iface;
    LONG ref;
};

static CRITICAL_SECTION log_cs;
static char event_log[1024];
static DWORD main_thread;

static void add_event( const char *format, ... )
{
    va_list args;

    EnterCriticalSection( &log_cs );
    va_start( args, format );
    vsnprintf( event_log + strlen( event_log ), sizeof(event_log) - strlen( event_log ), format, args );
    va_end( args );
    LeaveCriticalSection( &log_cs );
}

static void clear_log(void)
{
    EnterCriticalSection( &log_cs );
    event_log[0] = 0;
    LeaveCriticalSection( &log_cs );
}

#define check_log( expected ) check_log_( __LINE__, expected )
static void check_log_( unsigned int line, const char *expected )
{
    BOOL same = FALSE;
    UINT i;

    for (i = 0; i < 1000 && !same; i++)
    {
        if (i) Sleep( 5 );
        EnterCriticalSection( &log_cs );
        same = !strcmp( event_log, expected );
        LeaveCriticalSection( &log_cs );
    }
    Sleep( 20 ); /* and nothing after it */
    EnterCriticalSection( &log_cs );
    ok_(__FILE__, line)( !strcmp( event_log, expected ), "got \"%s\", expected \"%s\".\n", event_log, expected );
    event_log[0] = 0;
    LeaveCriticalSection( &log_cs );
}

static struct handler *impl_from_state( ITypedEventHandler_MediaSource_MediaSourceStateChangedEventArgs *iface )
{
    return CONTAINING_RECORD( iface, struct handler, state_iface );
}

static HRESULT WINAPI state_QueryInterface( ITypedEventHandler_MediaSource_MediaSourceStateChangedEventArgs *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_ITypedEventHandler_MediaSource_MediaSourceStateChangedEventArgs ))
    {
        *out = iface;
        IUnknown_AddRef( (IUnknown *)iface );
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI state_AddRef( ITypedEventHandler_MediaSource_MediaSourceStateChangedEventArgs *iface )
{
    return InterlockedIncrement( &impl_from_state( iface )->ref );
}

static ULONG WINAPI state_Release( ITypedEventHandler_MediaSource_MediaSourceStateChangedEventArgs *iface )
{
    return InterlockedDecrement( &impl_from_state( iface )->ref );
}

static HRESULT WINAPI state_Invoke( ITypedEventHandler_MediaSource_MediaSourceStateChangedEventArgs *iface, IMediaSource2 *sender,
                                    IMediaSourceStateChangedEventArgs *args )
{
    MediaSourceState old_state = -1, new_state = -1;
    HRESULT hr;

    ok( GetCurrentThreadId() != main_thread, "got the main thread.\n" );
    hr = IMediaSourceStateChangedEventArgs_get_OldState( args, &old_state );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaSourceStateChangedEventArgs_get_NewState( args, &new_state );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    add_event( "%d>%d ", old_state, new_state );
    return S_OK;
}

static const ITypedEventHandler_MediaSource_MediaSourceStateChangedEventArgsVtbl state_vtbl =
{
    state_QueryInterface, state_AddRef, state_Release, state_Invoke,
};

static struct handler *impl_from_open( ITypedEventHandler_MediaSource_MediaSourceOpenOperationCompletedEventArgs *iface )
{
    return CONTAINING_RECORD( iface, struct handler, open_iface );
}

static HRESULT WINAPI open_QueryInterface( ITypedEventHandler_MediaSource_MediaSourceOpenOperationCompletedEventArgs *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_ITypedEventHandler_MediaSource_MediaSourceOpenOperationCompletedEventArgs ))
    {
        *out = iface;
        IUnknown_AddRef( (IUnknown *)iface );
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI open_AddRef( ITypedEventHandler_MediaSource_MediaSourceOpenOperationCompletedEventArgs *iface )
{
    return InterlockedIncrement( &impl_from_open( iface )->ref );
}

static ULONG WINAPI open_Release( ITypedEventHandler_MediaSource_MediaSourceOpenOperationCompletedEventArgs *iface )
{
    return InterlockedDecrement( &impl_from_open( iface )->ref );
}

static HRESULT WINAPI open_Invoke( ITypedEventHandler_MediaSource_MediaSourceOpenOperationCompletedEventArgs *iface, IMediaSource2 *sender,
                                   IMediaSourceOpenOperationCompletedEventArgs *args )
{
    HRESULT hr, extended = S_OK;
    IMediaSourceError *error;

    ok( GetCurrentThreadId() != main_thread, "got the main thread.\n" );
    hr = IMediaSourceOpenOperationCompletedEventArgs_get_Error( args, &error );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (error)
    {
        hr = IMediaSourceError_get_ExtendedError( error, &extended );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        IMediaSourceError_Release( error );
    }
    add_event( "open %lx ", extended );
    return S_OK;
}

static const ITypedEventHandler_MediaSource_MediaSourceOpenOperationCompletedEventArgsVtbl open_vtbl =
{
    open_QueryInterface, open_AddRef, open_Release, open_Invoke,
};

static struct handler *impl_from_action( IAsyncActionCompletedHandler *iface )
{
    return CONTAINING_RECORD( iface, struct handler, action_iface );
}

static HRESULT WINAPI action_QueryInterface( IAsyncActionCompletedHandler *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IAsyncActionCompletedHandler ))
    {
        *out = iface;
        IUnknown_AddRef( (IUnknown *)iface );
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI action_AddRef( IAsyncActionCompletedHandler *iface )
{
    return InterlockedIncrement( &impl_from_action( iface )->ref );
}

static ULONG WINAPI action_Release( IAsyncActionCompletedHandler *iface )
{
    return InterlockedDecrement( &impl_from_action( iface )->ref );
}

static HRESULT WINAPI action_Invoke( IAsyncActionCompletedHandler *iface, IAsyncAction *action, AsyncStatus status )
{
    add_event( "done %d ", status );
    return S_OK;
}

static const IAsyncActionCompletedHandlerVtbl action_vtbl =
{
    action_QueryInterface, action_AddRef, action_Release, action_Invoke,
};

static struct handler handler = {{&state_vtbl}, {&open_vtbl}, {&action_vtbl}, 1};

static HRESULT get_action_status( IAsyncAction *action, AsyncStatus *status )
{
    IAsyncInfo *info;
    HRESULT hr;

    hr = IAsyncAction_QueryInterface( action, &IID_IAsyncInfo, (void **)&info );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IAsyncInfo_get_Status( info, status );
    IAsyncInfo_Release( info );
    return hr;
}

static HRESULT wait_action( IAsyncAction *action )
{
    AsyncStatus status = Started;
    UINT i;

    for (i = 0; i < 2000; i++)
    {
        get_action_status( action, &status );
        if (status != Started) break;
        Sleep( 5 );
    }
    ok( status != Started, "the action does not end.\n" );
    return IAsyncAction_GetResults( action );
}

static IUriRuntimeClass *create_uri( const WCHAR *path )
{
    IUriRuntimeClassFactory *uris;
    WCHAR text[MAX_PATH + 8];
    IUriRuntimeClass *uri;
    HSTRING str;
    HRESULT hr;

    hr = get_factory( L"Windows.Foundation.Uri", &IID_IUriRuntimeClassFactory, (void **)&uris );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    swprintf( text, ARRAY_SIZE(text), L"file:///%s", path );
    WindowsCreateString( text, wcslen( text ), &str );
    hr = IUriRuntimeClassFactory_CreateUri( uris, str, &uri );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WindowsDeleteString( str );
    IUriRuntimeClassFactory_Release( uris );
    return uri;
}

/* with our handlers */
static IMediaSource2 *create_source( const WCHAR *path )
{
    IUriRuntimeClass *uri = create_uri( path );
    EventRegistrationToken token;
    IMediaSource2 *source;
    IMediaSource3 *source3;
    HRESULT hr;

    hr = IMediaSourceStatics_CreateFromUri( source_statics, uri, &source );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IUriRuntimeClass_Release( uri );
    hr = IMediaSource2_add_OpenOperationCompleted( source, &handler.open_iface, &token );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( token.value, "got no token.\n" );
    hr = IMediaSource2_QueryInterface( source, &IID_IMediaSource3, (void **)&source3 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaSource3_add_StateChanged( source3, &handler.state_iface, &token );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IMediaSource3_Release( source3 );
    return source;
}

static HRESULT start_open( IMediaSource2 *source, IAsyncAction **action )
{
    IMediaSource4 *source4;
    HRESULT hr;

    *action = NULL;
    hr = IMediaSource2_QueryInterface( source, &IID_IMediaSource4, (void **)&source4 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaSource4_OpenAsync( source4, action );
    IMediaSource4_Release( source4 );
    return hr;
}

static HRESULT open_source( IMediaSource2 *source )
{
    IAsyncAction *action;
    HRESULT hr;

    hr = start_open( source, &action );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (FAILED(hr)) return hr;
    hr = wait_action( action );
    IAsyncAction_Release( action );
    return hr;
}

static HRESULT reset_source( IMediaSource2 *source )
{
    IMediaSource3 *source3;
    HRESULT hr;

    IMediaSource2_QueryInterface( source, &IID_IMediaSource3, (void **)&source3 );
    hr = IMediaSource3_Reset( source3 );
    IMediaSource3_Release( source3 );
    return hr;
}

static HRESULT close_source( IMediaSource2 *source )
{
    IClosable *closable;
    HRESULT hr;

    IMediaSource2_QueryInterface( source, &IID_IClosable, (void **)&closable );
    hr = IClosable_Close( closable );
    IClosable_Release( closable );
    return hr;
}

/* a duration of -1 is none */
#define check_source( source, state, duration ) check_source_( __LINE__, source, state, duration )
static void check_source_( unsigned int line, IMediaSource2 *source, MediaSourceState expected, INT64 duration )
{
    MediaSourceState state = -1;
    IReference_TimeSpan *reference;
    IMediaSource3 *source3;
    TimeSpan span = {-1};
    boolean open = 2;
    HRESULT hr;

    IMediaSource2_QueryInterface( source, &IID_IMediaSource3, (void **)&source3 );
    hr = IMediaSource3_get_State( source3, &state );
    ok_(__FILE__, line)( hr == S_OK, "got hr %#lx.\n", hr );
    ok_(__FILE__, line)( state == expected, "got state %d.\n", state );
    IMediaSource3_Release( source3 );
    hr = IMediaSource2_get_IsOpen( source, &open );
    ok_(__FILE__, line)( hr == S_OK, "got hr %#lx.\n", hr );
    ok_(__FILE__, line)( open == (expected == MediaSourceState_Opened), "got %d.\n", open );
    hr = IMediaSource2_get_Duration( source, &reference );
    ok_(__FILE__, line)( hr == S_OK, "got hr %#lx.\n", hr );
    if (reference)
    {
        hr = IReference_TimeSpan_get_Value( reference, &span );
        ok_(__FILE__, line)( hr == S_OK, "got hr %#lx.\n", hr );
        IReference_TimeSpan_Release( reference );
    }
    ok_(__FILE__, line)( span.Duration == duration, "got duration %s.\n", wine_dbgstr_longlong( span.Duration ) );
}

static void test_ids(void)
{
    static const struct { const GUID *iid; const WCHAR *expected; } ids[] =
    {
        {&IID_ITypedEventHandler_MediaSource_MediaSourceOpenOperationCompletedEventArgs, L"{425D53E3-FBA6-5EA3-B713-DB4D70787436}"},
        {&IID_ITypedEventHandler_MediaSource_MediaSourceStateChangedEventArgs, L"{2274D3A6-1BA0-5230-BB86-DE90058B6403}"},
        {&IID_ITypedEventHandler_MediaBinder_MediaBindingEventArgs, L"{5B133719-EE98-59B2-B432-1C9A5A56AB05}"},
        {&IID_ITypedEventHandler_MediaBindingEventArgs_IInspectable, L"{3F3B10E2-B2E9-55C6-ABB3-4A258072EBB9}"},
        {&IID_ITypedEventHandler_MediaPlaybackItem_IVectorChangedEventArgs, L"{2DD51918-4525-5BE5-A6C1-409BC72863A6}"},
        {&IID_ITypedEventHandler_ISingleSelectMediaTrackList_IInspectable, L"{21EB6E39-728A-56A9-8DCE-062BA4C81BF5}"},
        {&IID_IVectorView_AudioTrack, L"{E71FFA4A-14A7-5068-891C-6E717AF8BF8D}"},
        {&IID_IVectorView_VideoTrack, L"{200C6224-0B43-54FB-995F-FD8688BF24DE}"},
        {&IID_IVectorView_TimedMetadataTrack, L"{0313AE7A-2803-5D45-B5A1-A0FC5CD55E7C}"},
        {&IID_IIterable_AudioTrack, L"{B3BE50A8-9856-5656-AB6D-CD58F9DE0A4F}"},
        {&IID_IIterable_VideoTrack, L"{84413442-A2E3-5E0F-936D-BC40B0FB2DCD}"},
        {&IID_IIterable_TimedMetadataTrack, L"{150A4454-03BB-5DD1-8153-6A600E851F71}"},
        {&IID_IIterator_AudioTrack, L"{138064EF-8693-5303-8A75-EBA494D06342}"},
        {&IID_IIterator_VideoTrack, L"{A7C8D22C-B59D-5D7A-8D70-67F898A0B877}"},
        {&IID_IIterator_TimedMetadataTrack, L"{859354E5-077B-5D53-B297-1A07B97F09C3}"},
    };
    WCHAR text[40];
    UINT i;

    for (i = 0; i < ARRAY_SIZE(ids); i++)
    {
        StringFromGUID2( ids[i].iid, text, ARRAY_SIZE(text) );
        ok( !wcscmp( text, ids[i].expected ), "%u: got %s.\n", i, debugstr_w( text ) );
    }
}

static void test_create(void)
{
    IUriRuntimeClass *uri = create_uri( missing_path ), *other;
    IPropertySet *properties, *again;
    IWeakReferenceSource *weak_source;
    IInspectable *object;
    IWeakReference *weak;
    IMediaSource2 *source;
    IMediaSource4 *source4;
    IMediaSource5 *source5;
    HRESULT hr;
    ULONG ref;

    source = (void *)0xdeadbeef;
    hr = IMediaSourceStatics_CreateFromUri( source_statics, NULL, &source );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    hr = IMediaSourceStatics_CreateFromStorageFile( source_statics, NULL, &source );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    hr = IMediaSourceStatics_CreateFromStream( source_statics, NULL, NULL, &source );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    hr = IMediaSourceStatics_CreateFromStreamReference( source_statics, NULL, NULL, &source );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    hr = IMediaSourceStatics_CreateFromIMediaSource( source_statics, NULL, &source );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );

    hr = IMediaSourceStatics_CreateFromUri( source_statics, uri, &source );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_interface( source, &IID_IUnknown, TRUE );
    check_interface( source, &IID_IInspectable, TRUE );
    check_interface( source, &IID_IAgileObject, TRUE );
    check_interface( source, &IID_IWeakReferenceSource, TRUE );
    check_interface( source, &IID_IMediaSource, FALSE );
    check_interface( source, &IID_IMediaSource2, TRUE );
    check_interface( source, &IID_IMediaSource3, TRUE );
    check_interface( source, &IID_IMediaSource4, TRUE );
    check_interface( source, &IID_IMediaSource5, TRUE );
    check_interface( source, &IID_IMediaPlaybackSource, TRUE );
    check_interface( source, &IID_IClosable, TRUE );
    check_class_name( source, L"Windows.Media.Core.MediaSource" );
    check_source( source, MediaSourceState_Initial, -1 );

    IMediaSource2_QueryInterface( source, &IID_IMediaSource4, (void **)&source4 );
    hr = IMediaSource4_get_Uri( source4, &other );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( other == uri, "got %p.\n", other );
    IUriRuntimeClass_Release( other );
    object = (void *)0xdeadbeef;
    hr = IMediaSource4_get_AdaptiveMediaSource( source4, &object );
    ok( hr == S_OK && !object, "got hr %#lx, %p.\n", hr, object );
    object = (void *)0xdeadbeef;
    hr = IMediaSource4_get_MediaStreamSource( source4, &object );
    ok( hr == S_OK && !object, "got hr %#lx, %p.\n", hr, object );
    object = (void *)0xdeadbeef;
    hr = IMediaSource4_get_MseStreamSource( source4, &object );
    ok( hr == S_OK && !object, "got hr %#lx, %p.\n", hr, object );
    IMediaSource4_Release( source4 );
    IMediaSource2_QueryInterface( source, &IID_IMediaSource5, (void **)&source5 );
    object = (void *)0xdeadbeef;
    hr = IMediaSource5_get_DownloadOperation( source5, &object );
    ok( hr == S_OK && !object, "got hr %#lx, %p.\n", hr, object );
    IMediaSource5_Release( source5 );

    hr = IMediaSource2_get_CustomProperties( source, &properties );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_class_name( properties, L"Windows.Foundation.Collections.PropertySet" );
    hr = IMediaSource2_get_CustomProperties( source, &again );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( properties == again, "got %p and %p.\n", properties, again );
    IPropertySet_Release( again );
    IPropertySet_Release( properties );

    IMediaSource2_QueryInterface( source, &IID_IWeakReferenceSource, (void **)&weak_source );
    hr = IWeakReferenceSource_GetWeakReference( weak_source, &weak );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IWeakReferenceSource_Release( weak_source );
    ref = IMediaSource2_Release( source );
    ok( !ref, "got ref %lu.\n", ref );
    object = (void *)0xdeadbeef;
    hr = IWeakReference_Resolve( weak, &IID_IInspectable, &object );
    ok( hr == S_OK && !object, "got hr %#lx, %p.\n", hr, object );
    IWeakReference_Release( weak );
    IUriRuntimeClass_Release( uri );
}

/* returns whether a WAV file can be opened */
static BOOL test_open(void)
{
    IAsyncAction *action, *other;
    IMediaSource2 *source;
    AsyncStatus status;
    HRESULT hr;
    ULONG ref;

    clear_log();
    source = create_source( wav_path );
    hr = open_source( source );
    if (FAILED(hr))
    {
        skip( "a WAV file cannot be opened here, hr %#lx.\n", hr );
        IMediaSource2_Release( source );
        Sleep( 100 );
        clear_log();
        return FALSE;
    }
    check_log( "0>1 open 0 1>2 " );
    check_source( source, MediaSourceState_Opened, 10000000 );

    /* it is open, so that is a new action, which is complete */
    hr = start_open( source, &action );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    get_action_status( action, &status );
    ok( status == Completed, "got status %d.\n", status );
    hr = IAsyncAction_GetResults( action );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IAsyncAction_put_Completed( action, &handler.action_iface );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IAsyncAction_Release( action );
    check_log( "done 1 " );

    hr = reset_source( source );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_source( source, MediaSourceState_Initial, -1 );
    check_log( "2>0 " );
    hr = reset_source( source );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_log( "" );

    /* two calls while it opens, and a reset that has no effect */
    hr = start_open( source, &action );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = start_open( source, &other );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( action == other, "got %p and %p.\n", action, other );
    IAsyncAction_Release( other );
    hr = reset_source( source );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IAsyncAction_put_Completed( action, &handler.action_iface );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IAsyncAction_put_Completed( action, &handler.action_iface );
    ok( hr == E_ILLEGAL_DELEGATE_ASSIGNMENT, "got hr %#lx.\n", hr );
    check_log( "0>1 open 0 1>2 done 1 " );
    hr = IAsyncAction_GetResults( action );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_source( source, MediaSourceState_Opened, 10000000 );
    check_class_name( action, L"Windows.Foundation.IAsyncAction" );
    IAsyncAction_Release( action );

    ref = IMediaSource2_Release( source );
    ok( !ref, "got ref %lu.\n", ref );
    return TRUE;
}

static void test_open_failure(void)
{
    IMediaSource2 *source;
    HRESULT hr;

    source = create_source( text_path );
    hr = open_source( source );
    ok( hr == MF_E_UNSUPPORTED_BYTESTREAM_TYPE, "got hr %#lx.\n", hr );
    check_log( "0>1 open c00d36c4 1>3 " );
    check_source( source, MediaSourceState_Failed, -1 );
    hr = open_source( source );
    ok( hr == MF_E_UNSUPPORTED_BYTESTREAM_TYPE, "got hr %#lx.\n", hr );
    check_log( "3>1 open c00d36c4 1>3 " );
    hr = reset_source( source );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_source( source, MediaSourceState_Initial, -1 );
    check_log( "3>0 " );
    IMediaSource2_Release( source );

    source = create_source( missing_path );
    hr = open_source( source );
    ok( hr == HRESULT_FROM_WIN32( ERROR_FILE_NOT_FOUND ), "got hr %#lx.\n", hr );
    check_log( "0>1 open 80070002 1>3 " );
    IMediaSource2_Release( source );
}

static void test_close(void)
{
    IReference_TimeSpan *reference;
    EventRegistrationToken token;
    IPropertySet *properties;
    MediaSourceState state;
    IMediaSource2 *source;
    IMediaSource3 *source3;
    IMediaSource4 *source4;
    IUriRuntimeClass *uri;
    IAsyncAction *action;
    AsyncStatus status;
    IAsyncInfo *info;
    boolean open;
    HRESULT hr;

    source = create_source( wav_path );
    hr = close_source( source );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_log( "0>4 " );
    hr = close_source( source );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_log( "" );

    hr = IMediaSource2_get_IsOpen( source, &open );
    ok( hr == S_OK && !open, "got hr %#lx, %d.\n", hr, open );
    hr = IMediaSource2_get_Duration( source, &reference );
    ok( hr == MF_E_SHUTDOWN, "got hr %#lx.\n", hr );
    IMediaSource2_QueryInterface( source, &IID_IMediaSource3, (void **)&source3 );
    hr = IMediaSource3_get_State( source3, &state );
    ok( hr == S_OK && state == MediaSourceState_Closed, "got hr %#lx, %d.\n", hr, state );
    hr = IMediaSource3_Reset( source3 );
    ok( hr == MF_E_SHUTDOWN, "got hr %#lx.\n", hr );
    hr = IMediaSource3_add_StateChanged( source3, &handler.state_iface, &token );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaSource3_remove_StateChanged( source3, token );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IMediaSource3_Release( source3 );
    hr = start_open( source, &action );
    ok( hr == MF_E_SHUTDOWN, "got hr %#lx.\n", hr );
    hr = IMediaSource2_get_CustomProperties( source, &properties );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IPropertySet_Release( properties );
    IMediaSource2_QueryInterface( source, &IID_IMediaSource4, (void **)&source4 );
    hr = IMediaSource4_get_Uri( source4, &uri );
    ok( hr == S_OK && uri, "got hr %#lx, %p.\n", hr, uri );
    IUriRuntimeClass_Release( uri );
    IMediaSource4_Release( source4 );
    IMediaSource2_Release( source );

    /* while it opens */
    source = create_source( wav_path );
    hr = start_open( source, &action );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IAsyncAction_GetResults( action );
    ok( hr == E_ILLEGAL_METHOD_CALL, "got hr %#lx.\n", hr );
    hr = close_source( source );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    get_action_status( action, &status );
    ok( status == Canceled, "got status %d.\n", status );
    hr = IAsyncAction_GetResults( action );
    ok( hr == E_ILLEGAL_METHOD_CALL, "got hr %#lx.\n", hr );
    IAsyncAction_Release( action );
    check_log( "0>1 1>0 0>4 " );
    IMediaSource2_Release( source );

    /* the program does not want it any more */
    source = create_source( wav_path );
    hr = start_open( source, &action );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IAsyncAction_QueryInterface( action, &IID_IAsyncInfo, (void **)&info );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IAsyncInfo_Cancel( info );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    get_action_status( action, &status );
    ok( status == Canceled, "got status %d.\n", status );
    IAsyncInfo_Release( info );
    IAsyncAction_Release( action );
    check_log( "0>1 1>0 " );
    check_source( source, MediaSourceState_Initial, -1 );
    IMediaSource2_Release( source );

    /* it goes on without anybody, and nothing is left */
    source = create_source( wav_path );
    hr = start_open( source, &action );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IAsyncAction_Release( action );
    IMediaSource2_Release( source );
    check_log( "0>1 open 0 1>2 " );
    ok( handler.ref == 1, "got ref %ld.\n", handler.ref );
}

static void test_races(void)
{
    IAsyncAction *action;
    IMediaSource2 *source;
    HRESULT hr;
    UINT i;

    for (i = 0; i < 40; i++)
    {
        source = create_source( wav_path );
        hr = start_open( source, &action );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        Sleep( i * 7 % 23 );
        if (i % 3 == 0) close_source( source );
        else if (i % 3 == 1) reset_source( source );
        IMediaSource2_Release( source );
        wait_action( action );
        IAsyncAction_Release( action );
    }
    Sleep( 200 );
    clear_log();
    ok( handler.ref == 1, "got ref %ld.\n", handler.ref );
}

/* a source that nobody opened yet; 10000000 is the duration of our file */
static void check_opens( IMediaSource2 *source )
{
    IMediaSource4 *source4;
    IUriRuntimeClass *uri;
    HRESULT hr;

    IMediaSource2_QueryInterface( source, &IID_IMediaSource4, (void **)&source4 );
    uri = (void *)0xdeadbeef;
    hr = IMediaSource4_get_Uri( source4, &uri );
    ok( hr == S_OK && !uri, "got hr %#lx, %p.\n", hr, uri );
    IMediaSource4_Release( source4 );
    hr = open_source( source );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_source( source, MediaSourceState_Opened, 10000000 );
    hr = reset_source( source );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = open_source( source );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_source( source, MediaSourceState_Opened, 10000000 );
}

static void test_stream(void)
{
    HRESULT (WINAPI *pCreateStreamOverRandomAccessStream)( IUnknown *, REFIID, void ** );
    IRandomAccessStreamReferenceStatics *references;
    IRandomAccessStreamReference *reference;
    IRandomAccessStream *stream;
    IInspectable *inspectable;
    IMediaSource2 *source;
    DWORD size, count;
    IStream *writer;
    HANDLE file;
    HSTRING str;
    HRESULT hr;
    void *data;

    pCreateStreamOverRandomAccessStream = (void *)GetProcAddress( LoadLibraryW( L"shcore.dll" ), "CreateStreamOverRandomAccessStream" );
    if (!pCreateStreamOverRandomAccessStream)
    {
        win_skip( "CreateStreamOverRandomAccessStream is not there.\n" );
        return;
    }
    WindowsCreateString( L"Windows.Storage.Streams.InMemoryRandomAccessStream", 50, &str );
    hr = RoActivateInstance( str, &inspectable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WindowsDeleteString( str );
    hr = IInspectable_QueryInterface( inspectable, &IID_IRandomAccessStream, (void **)&stream );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = pCreateStreamOverRandomAccessStream( (IUnknown *)stream, &IID_IStream, (void **)&writer );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    file = CreateFileW( wav_path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL );
    size = GetFileSize( file, NULL );
    data = malloc( size );
    ok( ReadFile( file, data, size, &count, NULL ) && count == size, "got %lu of %lu.\n", count, size );
    CloseHandle( file );
    hr = IStream_Write( writer, data, size, &count );
    ok( hr == S_OK && count == size, "got hr %#lx, %lu of %lu.\n", hr, count, size );
    free( data );
    IStream_Commit( writer, STGC_DEFAULT );
    IStream_Release( writer );

    /* the position is at the end */
    hr = IMediaSourceStatics_CreateFromStream( source_statics, stream, NULL, &source );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_opens( source );
    IMediaSource2_Release( source );

    /* the type is not believed */
    WindowsCreateString( L"text/plain", 10, &str );
    hr = IMediaSourceStatics_CreateFromStream( source_statics, stream, str, &source );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WindowsDeleteString( str );
    check_opens( source );
    IMediaSource2_Release( source );

    hr = get_factory( L"Windows.Storage.Streams.RandomAccessStreamReference", &IID_IRandomAccessStreamReferenceStatics, (void **)&references );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IRandomAccessStreamReferenceStatics_CreateFromStream( references, stream, &reference );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IRandomAccessStreamReferenceStatics_Release( references );
    hr = IMediaSourceStatics_CreateFromStreamReference( source_statics, reference, NULL, &source );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_opens( source );
    IMediaSource2_Release( source );
    IRandomAccessStreamReference_Release( reference );
    IInspectable_Release( inspectable );
    memory_stream = stream;
}

static void test_storage_file(void)
{
    IAsyncOperation_StorageFile *operation;
    AsyncStatus status = Started;
    IStorageFileStatics *files;
    IStorageFile *file = NULL;
    IMediaSource2 *source;
    IAsyncInfo *info;
    HSTRING str;
    HRESULT hr;
    UINT i;

    hr = get_factory( L"Windows.Storage.StorageFile", &IID_IStorageFileStatics, (void **)&files );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WindowsCreateString( wav_path, wcslen( wav_path ), &str );
    hr = IStorageFileStatics_GetFileFromPathAsync( files, str, &operation );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WindowsDeleteString( str );
    IStorageFileStatics_Release( files );
    IAsyncOperation_StorageFile_QueryInterface( operation, &IID_IAsyncInfo, (void **)&info );
    for (i = 0; i < 1000 && status == Started; i++)
    {
        IAsyncInfo_get_Status( info, &status );
        if (status == Started) Sleep( 5 );
    }
    IAsyncInfo_Release( info );
    hr = IAsyncOperation_StorageFile_GetResults( operation, &file );
    ok( hr == S_OK && file, "got hr %#lx, %p.\n", hr, file );
    IAsyncOperation_StorageFile_Release( operation );
    if (!file) return;
    hr = IMediaSourceStatics_CreateFromStorageFile( source_statics, file, &source );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_opens( source );
    IMediaSource2_Release( source );
    IStorageFile_Release( file );
}

/* what our own player asks for */
static void test_service(void)
{
    IMFPresentationDescriptor *desc;
    IMFMediaSource *media[4];
    IMediaSource2 *source;
    IMFGetService *service;
    IUnknown *unknown;
    HRESULT hr;
    UINT i;

    source = create_source( wav_path );
    if (FAILED(IMediaSource2_QueryInterface( source, &IID_IMFGetService, (void **)&service )))
    {
        ok( !winetest_platform_is_wine, "there is no service.\n" );
        IMediaSource2_Release( source );
        return;
    }
    hr = IMFGetService_GetService( service, &IID_IUnknown, &IID_IUnknown, (void **)&unknown );
    ok( hr == MF_E_UNSUPPORTED_SERVICE, "got hr %#lx.\n", hr );

    /* it opens the source; everybody gets one of their own */
    for (i = 0; i < ARRAY_SIZE(media); i++)
    {
        if (i == 3)
        {
            check_log( "0>1 open 0 1>2 " );
            hr = reset_source( source );
            ok( hr == S_OK, "got hr %#lx.\n", hr );
            check_log( "2>0 " );
        }
        media[i] = NULL;
        hr = IMFGetService_GetService( service, &media_source_service, &IID_IMFMediaSource, (void **)&media[i] );
        ok( hr == S_OK && media[i], "got hr %#lx, %p.\n", hr, media[i] );
        if (!media[i]) goto done;
        check_source( source, MediaSourceState_Opened, 10000000 );
        if (i) ok( media[i] != media[i - 1], "got the same.\n" );
    }
    check_log( "0>1 open 0 1>2 " );
    for (i = 0; i < ARRAY_SIZE(media); i++)
    {
        hr = IMFMediaSource_CreatePresentationDescriptor( media[i], &desc );
        ok( hr == S_OK, "%u: got hr %#lx.\n", i, hr );
        if (SUCCEEDED(hr)) IMFPresentationDescriptor_Release( desc );
        hr = IMFMediaSource_Shutdown( media[i] );
        ok( hr == S_OK, "%u: got hr %#lx.\n", i, hr );
        IMFMediaSource_Release( media[i] );
    }

    hr = close_source( source );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMFGetService_GetService( service, &media_source_service, &IID_IMFMediaSource, (void **)&unknown );
    ok( hr == MF_E_SHUTDOWN, "got hr %#lx.\n", hr );
    check_log( "2>4 " );
done:
    IMFGetService_Release( service );
    IMediaSource2_Release( source );

    source = create_source( text_path );
    IMediaSource2_QueryInterface( source, &IID_IMFGetService, (void **)&service );
    hr = IMFGetService_GetService( service, &media_source_service, &IID_IMFMediaSource, (void **)&unknown );
    ok( hr == MF_E_UNSUPPORTED_BYTESTREAM_TYPE, "got hr %#lx.\n", hr );
    IMFGetService_Release( service );
    IMediaSource2_Release( source );
    check_log( "0>1 open c00d36c4 1>3 " );
}

/* What the program does when it is asked for the content. */
enum binding_mode
{
    BIND_NOTHING,
    BIND_URI,
    BIND_NULL_AND_REFERENCE,
    BIND_LATER, /* with a deferral, by complete_binding() */
};

static enum binding_mode binding_mode;
static const WCHAR *binding_path;
static IMediaBindingEventArgs *binding_args;
static IDeferral *binding_deferral;
static HANDLE binding_event;

struct binding_handler
{
    ITypedEventHandler_MediaBinder_MediaBindingEventArgs binding_iface;
    ITypedEventHandler_MediaBindingEventArgs_IInspectable canceled_iface;
    LONG ref;
};

static HRESULT WINAPI canceled_QueryInterface( ITypedEventHandler_MediaBindingEventArgs_IInspectable *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_ITypedEventHandler_MediaBindingEventArgs_IInspectable ))
    {
        *out = iface;
        IUnknown_AddRef( (IUnknown *)iface );
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI canceled_AddRef( ITypedEventHandler_MediaBindingEventArgs_IInspectable *iface )
{
    return InterlockedIncrement( &CONTAINING_RECORD( iface, struct binding_handler, canceled_iface )->ref );
}

static ULONG WINAPI canceled_Release( ITypedEventHandler_MediaBindingEventArgs_IInspectable *iface )
{
    return InterlockedDecrement( &CONTAINING_RECORD( iface, struct binding_handler, canceled_iface )->ref );
}

static HRESULT WINAPI canceled_Invoke( ITypedEventHandler_MediaBindingEventArgs_IInspectable *iface, IMediaBindingEventArgs *sender, IInspectable *args )
{
    ok( sender == binding_args, "got %p.\n", sender );
    add_event( "canceled " );
    return S_OK;
}

static const ITypedEventHandler_MediaBindingEventArgs_IInspectableVtbl canceled_vtbl =
{
    canceled_QueryInterface, canceled_AddRef, canceled_Release, canceled_Invoke,
};

static HRESULT WINAPI binding_QueryInterface( ITypedEventHandler_MediaBinder_MediaBindingEventArgs *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_ITypedEventHandler_MediaBinder_MediaBindingEventArgs ))
    {
        *out = iface;
        IUnknown_AddRef( (IUnknown *)iface );
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI binding_AddRef( ITypedEventHandler_MediaBinder_MediaBindingEventArgs *iface )
{
    return InterlockedIncrement( &CONTAINING_RECORD( iface, struct binding_handler, binding_iface )->ref );
}

static ULONG WINAPI binding_Release( ITypedEventHandler_MediaBinder_MediaBindingEventArgs *iface )
{
    return InterlockedDecrement( &CONTAINING_RECORD( iface, struct binding_handler, binding_iface )->ref );
}

static struct binding_handler binding_handler;

static HRESULT WINAPI binding_Invoke( ITypedEventHandler_MediaBinder_MediaBindingEventArgs *iface, IMediaBinder *sender, IMediaBindingEventArgs *args )
{
    IRandomAccessStreamReferenceStatics *references;
    IRandomAccessStreamReference *reference;
    EventRegistrationToken token;
    IUriRuntimeClass *uri;
    IMediaBinder *binder;
    HRESULT hr;

    add_event( "bind " );
    ok( GetCurrentThreadId() != main_thread, "got the main thread.\n" );
    hr = IMediaBindingEventArgs_get_MediaBinder( args, &binder );
    ok( hr == S_OK && binder == sender, "got hr %#lx, %p.\n", hr, binder );
    IMediaBinder_Release( binder );
    uri = create_uri( binding_path );

    switch (binding_mode)
    {
    case BIND_NOTHING:
        break;
    case BIND_URI:
        hr = IMediaBindingEventArgs_SetUri( args, uri );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        break;
    case BIND_NULL_AND_REFERENCE:
        hr = IMediaBindingEventArgs_SetUri( args, NULL );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = IMediaBindingEventArgs_SetStream( args, NULL, NULL );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = get_factory( L"Windows.Storage.Streams.RandomAccessStreamReference", &IID_IRandomAccessStreamReferenceStatics, (void **)&references );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = IRandomAccessStreamReferenceStatics_CreateFromStream( references, memory_stream, &reference );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = IMediaBindingEventArgs_SetStreamReference( args, reference, NULL );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        IRandomAccessStreamReference_Release( reference );
        IRandomAccessStreamReferenceStatics_Release( references );
        break;
    case BIND_LATER:
        hr = IMediaBindingEventArgs_add_Canceled( args, &binding_handler.canceled_iface, &token );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = IMediaBindingEventArgs_GetDeferral( args, &binding_deferral );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        binding_args = args;
        IMediaBindingEventArgs_AddRef( args );
        SetEvent( binding_event );
        break;
    }
    IUriRuntimeClass_Release( uri );
    return S_OK;
}

static const ITypedEventHandler_MediaBinder_MediaBindingEventArgsVtbl binding_vtbl =
{
    binding_QueryInterface, binding_AddRef, binding_Release, binding_Invoke,
};

static struct binding_handler binding_handler = {{&binding_vtbl}, {&canceled_vtbl}, 1};

static void complete_binding(void)
{
    IUriRuntimeClass *uri = create_uri( binding_path );
    HRESULT hr;

    hr = IMediaBindingEventArgs_SetUri( binding_args, uri );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IUriRuntimeClass_Release( uri );
    hr = IDeferral_Complete( binding_deferral );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IDeferral_Release( binding_deferral );
    IMediaBindingEventArgs_Release( binding_args );
}

static IMediaBinder *create_binder( BOOL handled )
{
    EventRegistrationToken token;
    IInspectable *inspectable;
    IMediaBinder *binder;
    HSTRING str;
    HRESULT hr;

    WindowsCreateString( L"Windows.Media.Core.MediaBinder", 30, &str );
    hr = RoActivateInstance( str, &inspectable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WindowsDeleteString( str );
    hr = IInspectable_QueryInterface( inspectable, &IID_IMediaBinder, (void **)&binder );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IInspectable_Release( inspectable );
    if (handled)
    {
        hr = IMediaBinder_add_Binding( binder, &binding_handler.binding_iface, &token );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
    }
    return binder;
}

/* with our handlers; the binder is released */
static IMediaSource2 *create_bound_source( IMediaBinder *binder, enum binding_mode mode, const WCHAR *path )
{
    EventRegistrationToken token;
    IMediaSourceStatics2 *statics2;
    IMediaSource2 *source;
    IMediaSource3 *source3;
    HRESULT hr;

    binding_mode = mode;
    binding_path = path;
    hr = IMediaSourceStatics_QueryInterface( source_statics, &IID_IMediaSourceStatics2, (void **)&statics2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaSourceStatics2_CreateFromMediaBinder( statics2, binder, &source );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IMediaSourceStatics2_Release( statics2 );
    IMediaBinder_Release( binder );
    IMediaSource2_add_OpenOperationCompleted( source, &handler.open_iface, &token );
    IMediaSource2_QueryInterface( source, &IID_IMediaSource3, (void **)&source3 );
    IMediaSource3_add_StateChanged( source3, &handler.state_iface, &token );
    IMediaSource3_Release( source3 );
    return source;
}

static DWORD CALLBACK service_thread( void *param )
{
    IMFMediaSource *media = NULL;
    HRESULT hr;

    RoInitialize( RO_INIT_MULTITHREADED );
    hr = IMFGetService_GetService( (IMFGetService *)param, &media_source_service, &IID_IMFMediaSource, (void **)&media );
    if (media)
    {
        IMFMediaSource_Shutdown( media );
        IMFMediaSource_Release( media );
    }
    RoUninitialize();
    return hr;
}

static void test_binder(void)
{
    IMediaSourceStatics2 *statics2;
    IMediaSource2 *source, *other;
    IMFGetService *service;
    IMediaSource4 *source4;
    IUriRuntimeClass *uri;
    IMediaBinder *binder;
    IAsyncAction *action;
    AsyncStatus status;
    IAsyncInfo *info;
    HANDLE thread;
    HSTRING str;
    DWORD code;
    HRESULT hr;

    binding_event = CreateEventW( NULL, FALSE, FALSE, NULL );
    hr = IMediaSourceStatics_QueryInterface( source_statics, &IID_IMediaSourceStatics2, (void **)&statics2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaSourceStatics2_CreateFromMediaBinder( statics2, NULL, &source );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );

    binder = create_binder( FALSE );
    check_class_name( binder, L"Windows.Media.Core.MediaBinder" );
    hr = IMediaBinder_get_Token( binder, &str );
    ok( hr == S_OK && !str, "got hr %#lx, %s.\n", hr, debugstr_hstring( str ) );
    hr = IMediaBinder_get_Source( binder, &source );
    ok( hr == S_OK && !source, "got hr %#lx, %p.\n", hr, source );
    WindowsCreateString( L"abc", 3, &str );
    hr = IMediaBinder_put_Token( binder, str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WindowsDeleteString( str );
    hr = IMediaBinder_get_Token( binder, &str );
    ok( hr == S_OK && !wcscmp( WindowsGetStringRawBuffer( str, NULL ), L"abc" ), "got hr %#lx, %s.\n", hr, debugstr_hstring( str ) );
    WindowsDeleteString( str );

    /* nobody gives it anything */
    IMediaBinder_AddRef( binder );
    source = create_bound_source( binder, BIND_NOTHING, wav_path );
    hr = IMediaBinder_get_Source( binder, &other );
    ok( hr == S_OK && other == source, "got hr %#lx, %p.\n", hr, other );
    IMediaSource2_Release( other );
    hr = IMediaSourceStatics2_CreateFromMediaBinder( statics2, binder, &other );
    ok( hr == MF_E_INVALIDREQUEST, "got hr %#lx.\n", hr );
    IMediaBinder_Release( binder );
    IMediaSourceStatics2_Release( statics2 );
    check_source( source, MediaSourceState_Initial, -1 );
    hr = open_source( source );
    ok( hr == MF_E_UNSUPPORTED_SCHEME, "got hr %#lx.\n", hr );
    check_log( "0>1 open c00d36c3 1>3 " );
    IMediaSource2_Release( source );
    source = create_bound_source( create_binder( TRUE ), BIND_NOTHING, wav_path );
    hr = open_source( source );
    ok( hr == MF_E_UNSUPPORTED_SCHEME, "got hr %#lx.\n", hr );
    check_log( "0>1 bind open c00d36c3 1>3 " );
    IMediaSource2_Release( source );

    /* an address; it is asked for each time */
    source = create_bound_source( create_binder( TRUE ), BIND_URI, wav_path );
    hr = open_source( source );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_log( "0>1 bind open 0 1>2 " );
    check_source( source, MediaSourceState_Opened, 10000000 );
    IMediaSource2_QueryInterface( source, &IID_IMediaSource4, (void **)&source4 );
    hr = IMediaSource4_get_Uri( source4, &uri );
    ok( hr == S_OK && uri, "got hr %#lx, %p.\n", hr, uri );
    IUriRuntimeClass_Release( uri );
    hr = reset_source( source );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_log( "2>0 " );
    uri = (void *)0xdeadbeef;
    hr = IMediaSource4_get_Uri( source4, &uri );
    ok( hr == S_OK && !uri, "got hr %#lx, %p.\n", hr, uri );
    IMediaSource4_Release( source4 );
    hr = open_source( source );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_log( "0>1 bind open 0 1>2 " );
    IMediaSource2_Release( source );
    source = create_bound_source( create_binder( TRUE ), BIND_URI, text_path );
    hr = open_source( source );
    ok( hr == MF_E_UNSUPPORTED_BYTESTREAM_TYPE, "got hr %#lx.\n", hr );
    check_log( "0>1 bind open c00d36c4 1>3 " );
    IMediaSource2_Release( source );
    if (memory_stream)
    {
        source = create_bound_source( create_binder( TRUE ), BIND_NULL_AND_REFERENCE, wav_path );
        hr = open_source( source );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        check_log( "0>1 bind open 0 1>2 " );
        check_source( source, MediaSourceState_Opened, 10000000 );
        IMediaSource2_Release( source );
    }

    /* later */
    source = create_bound_source( create_binder( TRUE ), BIND_LATER, wav_path );
    hr = start_open( source, &action );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !WaitForSingleObject( binding_event, 5000 ), "it is not asked.\n" );
    check_log( "0>1 bind " );
    check_source( source, MediaSourceState_Opening, -1 );
    complete_binding();
    hr = wait_action( action );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IAsyncAction_Release( action );
    check_log( "open 0 1>2 " );
    IMediaSource2_Release( source );

    /* closed before the answer */
    source = create_bound_source( create_binder( TRUE ), BIND_LATER, wav_path );
    hr = start_open( source, &action );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !WaitForSingleObject( binding_event, 5000 ), "it is not asked.\n" );
    hr = close_source( source );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    get_action_status( action, &status );
    ok( status == Canceled, "got status %d.\n", status );
    IAsyncAction_Release( action );
    check_log( "0>1 bind canceled 1>0 0>4 " );
    complete_binding();
    check_log( "" );
    IMediaSource2_Release( source );

    /* the program cancels its action, but a player waits for the source, too; native does so with its own player */
    source = create_bound_source( create_binder( TRUE ), BIND_LATER, wav_path );
    if (SUCCEEDED(IMediaSource2_QueryInterface( source, &IID_IMFGetService, (void **)&service )))
    {
        hr = start_open( source, &action );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ok( !WaitForSingleObject( binding_event, 5000 ), "it is not asked.\n" );
        thread = CreateThread( NULL, 0, service_thread, service, 0, NULL );
        ok( WaitForSingleObject( thread, 200 ) == WAIT_TIMEOUT, "it does not wait.\n" );
        IAsyncAction_QueryInterface( action, &IID_IAsyncInfo, (void **)&info );
        hr = IAsyncInfo_Cancel( info );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        IAsyncInfo_Release( info );
        get_action_status( action, &status );
        ok( status == Canceled, "got status %d.\n", status );
        IAsyncAction_Release( action );
        check_source( source, MediaSourceState_Opening, -1 );
        complete_binding();
        ok( !WaitForSingleObject( thread, 5000 ), "it waits.\n" );
        GetExitCodeThread( thread, &code );
        ok( code == S_OK, "got hr %#lx.\n", code );
        CloseHandle( thread );
        check_log( "0>1 bind open 0 1>2 " );
        check_source( source, MediaSourceState_Opened, 10000000 );
        IMFGetService_Release( service );
    }
    IMediaSource2_Release( source );
    ok( binding_handler.ref == 1, "got ref %ld.\n", binding_handler.ref );
    CloseHandle( binding_event );
}

static void test_item(void)
{
    IIterable_VideoTrack *video_iterable;
    IIterator_VideoTrack *video_iterator;
    IVectorView_TimedMetadataTrack *text;
    IMediaPlaybackTimedMetadataTrackList *text_list;
    TimedMetadataTrackPresentationMode mode;
    IVectorView_AudioTrack *audio, *again;
    IVectorView_VideoTrack *video;
    ISingleSelectMediaTrackList *list;
    TimeSpan start = {5}, limit = {7}, span;
    AutoLoadedDisplayPropertyKind loaded;
    IMediaPlaybackItemFactory2 *factory2;
    IMediaPlaybackItemStatics *statics;
    IMediaSource2 *source, *other;
    IMediaPlaybackItem *item, *found;
    IReference_TimeSpan *reference;
    IMediaPlaybackItem2 *item2;
    IMediaPlaybackItem3 *item3;
    IMediaTrack *track;
    boolean value;
    DOUBLE progress;
    UINT32 size;
    INT32 index;
    HRESULT hr;
    ULONG ref;

    hr = IMediaPlaybackItemFactory_QueryInterface( item_factory, &IID_IMediaPlaybackItemStatics, (void **)&statics );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackItemFactory_QueryInterface( item_factory, &IID_IMediaPlaybackItemFactory2, (void **)&factory2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    source = create_source( missing_path );
    found = (void *)0xdeadbeef;
    hr = IMediaPlaybackItemStatics_FindFromMediaSource( statics, source, &found );
    ok( hr == S_OK && !found, "got hr %#lx, %p.\n", hr, found );
    hr = IMediaPlaybackItemStatics_FindFromMediaSource( statics, NULL, &found );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );

    hr = IMediaPlaybackItemFactory_Create( item_factory, source, &item );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_interface( item, &IID_IAgileObject, TRUE );
    check_interface( item, &IID_IWeakReferenceSource, TRUE );
    check_interface( item, &IID_IMediaPlaybackSource, TRUE );
    check_interface( item, &IID_IMediaPlaybackItem, TRUE );
    check_interface( item, &IID_IMediaPlaybackItem2, TRUE );
    check_interface( item, &IID_IMediaPlaybackItem3, TRUE );
    check_interface( item, &IID_IClosable, FALSE );
    check_class_name( item, L"Windows.Media.Playback.MediaPlaybackItem" );
    hr = IMediaPlaybackItem_get_Source( item, &other );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( other == source, "got %p.\n", other );
    IMediaSource2_Release( other );
    hr = IMediaPlaybackItemStatics_FindFromMediaSource( statics, source, &found );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( found == item, "got %p.\n", found );
    IMediaPlaybackItem_Release( found );
    hr = IMediaPlaybackItemFactory_Create( item_factory, source, &found );
    ok( hr == MF_E_UNEXPECTED, "got hr %#lx.\n", hr );

    hr = IMediaPlaybackItem_QueryInterface( item, &IID_IMediaPlaybackItem2, (void **)&item2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackItem2_get_StartTime( item2, &span );
    ok( hr == S_OK && !span.Duration, "got hr %#lx, %s.\n", hr, wine_dbgstr_longlong( span.Duration ) );
    reference = (void *)0xdeadbeef;
    hr = IMediaPlaybackItem2_get_DurationLimit( item2, &reference );
    ok( hr == S_OK && !reference, "got hr %#lx, %p.\n", hr, reference );
    hr = IMediaPlaybackItem2_get_CanSkip( item2, &value );
    ok( hr == S_OK && value == TRUE, "got hr %#lx, %d.\n", hr, value );
    hr = IMediaPlaybackItem2_put_CanSkip( item2, FALSE );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackItem2_get_CanSkip( item2, &value );
    ok( hr == S_OK && !value, "got hr %#lx, %d.\n", hr, value );
    IMediaPlaybackItem2_Release( item2 );

    hr = IMediaPlaybackItem_QueryInterface( item, &IID_IMediaPlaybackItem3, (void **)&item3 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackItem3_get_IsDisabledInPlaybackList( item3, &value );
    ok( hr == S_OK && !value, "got hr %#lx, %d.\n", hr, value );
    hr = IMediaPlaybackItem3_get_TotalDownloadProgress( item3, &progress );
    ok( hr == S_OK && progress == 0.0, "got hr %#lx, %f.\n", hr, progress );
    hr = IMediaPlaybackItem3_get_AutoLoadedDisplayProperties( item3, &loaded );
    ok( hr == S_OK && loaded == AutoLoadedDisplayPropertyKind_None, "got hr %#lx, %d.\n", hr, loaded );
    hr = IMediaPlaybackItem3_put_AutoLoadedDisplayProperties( item3, 9 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackItem3_get_AutoLoadedDisplayProperties( item3, &loaded );
    ok( hr == S_OK && loaded == 9, "got hr %#lx, %d.\n", hr, loaded );
    IMediaPlaybackItem3_Release( item3 );

    /* there are no tracks before it is open */
    hr = IMediaPlaybackItem_get_AudioTracks( item, &audio );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_class_name( audio, L"Windows.Media.Playback.MediaPlaybackAudioTrackList" );
    check_interface( audio, &IID_IVectorView_AudioTrack, TRUE );
    check_interface( audio, &IID_IVectorView_VideoTrack, FALSE );
    check_interface( audio, &IID_IIterable_AudioTrack, TRUE );
    check_interface( audio, &IID_IMediaPlaybackTimedMetadataTrackList, FALSE );
    hr = IMediaPlaybackItem_get_AudioTracks( item, &again );
    ok( hr == S_OK && again == audio, "got hr %#lx, %p.\n", hr, again );
    IVectorView_AudioTrack_Release( again );
    hr = IVectorView_AudioTrack_get_Size( audio, &size );
    ok( hr == S_OK && !size, "got hr %#lx, %u.\n", hr, size );
    hr = IVectorView_AudioTrack_GetAt( audio, 0, &track );
    ok( hr == E_BOUNDS, "got hr %#lx.\n", hr );
    hr = IVectorView_AudioTrack_QueryInterface( audio, &IID_ISingleSelectMediaTrackList, (void **)&list );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = ISingleSelectMediaTrackList_get_SelectedIndex( list, &index );
    ok( hr == S_OK && index == -1, "got hr %#lx, %d.\n", hr, index );
    hr = ISingleSelectMediaTrackList_put_SelectedIndex( list, 0 );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    ISingleSelectMediaTrackList_Release( list );
    IVectorView_AudioTrack_Release( audio );

    hr = IMediaPlaybackItem_get_VideoTracks( item, &video );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_class_name( video, L"Windows.Media.Playback.MediaPlaybackVideoTrackList" );
    hr = IVectorView_VideoTrack_QueryInterface( video, &IID_IIterable_VideoTrack, (void **)&video_iterable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IIterable_VideoTrack_First( video_iterable, &video_iterator );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_interface( video_iterator, &IID_IIterator_VideoTrack, TRUE );
    check_interface( video_iterator, &IID_IIterator_AudioTrack, FALSE );
    hr = IIterator_VideoTrack_get_HasCurrent( video_iterator, &value );
    ok( hr == S_OK && !value, "got hr %#lx, %d.\n", hr, value );
    IIterator_VideoTrack_Release( video_iterator );
    IIterable_VideoTrack_Release( video_iterable );
    IVectorView_VideoTrack_Release( video );

    hr = IMediaPlaybackItem_get_TimedMetadataTracks( item, &text );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_class_name( text, L"Windows.Media.Playback.MediaPlaybackTimedMetadataTrackList" );
    check_interface( text, &IID_ISingleSelectMediaTrackList, FALSE );
    hr = IVectorView_TimedMetadataTrack_QueryInterface( text, &IID_IMediaPlaybackTimedMetadataTrackList, (void **)&text_list );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackTimedMetadataTrackList_GetPresentationMode( text_list, 0, &mode );
    ok( hr == E_BOUNDS, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackTimedMetadataTrackList_SetPresentationMode( text_list, 0, TimedMetadataTrackPresentationMode_Disabled );
    ok( hr == E_BOUNDS, "got hr %#lx.\n", hr );
    IMediaPlaybackTimedMetadataTrackList_Release( text_list );
    IVectorView_TimedMetadataTrack_Release( text );

    /* the source does not keep its item */
    ref = IMediaPlaybackItem_Release( item );
    ok( !ref, "got ref %lu.\n", ref );
    found = (void *)0xdeadbeef;
    hr = IMediaPlaybackItemStatics_FindFromMediaSource( statics, source, &found );
    ok( hr == S_OK && !found, "got hr %#lx, %p.\n", hr, found );
    hr = IMediaPlaybackItemFactory2_CreateWithStartTimeAndDurationLimit( factory2, source, start, limit, &item );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackItem_QueryInterface( item, &IID_IMediaPlaybackItem2, (void **)&item2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackItem2_get_StartTime( item2, &span );
    ok( hr == S_OK && span.Duration == 5, "got hr %#lx, %s.\n", hr, wine_dbgstr_longlong( span.Duration ) );
    hr = IMediaPlaybackItem2_get_DurationLimit( item2, &reference );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IReference_TimeSpan_get_Value( reference, &span );
    ok( hr == S_OK && span.Duration == 7, "got hr %#lx, %s.\n", hr, wine_dbgstr_longlong( span.Duration ) );
    IReference_TimeSpan_Release( reference );
    IMediaPlaybackItem2_Release( item2 );

    hr = close_source( source );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackItemStatics_FindFromMediaSource( statics, source, &found );
    ok( hr == S_OK && found == item, "got hr %#lx, %p.\n", hr, found );
    IMediaPlaybackItem_Release( found );
    IMediaPlaybackItem_Release( item );
    hr = IMediaPlaybackItemFactory_Create( item_factory, source, &item );
    ok( hr == MF_E_SHUTDOWN, "got hr %#lx.\n", hr );
    IMediaSource2_Release( source );
    check_log( "0>4 " );

    hr = IMediaPlaybackItemFactory_Create( item_factory, NULL, &item );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    IMediaPlaybackItemFactory2_Release( factory2 );
    IMediaPlaybackItemStatics_Release( statics );
}

#define check_music( item, type, title ) check_music_( __LINE__, item, type, title )
static void check_music_( unsigned int line, IMediaPlaybackItem2 *item, MediaPlaybackType expected_type, const WCHAR *expected )
{
    IMediaItemDisplayProperties *display;
    IMusicDisplayProperties *music;
    MediaPlaybackType type = -1;
    HSTRING str = NULL;
    HRESULT hr;

    hr = IMediaPlaybackItem2_GetDisplayProperties( item, &display );
    ok_(__FILE__, line)( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaItemDisplayProperties_get_Type( display, &type );
    ok_(__FILE__, line)( hr == S_OK && type == expected_type, "got hr %#lx, %d.\n", hr, type );
    hr = IMediaItemDisplayProperties_get_MusicProperties( display, &music );
    ok_(__FILE__, line)( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMusicDisplayProperties_get_Title( music, &str );
    ok_(__FILE__, line)( hr == S_OK, "got hr %#lx.\n", hr );
    ok_(__FILE__, line)( !wcscmp( WindowsGetStringRawBuffer( str, NULL ), expected ), "got %s.\n", debugstr_hstring( str ) );
    WindowsDeleteString( str );
    IMusicDisplayProperties_Release( music );
    IMediaItemDisplayProperties_Release( display );
}

static void test_display_properties(void)
{
    IMediaItemDisplayProperties *display, *other;
    IMusicDisplayProperties *music, *same;
    IRandomAccessStreamReference *thumbnail;
    IMusicDisplayProperties2 *music2;
    IMusicDisplayProperties3 *music3;
    IVideoDisplayProperties *video;
    IMediaPlaybackItem2 *item2;
    IMediaPlaybackItem *item;
    IMediaSource2 *source;
    MediaPlaybackType type;
    UINT32 number;
    HSTRING str;
    HRESULT hr;

    source = create_source( missing_path );
    hr = IMediaPlaybackItemFactory_Create( item_factory, source, &item );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IMediaSource2_Release( source );
    hr = IMediaPlaybackItem_QueryInterface( item, &IID_IMediaPlaybackItem2, (void **)&item2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IMediaPlaybackItem_Release( item );

    hr = IMediaPlaybackItem2_GetDisplayProperties( item2, &display );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaPlaybackItem2_GetDisplayProperties( item2, &other );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( display != other, "got the same.\n" );
    IMediaItemDisplayProperties_Release( other );
    check_class_name( display, L"Windows.Media.Playback.MediaItemDisplayProperties" );
    thumbnail = NULL; /* native does not write to it when there is none */
    hr = IMediaItemDisplayProperties_get_Thumbnail( display, &thumbnail );
    ok( hr == S_OK && !thumbnail, "got hr %#lx, %p.\n", hr, thumbnail );
    check_music( item2, MediaPlaybackType_Unknown, L"" );

    hr = IMediaItemDisplayProperties_put_Type( display, MediaPlaybackType_Music );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaItemDisplayProperties_get_MusicProperties( display, &music );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_class_name( music, L"Windows.Media.MusicDisplayProperties" );
    hr = IMediaItemDisplayProperties_get_MusicProperties( display, &same );
    ok( hr == S_OK && music == same, "got hr %#lx, %p.\n", hr, same );
    IMusicDisplayProperties_Release( same );
    WindowsCreateString( L"Title", 5, &str );
    hr = IMusicDisplayProperties_put_Title( music, str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WindowsDeleteString( str );
    hr = IMusicDisplayProperties_QueryInterface( music, &IID_IMusicDisplayProperties2, (void **)&music2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMusicDisplayProperties2_put_TrackNumber( music2, 3 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMusicDisplayProperties2_get_TrackNumber( music2, &number );
    ok( hr == S_OK && number == 3, "got hr %#lx, %u.\n", hr, number );
    IMusicDisplayProperties2_Release( music2 );
    hr = IMusicDisplayProperties_QueryInterface( music, &IID_IMusicDisplayProperties3, (void **)&music3 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMusicDisplayProperties3_put_AlbumTrackCount( music3, 12 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMusicDisplayProperties3_get_AlbumTrackCount( music3, &number );
    ok( hr == S_OK && number == 12, "got hr %#lx, %u.\n", hr, number );
    IMusicDisplayProperties3_Release( music3 );

    /* only what is applied counts */
    check_music( item2, MediaPlaybackType_Unknown, L"" );
    hr = IMediaPlaybackItem2_ApplyDisplayProperties( item2, display );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_music( item2, MediaPlaybackType_Music, L"Title" );
    WindowsCreateString( L"Other", 5, &str );
    hr = IMusicDisplayProperties_put_Title( music, str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_music( item2, MediaPlaybackType_Music, L"Title" );

    /* the other kind can be set at any time */
    hr = IMediaItemDisplayProperties_get_VideoProperties( display, &video );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_class_name( video, L"Windows.Media.VideoDisplayProperties" );
    hr = IVideoDisplayProperties_put_Title( video, str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WindowsDeleteString( str );
    hr = IMediaItemDisplayProperties_put_Type( display, MediaPlaybackType_Video );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaItemDisplayProperties_ClearAll( display );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaItemDisplayProperties_get_Type( display, &type );
    ok( hr == S_OK && type == MediaPlaybackType_Video, "got hr %#lx, %d.\n", hr, type );
    hr = IMusicDisplayProperties_get_Title( music, &str );
    ok( hr == S_OK && !str, "got hr %#lx, %s.\n", hr, debugstr_hstring( str ) );
    WindowsDeleteString( str );
    IVideoDisplayProperties_Release( video );
    IMusicDisplayProperties_Release( music );
    IMediaItemDisplayProperties_Release( display );
    IMediaPlaybackItem2_Release( item2 );
}

static void write_file( const WCHAR *path, const void *header, DWORD header_size, DWORD size )
{
    void *data = malloc( size );
    DWORD written;
    HANDLE file;

    memset( data, header_size ? 0 : 'x', size );
    file = CreateFileW( path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL );
    ok( file != INVALID_HANDLE_VALUE, "got error %lu.\n", GetLastError() );
    if (header_size) WriteFile( file, header, header_size, &written, NULL );
    WriteFile( file, data, size, &written, NULL );
    CloseHandle( file );
    free( data );
}

START_TEST(mediasource)
{
    static const struct { char riff[4]; DWORD size; char wave[8]; DWORD fmt_size; WORD tag, channels; DWORD rate, bytes; WORD align, bits; char data[4]; DWORD data_size; } wav =
        { {'R','I','F','F'}, 36 + 176400, {'W','A','V','E','f','m','t',' '}, 16, 1, 2, 44100, 176400, 4, 16, {'d','a','t','a'}, 176400 };
    HRESULT hr;

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( hr == S_OK, "RoInitialize failed, hr %#lx\n", hr );
    hr = get_factory( L"Windows.Media.Core.MediaSource", &IID_IMediaSourceStatics, (void **)&source_statics );
    if (FAILED(hr) || FAILED(hr = get_factory( L"Windows.Media.Playback.MediaPlaybackItem", &IID_IMediaPlaybackItemFactory, (void **)&item_factory )))
    {
        win_skip( "the classes are not there, hr %#lx.\n", hr );
        RoUninitialize();
        return;
    }
    InitializeCriticalSection( &log_cs );
    main_thread = GetCurrentThreadId();
    GetTempPathW( ARRAY_SIZE(wav_path), wav_path );
    wcscpy( text_path, wav_path );
    wcscpy( missing_path, wav_path );
    wcscat( wav_path, L"wine_source.wav" );
    wcscat( text_path, L"wine_source.txt" );
    wcscat( missing_path, L"wine_source_missing.wav" );
    write_file( wav_path, &wav, sizeof(wav), wav.data_size );
    write_file( text_path, NULL, 0, 100000 );

    test_ids();
    test_create();
    test_item();
    test_display_properties();
    test_open_failure();
    if (test_open())
    {
        test_close();
        test_races();
        test_stream();
        test_storage_file();
        test_service();
        test_binder();
        if (memory_stream) IRandomAccessStream_Release( memory_stream );
    }

    DeleteFileW( wav_path );
    DeleteFileW( text_path );
    IMediaPlaybackItemFactory_Release( item_factory );
    IMediaSourceStatics_Release( source_statics );
    RoUninitialize();
}

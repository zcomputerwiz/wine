/* What plays for a MediaPlayer: Media Foundation's media engine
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

#include "private.h"

#include "mfapi.h"
#include "mferror.h"
#include "mfidl.h"
#include "mfmediaengine.h"
#include "wincodec.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(mediaplayer);

/* One source, from its opening to its end: another source gets another one. The media engine calls us with its lock held,
 * so nobody may call it with a lock that is taken in the calls. */
struct playback_engine
{
    IMFMediaEngineNotify IMFMediaEngineNotify_iface;
    IMFMediaEngineExtension IMFMediaEngineExtension_iface;
    LONG ref;

    IWeakReference *player;
    IUnknown *object;            /* what the program gave: an item, a source, a file, a stream or an address */

    CRITICAL_SECTION cs;
    IMFMediaEngineEx *engine;    /* once it is made, until it is closed */
    IMFMediaSource *source;      /* on its way to the engine */
    TP_TIMER *timer;             /* tells the player that the position goes on */
    TP_TIMER *picture_timer;     /* takes the pictures when nobody else does */
    ULONGLONG picture_time;      /* when somebody did */
    BOOL pictures;               /* that timer runs */
    UINT timer_changes;          /* how often they were set */
    BOOL closed, opened;
    BOOL audio_only;             /* the pictures could not be opened, the sound may be */
    UINT32 width, height;        /* of the pictures */
    BOOL late;                   /* it was said that the end is overdue */
    BOOL seeking;                /* the media engine may still tell the position from before a seek */
    INT64 seek_target;
    ULONGLONG seek_time;
    DOUBLE rate, seek_rate;      /* the one now, and the highest one since the seek */
    SRWLOCK frame_lock;
    IWICBitmap *frame;           /* the media engine puts the picture there */
};

/* Media Foundation is started once and never stopped: MFShutdown() waits for the callbacks of its workers, and the last reference to
 * a media engine may be given up in one of them */
static BOOL CALLBACK start_media_foundation( INIT_ONCE *once, void *param, void **context )
{
    HRESULT hr = MFStartup( MF_VERSION, MFSTARTUP_FULL );

    if (FAILED(hr)) ERR( "Media Foundation does not start, hr %#lx.\n", hr );
    *(HRESULT *)param = hr;
    return SUCCEEDED(hr);
}

static inline struct playback_engine *impl_from_IMFMediaEngineNotify( IMFMediaEngineNotify *iface )
{
    return CONTAINING_RECORD( iface, struct playback_engine, IMFMediaEngineNotify_iface );
}

static inline struct playback_engine *impl_from_IMFMediaEngineExtension( IMFMediaEngineExtension *iface )
{
    return CONTAINING_RECORD( iface, struct playback_engine, IMFMediaEngineExtension_iface );
}

static void CALLBACK release_player( TP_CALLBACK_INSTANCE *instance, void *context )
{
    IMediaPlayer_Release( (IMediaPlayer *)context );
}

/* tells whether it plays */
static BOOL tell_player( struct playback_engine *impl, enum engine_event event, HRESULT hr, MediaPlayerError error, INT64 duration )
{
    IMediaPlayer *player;
    BOOL playing;

    if (FAILED(resolve_player( impl->player, &player ))) return FALSE;
    playing = media_player_engine_event( player, impl, event, hr, error, duration );
    /* It may be the last reference, and that closes the media engine, which cannot be done in a call from it. */
    if (!TrySubmitThreadpoolCallback( release_player, player, NULL )) ERR( "the player %p is leaked, error %lu.\n", player, GetLastError() );
    return playing;
}

#define PICTURE_TICK_MS 20
#define PICTURE_FAST_TICK_MS 5 /* at more than twice the speed */
#define PICTURE_IDLE_MS 100

static UINT get_picture_tick( const struct playback_engine *impl )
{
    return impl->rate > 2.0 ? PICTURE_FAST_TICK_MS : PICTURE_TICK_MS;
}

static void set_timer( struct playback_engine *impl, BOOL enable )
{
    LARGE_INTEGER due = {.QuadPart = -2500000};
    FILETIME time = {due.LowPart, due.HighPart};

    EnterCriticalSection( &impl->cs );
    impl->timer_changes++;
    if (impl->timer) SetThreadpoolTimer( impl->timer, enable ? &time : NULL, enable ? 250 : 0, 0 );
    if (!impl->width) enable = FALSE;
    impl->pictures = enable;
    if (impl->picture_timer) SetThreadpoolTimer( impl->picture_timer, enable ? &time : NULL, enable ? get_picture_tick( impl ) : 0, 0 );
    LeaveCriticalSection( &impl->cs );
}

/* The media engine goes on with the pictures only when somebody asks for the next one. A video that nobody looks at would never end. */
static void CALLBACK picture_tick( TP_CALLBACK_INSTANCE *instance, void *context, TP_TIMER *timer )
{
    struct playback_engine *impl = context;
    IMFMediaEngineEx *engine = NULL;
    LONGLONG pts;

    EnterCriticalSection( &impl->cs );
    if (impl->engine && GetTickCount64() - impl->picture_time >= PICTURE_IDLE_MS) IMFMediaEngineEx_AddRef( (engine = impl->engine) );
    LeaveCriticalSection( &impl->cs );
    if (!engine) return;
    IMFMediaEngineEx_OnVideoStreamTick( engine, &pts );
    IMFMediaEngineEx_Release( engine );
}

/* A "playing" that was on its way when Pause() was called may have set the timer after the "pause", so a
 * tick for a player that does not play is the last one, unless it was started again meanwhile. */
static void CALLBACK timer_tick( TP_CALLBACK_INSTANCE *instance, void *context, TP_TIMER *timer )
{
    struct playback_engine *impl = context;
    UINT changes;

    EnterCriticalSection( &impl->cs );
    changes = impl->timer_changes;
    LeaveCriticalSection( &impl->cs );
    if (tell_player( impl, ENGINE_TICK, S_OK, 0, 0 )) return;
    EnterCriticalSection( &impl->cs );
    if (impl->timer && changes == impl->timer_changes)
    {
        SetThreadpoolTimer( impl->timer, NULL, 0, 0 );
        impl->pictures = FALSE;
        if (impl->picture_timer) SetThreadpoolTimer( impl->picture_timer, NULL, 0, 0 );
    }
    LeaveCriticalSection( &impl->cs );
}

void playback_engine_addref( struct playback_engine *impl )
{
    InterlockedIncrement( &impl->ref );
}

void playback_engine_release( struct playback_engine *impl )
{
    if (InterlockedDecrement( &impl->ref )) return;
    if (impl->source)
    {
        IMFMediaSource_Shutdown( impl->source );
        IMFMediaSource_Release( impl->source );
    }
    if (impl->frame) IWICBitmap_Release( impl->frame );
    IUnknown_Release( impl->object );
    IWeakReference_Release( impl->player );
    impl->cs.DebugInfo->Spare[0] = 0;
    DeleteCriticalSection( &impl->cs );
    free( impl );
}

static HRESULT WINAPI notify_QueryInterface( IMFMediaEngineNotify *iface, REFIID iid, void **out )
{
    struct playback_engine *impl = impl_from_IMFMediaEngineNotify( iface );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IMFMediaEngineNotify ))
        *out = &impl->IMFMediaEngineNotify_iface;
    else if (IsEqualGUID( iid, &IID_IMFMediaEngineExtension ))
        *out = &impl->IMFMediaEngineExtension_iface;
    else
    {
        *out = NULL;
        return E_NOINTERFACE;
    }
    playback_engine_addref( impl );
    return S_OK;
}

static ULONG WINAPI notify_AddRef( IMFMediaEngineNotify *iface )
{
    return InterlockedIncrement( &impl_from_IMFMediaEngineNotify( iface )->ref );
}

static ULONG WINAPI notify_Release( IMFMediaEngineNotify *iface )
{
    struct playback_engine *impl = impl_from_IMFMediaEngineNotify( iface );
    ULONG ref = impl->ref - 1;

    playback_engine_release( impl );
    return ref;
}

static INT64 get_duration( IMFMediaEngineEx *engine )
{
    double seconds = IMFMediaEngineEx_GetDuration( engine );
    /* not known (NaN) or without an end (infinity) */
    return seconds > 0.0 && seconds < 1.0e9 ? (INT64)(seconds * 10000000.0 + 0.5) : 0;
}

/* a reference to the media engine, or NULL */
static IMFMediaEngineEx *get_engine( struct playback_engine *impl )
{
    IMFMediaEngineEx *engine;

    EnterCriticalSection( &impl->cs );
    if ((engine = impl->engine)) IMFMediaEngineEx_AddRef( engine );
    LeaveCriticalSection( &impl->cs );
    return engine;
}

/* The size is known, but not told yet. */
static void get_native_size( struct playback_engine *impl, IMFMediaEngineEx *engine )
{
    DWORD width = 0, height = 0;

    if (IMFMediaEngineEx_HasVideo( engine ) && FAILED(IMFMediaEngineEx_GetNativeVideoSize( engine, &width, &height ))) width = height = 0;
    EnterCriticalSection( &impl->cs );
    impl->width = width;
    impl->height = height;
    LeaveCriticalSection( &impl->cs );
}

/* A file whose pictures nobody can decode still has its sound, as on Windows. */
static BOOL open_without_pictures( struct playback_engine *impl )
{
    IMFMediaEngineEx *engine;
    BOOL retry = FALSE;

    if (!(engine = get_engine( impl ))) return FALSE;
    if (IMFMediaEngineEx_HasVideo( engine ))
    {
        EnterCriticalSection( &impl->cs );
        if ((retry = !impl->audio_only))
        {
            impl->audio_only = TRUE;
            impl->opened = FALSE;
        }
        LeaveCriticalSection( &impl->cs );
    }
    IMFMediaEngineEx_Release( engine );
    if (retry) WARN( "engine %p: the pictures cannot be opened, once more without them.\n", impl );
    return retry && SUCCEEDED(playback_engine_open( impl ));
}

static HRESULT WINAPI notify_EventNotify( IMFMediaEngineNotify *iface, DWORD event, DWORD_PTR param1, DWORD param2 )
{
    struct playback_engine *impl = impl_from_IMFMediaEngineNotify( iface );
    IMFMediaEngineEx *engine;
    BOOL closed, first;

    TRACE( "iface %p, event %lu, param1 %#Ix, param2 %#lx.\n", iface, event, param1, param2 );

    EnterCriticalSection( &impl->cs );
    closed = impl->closed;
    first = !impl->opened;
    if (event == MF_MEDIA_ENGINE_EVENT_CANPLAY || event == MF_MEDIA_ENGINE_EVENT_ERROR) impl->opened = TRUE;
    LeaveCriticalSection( &impl->cs );
    if (closed) return S_OK;

    switch (event)
    {
    case MF_MEDIA_ENGINE_EVENT_CANPLAY:
        if (!first || !(engine = get_engine( impl ))) break;
        get_native_size( impl, engine );
        tell_player( impl, ENGINE_OPENED, S_OK, 0, get_duration( engine ) );
        IMFMediaEngineEx_Release( engine );
        break;
    case MF_MEDIA_ENGINE_EVENT_ERROR:
        if (first && open_without_pictures( impl )) break;
        /* the numbers of the errors are the same; our parser says "unexpected" of a file that is no media */
        if (SUCCEEDED(param2) || param2 == MF_E_UNEXPECTED) param2 = MF_E_UNSUPPORTED_BYTESTREAM_TYPE;
        tell_player( impl, ENGINE_FAILED, param2, param1 <= MediaPlayerError_SourceNotSupported ? param1 : MediaPlayerError_Unknown, 0 );
        break;
    case MF_MEDIA_ENGINE_EVENT_PLAYING:
        tell_player( impl, ENGINE_PLAYING, S_OK, 0, 0 );
        set_timer( impl, TRUE );
        break;
    case MF_MEDIA_ENGINE_EVENT_PAUSE: set_timer( impl, FALSE ); break;
    case MF_MEDIA_ENGINE_EVENT_ENDED: tell_player( impl, ENGINE_ENDED, S_OK, 0, 0 ); break;
    case MF_MEDIA_ENGINE_EVENT_SEEKED: tell_player( impl, ENGINE_SEEKED, S_OK, 0, 0 ); break;
    }
    return S_OK;
}

static const IMFMediaEngineNotifyVtbl notify_vtbl =
{
    notify_QueryInterface,
    notify_AddRef,
    notify_Release,
    notify_EventNotify,
};

static HRESULT WINAPI extension_QueryInterface( IMFMediaEngineExtension *iface, REFIID iid, void **out )
{
    struct playback_engine *impl = impl_from_IMFMediaEngineExtension( iface );
    return IMFMediaEngineNotify_QueryInterface( &impl->IMFMediaEngineNotify_iface, iid, out );
}

static ULONG WINAPI extension_AddRef( IMFMediaEngineExtension *iface )
{
    return IMFMediaEngineNotify_AddRef( &impl_from_IMFMediaEngineExtension( iface )->IMFMediaEngineNotify_iface );
}

static ULONG WINAPI extension_Release( IMFMediaEngineExtension *iface )
{
    return IMFMediaEngineNotify_Release( &impl_from_IMFMediaEngineExtension( iface )->IMFMediaEngineNotify_iface );
}

static HRESULT WINAPI extension_CanPlayType( IMFMediaEngineExtension *iface, BOOL audio_only, BSTR type, MF_MEDIA_ENGINE_CANPLAY *answer )
{
    *answer = MF_MEDIA_ENGINE_CANPLAY_NOT_SUPPORTED;
    return S_OK;
}

/* the media source that MediaSource gave us, whatever the address is */
static HRESULT WINAPI extension_BeginCreateObject( IMFMediaEngineExtension *iface, BSTR url, IMFByteStream *stream, MF_OBJECT_TYPE type,
                                                   IUnknown **cancel_cookie, IMFAsyncCallback *callback, IUnknown *state )
{
    struct playback_engine *impl = impl_from_IMFMediaEngineExtension( iface );
    IMFMediaSource *source;
    IMFAsyncResult *result;
    HRESULT hr;

    TRACE( "iface %p, url %s, stream %p, type %d, callback %p.\n", iface, debugstr_w( url ), stream, type, callback );

    if (cancel_cookie) *cancel_cookie = NULL;
    if (type != MF_OBJECT_MEDIASOURCE) return MF_E_UNEXPECTED;
    EnterCriticalSection( &impl->cs );
    source = impl->source;
    impl->source = NULL;
    LeaveCriticalSection( &impl->cs );
    if (!source) return MF_E_UNEXPECTED;
    if (SUCCEEDED(hr = MFCreateAsyncResult( (IUnknown *)source, callback, state, &result )))
    {
        hr = MFInvokeCallback( result );
        IMFAsyncResult_Release( result );
    }
    IMFMediaSource_Release( source );
    return hr;
}

static HRESULT WINAPI extension_CancelObjectCreation( IMFMediaEngineExtension *iface, IUnknown *cancel_cookie )
{
    return MF_E_UNEXPECTED;
}

static HRESULT WINAPI extension_EndCreateObject( IMFMediaEngineExtension *iface, IMFAsyncResult *result, IUnknown **object )
{
    HRESULT hr;

    TRACE( "iface %p, result %p, object %p.\n", iface, result, object );
    if (FAILED(hr = IMFAsyncResult_GetObject( result, object ))) *object = NULL;
    return hr;
}

static const IMFMediaEngineExtensionVtbl extension_vtbl =
{
    extension_QueryInterface,
    extension_AddRef,
    extension_Release,
    extension_CanPlayType,
    extension_BeginCreateObject,
    extension_CancelObjectCreation,
    extension_EndCreateObject,
};

/* what an item, a source, a file, a stream or an address is to the media engine: a media source, a byte stream or a name */
static HRESULT resolve_object( IUnknown *object, IMFMediaSource **source, IMFByteStream **stream, BSTR *url )
{
    IRandomAccessStream *random;
    IMFGetService *services;
    IMediaPlaybackItem *item;
    IStorageItem *file;
    IUriRuntimeClass *uri;
    HSTRING str = NULL;
    HRESULT hr;

    if (SUCCEEDED(IUnknown_QueryInterface( object, &IID_IMediaPlaybackItem, (void **)&item )))
    {
        IMediaSource2 *inner = NULL;

        hr = IMediaPlaybackItem_get_Source( item, &inner );
        IMediaPlaybackItem_Release( item );
        if (FAILED(hr)) return hr;
        if (!inner) return MF_E_UNSUPPORTED_BYTESTREAM_TYPE;
        hr = resolve_object( (IUnknown *)inner, source, stream, url );
        IMediaSource2_Release( inner );
        return hr;
    }
    if (SUCCEEDED(IUnknown_QueryInterface( object, &IID_IMFGetService, (void **)&services )))
    {
        hr = IMFGetService_GetService( services, &MF_MEDIASOURCE_SERVICE, &IID_IMFMediaSource, (void **)source );
        IMFGetService_Release( services );
        return hr;
    }
    if (SUCCEEDED(IUnknown_QueryInterface( object, &IID_IStorageItem, (void **)&file )))
    {
        hr = IStorageItem_get_Path( file, &str );
        IStorageItem_Release( file );
    }
    else if (SUCCEEDED(IUnknown_QueryInterface( object, &IID_IRandomAccessStream, (void **)&random )))
    {
        hr = MFCreateMFByteStreamOnStreamEx( (IUnknown *)random, stream );
        IRandomAccessStream_Release( random );
        return hr;
    }
    else if (SUCCEEDED(IUnknown_QueryInterface( object, &IID_IUriRuntimeClass, (void **)&uri )))
    {
        hr = IUriRuntimeClass_get_AbsoluteUri( uri, &str );
        IUriRuntimeClass_Release( uri );
    }
    else
    {
        FIXME( "object %p is of an unknown kind.\n", object );
        return MF_E_UNSUPPORTED_BYTESTREAM_TYPE;
    }
    if (SUCCEEDED(hr) && WindowsIsStringEmpty( str )) hr = MF_E_UNSUPPORTED_BYTESTREAM_TYPE;
    if (SUCCEEDED(hr) && !(*url = SysAllocString( WindowsGetStringRawBuffer( str, NULL ) ))) hr = E_OUTOFMEMORY;
    WindowsDeleteString( str );
    return hr;
}

static HRESULT create_media_engine( struct playback_engine *impl, BOOL extension, IMFMediaEngineEx **out )
{
    IMFMediaEngineClassFactory *factory;
    IMFAttributes *attributes;
    IMFMediaEngine *engine;
    HRESULT hr;

    if (FAILED(hr = CoCreateInstance( &CLSID_MFMediaEngineClassFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IMFMediaEngineClassFactory, (void **)&factory ))) return hr;
    if (SUCCEEDED(hr = MFCreateAttributes( &attributes, 3 )))
    {
        hr = IMFAttributes_SetUnknown( attributes, &MF_MEDIA_ENGINE_CALLBACK, (IUnknown *)&impl->IMFMediaEngineNotify_iface );
        if (SUCCEEDED(hr) && extension)
            hr = IMFAttributes_SetUnknown( attributes, &MF_MEDIA_ENGINE_EXTENSION, (IUnknown *)&impl->IMFMediaEngineExtension_iface );
        if (SUCCEEDED(hr)) hr = IMFAttributes_SetUINT32( attributes, &MF_MEDIA_ENGINE_VIDEO_OUTPUT_FORMAT, DXGI_FORMAT_B8G8R8X8_UNORM );
        if (SUCCEEDED(hr)) hr = IMFMediaEngineClassFactory_CreateInstance( factory, impl->audio_only ? MF_MEDIA_ENGINE_AUDIOONLY : 0, attributes, &engine );
        if (SUCCEEDED(hr))
        {
            hr = IMFMediaEngine_QueryInterface( engine, &IID_IMFMediaEngineEx, (void **)out );
            if (FAILED(hr)) IMFMediaEngine_Shutdown( engine );
            IMFMediaEngine_Release( engine );
        }
        IMFAttributes_Release( attributes );
    }
    IMFMediaEngineClassFactory_Release( factory );
    return hr;
}

static void CALLBACK open_engine( TP_CALLBACK_INSTANCE *instance, void *context )
{
    static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
    struct playback_engine *impl = context;
    HRESULT init = RoInitialize( RO_INIT_MULTITHREADED ), hr = S_OK;
    IMFMediaEngineEx *engine = NULL, *before;
    IMFMediaSource *source = NULL;
    IMFByteStream *stream = NULL;
    BSTR url = NULL;
    BOOL closed;

    /* the one that could not open the pictures */
    EnterCriticalSection( &impl->cs );
    before = impl->engine;
    impl->engine = NULL;
    LeaveCriticalSection( &impl->cs );
    if (before)
    {
        IMFMediaEngineEx_Shutdown( before );
        IMFMediaEngineEx_Release( before );
    }

    if (InitOnceExecuteOnce( &once, start_media_foundation, &hr, NULL ))
    {
        if (SUCCEEDED(hr = resolve_object( impl->object, &source, &stream, &url ))) hr = create_media_engine( impl, !!source, &engine );
        EnterCriticalSection( &impl->cs );
        impl->source = source;
        if (!(closed = impl->closed) && SUCCEEDED(hr)) IMFMediaEngineEx_AddRef( (impl->engine = engine) );
        LeaveCriticalSection( &impl->cs );

        if (engine && !closed)
        {
            /* the media engine wants a name in any case */
            if (source || stream) url = SysAllocString( L"media-source:" );
            if (stream) hr = IMFMediaEngineEx_SetSourceFromByteStream( engine, stream, url );
            else hr = IMFMediaEngineEx_SetSource( engine, url );
        }
        if (engine)
        {
            if (closed) IMFMediaEngineEx_Shutdown( engine );
            IMFMediaEngineEx_Release( engine );
        }
        if (stream) IMFByteStream_Release( stream );
        SysFreeString( url );
    }
    if (FAILED(hr))
    {
        WARN( "engine %p could not open %p, hr %#lx.\n", impl, impl->object, hr );
        tell_player( impl, ENGINE_FAILED, hr, MediaPlayerError_SourceNotSupported, 0 );
    }
    playback_engine_release( impl );
    if (SUCCEEDED(init)) RoUninitialize();
}

HRESULT playback_engine_create( IMediaPlayer *player, IUnknown *object, struct playback_engine **out )
{
    struct playback_engine *impl;
    HRESULT hr;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    if (FAILED(hr = get_weak_reference( (IUnknown *)player, &impl->player )))
    {
        free( impl );
        return hr;
    }
    impl->IMFMediaEngineNotify_iface.lpVtbl = &notify_vtbl;
    impl->IMFMediaEngineExtension_iface.lpVtbl = &extension_vtbl;
    impl->ref = 1;
    impl->rate = impl->seek_rate = 1.0;
    impl->timer = CreateThreadpoolTimer( timer_tick, impl, NULL );
    impl->picture_timer = CreateThreadpoolTimer( picture_tick, impl, NULL );
    impl->object = object;
    IUnknown_AddRef( object );
    InitializeSRWLock( &impl->frame_lock );
    InitializeCriticalSectionEx( &impl->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    impl->cs.DebugInfo->Spare[0] = (DWORD_PTR)( __FILE__ ": playback_engine.cs" );
    *out = impl;
    return S_OK;
}

/* apart from the creation, because an answer may come before this returns */
HRESULT playback_engine_open( struct playback_engine *impl )
{
    playback_engine_addref( impl );
    if (TrySubmitThreadpoolCallback( open_engine, impl, NULL )) return S_OK;
    playback_engine_release( impl );
    return HRESULT_FROM_WIN32( GetLastError() );
}

static void close_timer( TP_TIMER *timer )
{
    if (!timer) return;
    /* a tick only takes the player's lock for a moment, and is never the one who closes */
    SetThreadpoolTimer( timer, NULL, 0, 0 );
    WaitForThreadpoolTimerCallbacks( timer, TRUE );
    CloseThreadpoolTimer( timer );
}

/* nothing is told any more when this returns, except by a call that is under way */
void playback_engine_close( struct playback_engine *impl )
{
    IMFMediaEngineEx *engine;
    TP_TIMER *timer, *picture_timer;

    EnterCriticalSection( &impl->cs );
    impl->closed = TRUE;
    engine = impl->engine;
    timer = impl->timer;
    picture_timer = impl->picture_timer;
    impl->engine = NULL;
    impl->timer = impl->picture_timer = NULL;
    LeaveCriticalSection( &impl->cs );
    close_timer( timer );
    close_timer( picture_timer );
    if (!engine) return;
    IMFMediaEngineEx_Shutdown( engine );
    IMFMediaEngineEx_Release( engine );
}

HRESULT playback_engine_play( struct playback_engine *impl, BOOL play )
{
    IMFMediaEngineEx *engine;
    INT64 position;
    HRESULT hr;

    if (!(engine = get_engine( impl ))) return MF_E_SHUTDOWN;
    if (play && IMFMediaEngineEx_IsPaused( engine ))
    {
        /* The clock starts now for a seek made while it was paused, see check_seek(). The question ends an older seek that nobody asked about. */
        playback_engine_get_position( impl, &position );
        EnterCriticalSection( &impl->cs );
        impl->seek_time = GetTickCount64();
        LeaveCriticalSection( &impl->cs );
    }
    hr = play ? IMFMediaEngineEx_Play( engine ) : IMFMediaEngineEx_Pause( engine );
    IMFMediaEngineEx_Release( engine );
    if (FAILED(hr)) WARN( "engine %p, play %d, hr %#lx.\n", impl, play, hr );
    return hr;
}

void playback_engine_set_volume( struct playback_engine *impl, DOUBLE volume, BOOL muted )
{
    IMFMediaEngineEx *engine;

    if (!(engine = get_engine( impl ))) return;
    IMFMediaEngineEx_SetVolume( engine, volume );
    IMFMediaEngineEx_SetMuted( engine, muted );
    IMFMediaEngineEx_Release( engine );
}

void playback_engine_set_rate( struct playback_engine *impl, DOUBLE rate )
{
    IMFMediaEngineEx *engine;
    HRESULT hr;

    if (!(engine = get_engine( impl ))) return;
    if (rate < 0.0)
    {
        FIXME( "rate %f: playing backwards is not supported, it stands still.\n", rate );
        rate = 0.0;
    }
    EnterCriticalSection( &impl->cs );
    impl->rate = rate;
    impl->seek_rate = max( impl->seek_rate, rate );
    if (impl->pictures && impl->picture_timer)
    {
        LARGE_INTEGER due = {.QuadPart = -10000};
        FILETIME time = {due.LowPart, due.HighPart};
        SetThreadpoolTimer( impl->picture_timer, &time, get_picture_tick( impl ), 0 );
    }
    LeaveCriticalSection( &impl->cs );
    if (FAILED(hr = IMFMediaEngineEx_SetPlaybackRate( engine, rate ))) WARN( "engine %p, rate %f, hr %#lx.\n", impl, rate, hr );
    IMFMediaEngineEx_Release( engine );
}

/* On Windows the new position is told at once. The media engine tells the old one until its clock has started anew, also with "seeked". */
#define SEEK_MAX_MS 2000

HRESULT playback_engine_set_position( struct playback_engine *impl, INT64 position )
{
    IMFMediaEngineEx *engine;
    INT64 duration;
    HRESULT hr;

    if (!(engine = get_engine( impl ))) return MF_E_SHUTDOWN;
    if ((duration = get_duration( engine )) && position > duration) position = duration;
    EnterCriticalSection( &impl->cs );
    impl->seeking = TRUE;
    impl->seek_target = position;
    impl->seek_time = GetTickCount64();
    impl->seek_rate = impl->rate;
    LeaveCriticalSection( &impl->cs );
    if (FAILED(hr = IMFMediaEngineEx_SetCurrentTime( engine, position / 10000000.0 )))
    {
        EnterCriticalSection( &impl->cs );
        impl->seeking = FALSE;
        LeaveCriticalSection( &impl->cs );
    }
    IMFMediaEngineEx_Release( engine );
    return hr;
}

/* In the critical section: where the last seek went, as long as the media engine is not there. The upper limit is the time that can have
 * been played since then.
 * While it is paused the media engine tells the target at once, but its clock has the old time again when it is played: the seek is not over. */
static INT64 check_seek( struct playback_engine *impl, INT64 position, BOOL paused )
{
    static const INT64 tolerance = 2500000;
    INT64 elapsed;

    if (!impl->seeking) return position;
    if (paused && position >= impl->seek_target - 1 && position <= impl->seek_target + 1) return impl->seek_target;
    elapsed = (GetTickCount64() - impl->seek_time) * 10000;
    if (elapsed < SEEK_MAX_MS * 10000 && (position < impl->seek_target || position > impl->seek_target + elapsed * impl->seek_rate + tolerance)) return impl->seek_target;
    impl->seeking = FALSE;
    return position;
}

BOOL playback_engine_get_position( struct playback_engine *impl, INT64 *position )
{
    IMFMediaEngineEx *engine;
    double seconds;
    INT64 duration;
    BOOL paused;

    if (!(engine = get_engine( impl ))) return FALSE;
    paused = IMFMediaEngineEx_IsPaused( engine );
    seconds = IMFMediaEngineEx_GetCurrentTime( engine );
    duration = get_duration( engine );
    IMFMediaEngineEx_Release( engine );
    EnterCriticalSection( &impl->cs );
    *position = check_seek( impl, seconds > 0.0 ? (INT64)(seconds * 10000000.0 + 0.5) : 0, paused );
    /* The clock runs on when the sound is over and pictures are still to come. */
    if (duration && *position > duration)
    {
        if (!impl->late && *position > duration + 10000000)
        {
            WARN( "engine %p: no end 1 s after the duration, %I64d, %ux%u, pictures taken %I64u ms ago.\n", impl, duration, impl->width, impl->height,
                  GetTickCount64() - impl->picture_time );
            impl->late = TRUE;
        }
        *position = duration;
    }
    else impl->late = FALSE;
    LeaveCriticalSection( &impl->cs );
    return TRUE;
}

void playback_engine_get_video_size( struct playback_engine *impl, UINT32 *width, UINT32 *height )
{
    EnterCriticalSection( &impl->cs );
    *width = impl->width;
    *height = impl->height;
    LeaveCriticalSection( &impl->cs );
}

static HRESULT create_frame( struct playback_engine *impl, UINT32 width, UINT32 height )
{
    IWICImagingFactory *factory;
    HRESULT hr;

    if (impl->frame) return S_OK;
    if (FAILED(hr = CoCreateInstance( &CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory, (void **)&factory ))) return hr;
    hr = IWICImagingFactory_CreateBitmap( factory, width, height, &GUID_WICPixelFormat32bppBGR, WICBitmapCacheOnLoad, &impl->frame );
    IWICImagingFactory_Release( factory );
    return hr;
}

HRESULT playback_engine_copy_frame( struct playback_engine *impl, BYTE *bits, UINT32 stride, UINT32 width, UINT32 height, INT64 *time )
{
    IMFMediaEngineEx *engine;
    UINT32 own_width, own_height;
    LONGLONG pts;
    HRESULT hr;

    playback_engine_get_video_size( impl, &own_width, &own_height );
    if (!own_width || !own_height) return S_FALSE;
    if (width != own_width || height != own_height || stride / 4 < width) return E_INVALIDARG;
    EnterCriticalSection( &impl->cs );
    impl->picture_time = GetTickCount64();
    LeaveCriticalSection( &impl->cs );
    if (!(engine = get_engine( impl ))) return S_FALSE;
    if (SUCCEEDED(hr = IMFMediaEngineEx_OnVideoStreamTick( engine, &pts )))
    {
        /* the first picture of all has the time 0 */
        if (hr != S_OK || pts + 1 == *time) hr = S_FALSE;
        else
        {
            RECT rect = { 0, 0, width, height };
            WICRect all = { 0, 0, width, height };

            AcquireSRWLockExclusive( &impl->frame_lock );
            if (SUCCEEDED(hr = create_frame( impl, width, height )) &&
                SUCCEEDED(hr = IMFMediaEngineEx_TransferVideoFrame( engine, (IUnknown *)impl->frame, NULL, &rect, NULL )) &&
                SUCCEEDED(hr = IWICBitmap_CopyPixels( impl->frame, &all, stride, stride * height, bits )))
                *time = pts + 1;
            ReleaseSRWLockExclusive( &impl->frame_lock );
        }
    }
    IMFMediaEngineEx_Release( engine );
    return hr;
}

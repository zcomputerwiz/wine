/* WinRT Windows.Media.Playback.MediaPlayer Implementation
 *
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

#include "initguid.h"
#include "private.h"
#include "mferror.h"
#include "wincodec.h" /* its identifiers, for engine.c */
#include "wine/weakref.h"
#include "wine/wex_media_frames.h"

#include "wine/list.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(mediaplayer);

/* The settings of a player and what it tells about them. engine.c plays one source, for a list one after the other. The XAML framework gets the
 * pictures of a video by a private interface (wine/wex_media_frames.h). */

/* an event that a thread of the pool has to raise; the state is the new one from then on */
struct change
{
    struct list entry;
    enum media_event event;
    MediaPlayerState state;
    IInspectable *args;
    BOOL of_source; /* about opening the source, so nobody wants it any more when there is another one */
    IMediaPlaybackList *list; /* whose event it is, or NULL for the player's own */
};

struct media_player
{
    IMediaPlayer IMediaPlayer_iface;
    IMediaPlayer2 IMediaPlayer2_iface;
    IMediaPlayer3 IMediaPlayer3_iface;
    IMediaPlayerSource IMediaPlayerSource_iface;
    IMediaPlayerSource2 IMediaPlayerSource2_iface;
    IClosable IClosable_iface;
    IWexMediaPlayerFrames IWexMediaPlayerFrames_iface;
    struct weak_reference_source weak_reference_source;

    CRITICAL_SECTION cs;
    ISystemMediaTransportControls *controls;
    HWND window;
    BOOL closed;

    IMediaPlaybackSource *source; /* only if it was set as one */
    BOOL source_failed;          /* the player has a source that is not open: not yet, or it cannot be opened */
    struct playback_engine *engine; /* of the source; never called in the critical section */
    BOOL ended;                  /* it was played to its end */
    BOOL start_cancelled;        /* Pause() was called while it opened, so AutoPlay does not start it */

    IMediaPlaybackList *list;    /* the source, if it is a list */
    IWeakReference *weak_player; /* ours, for the list */
    IMediaPlaybackItem *item;    /* the engine's */
    IMediaPlaybackItem *shown;   /* the one that was last told as the current one */
    MediaPlaybackItemChangedReason item_reason; /* why it is the engine's */
    IMediaPlaybackItem *wanted;  /* what comes next, until its engine is there */
    MediaPlaybackItemChangedReason wanted_reason;
    BOOL switching;              /* there is a thread for that */
    BOOL list_idle;              /* there is nothing left in the list that could be played */
    UINT32 failures;             /* items that could not be opened, one after the other */

    TimeSpan duration;
    UINT32 video_width, video_height;
    BOOL play_called;            /* only then there is something to pause */
    boolean auto_play, looping, muted;
    DOUBLE volume, rate;
    TimeSpan position;
    MediaPlayerAudioCategory category;
    MediaPlayerAudioDeviceType device_type;
    DOUBLE balance;
    boolean real_time;
    StereoscopicVideoRenderMode render_mode;
    TimeSpan timeline_offset;
    IDeviceInformation *device;
    IInspectable *timeline, *protection;
    MediaPlayerState state;      /* what the program sees */
    MediaPlayerState next_state; /* the one after all changes in the list */

    /* made when they are asked for */
    IMediaPlaybackSession *session;
    IMediaPlaybackCommandManager *commands;
    IMediaBreakManager *breaks;

    struct handler_list handlers;
    struct list changes;
    BOOL delivering;
};

static inline struct media_player *impl_from_IMediaPlayer( IMediaPlayer *iface )
{
    return CONTAINING_RECORD( iface, struct media_player, IMediaPlayer_iface );
}

static void free_change( struct change *change )
{
    if (change->args) IInspectable_Release( change->args );
    if (change->list) IMediaPlaybackList_Release( change->list );
    free( change );
}

static struct change *next_change( struct media_player *impl )
{
    struct change *change = NULL;
    struct list *entry;

    EnterCriticalSection( &impl->cs );
    if ((entry = list_head( &impl->changes )))
    {
        list_remove( entry );
        change = LIST_ENTRY( entry, struct change, entry );
        if (change->event == EVENT_STATE_CHANGED) impl->state = change->state;
    }
    else impl->delivering = FALSE;
    LeaveCriticalSection( &impl->cs );
    return change;
}

static void CALLBACK deliver_changes( TP_CALLBACK_INSTANCE *instance, void *context )
{
    struct media_player *impl = context;
    HRESULT init = RoInitialize( RO_INIT_MULTITHREADED );
    struct change *change;

    while ((change = next_change( impl )))
    {
        IMediaPlaybackSession *session;
        BOOL closed;

        EnterCriticalSection( &impl->cs );
        closed = impl->closed;
        if ((session = impl->session)) IMediaPlaybackSession_AddRef( session );
        LeaveCriticalSection( &impl->cs );

        if (change->list) media_list_raise( change->list, change->event, change->args );
        else if (!closed) handler_list_raise( &impl->handlers, change->event, &impl->IMediaPlayer_iface, change->args );
        if (!change->list && !closed && session) media_session_raise( session, change->event, change->args );
        if (session) IMediaPlaybackSession_Release( session );
        free_change( change );
    }

    IMediaPlayer_Release( &impl->IMediaPlayer_iface );
    if (SUCCEEDED(init)) RoUninitialize();
}

/* in the critical section; takes the reference to args */
static void queue_change( struct media_player *impl, enum media_event event, MediaPlayerState state, IInspectable *args, BOOL of_source )
{
    struct change *change;

    if (!(change = malloc( sizeof(*change) )))
    {
        if (args) IInspectable_Release( args );
        return;
    }
    change->event = event;
    change->state = state;
    change->args = args;
    change->of_source = of_source;
    change->list = NULL;
    if (event >= EVENT_ITEM_FAILED)
    {
        change->list = impl->list;
        IMediaPlaybackList_AddRef( change->list );
    }
    list_add_tail( &impl->changes, &change->entry );
    if (impl->delivering) return;
    IMediaPlayer_AddRef( &impl->IMediaPlayer_iface );
    if (TrySubmitThreadpoolCallback( deliver_changes, impl, NULL )) impl->delivering = TRUE;
    else IMediaPlayer_Release( &impl->IMediaPlayer_iface );
}

/* What is not delivered yet about the source that goes away. The caller frees it outside of the critical section, because the arguments may have the
 * last reference to an item. */
static void drop_source_changes( struct media_player *impl, struct list *dropped )
{
    struct change *change, *next;

    impl->next_state = impl->state;
    LIST_FOR_EACH_ENTRY_SAFE( change, next, &impl->changes, struct change, entry )
    {
        if (change->of_source)
        {
            list_remove( &change->entry );
            list_add_tail( dropped, &change->entry );
        }
        else if (change->event == EVENT_STATE_CHANGED) impl->next_state = change->state;
    }
}

static void free_changes( struct list *changes )
{
    struct change *change, *next;

    LIST_FOR_EACH_ENTRY_SAFE( change, next, changes, struct change, entry )
    {
        list_remove( &change->entry );
        free_change( change );
    }
}

static void queue_state( struct media_player *impl, MediaPlayerState state, BOOL of_source )
{
    if (impl->next_state == state) return;
    impl->next_state = state;
    queue_change( impl, EVENT_STATE_CHANGED, state, NULL, of_source );
}

static void queue_failed( struct media_player *impl, MediaPlayerError error, HRESULT extended, BOOL of_source )
{
    IInspectable *args;

    if (SUCCEEDED(media_player_failed_args_create( error, extended, &args )))
        queue_change( impl, EVENT_MEDIA_FAILED, 0, args, of_source );
}

static void set_rate( struct media_player *impl, DOUBLE rate )
{
    IInspectable *args;

    if (impl->rate == rate) return;
    impl->rate = rate;
    if (SUCCEEDED(media_player_rate_changed_args_create( rate, &args )))
        queue_change( impl, EVENT_RATE_CHANGED, 0, args, FALSE );
}

/* in the critical section: a reference to what plays, or NULL when nothing is open */
static struct playback_engine *get_open_engine( struct media_player *impl )
{
    struct playback_engine *engine;

    if ((engine = impl->source_failed ? NULL : impl->engine)) playback_engine_addref( engine );
    return engine;
}

/* Gives the engine the volume. It may change meanwhile, by another thread or while the source opens: the last value counts.
 * It is never NaN, which would be different from itself. */
static void apply_volume( struct media_player *impl )
{
    struct playback_engine *engine;
    BOOL muted, again;
    DOUBLE volume;

    EnterCriticalSection( &impl->cs );
    engine = get_open_engine( impl );
    volume = impl->volume;
    muted = impl->muted;
    LeaveCriticalSection( &impl->cs );
    if (!engine) return;

    do
    {
        playback_engine_set_volume( engine, volume, muted );
        EnterCriticalSection( &impl->cs );
        again = volume != impl->volume || muted != impl->muted;
        volume = impl->volume;
        muted = impl->muted;
        LeaveCriticalSection( &impl->cs );
    } while (again);
    playback_engine_release( engine );
}

static void apply_rate( struct media_player *impl )
{
    struct playback_engine *engine;
    DOUBLE rate;
    BOOL again;

    EnterCriticalSection( &impl->cs );
    engine = get_open_engine( impl );
    rate = impl->rate;
    LeaveCriticalSection( &impl->cs );
    if (!engine) return;

    do
    {
        playback_engine_set_rate( engine, rate );
        EnterCriticalSection( &impl->cs );
        again = rate != impl->rate;
        rate = impl->rate;
        LeaveCriticalSection( &impl->cs );
    } while (again);
    playback_engine_release( engine );
}

/* Lets the engine play or pause. Play(), Pause() and the engine's events may come at the same time: the last one that was called
 * counts, so a source that has just been opened does not start after Pause(). The caller's own wish is done first in any case: a
 * Play() that overtakes a Pause() finds an engine that plays, which says nothing then, and the player would stay paused for good. */
static void apply_playing( struct media_player *impl, struct playback_engine *engine, BOOL play )
{
    BOOL again;

    do
    {
        playback_engine_play( engine, play );
        EnterCriticalSection( &impl->cs );
        again = play != impl->play_called;
        play = impl->play_called;
        LeaveCriticalSection( &impl->cs );
    } while (again);
}

/* gives up the reference, too */
static void close_engine( struct playback_engine *engine )
{
    if (!engine) return;
    playback_engine_close( engine );
    playback_engine_release( engine );
}

/* What a player held for a list, to be released outside of the critical section. */
struct list_state
{
    IMediaPlaybackList *list;
    IMediaPlaybackItem *item, *shown, *wanted;
};

static void release_list_state( struct list_state *state )
{
    if (state->item) IMediaPlaybackItem_Release( state->item );
    if (state->shown) IMediaPlaybackItem_Release( state->shown );
    if (state->wanted) IMediaPlaybackItem_Release( state->wanted );
    if (state->list) IMediaPlaybackList_Release( state->list );
}

/* in the critical section */
static void queue_current_changed( struct media_player *impl, IMediaPlaybackItem *old_item, IMediaPlaybackItem *new_item,
                                   MediaPlaybackItemChangedReason reason, BOOL of_source )
{
    IInspectable *args = item_changed_args_create( old_item, new_item, reason );
    if (args) queue_change( impl, EVENT_CURRENT_ITEM_CHANGED, 0, args, of_source );
}

/* in the critical section: the player has nothing to do with its list any more */
static void leave_list( struct media_player *impl, struct list_state *state, BOOL tell )
{
    memset( state, 0, sizeof(*state) );
    if (!impl->list) return;
    if (impl->shown && tell) queue_current_changed( impl, impl->shown, NULL, MediaPlaybackItemChangedReason_AppRequested, FALSE );
    media_list_clear_player( impl->list, impl->weak_player );
    state->list = impl->list;
    state->item = impl->item;
    state->shown = impl->shown;
    state->wanted = impl->wanted;
    impl->list = NULL;
    impl->item = impl->shown = impl->wanted = NULL;
    impl->list_idle = FALSE;
    impl->failures = 0;
}

/* An engine cannot be closed in one of its own calls, so a thread of the pool goes from one item to the next. */
static void CALLBACK switch_items( TP_CALLBACK_INSTANCE *instance, void *context )
{
    HRESULT init = RoInitialize( RO_INIT_MULTITHREADED ), hr;
    struct media_player *impl = context;
    struct playback_engine *engine, *old_engine;
    MediaPlaybackItemChangedReason reason;
    IMediaPlaybackItem *item, *old_item, *wanted;
    IMediaPlaybackList *list;

    for (;;)
    {
        list = NULL;
        EnterCriticalSection( &impl->cs );
        /* it stays the wanted one while its engine is made: a move meanwhile goes on from it, and the end of the one before does not count */
        if ((item = impl->wanted))
        {
            IMediaPlaybackItem_AddRef( item );
            list = impl->list;
            IMediaPlaybackList_AddRef( list );
        }
        else impl->switching = FALSE;
        LeaveCriticalSection( &impl->cs );
        if (!item) break;

        TRACE( "impl %p, item %p.\n", impl, item );
        old_engine = NULL;
        old_item = item;
        if (FAILED(hr = playback_engine_create( &impl->IMediaPlayer_iface, (IUnknown *)item, &engine ))) engine = NULL;
        EnterCriticalSection( &impl->cs );
        reason = impl->wanted_reason;
        /* another list may want the same item: that is for the next round */
        if ((wanted = impl->list == list ? impl->wanted : NULL) == item) impl->wanted = NULL;
        if (engine && !impl->closed && wanted == item)
        {
            old_engine = impl->engine;
            impl->engine = engine;
            playback_engine_addref( engine );
            old_item = impl->item;
            impl->item = item;
            impl->item_reason = reason;
            impl->source_failed = TRUE; /* not open yet */
            impl->ended = FALSE;
            impl->position.Duration = 0;
        }
        else hr = E_ABORT;
        LeaveCriticalSection( &impl->cs );

        close_engine( old_engine );
        if (old_item) IMediaPlaybackItem_Release( old_item );
        if (wanted == item) IMediaPlaybackItem_Release( wanted );
        if (engine)
        {
            if (SUCCEEDED(hr) && FAILED(hr = playback_engine_open( engine )))
                media_player_engine_event( &impl->IMediaPlayer_iface, engine, ENGINE_FAILED, hr, MediaPlayerError_Unknown, 0 );
            playback_engine_release( engine );
        }
        IMediaPlaybackList_Release( list );
    }

    IMediaPlayer_Release( &impl->IMediaPlayer_iface );
    if (SUCCEEDED(init)) RoUninitialize();
}

/* In the critical section; takes the reference to the item, and gives back the one that is not wanted any more, for a release outside. */
static IMediaPlaybackItem *want_item( struct media_player *impl, IMediaPlaybackItem *item, MediaPlaybackItemChangedReason reason )
{
    IMediaPlaybackItem *old = impl->wanted;

    impl->wanted = item;
    impl->wanted_reason = reason;
    impl->list_idle = FALSE;
    if (!impl->switching)
    {
        IMediaPlayer_AddRef( &impl->IMediaPlayer_iface );
        if (!(impl->switching = TrySubmitThreadpoolCallback( switch_items, impl, NULL )))
        {
            ERR( "no thread for the next item, error %lu.\n", GetLastError() );
            IMediaPlayer_Release( &impl->IMediaPlayer_iface );
        }
    }
    return old;
}

/* tells whether it plays */
BOOL media_player_engine_event( IMediaPlayer *player, struct playback_engine *engine, enum engine_event event, HRESULT hr,
                                MediaPlayerError error, INT64 duration )
{
    struct media_player *impl = impl_from_IMediaPlayer( player );
    BOOL current, playing, first, resized, play = FALSE, again = FALSE, stop = FALSE;
    UINT32 width, height;
    IMediaPlaybackItem *next, *old = NULL, *old_wanted = NULL;
    IInspectable *args;
    INT64 position = 0;

    TRACE( "player %p, engine %p, event %d, hr %#lx, error %d, duration %s.\n", player, engine, event, hr, error, wine_dbgstr_longlong( duration ) );

    playback_engine_get_video_size( engine, &width, &height );
    EnterCriticalSection( &impl->cs );
    current = !impl->closed && impl->engine == engine;
    /* another item was asked for meanwhile: this one is not told any more, and nobody has to look for the next one */
    if (current && impl->wanted && (event == ENGINE_OPENED || event == ENGINE_ENDED || event == ENGINE_FAILED)) current = FALSE;
    if (current) switch (event)
    {
    case ENGINE_OPENED:
        /* only the first item of a list opens the player */
        first = !impl->list || impl->next_state == MediaPlayerState_Opening;
        impl->source_failed = FALSE;
        impl->duration.Duration = duration;
        /* told last, but known from the first event on */
        resized = impl->video_width != width || impl->video_height != height;
        impl->video_width = width;
        impl->video_height = height;
        if (impl->list)
        {
            impl->failures = 0;
            if ((args = item_opened_args_create( impl->item ))) queue_change( impl, EVENT_ITEM_OPENED, 0, args, TRUE );
            media_list_set_current( impl->list, impl->item );
            queue_current_changed( impl, impl->shown, impl->item, impl->item_reason, TRUE );
            old = impl->shown;
            impl->shown = impl->item;
            IMediaPlaybackItem_AddRef( impl->shown );
        }
        queue_change( impl, EVENT_DURATION_CHANGED, 0, NULL, TRUE );
        if (first)
        {
            queue_state( impl, MediaPlayerState_Paused, TRUE );
            queue_change( impl, EVENT_MEDIA_OPENED, 0, NULL, TRUE );
        }
        if (resized) queue_change( impl, EVENT_VIDEO_SIZE_CHANGED, 0, NULL, TRUE );
        position = impl->position.Duration;
        /* from now on it is like after Play() */
        if ((play = impl->play_called || (first && impl->auto_play && !impl->start_cancelled)))
        {
            impl->play_called = TRUE;
            queue_change( impl, EVENT_POSITION_CHANGED, 0, NULL, TRUE );
        }
        break;
    case ENGINE_FAILED:
        impl->source_failed = TRUE;
        if (impl->list)
        {
            /* the numbers are the same */
            if ((args = item_failed_args_create( impl->item, (MediaPlaybackItemErrorCode)error, hr ))) queue_change( impl, EVENT_ITEM_FAILED, 0, args, TRUE );
            next = NULL;
            if (++impl->failures < media_list_count( impl->list ))
                next = media_list_pick( impl->list, LIST_NEXT, impl->item, 0, media_list_repeats( impl->list ) );
            if (next)
            {
                old_wanted = want_item( impl, next, impl->item_reason );
                break;
            }
            impl->list_idle = TRUE;
            if (impl->next_state == MediaPlayerState_Opening) break; /* it goes on when there is another item */
            impl->ended = TRUE;
            impl->play_called = FALSE;
            queue_state( impl, MediaPlayerState_Paused, TRUE );
            queue_change( impl, EVENT_MEDIA_ENDED, 0, NULL, TRUE );
            break;
        }
        queue_state( impl, MediaPlayerState_Closed, TRUE );
        queue_failed( impl, error, hr, TRUE );
        break;
    case ENGINE_PLAYING:
        /* Pause() may have been called since */
        if (!impl->play_called) break;
        impl->ended = FALSE;
        queue_state( impl, MediaPlayerState_Playing, TRUE );
        break;
    case ENGINE_TICK:
        /* one is as good as ten when a handler of the program takes long */
        if (impl->play_called && impl->next_state == MediaPlayerState_Playing && list_empty( &impl->changes ))
            queue_change( impl, EVENT_POSITION_CHANGED, 0, NULL, TRUE );
        break;
    case ENGINE_ENDED:
        if ((again = impl->looping))
        {
            if (impl->list) queue_current_changed( impl, impl->item, impl->item, MediaPlaybackItemChangedReason_EndOfStream, TRUE );
            break;
        }
        if (impl->list && (next = media_list_pick( impl->list, LIST_NEXT, impl->item, 0, media_list_repeats( impl->list ) )))
        {
            old_wanted = want_item( impl, next, MediaPlaybackItemChangedReason_EndOfStream );
            break;
        }
        impl->list_idle = TRUE;
        stop = TRUE; /* the engine would go on after the next seek */
        impl->ended = TRUE;
        impl->play_called = FALSE;
        impl->position = impl->duration;
        queue_change( impl, EVENT_POSITION_CHANGED, 0, NULL, TRUE );
        queue_state( impl, MediaPlayerState_Paused, TRUE );
        queue_change( impl, EVENT_MEDIA_ENDED, 0, NULL, TRUE );
        break;
    case ENGINE_SEEKED:
        /* also at each round of a loop, as on Windows */
        queue_change( impl, EVENT_SEEK_COMPLETED, 0, NULL, TRUE );
        break;
    }
    playing = current && impl->play_called;
    LeaveCriticalSection( &impl->cs );
    if (old) IMediaPlaybackItem_Release( old );
    if (old_wanted) IMediaPlaybackItem_Release( old_wanted );
    if (!current) return FALSE;

    if (event == ENGINE_OPENED)
    {
        apply_volume( impl );
        apply_rate( impl );
    }
    if (position) playback_engine_set_position( engine, position );
    if (again) playback_engine_set_position( engine, 0 );
    if (play || stop || (again && playing)) apply_playing( impl, engine, !stop );
    return playing;
}

/* a closed player has no values any more */
static HRESULT get_value( struct media_player *impl, void *value, const void *member, SIZE_T size )
{
    HRESULT hr = E_ABORT;

    TRACE( "impl %p, value %p.\n", impl, value );

    EnterCriticalSection( &impl->cs );
    if (!impl->closed)
    {
        memcpy( value, member, size );
        hr = S_OK;
    }
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static HRESULT put_value( struct media_player *impl, void *member, const void *value, SIZE_T size )
{
    HRESULT hr = E_ABORT;

    TRACE( "impl %p, value %p.\n", impl, value );

    EnterCriticalSection( &impl->cs );
    if (!impl->closed)
    {
        memcpy( member, value, size );
        hr = S_OK;
    }
    LeaveCriticalSection( &impl->cs );
    return hr;
}

/* no error after Close(), only nothing */
static HRESULT get_object( struct media_player *impl, IUnknown **member, IUnknown **value )
{
    EnterCriticalSection( &impl->cs );
    if ((*value = *member)) IUnknown_AddRef( *value );
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT put_object( struct media_player *impl, IUnknown **member, IUnknown *value )
{
    IUnknown *old = value;
    HRESULT hr = E_ABORT;

    if (value) IUnknown_AddRef( value );
    EnterCriticalSection( &impl->cs );
    if (!impl->closed)
    {
        old = *member;
        *member = value;
        hr = S_OK;
    }
    LeaveCriticalSection( &impl->cs );
    if (old) IUnknown_Release( old );
    return hr;
}

/* object is what has to be opened or NULL, source what the program gets back as the source */
static HRESULT set_source( struct media_player *impl, IUnknown *object, IMediaPlaybackSource *source )
{
    struct playback_engine *old_engine = NULL, *engine = NULL;
    IMediaPlaybackSource *old = source;
    IMediaPlaybackList *list = NULL;
    struct list_state old_list = {0};
    struct list dropped = LIST_INIT( dropped );
    IMediaPlaybackItem *item, *old_wanted = NULL;
    HRESULT hr = S_OK, opened;

    if (source) IMediaPlaybackSource_AddRef( source );
    if (object) list = media_list_from_object( object );
    if (object && !list && FAILED(hr = playback_engine_create( &impl->IMediaPlayer_iface, object, &engine )))
    {
        if (source) IMediaPlaybackSource_Release( source );
        return hr;
    }
    EnterCriticalSection( &impl->cs );
    if (impl->closed)
    {
        old_engine = engine;
        engine = NULL;
        hr = E_ABORT;
    }
    else
    {
        old_engine = impl->engine;
        if ((impl->engine = engine)) playback_engine_addref( engine );
        old = impl->source;
        impl->source = source;
        drop_source_changes( impl, &dropped );
        leave_list( impl, &old_list, TRUE );
        /* one source that failed is closed already; a list may be between two items, or have none left */
        if (!object && (old_list.list || impl->next_state == MediaPlayerState_Opening || (old_engine && !impl->source_failed)))
            queue_state( impl, MediaPlayerState_Closed, TRUE );
        if (old_list.list || (old_engine && !impl->source_failed))
        {
            impl->play_called = FALSE;
            impl->position.Duration = 0;
        }
        impl->duration.Duration = 0;
        impl->video_width = impl->video_height = 0;
        impl->ended = FALSE;
        impl->start_cancelled = FALSE;
        queue_change( impl, EVENT_SOURCE_CHANGED, 0, NULL, FALSE );
        if (!object && impl->source_failed && impl->play_called) queue_change( impl, EVENT_POSITION_CHANGED, 0, NULL, FALSE );
        if (impl->source_failed) impl->play_called = FALSE; /* that was for the one before */
        set_rate( impl, 1.0 );
        if ((impl->source_failed = !!object)) queue_state( impl, MediaPlayerState_Opening, TRUE );
        if (list)
        {
            impl->list = list;
            IMediaPlaybackList_AddRef( list );
            media_list_set_player( list, impl->weak_player );
            if ((item = media_list_pick( list, LIST_FIRST, NULL, 0, FALSE )))
                old_wanted = want_item( impl, item, MediaPlaybackItemChangedReason_InitialItem );
            else impl->list_idle = TRUE;
        }
    }
    LeaveCriticalSection( &impl->cs );
    close_engine( old_engine );
    free_changes( &dropped );
    release_list_state( &old_list );
    if (old_wanted) IMediaPlaybackItem_Release( old_wanted );
    if (engine)
    {
        if (FAILED(opened = playback_engine_open( engine )))
            media_player_engine_event( &impl->IMediaPlayer_iface, engine, ENGINE_FAILED, opened, MediaPlayerError_Unknown, 0 );
        playback_engine_release( engine );
    }
    if (list) IMediaPlaybackList_Release( list );
    if (old) IMediaPlaybackSource_Release( old );
    return hr;
}

BOOL media_player_has_rates( IMediaPlayer *player )
{
    struct media_player *impl = impl_from_IMediaPlayer( player );
    struct playback_engine *engine;

    EnterCriticalSection( &impl->cs );
    engine = get_open_engine( impl );
    LeaveCriticalSection( &impl->cs );
    if (engine) playback_engine_release( engine );
    return !!engine;
}

void media_player_get_video_size( IMediaPlayer *player, UINT32 *width, UINT32 *height )
{
    struct media_player *impl = impl_from_IMediaPlayer( player );

    EnterCriticalSection( &impl->cs );
    *width = impl->video_width;
    *height = impl->video_height;
    LeaveCriticalSection( &impl->cs );
}

BOOL media_player_is_closed( IMediaPlayer *player )
{
    struct media_player *impl = impl_from_IMediaPlayer( player );
    BOOL closed;

    EnterCriticalSection( &impl->cs );
    closed = impl->closed;
    LeaveCriticalSection( &impl->cs );
    return closed;
}

HRESULT media_player_move( IMediaPlayer *player, IMediaPlaybackList *list, enum list_move move, UINT32 index, IMediaPlaybackItem **item )
{
    struct media_player *impl = impl_from_IMediaPlayer( player );
    IMediaPlaybackItem *next, *old = NULL;
    HRESULT hr = S_OK;

    *item = NULL;
    EnterCriticalSection( &impl->cs );
    if (impl->closed || impl->list != list) hr = MF_E_INVALIDREQUEST;
    /* from the last one that was asked for; at the ends it goes on at the other one, whether the list repeats or not */
    else if (!(next = media_list_pick( list, move, impl->wanted ? impl->wanted : impl->item, index, TRUE )))
        hr = move == LIST_AT ? MF_E_INVALIDINDEX : MF_E_INVALIDREQUEST;
    else
    {
        *item = next;
        IMediaPlaybackItem_AddRef( next );
        impl->failures = 0;
        media_list_set_current( list, NULL );
        old = want_item( impl, next, MediaPlaybackItemChangedReason_AppRequested );
    }
    LeaveCriticalSection( &impl->cs );
    if (old) IMediaPlaybackItem_Release( old );
    return hr;
}

void media_player_list_changed( IMediaPlayer *player, IMediaPlaybackList *list )
{
    struct media_player *impl = impl_from_IMediaPlayer( player );
    IMediaPlaybackItem *next, *old_wanted = NULL, *old_item = NULL, *old_shown = NULL, *dropped = NULL;
    struct playback_engine *old_engine = NULL;

    EnterCriticalSection( &impl->cs );
    if (!impl->closed && impl->list == list)
    {
        impl->failures = 0;
        if (impl->wanted && !media_list_contains( list, impl->wanted ))
        {
            if ((next = media_list_pick( list, LIST_FIRST, NULL, 0, FALSE ))) IMediaPlaybackItem_Release( next );
            else
            {
                /* it was removed before it was open, and there is no other; the one that plays may be a disabled one, and goes on */
                dropped = impl->wanted;
                impl->wanted = NULL;
                if (!impl->item || impl->ended) impl->list_idle = TRUE;
            }
        }
        if (impl->wanted)
        {
            if (!media_list_contains( list, impl->wanted ) && (next = media_list_pick( list, LIST_FIRST, NULL, 0, FALSE )))
                old_wanted = want_item( impl, next, impl->wanted_reason );
        }
        else if (impl->item && !media_list_contains( list, impl->item ))
        {
            if ((next = media_list_pick( list, LIST_NEXT, impl->item, 0, FALSE )))
                old_wanted = want_item( impl, next, MediaPlaybackItemChangedReason_AppRequested );
            else
            {
                old_engine = impl->engine;
                old_item = impl->item;
                old_shown = impl->shown;
                impl->engine = NULL;
                impl->item = impl->shown = NULL;
                impl->source_failed = impl->list_idle = TRUE;
                impl->position.Duration = 0; /* but if it played, it plays the next one that comes */
                media_list_set_current( list, NULL );
                if (impl->next_state != MediaPlayerState_Opening) queue_state( impl, MediaPlayerState_Paused, TRUE );
                if (old_shown) queue_current_changed( impl, old_shown, NULL, MediaPlaybackItemChangedReason_AppRequested, TRUE );
            }
        }
        else if (impl->list_idle && (next = media_list_pick( list, impl->item ? LIST_NEXT : LIST_FIRST, impl->item, 0, FALSE )))
            old_wanted = want_item( impl, next, impl->ended ? MediaPlaybackItemChangedReason_EndOfStream :
                                    impl->next_state == MediaPlayerState_Opening ? MediaPlaybackItemChangedReason_InitialItem :
                                    MediaPlaybackItemChangedReason_AppRequested );
    }
    LeaveCriticalSection( &impl->cs );
    close_engine( old_engine );
    if (dropped) IMediaPlaybackItem_Release( dropped );
    if (old_wanted) IMediaPlaybackItem_Release( old_wanted );
    if (old_item) IMediaPlaybackItem_Release( old_item );
    if (old_shown) IMediaPlaybackItem_Release( old_shown );
}

/* tell is not possible any more in the last release */
static void media_player_close( struct media_player *impl, BOOL tell )
{
    struct list_state list;
    ISystemMediaTransportControls *controls;
    IInspectable *timeline, *protection;
    struct playback_engine *engine;
    IMediaPlaybackSource *source;
    IDeviceInformation *device;
    HWND window;

    EnterCriticalSection( &impl->cs );
    leave_list( impl, &list, tell );
    impl->closed = TRUE;
    engine = impl->engine;
    impl->engine = NULL;
    controls = impl->controls;
    window = impl->window;
    source = impl->source;
    device = impl->device;
    timeline = impl->timeline;
    protection = impl->protection;
    impl->controls = NULL;
    impl->window = NULL;
    impl->source = NULL;
    impl->device = NULL;
    impl->timeline = impl->protection = NULL;
    LeaveCriticalSection( &impl->cs );

    close_engine( engine );
    release_list_state( &list );
    if (source) IMediaPlaybackSource_Release( source );
    if (device) IDeviceInformation_Release( device );
    if (timeline) IInspectable_Release( timeline );
    if (protection) IInspectable_Release( protection );

    if (controls) ISystemMediaTransportControls_Release( controls );
    /* only the thread that made it can destroy it */
    if (window && !DestroyWindow( window )) PostMessageW( window, WM_CLOSE, 0, 0 );
}

static HRESULT WINAPI media_player_QueryInterface( IMediaPlayer *iface, REFIID iid, void **out )
{
    struct media_player *impl = impl_from_IMediaPlayer( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IMediaPlayer ))
        *out = &impl->IMediaPlayer_iface;
    else if (IsEqualGUID( iid, &IID_IMediaPlayer2 ))
        *out = &impl->IMediaPlayer2_iface;
    else if (IsEqualGUID( iid, &IID_IMediaPlayer3 ))
        *out = &impl->IMediaPlayer3_iface;
    else if (IsEqualGUID( iid, &IID_IMediaPlayerSource ))
        *out = &impl->IMediaPlayerSource_iface;
    else if (IsEqualGUID( iid, &IID_IMediaPlayerSource2 ))
        *out = &impl->IMediaPlayerSource2_iface;
    else if (IsEqualGUID( iid, &IID_IClosable ))
        *out = &impl->IClosable_iface;
    else if (IsEqualGUID( iid, &IID_IWexMediaPlayerFrames ))
        *out = &impl->IWexMediaPlayerFrames_iface;
    else if (IsEqualGUID( iid, &IID_IWeakReferenceSource ))
        *out = &impl->weak_reference_source.IWeakReferenceSource_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IUnknown_AddRef( (IUnknown *)*out );
    return S_OK;
}

static ULONG WINAPI media_player_AddRef( IMediaPlayer *iface )
{
    struct media_player *impl = impl_from_IMediaPlayer( iface );
    ULONG ref = weak_reference_strong_add_ref( &impl->weak_reference_source );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI media_player_Release( IMediaPlayer *iface )
{
    struct media_player *impl = impl_from_IMediaPlayer( iface );
    ULONG ref = weak_reference_strong_release( &impl->weak_reference_source );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        media_player_close( impl, FALSE );
        IWeakReference_Release( impl->weak_player );
        free_changes( &impl->changes );
        handler_list_clear( &impl->handlers );
        if (impl->session) IMediaPlaybackSession_Release( impl->session );
        if (impl->commands) IMediaPlaybackCommandManager_Release( impl->commands );
        if (impl->breaks) IMediaBreakManager_Release( impl->breaks );
        impl->cs.DebugInfo->Spare[0] = 0;
        DeleteCriticalSection( &impl->cs );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI media_player_GetIids( IMediaPlayer *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI media_player_GetRuntimeClassName( IMediaPlayer *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.Media.Playback.MediaPlayer";

    TRACE( "iface %p, class_name %p.\n", iface, class_name );
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, class_name );
}

static HRESULT WINAPI media_player_GetTrustLevel( IMediaPlayer *iface, TrustLevel *trust_level )
{
    TRACE( "iface %p, trust_level %p.\n", iface, trust_level );
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI media_player_get_AutoPlay( IMediaPlayer *iface, boolean *value )
{
    struct media_player *impl = impl_from_IMediaPlayer( iface );
    return get_value( impl, value, &impl->auto_play, sizeof(*value) );
}

static HRESULT WINAPI media_player_put_AutoPlay( IMediaPlayer *iface, boolean value )
{
    struct media_player *impl = impl_from_IMediaPlayer( iface );
    return put_value( impl, &impl->auto_play, &value, sizeof(value) );
}

static HRESULT WINAPI media_player_get_NaturalDuration( IMediaPlayer *iface, TimeSpan *value )
{
    struct media_player *impl = impl_from_IMediaPlayer( iface );
    return get_value( impl, value, &impl->duration, sizeof(*value) );
}

static HRESULT WINAPI media_player_get_Position( IMediaPlayer *iface, TimeSpan *value )
{
    struct media_player *impl = impl_from_IMediaPlayer( iface );
    struct playback_engine *engine = NULL;
    HRESULT hr = E_ABORT;

    TRACE( "iface %p, value %p.\n", iface, value );

    EnterCriticalSection( &impl->cs );
    if (!impl->closed)
    {
        *value = impl->position;
        /* at the end it is the duration, whatever the engine says */
        if (!impl->ended) engine = get_open_engine( impl );
        hr = S_OK;
    }
    LeaveCriticalSection( &impl->cs );
    if (engine)
    {
        playback_engine_get_position( engine, &value->Duration );
        playback_engine_release( engine );
    }
    return hr;
}

static HRESULT WINAPI media_player_put_Position( IMediaPlayer *iface, TimeSpan value )
{
    struct media_player *impl = impl_from_IMediaPlayer( iface );
    struct playback_engine *engine = NULL;
    HRESULT hr = E_ABORT;

    TRACE( "iface %p, value %s.\n", iface, wine_dbgstr_longlong( value.Duration ) );

    if (value.Duration < 0) value.Duration = 0;
    EnterCriticalSection( &impl->cs );
    if (!impl->closed)
    {
        impl->position = value;
        if ((engine = get_open_engine( impl ))) impl->ended = FALSE;
        hr = S_OK;
    }
    LeaveCriticalSection( &impl->cs );
    if (engine)
    {
        playback_engine_set_position( engine, value.Duration );
        playback_engine_release( engine );
    }
    return hr;
}

static HRESULT WINAPI media_player_get_BufferingProgress( IMediaPlayer *iface, DOUBLE *value )
{
    static const DOUBLE constant = 1.0;
    return get_value( impl_from_IMediaPlayer( iface ), value, &constant, sizeof(*value) );
}

static HRESULT WINAPI media_player_get_CurrentState( IMediaPlayer *iface, MediaPlayerState *value )
{
    struct media_player *impl = impl_from_IMediaPlayer( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    EnterCriticalSection( &impl->cs );
    *value = impl->closed ? MediaPlayerState_Closed : impl->state;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI media_player_get_CanSeek( IMediaPlayer *iface, boolean *value )
{
    static const boolean constant = TRUE;
    return get_value( impl_from_IMediaPlayer( iface ), value, &constant, sizeof(*value) );
}

static HRESULT WINAPI media_player_get_CanPause( IMediaPlayer *iface, boolean *value )
{
    static const boolean constant = TRUE;
    return get_value( impl_from_IMediaPlayer( iface ), value, &constant, sizeof(*value) );
}

static HRESULT WINAPI media_player_get_IsLoopingEnabled( IMediaPlayer *iface, boolean *value )
{
    struct media_player *impl = impl_from_IMediaPlayer( iface );
    return get_value( impl, value, &impl->looping, sizeof(*value) );
}

static HRESULT WINAPI media_player_put_IsLoopingEnabled( IMediaPlayer *iface, boolean value )
{
    struct media_player *impl = impl_from_IMediaPlayer( iface );
    return put_value( impl, &impl->looping, &value, sizeof(value) );
}

static HRESULT WINAPI media_player_get_IsProtected( IMediaPlayer *iface, boolean *value )
{
    struct media_player *impl = impl_from_IMediaPlayer( iface );
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    EnterCriticalSection( &impl->cs );
    hr = impl->closed ? E_ABORT : E_FAIL; /* nothing is open */
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static HRESULT WINAPI media_player_get_IsMuted( IMediaPlayer *iface, boolean *value )
{
    struct media_player *impl = impl_from_IMediaPlayer( iface );
    return get_value( impl, value, &impl->muted, sizeof(*value) );
}

static HRESULT WINAPI media_player_put_IsMuted( IMediaPlayer *iface, boolean value )
{
    struct media_player *impl = impl_from_IMediaPlayer( iface );
    HRESULT hr = S_OK;

    TRACE( "iface %p, value %d.\n", iface, value );

    EnterCriticalSection( &impl->cs );
    if (impl->closed) hr = E_ABORT;
    else if (impl->muted != !!value)
    {
        impl->muted = !!value;
        queue_change( impl, EVENT_MUTED_CHANGED, 0, NULL, FALSE );
        queue_change( impl, EVENT_VOLUME_CHANGED, 0, NULL, FALSE );
    }
    LeaveCriticalSection( &impl->cs );
    apply_volume( impl );
    return hr;
}

static HRESULT WINAPI media_player_get_PlaybackRate( IMediaPlayer *iface, DOUBLE *value )
{
    struct media_player *impl = impl_from_IMediaPlayer( iface );
    return get_value( impl, value, &impl->rate, sizeof(*value) );
}

/* from an eighth to eight times, in both directions, or 0 */
static HRESULT WINAPI media_player_put_PlaybackRate( IMediaPlayer *iface, DOUBLE value )
{
    struct media_player *impl = impl_from_IMediaPlayer( iface );
    HRESULT hr = S_OK;

    TRACE( "iface %p, value %lf.\n", iface, value );

    if (value > 8.0) value = 8.0;
    else if (value < -8.0) value = -8.0;
    else if (value > 0.0 && value < 0.125) value = 0.125;
    else if (value < 0.0 && value > -0.125) value = -0.125;

    EnterCriticalSection( &impl->cs );
    if (impl->closed) hr = E_ABORT;
    else set_rate( impl, value );
    LeaveCriticalSection( &impl->cs );
    if (SUCCEEDED(hr)) apply_rate( impl );
    return hr;
}

static HRESULT WINAPI media_player_get_Volume( IMediaPlayer *iface, DOUBLE *value )
{
    struct media_player *impl = impl_from_IMediaPlayer( iface );
    return get_value( impl, value, &impl->volume, sizeof(*value) );
}

/* one that is no volume is not refused here: the failure comes as an event, and the volume stays */
static HRESULT WINAPI media_player_put_Volume( IMediaPlayer *iface, DOUBLE value )
{
    struct media_player *impl = impl_from_IMediaPlayer( iface );
    HRESULT hr = S_OK;

    TRACE( "iface %p, value %lf.\n", iface, value );

    EnterCriticalSection( &impl->cs );
    if (impl->closed) hr = E_ABORT;
    else if (!(value >= 0.0 && value <= 1.0)) queue_failed( impl, MediaPlayerError_Unknown, 0x80700001, FALSE );
    else if (impl->volume != value)
    {
        impl->volume = value;
        queue_change( impl, EVENT_VOLUME_CHANGED, 0, NULL, FALSE );
    }
    LeaveCriticalSection( &impl->cs );
    apply_volume( impl );
    return hr;
}

static HRESULT WINAPI media_player_get_PlaybackMediaMarkers( IMediaPlayer *iface, IPlaybackMediaMarkerSequence **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return media_marker_sequence_create( value );
}

static HRESULT WINAPI media_player_add_MediaOpened( IMediaPlayer *iface, ITypedEventHandler_MediaPlayer_IInspectable *value,
                                                    EventRegistrationToken *token )
{
    return handler_list_add( &impl_from_IMediaPlayer( iface )->handlers, EVENT_MEDIA_OPENED, value, token );
}

static HRESULT WINAPI media_player_remove_MediaOpened( IMediaPlayer *iface, EventRegistrationToken token )
{
    return handler_list_remove( &impl_from_IMediaPlayer( iface )->handlers, EVENT_MEDIA_OPENED, token );
}

static HRESULT WINAPI media_player_add_MediaEnded( IMediaPlayer *iface, ITypedEventHandler_MediaPlayer_IInspectable *value,
                                                   EventRegistrationToken *token )
{
    return handler_list_add( &impl_from_IMediaPlayer( iface )->handlers, EVENT_MEDIA_ENDED, value, token );
}

static HRESULT WINAPI media_player_remove_MediaEnded( IMediaPlayer *iface, EventRegistrationToken token )
{
    return handler_list_remove( &impl_from_IMediaPlayer( iface )->handlers, EVENT_MEDIA_ENDED, token );
}

static HRESULT WINAPI media_player_add_MediaFailed( IMediaPlayer *iface, ITypedEventHandler_MediaPlayer_MediaPlayerFailedEventArgs *value,
                                                    EventRegistrationToken *token )
{
    return handler_list_add( &impl_from_IMediaPlayer( iface )->handlers, EVENT_MEDIA_FAILED, value, token );
}

static HRESULT WINAPI media_player_remove_MediaFailed( IMediaPlayer *iface, EventRegistrationToken token )
{
    return handler_list_remove( &impl_from_IMediaPlayer( iface )->handlers, EVENT_MEDIA_FAILED, token );
}

static HRESULT WINAPI media_player_add_CurrentStateChanged( IMediaPlayer *iface, ITypedEventHandler_MediaPlayer_IInspectable *value,
                                                            EventRegistrationToken *token )
{
    return handler_list_add( &impl_from_IMediaPlayer( iface )->handlers, EVENT_STATE_CHANGED, value, token );
}

static HRESULT WINAPI media_player_remove_CurrentStateChanged( IMediaPlayer *iface, EventRegistrationToken token )
{
    return handler_list_remove( &impl_from_IMediaPlayer( iface )->handlers, EVENT_STATE_CHANGED, token );
}

static HRESULT WINAPI media_player_add_PlaybackMediaMarkerReached( IMediaPlayer *iface, ITypedEventHandler_MediaPlayer_PlaybackMediaMarkerReachedEventArgs *value,
                                                                   EventRegistrationToken *token )
{
    return handler_list_add( &impl_from_IMediaPlayer( iface )->handlers, EVENT_MARKER_REACHED, value, token );
}

static HRESULT WINAPI media_player_remove_PlaybackMediaMarkerReached( IMediaPlayer *iface, EventRegistrationToken token )
{
    return handler_list_remove( &impl_from_IMediaPlayer( iface )->handlers, EVENT_MARKER_REACHED, token );
}

static HRESULT WINAPI media_player_add_MediaPlayerRateChanged( IMediaPlayer *iface, ITypedEventHandler_MediaPlayer_MediaPlayerRateChangedEventArgs *value,
                                                               EventRegistrationToken *token )
{
    return handler_list_add( &impl_from_IMediaPlayer( iface )->handlers, EVENT_RATE_CHANGED, value, token );
}

static HRESULT WINAPI media_player_remove_MediaPlayerRateChanged( IMediaPlayer *iface, EventRegistrationToken token )
{
    return handler_list_remove( &impl_from_IMediaPlayer( iface )->handlers, EVENT_RATE_CHANGED, token );
}

static HRESULT WINAPI media_player_add_VolumeChanged( IMediaPlayer *iface, ITypedEventHandler_MediaPlayer_IInspectable *value,
                                                      EventRegistrationToken *token )
{
    return handler_list_add( &impl_from_IMediaPlayer( iface )->handlers, EVENT_VOLUME_CHANGED, value, token );
}

static HRESULT WINAPI media_player_remove_VolumeChanged( IMediaPlayer *iface, EventRegistrationToken token )
{
    return handler_list_remove( &impl_from_IMediaPlayer( iface )->handlers, EVENT_VOLUME_CHANGED, token );
}

static HRESULT WINAPI media_player_add_SeekCompleted( IMediaPlayer *iface, ITypedEventHandler_MediaPlayer_IInspectable *value,
                                                      EventRegistrationToken *token )
{
    return handler_list_add( &impl_from_IMediaPlayer( iface )->handlers, EVENT_SEEK_COMPLETED, value, token );
}

static HRESULT WINAPI media_player_remove_SeekCompleted( IMediaPlayer *iface, EventRegistrationToken token )
{
    return handler_list_remove( &impl_from_IMediaPlayer( iface )->handlers, EVENT_SEEK_COMPLETED, token );
}

static HRESULT WINAPI media_player_add_BufferingStarted( IMediaPlayer *iface, ITypedEventHandler_MediaPlayer_IInspectable *value,
                                                         EventRegistrationToken *token )
{
    return handler_list_add( &impl_from_IMediaPlayer( iface )->handlers, EVENT_BUFFERING_STARTED, value, token );
}

static HRESULT WINAPI media_player_remove_BufferingStarted( IMediaPlayer *iface, EventRegistrationToken token )
{
    return handler_list_remove( &impl_from_IMediaPlayer( iface )->handlers, EVENT_BUFFERING_STARTED, token );
}

static HRESULT WINAPI media_player_add_BufferingEnded( IMediaPlayer *iface, ITypedEventHandler_MediaPlayer_IInspectable *value,
                                                       EventRegistrationToken *token )
{
    return handler_list_add( &impl_from_IMediaPlayer( iface )->handlers, EVENT_BUFFERING_ENDED, value, token );
}

static HRESULT WINAPI media_player_remove_BufferingEnded( IMediaPlayer *iface, EventRegistrationToken token )
{
    return handler_list_remove( &impl_from_IMediaPlayer( iface )->handlers, EVENT_BUFFERING_ENDED, token );
}

static HRESULT WINAPI media_player_Play( IMediaPlayer *iface )
{
    struct media_player *impl = impl_from_IMediaPlayer( iface );
    struct playback_engine *engine = NULL;
    BOOL from_start = FALSE;
    HRESULT hr = S_OK;

    TRACE( "iface %p.\n", iface );

    EnterCriticalSection( &impl->cs );
    if (impl->closed) hr = E_ABORT;
    else
    {
        impl->play_called = TRUE;
        if (!impl->source_failed && !impl->engine && !impl->list) set_rate( impl, 1.0 ); /* with a source it stays */
        from_start = impl->ended;
        engine = get_open_engine( impl );
    }
    LeaveCriticalSection( &impl->cs );
    /* one that is not open yet is played as soon as it is */
    if (engine)
    {
        if (from_start) playback_engine_set_position( engine, 0 );
        apply_playing( impl, engine, TRUE );
        playback_engine_release( engine );
    }
    return hr;
}

static HRESULT WINAPI media_player_Pause( IMediaPlayer *iface )
{
    struct media_player *impl = impl_from_IMediaPlayer( iface );
    struct playback_engine *engine = NULL;
    HRESULT hr = S_OK;

    TRACE( "iface %p.\n", iface );

    EnterCriticalSection( &impl->cs );
    if (impl->closed) hr = E_ABORT;
    else
    {
        if (impl->play_called && impl->next_state != MediaPlayerState_Paused)
        {
            queue_change( impl, EVENT_POSITION_CHANGED, 0, NULL, FALSE );
            /* one that is opening goes on with that, and is paused when it is open */
            if (impl->next_state != MediaPlayerState_Opening) queue_state( impl, MediaPlayerState_Paused, FALSE );
        }
        impl->play_called = FALSE;
        impl->start_cancelled = TRUE;
        if (!impl->source_failed && !impl->engine && !impl->list) set_rate( impl, 1.0 ); /* with a source it stays */
        engine = get_open_engine( impl );
    }
    LeaveCriticalSection( &impl->cs );
    if (engine)
    {
        apply_playing( impl, engine, FALSE );
        playback_engine_release( engine );
    }
    return hr;
}

static HRESULT WINAPI media_player_SetUriSource( IMediaPlayer *iface, IUriRuntimeClass *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return set_source( impl_from_IMediaPlayer( iface ), (IUnknown *)value, NULL );
}

static const struct IMediaPlayerVtbl media_player_vtbl =
{
    /* IUnknown methods */
    media_player_QueryInterface,
    media_player_AddRef,
    media_player_Release,
    /* IInspectable methods */
    media_player_GetIids,
    media_player_GetRuntimeClassName,
    media_player_GetTrustLevel,
    /* IMediaPlayer methods */
    media_player_get_AutoPlay,
    media_player_put_AutoPlay,
    media_player_get_NaturalDuration,
    media_player_get_Position,
    media_player_put_Position,
    media_player_get_BufferingProgress,
    media_player_get_CurrentState,
    media_player_get_CanSeek,
    media_player_get_CanPause,
    media_player_get_IsLoopingEnabled,
    media_player_put_IsLoopingEnabled,
    media_player_get_IsProtected,
    media_player_get_IsMuted,
    media_player_put_IsMuted,
    media_player_get_PlaybackRate,
    media_player_put_PlaybackRate,
    media_player_get_Volume,
    media_player_put_Volume,
    media_player_get_PlaybackMediaMarkers,
    media_player_add_MediaOpened,
    media_player_remove_MediaOpened,
    media_player_add_MediaEnded,
    media_player_remove_MediaEnded,
    media_player_add_MediaFailed,
    media_player_remove_MediaFailed,
    media_player_add_CurrentStateChanged,
    media_player_remove_CurrentStateChanged,
    media_player_add_PlaybackMediaMarkerReached,
    media_player_remove_PlaybackMediaMarkerReached,
    media_player_add_MediaPlayerRateChanged,
    media_player_remove_MediaPlayerRateChanged,
    media_player_add_VolumeChanged,
    media_player_remove_VolumeChanged,
    media_player_add_SeekCompleted,
    media_player_remove_SeekCompleted,
    media_player_add_BufferingStarted,
    media_player_remove_BufferingStarted,
    media_player_add_BufferingEnded,
    media_player_remove_BufferingEnded,
    media_player_Play,
    media_player_Pause,
    media_player_SetUriSource,
};

DEFINE_IINSPECTABLE( media_player2, IMediaPlayer2, struct media_player, IMediaPlayer_iface )

static HRESULT WINAPI media_player2_get_SystemMediaTransportControls( IMediaPlayer2 *iface, ISystemMediaTransportControls **value )
{
    struct media_player *impl = impl_from_IMediaPlayer2( iface );

    TRACE( "iface %p, value %p\n", iface, value );

    EnterCriticalSection( &impl->cs );
    if ((*value = impl->controls)) ISystemMediaTransportControls_AddRef( *value );
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI media_player2_get_AudioCategory( IMediaPlayer2 *iface, MediaPlayerAudioCategory *value )
{
    struct media_player *impl = impl_from_IMediaPlayer2( iface );
    return get_value( impl, value, &impl->category, sizeof(*value) );
}

static HRESULT WINAPI media_player2_put_AudioCategory( IMediaPlayer2 *iface, MediaPlayerAudioCategory value )
{
    struct media_player *impl = impl_from_IMediaPlayer2( iface );
    BOOL valid = value == MediaPlayerAudioCategory_Other ||
                 (value >= MediaPlayerAudioCategory_Communications && value <= MediaPlayerAudioCategory_Media);
    HRESULT hr;

    TRACE( "iface %p, value %#x.\n", iface, value );

    EnterCriticalSection( &impl->cs );
    if (impl->closed) hr = E_ABORT;
    else if (!valid) hr = E_INVALIDARG;
    else
    {
        impl->category = value;
        hr = S_OK;
    }
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static HRESULT WINAPI media_player2_get_AudioDeviceType( IMediaPlayer2 *iface, MediaPlayerAudioDeviceType *value )
{
    struct media_player *impl = impl_from_IMediaPlayer2( iface );
    return get_value( impl, value, &impl->device_type, sizeof(*value) );
}

static HRESULT WINAPI media_player2_put_AudioDeviceType( IMediaPlayer2 *iface, MediaPlayerAudioDeviceType value )
{
    struct media_player *impl = impl_from_IMediaPlayer2( iface );
    return put_value( impl, &impl->device_type, &value, sizeof(value) );
}

static const struct IMediaPlayer2Vtbl media_player2_vtbl =
{
    /* IUnknown methods */
    media_player2_QueryInterface,
    media_player2_AddRef,
    media_player2_Release,
    /* IInspectable methods */
    media_player2_GetIids,
    media_player2_GetRuntimeClassName,
    media_player2_GetTrustLevel,
    /* IMediaPlayer2 methods */
    media_player2_get_SystemMediaTransportControls,
    media_player2_get_AudioCategory,
    media_player2_put_AudioCategory,
    media_player2_get_AudioDeviceType,
    media_player2_put_AudioDeviceType,
};

DEFINE_IINSPECTABLE( media_player3, IMediaPlayer3, struct media_player, IMediaPlayer_iface )

static HRESULT WINAPI media_player3_add_IsMutedChanged( IMediaPlayer3 *iface,
                                                        ITypedEventHandler_MediaPlayer_IInspectable *value, EventRegistrationToken *token )
{
    TRACE( "iface %p, value %p, token %p.\n", iface, value, token );
    return handler_list_add( &impl_from_IMediaPlayer3( iface )->handlers, EVENT_MUTED_CHANGED, value, token );
}

static HRESULT WINAPI media_player3_remove_IsMutedChanged( IMediaPlayer3 *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return handler_list_remove( &impl_from_IMediaPlayer3( iface )->handlers, EVENT_MUTED_CHANGED, token );
}

static HRESULT WINAPI media_player3_add_SourceChanged( IMediaPlayer3 *iface,
                                                       ITypedEventHandler_MediaPlayer_IInspectable *value, EventRegistrationToken *token )
{
    TRACE( "iface %p, value %p, token %p.\n", iface, value, token );
    return handler_list_add( &impl_from_IMediaPlayer3( iface )->handlers, EVENT_SOURCE_CHANGED, value, token );
}

static HRESULT WINAPI media_player3_remove_SourceChanged( IMediaPlayer3 *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return handler_list_remove( &impl_from_IMediaPlayer3( iface )->handlers, EVENT_SOURCE_CHANGED, token );
}

static HRESULT WINAPI media_player3_get_AudioBalance( IMediaPlayer3 *iface, DOUBLE *value )
{
    struct media_player *impl = impl_from_IMediaPlayer3( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    return get_value( impl, value, &impl->balance, sizeof(*value) );
}

static HRESULT WINAPI media_player3_put_AudioBalance( IMediaPlayer3 *iface, DOUBLE value )
{
    struct media_player *impl = impl_from_IMediaPlayer3( iface );

    TRACE( "iface %p, value %f.\n", iface, value );
    if (!(value >= -1.0 && value <= 1.0)) return media_player_is_closed( &impl->IMediaPlayer_iface ) ? E_ABORT : 0x80700001;
    return put_value( impl, &impl->balance, &value, sizeof(value) );
}

static HRESULT WINAPI media_player3_get_RealTimePlayback( IMediaPlayer3 *iface, boolean *value )
{
    struct media_player *impl = impl_from_IMediaPlayer3( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    return get_value( impl, value, &impl->real_time, sizeof(*value) );
}

static HRESULT WINAPI media_player3_put_RealTimePlayback( IMediaPlayer3 *iface, boolean value )
{
    struct media_player *impl = impl_from_IMediaPlayer3( iface );

    TRACE( "iface %p, value %d.\n", iface, value );
    return put_value( impl, &impl->real_time, &value, sizeof(value) );
}

static HRESULT WINAPI media_player3_get_StereoscopicVideoRenderMode( IMediaPlayer3 *iface, StereoscopicVideoRenderMode *value )
{
    struct media_player *impl = impl_from_IMediaPlayer3( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    return get_value( impl, value, &impl->render_mode, sizeof(*value) );
}

static HRESULT WINAPI media_player3_put_StereoscopicVideoRenderMode( IMediaPlayer3 *iface, StereoscopicVideoRenderMode value )
{
    struct media_player *impl = impl_from_IMediaPlayer3( iface );

    TRACE( "iface %p, value %d.\n", iface, value );
    return put_value( impl, &impl->render_mode, &value, sizeof(value) );
}

static HRESULT WINAPI media_player3_get_BreakManager( IMediaPlayer3 *iface, IMediaBreakManager **value )
{
    struct media_player *impl = impl_from_IMediaPlayer3( iface );
    HRESULT hr = S_OK;

    TRACE( "iface %p, value %p.\n", iface, value );
    *value = NULL;
    EnterCriticalSection( &impl->cs );
    if (!impl->breaks) hr = media_break_manager_create( &impl->IMediaPlayer_iface, &impl->breaks );
    if (impl->breaks) IMediaBreakManager_AddRef( (*value = impl->breaks) );
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static HRESULT WINAPI media_player3_get_CommandManager( IMediaPlayer3 *iface, IMediaPlaybackCommandManager **value )
{
    struct media_player *impl = impl_from_IMediaPlayer3( iface );
    HRESULT hr = S_OK;

    TRACE( "iface %p, value %p.\n", iface, value );
    *value = NULL;
    EnterCriticalSection( &impl->cs );
    if (!impl->commands) hr = media_command_manager_create( &impl->IMediaPlayer_iface, &impl->commands );
    if (impl->commands) IMediaPlaybackCommandManager_AddRef( (*value = impl->commands) );
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static HRESULT WINAPI media_player3_get_AudioDevice( IMediaPlayer3 *iface, IDeviceInformation **value )
{
    struct media_player *impl = impl_from_IMediaPlayer3( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    return get_object( impl, (IUnknown **)&impl->device, (IUnknown **)value );
}

static HRESULT WINAPI media_player3_put_AudioDevice( IMediaPlayer3 *iface, IDeviceInformation *value )
{
    struct media_player *impl = impl_from_IMediaPlayer3( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    return put_object( impl, (IUnknown **)&impl->device, (IUnknown *)value );
}

static HRESULT WINAPI media_player3_get_TimelineController( IMediaPlayer3 *iface, IInspectable **value )
{
    struct media_player *impl = impl_from_IMediaPlayer3( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    return get_object( impl, (IUnknown **)&impl->timeline, (IUnknown **)value );
}

static HRESULT WINAPI media_player3_put_TimelineController( IMediaPlayer3 *iface, IInspectable *value )
{
    struct media_player *impl = impl_from_IMediaPlayer3( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    return put_object( impl, (IUnknown **)&impl->timeline, (IUnknown *)value );
}

static HRESULT WINAPI media_player3_get_TimelineControllerPositionOffset( IMediaPlayer3 *iface, TimeSpan *value )
{
    struct media_player *impl = impl_from_IMediaPlayer3( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    return get_value( impl, value, &impl->timeline_offset, sizeof(*value) );
}

static HRESULT WINAPI media_player3_put_TimelineControllerPositionOffset( IMediaPlayer3 *iface, TimeSpan value )
{
    struct media_player *impl = impl_from_IMediaPlayer3( iface );

    TRACE( "iface %p, value %I64d.\n", iface, value.Duration );
    return put_value( impl, &impl->timeline_offset, &value, sizeof(value) );
}

static HRESULT WINAPI media_player3_get_PlaybackSession( IMediaPlayer3 *iface, IMediaPlaybackSession **value )
{
    struct media_player *impl = impl_from_IMediaPlayer3( iface );
    HRESULT hr = S_OK;

    TRACE( "iface %p, value %p.\n", iface, value );
    *value = NULL;
    EnterCriticalSection( &impl->cs );
    if (impl->closed) hr = E_ABORT;
    else if (!impl->session) hr = media_session_create( &impl->IMediaPlayer_iface, &impl->session );
    if (SUCCEEDED(hr)) IMediaPlaybackSession_AddRef( (*value = impl->session) );
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static HRESULT WINAPI media_player3_StepForwardOneFrame( IMediaPlayer3 *iface )
{
    struct media_player *impl = impl_from_IMediaPlayer3( iface );

    TRACE( "iface %p.\n", iface );
    return media_player_is_closed( &impl->IMediaPlayer_iface ) ? E_ABORT : E_FAIL; /* there is no frame */
}

static HRESULT WINAPI media_player3_StepBackwardOneFrame( IMediaPlayer3 *iface )
{
    struct media_player *impl = impl_from_IMediaPlayer3( iface );

    TRACE( "iface %p.\n", iface );
    return media_player_is_closed( &impl->IMediaPlayer_iface ) ? E_ABORT : E_FAIL;
}

static HRESULT WINAPI media_player3_GetAsCastingSource( IMediaPlayer3 *iface, IInspectable **value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    *value = NULL;
    return E_NOTIMPL;
}

static const IMediaPlayer3Vtbl media_player3_vtbl =
{
    media_player3_QueryInterface,
    media_player3_AddRef,
    media_player3_Release,
    media_player3_GetIids,
    media_player3_GetRuntimeClassName,
    media_player3_GetTrustLevel,
    media_player3_add_IsMutedChanged,
    media_player3_remove_IsMutedChanged,
    media_player3_add_SourceChanged,
    media_player3_remove_SourceChanged,
    media_player3_get_AudioBalance,
    media_player3_put_AudioBalance,
    media_player3_get_RealTimePlayback,
    media_player3_put_RealTimePlayback,
    media_player3_get_StereoscopicVideoRenderMode,
    media_player3_put_StereoscopicVideoRenderMode,
    media_player3_get_BreakManager,
    media_player3_get_CommandManager,
    media_player3_get_AudioDevice,
    media_player3_put_AudioDevice,
    media_player3_get_TimelineController,
    media_player3_put_TimelineController,
    media_player3_get_TimelineControllerPositionOffset,
    media_player3_put_TimelineControllerPositionOffset,
    media_player3_get_PlaybackSession,
    media_player3_StepForwardOneFrame,
    media_player3_StepBackwardOneFrame,
    media_player3_GetAsCastingSource,
};

DEFINE_IINSPECTABLE( player_source, IMediaPlayerSource, struct media_player, IMediaPlayer_iface )

static HRESULT WINAPI player_source_get_ProtectionManager( IMediaPlayerSource *iface, IInspectable **value )
{
    struct media_player *impl = impl_from_IMediaPlayerSource( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    return get_object( impl, (IUnknown **)&impl->protection, (IUnknown **)value );
}

static HRESULT WINAPI player_source_put_ProtectionManager( IMediaPlayerSource *iface, IInspectable *value )
{
    struct media_player *impl = impl_from_IMediaPlayerSource( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    return put_object( impl, (IUnknown **)&impl->protection, (IUnknown *)value );
}

static HRESULT WINAPI player_source_SetFileSource( IMediaPlayerSource *iface, IStorageFile *file )
{
    struct media_player *impl = impl_from_IMediaPlayerSource( iface );

    TRACE( "iface %p, file %p.\n", iface, file );
    return set_source( impl, (IUnknown *)file, NULL );
}

static HRESULT WINAPI player_source_SetStreamSource( IMediaPlayerSource *iface, IRandomAccessStream *stream )
{
    struct media_player *impl = impl_from_IMediaPlayerSource( iface );

    TRACE( "iface %p, stream %p.\n", iface, stream );
    return set_source( impl, (IUnknown *)stream, NULL );
}

static HRESULT WINAPI player_source_SetMediaSource( IMediaPlayerSource *iface, IMediaSource *source )
{
    struct media_player *impl = impl_from_IMediaPlayerSource( iface );

    TRACE( "iface %p, source %p.\n", iface, source );
    return set_source( impl, (IUnknown *)source, NULL );
}

static const IMediaPlayerSourceVtbl player_source_vtbl =
{
    player_source_QueryInterface,
    player_source_AddRef,
    player_source_Release,
    player_source_GetIids,
    player_source_GetRuntimeClassName,
    player_source_GetTrustLevel,
    player_source_get_ProtectionManager,
    player_source_put_ProtectionManager,
    player_source_SetFileSource,
    player_source_SetStreamSource,
    player_source_SetMediaSource,
};

DEFINE_IINSPECTABLE( player_source2, IMediaPlayerSource2, struct media_player, IMediaPlayer_iface )

static HRESULT WINAPI player_source2_get_Source( IMediaPlayerSource2 *iface, IMediaPlaybackSource **value )
{
    struct media_player *impl = impl_from_IMediaPlayerSource2( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    return get_object( impl, (IUnknown **)&impl->source, (IUnknown **)value );
}

static HRESULT WINAPI player_source2_put_Source( IMediaPlayerSource2 *iface, IMediaPlaybackSource *value )
{
    struct media_player *impl = impl_from_IMediaPlayerSource2( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    return set_source( impl, (IUnknown *)value, value );
}

static const IMediaPlayerSource2Vtbl player_source2_vtbl =
{
    player_source2_QueryInterface,
    player_source2_AddRef,
    player_source2_Release,
    player_source2_GetIids,
    player_source2_GetRuntimeClassName,
    player_source2_GetTrustLevel,
    player_source2_get_Source,
    player_source2_put_Source,
};

DEFINE_IINSPECTABLE( closable, IClosable, struct media_player, IMediaPlayer_iface )

static HRESULT WINAPI closable_Close( IClosable *iface )
{
    TRACE( "iface %p.\n", iface );
    media_player_close( impl_from_IClosable( iface ), TRUE );
    return S_OK;
}

static const struct IClosableVtbl closable_vtbl =
{
    /* IUnknown methods */
    closable_QueryInterface,
    closable_AddRef,
    closable_Release,
    /* IInspectable methods */
    closable_GetIids,
    closable_GetRuntimeClassName,
    closable_GetTrustLevel,
    /* IClosable methods */
    closable_Close,
};

static inline struct media_player *impl_from_IWexMediaPlayerFrames( IWexMediaPlayerFrames *iface )
{
    return CONTAINING_RECORD( iface, struct media_player, IWexMediaPlayerFrames_iface );
}

static HRESULT WINAPI frames_QueryInterface( IWexMediaPlayerFrames *iface, REFIID iid, void **out )
{
    return IMediaPlayer_QueryInterface( &impl_from_IWexMediaPlayerFrames( iface )->IMediaPlayer_iface, iid, out );
}

static ULONG WINAPI frames_AddRef( IWexMediaPlayerFrames *iface )
{
    return IMediaPlayer_AddRef( &impl_from_IWexMediaPlayerFrames( iface )->IMediaPlayer_iface );
}

static ULONG WINAPI frames_Release( IWexMediaPlayerFrames *iface )
{
    return IMediaPlayer_Release( &impl_from_IWexMediaPlayerFrames( iface )->IMediaPlayer_iface );
}

static HRESULT WINAPI frames_CopyFrame( IWexMediaPlayerFrames *iface, BYTE *bits, UINT32 stride, UINT32 width, UINT32 height, INT64 *time )
{
    struct media_player *impl = impl_from_IWexMediaPlayerFrames( iface );
    struct playback_engine *engine;
    HRESULT hr;

    TRACE( "iface %p, bits %p, stride %u, width %u, height %u, time %p.\n", iface, bits, stride, width, height, time );

    if (!bits || !time) return E_POINTER;
    EnterCriticalSection( &impl->cs );
    engine = get_open_engine( impl );
    LeaveCriticalSection( &impl->cs );
    if (!engine) return S_FALSE;
    hr = playback_engine_copy_frame( engine, bits, stride, width, height, time );
    playback_engine_release( engine );
    return hr;
}

static const IWexMediaPlayerFramesVtbl frames_vtbl =
{
    frames_QueryInterface,
    frames_AddRef,
    frames_Release,
    frames_CopyFrame,
};

struct media_player_statics
{
    IActivationFactory IActivationFactory_iface;
    LONG ref;
};

static inline struct media_player_statics *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct media_player_statics, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct media_player_statics *impl = impl_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IActivationFactory ))
    {
        *out = &impl->IActivationFactory_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    struct media_player_statics *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    struct media_player_statics *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );
    return ref;
}

static HRESULT WINAPI factory_GetIids( IActivationFactory *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT get_system_media_transport_controls( HWND *window, ISystemMediaTransportControls **controls )
{
    static const WCHAR *media_control_statics_name = L"Windows.Media.SystemMediaTransportControls";
    ISystemMediaTransportControlsInterop *media_control_interop_statics = NULL;
    IActivationFactory *factory = NULL;
    HSTRING str = NULL;
    HRESULT hr;
    HWND hwnd;

    FIXME( "shell integration not implemented.\n" );

    if (!(hwnd = CreateWindowExW( 0, L"static", NULL, WS_POPUP, 0, 0, 0, 0, NULL, NULL, GetModuleHandleW( NULL ), NULL ))) return HRESULT_FROM_WIN32( GetLastError() );

    if (FAILED(hr = WindowsCreateString( media_control_statics_name, wcslen( media_control_statics_name ), &str ))) goto done;
    if (SUCCEEDED(hr = RoGetActivationFactory( str, &IID_IActivationFactory, (void **)&factory )))
    {
        hr = IActivationFactory_QueryInterface( factory, &IID_ISystemMediaTransportControlsInterop, (void **)&media_control_interop_statics );
        IActivationFactory_Release( factory );
    }
    if (SUCCEEDED(hr))
    {
        hr = ISystemMediaTransportControlsInterop_GetForWindow( media_control_interop_statics, hwnd, &IID_ISystemMediaTransportControls, (void **)controls );
        ISystemMediaTransportControlsInterop_Release( media_control_interop_statics );
    }
    WindowsDeleteString( str );

done:
    if (FAILED(hr)) DestroyWindow( hwnd );
    else *window = hwnd;
    return hr;
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    struct media_player *impl;
    HRESULT hr;

    TRACE( "iface %p, instance %p.\n", iface, instance );

    *instance = NULL;

    if (!(impl = calloc( 1, sizeof( *impl ) ))) return E_OUTOFMEMORY;
    if (FAILED(hr = get_system_media_transport_controls( &impl->window, &impl->controls )))
    {
        free( impl );
        return hr;
    }

    impl->IMediaPlayer_iface.lpVtbl = &media_player_vtbl;
    impl->IMediaPlayer2_iface.lpVtbl = &media_player2_vtbl;
    impl->IMediaPlayer3_iface.lpVtbl = &media_player3_vtbl;
    impl->IMediaPlayerSource_iface.lpVtbl = &player_source_vtbl;
    impl->IMediaPlayerSource2_iface.lpVtbl = &player_source2_vtbl;
    impl->IClosable_iface.lpVtbl = &closable_vtbl;
    impl->IWexMediaPlayerFrames_iface.lpVtbl = &frames_vtbl;
    if (FAILED(hr = weak_reference_source_init( &impl->weak_reference_source, (IUnknown *)&impl->IMediaPlayer_iface )))
    {
        ISystemMediaTransportControls_Release( impl->controls );
        DestroyWindow( impl->window );
        free( impl );
        return hr;
    }
    InitializeCriticalSectionEx( &impl->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    impl->cs.DebugInfo->Spare[0] = (DWORD_PTR)(__FILE__ ": media_player.cs");
    impl->weak_player = impl->weak_reference_source.weak_reference;
    IWeakReference_AddRef( impl->weak_player );
    list_init( &impl->changes );
    impl->volume = 1.0;
    impl->rate = 1.0;
    impl->category = MediaPlayerAudioCategory_Media;
    impl->device_type = MediaPlayerAudioDeviceType_Multimedia;

    *instance = (IInspectable *)&impl->IMediaPlayer_iface;
    return S_OK;
}

static const struct IActivationFactoryVtbl factory_vtbl =
{
    /* IUnknown methods */
    factory_QueryInterface,
    factory_AddRef,
    factory_Release,
    /* IInspectable methods */
    factory_GetIids,
    factory_GetRuntimeClassName,
    factory_GetTrustLevel,
    /* IActivationFactory methods */
    factory_ActivateInstance,
};

static struct media_player_statics media_player_statics =
{
    {&factory_vtbl},
    1,
};

static IActivationFactory *media_player_factory = &media_player_statics.IActivationFactory_iface;

HRESULT WINAPI DllGetClassObject( REFCLSID clsid, REFIID riid, void **out )
{
    FIXME( "clsid %s, riid %s, out %p stub!\n", debugstr_guid( clsid ), debugstr_guid( riid ), out );
    return CLASS_E_CLASSNOTAVAILABLE;
}

HRESULT WINAPI DllGetActivationFactory( HSTRING classid, IActivationFactory **factory )
{
    const WCHAR *buffer = WindowsGetStringRawBuffer( classid, NULL );

    TRACE( "class %s, factory %p.\n", debugstr_hstring( classid ), factory );

    *factory = NULL;

    if (!wcscmp( buffer, RuntimeClass_Windows_Media_Playback_MediaPlayer ))
        IActivationFactory_QueryInterface( media_player_factory, &IID_IActivationFactory, (void **)factory );
    else if (!wcscmp( buffer, RuntimeClass_Windows_Media_Playback_MediaPlaybackList ))
        IActivationFactory_QueryInterface( media_playback_list_factory, &IID_IActivationFactory, (void **)factory );

    if (*factory) return S_OK;
    return CLASS_E_CLASSNOTAVAILABLE;
}

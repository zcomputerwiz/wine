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
#include "weakref.h"

#include "wine/list.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(mediaplayer);

/* The settings of a player and what it tells about them. It cannot play yet: every source fails to open. */

enum player_event
{
    EVENT_MEDIA_OPENED,
    EVENT_MEDIA_ENDED,
    EVENT_MEDIA_FAILED,
    EVENT_CURRENT_STATE_CHANGED,
    EVENT_MARKER_REACHED,
    EVENT_RATE_CHANGED,
    EVENT_VOLUME_CHANGED,
    EVENT_SEEK_COMPLETED,
    EVENT_BUFFERING_STARTED,
    EVENT_BUFFERING_ENDED,
};

/* all the handlers are called alike: the player and one object, or none */
struct event_handler
{
    enum player_event event;
    INT64 token;
    ITypedEventHandler_MediaPlayer_IInspectable *handler;
};

/* an event that a thread of the pool has to raise; the state is the new one from then on */
struct change
{
    struct list entry;
    enum player_event event;
    MediaPlayerState state;
    IInspectable *args;
    BOOL of_source; /* about opening the source, so nobody wants it any more when there is another one */
};

struct media_player
{
    IMediaPlayer IMediaPlayer_iface;
    IMediaPlayer2 IMediaPlayer2_iface;
    IClosable IClosable_iface;
    struct weak_reference_source weak_reference_source;

    CRITICAL_SECTION cs;
    ISystemMediaTransportControls *controls;
    HWND window;
    BOOL closed;

    BOOL source_failed;          /* the player has a source, and could not open it */
    BOOL play_called;            /* only then there is something to pause */
    boolean auto_play, looping, muted;
    DOUBLE volume, rate;
    TimeSpan position;
    MediaPlayerAudioCategory category;
    MediaPlayerAudioDeviceType device_type;
    MediaPlayerState state;      /* what the program sees */
    MediaPlayerState next_state; /* the one after all changes in the list */

    struct event_handler *handlers;
    UINT32 handler_count;
    INT64 next_token;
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
        if (change->event == EVENT_CURRENT_STATE_CHANGED) impl->state = change->state;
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
        ITypedEventHandler_MediaPlayer_IInspectable **handlers = NULL;
        UINT32 i, count = 0;

        EnterCriticalSection( &impl->cs );
        if (!impl->closed && impl->handler_count && (handlers = malloc( impl->handler_count * sizeof(*handlers) )))
        {
            for (i = 0; i < impl->handler_count; i++)
            {
                if (impl->handlers[i].event != change->event) continue;
                ITypedEventHandler_MediaPlayer_IInspectable_AddRef( (handlers[count++] = impl->handlers[i].handler) );
            }
        }
        LeaveCriticalSection( &impl->cs );

        for (i = 0; i < count; i++)
        {
            ITypedEventHandler_MediaPlayer_IInspectable_Invoke( handlers[i], &impl->IMediaPlayer_iface, change->args );
            ITypedEventHandler_MediaPlayer_IInspectable_Release( handlers[i] );
        }
        free( handlers );
        free_change( change );
    }

    IMediaPlayer_Release( &impl->IMediaPlayer_iface );
    if (SUCCEEDED(init)) RoUninitialize();
}

/* in the critical section; takes the reference to args */
static void queue_change( struct media_player *impl, enum player_event event, MediaPlayerState state, IInspectable *args, BOOL of_source )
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
    list_add_tail( &impl->changes, &change->entry );
    if (impl->delivering) return;
    IMediaPlayer_AddRef( &impl->IMediaPlayer_iface );
    if (TrySubmitThreadpoolCallback( deliver_changes, impl, NULL )) impl->delivering = TRUE;
    else IMediaPlayer_Release( &impl->IMediaPlayer_iface );
}

/* what is not delivered yet about the source that goes away */
static void drop_source_changes( struct media_player *impl )
{
    struct change *change, *next;

    impl->next_state = impl->state;
    LIST_FOR_EACH_ENTRY_SAFE( change, next, &impl->changes, struct change, entry )
    {
        if (change->of_source)
        {
            list_remove( &change->entry );
            free_change( change );
        }
        else if (change->event == EVENT_CURRENT_STATE_CHANGED) impl->next_state = change->state;
    }
}

static void queue_state( struct media_player *impl, MediaPlayerState state, BOOL of_source )
{
    if (impl->next_state == state) return;
    impl->next_state = state;
    queue_change( impl, EVENT_CURRENT_STATE_CHANGED, state, NULL, of_source );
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

static HRESULT add_handler( struct media_player *impl, enum player_event event, void *handler, EventRegistrationToken *token )
{
    struct event_handler *handlers;
    HRESULT hr = E_OUTOFMEMORY;

    TRACE( "impl %p, event %u, handler %p, token %p.\n", impl, event, handler, token );

    token->value = 0;
    if (!handler) return E_INVALIDARG;
    EnterCriticalSection( &impl->cs );
    if ((handlers = realloc( impl->handlers, (impl->handler_count + 1) * sizeof(*handlers) )))
    {
        impl->handlers = handlers;
        handlers += impl->handler_count++;
        handlers->event = event;
        handlers->token = token->value = ++impl->next_token;
        ITypedEventHandler_MediaPlayer_IInspectable_AddRef( (handlers->handler = handler) );
        hr = S_OK;
    }
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static HRESULT remove_handler( struct media_player *impl, enum player_event event, EventRegistrationToken token )
{
    ITypedEventHandler_MediaPlayer_IInspectable *handler = NULL;
    UINT32 i;

    TRACE( "impl %p, event %u, token %#I64x.\n", impl, event, token.value );

    EnterCriticalSection( &impl->cs );
    for (i = 0; i < impl->handler_count; i++)
    {
        if (impl->handlers[i].event != event || impl->handlers[i].token != token.value) continue;
        handler = impl->handlers[i].handler;
        memmove( &impl->handlers[i], &impl->handlers[i + 1], (--impl->handler_count - i) * sizeof(*impl->handlers) );
        break;
    }
    LeaveCriticalSection( &impl->cs );
    if (handler) ITypedEventHandler_MediaPlayer_IInspectable_Release( handler );
    return S_OK;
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

static void media_player_close( struct media_player *impl )
{
    ISystemMediaTransportControls *controls;
    HWND window;

    EnterCriticalSection( &impl->cs );
    impl->closed = TRUE;
    controls = impl->controls;
    window = impl->window;
    impl->controls = NULL;
    impl->window = NULL;
    LeaveCriticalSection( &impl->cs );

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
    else if (IsEqualGUID( iid, &IID_IClosable ))
        *out = &impl->IClosable_iface;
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
        struct change *change, *next;

        media_player_close( impl );
        LIST_FOR_EACH_ENTRY_SAFE( change, next, &impl->changes, struct change, entry )
        {
            list_remove( &change->entry );
            free_change( change );
        }
        while (impl->handler_count) ITypedEventHandler_MediaPlayer_IInspectable_Release( impl->handlers[--impl->handler_count].handler );
        free( impl->handlers );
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

/* these are the values without a source */
static HRESULT WINAPI media_player_get_NaturalDuration( IMediaPlayer *iface, TimeSpan *value )
{
    static const TimeSpan constant = {0};
    return get_value( impl_from_IMediaPlayer( iface ), value, &constant, sizeof(*value) );
}

static HRESULT WINAPI media_player_get_Position( IMediaPlayer *iface, TimeSpan *value )
{
    struct media_player *impl = impl_from_IMediaPlayer( iface );
    return get_value( impl, value, &impl->position, sizeof(*value) );
}

static HRESULT WINAPI media_player_put_Position( IMediaPlayer *iface, TimeSpan value )
{
    struct media_player *impl = impl_from_IMediaPlayer( iface );

    if (value.Duration < 0) value.Duration = 0;
    return put_value( impl, &impl->position, &value, sizeof(value) );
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
        queue_change( impl, EVENT_VOLUME_CHANGED, 0, NULL, FALSE );
    }
    LeaveCriticalSection( &impl->cs );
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
    return add_handler( impl_from_IMediaPlayer( iface ), EVENT_MEDIA_OPENED, value, token );
}

static HRESULT WINAPI media_player_remove_MediaOpened( IMediaPlayer *iface, EventRegistrationToken token )
{
    return remove_handler( impl_from_IMediaPlayer( iface ), EVENT_MEDIA_OPENED, token );
}

static HRESULT WINAPI media_player_add_MediaEnded( IMediaPlayer *iface, ITypedEventHandler_MediaPlayer_IInspectable *value,
                                                   EventRegistrationToken *token )
{
    return add_handler( impl_from_IMediaPlayer( iface ), EVENT_MEDIA_ENDED, value, token );
}

static HRESULT WINAPI media_player_remove_MediaEnded( IMediaPlayer *iface, EventRegistrationToken token )
{
    return remove_handler( impl_from_IMediaPlayer( iface ), EVENT_MEDIA_ENDED, token );
}

static HRESULT WINAPI media_player_add_MediaFailed( IMediaPlayer *iface, ITypedEventHandler_MediaPlayer_MediaPlayerFailedEventArgs *value,
                                                    EventRegistrationToken *token )
{
    return add_handler( impl_from_IMediaPlayer( iface ), EVENT_MEDIA_FAILED, value, token );
}

static HRESULT WINAPI media_player_remove_MediaFailed( IMediaPlayer *iface, EventRegistrationToken token )
{
    return remove_handler( impl_from_IMediaPlayer( iface ), EVENT_MEDIA_FAILED, token );
}

static HRESULT WINAPI media_player_add_CurrentStateChanged( IMediaPlayer *iface, ITypedEventHandler_MediaPlayer_IInspectable *value,
                                                            EventRegistrationToken *token )
{
    return add_handler( impl_from_IMediaPlayer( iface ), EVENT_CURRENT_STATE_CHANGED, value, token );
}

static HRESULT WINAPI media_player_remove_CurrentStateChanged( IMediaPlayer *iface, EventRegistrationToken token )
{
    return remove_handler( impl_from_IMediaPlayer( iface ), EVENT_CURRENT_STATE_CHANGED, token );
}

static HRESULT WINAPI media_player_add_PlaybackMediaMarkerReached( IMediaPlayer *iface, ITypedEventHandler_MediaPlayer_PlaybackMediaMarkerReachedEventArgs *value,
                                                                   EventRegistrationToken *token )
{
    return add_handler( impl_from_IMediaPlayer( iface ), EVENT_MARKER_REACHED, value, token );
}

static HRESULT WINAPI media_player_remove_PlaybackMediaMarkerReached( IMediaPlayer *iface, EventRegistrationToken token )
{
    return remove_handler( impl_from_IMediaPlayer( iface ), EVENT_MARKER_REACHED, token );
}

static HRESULT WINAPI media_player_add_MediaPlayerRateChanged( IMediaPlayer *iface, ITypedEventHandler_MediaPlayer_MediaPlayerRateChangedEventArgs *value,
                                                               EventRegistrationToken *token )
{
    return add_handler( impl_from_IMediaPlayer( iface ), EVENT_RATE_CHANGED, value, token );
}

static HRESULT WINAPI media_player_remove_MediaPlayerRateChanged( IMediaPlayer *iface, EventRegistrationToken token )
{
    return remove_handler( impl_from_IMediaPlayer( iface ), EVENT_RATE_CHANGED, token );
}

static HRESULT WINAPI media_player_add_VolumeChanged( IMediaPlayer *iface, ITypedEventHandler_MediaPlayer_IInspectable *value,
                                                      EventRegistrationToken *token )
{
    return add_handler( impl_from_IMediaPlayer( iface ), EVENT_VOLUME_CHANGED, value, token );
}

static HRESULT WINAPI media_player_remove_VolumeChanged( IMediaPlayer *iface, EventRegistrationToken token )
{
    return remove_handler( impl_from_IMediaPlayer( iface ), EVENT_VOLUME_CHANGED, token );
}

static HRESULT WINAPI media_player_add_SeekCompleted( IMediaPlayer *iface, ITypedEventHandler_MediaPlayer_IInspectable *value,
                                                      EventRegistrationToken *token )
{
    return add_handler( impl_from_IMediaPlayer( iface ), EVENT_SEEK_COMPLETED, value, token );
}

static HRESULT WINAPI media_player_remove_SeekCompleted( IMediaPlayer *iface, EventRegistrationToken token )
{
    return remove_handler( impl_from_IMediaPlayer( iface ), EVENT_SEEK_COMPLETED, token );
}

static HRESULT WINAPI media_player_add_BufferingStarted( IMediaPlayer *iface, ITypedEventHandler_MediaPlayer_IInspectable *value,
                                                         EventRegistrationToken *token )
{
    return add_handler( impl_from_IMediaPlayer( iface ), EVENT_BUFFERING_STARTED, value, token );
}

static HRESULT WINAPI media_player_remove_BufferingStarted( IMediaPlayer *iface, EventRegistrationToken token )
{
    return remove_handler( impl_from_IMediaPlayer( iface ), EVENT_BUFFERING_STARTED, token );
}

static HRESULT WINAPI media_player_add_BufferingEnded( IMediaPlayer *iface, ITypedEventHandler_MediaPlayer_IInspectable *value,
                                                       EventRegistrationToken *token )
{
    return add_handler( impl_from_IMediaPlayer( iface ), EVENT_BUFFERING_ENDED, value, token );
}

static HRESULT WINAPI media_player_remove_BufferingEnded( IMediaPlayer *iface, EventRegistrationToken token )
{
    return remove_handler( impl_from_IMediaPlayer( iface ), EVENT_BUFFERING_ENDED, token );
}

static HRESULT WINAPI media_player_Play( IMediaPlayer *iface )
{
    struct media_player *impl = impl_from_IMediaPlayer( iface );
    HRESULT hr = S_OK;

    TRACE( "iface %p.\n", iface );

    EnterCriticalSection( &impl->cs );
    if (impl->closed) hr = E_ABORT;
    else
    {
        impl->play_called = TRUE;
        if (!impl->source_failed) set_rate( impl, 1.0 );
    }
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static HRESULT WINAPI media_player_Pause( IMediaPlayer *iface )
{
    struct media_player *impl = impl_from_IMediaPlayer( iface );
    HRESULT hr = S_OK;

    TRACE( "iface %p.\n", iface );

    EnterCriticalSection( &impl->cs );
    if (impl->closed) hr = E_ABORT;
    else
    {
        if (impl->play_called) queue_state( impl, MediaPlayerState_Paused, FALSE );
        impl->play_called = FALSE;
        if (!impl->source_failed) set_rate( impl, 1.0 );
    }
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static HRESULT WINAPI media_player_SetUriSource( IMediaPlayer *iface, IUriRuntimeClass *value )
{
    struct media_player *impl = impl_from_IMediaPlayer( iface );
    HRESULT hr = S_OK;

    TRACE( "iface %p, value %p.\n", iface, value );

    EnterCriticalSection( &impl->cs );
    if (impl->closed) hr = E_ABORT;
    else
    {
        if (impl->source_failed) impl->play_called = FALSE; /* that was for the one before */
        drop_source_changes( impl );
        set_rate( impl, 1.0 );
        if ((impl->source_failed = !!value))
        {
            FIXME( "playing is not implemented, the source fails to open.\n" );
            queue_state( impl, MediaPlayerState_Opening, TRUE );
            queue_state( impl, MediaPlayerState_Closed, TRUE );
            queue_failed( impl, MediaPlayerError_SourceNotSupported, MF_E_UNSUPPORTED_BYTESTREAM_TYPE, TRUE );
        }
        else if (impl->next_state == MediaPlayerState_Opening) queue_state( impl, MediaPlayerState_Closed, TRUE );
    }
    LeaveCriticalSection( &impl->cs );
    return hr;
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

DEFINE_IINSPECTABLE( closable, IClosable, struct media_player, IMediaPlayer_iface )

static HRESULT WINAPI closable_Close( IClosable *iface )
{
    TRACE( "iface %p.\n", iface );
    media_player_close( impl_from_IClosable( iface ) );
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
    impl->IClosable_iface.lpVtbl = &closable_vtbl;
    if (FAILED(hr = weak_reference_source_init( &impl->weak_reference_source, (IUnknown *)&impl->IMediaPlayer_iface )))
    {
        ISystemMediaTransportControls_Release( impl->controls );
        DestroyWindow( impl->window );
        free( impl );
        return hr;
    }
    InitializeCriticalSectionEx( &impl->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    impl->cs.DebugInfo->Spare[0] = (DWORD_PTR)(__FILE__ ": media_player.cs");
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

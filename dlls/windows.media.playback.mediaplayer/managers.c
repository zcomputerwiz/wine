/* The commands that a player takes from outside, and its breaks. Neither ever happens yet: nothing sends commands.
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
#include "mferror.h"
#include "wine/weakref.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(mediaplayer);

struct behavior
{
    IMediaPlaybackCommandManagerCommandBehavior IMediaPlaybackCommandManagerCommandBehavior_iface;
    struct weak_reference_source weak_reference_source;

    IWeakReference *manager;
    struct handler_list handlers;
    MediaCommandEnablingRule rule;
    LONG enabled;
    BOOL possible; /* what Auto comes to while nothing is played */
};

static BOOL manager_is_active( IMediaPlaybackCommandManager *iface );

static inline struct behavior *impl_from_IMediaPlaybackCommandManagerCommandBehavior( IMediaPlaybackCommandManagerCommandBehavior *iface )
{
    return CONTAINING_RECORD( iface, struct behavior, IMediaPlaybackCommandManagerCommandBehavior_iface );
}

static HRESULT WINAPI behavior_QueryInterface( IMediaPlaybackCommandManagerCommandBehavior *iface, REFIID iid, void **out )
{
    struct behavior *impl = impl_from_IMediaPlaybackCommandManagerCommandBehavior( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IMediaPlaybackCommandManagerCommandBehavior ))
        *out = &impl->IMediaPlaybackCommandManagerCommandBehavior_iface;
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

static ULONG WINAPI behavior_AddRef( IMediaPlaybackCommandManagerCommandBehavior *iface )
{
    return weak_reference_strong_add_ref( &impl_from_IMediaPlaybackCommandManagerCommandBehavior( iface )->weak_reference_source );
}

static ULONG WINAPI behavior_Release( IMediaPlaybackCommandManagerCommandBehavior *iface )
{
    struct behavior *impl = impl_from_IMediaPlaybackCommandManagerCommandBehavior( iface );
    ULONG ref = weak_reference_strong_release( &impl->weak_reference_source );

    if (!ref)
    {
        handler_list_clear( &impl->handlers );
        IWeakReference_Release( impl->manager );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI behavior_GetIids( IMediaPlaybackCommandManagerCommandBehavior *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI behavior_GetRuntimeClassName( IMediaPlaybackCommandManagerCommandBehavior *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.Media.Playback.MediaPlaybackCommandManagerCommandBehavior";
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, class_name );
}

static HRESULT WINAPI behavior_GetTrustLevel( IMediaPlaybackCommandManagerCommandBehavior *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI behavior_get_CommandManager( IMediaPlaybackCommandManagerCommandBehavior *iface,
                                                   IMediaPlaybackCommandManager **value )
{
    struct behavior *impl = impl_from_IMediaPlaybackCommandManagerCommandBehavior( iface );
    IInspectable *manager = NULL;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );
    *value = NULL;
    if (FAILED(hr = IWeakReference_Resolve( impl->manager, &IID_IMediaPlaybackCommandManager, &manager ))) return hr;
    if (!manager) return MF_E_SHUTDOWN;
    *value = (IMediaPlaybackCommandManager *)manager;
    return S_OK;
}

static HRESULT WINAPI behavior_get_IsEnabled( IMediaPlaybackCommandManagerCommandBehavior *iface, boolean *value )
{
    struct behavior *impl = impl_from_IMediaPlaybackCommandManagerCommandBehavior( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->enabled;
    return S_OK;
}

static HRESULT WINAPI behavior_get_EnablingRule( IMediaPlaybackCommandManagerCommandBehavior *iface, MediaCommandEnablingRule *value )
{
    struct behavior *impl = impl_from_IMediaPlaybackCommandManagerCommandBehavior( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->rule;
    return S_OK;
}

/* the event comes on the thread of the change */
static void behavior_update( IMediaPlaybackCommandManagerCommandBehavior *iface )
{
    struct behavior *impl = impl_from_IMediaPlaybackCommandManagerCommandBehavior( iface );
    LONG enabled = impl->rule == MediaCommandEnablingRule_Always || (impl->rule == MediaCommandEnablingRule_Auto && impl->possible);

    if (InterlockedExchange( &impl->enabled, enabled ) != enabled)
        handler_list_raise( &impl->handlers, EVENT_IS_ENABLED_CHANGED, iface, NULL );
}

static HRESULT WINAPI behavior_put_EnablingRule( IMediaPlaybackCommandManagerCommandBehavior *iface, MediaCommandEnablingRule value )
{
    struct behavior *impl = impl_from_IMediaPlaybackCommandManagerCommandBehavior( iface );
    IMediaPlaybackCommandManager *manager;

    TRACE( "iface %p, value %d.\n", iface, value );
    impl->rule = value;
    if (SUCCEEDED(behavior_get_CommandManager( iface, &manager )))
    {
        if (manager_is_active( manager )) behavior_update( iface );
        IMediaPlaybackCommandManager_Release( manager );
    }
    return S_OK;
}

static HRESULT WINAPI behavior_add_IsEnabledChanged( IMediaPlaybackCommandManagerCommandBehavior *iface,
                                                     ITypedEventHandler_MediaPlaybackCommandManagerCommandBehavior_IInspectable *handler, EventRegistrationToken *token )
{
    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );
    return handler_list_add( &impl_from_IMediaPlaybackCommandManagerCommandBehavior( iface )->handlers, EVENT_IS_ENABLED_CHANGED, handler, token );
}

static HRESULT WINAPI behavior_remove_IsEnabledChanged( IMediaPlaybackCommandManagerCommandBehavior *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return handler_list_remove( &impl_from_IMediaPlaybackCommandManagerCommandBehavior( iface )->handlers, EVENT_IS_ENABLED_CHANGED, token );
}

static const IMediaPlaybackCommandManagerCommandBehaviorVtbl behavior_vtbl =
{
    behavior_QueryInterface,
    behavior_AddRef,
    behavior_Release,
    behavior_GetIids,
    behavior_GetRuntimeClassName,
    behavior_GetTrustLevel,
    behavior_get_CommandManager,
    behavior_get_IsEnabled,
    behavior_get_EnablingRule,
    behavior_put_EnablingRule,
    behavior_add_IsEnabledChanged,
    behavior_remove_IsEnabledChanged,
};

static HRESULT behavior_create( IMediaPlaybackCommandManager *manager, BOOL possible, IMediaPlaybackCommandManagerCommandBehavior **out )
{
    struct behavior *impl;
    HRESULT hr;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IMediaPlaybackCommandManagerCommandBehavior_iface.lpVtbl = &behavior_vtbl;
    impl->possible = possible;
    if (FAILED(hr = get_weak_reference( (IUnknown *)manager, &impl->manager )))
    {
        free( impl );
        return hr;
    }
    if (FAILED(hr = weak_reference_source_init( &impl->weak_reference_source, (IUnknown *)&impl->IMediaPlaybackCommandManagerCommandBehavior_iface )))
    {
        IWeakReference_Release( impl->manager );
        free( impl );
        return hr;
    }
    *out = &impl->IMediaPlaybackCommandManagerCommandBehavior_iface;
    return S_OK;
}

enum command
{
    COMMAND_PLAY,
    COMMAND_PAUSE,
    COMMAND_NEXT,
    COMMAND_PREVIOUS,
    COMMAND_FAST_FORWARD,
    COMMAND_REWIND,
    COMMAND_SHUFFLE,
    COMMAND_AUTO_REPEAT_MODE,
    COMMAND_POSITION,
    COMMAND_RATE,
    COMMAND_COUNT
};

struct manager
{
    IMediaPlaybackCommandManager IMediaPlaybackCommandManager_iface;
    struct weak_reference_source weak_reference_source;

    IWeakReference *player;
    IMediaPlaybackCommandManagerCommandBehavior *behaviors[COMMAND_COUNT];
    struct handler_list handlers;
    boolean enabled;
};

static inline struct manager *impl_from_IMediaPlaybackCommandManager( IMediaPlaybackCommandManager *iface )
{
    return CONTAINING_RECORD( iface, struct manager, IMediaPlaybackCommandManager_iface );
}

static HRESULT WINAPI manager_QueryInterface( IMediaPlaybackCommandManager *iface, REFIID iid, void **out )
{
    struct manager *impl = impl_from_IMediaPlaybackCommandManager( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IMediaPlaybackCommandManager ))
        *out = &impl->IMediaPlaybackCommandManager_iface;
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

static ULONG WINAPI manager_AddRef( IMediaPlaybackCommandManager *iface )
{
    return weak_reference_strong_add_ref( &impl_from_IMediaPlaybackCommandManager( iface )->weak_reference_source );
}

static ULONG WINAPI manager_Release( IMediaPlaybackCommandManager *iface )
{
    struct manager *impl = impl_from_IMediaPlaybackCommandManager( iface );
    ULONG ref = weak_reference_strong_release( &impl->weak_reference_source );

    if (!ref)
    {
        unsigned int i;

        for (i = 0; i < COMMAND_COUNT; i++) if (impl->behaviors[i]) IMediaPlaybackCommandManagerCommandBehavior_Release( impl->behaviors[i] );
        handler_list_clear( &impl->handlers );
        IWeakReference_Release( impl->player );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI manager_GetIids( IMediaPlaybackCommandManager *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI manager_GetRuntimeClassName( IMediaPlaybackCommandManager *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.Media.Playback.MediaPlaybackCommandManager";
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, class_name );
}

static HRESULT WINAPI manager_GetTrustLevel( IMediaPlaybackCommandManager *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI manager_get_IsEnabled( IMediaPlaybackCommandManager *iface, boolean *value )
{
    struct manager *impl = impl_from_IMediaPlaybackCommandManager( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->enabled;
    return S_OK;
}

/* while it is off, or without a player, the commands stay as they are */
static BOOL manager_is_active( IMediaPlaybackCommandManager *iface )
{
    struct manager *impl = impl_from_IMediaPlaybackCommandManager( iface );
    IMediaPlayer *player;
    BOOL closed;

    if (!impl->enabled || FAILED(resolve_player( impl->player, &player ))) return FALSE;
    closed = media_player_is_closed( player );
    IMediaPlayer_Release( player );
    return !closed;
}

static HRESULT WINAPI manager_put_IsEnabled( IMediaPlaybackCommandManager *iface, boolean value )
{
    struct manager *impl = impl_from_IMediaPlaybackCommandManager( iface );
    unsigned int i;

    TRACE( "iface %p, value %d.\n", iface, value );
    impl->enabled = !!value;
    if (manager_is_active( iface )) for (i = 0; i < COMMAND_COUNT; i++) behavior_update( impl->behaviors[i] );
    return S_OK;
}

static HRESULT WINAPI manager_get_MediaPlayer( IMediaPlaybackCommandManager *iface, IMediaPlayer **value )
{
    struct manager *impl = impl_from_IMediaPlaybackCommandManager( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    return resolve_player( impl->player, value );
}

static HRESULT WINAPI manager_get_PlayBehavior( IMediaPlaybackCommandManager *iface, IMediaPlaybackCommandManagerCommandBehavior **value )
{
    struct manager *impl = impl_from_IMediaPlaybackCommandManager( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    IMediaPlaybackCommandManagerCommandBehavior_AddRef( (*value = impl->behaviors[COMMAND_PLAY]) );
    return S_OK;
}

static HRESULT WINAPI manager_get_PauseBehavior( IMediaPlaybackCommandManager *iface, IMediaPlaybackCommandManagerCommandBehavior **value )
{
    struct manager *impl = impl_from_IMediaPlaybackCommandManager( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    IMediaPlaybackCommandManagerCommandBehavior_AddRef( (*value = impl->behaviors[COMMAND_PAUSE]) );
    return S_OK;
}

static HRESULT WINAPI manager_get_NextBehavior( IMediaPlaybackCommandManager *iface, IMediaPlaybackCommandManagerCommandBehavior **value )
{
    struct manager *impl = impl_from_IMediaPlaybackCommandManager( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    IMediaPlaybackCommandManagerCommandBehavior_AddRef( (*value = impl->behaviors[COMMAND_NEXT]) );
    return S_OK;
}

static HRESULT WINAPI manager_get_PreviousBehavior( IMediaPlaybackCommandManager *iface,
                                                    IMediaPlaybackCommandManagerCommandBehavior **value )
{
    struct manager *impl = impl_from_IMediaPlaybackCommandManager( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    IMediaPlaybackCommandManagerCommandBehavior_AddRef( (*value = impl->behaviors[COMMAND_PREVIOUS]) );
    return S_OK;
}

static HRESULT WINAPI manager_get_FastForwardBehavior( IMediaPlaybackCommandManager *iface,
                                                       IMediaPlaybackCommandManagerCommandBehavior **value )
{
    struct manager *impl = impl_from_IMediaPlaybackCommandManager( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    IMediaPlaybackCommandManagerCommandBehavior_AddRef( (*value = impl->behaviors[COMMAND_FAST_FORWARD]) );
    return S_OK;
}

static HRESULT WINAPI manager_get_RewindBehavior( IMediaPlaybackCommandManager *iface, IMediaPlaybackCommandManagerCommandBehavior **value )
{
    struct manager *impl = impl_from_IMediaPlaybackCommandManager( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    IMediaPlaybackCommandManagerCommandBehavior_AddRef( (*value = impl->behaviors[COMMAND_REWIND]) );
    return S_OK;
}

static HRESULT WINAPI manager_get_ShuffleBehavior( IMediaPlaybackCommandManager *iface,
                                                   IMediaPlaybackCommandManagerCommandBehavior **value )
{
    struct manager *impl = impl_from_IMediaPlaybackCommandManager( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    IMediaPlaybackCommandManagerCommandBehavior_AddRef( (*value = impl->behaviors[COMMAND_SHUFFLE]) );
    return S_OK;
}

static HRESULT WINAPI manager_get_AutoRepeatModeBehavior( IMediaPlaybackCommandManager *iface,
                                                          IMediaPlaybackCommandManagerCommandBehavior **value )
{
    struct manager *impl = impl_from_IMediaPlaybackCommandManager( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    IMediaPlaybackCommandManagerCommandBehavior_AddRef( (*value = impl->behaviors[COMMAND_AUTO_REPEAT_MODE]) );
    return S_OK;
}

static HRESULT WINAPI manager_get_PositionBehavior( IMediaPlaybackCommandManager *iface,
                                                    IMediaPlaybackCommandManagerCommandBehavior **value )
{
    struct manager *impl = impl_from_IMediaPlaybackCommandManager( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    IMediaPlaybackCommandManagerCommandBehavior_AddRef( (*value = impl->behaviors[COMMAND_POSITION]) );
    return S_OK;
}

static HRESULT WINAPI manager_get_RateBehavior( IMediaPlaybackCommandManager *iface, IMediaPlaybackCommandManagerCommandBehavior **value )
{
    struct manager *impl = impl_from_IMediaPlaybackCommandManager( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    IMediaPlaybackCommandManagerCommandBehavior_AddRef( (*value = impl->behaviors[COMMAND_RATE]) );
    return S_OK;
}

static HRESULT WINAPI manager_add_PlayReceived( IMediaPlaybackCommandManager *iface,
                                                ITypedEventHandler_MediaPlaybackCommandManager_MediaPlaybackCommandManagerPlayReceivedEventArgs *handler, EventRegistrationToken *token )
{
    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );
    return handler_list_add( &impl_from_IMediaPlaybackCommandManager( iface )->handlers, EVENT_PLAY_RECEIVED, handler, token );
}

static HRESULT WINAPI manager_remove_PlayReceived( IMediaPlaybackCommandManager *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return handler_list_remove( &impl_from_IMediaPlaybackCommandManager( iface )->handlers, EVENT_PLAY_RECEIVED, token );
}

static HRESULT WINAPI manager_add_PauseReceived( IMediaPlaybackCommandManager *iface,
                                                 ITypedEventHandler_MediaPlaybackCommandManager_MediaPlaybackCommandManagerPauseReceivedEventArgs *handler, EventRegistrationToken *token )
{
    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );
    return handler_list_add( &impl_from_IMediaPlaybackCommandManager( iface )->handlers, EVENT_PAUSE_RECEIVED, handler, token );
}

static HRESULT WINAPI manager_remove_PauseReceived( IMediaPlaybackCommandManager *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return handler_list_remove( &impl_from_IMediaPlaybackCommandManager( iface )->handlers, EVENT_PAUSE_RECEIVED, token );
}

static HRESULT WINAPI manager_add_NextReceived( IMediaPlaybackCommandManager *iface,
                                                ITypedEventHandler_MediaPlaybackCommandManager_MediaPlaybackCommandManagerNextReceivedEventArgs *handler, EventRegistrationToken *token )
{
    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );
    return handler_list_add( &impl_from_IMediaPlaybackCommandManager( iface )->handlers, EVENT_NEXT_RECEIVED, handler, token );
}

static HRESULT WINAPI manager_remove_NextReceived( IMediaPlaybackCommandManager *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return handler_list_remove( &impl_from_IMediaPlaybackCommandManager( iface )->handlers, EVENT_NEXT_RECEIVED, token );
}

static HRESULT WINAPI manager_add_PreviousReceived( IMediaPlaybackCommandManager *iface,
                                                    ITypedEventHandler_MediaPlaybackCommandManager_MediaPlaybackCommandManagerPreviousReceivedEventArgs *handler, EventRegistrationToken *token )
{
    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );
    return handler_list_add( &impl_from_IMediaPlaybackCommandManager( iface )->handlers, EVENT_PREVIOUS_RECEIVED, handler, token );
}

static HRESULT WINAPI manager_remove_PreviousReceived( IMediaPlaybackCommandManager *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return handler_list_remove( &impl_from_IMediaPlaybackCommandManager( iface )->handlers, EVENT_PREVIOUS_RECEIVED, token );
}

static HRESULT WINAPI manager_add_FastForwardReceived( IMediaPlaybackCommandManager *iface,
                                                       ITypedEventHandler_MediaPlaybackCommandManager_MediaPlaybackCommandManagerFastForwardReceivedEventArgs *handler, EventRegistrationToken *token )
{
    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );
    return handler_list_add( &impl_from_IMediaPlaybackCommandManager( iface )->handlers, EVENT_FAST_FORWARD_RECEIVED, handler, token );
}

static HRESULT WINAPI manager_remove_FastForwardReceived( IMediaPlaybackCommandManager *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return handler_list_remove( &impl_from_IMediaPlaybackCommandManager( iface )->handlers, EVENT_FAST_FORWARD_RECEIVED, token );
}

static HRESULT WINAPI manager_add_RewindReceived( IMediaPlaybackCommandManager *iface,
                                                  ITypedEventHandler_MediaPlaybackCommandManager_MediaPlaybackCommandManagerRewindReceivedEventArgs *handler, EventRegistrationToken *token )
{
    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );
    return handler_list_add( &impl_from_IMediaPlaybackCommandManager( iface )->handlers, EVENT_REWIND_RECEIVED, handler, token );
}

static HRESULT WINAPI manager_remove_RewindReceived( IMediaPlaybackCommandManager *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return handler_list_remove( &impl_from_IMediaPlaybackCommandManager( iface )->handlers, EVENT_REWIND_RECEIVED, token );
}

static HRESULT WINAPI manager_add_ShuffleReceived( IMediaPlaybackCommandManager *iface,
                                                   ITypedEventHandler_MediaPlaybackCommandManager_MediaPlaybackCommandManagerShuffleReceivedEventArgs *handler, EventRegistrationToken *token )
{
    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );
    return handler_list_add( &impl_from_IMediaPlaybackCommandManager( iface )->handlers, EVENT_SHUFFLE_RECEIVED, handler, token );
}

static HRESULT WINAPI manager_remove_ShuffleReceived( IMediaPlaybackCommandManager *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return handler_list_remove( &impl_from_IMediaPlaybackCommandManager( iface )->handlers, EVENT_SHUFFLE_RECEIVED, token );
}

static HRESULT WINAPI manager_add_AutoRepeatModeReceived( IMediaPlaybackCommandManager *iface,
                                                          ITypedEventHandler_MediaPlaybackCommandManager_MediaPlaybackCommandManagerAutoRepeatModeReceivedEventArgs *handler, EventRegistrationToken *token )
{
    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );
    return handler_list_add( &impl_from_IMediaPlaybackCommandManager( iface )->handlers, EVENT_AUTO_REPEAT_MODE_RECEIVED, handler, token );
}

static HRESULT WINAPI manager_remove_AutoRepeatModeReceived( IMediaPlaybackCommandManager *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return handler_list_remove( &impl_from_IMediaPlaybackCommandManager( iface )->handlers, EVENT_AUTO_REPEAT_MODE_RECEIVED, token );
}

static HRESULT WINAPI manager_add_PositionReceived( IMediaPlaybackCommandManager *iface,
                                                    ITypedEventHandler_MediaPlaybackCommandManager_MediaPlaybackCommandManagerPositionReceivedEventArgs *handler, EventRegistrationToken *token )
{
    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );
    return handler_list_add( &impl_from_IMediaPlaybackCommandManager( iface )->handlers, EVENT_POSITION_RECEIVED, handler, token );
}

static HRESULT WINAPI manager_remove_PositionReceived( IMediaPlaybackCommandManager *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return handler_list_remove( &impl_from_IMediaPlaybackCommandManager( iface )->handlers, EVENT_POSITION_RECEIVED, token );
}

static HRESULT WINAPI manager_add_RateReceived( IMediaPlaybackCommandManager *iface,
                                                ITypedEventHandler_MediaPlaybackCommandManager_MediaPlaybackCommandManagerRateReceivedEventArgs *handler, EventRegistrationToken *token )
{
    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );
    return handler_list_add( &impl_from_IMediaPlaybackCommandManager( iface )->handlers, EVENT_RATE_RECEIVED, handler, token );
}

static HRESULT WINAPI manager_remove_RateReceived( IMediaPlaybackCommandManager *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return handler_list_remove( &impl_from_IMediaPlaybackCommandManager( iface )->handlers, EVENT_RATE_RECEIVED, token );
}

static const IMediaPlaybackCommandManagerVtbl manager_vtbl =
{
    manager_QueryInterface,
    manager_AddRef,
    manager_Release,
    manager_GetIids,
    manager_GetRuntimeClassName,
    manager_GetTrustLevel,
    manager_get_IsEnabled,
    manager_put_IsEnabled,
    manager_get_MediaPlayer,
    manager_get_PlayBehavior,
    manager_get_PauseBehavior,
    manager_get_NextBehavior,
    manager_get_PreviousBehavior,
    manager_get_FastForwardBehavior,
    manager_get_RewindBehavior,
    manager_get_ShuffleBehavior,
    manager_get_AutoRepeatModeBehavior,
    manager_get_PositionBehavior,
    manager_get_RateBehavior,
    manager_add_PlayReceived,
    manager_remove_PlayReceived,
    manager_add_PauseReceived,
    manager_remove_PauseReceived,
    manager_add_NextReceived,
    manager_remove_NextReceived,
    manager_add_PreviousReceived,
    manager_remove_PreviousReceived,
    manager_add_FastForwardReceived,
    manager_remove_FastForwardReceived,
    manager_add_RewindReceived,
    manager_remove_RewindReceived,
    manager_add_ShuffleReceived,
    manager_remove_ShuffleReceived,
    manager_add_AutoRepeatModeReceived,
    manager_remove_AutoRepeatModeReceived,
    manager_add_PositionReceived,
    manager_remove_PositionReceived,
    manager_add_RateReceived,
    manager_remove_RateReceived,
};

HRESULT media_command_manager_create( IMediaPlayer *player, IMediaPlaybackCommandManager **out )
{
    struct manager *impl;
    unsigned int i;
    HRESULT hr;

    *out = NULL;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IMediaPlaybackCommandManager_iface.lpVtbl = &manager_vtbl;
    impl->enabled = TRUE;
    if (FAILED(hr = get_weak_reference( (IUnknown *)player, &impl->player )))
    {
        free( impl );
        return hr;
    }
    if (FAILED(hr = weak_reference_source_init( &impl->weak_reference_source, (IUnknown *)&impl->IMediaPlaybackCommandManager_iface )))
    {
        IWeakReference_Release( impl->player );
        free( impl );
        return hr;
    }
    for (i = 0; i < COMMAND_COUNT; i++)
    {
        /* an empty player says that it can pause and seek */
        BOOL possible = i == COMMAND_PAUSE || i == COMMAND_POSITION || i == COMMAND_AUTO_REPEAT_MODE;

        if (SUCCEEDED(hr = behavior_create( &impl->IMediaPlaybackCommandManager_iface, possible, &impl->behaviors[i] ))) continue;
        IMediaPlaybackCommandManager_Release( &impl->IMediaPlaybackCommandManager_iface );
        return hr;
    }
    *out = &impl->IMediaPlaybackCommandManager_iface;
    return S_OK;
}

struct breaks
{
    IMediaBreakManager IMediaBreakManager_iface;
    struct weak_reference_source weak_reference_source;

    IWeakReference *player;
    struct handler_list handlers;
};

static inline struct breaks *impl_from_IMediaBreakManager( IMediaBreakManager *iface )
{
    return CONTAINING_RECORD( iface, struct breaks, IMediaBreakManager_iface );
}

static HRESULT WINAPI breaks_QueryInterface( IMediaBreakManager *iface, REFIID iid, void **out )
{
    struct breaks *impl = impl_from_IMediaBreakManager( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IMediaBreakManager ))
        *out = &impl->IMediaBreakManager_iface;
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

static ULONG WINAPI breaks_AddRef( IMediaBreakManager *iface )
{
    return weak_reference_strong_add_ref( &impl_from_IMediaBreakManager( iface )->weak_reference_source );
}

static ULONG WINAPI breaks_Release( IMediaBreakManager *iface )
{
    struct breaks *impl = impl_from_IMediaBreakManager( iface );
    ULONG ref = weak_reference_strong_release( &impl->weak_reference_source );

    if (!ref)
    {
        handler_list_clear( &impl->handlers );
        IWeakReference_Release( impl->player );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI breaks_GetIids( IMediaBreakManager *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI breaks_GetRuntimeClassName( IMediaBreakManager *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.Media.Playback.MediaBreakManager";
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, class_name );
}

static HRESULT WINAPI breaks_GetTrustLevel( IMediaBreakManager *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI breaks_add_BreaksSeekedOver( IMediaBreakManager *iface,
                                                   ITypedEventHandler_MediaBreakManager_MediaBreakSeekedOverEventArgs *handler, EventRegistrationToken *token )
{
    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );
    return handler_list_add( &impl_from_IMediaBreakManager( iface )->handlers, EVENT_BREAKS_SEEKED_OVER, handler, token );
}

static HRESULT WINAPI breaks_remove_BreaksSeekedOver( IMediaBreakManager *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return handler_list_remove( &impl_from_IMediaBreakManager( iface )->handlers, EVENT_BREAKS_SEEKED_OVER, token );
}

static HRESULT WINAPI breaks_add_BreakStarted( IMediaBreakManager *iface,
                                               ITypedEventHandler_MediaBreakManager_MediaBreakStartedEventArgs *handler, EventRegistrationToken *token )
{
    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );
    return handler_list_add( &impl_from_IMediaBreakManager( iface )->handlers, EVENT_BREAK_STARTED, handler, token );
}

static HRESULT WINAPI breaks_remove_BreakStarted( IMediaBreakManager *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return handler_list_remove( &impl_from_IMediaBreakManager( iface )->handlers, EVENT_BREAK_STARTED, token );
}

static HRESULT WINAPI breaks_add_BreakEnded( IMediaBreakManager *iface,
                                             ITypedEventHandler_MediaBreakManager_MediaBreakEndedEventArgs *handler, EventRegistrationToken *token )
{
    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );
    return handler_list_add( &impl_from_IMediaBreakManager( iface )->handlers, EVENT_BREAK_ENDED, handler, token );
}

static HRESULT WINAPI breaks_remove_BreakEnded( IMediaBreakManager *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return handler_list_remove( &impl_from_IMediaBreakManager( iface )->handlers, EVENT_BREAK_ENDED, token );
}

static HRESULT WINAPI breaks_add_BreakSkipped( IMediaBreakManager *iface,
                                               ITypedEventHandler_MediaBreakManager_MediaBreakSkippedEventArgs *handler, EventRegistrationToken *token )
{
    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );
    return handler_list_add( &impl_from_IMediaBreakManager( iface )->handlers, EVENT_BREAK_SKIPPED, handler, token );
}

static HRESULT WINAPI breaks_remove_BreakSkipped( IMediaBreakManager *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return handler_list_remove( &impl_from_IMediaBreakManager( iface )->handlers, EVENT_BREAK_SKIPPED, token );
}

static HRESULT WINAPI breaks_get_CurrentBreak( IMediaBreakManager *iface, IMediaBreak **value )
{
    struct breaks *impl = impl_from_IMediaBreakManager( iface );
    IMediaPlayer *player;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );
    *value = NULL;
    if (FAILED(hr = resolve_player( impl->player, &player ))) return hr;
    IMediaPlayer_Release( player );
    return S_OK;
}

static HRESULT WINAPI breaks_get_PlaybackSession( IMediaBreakManager *iface, IMediaPlaybackSession **value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    *value = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI breaks_PlayBreak( IMediaBreakManager *iface, IMediaBreak *value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    return E_NOTIMPL;
}

static HRESULT WINAPI breaks_SkipCurrentBreak( IMediaBreakManager *iface )
{
    struct breaks *impl = impl_from_IMediaBreakManager( iface );
    IMediaPlayer *player;
    HRESULT hr;

    TRACE( "iface %p.\n", iface );
    if (FAILED(hr = resolve_player( impl->player, &player ))) return hr;
    IMediaPlayer_Release( player );
    return S_OK;
}

static const IMediaBreakManagerVtbl breaks_vtbl =
{
    breaks_QueryInterface,
    breaks_AddRef,
    breaks_Release,
    breaks_GetIids,
    breaks_GetRuntimeClassName,
    breaks_GetTrustLevel,
    breaks_add_BreaksSeekedOver,
    breaks_remove_BreaksSeekedOver,
    breaks_add_BreakStarted,
    breaks_remove_BreakStarted,
    breaks_add_BreakEnded,
    breaks_remove_BreakEnded,
    breaks_add_BreakSkipped,
    breaks_remove_BreakSkipped,
    breaks_get_CurrentBreak,
    breaks_get_PlaybackSession,
    breaks_PlayBreak,
    breaks_SkipCurrentBreak,
};

HRESULT media_break_manager_create( IMediaPlayer *player, IMediaBreakManager **out )
{
    struct breaks *impl;
    HRESULT hr;

    *out = NULL;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IMediaBreakManager_iface.lpVtbl = &breaks_vtbl;
    if (FAILED(hr = get_weak_reference( (IUnknown *)player, &impl->player )))
    {
        free( impl );
        return hr;
    }
    if (FAILED(hr = weak_reference_source_init( &impl->weak_reference_source, (IUnknown *)&impl->IMediaBreakManager_iface )))
    {
        IWeakReference_Release( impl->player );
        free( impl );
        return hr;
    }
    *out = &impl->IMediaBreakManager_iface;
    return S_OK;
}

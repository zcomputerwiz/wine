/* The session of a player: what it plays now, which is nothing yet, and how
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

/* nothing is buffered, played or to be searched in, so these lists are empty */
struct time_ranges
{
    IVectorView_MediaTimeRange IVectorView_MediaTimeRange_iface;
    IIterable_MediaTimeRange IIterable_MediaTimeRange_iface;
    IIterator_MediaTimeRange IIterator_MediaTimeRange_iface;
    LONG ref;
};

static inline struct time_ranges *impl_from_IVectorView_MediaTimeRange( IVectorView_MediaTimeRange *iface )
{
    return CONTAINING_RECORD( iface, struct time_ranges, IVectorView_MediaTimeRange_iface );
}

static HRESULT WINAPI time_ranges_QueryInterface( IVectorView_MediaTimeRange *iface, REFIID iid, void **out )
{
    struct time_ranges *impl = impl_from_IVectorView_MediaTimeRange( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IVectorView_MediaTimeRange ))
        *out = &impl->IVectorView_MediaTimeRange_iface;
    else if (IsEqualGUID( iid, &IID_IIterable_MediaTimeRange ))
        *out = &impl->IIterable_MediaTimeRange_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IUnknown_AddRef( (IUnknown *)*out );
    return S_OK;
}

static ULONG WINAPI time_ranges_AddRef( IVectorView_MediaTimeRange *iface )
{
    return InterlockedIncrement( &impl_from_IVectorView_MediaTimeRange( iface )->ref );
}

static ULONG WINAPI time_ranges_Release( IVectorView_MediaTimeRange *iface )
{
    struct time_ranges *impl = impl_from_IVectorView_MediaTimeRange( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI time_ranges_GetIids( IVectorView_MediaTimeRange *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI time_ranges_GetRuntimeClassName( IVectorView_MediaTimeRange *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.Foundation.Collections.IVectorView`1<Windows.Media.MediaTimeRange>";
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, class_name );
}

static HRESULT WINAPI time_ranges_GetTrustLevel( IVectorView_MediaTimeRange *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI time_ranges_GetAt( IVectorView_MediaTimeRange *iface, UINT32 index, MediaTimeRange *value )
{
    TRACE( "iface %p.\n", iface );
    return E_BOUNDS;
}

static HRESULT WINAPI time_ranges_get_Size( IVectorView_MediaTimeRange *iface, UINT32 *value )
{
    TRACE( "iface %p.\n", iface );
    *value = 0;
    return S_OK;
}

static HRESULT WINAPI time_ranges_IndexOf( IVectorView_MediaTimeRange *iface, MediaTimeRange element, UINT32 *index, BOOLEAN *found )
{
    TRACE( "iface %p.\n", iface );
    *index = 0;
    *found = FALSE;
    return S_OK;
}

static HRESULT WINAPI time_ranges_GetMany( IVectorView_MediaTimeRange *iface, UINT32 start_index, UINT32 items_size, MediaTimeRange *items, UINT32 *value )
{
    TRACE( "iface %p.\n", iface );
    *value = 0;
    return S_OK;
}

static const IVectorView_MediaTimeRangeVtbl time_ranges_vtbl =
{
    time_ranges_QueryInterface,
    time_ranges_AddRef,
    time_ranges_Release,
    time_ranges_GetIids,
    time_ranges_GetRuntimeClassName,
    time_ranges_GetTrustLevel,
    time_ranges_GetAt,
    time_ranges_get_Size,
    time_ranges_IndexOf,
    time_ranges_GetMany,
};

DEFINE_IINSPECTABLE( iterable_ranges, IIterable_MediaTimeRange, struct time_ranges, IVectorView_MediaTimeRange_iface )

static HRESULT WINAPI iterable_ranges_First( IIterable_MediaTimeRange *iface, IIterator_MediaTimeRange **value )
{
    struct time_ranges *impl = impl_from_IIterable_MediaTimeRange( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    IIterator_MediaTimeRange_AddRef( (*value = &impl->IIterator_MediaTimeRange_iface) );
    return S_OK;
}

static const IIterable_MediaTimeRangeVtbl iterable_ranges_vtbl =
{
    iterable_ranges_QueryInterface,
    iterable_ranges_AddRef,
    iterable_ranges_Release,
    iterable_ranges_GetIids,
    iterable_ranges_GetRuntimeClassName,
    iterable_ranges_GetTrustLevel,
    iterable_ranges_First,
};

DEFINE_IINSPECTABLE( iterator_ranges, IIterator_MediaTimeRange, struct time_ranges, IVectorView_MediaTimeRange_iface )

static HRESULT WINAPI iterator_ranges_get_Current( IIterator_MediaTimeRange *iface, MediaTimeRange *value )
{
    TRACE( "iface %p.\n", iface );
    return E_BOUNDS;
}

static HRESULT WINAPI iterator_ranges_get_HasCurrent( IIterator_MediaTimeRange *iface, boolean *value )
{
    TRACE( "iface %p.\n", iface );
    *value = FALSE;
    return S_OK;
}

static HRESULT WINAPI iterator_ranges_MoveNext( IIterator_MediaTimeRange *iface, boolean *value )
{
    TRACE( "iface %p.\n", iface );
    *value = FALSE;
    return E_BOUNDS;
}

static HRESULT WINAPI iterator_ranges_GetMany( IIterator_MediaTimeRange *iface, UINT32 items_size, MediaTimeRange *items, UINT32 *value )
{
    TRACE( "iface %p.\n", iface );
    *value = 0;
    return S_OK;
}

static const IIterator_MediaTimeRangeVtbl iterator_ranges_vtbl =
{
    iterator_ranges_QueryInterface,
    iterator_ranges_AddRef,
    iterator_ranges_Release,
    iterator_ranges_GetIids,
    iterator_ranges_GetRuntimeClassName,
    iterator_ranges_GetTrustLevel,
    iterator_ranges_get_Current,
    iterator_ranges_get_HasCurrent,
    iterator_ranges_MoveNext,
    iterator_ranges_GetMany,
};

static HRESULT time_ranges_create( IVectorView_MediaTimeRange **out )
{
    struct time_ranges *impl;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IVectorView_MediaTimeRange_iface.lpVtbl = &time_ranges_vtbl;
    impl->IIterable_MediaTimeRange_iface.lpVtbl = &iterable_ranges_vtbl;
    impl->IIterator_MediaTimeRange_iface.lpVtbl = &iterator_ranges_vtbl;
    impl->ref = 1;
    *out = &impl->IVectorView_MediaTimeRange_iface;
    return S_OK;
}

struct degradation
{
    IMediaPlaybackSessionOutputDegradationPolicyState IMediaPlaybackSessionOutputDegradationPolicyState_iface;
    LONG ref;
};

static inline struct degradation *impl_from_IMediaPlaybackSessionOutputDegradationPolicyState( IMediaPlaybackSessionOutputDegradationPolicyState *iface )
{
    return CONTAINING_RECORD( iface, struct degradation, IMediaPlaybackSessionOutputDegradationPolicyState_iface );
}

static HRESULT WINAPI degradation_QueryInterface( IMediaPlaybackSessionOutputDegradationPolicyState *iface, REFIID iid, void **out )
{
    struct degradation *impl = impl_from_IMediaPlaybackSessionOutputDegradationPolicyState( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IMediaPlaybackSessionOutputDegradationPolicyState ))
        *out = &impl->IMediaPlaybackSessionOutputDegradationPolicyState_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IUnknown_AddRef( (IUnknown *)*out );
    return S_OK;
}

static ULONG WINAPI degradation_AddRef( IMediaPlaybackSessionOutputDegradationPolicyState *iface )
{
    return InterlockedIncrement( &impl_from_IMediaPlaybackSessionOutputDegradationPolicyState( iface )->ref );
}

static ULONG WINAPI degradation_Release( IMediaPlaybackSessionOutputDegradationPolicyState *iface )
{
    struct degradation *impl = impl_from_IMediaPlaybackSessionOutputDegradationPolicyState( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI degradation_GetIids( IMediaPlaybackSessionOutputDegradationPolicyState *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI degradation_GetRuntimeClassName( IMediaPlaybackSessionOutputDegradationPolicyState *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.Media.Playback.MediaPlaybackSessionOutputDegradationPolicyState";
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, class_name );
}

static HRESULT WINAPI degradation_GetTrustLevel( IMediaPlaybackSessionOutputDegradationPolicyState *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI degradation_get_VideoConstrictionReason( IMediaPlaybackSessionOutputDegradationPolicyState *iface,
                                                               MediaPlaybackSessionVideoConstrictionReason *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = MediaPlaybackSessionVideoConstrictionReason_None;
    return S_OK;
}

static const IMediaPlaybackSessionOutputDegradationPolicyStateVtbl degradation_vtbl =
{
    degradation_QueryInterface,
    degradation_AddRef,
    degradation_Release,
    degradation_GetIids,
    degradation_GetRuntimeClassName,
    degradation_GetTrustLevel,
    degradation_get_VideoConstrictionReason,
};

static HRESULT degradation_state_create( IMediaPlaybackSessionOutputDegradationPolicyState **out )
{
    struct degradation *impl;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IMediaPlaybackSessionOutputDegradationPolicyState_iface.lpVtbl = &degradation_vtbl;
    impl->ref = 1;
    *out = &impl->IMediaPlaybackSessionOutputDegradationPolicyState_iface;
    return S_OK;
}

struct session
{
    IMediaPlaybackSession IMediaPlaybackSession_iface;
    IMediaPlaybackSession2 IMediaPlaybackSession2_iface;
    IMediaPlaybackSession3 IMediaPlaybackSession3_iface;
    IMediaPlaybackSphericalVideoProjection IMediaPlaybackSphericalVideoProjection_iface;
    struct weak_reference_source weak_reference_source;

    IWeakReference *player;
    struct handler_list handlers;
    /* for the picture; there is none yet */
    Rect source_rect;
    StereoscopicVideoPackingMode packing_mode;
    MediaRotation rotation;
    boolean mirroring;
};

HRESULT get_weak_reference( IUnknown *object, IWeakReference **reference )
{
    IWeakReferenceSource *source;
    HRESULT hr;

    if (FAILED(hr = IUnknown_QueryInterface( object, &IID_IWeakReferenceSource, (void **)&source ))) return hr;
    hr = IWeakReferenceSource_GetWeakReference( source, reference );
    IWeakReferenceSource_Release( source );
    return hr;
}

HRESULT resolve_player( IWeakReference *reference, IMediaPlayer **player )
{
    IInspectable *object = NULL;
    HRESULT hr;

    *player = NULL;
    if (FAILED(hr = IWeakReference_Resolve( reference, &IID_IMediaPlayer, &object ))) return hr;
    if (!object) return MF_E_SHUTDOWN;
    *player = (IMediaPlayer *)object;
    return S_OK;
}

static HRESULT check_open( struct session *impl )
{
    IMediaPlayer *player;
    HRESULT hr;

    if (FAILED(hr = resolve_player( impl->player, &player ))) return hr;
    if (media_player_is_closed( player )) hr = E_ABORT;
    IMediaPlayer_Release( player );
    return hr;
}

static inline struct session *impl_from_IMediaPlaybackSession( IMediaPlaybackSession *iface )
{
    return CONTAINING_RECORD( iface, struct session, IMediaPlaybackSession_iface );
}

static HRESULT WINAPI session_QueryInterface( IMediaPlaybackSession *iface, REFIID iid, void **out )
{
    struct session *impl = impl_from_IMediaPlaybackSession( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IMediaPlaybackSession ))
        *out = &impl->IMediaPlaybackSession_iface;
    else if (IsEqualGUID( iid, &IID_IMediaPlaybackSession2 ))
        *out = &impl->IMediaPlaybackSession2_iface;
    else if (IsEqualGUID( iid, &IID_IMediaPlaybackSession3 ))
        *out = &impl->IMediaPlaybackSession3_iface;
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

static ULONG WINAPI session_AddRef( IMediaPlaybackSession *iface )
{
    return weak_reference_strong_add_ref( &impl_from_IMediaPlaybackSession( iface )->weak_reference_source );
}

static ULONG WINAPI session_Release( IMediaPlaybackSession *iface )
{
    struct session *impl = impl_from_IMediaPlaybackSession( iface );
    ULONG ref = weak_reference_strong_release( &impl->weak_reference_source );

    if (!ref)
    {
        handler_list_clear( &impl->handlers );
        IWeakReference_Release( impl->player );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI session_GetIids( IMediaPlaybackSession *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI session_GetRuntimeClassName( IMediaPlaybackSession *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.Media.Playback.MediaPlaybackSession";
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, class_name );
}

static HRESULT WINAPI session_GetTrustLevel( IMediaPlaybackSession *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI session_add_PlaybackStateChanged( IMediaPlaybackSession *iface,
                                                        ITypedEventHandler_MediaPlaybackSession_IInspectable *value, EventRegistrationToken *token )
{
    TRACE( "iface %p, value %p, token %p.\n", iface, value, token );
    return handler_list_add( &impl_from_IMediaPlaybackSession( iface )->handlers, EVENT_STATE_CHANGED, value, token );
}

static HRESULT WINAPI session_remove_PlaybackStateChanged( IMediaPlaybackSession *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return handler_list_remove( &impl_from_IMediaPlaybackSession( iface )->handlers, EVENT_STATE_CHANGED, token );
}

static HRESULT WINAPI session_add_PlaybackRateChanged( IMediaPlaybackSession *iface,
                                                       ITypedEventHandler_MediaPlaybackSession_IInspectable *value, EventRegistrationToken *token )
{
    TRACE( "iface %p, value %p, token %p.\n", iface, value, token );
    return handler_list_add( &impl_from_IMediaPlaybackSession( iface )->handlers, EVENT_RATE_CHANGED, value, token );
}

static HRESULT WINAPI session_remove_PlaybackRateChanged( IMediaPlaybackSession *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return handler_list_remove( &impl_from_IMediaPlaybackSession( iface )->handlers, EVENT_RATE_CHANGED, token );
}

static HRESULT WINAPI session_add_SeekCompleted( IMediaPlaybackSession *iface,
                                                 ITypedEventHandler_MediaPlaybackSession_IInspectable *value, EventRegistrationToken *token )
{
    TRACE( "iface %p, value %p, token %p.\n", iface, value, token );
    return handler_list_add( &impl_from_IMediaPlaybackSession( iface )->handlers, EVENT_SEEK_COMPLETED, value, token );
}

static HRESULT WINAPI session_remove_SeekCompleted( IMediaPlaybackSession *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return handler_list_remove( &impl_from_IMediaPlaybackSession( iface )->handlers, EVENT_SEEK_COMPLETED, token );
}

static HRESULT WINAPI session_add_BufferingStarted( IMediaPlaybackSession *iface,
                                                    ITypedEventHandler_MediaPlaybackSession_IInspectable *value, EventRegistrationToken *token )
{
    TRACE( "iface %p, value %p, token %p.\n", iface, value, token );
    return handler_list_add( &impl_from_IMediaPlaybackSession( iface )->handlers, EVENT_BUFFERING_STARTED, value, token );
}

static HRESULT WINAPI session_remove_BufferingStarted( IMediaPlaybackSession *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return handler_list_remove( &impl_from_IMediaPlaybackSession( iface )->handlers, EVENT_BUFFERING_STARTED, token );
}

static HRESULT WINAPI session_add_BufferingEnded( IMediaPlaybackSession *iface,
                                                  ITypedEventHandler_MediaPlaybackSession_IInspectable *value, EventRegistrationToken *token )
{
    TRACE( "iface %p, value %p, token %p.\n", iface, value, token );
    return handler_list_add( &impl_from_IMediaPlaybackSession( iface )->handlers, EVENT_BUFFERING_ENDED, value, token );
}

static HRESULT WINAPI session_remove_BufferingEnded( IMediaPlaybackSession *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return handler_list_remove( &impl_from_IMediaPlaybackSession( iface )->handlers, EVENT_BUFFERING_ENDED, token );
}

static HRESULT WINAPI session_add_BufferingProgressChanged( IMediaPlaybackSession *iface,
                                                            ITypedEventHandler_MediaPlaybackSession_IInspectable *value, EventRegistrationToken *token )
{
    TRACE( "iface %p, value %p, token %p.\n", iface, value, token );
    return handler_list_add( &impl_from_IMediaPlaybackSession( iface )->handlers, EVENT_BUFFERING_PROGRESS_CHANGED, value, token );
}

static HRESULT WINAPI session_remove_BufferingProgressChanged( IMediaPlaybackSession *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return handler_list_remove( &impl_from_IMediaPlaybackSession( iface )->handlers, EVENT_BUFFERING_PROGRESS_CHANGED, token );
}

static HRESULT WINAPI session_add_DownloadProgressChanged( IMediaPlaybackSession *iface,
                                                           ITypedEventHandler_MediaPlaybackSession_IInspectable *value, EventRegistrationToken *token )
{
    TRACE( "iface %p, value %p, token %p.\n", iface, value, token );
    return handler_list_add( &impl_from_IMediaPlaybackSession( iface )->handlers, EVENT_DOWNLOAD_PROGRESS_CHANGED, value, token );
}

static HRESULT WINAPI session_remove_DownloadProgressChanged( IMediaPlaybackSession *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return handler_list_remove( &impl_from_IMediaPlaybackSession( iface )->handlers, EVENT_DOWNLOAD_PROGRESS_CHANGED, token );
}

static HRESULT WINAPI session_add_NaturalDurationChanged( IMediaPlaybackSession *iface,
                                                          ITypedEventHandler_MediaPlaybackSession_IInspectable *value, EventRegistrationToken *token )
{
    TRACE( "iface %p, value %p, token %p.\n", iface, value, token );
    return handler_list_add( &impl_from_IMediaPlaybackSession( iface )->handlers, EVENT_DURATION_CHANGED, value, token );
}

static HRESULT WINAPI session_remove_NaturalDurationChanged( IMediaPlaybackSession *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return handler_list_remove( &impl_from_IMediaPlaybackSession( iface )->handlers, EVENT_DURATION_CHANGED, token );
}

static HRESULT WINAPI session_add_PositionChanged( IMediaPlaybackSession *iface,
                                                   ITypedEventHandler_MediaPlaybackSession_IInspectable *value, EventRegistrationToken *token )
{
    TRACE( "iface %p, value %p, token %p.\n", iface, value, token );
    return handler_list_add( &impl_from_IMediaPlaybackSession( iface )->handlers, EVENT_POSITION_CHANGED, value, token );
}

static HRESULT WINAPI session_remove_PositionChanged( IMediaPlaybackSession *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return handler_list_remove( &impl_from_IMediaPlaybackSession( iface )->handlers, EVENT_POSITION_CHANGED, token );
}

static HRESULT WINAPI session_add_NaturalVideoSizeChanged( IMediaPlaybackSession *iface,
                                                           ITypedEventHandler_MediaPlaybackSession_IInspectable *value, EventRegistrationToken *token )
{
    TRACE( "iface %p, value %p, token %p.\n", iface, value, token );
    return handler_list_add( &impl_from_IMediaPlaybackSession( iface )->handlers, EVENT_VIDEO_SIZE_CHANGED, value, token );
}

static HRESULT WINAPI session_remove_NaturalVideoSizeChanged( IMediaPlaybackSession *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return handler_list_remove( &impl_from_IMediaPlaybackSession( iface )->handlers, EVENT_VIDEO_SIZE_CHANGED, token );
}

static HRESULT WINAPI session_get_MediaPlayer( IMediaPlaybackSession *iface, IMediaPlayer **value )
{
    struct session *impl = impl_from_IMediaPlaybackSession( iface );
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );
    *value = NULL;
    if (FAILED(hr = check_open( impl ))) return hr;
    return resolve_player( impl->player, value );
}

static HRESULT WINAPI session_get_NaturalDuration( IMediaPlaybackSession *iface, TimeSpan *value )
{
    struct session *impl = impl_from_IMediaPlaybackSession( iface );
    IMediaPlayer *player;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );
    if (FAILED(hr = resolve_player( impl->player, &player ))) return hr;
    hr = IMediaPlayer_get_NaturalDuration( player, value );
    IMediaPlayer_Release( player );
    return hr;
}

static HRESULT WINAPI session_get_Position( IMediaPlaybackSession *iface, TimeSpan *value )
{
    struct session *impl = impl_from_IMediaPlaybackSession( iface );
    IMediaPlayer *player;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );
    if (FAILED(hr = resolve_player( impl->player, &player ))) return hr;
    hr = IMediaPlayer_get_Position( player, value );
    IMediaPlayer_Release( player );
    return hr;
}

static HRESULT WINAPI session_put_Position( IMediaPlaybackSession *iface, TimeSpan value )
{
    struct session *impl = impl_from_IMediaPlaybackSession( iface );
    IMediaPlayer *player;
    HRESULT hr;

    TRACE( "iface %p, value %I64d.\n", iface, value.Duration );
    if (FAILED(hr = resolve_player( impl->player, &player ))) return hr;
    hr = IMediaPlayer_put_Position( player, value );
    IMediaPlayer_Release( player );
    return hr;
}

static HRESULT WINAPI session_get_PlaybackState( IMediaPlaybackSession *iface, MediaPlaybackState *value )
{
    struct session *impl = impl_from_IMediaPlaybackSession( iface );
    MediaPlayerState state;
    IMediaPlayer *player;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );
    if (FAILED(hr = resolve_player( impl->player, &player ))) return hr;
    if (SUCCEEDED(hr = IMediaPlayer_get_CurrentState( player, &state ))) *value = (MediaPlaybackState)state; /* the same numbers */
    IMediaPlayer_Release( player );
    return hr;
}

static HRESULT WINAPI session_get_CanSeek( IMediaPlaybackSession *iface, boolean *value )
{
    struct session *impl = impl_from_IMediaPlaybackSession( iface );
    IMediaPlayer *player;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );
    if (FAILED(hr = resolve_player( impl->player, &player ))) return hr;
    hr = IMediaPlayer_get_CanSeek( player, value );
    IMediaPlayer_Release( player );
    return hr;
}

static HRESULT WINAPI session_get_CanPause( IMediaPlaybackSession *iface, boolean *value )
{
    struct session *impl = impl_from_IMediaPlaybackSession( iface );
    IMediaPlayer *player;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );
    if (FAILED(hr = resolve_player( impl->player, &player ))) return hr;
    hr = IMediaPlayer_get_CanPause( player, value );
    IMediaPlayer_Release( player );
    return hr;
}

static HRESULT WINAPI session_get_IsProtected( IMediaPlaybackSession *iface, boolean *value )
{
    struct session *impl = impl_from_IMediaPlaybackSession( iface );
    IMediaPlayer *player;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );
    if (FAILED(hr = resolve_player( impl->player, &player ))) return hr;
    hr = IMediaPlayer_get_IsProtected( player, value );
    IMediaPlayer_Release( player );
    return hr;
}

static HRESULT WINAPI session_get_PlaybackRate( IMediaPlaybackSession *iface, DOUBLE *value )
{
    struct session *impl = impl_from_IMediaPlaybackSession( iface );
    IMediaPlayer *player;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );
    if (FAILED(hr = resolve_player( impl->player, &player ))) return hr;
    hr = IMediaPlayer_get_PlaybackRate( player, value );
    IMediaPlayer_Release( player );
    return hr;
}

static HRESULT WINAPI session_put_PlaybackRate( IMediaPlaybackSession *iface, DOUBLE value )
{
    struct session *impl = impl_from_IMediaPlaybackSession( iface );
    IMediaPlayer *player;
    HRESULT hr;

    TRACE( "iface %p, value %f.\n", iface, value );
    if (FAILED(hr = resolve_player( impl->player, &player ))) return hr;
    hr = IMediaPlayer_put_PlaybackRate( player, value );
    IMediaPlayer_Release( player );
    return hr;
}

static HRESULT WINAPI session_get_BufferingProgress( IMediaPlaybackSession *iface, DOUBLE *value )
{
    struct session *impl = impl_from_IMediaPlaybackSession( iface );
    IMediaPlayer *player;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );
    if (FAILED(hr = resolve_player( impl->player, &player ))) return hr;
    hr = IMediaPlayer_get_BufferingProgress( player, value );
    IMediaPlayer_Release( player );
    return hr;
}

static HRESULT WINAPI session_get_DownloadProgress( IMediaPlaybackSession *iface, DOUBLE *value )
{
    struct session *impl = impl_from_IMediaPlaybackSession( iface );
    HRESULT hr = check_open( impl );

    TRACE( "iface %p, value %p.\n", iface, value );
    if (SUCCEEDED(hr)) *value = -1.0; /* unknown */
    return hr;
}

static HRESULT get_video_size( struct session *impl, UINT32 *width, UINT32 *height )
{
    UINT32 other;
    IMediaPlayer *player;
    HRESULT hr;

    if (FAILED(hr = resolve_player( impl->player, &player ))) return hr;
    if (media_player_is_closed( player )) hr = check_open( impl );
    else media_player_get_video_size( player, width ? width : &other, height ? height : &other );
    IMediaPlayer_Release( player );
    return hr;
}

static HRESULT WINAPI session_get_NaturalVideoHeight( IMediaPlaybackSession *iface, UINT32 *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return get_video_size( impl_from_IMediaPlaybackSession( iface ), NULL, value );
}

static HRESULT WINAPI session_get_NaturalVideoWidth( IMediaPlaybackSession *iface, UINT32 *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return get_video_size( impl_from_IMediaPlaybackSession( iface ), value, NULL );
}

static HRESULT WINAPI session_get_NormalizedSourceRect( IMediaPlaybackSession *iface, Rect *value )
{
    struct session *impl = impl_from_IMediaPlaybackSession( iface );
    HRESULT hr = check_open( impl );

    TRACE( "iface %p, value %p.\n", iface, value );
    if (SUCCEEDED(hr)) *value = impl->source_rect;
    return hr;
}

static HRESULT WINAPI session_put_NormalizedSourceRect( IMediaPlaybackSession *iface, Rect value )
{
    struct session *impl = impl_from_IMediaPlaybackSession( iface );
    HRESULT hr;

    TRACE( "iface %p.\n", iface );
    if (!(value.X >= 0.0f && value.Y >= 0.0f && value.Width >= 0.0f && value.Height >= 0.0f &&
          value.X + value.Width <= 1.0f && value.Y + value.Height <= 1.0f)) return E_INVALIDARG;
    if (SUCCEEDED(hr = check_open( impl ))) impl->source_rect = value;
    return hr;
}

static HRESULT WINAPI session_get_StereoscopicVideoPackingMode( IMediaPlaybackSession *iface, StereoscopicVideoPackingMode *value )
{
    struct session *impl = impl_from_IMediaPlaybackSession( iface );
    HRESULT hr = check_open( impl );

    TRACE( "iface %p, value %p.\n", iface, value );
    if (SUCCEEDED(hr)) *value = impl->packing_mode;
    return hr;
}

static HRESULT WINAPI session_put_StereoscopicVideoPackingMode( IMediaPlaybackSession *iface, StereoscopicVideoPackingMode value )
{
    struct session *impl = impl_from_IMediaPlaybackSession( iface );
    HRESULT hr = check_open( impl );

    TRACE( "iface %p, value %d.\n", iface, value );
    if (SUCCEEDED(hr)) impl->packing_mode = value;
    return hr;
}

static const IMediaPlaybackSessionVtbl session_vtbl =
{
    session_QueryInterface,
    session_AddRef,
    session_Release,
    session_GetIids,
    session_GetRuntimeClassName,
    session_GetTrustLevel,
    session_add_PlaybackStateChanged,
    session_remove_PlaybackStateChanged,
    session_add_PlaybackRateChanged,
    session_remove_PlaybackRateChanged,
    session_add_SeekCompleted,
    session_remove_SeekCompleted,
    session_add_BufferingStarted,
    session_remove_BufferingStarted,
    session_add_BufferingEnded,
    session_remove_BufferingEnded,
    session_add_BufferingProgressChanged,
    session_remove_BufferingProgressChanged,
    session_add_DownloadProgressChanged,
    session_remove_DownloadProgressChanged,
    session_add_NaturalDurationChanged,
    session_remove_NaturalDurationChanged,
    session_add_PositionChanged,
    session_remove_PositionChanged,
    session_add_NaturalVideoSizeChanged,
    session_remove_NaturalVideoSizeChanged,
    session_get_MediaPlayer,
    session_get_NaturalDuration,
    session_get_Position,
    session_put_Position,
    session_get_PlaybackState,
    session_get_CanSeek,
    session_get_CanPause,
    session_get_IsProtected,
    session_get_PlaybackRate,
    session_put_PlaybackRate,
    session_get_BufferingProgress,
    session_get_DownloadProgress,
    session_get_NaturalVideoHeight,
    session_get_NaturalVideoWidth,
    session_get_NormalizedSourceRect,
    session_put_NormalizedSourceRect,
    session_get_StereoscopicVideoPackingMode,
    session_put_StereoscopicVideoPackingMode,
};

DEFINE_IINSPECTABLE( session2, IMediaPlaybackSession2, struct session, IMediaPlaybackSession_iface )

static HRESULT WINAPI session2_add_BufferedRangesChanged( IMediaPlaybackSession2 *iface,
                                                          ITypedEventHandler_MediaPlaybackSession_IInspectable *value, EventRegistrationToken *token )
{
    TRACE( "iface %p, value %p, token %p.\n", iface, value, token );
    return handler_list_add( &impl_from_IMediaPlaybackSession2( iface )->handlers, EVENT_BUFFERED_RANGES_CHANGED, value, token );
}

static HRESULT WINAPI session2_remove_BufferedRangesChanged( IMediaPlaybackSession2 *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return handler_list_remove( &impl_from_IMediaPlaybackSession2( iface )->handlers, EVENT_BUFFERED_RANGES_CHANGED, token );
}

static HRESULT WINAPI session2_add_PlayedRangesChanged( IMediaPlaybackSession2 *iface,
                                                        ITypedEventHandler_MediaPlaybackSession_IInspectable *value, EventRegistrationToken *token )
{
    TRACE( "iface %p, value %p, token %p.\n", iface, value, token );
    return handler_list_add( &impl_from_IMediaPlaybackSession2( iface )->handlers, EVENT_PLAYED_RANGES_CHANGED, value, token );
}

static HRESULT WINAPI session2_remove_PlayedRangesChanged( IMediaPlaybackSession2 *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return handler_list_remove( &impl_from_IMediaPlaybackSession2( iface )->handlers, EVENT_PLAYED_RANGES_CHANGED, token );
}

static HRESULT WINAPI session2_add_SeekableRangesChanged( IMediaPlaybackSession2 *iface,
                                                          ITypedEventHandler_MediaPlaybackSession_IInspectable *value, EventRegistrationToken *token )
{
    TRACE( "iface %p, value %p, token %p.\n", iface, value, token );
    return handler_list_add( &impl_from_IMediaPlaybackSession2( iface )->handlers, EVENT_SEEKABLE_RANGES_CHANGED, value, token );
}

static HRESULT WINAPI session2_remove_SeekableRangesChanged( IMediaPlaybackSession2 *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return handler_list_remove( &impl_from_IMediaPlaybackSession2( iface )->handlers, EVENT_SEEKABLE_RANGES_CHANGED, token );
}

static HRESULT WINAPI session2_add_SupportedPlaybackRatesChanged( IMediaPlaybackSession2 *iface,
                                                                  ITypedEventHandler_MediaPlaybackSession_IInspectable *value, EventRegistrationToken *token )
{
    TRACE( "iface %p, value %p, token %p.\n", iface, value, token );
    return handler_list_add( &impl_from_IMediaPlaybackSession2( iface )->handlers, EVENT_SUPPORTED_RATES_CHANGED, value, token );
}

static HRESULT WINAPI session2_remove_SupportedPlaybackRatesChanged( IMediaPlaybackSession2 *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return handler_list_remove( &impl_from_IMediaPlaybackSession2( iface )->handlers, EVENT_SUPPORTED_RATES_CHANGED, token );
}

static HRESULT WINAPI session2_get_SphericalVideoProjection( IMediaPlaybackSession2 *iface, IMediaPlaybackSphericalVideoProjection **value )
{
    struct session *impl = impl_from_IMediaPlaybackSession2( iface );
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );
    *value = NULL;
    if (FAILED(hr = check_open( impl ))) return hr;
    IMediaPlaybackSphericalVideoProjection_AddRef( (*value = &impl->IMediaPlaybackSphericalVideoProjection_iface) );
    return S_OK;
}

static HRESULT WINAPI session2_get_IsMirroring( IMediaPlaybackSession2 *iface, boolean *value )
{
    struct session *impl = impl_from_IMediaPlaybackSession2( iface );
    HRESULT hr = check_open( impl );

    TRACE( "iface %p, value %p.\n", iface, value );
    if (SUCCEEDED(hr)) *value = impl->mirroring;
    return hr;
}

static HRESULT WINAPI session2_put_IsMirroring( IMediaPlaybackSession2 *iface, boolean value )
{
    struct session *impl = impl_from_IMediaPlaybackSession2( iface );
    HRESULT hr = check_open( impl );

    TRACE( "iface %p, value %d.\n", iface, value );
    if (SUCCEEDED(hr)) impl->mirroring = !!value;
    return hr;
}

static HRESULT WINAPI session2_GetBufferedRanges( IMediaPlaybackSession2 *iface, IVectorView_MediaTimeRange **value )
{
    struct session *impl = impl_from_IMediaPlaybackSession2( iface );
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );
    *value = NULL;
    if (FAILED(hr = check_open( impl ))) return hr;
    return time_ranges_create( value );
}

static HRESULT WINAPI session2_GetPlayedRanges( IMediaPlaybackSession2 *iface, IVectorView_MediaTimeRange **value )
{
    struct session *impl = impl_from_IMediaPlaybackSession2( iface );
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );
    *value = NULL;
    if (FAILED(hr = check_open( impl ))) return hr;
    return time_ranges_create( value );
}

static HRESULT WINAPI session2_GetSeekableRanges( IMediaPlaybackSession2 *iface, IVectorView_MediaTimeRange **value )
{
    struct session *impl = impl_from_IMediaPlaybackSession2( iface );
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );
    *value = NULL;
    if (FAILED(hr = check_open( impl ))) return hr;
    return time_ranges_create( value );
}

static HRESULT WINAPI session2_IsSupportedPlaybackRateRange( IMediaPlaybackSession2 *iface, DOUBLE rate1, DOUBLE rate2, boolean *value )
{
    struct session *impl = impl_from_IMediaPlaybackSession2( iface );
    IMediaPlayer *player;
    HRESULT hr;

    TRACE( "iface %p, rate1 %f, rate2 %f, value %p.\n", iface, rate1, rate2, value );
    if (FAILED(hr = check_open( impl ))) return hr;
    if (FAILED(hr = resolve_player( impl->player, &player ))) return hr;
    /* Windows plays videos backwards, too */
    *value = rate1 >= 0.0 && rate1 <= 8.0 && rate2 >= 0.0 && rate2 <= 8.0 && media_player_has_rates( player );
    IMediaPlayer_Release( player );
    return S_OK;
}

static const IMediaPlaybackSession2Vtbl session2_vtbl =
{
    session2_QueryInterface,
    session2_AddRef,
    session2_Release,
    session2_GetIids,
    session2_GetRuntimeClassName,
    session2_GetTrustLevel,
    session2_add_BufferedRangesChanged,
    session2_remove_BufferedRangesChanged,
    session2_add_PlayedRangesChanged,
    session2_remove_PlayedRangesChanged,
    session2_add_SeekableRangesChanged,
    session2_remove_SeekableRangesChanged,
    session2_add_SupportedPlaybackRatesChanged,
    session2_remove_SupportedPlaybackRatesChanged,
    session2_get_SphericalVideoProjection,
    session2_get_IsMirroring,
    session2_put_IsMirroring,
    session2_GetBufferedRanges,
    session2_GetPlayedRanges,
    session2_GetSeekableRanges,
    session2_IsSupportedPlaybackRateRange,
};

DEFINE_IINSPECTABLE( session3, IMediaPlaybackSession3, struct session, IMediaPlaybackSession_iface )

static HRESULT WINAPI session3_get_PlaybackRotation( IMediaPlaybackSession3 *iface, MediaRotation *value )
{
    struct session *impl = impl_from_IMediaPlaybackSession3( iface );
    HRESULT hr = check_open( impl );

    TRACE( "iface %p, value %p.\n", iface, value );
    if (SUCCEEDED(hr)) *value = impl->rotation;
    return hr;
}

static HRESULT WINAPI session3_put_PlaybackRotation( IMediaPlaybackSession3 *iface, MediaRotation value )
{
    struct session *impl = impl_from_IMediaPlaybackSession3( iface );
    HRESULT hr = check_open( impl );

    TRACE( "iface %p, value %d.\n", iface, value );
    if (SUCCEEDED(hr)) impl->rotation = value > MediaRotation_Clockwise270Degrees ? MediaRotation_None : value;
    return hr;
}

static HRESULT WINAPI session3_GetOutputDegradationPolicyState( IMediaPlaybackSession3 *iface,
                                                                IMediaPlaybackSessionOutputDegradationPolicyState **value )
{
    struct session *impl = impl_from_IMediaPlaybackSession3( iface );
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );
    *value = NULL;
    if (FAILED(hr = check_open( impl ))) return hr;
    return degradation_state_create( value );
}

static const IMediaPlaybackSession3Vtbl session3_vtbl =
{
    session3_QueryInterface,
    session3_AddRef,
    session3_Release,
    session3_GetIids,
    session3_GetRuntimeClassName,
    session3_GetTrustLevel,
    session3_get_PlaybackRotation,
    session3_put_PlaybackRotation,
    session3_GetOutputDegradationPolicyState,
};

/* An object of its own for the program, that lives as long as the session. Without a video everything is refused. */
static inline struct session *impl_from_IMediaPlaybackSphericalVideoProjection( IMediaPlaybackSphericalVideoProjection *iface )
{
    return CONTAINING_RECORD( iface, struct session, IMediaPlaybackSphericalVideoProjection_iface );
}

static HRESULT WINAPI projection_QueryInterface( IMediaPlaybackSphericalVideoProjection *iface, REFIID iid, void **out )
{
    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IMediaPlaybackSphericalVideoProjection ))
    {
        IMediaPlaybackSphericalVideoProjection_AddRef( (*out = iface) );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI projection_AddRef( IMediaPlaybackSphericalVideoProjection *iface )
{
    return IMediaPlaybackSession_AddRef( &impl_from_IMediaPlaybackSphericalVideoProjection( iface )->IMediaPlaybackSession_iface );
}

static ULONG WINAPI projection_Release( IMediaPlaybackSphericalVideoProjection *iface )
{
    return IMediaPlaybackSession_Release( &impl_from_IMediaPlaybackSphericalVideoProjection( iface )->IMediaPlaybackSession_iface );
}

static HRESULT WINAPI projection_GetIids( IMediaPlaybackSphericalVideoProjection *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI projection_GetRuntimeClassName( IMediaPlaybackSphericalVideoProjection *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.Media.Playback.MediaPlaybackSphericalVideoProjection";
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, class_name );
}

static HRESULT WINAPI projection_GetTrustLevel( IMediaPlaybackSphericalVideoProjection *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI projection_get_IsEnabled( IMediaPlaybackSphericalVideoProjection *iface, boolean *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return MF_E_INVALIDREQUEST;
}

static HRESULT WINAPI projection_put_IsEnabled( IMediaPlaybackSphericalVideoProjection *iface, boolean value )
{
    TRACE( "iface %p, value %d.\n", iface, value );
    return MF_E_INVALIDREQUEST;
}

static HRESULT WINAPI projection_get_FrameFormat( IMediaPlaybackSphericalVideoProjection *iface, SphericalVideoFrameFormat *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return MF_E_INVALIDREQUEST;
}

static HRESULT WINAPI projection_put_FrameFormat( IMediaPlaybackSphericalVideoProjection *iface, SphericalVideoFrameFormat value )
{
    TRACE( "iface %p, value %d.\n", iface, value );
    return MF_E_INVALIDREQUEST;
}

static HRESULT WINAPI projection_get_HorizontalFieldOfViewInDegrees( IMediaPlaybackSphericalVideoProjection *iface, DOUBLE *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return MF_E_INVALIDREQUEST;
}

static HRESULT WINAPI projection_put_HorizontalFieldOfViewInDegrees( IMediaPlaybackSphericalVideoProjection *iface, DOUBLE value )
{
    TRACE( "iface %p, value %f.\n", iface, value );
    return MF_E_INVALIDREQUEST;
}

static HRESULT WINAPI projection_get_ViewOrientation( IMediaPlaybackSphericalVideoProjection *iface, Quaternion *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return MF_E_INVALIDREQUEST;
}

static HRESULT WINAPI projection_put_ViewOrientation( IMediaPlaybackSphericalVideoProjection *iface, Quaternion value )
{
    TRACE( "iface %p.\n", iface );
    return MF_E_INVALIDREQUEST;
}

static HRESULT WINAPI projection_get_ProjectionMode( IMediaPlaybackSphericalVideoProjection *iface, SphericalVideoProjectionMode *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return MF_E_INVALIDREQUEST;
}

static HRESULT WINAPI projection_put_ProjectionMode( IMediaPlaybackSphericalVideoProjection *iface, SphericalVideoProjectionMode value )
{
    TRACE( "iface %p, value %d.\n", iface, value );
    return MF_E_INVALIDREQUEST;
}

static const IMediaPlaybackSphericalVideoProjectionVtbl projection_vtbl =
{
    projection_QueryInterface,
    projection_AddRef,
    projection_Release,
    projection_GetIids,
    projection_GetRuntimeClassName,
    projection_GetTrustLevel,
    projection_get_IsEnabled,
    projection_put_IsEnabled,
    projection_get_FrameFormat,
    projection_put_FrameFormat,
    projection_get_HorizontalFieldOfViewInDegrees,
    projection_put_HorizontalFieldOfViewInDegrees,
    projection_get_ViewOrientation,
    projection_put_ViewOrientation,
    projection_get_ProjectionMode,
    projection_put_ProjectionMode,
};

HRESULT media_session_create( IMediaPlayer *player, IMediaPlaybackSession **out )
{
    struct session *impl;
    HRESULT hr;

    *out = NULL;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IMediaPlaybackSession_iface.lpVtbl = &session_vtbl;
    impl->IMediaPlaybackSession2_iface.lpVtbl = &session2_vtbl;
    impl->IMediaPlaybackSession3_iface.lpVtbl = &session3_vtbl;
    impl->IMediaPlaybackSphericalVideoProjection_iface.lpVtbl = &projection_vtbl;
    impl->source_rect.Width = impl->source_rect.Height = 1.0f;
    if (FAILED(hr = get_weak_reference( (IUnknown *)player, &impl->player )))
    {
        free( impl );
        return hr;
    }
    if (FAILED(hr = weak_reference_source_init( &impl->weak_reference_source, (IUnknown *)&impl->IMediaPlaybackSession_iface )))
    {
        IWeakReference_Release( impl->player );
        free( impl );
        return hr;
    }
    *out = &impl->IMediaPlaybackSession_iface;
    return S_OK;
}

void media_session_raise( IMediaPlaybackSession *session, enum media_event event, IInspectable *args )
{
    handler_list_raise( &impl_from_IMediaPlaybackSession( session )->handlers, event, session, args );
}

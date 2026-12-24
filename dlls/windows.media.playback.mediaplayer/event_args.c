/* What the events of a player bring along, and its list of markers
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

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(mediaplayer);

struct failed_args
{
    IMediaPlayerFailedEventArgs IMediaPlayerFailedEventArgs_iface;
    LONG ref;

    MediaPlayerError error;
    HRESULT extended;
};

static inline struct failed_args *impl_from_IMediaPlayerFailedEventArgs( IMediaPlayerFailedEventArgs *iface )
{
    return CONTAINING_RECORD( iface, struct failed_args, IMediaPlayerFailedEventArgs_iface );
}

static HRESULT WINAPI failed_args_QueryInterface( IMediaPlayerFailedEventArgs *iface, REFIID iid, void **out )
{
    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IMediaPlayerFailedEventArgs ))
    {
        IMediaPlayerFailedEventArgs_AddRef( (*out = iface) );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI failed_args_AddRef( IMediaPlayerFailedEventArgs *iface )
{
    return InterlockedIncrement( &impl_from_IMediaPlayerFailedEventArgs( iface )->ref );
}

static ULONG WINAPI failed_args_Release( IMediaPlayerFailedEventArgs *iface )
{
    struct failed_args *impl = impl_from_IMediaPlayerFailedEventArgs( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref) free( impl );
    return ref;
}

static HRESULT WINAPI failed_args_GetIids( IMediaPlayerFailedEventArgs *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI failed_args_GetRuntimeClassName( IMediaPlayerFailedEventArgs *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.Media.Playback.MediaPlayerFailedEventArgs";
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, class_name );
}

static HRESULT WINAPI failed_args_GetTrustLevel( IMediaPlayerFailedEventArgs *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI failed_args_get_Error( IMediaPlayerFailedEventArgs *iface, MediaPlayerError *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl_from_IMediaPlayerFailedEventArgs( iface )->error;
    return S_OK;
}

static HRESULT WINAPI failed_args_get_ExtendedErrorCode( IMediaPlayerFailedEventArgs *iface, HRESULT *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl_from_IMediaPlayerFailedEventArgs( iface )->extended;
    return S_OK;
}

static HRESULT WINAPI failed_args_get_ErrorMessage( IMediaPlayerFailedEventArgs *iface, HSTRING *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = NULL; /* empty on Windows too */
    return S_OK;
}

static const IMediaPlayerFailedEventArgsVtbl failed_args_vtbl =
{
    failed_args_QueryInterface,
    failed_args_AddRef,
    failed_args_Release,
    failed_args_GetIids,
    failed_args_GetRuntimeClassName,
    failed_args_GetTrustLevel,
    failed_args_get_Error,
    failed_args_get_ExtendedErrorCode,
    failed_args_get_ErrorMessage,
};

HRESULT media_player_failed_args_create( MediaPlayerError error, HRESULT extended, IInspectable **out )
{
    struct failed_args *impl;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IMediaPlayerFailedEventArgs_iface.lpVtbl = &failed_args_vtbl;
    impl->ref = 1;
    impl->error = error;
    impl->extended = extended;
    *out = (IInspectable *)&impl->IMediaPlayerFailedEventArgs_iface;
    return S_OK;
}

struct rate_args
{
    IMediaPlayerRateChangedEventArgs IMediaPlayerRateChangedEventArgs_iface;
    LONG ref;

    DOUBLE rate;
};

static inline struct rate_args *impl_from_IMediaPlayerRateChangedEventArgs( IMediaPlayerRateChangedEventArgs *iface )
{
    return CONTAINING_RECORD( iface, struct rate_args, IMediaPlayerRateChangedEventArgs_iface );
}

static HRESULT WINAPI rate_args_QueryInterface( IMediaPlayerRateChangedEventArgs *iface, REFIID iid, void **out )
{
    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IMediaPlayerRateChangedEventArgs ))
    {
        IMediaPlayerRateChangedEventArgs_AddRef( (*out = iface) );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI rate_args_AddRef( IMediaPlayerRateChangedEventArgs *iface )
{
    return InterlockedIncrement( &impl_from_IMediaPlayerRateChangedEventArgs( iface )->ref );
}

static ULONG WINAPI rate_args_Release( IMediaPlayerRateChangedEventArgs *iface )
{
    struct rate_args *impl = impl_from_IMediaPlayerRateChangedEventArgs( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref) free( impl );
    return ref;
}

static HRESULT WINAPI rate_args_GetIids( IMediaPlayerRateChangedEventArgs *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI rate_args_GetRuntimeClassName( IMediaPlayerRateChangedEventArgs *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.Media.Playback.MediaPlayerRateChangedEventArgs";
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, class_name );
}

static HRESULT WINAPI rate_args_GetTrustLevel( IMediaPlayerRateChangedEventArgs *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI rate_args_get_NewRate( IMediaPlayerRateChangedEventArgs *iface, DOUBLE *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl_from_IMediaPlayerRateChangedEventArgs( iface )->rate;
    return S_OK;
}

static const IMediaPlayerRateChangedEventArgsVtbl rate_args_vtbl =
{
    rate_args_QueryInterface,
    rate_args_AddRef,
    rate_args_Release,
    rate_args_GetIids,
    rate_args_GetRuntimeClassName,
    rate_args_GetTrustLevel,
    rate_args_get_NewRate,
};

HRESULT media_player_rate_changed_args_create( DOUBLE rate, IInspectable **out )
{
    struct rate_args *impl;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IMediaPlayerRateChangedEventArgs_iface.lpVtbl = &rate_args_vtbl;
    impl->ref = 1;
    impl->rate = rate;
    *out = (IInspectable *)&impl->IMediaPlayerRateChangedEventArgs_iface;
    return S_OK;
}

/* There is no class for a marker yet, so nobody can put one in: the list is always empty. */
struct markers
{
    IPlaybackMediaMarkerSequence IPlaybackMediaMarkerSequence_iface;
    IIterable_PlaybackMediaMarker IIterable_PlaybackMediaMarker_iface;
    IIterator_PlaybackMediaMarker IIterator_PlaybackMediaMarker_iface;
    LONG ref;
};

static inline struct markers *impl_from_IPlaybackMediaMarkerSequence( IPlaybackMediaMarkerSequence *iface )
{
    return CONTAINING_RECORD( iface, struct markers, IPlaybackMediaMarkerSequence_iface );
}

static HRESULT WINAPI markers_QueryInterface( IPlaybackMediaMarkerSequence *iface, REFIID iid, void **out )
{
    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IPlaybackMediaMarkerSequence ))
    {
        IPlaybackMediaMarkerSequence_AddRef( (*out = iface) );
        return S_OK;
    }

    if (IsEqualGUID( iid, &IID_IIterable_PlaybackMediaMarker ))
    {
        *out = &impl_from_IPlaybackMediaMarkerSequence( iface )->IIterable_PlaybackMediaMarker_iface;
        IPlaybackMediaMarkerSequence_AddRef( iface );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI markers_AddRef( IPlaybackMediaMarkerSequence *iface )
{
    return InterlockedIncrement( &impl_from_IPlaybackMediaMarkerSequence( iface )->ref );
}

static ULONG WINAPI markers_Release( IPlaybackMediaMarkerSequence *iface )
{
    struct markers *impl = impl_from_IPlaybackMediaMarkerSequence( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref) free( impl );
    return ref;
}

static HRESULT WINAPI markers_GetIids( IPlaybackMediaMarkerSequence *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI markers_GetRuntimeClassName( IPlaybackMediaMarkerSequence *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.Media.Playback.PlaybackMediaMarkerSequence";
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, class_name );
}

static HRESULT WINAPI markers_GetTrustLevel( IPlaybackMediaMarkerSequence *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI markers_get_Size( IPlaybackMediaMarkerSequence *iface, UINT32 *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = 0;
    return S_OK;
}

static HRESULT WINAPI markers_Insert( IPlaybackMediaMarkerSequence *iface, IPlaybackMediaMarker *value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    return E_NOTIMPL;
}

static HRESULT WINAPI markers_Clear( IPlaybackMediaMarkerSequence *iface )
{
    TRACE( "iface %p.\n", iface );
    return S_OK;
}

static const IPlaybackMediaMarkerSequenceVtbl markers_vtbl =
{
    markers_QueryInterface,
    markers_AddRef,
    markers_Release,
    markers_GetIids,
    markers_GetRuntimeClassName,
    markers_GetTrustLevel,
    markers_get_Size,
    markers_Insert,
    markers_Clear,
};

DEFINE_IINSPECTABLE( iterable, IIterable_PlaybackMediaMarker, struct markers, IPlaybackMediaMarkerSequence_iface )

static HRESULT WINAPI iterable_First( IIterable_PlaybackMediaMarker *iface, IIterator_PlaybackMediaMarker **value )
{
    struct markers *impl = impl_from_IIterable_PlaybackMediaMarker( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    /* without items there is no position to keep, so one is enough */
    IIterator_PlaybackMediaMarker_AddRef( (*value = &impl->IIterator_PlaybackMediaMarker_iface) );
    return S_OK;
}

static const IIterable_PlaybackMediaMarkerVtbl iterable_vtbl =
{
    iterable_QueryInterface,
    iterable_AddRef,
    iterable_Release,
    iterable_GetIids,
    iterable_GetRuntimeClassName,
    iterable_GetTrustLevel,
    iterable_First,
};

static inline struct markers *impl_from_IIterator_PlaybackMediaMarker( IIterator_PlaybackMediaMarker *iface )
{
    return CONTAINING_RECORD( iface, struct markers, IIterator_PlaybackMediaMarker_iface );
}

static HRESULT WINAPI iterator_QueryInterface( IIterator_PlaybackMediaMarker *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IIterator_PlaybackMediaMarker ))
    {
        IIterator_PlaybackMediaMarker_AddRef( (*out = iface) );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI iterator_AddRef( IIterator_PlaybackMediaMarker *iface )
{
    return IPlaybackMediaMarkerSequence_AddRef( &impl_from_IIterator_PlaybackMediaMarker( iface )->IPlaybackMediaMarkerSequence_iface );
}

static ULONG WINAPI iterator_Release( IIterator_PlaybackMediaMarker *iface )
{
    return IPlaybackMediaMarkerSequence_Release( &impl_from_IIterator_PlaybackMediaMarker( iface )->IPlaybackMediaMarkerSequence_iface );
}

static HRESULT WINAPI iterator_GetIids( IIterator_PlaybackMediaMarker *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI iterator_GetRuntimeClassName( IIterator_PlaybackMediaMarker *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.Foundation.Collections.IIterator`1<Windows.Media.Playback.PlaybackMediaMarker>";
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, class_name );
}

static HRESULT WINAPI iterator_GetTrustLevel( IIterator_PlaybackMediaMarker *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI iterator_get_Current( IIterator_PlaybackMediaMarker *iface, IPlaybackMediaMarker **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = NULL;
    return E_BOUNDS;
}

static HRESULT WINAPI iterator_get_HasCurrent( IIterator_PlaybackMediaMarker *iface, boolean *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = FALSE;
    return S_OK;
}

static HRESULT WINAPI iterator_MoveNext( IIterator_PlaybackMediaMarker *iface, boolean *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = FALSE;
    return E_BOUNDS;
}

static HRESULT WINAPI iterator_GetMany( IIterator_PlaybackMediaMarker *iface, UINT32 items_size, IPlaybackMediaMarker **items, UINT32 *count )
{
    TRACE( "iface %p, items_size %u, items %p, count %p.\n", iface, items_size, items, count );
    *count = 0;
    return S_OK;
}

static const IIterator_PlaybackMediaMarkerVtbl iterator_vtbl =
{
    iterator_QueryInterface,
    iterator_AddRef,
    iterator_Release,
    iterator_GetIids,
    iterator_GetRuntimeClassName,
    iterator_GetTrustLevel,
    iterator_get_Current,
    iterator_get_HasCurrent,
    iterator_MoveNext,
    iterator_GetMany,
};

HRESULT media_marker_sequence_create( IPlaybackMediaMarkerSequence **out )
{
    struct markers *impl;

    *out = NULL;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IPlaybackMediaMarkerSequence_iface.lpVtbl = &markers_vtbl;
    impl->IIterable_PlaybackMediaMarker_iface.lpVtbl = &iterable_vtbl;
    impl->IIterator_PlaybackMediaMarker_iface.lpVtbl = &iterator_vtbl;
    impl->ref = 1;
    *out = &impl->IPlaybackMediaMarkerSequence_iface;
    return S_OK;
}

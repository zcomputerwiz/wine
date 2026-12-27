/* Windows.Media.Playback.MediaPlaybackItem: a source as something in a list, with what is shown about it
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
#include "wine/weakref.h"
#include "mfidl.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(media);

enum item_event
{
    EVENT_AUDIO_TRACKS_CHANGED,
    EVENT_VIDEO_TRACKS_CHANGED,
    EVENT_TIMED_METADATA_TRACKS_CHANGED,
};

enum list_event
{
    EVENT_SELECTED_INDEX_CHANGED,
    EVENT_PRESENTATION_MODE_CHANGED,
};

/* The three lists of tracks have the same methods, and only differ in the type of what would be in them. */
static const struct track_list_type
{
    const GUID *iid_view;
    const GUID *iid_iterable;
    const GUID *iid_iterator;
    const WCHAR *class_name;
    BOOL select; /* ISingleSelectMediaTrackList, or else IMediaPlaybackTimedMetadataTrackList */
}
audio_list =
{
    &IID_IVectorView_AudioTrack, &IID_IIterable_AudioTrack, &IID_IIterator_AudioTrack,
    RuntimeClass_Windows_Media_Playback_MediaPlaybackAudioTrackList, TRUE
},
video_list =
{
    &IID_IVectorView_VideoTrack, &IID_IIterable_VideoTrack, &IID_IIterator_VideoTrack,
    RuntimeClass_Windows_Media_Playback_MediaPlaybackVideoTrackList, TRUE
},
text_list =
{
    &IID_IVectorView_TimedMetadataTrack, &IID_IIterable_TimedMetadataTrack, &IID_IIterator_TimedMetadataTrack,
    RuntimeClass_Windows_Media_Playback_MediaPlaybackTimedMetadataTrackList, FALSE
};

/* Empty until the source is open, then with its tracks; there are never others. FIXME: a list of texts is always empty. */
struct track_list
{
    IVectorView_AudioTrack IVectorView_AudioTrack_iface;
    IIterable_AudioTrack IIterable_AudioTrack_iface;
    ISingleSelectMediaTrackList ISingleSelectMediaTrackList_iface;
    IMediaPlaybackTimedMetadataTrackList IMediaPlaybackTimedMetadataTrackList_iface;
    LONG ref;
    const struct track_list_type *type;
    struct handler_list handlers;
    IMediaTrack **tracks; /* set before the count */
    LONG count;
    LONG selected;
};

struct track_iterator
{
    IIterator_AudioTrack IIterator_AudioTrack_iface;
    LONG ref;
    const struct track_list_type *type;
    struct track_list *list; /* a reference */
    UINT32 count, index;
};

static UINT32 track_list_count( struct track_list *list )
{
    return InterlockedCompareExchange( &list->count, 0, 0 );
}

static inline struct track_iterator *impl_from_IIterator_AudioTrack( IIterator_AudioTrack *iface )
{
    return CONTAINING_RECORD( iface, struct track_iterator, IIterator_AudioTrack_iface );
}

static HRESULT WINAPI iterator_QueryInterface( IIterator_AudioTrack *iface, REFIID iid, void **out )
{
    struct track_iterator *impl = impl_from_IIterator_AudioTrack( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, impl->type->iid_iterator ))
    {
        *out = iface;
        IIterator_AudioTrack_AddRef( *out );
        return S_OK;
    }
    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI iterator_AddRef( IIterator_AudioTrack *iface )
{
    return InterlockedIncrement( &impl_from_IIterator_AudioTrack( iface )->ref );
}

static ULONG WINAPI iterator_Release( IIterator_AudioTrack *iface )
{
    struct track_iterator *impl = impl_from_IIterator_AudioTrack( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    if (!ref)
    {
        IVectorView_AudioTrack_Release( &impl->list->IVectorView_AudioTrack_iface );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI iterator_GetIids( IIterator_AudioTrack *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI iterator_GetRuntimeClassName( IIterator_AudioTrack *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI iterator_GetTrustLevel( IIterator_AudioTrack *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI iterator_get_Current( IIterator_AudioTrack *iface, IMediaTrack **value )
{
    struct track_iterator *impl = impl_from_IIterator_AudioTrack( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    *value = NULL;
    if (impl->index >= impl->count) return E_BOUNDS;
    IMediaTrack_AddRef( (*value = impl->list->tracks[impl->index]) );
    return S_OK;
}

static HRESULT WINAPI iterator_get_HasCurrent( IIterator_AudioTrack *iface, boolean *value )
{
    struct track_iterator *impl = impl_from_IIterator_AudioTrack( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->index < impl->count;
    return S_OK;
}

static HRESULT WINAPI iterator_MoveNext( IIterator_AudioTrack *iface, boolean *value )
{
    struct track_iterator *impl = impl_from_IIterator_AudioTrack( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    if (impl->index < impl->count) impl->index++;
    *value = impl->index < impl->count;
    return S_OK;
}

static HRESULT WINAPI iterator_GetMany( IIterator_AudioTrack *iface, UINT32 items_size, IMediaTrack **items, UINT32 *count )
{
    struct track_iterator *impl = impl_from_IIterator_AudioTrack( iface );

    TRACE( "iface %p, items_size %u, items %p, count %p.\n", iface, items_size, items, count );
    for (*count = 0; *count < items_size && impl->index < impl->count; (*count)++)
        IMediaTrack_AddRef( (items[*count] = impl->list->tracks[impl->index++]) );
    return S_OK;
}

static const struct IIterator_AudioTrackVtbl iterator_vtbl =
{
    iterator_QueryInterface,
    iterator_AddRef,
    iterator_Release,
    /* IInspectable methods */
    iterator_GetIids,
    iterator_GetRuntimeClassName,
    iterator_GetTrustLevel,
    /* IIterator<AudioTrack> methods */
    iterator_get_Current,
    iterator_get_HasCurrent,
    iterator_MoveNext,
    iterator_GetMany,
};

static inline struct track_list *impl_from_IVectorView_AudioTrack( IVectorView_AudioTrack *iface )
{
    return CONTAINING_RECORD( iface, struct track_list, IVectorView_AudioTrack_iface );
}

static HRESULT WINAPI view_QueryInterface( IVectorView_AudioTrack *iface, REFIID iid, void **out )
{
    struct track_list *impl = impl_from_IVectorView_AudioTrack( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, impl->type->iid_view ))
        *out = &impl->IVectorView_AudioTrack_iface;
    else if (IsEqualGUID( iid, impl->type->iid_iterable ))
        *out = &impl->IIterable_AudioTrack_iface;
    else if (impl->type->select && IsEqualGUID( iid, &IID_ISingleSelectMediaTrackList ))
        *out = &impl->ISingleSelectMediaTrackList_iface;
    else if (!impl->type->select && IsEqualGUID( iid, &IID_IMediaPlaybackTimedMetadataTrackList ))
        *out = &impl->IMediaPlaybackTimedMetadataTrackList_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IVectorView_AudioTrack_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI view_AddRef( IVectorView_AudioTrack *iface )
{
    struct track_list *impl = impl_from_IVectorView_AudioTrack( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI view_Release( IVectorView_AudioTrack *iface )
{
    struct track_list *impl = impl_from_IVectorView_AudioTrack( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        while (impl->count) IMediaTrack_Release( impl->tracks[--impl->count] );
        free( impl->tracks );
        handler_list_clear( &impl->handlers );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI view_GetIids( IVectorView_AudioTrack *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI view_GetRuntimeClassName( IVectorView_AudioTrack *iface, HSTRING *class_name )
{
    const WCHAR *name = impl_from_IVectorView_AudioTrack( iface )->type->class_name;
    return WindowsCreateString( name, wcslen( name ), class_name );
}

static HRESULT WINAPI view_GetTrustLevel( IVectorView_AudioTrack *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI view_GetAt( IVectorView_AudioTrack *iface, UINT32 index, IMediaTrack **value )
{
    struct track_list *impl = impl_from_IVectorView_AudioTrack( iface );

    TRACE( "iface %p, index %u, value %p.\n", iface, index, value );
    *value = NULL;
    if (index >= track_list_count( impl )) return E_BOUNDS;
    IMediaTrack_AddRef( (*value = impl->tracks[index]) );
    return S_OK;
}

static HRESULT WINAPI view_get_Size( IVectorView_AudioTrack *iface, UINT32 *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = track_list_count( impl_from_IVectorView_AudioTrack( iface ) );
    return S_OK;
}

static HRESULT WINAPI view_IndexOf( IVectorView_AudioTrack *iface, IMediaTrack *element, UINT32 *index, boolean *found )
{
    struct track_list *impl = impl_from_IVectorView_AudioTrack( iface );
    UINT32 i, count = track_list_count( impl );

    TRACE( "iface %p, element %p, index %p, found %p.\n", iface, element, index, found );
    for (i = 0; i < count && impl->tracks[i] != element; i++) {}
    *found = i < count;
    *index = *found ? i : 0;
    return S_OK;
}

static HRESULT WINAPI view_GetMany( IVectorView_AudioTrack *iface, UINT32 start_index, UINT32 items_size, IMediaTrack **items, UINT32 *count )
{
    struct track_list *impl = impl_from_IVectorView_AudioTrack( iface );
    UINT32 size = track_list_count( impl );

    TRACE( "iface %p, start_index %u, items_size %u, items %p, count %p.\n", iface, start_index, items_size, items, count );
    *count = 0;
    if (start_index > size) return E_BOUNDS;
    for (; *count < items_size && start_index + *count < size; (*count)++) IMediaTrack_AddRef( (items[*count] = impl->tracks[start_index + *count]) );
    return S_OK;
}

static const struct IVectorView_AudioTrackVtbl view_vtbl =
{
    view_QueryInterface,
    view_AddRef,
    view_Release,
    /* IInspectable methods */
    view_GetIids,
    view_GetRuntimeClassName,
    view_GetTrustLevel,
    /* IVectorView<AudioTrack> methods */
    view_GetAt,
    view_get_Size,
    view_IndexOf,
    view_GetMany,
};

DEFINE_IINSPECTABLE( iterable, IIterable_AudioTrack, struct track_list, IVectorView_AudioTrack_iface )

static HRESULT WINAPI iterable_First( IIterable_AudioTrack *iface, IIterator_AudioTrack **value )
{
    struct track_iterator *impl;

    TRACE( "iface %p, value %p.\n", iface, value );

    *value = NULL;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IIterator_AudioTrack_iface.lpVtbl = &iterator_vtbl;
    impl->ref = 1;
    impl->list = impl_from_IIterable_AudioTrack( iface );
    impl->type = impl->list->type;
    impl->count = track_list_count( impl->list );
    IVectorView_AudioTrack_AddRef( &impl->list->IVectorView_AudioTrack_iface );
    *value = &impl->IIterator_AudioTrack_iface;
    return S_OK;
}

static const struct IIterable_AudioTrackVtbl iterable_vtbl =
{
    iterable_QueryInterface,
    iterable_AddRef,
    iterable_Release,
    /* IInspectable methods */
    iterable_GetIids,
    iterable_GetRuntimeClassName,
    iterable_GetTrustLevel,
    /* IIterable<AudioTrack> methods */
    iterable_First,
};

DEFINE_IINSPECTABLE( select, ISingleSelectMediaTrackList, struct track_list, IVectorView_AudioTrack_iface )

static HRESULT WINAPI select_add_SelectedIndexChanged( ISingleSelectMediaTrackList *iface, ITypedEventHandler_ISingleSelectMediaTrackList_IInspectable *handler,
                                                       EventRegistrationToken *token )
{
    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );
    return handler_list_add( &impl_from_ISingleSelectMediaTrackList( iface )->handlers, EVENT_SELECTED_INDEX_CHANGED, handler, token );
}

static HRESULT WINAPI select_remove_SelectedIndexChanged( ISingleSelectMediaTrackList *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return handler_list_remove( &impl_from_ISingleSelectMediaTrackList( iface )->handlers, EVENT_SELECTED_INDEX_CHANGED, token );
}

static HRESULT WINAPI select_put_SelectedIndex( ISingleSelectMediaTrackList *iface, INT32 value )
{
    struct track_list *impl = impl_from_ISingleSelectMediaTrackList( iface );

    TRACE( "iface %p, value %d.\n", iface, value );
    if (value < 0 || value >= track_list_count( impl )) return E_INVALIDARG;
    if (InterlockedExchange( &impl->selected, value ) != value)
    {
        FIXME( "track %d is not the one that plays.\n", value );
        handler_list_raise( &impl->handlers, EVENT_SELECTED_INDEX_CHANGED, iface, NULL );
    }
    return S_OK;
}

static HRESULT WINAPI select_get_SelectedIndex( ISingleSelectMediaTrackList *iface, INT32 *value )
{
    struct track_list *impl = impl_from_ISingleSelectMediaTrackList( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    *value = track_list_count( impl ) ? impl->selected : -1;
    return S_OK;
}

static const struct ISingleSelectMediaTrackListVtbl select_vtbl =
{
    select_QueryInterface,
    select_AddRef,
    select_Release,
    /* IInspectable methods */
    select_GetIids,
    select_GetRuntimeClassName,
    select_GetTrustLevel,
    /* ISingleSelectMediaTrackList methods */
    select_add_SelectedIndexChanged,
    select_remove_SelectedIndexChanged,
    select_put_SelectedIndex,
    select_get_SelectedIndex,
};

DEFINE_IINSPECTABLE( text, IMediaPlaybackTimedMetadataTrackList, struct track_list, IVectorView_AudioTrack_iface )

static HRESULT WINAPI text_add_PresentationModeChanged( IMediaPlaybackTimedMetadataTrackList *iface,
                                                        ITypedEventHandler_MediaPlaybackTimedMetadataTrackList_TimedMetadataPresentationModeChangedEventArgs *handler,
                                                        EventRegistrationToken *token )
{
    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );
    return handler_list_add( &impl_from_IMediaPlaybackTimedMetadataTrackList( iface )->handlers, EVENT_PRESENTATION_MODE_CHANGED, handler, token );
}

static HRESULT WINAPI text_remove_PresentationModeChanged( IMediaPlaybackTimedMetadataTrackList *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return handler_list_remove( &impl_from_IMediaPlaybackTimedMetadataTrackList( iface )->handlers, EVENT_PRESENTATION_MODE_CHANGED, token );
}

static HRESULT WINAPI text_GetPresentationMode( IMediaPlaybackTimedMetadataTrackList *iface, UINT32 index, TimedMetadataTrackPresentationMode *value )
{
    TRACE( "iface %p, index %u, value %p.\n", iface, index, value );
    *value = TimedMetadataTrackPresentationMode_Disabled;
    return E_BOUNDS;
}

static HRESULT WINAPI text_SetPresentationMode( IMediaPlaybackTimedMetadataTrackList *iface, UINT32 index, TimedMetadataTrackPresentationMode value )
{
    TRACE( "iface %p, index %u, value %d.\n", iface, index, value );
    return E_BOUNDS;
}

static const struct IMediaPlaybackTimedMetadataTrackListVtbl text_vtbl =
{
    text_QueryInterface,
    text_AddRef,
    text_Release,
    /* IInspectable methods */
    text_GetIids,
    text_GetRuntimeClassName,
    text_GetTrustLevel,
    /* IMediaPlaybackTimedMetadataTrackList methods */
    text_add_PresentationModeChanged,
    text_remove_PresentationModeChanged,
    text_GetPresentationMode,
    text_SetPresentationMode,
};

static struct track_list *track_list_create( const struct track_list_type *type )
{
    struct track_list *impl;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return NULL;
    impl->IVectorView_AudioTrack_iface.lpVtbl = &view_vtbl;
    impl->IIterable_AudioTrack_iface.lpVtbl = &iterable_vtbl;
    impl->ISingleSelectMediaTrackList_iface.lpVtbl = &select_vtbl;
    impl->IMediaPlaybackTimedMetadataTrackList_iface.lpVtbl = &text_vtbl;
    impl->ref = 1;
    impl->type = type;
    return impl;
}

struct playback_item
{
    IMediaPlaybackItem IMediaPlaybackItem_iface;
    IMediaPlaybackItem2 IMediaPlaybackItem2_iface;
    IMediaPlaybackItem3 IMediaPlaybackItem3_iface;
    IMediaPlaybackSource IMediaPlaybackSource_iface;
    IAgileObject IAgileObject_iface;
    struct weak_reference_source weak_reference_source;

    IMediaSource2 *source;
    struct track_list *audio, *video, *text;
    struct handler_list handlers;
    TimeSpan start_time, duration_limit;
    BOOL has_duration_limit;

    CRITICAL_SECTION cs;
    boolean can_skip, disabled;
    AutoLoadedDisplayPropertyKind auto_loaded;
    IMediaItemDisplayProperties *display;
    BOOL has_tracks, tracks_told;
};

static inline struct playback_item *impl_from_IMediaPlaybackItem( IMediaPlaybackItem *iface )
{
    return CONTAINING_RECORD( iface, struct playback_item, IMediaPlaybackItem_iface );
}

static HRESULT WINAPI item_QueryInterface( IMediaPlaybackItem *iface, REFIID iid, void **out )
{
    struct playback_item *impl = impl_from_IMediaPlaybackItem( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IMediaPlaybackItem ))
        *out = &impl->IMediaPlaybackItem_iface;
    else if (IsEqualGUID( iid, &IID_IMediaPlaybackItem2 ))
        *out = &impl->IMediaPlaybackItem2_iface;
    else if (IsEqualGUID( iid, &IID_IMediaPlaybackItem3 ))
        *out = &impl->IMediaPlaybackItem3_iface;
    else if (IsEqualGUID( iid, &IID_IMediaPlaybackSource ))
        *out = &impl->IMediaPlaybackSource_iface;
    else if (IsEqualGUID( iid, &IID_IAgileObject ))
        *out = &impl->IAgileObject_iface;
    else if (IsEqualGUID( iid, &IID_IWeakReferenceSource ))
        *out = &impl->weak_reference_source.IWeakReferenceSource_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IMediaPlaybackItem_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI item_AddRef( IMediaPlaybackItem *iface )
{
    struct playback_item *impl = impl_from_IMediaPlaybackItem( iface );
    ULONG ref = weak_reference_strong_add_ref( &impl->weak_reference_source );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI item_Release( IMediaPlaybackItem *iface )
{
    struct playback_item *impl = impl_from_IMediaPlaybackItem( iface );
    ULONG ref = weak_reference_strong_release( &impl->weak_reference_source );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        IMediaSource2_Release( impl->source );
        if (impl->audio) view_Release( &impl->audio->IVectorView_AudioTrack_iface );
        if (impl->video) view_Release( &impl->video->IVectorView_AudioTrack_iface );
        if (impl->text) view_Release( &impl->text->IVectorView_AudioTrack_iface );
        if (impl->display) IMediaItemDisplayProperties_Release( impl->display );
        handler_list_clear( &impl->handlers );
        impl->cs.DebugInfo->Spare[0] = 0;
        DeleteCriticalSection( &impl->cs );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI item_GetIids( IMediaPlaybackItem *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI item_GetRuntimeClassName( IMediaPlaybackItem *iface, HSTRING *class_name )
{
    const WCHAR *name = RuntimeClass_Windows_Media_Playback_MediaPlaybackItem;
    return WindowsCreateString( name, wcslen( name ), class_name );
}

static HRESULT WINAPI item_GetTrustLevel( IMediaPlaybackItem *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

#define DEFINE_ITEM_EVENT( name, event )                                                                                             \
    static HRESULT WINAPI item_add_##name( IMediaPlaybackItem *iface, ITypedEventHandler_MediaPlaybackItem_IVectorChangedEventArgs *handler, \
                                           EventRegistrationToken *token )                                                           \
    {                                                                                                                                \
        TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );                                                         \
        return handler_list_add( &impl_from_IMediaPlaybackItem( iface )->handlers, event, handler, token );                          \
    }                                                                                                                                \
    static HRESULT WINAPI item_remove_##name( IMediaPlaybackItem *iface, EventRegistrationToken token )                              \
    {                                                                                                                                \
        TRACE( "iface %p, token %#I64x.\n", iface, token.value );                                                                    \
        return handler_list_remove( &impl_from_IMediaPlaybackItem( iface )->handlers, event, token );                                \
    }

DEFINE_ITEM_EVENT( AudioTracksChanged, EVENT_AUDIO_TRACKS_CHANGED )
DEFINE_ITEM_EVENT( VideoTracksChanged, EVENT_VIDEO_TRACKS_CHANGED )
DEFINE_ITEM_EVENT( TimedMetadataTracksChanged, EVENT_TIMED_METADATA_TRACKS_CHANGED )

static HRESULT WINAPI item_get_Source( IMediaPlaybackItem *iface, IMediaSource2 **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl_from_IMediaPlaybackItem( iface )->source;
    IMediaSource2_AddRef( *value );
    return S_OK;
}

static HRESULT WINAPI item_get_AudioTracks( IMediaPlaybackItem *iface, IVectorView_AudioTrack **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = &impl_from_IMediaPlaybackItem( iface )->audio->IVectorView_AudioTrack_iface;
    IVectorView_AudioTrack_AddRef( *value );
    return S_OK;
}

static HRESULT WINAPI item_get_VideoTracks( IMediaPlaybackItem *iface, IVectorView_VideoTrack **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = (IVectorView_VideoTrack *)&impl_from_IMediaPlaybackItem( iface )->video->IVectorView_AudioTrack_iface;
    IVectorView_VideoTrack_AddRef( *value );
    return S_OK;
}

static HRESULT WINAPI item_get_TimedMetadataTracks( IMediaPlaybackItem *iface, IVectorView_TimedMetadataTrack **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = (IVectorView_TimedMetadataTrack *)&impl_from_IMediaPlaybackItem( iface )->text->IVectorView_AudioTrack_iface;
    IVectorView_TimedMetadataTrack_AddRef( *value );
    return S_OK;
}

static const struct IMediaPlaybackItemVtbl item_vtbl =
{
    item_QueryInterface,
    item_AddRef,
    item_Release,
    /* IInspectable methods */
    item_GetIids,
    item_GetRuntimeClassName,
    item_GetTrustLevel,
    /* IMediaPlaybackItem methods */
    item_add_AudioTracksChanged,
    item_remove_AudioTracksChanged,
    item_add_VideoTracksChanged,
    item_remove_VideoTracksChanged,
    item_add_TimedMetadataTracksChanged,
    item_remove_TimedMetadataTracksChanged,
    item_get_Source,
    item_get_AudioTracks,
    item_get_VideoTracks,
    item_get_TimedMetadataTracks,
};

DEFINE_IINSPECTABLE( item2, IMediaPlaybackItem2, struct playback_item, IMediaPlaybackItem_iface )

static HRESULT WINAPI item2_get_BreakSchedule( IMediaPlaybackItem2 *iface, IInspectable **value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    *value = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI item2_get_StartTime( IMediaPlaybackItem2 *iface, TimeSpan *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl_from_IMediaPlaybackItem2( iface )->start_time;
    return S_OK;
}

static HRESULT WINAPI item2_get_DurationLimit( IMediaPlaybackItem2 *iface, IReference_TimeSpan **value )
{
    struct playback_item *impl = impl_from_IMediaPlaybackItem2( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    *value = NULL;
    return impl->has_duration_limit ? time_span_reference_create( impl->duration_limit.Duration, value ) : S_OK;
}

static HRESULT WINAPI item2_get_CanSkip( IMediaPlaybackItem2 *iface, boolean *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl_from_IMediaPlaybackItem2( iface )->can_skip;
    return S_OK;
}

static HRESULT WINAPI item2_put_CanSkip( IMediaPlaybackItem2 *iface, boolean value )
{
    TRACE( "iface %p, value %d.\n", iface, value );
    impl_from_IMediaPlaybackItem2( iface )->can_skip = !!value;
    return S_OK;
}

/* the program gets a copy, and it has no effect before it is applied */
static HRESULT WINAPI item2_GetDisplayProperties( IMediaPlaybackItem2 *iface, IMediaItemDisplayProperties **value )
{
    struct playback_item *impl = impl_from_IMediaPlaybackItem2( iface );
    IMediaItemDisplayProperties *display;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    EnterCriticalSection( &impl->cs );
    if ((display = impl->display)) IMediaItemDisplayProperties_AddRef( display );
    LeaveCriticalSection( &impl->cs );
    hr = display_properties_create( display, value );
    if (display) IMediaItemDisplayProperties_Release( display );
    return hr;
}

static HRESULT WINAPI item2_ApplyDisplayProperties( IMediaPlaybackItem2 *iface, IMediaItemDisplayProperties *value )
{
    struct playback_item *impl = impl_from_IMediaPlaybackItem2( iface );
    IMediaItemDisplayProperties *display, *old;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    if (FAILED(hr = display_properties_create( value, &display ))) return hr;
    EnterCriticalSection( &impl->cs );
    old = impl->display;
    impl->display = display;
    LeaveCriticalSection( &impl->cs );
    if (old) IMediaItemDisplayProperties_Release( old );
    return S_OK;
}

static const struct IMediaPlaybackItem2Vtbl item2_vtbl =
{
    item2_QueryInterface,
    item2_AddRef,
    item2_Release,
    /* IInspectable methods */
    item2_GetIids,
    item2_GetRuntimeClassName,
    item2_GetTrustLevel,
    /* IMediaPlaybackItem2 methods */
    item2_get_BreakSchedule,
    item2_get_StartTime,
    item2_get_DurationLimit,
    item2_get_CanSkip,
    item2_put_CanSkip,
    item2_GetDisplayProperties,
    item2_ApplyDisplayProperties,
};

DEFINE_IINSPECTABLE( item3, IMediaPlaybackItem3, struct playback_item, IMediaPlaybackItem_iface )

static HRESULT WINAPI item3_get_IsDisabledInPlaybackList( IMediaPlaybackItem3 *iface, boolean *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl_from_IMediaPlaybackItem3( iface )->disabled;
    return S_OK;
}

static HRESULT WINAPI item3_put_IsDisabledInPlaybackList( IMediaPlaybackItem3 *iface, boolean value )
{
    TRACE( "iface %p, value %d.\n", iface, value );
    impl_from_IMediaPlaybackItem3( iface )->disabled = !!value;
    return S_OK;
}

static HRESULT WINAPI item3_get_TotalDownloadProgress( IMediaPlaybackItem3 *iface, DOUBLE *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = 0.0;
    return S_OK;
}

static HRESULT WINAPI item3_get_AutoLoadedDisplayProperties( IMediaPlaybackItem3 *iface, AutoLoadedDisplayPropertyKind *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl_from_IMediaPlaybackItem3( iface )->auto_loaded;
    return S_OK;
}

static HRESULT WINAPI item3_put_AutoLoadedDisplayProperties( IMediaPlaybackItem3 *iface, AutoLoadedDisplayPropertyKind value )
{
    TRACE( "iface %p, value %d.\n", iface, value );
    if (value != AutoLoadedDisplayPropertyKind_None) FIXME( "nothing is loaded.\n" );
    impl_from_IMediaPlaybackItem3( iface )->auto_loaded = value;
    return S_OK;
}

static const struct IMediaPlaybackItem3Vtbl item3_vtbl =
{
    item3_QueryInterface,
    item3_AddRef,
    item3_Release,
    /* IInspectable methods */
    item3_GetIids,
    item3_GetRuntimeClassName,
    item3_GetTrustLevel,
    /* IMediaPlaybackItem3 methods */
    item3_get_IsDisabledInPlaybackList,
    item3_put_IsDisabledInPlaybackList,
    item3_get_TotalDownloadProgress,
    item3_get_AutoLoadedDisplayProperties,
    item3_put_AutoLoadedDisplayProperties,
};

DEFINE_IINSPECTABLE( playback_source, IMediaPlaybackSource, struct playback_item, IMediaPlaybackItem_iface )

static const struct IMediaPlaybackSourceVtbl playback_source_vtbl =
{
    playback_source_QueryInterface,
    playback_source_AddRef,
    playback_source_Release,
    /* IInspectable methods */
    playback_source_GetIids,
    playback_source_GetRuntimeClassName,
    playback_source_GetTrustLevel,
};

static inline struct playback_item *impl_from_IAgileObject( IAgileObject *iface )
{
    return CONTAINING_RECORD( iface, struct playback_item, IAgileObject_iface );
}

static HRESULT WINAPI agile_QueryInterface( IAgileObject *iface, REFIID iid, void **out )
{
    return IMediaPlaybackItem_QueryInterface( &impl_from_IAgileObject( iface )->IMediaPlaybackItem_iface, iid, out );
}

static ULONG WINAPI agile_AddRef( IAgileObject *iface )
{
    return IMediaPlaybackItem_AddRef( &impl_from_IAgileObject( iface )->IMediaPlaybackItem_iface );
}

static ULONG WINAPI agile_Release( IAgileObject *iface )
{
    return IMediaPlaybackItem_Release( &impl_from_IAgileObject( iface )->IMediaPlaybackItem_iface );
}

static const struct IAgileObjectVtbl agile_vtbl =
{
    agile_QueryInterface,
    agile_AddRef,
    agile_Release,
};

static void add_track( struct track_list *list, IMediaTrack **tracks, UINT32 count )
{
    if (!count || !(list->tracks = malloc( count * sizeof(*tracks) )))
    {
        while (count) IMediaTrack_Release( tracks[--count] );
        return;
    }
    memcpy( list->tracks, tracks, count * sizeof(*tracks) );
    InterlockedExchange( &list->count, count );
}

void playback_item_set_tracks( IMediaPlaybackItem *iface, IMFPresentationDescriptor *desc )
{
    struct playback_item *impl = impl_from_IMediaPlaybackItem( iface );
    IMediaTrack *audio[32], *video[32], *track;
    UINT32 audio_count = 0, video_count = 0;
    IMFStreamDescriptor *stream;
    BOOL has_tracks, selected, is_video;
    DWORD i, count;

    if (FAILED(IMFPresentationDescriptor_GetStreamDescriptorCount( desc, &count ))) return;
    EnterCriticalSection( &impl->cs );
    has_tracks = impl->has_tracks;
    impl->has_tracks = TRUE;
    LeaveCriticalSection( &impl->cs );
    if (has_tracks) return;

    for (i = 0; i < count; i++)
    {
        if (FAILED(IMFPresentationDescriptor_GetStreamDescriptorByIndex( desc, i, &selected, &stream ))) continue;
        if (SUCCEEDED(media_track_create( stream, i, impl->weak_reference_source.weak_reference, &is_video, &track )))
        {
            if (is_video && video_count < ARRAY_SIZE(video)) video[video_count++] = track;
            else if (!is_video && audio_count < ARRAY_SIZE(audio)) audio[audio_count++] = track;
            else IMediaTrack_Release( track );
        }
        IMFStreamDescriptor_Release( stream );
    }
    TRACE( "item %p: %u tracks of sound, %u of pictures.\n", iface, audio_count, video_count );
    add_track( impl->audio, audio, audio_count );
    add_track( impl->video, video, video_count );
}

static void raise_selected( struct track_list *list )
{
    if (track_list_count( list )) handler_list_raise( &list->handlers, EVENT_SELECTED_INDEX_CHANGED, &list->ISingleSelectMediaTrackList_iface, NULL );
}

static void raise_inserted( struct playback_item *impl, struct track_list *list, enum item_event event )
{
    IVectorChangedEventArgs *args;
    UINT32 i, count = track_list_count( list );

    for (i = 0; i < count; i++)
    {
        if (!(args = inserted_args_create( i ))) continue;
        handler_list_raise( &impl->handlers, event, &impl->IMediaPlaybackItem_iface, args );
        IVectorChangedEventArgs_Release( args );
    }
}

void playback_item_raise_tracks( IMediaPlaybackItem *iface )
{
    struct playback_item *impl = impl_from_IMediaPlaybackItem( iface );
    BOOL told;

    EnterCriticalSection( &impl->cs );
    told = impl->tracks_told;
    impl->tracks_told = TRUE;
    LeaveCriticalSection( &impl->cs );
    if (told) return;
    raise_selected( impl->video );
    raise_selected( impl->audio );
    raise_inserted( impl, impl->video, EVENT_VIDEO_TRACKS_CHANGED );
    raise_inserted( impl, impl->audio, EVENT_AUDIO_TRACKS_CHANGED );
}

static HRESULT item_create( IMediaSource2 *source, TimeSpan start_time, const TimeSpan *duration_limit, IMediaPlaybackItem **out )
{
    IMFPresentationDescriptor *desc;
    struct playback_item *impl;
    HRESULT hr;

    *out = NULL;
    if (!source) return E_INVALIDARG;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    if (FAILED(hr = weak_reference_source_init( &impl->weak_reference_source, (IUnknown *)&impl->IMediaPlaybackItem_iface )))
    {
        free( impl );
        return hr;
    }
    impl->IMediaPlaybackItem_iface.lpVtbl = &item_vtbl;
    impl->IMediaPlaybackItem2_iface.lpVtbl = &item2_vtbl;
    impl->IMediaPlaybackItem3_iface.lpVtbl = &item3_vtbl;
    impl->IMediaPlaybackSource_iface.lpVtbl = &playback_source_vtbl;
    impl->IAgileObject_iface.lpVtbl = &agile_vtbl;
    impl->start_time = start_time;
    if ((impl->has_duration_limit = !!duration_limit)) impl->duration_limit = *duration_limit;
    impl->can_skip = TRUE;
    InitializeCriticalSectionEx( &impl->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    impl->cs.DebugInfo->Spare[0] = (DWORD_PTR)( __FILE__ ": playback_item.cs" );
    impl->source = source;
    IMediaSource2_AddRef( source );

    if (!(impl->audio = track_list_create( &audio_list )) || !(impl->video = track_list_create( &video_list )) ||
        !(impl->text = track_list_create( &text_list )))
        hr = E_OUTOFMEMORY;
    else
        hr = media_source_set_item( source, impl->weak_reference_source.weak_reference );
    if (FAILED(hr))
    {
        IMediaPlaybackItem_Release( &impl->IMediaPlaybackItem_iface );
        return hr;
    }
    /* nobody can wait for the events of one whose source is open already */
    if (SUCCEEDED(media_source_get_descriptor( source, &desc )))
    {
        playback_item_set_tracks( &impl->IMediaPlaybackItem_iface, desc );
        IMFPresentationDescriptor_Release( desc );
    }
    *out = &impl->IMediaPlaybackItem_iface;
    TRACE( "created %p.\n", *out );
    return S_OK;
}

struct item_statics
{
    IActivationFactory IActivationFactory_iface;
    IMediaPlaybackItemFactory IMediaPlaybackItemFactory_iface;
    IMediaPlaybackItemFactory2 IMediaPlaybackItemFactory2_iface;
    IMediaPlaybackItemStatics IMediaPlaybackItemStatics_iface;
    LONG ref;
};

static inline struct item_statics *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct item_statics, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct item_statics *impl = impl_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IActivationFactory ))
        *out = &impl->IActivationFactory_iface;
    else if (IsEqualGUID( iid, &IID_IMediaPlaybackItemFactory ))
        *out = &impl->IMediaPlaybackItemFactory_iface;
    else if (IsEqualGUID( iid, &IID_IMediaPlaybackItemFactory2 ))
        *out = &impl->IMediaPlaybackItemFactory2_iface;
    else if (IsEqualGUID( iid, &IID_IMediaPlaybackItemStatics ))
        *out = &impl->IMediaPlaybackItemStatics_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IActivationFactory_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    struct item_statics *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    struct item_statics *impl = impl_from_IActivationFactory( iface );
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

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    TRACE( "iface %p, instance %p.\n", iface, instance );
    *instance = NULL;
    return E_NOTIMPL;
}

static const struct IActivationFactoryVtbl factory_vtbl =
{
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

DEFINE_IINSPECTABLE( create, IMediaPlaybackItemFactory, struct item_statics, IActivationFactory_iface )

static HRESULT WINAPI create_Create( IMediaPlaybackItemFactory *iface, IMediaSource2 *source, IMediaPlaybackItem **value )
{
    static const TimeSpan zero;

    TRACE( "iface %p, source %p, value %p.\n", iface, source, value );
    return item_create( source, zero, NULL, value );
}

static const struct IMediaPlaybackItemFactoryVtbl create_vtbl =
{
    create_QueryInterface,
    create_AddRef,
    create_Release,
    /* IInspectable methods */
    create_GetIids,
    create_GetRuntimeClassName,
    create_GetTrustLevel,
    /* IMediaPlaybackItemFactory methods */
    create_Create,
};

DEFINE_IINSPECTABLE( create2, IMediaPlaybackItemFactory2, struct item_statics, IActivationFactory_iface )

static HRESULT WINAPI create2_CreateWithStartTime( IMediaPlaybackItemFactory2 *iface, IMediaSource2 *source, TimeSpan start_time, IMediaPlaybackItem **value )
{
    TRACE( "iface %p, source %p, start_time %s, value %p.\n", iface, source, wine_dbgstr_longlong( start_time.Duration ), value );
    if (start_time.Duration) FIXME( "the start time is only kept.\n" );
    return item_create( source, start_time, NULL, value );
}

static HRESULT WINAPI create2_CreateWithStartTimeAndDurationLimit( IMediaPlaybackItemFactory2 *iface, IMediaSource2 *source, TimeSpan start_time,
                                                                   TimeSpan duration_limit, IMediaPlaybackItem **value )
{
    TRACE( "iface %p, source %p, start_time %s, duration_limit %s, value %p.\n", iface, source, wine_dbgstr_longlong( start_time.Duration ),
           wine_dbgstr_longlong( duration_limit.Duration ), value );
    FIXME( "the start time and the limit are only kept.\n" );
    return item_create( source, start_time, &duration_limit, value );
}

static const struct IMediaPlaybackItemFactory2Vtbl create2_vtbl =
{
    create2_QueryInterface,
    create2_AddRef,
    create2_Release,
    /* IInspectable methods */
    create2_GetIids,
    create2_GetRuntimeClassName,
    create2_GetTrustLevel,
    /* IMediaPlaybackItemFactory2 methods */
    create2_CreateWithStartTime,
    create2_CreateWithStartTimeAndDurationLimit,
};

DEFINE_IINSPECTABLE( statics, IMediaPlaybackItemStatics, struct item_statics, IActivationFactory_iface )

static HRESULT WINAPI statics_FindFromMediaSource( IMediaPlaybackItemStatics *iface, IMediaSource2 *source, IMediaPlaybackItem **value )
{
    TRACE( "iface %p, source %p, value %p.\n", iface, source, value );
    *value = NULL;
    return source ? media_source_get_item( source, value ) : E_INVALIDARG;
}

static const struct IMediaPlaybackItemStaticsVtbl statics_vtbl =
{
    statics_QueryInterface,
    statics_AddRef,
    statics_Release,
    /* IInspectable methods */
    statics_GetIids,
    statics_GetRuntimeClassName,
    statics_GetTrustLevel,
    /* IMediaPlaybackItemStatics methods */
    statics_FindFromMediaSource,
};

static struct item_statics item_statics =
{
    {&factory_vtbl},
    {&create_vtbl},
    {&create2_vtbl},
    {&statics_vtbl},
    1,
};

IActivationFactory *playback_item_factory = &item_statics.IActivationFactory_iface;

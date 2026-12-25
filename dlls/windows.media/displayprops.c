/* Windows.Media.Playback.MediaItemDisplayProperties: what is shown about an item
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

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(media);

/* the objects are agile, and their values are only read and written for a moment */
static SRWLOCK values_lock = SRWLOCK_INIT;

static HRESULT get_string( HSTRING *member, HSTRING *value )
{
    HRESULT hr;

    AcquireSRWLockShared( &values_lock );
    hr = WindowsDuplicateString( *member, value );
    ReleaseSRWLockShared( &values_lock );
    return hr;
}

static HRESULT put_string( HSTRING *member, HSTRING value )
{
    HSTRING copy, old;
    HRESULT hr;

    if (FAILED(hr = WindowsDuplicateString( value, &copy ))) return hr;
    AcquireSRWLockExclusive( &values_lock );
    old = *member;
    *member = copy;
    ReleaseSRWLockExclusive( &values_lock );
    WindowsDeleteString( old );
    return S_OK;
}

#define DEFINE_STRING( pfx, iface_type, name, member )                                      \
    static HRESULT WINAPI pfx##_get_##name( iface_type *iface, HSTRING *value )             \
    {                                                                                       \
        TRACE( "iface %p, value %p.\n", iface, value );                                     \
        return get_string( &impl_from_##iface_type( iface )->member, value );               \
    }                                                                                       \
    static HRESULT WINAPI pfx##_put_##name( iface_type *iface, HSTRING value )              \
    {                                                                                       \
        TRACE( "iface %p, value %s.\n", iface, debugstr_hstring( value ) );                 \
        return put_string( &impl_from_##iface_type( iface )->member, value );               \
    }

#define DEFINE_UINT32( pfx, iface_type, name, member )                                      \
    static HRESULT WINAPI pfx##_get_##name( iface_type *iface, UINT32 *value )              \
    {                                                                                       \
        TRACE( "iface %p, value %p.\n", iface, value );                                     \
        *value = impl_from_##iface_type( iface )->member;                                   \
        return S_OK;                                                                        \
    }                                                                                       \
    static HRESULT WINAPI pfx##_put_##name( iface_type *iface, UINT32 value )               \
    {                                                                                       \
        TRACE( "iface %p, value %u.\n", iface, value );                                     \
        impl_from_##iface_type( iface )->member = value;                                    \
        return S_OK;                                                                        \
    }

struct music_properties
{
    IMusicDisplayProperties IMusicDisplayProperties_iface;
    IMusicDisplayProperties2 IMusicDisplayProperties2_iface;
    IMusicDisplayProperties3 IMusicDisplayProperties3_iface;
    LONG ref;

    HSTRING title, album_artist, artist, album_title;
    UINT32 track_number, album_track_count;
};

static inline struct music_properties *impl_from_IMusicDisplayProperties( IMusicDisplayProperties *iface )
{
    return CONTAINING_RECORD( iface, struct music_properties, IMusicDisplayProperties_iface );
}

static HRESULT WINAPI music_QueryInterface( IMusicDisplayProperties *iface, REFIID iid, void **out )
{
    struct music_properties *impl = impl_from_IMusicDisplayProperties( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IMusicDisplayProperties ))
        *out = &impl->IMusicDisplayProperties_iface;
    else if (IsEqualGUID( iid, &IID_IMusicDisplayProperties2 ))
        *out = &impl->IMusicDisplayProperties2_iface;
    else if (IsEqualGUID( iid, &IID_IMusicDisplayProperties3 ))
        *out = &impl->IMusicDisplayProperties3_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IMusicDisplayProperties_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI music_AddRef( IMusicDisplayProperties *iface )
{
    return InterlockedIncrement( &impl_from_IMusicDisplayProperties( iface )->ref );
}

static void music_clear( struct music_properties *impl )
{
    put_string( &impl->title, NULL );
    put_string( &impl->album_artist, NULL );
    put_string( &impl->artist, NULL );
    put_string( &impl->album_title, NULL );
    impl->track_number = impl->album_track_count = 0;
}

static ULONG WINAPI music_Release( IMusicDisplayProperties *iface )
{
    struct music_properties *impl = impl_from_IMusicDisplayProperties( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        music_clear( impl );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI music_GetIids( IMusicDisplayProperties *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI music_GetRuntimeClassName( IMusicDisplayProperties *iface, HSTRING *class_name )
{
    const WCHAR *name = RuntimeClass_Windows_Media_MusicDisplayProperties;
    return WindowsCreateString( name, wcslen( name ), class_name );
}

static HRESULT WINAPI music_GetTrustLevel( IMusicDisplayProperties *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

DEFINE_STRING( music, IMusicDisplayProperties, Title, title )
DEFINE_STRING( music, IMusicDisplayProperties, AlbumArtist, album_artist )
DEFINE_STRING( music, IMusicDisplayProperties, Artist, artist )

static const struct IMusicDisplayPropertiesVtbl music_vtbl =
{
    music_QueryInterface,
    music_AddRef,
    music_Release,
    /* IInspectable methods */
    music_GetIids,
    music_GetRuntimeClassName,
    music_GetTrustLevel,
    /* IMusicDisplayProperties methods */
    music_get_Title,
    music_put_Title,
    music_get_AlbumArtist,
    music_put_AlbumArtist,
    music_get_Artist,
    music_put_Artist,
};

DEFINE_IINSPECTABLE( music2, IMusicDisplayProperties2, struct music_properties, IMusicDisplayProperties_iface )
DEFINE_STRING( music2, IMusicDisplayProperties2, AlbumTitle, album_title )
DEFINE_UINT32( music2, IMusicDisplayProperties2, TrackNumber, track_number )

static HRESULT WINAPI music2_get_Genres( IMusicDisplayProperties2 *iface, IVector_HSTRING **value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    *value = NULL;
    return E_NOTIMPL;
}

static const struct IMusicDisplayProperties2Vtbl music2_vtbl =
{
    music2_QueryInterface,
    music2_AddRef,
    music2_Release,
    /* IInspectable methods */
    music2_GetIids,
    music2_GetRuntimeClassName,
    music2_GetTrustLevel,
    /* IMusicDisplayProperties2 methods */
    music2_get_AlbumTitle,
    music2_put_AlbumTitle,
    music2_get_TrackNumber,
    music2_put_TrackNumber,
    music2_get_Genres,
};

DEFINE_IINSPECTABLE( music3, IMusicDisplayProperties3, struct music_properties, IMusicDisplayProperties_iface )
DEFINE_UINT32( music3, IMusicDisplayProperties3, AlbumTrackCount, album_track_count )

static const struct IMusicDisplayProperties3Vtbl music3_vtbl =
{
    music3_QueryInterface,
    music3_AddRef,
    music3_Release,
    /* IInspectable methods */
    music3_GetIids,
    music3_GetRuntimeClassName,
    music3_GetTrustLevel,
    /* IMusicDisplayProperties3 methods */
    music3_get_AlbumTrackCount,
    music3_put_AlbumTrackCount,
};

struct video_properties
{
    IVideoDisplayProperties IVideoDisplayProperties_iface;
    LONG ref;

    HSTRING title, subtitle;
};

static inline struct video_properties *impl_from_IVideoDisplayProperties( IVideoDisplayProperties *iface )
{
    return CONTAINING_RECORD( iface, struct video_properties, IVideoDisplayProperties_iface );
}

static HRESULT WINAPI video_QueryInterface( IVideoDisplayProperties *iface, REFIID iid, void **out )
{
    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IVideoDisplayProperties ))
    {
        *out = iface;
        IVideoDisplayProperties_AddRef( *out );
        return S_OK;
    }
    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI video_AddRef( IVideoDisplayProperties *iface )
{
    return InterlockedIncrement( &impl_from_IVideoDisplayProperties( iface )->ref );
}

static void video_clear( struct video_properties *impl )
{
    put_string( &impl->title, NULL );
    put_string( &impl->subtitle, NULL );
}

static ULONG WINAPI video_Release( IVideoDisplayProperties *iface )
{
    struct video_properties *impl = impl_from_IVideoDisplayProperties( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        video_clear( impl );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI video_GetIids( IVideoDisplayProperties *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI video_GetRuntimeClassName( IVideoDisplayProperties *iface, HSTRING *class_name )
{
    const WCHAR *name = RuntimeClass_Windows_Media_VideoDisplayProperties;
    return WindowsCreateString( name, wcslen( name ), class_name );
}

static HRESULT WINAPI video_GetTrustLevel( IVideoDisplayProperties *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

DEFINE_STRING( video, IVideoDisplayProperties, Title, title )
DEFINE_STRING( video, IVideoDisplayProperties, Subtitle, subtitle )

static const struct IVideoDisplayPropertiesVtbl video_vtbl =
{
    video_QueryInterface,
    video_AddRef,
    video_Release,
    /* IInspectable methods */
    video_GetIids,
    video_GetRuntimeClassName,
    video_GetTrustLevel,
    /* IVideoDisplayProperties methods */
    video_get_Title,
    video_put_Title,
    video_get_Subtitle,
    video_put_Subtitle,
};

struct display_properties
{
    IMediaItemDisplayProperties IMediaItemDisplayProperties_iface;
    LONG ref;

    MediaPlaybackType type;
    struct music_properties *music;
    struct video_properties *video;
    IRandomAccessStreamReference *thumbnail;
};

static inline struct display_properties *impl_from_IMediaItemDisplayProperties( IMediaItemDisplayProperties *iface )
{
    return CONTAINING_RECORD( iface, struct display_properties, IMediaItemDisplayProperties_iface );
}

static HRESULT WINAPI display_QueryInterface( IMediaItemDisplayProperties *iface, REFIID iid, void **out )
{
    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IMediaItemDisplayProperties ))
    {
        *out = iface;
        IMediaItemDisplayProperties_AddRef( *out );
        return S_OK;
    }
    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI display_AddRef( IMediaItemDisplayProperties *iface )
{
    struct display_properties *impl = impl_from_IMediaItemDisplayProperties( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI display_Release( IMediaItemDisplayProperties *iface )
{
    struct display_properties *impl = impl_from_IMediaItemDisplayProperties( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        if (impl->music) music_Release( &impl->music->IMusicDisplayProperties_iface );
        if (impl->video) video_Release( &impl->video->IVideoDisplayProperties_iface );
        if (impl->thumbnail) IRandomAccessStreamReference_Release( impl->thumbnail );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI display_GetIids( IMediaItemDisplayProperties *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI display_GetRuntimeClassName( IMediaItemDisplayProperties *iface, HSTRING *class_name )
{
    const WCHAR *name = RuntimeClass_Windows_Media_Playback_MediaItemDisplayProperties;
    return WindowsCreateString( name, wcslen( name ), class_name );
}

static HRESULT WINAPI display_GetTrustLevel( IMediaItemDisplayProperties *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI display_get_Type( IMediaItemDisplayProperties *iface, MediaPlaybackType *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl_from_IMediaItemDisplayProperties( iface )->type;
    return S_OK;
}

static HRESULT WINAPI display_put_Type( IMediaItemDisplayProperties *iface, MediaPlaybackType value )
{
    TRACE( "iface %p, value %d.\n", iface, value );
    impl_from_IMediaItemDisplayProperties( iface )->type = value;
    return S_OK;
}

static HRESULT WINAPI display_get_MusicProperties( IMediaItemDisplayProperties *iface, IMusicDisplayProperties **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = &impl_from_IMediaItemDisplayProperties( iface )->music->IMusicDisplayProperties_iface;
    IMusicDisplayProperties_AddRef( *value );
    return S_OK;
}

static HRESULT WINAPI display_get_VideoProperties( IMediaItemDisplayProperties *iface, IVideoDisplayProperties **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = &impl_from_IMediaItemDisplayProperties( iface )->video->IVideoDisplayProperties_iface;
    IVideoDisplayProperties_AddRef( *value );
    return S_OK;
}

static HRESULT WINAPI display_get_Thumbnail( IMediaItemDisplayProperties *iface, IRandomAccessStreamReference **value )
{
    struct display_properties *impl = impl_from_IMediaItemDisplayProperties( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    AcquireSRWLockShared( &values_lock );
    if ((*value = impl->thumbnail)) IRandomAccessStreamReference_AddRef( *value );
    ReleaseSRWLockShared( &values_lock );
    return S_OK;
}

static HRESULT WINAPI display_put_Thumbnail( IMediaItemDisplayProperties *iface, IRandomAccessStreamReference *value )
{
    struct display_properties *impl = impl_from_IMediaItemDisplayProperties( iface );
    IRandomAccessStreamReference *old;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (value) IRandomAccessStreamReference_AddRef( value );
    AcquireSRWLockExclusive( &values_lock );
    old = impl->thumbnail;
    impl->thumbnail = value;
    ReleaseSRWLockExclusive( &values_lock );
    if (old) IRandomAccessStreamReference_Release( old );
    return S_OK;
}

/* the type stays */
static HRESULT WINAPI display_ClearAll( IMediaItemDisplayProperties *iface )
{
    struct display_properties *impl = impl_from_IMediaItemDisplayProperties( iface );

    TRACE( "iface %p.\n", iface );

    music_clear( impl->music );
    video_clear( impl->video );
    return display_put_Thumbnail( iface, NULL );
}

static const struct IMediaItemDisplayPropertiesVtbl display_vtbl =
{
    display_QueryInterface,
    display_AddRef,
    display_Release,
    /* IInspectable methods */
    display_GetIids,
    display_GetRuntimeClassName,
    display_GetTrustLevel,
    /* IMediaItemDisplayProperties methods */
    display_get_Type,
    display_put_Type,
    display_get_MusicProperties,
    display_get_VideoProperties,
    display_get_Thumbnail,
    display_put_Thumbnail,
    display_ClearAll,
};

static void copy_string( HSTRING *to, HSTRING *from )
{
    HSTRING str;

    if (FAILED(get_string( from, &str ))) return;
    put_string( to, str );
    WindowsDeleteString( str );
}

/* a copy of from, or an empty one */
HRESULT display_properties_create( IMediaItemDisplayProperties *from, IMediaItemDisplayProperties **out )
{
    struct display_properties *impl, *other;

    *out = NULL;
    if (from && from->lpVtbl != &display_vtbl) return E_INVALIDARG;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IMediaItemDisplayProperties_iface.lpVtbl = &display_vtbl;
    impl->ref = 1;
    if ((impl->music = calloc( 1, sizeof(*impl->music) )))
    {
        impl->music->IMusicDisplayProperties_iface.lpVtbl = &music_vtbl;
        impl->music->IMusicDisplayProperties2_iface.lpVtbl = &music2_vtbl;
        impl->music->IMusicDisplayProperties3_iface.lpVtbl = &music3_vtbl;
        impl->music->ref = 1;
    }
    if ((impl->video = calloc( 1, sizeof(*impl->video) )))
    {
        impl->video->IVideoDisplayProperties_iface.lpVtbl = &video_vtbl;
        impl->video->ref = 1;
    }
    if (!impl->music || !impl->video)
    {
        display_Release( &impl->IMediaItemDisplayProperties_iface );
        return E_OUTOFMEMORY;
    }
    if (from)
    {
        other = impl_from_IMediaItemDisplayProperties( from );
        impl->type = other->type;
        copy_string( &impl->music->title, &other->music->title );
        copy_string( &impl->music->album_artist, &other->music->album_artist );
        copy_string( &impl->music->artist, &other->music->artist );
        copy_string( &impl->music->album_title, &other->music->album_title );
        impl->music->track_number = other->music->track_number;
        impl->music->album_track_count = other->music->album_track_count;
        copy_string( &impl->video->title, &other->video->title );
        copy_string( &impl->video->subtitle, &other->video->subtitle );
        display_get_Thumbnail( from, &impl->thumbnail );
    }
    *out = &impl->IMediaItemDisplayProperties_iface;
    return S_OK;
}

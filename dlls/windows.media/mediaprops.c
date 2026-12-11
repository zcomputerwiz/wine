/* WinRT Windows.Media.MediaProperties implementation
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

/* The encoding properties keep their values in a MediaPropertySet keyed by Media Foundation attribute GUIDs, as
 * Windows does: the typed getters and setters read and write that set, and Properties hands out the set itself. */

#include "private.h"
#include "roapi.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(media);

#define MF_GUID( name, l, w1, w2, b1, b2, b3, b4, b5, b6, b7, b8 ) \
    static const GUID name = { l, w1, w2, { b1, b2, b3, b4, b5, b6, b7, b8 } }
#define FOURCC_GUID( name, l ) MF_GUID( name, l, 0x0000, 0x0010, 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 )

MF_GUID( key_major_type, 0x48eba18e, 0xf8c9, 0x4687, 0xbf, 0x11, 0x0a, 0x74, 0xc9, 0xf9, 0x6a, 0x8f );
MF_GUID( key_subtype, 0xf7e34c9a, 0x42e8, 0x4714, 0xb7, 0x4b, 0xcb, 0x29, 0xd7, 0x2c, 0x35, 0xe5 );
MF_GUID( key_interlace_mode, 0xe2724bb8, 0xe676, 0x4806, 0xb4, 0xb2, 0xa8, 0xd6, 0xef, 0xb4, 0x4c, 0xcd );
MF_GUID( key_frame_rate, 0xc459a2e8, 0x3d2c, 0x4e44, 0xb1, 0x32, 0xfe, 0xe5, 0x15, 0x6c, 0x7b, 0xb0 );
MF_GUID( key_frame_size, 0x1652c33d, 0xd6b2, 0x4012, 0xb8, 0x34, 0x72, 0x03, 0x08, 0x49, 0xa3, 0x7d );
MF_GUID( key_pixel_aspect_ratio, 0xc6376a1e, 0x8d0a, 0x4027, 0xbe, 0x45, 0x6d, 0x9a, 0x0a, 0xd3, 0x9b, 0xb6 );
MF_GUID( key_avg_bitrate, 0x20332624, 0xfb0d, 0x4d9e, 0xbd, 0x0d, 0xcb, 0xf6, 0x78, 0x6c, 0x10, 0x2e );
MF_GUID( key_video_profile, 0xad76a80b, 0x2d5c, 0x4e0b, 0xb3, 0x75, 0x64, 0xe5, 0x20, 0x13, 0x70, 0x36 );
MF_GUID( key_user_data, 0xb6bc765f, 0x4c3b, 0x40a4, 0xbd, 0x51, 0x25, 0x35, 0xb6, 0x6f, 0xe0, 0x9d );
MF_GUID( key_compressed, 0x3afd0cee, 0x18f2, 0x4ba5, 0xa1, 0x10, 0x8b, 0xea, 0x50, 0x2e, 0x1f, 0x92 );
MF_GUID( key_all_samples_independent, 0xc9173739, 0x5e56, 0x461c, 0xb7, 0x13, 0x46, 0xfb, 0x99, 0x5c, 0xb9, 0x5f );
MF_GUID( key_audio_channels, 0x37e48bf5, 0x645e, 0x4c5b, 0x89, 0xde, 0xad, 0xa9, 0xe2, 0x9b, 0x69, 0x6a );
MF_GUID( key_audio_rate, 0x5faeeae7, 0x0290, 0x4c31, 0x9e, 0x8a, 0xc5, 0x34, 0xf6, 0x8d, 0x9d, 0xba );
MF_GUID( key_audio_bits, 0xf2deb57f, 0x40fa, 0x4764, 0xaa, 0x33, 0xed, 0x4f, 0x2d, 0x1f, 0xf6, 0x69 );
MF_GUID( key_audio_bytes_per_second, 0x1aab75c8, 0xcfef, 0x451c, 0xab, 0x95, 0xac, 0x03, 0x4b, 0x8e, 0x17, 0x31 );
MF_GUID( key_audio_block_alignment, 0x322de230, 0x9eeb, 0x43bd, 0xab, 0x7a, 0xff, 0x41, 0x22, 0x51, 0x54, 0x1d );
MF_GUID( key_aac_payload_type, 0xbfbabe79, 0x7434, 0x4d1c, 0x94, 0xf0, 0x72, 0xa3, 0xb9, 0xe1, 0x71, 0x88 );
MF_GUID( key_aac_profile_level, 0x7632f0e6, 0x9538, 0x4d61, 0xac, 0xda, 0xea, 0x29, 0xc8, 0xc1, 0x44, 0x56 );
MF_GUID( key_container_type, 0x150ff23f, 0x4abc, 0x478b, 0xac, 0x4f, 0xe1, 0x91, 0x6f, 0xba, 0x1c, 0xca );
MF_GUID( key_topology_mode, 0x3e3df610, 0x394a, 0x40b2, 0x9d, 0xea, 0x3b, 0xab, 0x65, 0x0b, 0xeb, 0xf2 );
/* Windows sets this one to 1 on the streams of a profile made with the Auto quality and on CreateH264's result */
MF_GUID( key_auto_quality, 0x23e5cad8, 0xa3fc, 0x4f0f, 0x97, 0xc3, 0xdf, 0xf5, 0x1d, 0x03, 0xbc, 0x92 );

FOURCC_GUID( major_audio, 0x73647561 );
FOURCC_GUID( major_video, 0x73646976 );

FOURCC_GUID( video_h264, 0x34363248 );
MF_GUID( video_h264_es, 0x3f40f4f0, 0x5622, 0x4ff8, 0xb6, 0xd8, 0xa1, 0x7a, 0x58, 0x4b, 0xee, 0x5e );
FOURCC_GUID( video_hevc, 0x43564548 );
FOURCC_GUID( video_hevc_es, 0x53564548 );
MF_GUID( video_mpeg2, 0xe06d8026, 0xdb46, 0x11cf, 0xb4, 0xd1, 0x00, 0x80, 0x5f, 0x6c, 0xbb, 0xea );
FOURCC_GUID( video_mpeg1, 0x3147504d );
FOURCC_GUID( video_nv12, 0x3231564e );
FOURCC_GUID( video_rgb32, 22 );
FOURCC_GUID( video_argb32, 21 );
FOURCC_GUID( video_rgb24, 20 );
FOURCC_GUID( video_yuy2, 0x32595559 );
FOURCC_GUID( video_yv12, 0x32315659 );
FOURCC_GUID( video_iyuv, 0x56555949 );
FOURCC_GUID( video_mjpg, 0x47504a4d );
FOURCC_GUID( video_wvc1, 0x31435657 );
FOURCC_GUID( video_wmv3, 0x33564d57 );
FOURCC_GUID( video_av1, 0x31305641 );
FOURCC_GUID( video_l8, 0x32 );
FOURCC_GUID( video_l16, 0x51 );
FOURCC_GUID( video_d16, 0x50 );
FOURCC_GUID( video_p010, 0x30313050 );
FOURCC_GUID( video_h263, 0x33363248 );

FOURCC_GUID( audio_aac, 0x1610 );
FOURCC_GUID( audio_aac_adts, 0x1600 );
FOURCC_GUID( audio_mp3, 0x55 );
FOURCC_GUID( audio_pcm, 0x1 );
FOURCC_GUID( audio_float, 0x3 );
FOURCC_GUID( audio_wma9, 0x162 );
FOURCC_GUID( audio_wma8, 0x161 );
FOURCC_GUID( audio_flac, 0xf1ac );
FOURCC_GUID( audio_alac, 0x6c61 );
FOURCC_GUID( audio_opus, 0x704f );
MF_GUID( audio_ac3, 0xe06d802c, 0xdb46, 0x11cf, 0xb4, 0xd1, 0x00, 0x80, 0x5f, 0x6c, 0xbb, 0xea );
MF_GUID( audio_eac3, 0xa7fb87af, 0x2d02, 0x42fb, 0xa4, 0xd4, 0x05, 0xcd, 0x93, 0x84, 0x3b, 0xdd );
FOURCC_GUID( audio_dts, 0x8 );
FOURCC_GUID( audio_amrnb, 0x7361 );
FOURCC_GUID( audio_amrwb, 0x7362 );
FOURCC_GUID( audio_mpeg, 0x50 );
MF_GUID( audio_vorbis, 0x8d2fd10b, 0x5841, 0x4a6b, 0x89, 0x05, 0x58, 0x8f, 0xec, 0x1a, 0xde, 0xd9 );

MF_GUID( container_mpeg4, 0xdc6cd05d, 0xb9d0, 0x40ef, 0xbd, 0x35, 0xfa, 0x62, 0x2c, 0x1a, 0xb2, 0x8a );
MF_GUID( container_asf, 0x430f6f6e, 0xb6bf, 0x4fc1, 0xa0, 0xbd, 0x9e, 0xe4, 0x6e, 0xee, 0x2a, 0xfb );
MF_GUID( container_mp3, 0xe438b912, 0x83f1, 0x4de6, 0x9e, 0x3a, 0x9f, 0xfb, 0xc6, 0xdd, 0x24, 0xd1 );
MF_GUID( container_wave, 0x64c3453c, 0x0f26, 0x4741, 0xbe, 0x63, 0x87, 0xbd, 0xf8, 0xbb, 0x93, 0x5b );
MF_GUID( container_avi, 0x7edfe8af, 0x402f, 0x4d76, 0xa3, 0x3c, 0x61, 0x9f, 0xd1, 0x57, 0xd0, 0xf1 );
MF_GUID( container_adts, 0x132fd27d, 0x0f02, 0x43de, 0xa3, 0x01, 0x38, 0xfb, 0xbb, 0xb3, 0x83, 0x4e );
MF_GUID( container_3gp, 0x34c50167, 0x4472, 0x4f34, 0x9e, 0xa0, 0xc4, 0x9f, 0xba, 0xcf, 0x03, 0x7d );
MF_GUID( container_flac, 0x31344aa3, 0x05a9, 0x42b5, 0x90, 0x1b, 0x8e, 0x9d, 0x42, 0x57, 0xf7, 0x5e );
MF_GUID( container_mpeg2, 0xbfc2dbf9, 0x7bb4, 0x4f8f, 0xaf, 0xde, 0xe1, 0x12, 0xc4, 0x4b, 0xa8, 0x82 );

struct subtype_name
{
    const WCHAR *name;
    const GUID *guid;
};

/* the first entry for a GUID is the name Subtype reads back */
static const struct subtype_name video_subtypes[] =
{
    { L"H264", &video_h264 }, { L"H264ES", &video_h264_es }, { L"HEVC", &video_hevc }, { L"HEVCES", &video_hevc_es },
    { L"MPEG2", &video_mpeg2 }, { L"MPEG1", &video_mpeg1 }, { L"NV12", &video_nv12 }, { L"RGB32", &video_rgb32 },
    { L"ARGB32", &video_argb32 }, { L"RGB24", &video_rgb24 }, { L"YUY2", &video_yuy2 }, { L"YV12", &video_yv12 },
    { L"IYUV", &video_iyuv }, { L"MJPG", &video_mjpg }, { L"WVC1", &video_wvc1 }, { L"WMV3", &video_wmv3 },
    { L"AV1", &video_av1 }, { L"L8", &video_l8 }, { L"L16", &video_l16 }, { L"D16", &video_d16 },
    { L"P010", &video_p010 }, { L"H263", &video_h263 },
};

static const struct subtype_name audio_subtypes[] =
{
    { L"AAC", &audio_aac }, { L"AACADTS", &audio_aac_adts }, { L"ADTS", &audio_aac_adts }, { L"MP3", &audio_mp3 },
    { L"PCM", &audio_pcm }, { L"Float", &audio_float }, { L"WMA9", &audio_wma9 }, { L"WMA8", &audio_wma8 },
    { L"FLAC", &audio_flac }, { L"ALAC", &audio_alac }, { L"OPUS", &audio_opus }, { L"AC3", &audio_ac3 },
    { L"EAC3", &audio_eac3 }, { L"DTS", &audio_dts }, { L"AMRNB", &audio_amrnb }, { L"AMRWB", &audio_amrwb },
    { L"MPEG", &audio_mpeg }, { L"Vorbis", &audio_vorbis },
};

static const struct subtype_name container_subtypes[] =
{
    { L"MPEG4", &container_mpeg4 }, { L"ASF", &container_asf }, { L"MP3", &container_mp3 }, { L"WAVE", &container_wave },
    { L"AVI", &container_avi }, { L"AACADTS", &container_adts }, { L"ADTS", &container_adts }, { L"3GP", &container_3gp },
    { L"FLAC", &container_flac }, { L"MPEG2", &container_mpeg2 },
};

static IPropertyValueStatics *property_value_statics;

static HRESULT get_property_value_statics( IPropertyValueStatics **out )
{
    IPropertyValueStatics *statics;
    HSTRING str;
    HRESULT hr;

    if ((*out = property_value_statics)) return S_OK;
    if (FAILED(hr = WindowsCreateString( RuntimeClass_Windows_Foundation_PropertyValue,
                                         wcslen( RuntimeClass_Windows_Foundation_PropertyValue ), &str )))
        return hr;
    hr = RoGetActivationFactory( str, &IID_IPropertyValueStatics, (void **)&statics );
    WindowsDeleteString( str );
    if (FAILED(hr)) return hr;
    if (InterlockedCompareExchangePointer( (void **)&property_value_statics, statics, NULL ))
        IPropertyValueStatics_Release( statics );
    *out = property_value_statics;
    return S_OK;
}

/* MediaPropertySet */

struct property_entry
{
    GUID key;
    IInspectable *value;
};

struct property_set
{
    IMap_GUID_IInspectable IMap_GUID_IInspectable_iface;
    IIterable_IKeyValuePair_GUID_IInspectable IIterable_IKeyValuePair_GUID_IInspectable_iface;
    LONG ref;

    CRITICAL_SECTION cs;
    struct property_entry *entries;
    UINT32 count;
    UINT32 capacity;
};

static inline struct property_set *impl_from_IMap_GUID_IInspectable( IMap_GUID_IInspectable *iface )
{
    return CONTAINING_RECORD( iface, struct property_set, IMap_GUID_IInspectable_iface );
}

static HRESULT WINAPI property_set_QueryInterface( IMap_GUID_IInspectable *iface, REFIID iid, void **out )
{
    struct property_set *impl = impl_from_IMap_GUID_IInspectable( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IMap_GUID_IInspectable ))
    {
        *out = &impl->IMap_GUID_IInspectable_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }
    if (IsEqualGUID( iid, &IID_IIterable_IKeyValuePair_GUID_IInspectable ))
    {
        *out = &impl->IIterable_IKeyValuePair_GUID_IInspectable_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI property_set_AddRef( IMap_GUID_IInspectable *iface )
{
    struct property_set *impl = impl_from_IMap_GUID_IInspectable( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI property_set_Release( IMap_GUID_IInspectable *iface )
{
    struct property_set *impl = impl_from_IMap_GUID_IInspectable( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    UINT32 i;

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        for (i = 0; i < impl->count; i++) IInspectable_Release( impl->entries[i].value );
        free( impl->entries );
        impl->cs.DebugInfo->Spare[0] = 0;
        DeleteCriticalSection( &impl->cs );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI property_set_GetIids( IMap_GUID_IInspectable *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI property_set_GetRuntimeClassName( IMap_GUID_IInspectable *iface, HSTRING *class_name )
{
    TRACE( "iface %p, class_name %p.\n", iface, class_name );
    return WindowsCreateString( RuntimeClass_Windows_Media_MediaProperties_MediaPropertySet,
                                wcslen( RuntimeClass_Windows_Media_MediaProperties_MediaPropertySet ), class_name );
}

static HRESULT WINAPI property_set_GetTrustLevel( IMap_GUID_IInspectable *iface, TrustLevel *trust_level )
{
    TRACE( "iface %p, trust_level %p.\n", iface, trust_level );
    *trust_level = BaseTrust;
    return S_OK;
}

static struct property_entry *property_set_find( struct property_set *set, const GUID *key )
{
    UINT32 i;
    for (i = 0; i < set->count; i++) if (IsEqualGUID( &set->entries[i].key, key )) return &set->entries[i];
    return NULL;
}

static HRESULT WINAPI property_set_Lookup( IMap_GUID_IInspectable *iface, GUID key, IInspectable **value )
{
    struct property_set *impl = impl_from_IMap_GUID_IInspectable( iface );
    struct property_entry *entry;
    HRESULT hr = S_OK;

    TRACE( "iface %p, key %s, value %p.\n", iface, debugstr_guid( &key ), value );

    if (!value) return E_POINTER;
    EnterCriticalSection( &impl->cs );
    if (!(entry = property_set_find( impl, &key ))) hr = E_BOUNDS;
    else IInspectable_AddRef( (*value = entry->value) );
    LeaveCriticalSection( &impl->cs );
    if (FAILED(hr)) *value = NULL;
    return hr;
}

static HRESULT WINAPI property_set_get_Size( IMap_GUID_IInspectable *iface, UINT32 *size )
{
    struct property_set *impl = impl_from_IMap_GUID_IInspectable( iface );

    TRACE( "iface %p, size %p.\n", iface, size );

    if (!size) return E_POINTER;
    EnterCriticalSection( &impl->cs );
    *size = impl->count;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI property_set_HasKey( IMap_GUID_IInspectable *iface, GUID key, boolean *found )
{
    struct property_set *impl = impl_from_IMap_GUID_IInspectable( iface );

    TRACE( "iface %p, key %s, found %p.\n", iface, debugstr_guid( &key ), found );

    if (!found) return E_POINTER;
    EnterCriticalSection( &impl->cs );
    *found = property_set_find( impl, &key ) != NULL;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI property_set_GetView( IMap_GUID_IInspectable *iface, IMapView_GUID_IInspectable **view )
{
    FIXME( "iface %p, view %p stub!\n", iface, view );
    return E_NOTIMPL;
}

static HRESULT property_set_insert( struct property_set *set, const GUID *key, IInspectable *value, boolean *replaced )
{
    struct property_entry *entry, *entries;
    HRESULT hr = S_OK;

    EnterCriticalSection( &set->cs );
    if ((entry = property_set_find( set, key )))
    {
        IInspectable_Release( entry->value );
        IInspectable_AddRef( (entry->value = value) );
        if (replaced) *replaced = TRUE;
    }
    else if (set->count == set->capacity &&
             !(entries = realloc( set->entries, max( 8, set->capacity * 2 ) * sizeof(*entries) )))
        hr = E_OUTOFMEMORY;
    else
    {
        if (set->count == set->capacity)
        {
            set->entries = entries;
            set->capacity = max( 8, set->capacity * 2 );
        }
        set->entries[set->count].key = *key;
        IInspectable_AddRef( (set->entries[set->count++].value = value) );
        if (replaced) *replaced = FALSE;
    }
    LeaveCriticalSection( &set->cs );
    return hr;
}

static HRESULT WINAPI property_set_Insert( IMap_GUID_IInspectable *iface, GUID key, IInspectable *value, boolean *replaced )
{
    struct property_set *impl = impl_from_IMap_GUID_IInspectable( iface );

    TRACE( "iface %p, key %s, value %p, replaced %p.\n", iface, debugstr_guid( &key ), value, replaced );

    if (!value) return E_INVALIDARG;
    if (!replaced) return E_POINTER;
    return property_set_insert( impl, &key, value, replaced );
}

static BOOL property_set_remove( struct property_set *set, const GUID *key )
{
    struct property_entry *entry;
    BOOL found = FALSE;

    EnterCriticalSection( &set->cs );
    if ((entry = property_set_find( set, key )))
    {
        IInspectable_Release( entry->value );
        *entry = set->entries[--set->count];
        found = TRUE;
    }
    LeaveCriticalSection( &set->cs );
    return found;
}

static HRESULT WINAPI property_set_Remove( IMap_GUID_IInspectable *iface, GUID key )
{
    struct property_set *impl = impl_from_IMap_GUID_IInspectable( iface );

    TRACE( "iface %p, key %s.\n", iface, debugstr_guid( &key ) );

    return property_set_remove( impl, &key ) ? S_OK : E_BOUNDS;
}

static HRESULT WINAPI property_set_Clear( IMap_GUID_IInspectable *iface )
{
    struct property_set *impl = impl_from_IMap_GUID_IInspectable( iface );
    UINT32 i;

    TRACE( "iface %p.\n", iface );

    EnterCriticalSection( &impl->cs );
    for (i = 0; i < impl->count; i++) IInspectable_Release( impl->entries[i].value );
    impl->count = 0;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static const struct IMap_GUID_IInspectableVtbl property_set_vtbl =
{
    property_set_QueryInterface,
    property_set_AddRef,
    property_set_Release,
    /* IInspectable methods */
    property_set_GetIids,
    property_set_GetRuntimeClassName,
    property_set_GetTrustLevel,
    /* IMap<GUID, IInspectable *> methods */
    property_set_Lookup,
    property_set_get_Size,
    property_set_HasKey,
    property_set_GetView,
    property_set_Insert,
    property_set_Remove,
    property_set_Clear,
};

/* IKeyValuePair<GUID, IInspectable *> */

struct key_value_pair
{
    IKeyValuePair_GUID_IInspectable IKeyValuePair_GUID_IInspectable_iface;
    LONG ref;
    GUID key;
    IInspectable *value;
};

static inline struct key_value_pair *impl_from_IKeyValuePair_GUID_IInspectable( IKeyValuePair_GUID_IInspectable *iface )
{
    return CONTAINING_RECORD( iface, struct key_value_pair, IKeyValuePair_GUID_IInspectable_iface );
}

static HRESULT WINAPI key_value_pair_QueryInterface( IKeyValuePair_GUID_IInspectable *iface, REFIID iid, void **out )
{
    struct key_value_pair *impl = impl_from_IKeyValuePair_GUID_IInspectable( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IKeyValuePair_GUID_IInspectable ))
    {
        *out = &impl->IKeyValuePair_GUID_IInspectable_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI key_value_pair_AddRef( IKeyValuePair_GUID_IInspectable *iface )
{
    struct key_value_pair *impl = impl_from_IKeyValuePair_GUID_IInspectable( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI key_value_pair_Release( IKeyValuePair_GUID_IInspectable *iface )
{
    struct key_value_pair *impl = impl_from_IKeyValuePair_GUID_IInspectable( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        IInspectable_Release( impl->value );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI key_value_pair_GetIids( IKeyValuePair_GUID_IInspectable *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI key_value_pair_GetRuntimeClassName( IKeyValuePair_GUID_IInspectable *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI key_value_pair_GetTrustLevel( IKeyValuePair_GUID_IInspectable *iface, TrustLevel *trust_level )
{
    TRACE( "iface %p, trust_level %p.\n", iface, trust_level );
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI key_value_pair_get_Key( IKeyValuePair_GUID_IInspectable *iface, GUID *key )
{
    struct key_value_pair *impl = impl_from_IKeyValuePair_GUID_IInspectable( iface );

    TRACE( "iface %p, key %p.\n", iface, key );

    if (!key) return E_POINTER;
    *key = impl->key;
    return S_OK;
}

static HRESULT WINAPI key_value_pair_get_Value( IKeyValuePair_GUID_IInspectable *iface, IInspectable **value )
{
    struct key_value_pair *impl = impl_from_IKeyValuePair_GUID_IInspectable( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    IInspectable_AddRef( (*value = impl->value) );
    return S_OK;
}

static const struct IKeyValuePair_GUID_IInspectableVtbl key_value_pair_vtbl =
{
    key_value_pair_QueryInterface,
    key_value_pair_AddRef,
    key_value_pair_Release,
    /* IInspectable methods */
    key_value_pair_GetIids,
    key_value_pair_GetRuntimeClassName,
    key_value_pair_GetTrustLevel,
    /* IKeyValuePair<GUID, IInspectable *> methods */
    key_value_pair_get_Key,
    key_value_pair_get_Value,
};

/* IIterator<IKeyValuePair<GUID, IInspectable *>>: walks a copy of the set taken by First */

struct property_iterator
{
    IIterator_IKeyValuePair_GUID_IInspectable IIterator_IKeyValuePair_GUID_IInspectable_iface;
    LONG ref;
    struct property_entry *entries;
    UINT32 count;
    UINT32 index;
};

static inline struct property_iterator *impl_from_IIterator_IKeyValuePair_GUID_IInspectable( IIterator_IKeyValuePair_GUID_IInspectable *iface )
{
    return CONTAINING_RECORD( iface, struct property_iterator, IIterator_IKeyValuePair_GUID_IInspectable_iface );
}

static HRESULT WINAPI property_iterator_QueryInterface( IIterator_IKeyValuePair_GUID_IInspectable *iface, REFIID iid, void **out )
{
    struct property_iterator *impl = impl_from_IIterator_IKeyValuePair_GUID_IInspectable( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IIterator_IKeyValuePair_GUID_IInspectable ))
    {
        *out = &impl->IIterator_IKeyValuePair_GUID_IInspectable_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI property_iterator_AddRef( IIterator_IKeyValuePair_GUID_IInspectable *iface )
{
    struct property_iterator *impl = impl_from_IIterator_IKeyValuePair_GUID_IInspectable( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI property_iterator_Release( IIterator_IKeyValuePair_GUID_IInspectable *iface )
{
    struct property_iterator *impl = impl_from_IIterator_IKeyValuePair_GUID_IInspectable( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    UINT32 i;

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        for (i = 0; i < impl->count; i++) IInspectable_Release( impl->entries[i].value );
        free( impl->entries );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI property_iterator_GetIids( IIterator_IKeyValuePair_GUID_IInspectable *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI property_iterator_GetRuntimeClassName( IIterator_IKeyValuePair_GUID_IInspectable *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI property_iterator_GetTrustLevel( IIterator_IKeyValuePair_GUID_IInspectable *iface, TrustLevel *trust_level )
{
    TRACE( "iface %p, trust_level %p.\n", iface, trust_level );
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI property_iterator_get_Current( IIterator_IKeyValuePair_GUID_IInspectable *iface,
                                                     IKeyValuePair_GUID_IInspectable **value )
{
    struct property_iterator *impl = impl_from_IIterator_IKeyValuePair_GUID_IInspectable( iface );
    struct key_value_pair *pair;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    *value = NULL;
    if (impl->index >= impl->count) return E_BOUNDS;
    if (!(pair = calloc( 1, sizeof(*pair) ))) return E_OUTOFMEMORY;
    pair->IKeyValuePair_GUID_IInspectable_iface.lpVtbl = &key_value_pair_vtbl;
    pair->ref = 1;
    pair->key = impl->entries[impl->index].key;
    IInspectable_AddRef( (pair->value = impl->entries[impl->index].value) );
    *value = &pair->IKeyValuePair_GUID_IInspectable_iface;
    return S_OK;
}

static HRESULT WINAPI property_iterator_get_HasCurrent( IIterator_IKeyValuePair_GUID_IInspectable *iface, boolean *value )
{
    struct property_iterator *impl = impl_from_IIterator_IKeyValuePair_GUID_IInspectable( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    *value = impl->index < impl->count;
    return S_OK;
}

static HRESULT WINAPI property_iterator_MoveNext( IIterator_IKeyValuePair_GUID_IInspectable *iface, boolean *value )
{
    struct property_iterator *impl = impl_from_IIterator_IKeyValuePair_GUID_IInspectable( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    if (impl->index < impl->count) impl->index++;
    *value = impl->index < impl->count;
    return S_OK;
}

static HRESULT WINAPI property_iterator_GetMany( IIterator_IKeyValuePair_GUID_IInspectable *iface, UINT32 items_size,
                                                 IKeyValuePair_GUID_IInspectable **items, UINT32 *count )
{
    struct property_iterator *impl = impl_from_IIterator_IKeyValuePair_GUID_IInspectable( iface );
    HRESULT hr = S_OK;
    UINT32 i;

    TRACE( "iface %p, items_size %u, items %p, count %p.\n", iface, items_size, items, count );

    if (!count || (items_size && !items)) return E_POINTER;
    for (i = 0; i < items_size && impl->index < impl->count; i++)
    {
        if (FAILED(hr = property_iterator_get_Current( iface, &items[i] ))) break;
        impl->index++;
    }
    if (FAILED(hr))
    {
        while (i--) IKeyValuePair_GUID_IInspectable_Release( items[i] );
        *count = 0;
        return hr;
    }
    *count = i;
    return S_OK;
}

static const struct IIterator_IKeyValuePair_GUID_IInspectableVtbl property_iterator_vtbl =
{
    property_iterator_QueryInterface,
    property_iterator_AddRef,
    property_iterator_Release,
    /* IInspectable methods */
    property_iterator_GetIids,
    property_iterator_GetRuntimeClassName,
    property_iterator_GetTrustLevel,
    /* IIterator<IKeyValuePair<GUID, IInspectable *>> methods */
    property_iterator_get_Current,
    property_iterator_get_HasCurrent,
    property_iterator_MoveNext,
    property_iterator_GetMany,
};

DEFINE_IINSPECTABLE( property_set_iterable, IIterable_IKeyValuePair_GUID_IInspectable, struct property_set, IMap_GUID_IInspectable_iface )

static HRESULT WINAPI property_set_iterable_First( IIterable_IKeyValuePair_GUID_IInspectable *iface,
                                                   IIterator_IKeyValuePair_GUID_IInspectable **value )
{
    struct property_set *impl = impl_from_IIterable_IKeyValuePair_GUID_IInspectable( iface );
    struct property_iterator *iter;
    UINT32 i;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    if (!(iter = calloc( 1, sizeof(*iter) ))) return E_OUTOFMEMORY;
    iter->IIterator_IKeyValuePair_GUID_IInspectable_iface.lpVtbl = &property_iterator_vtbl;
    iter->ref = 1;

    EnterCriticalSection( &impl->cs );
    if (impl->count && !(iter->entries = malloc( impl->count * sizeof(*iter->entries) )))
    {
        LeaveCriticalSection( &impl->cs );
        free( iter );
        return E_OUTOFMEMORY;
    }
    for (i = 0; i < impl->count; i++)
    {
        iter->entries[i] = impl->entries[i];
        IInspectable_AddRef( iter->entries[i].value );
    }
    iter->count = impl->count;
    LeaveCriticalSection( &impl->cs );

    *value = &iter->IIterator_IKeyValuePair_GUID_IInspectable_iface;
    return S_OK;
}

static const struct IIterable_IKeyValuePair_GUID_IInspectableVtbl property_set_iterable_vtbl =
{
    property_set_iterable_QueryInterface,
    property_set_iterable_AddRef,
    property_set_iterable_Release,
    /* IInspectable methods */
    property_set_iterable_GetIids,
    property_set_iterable_GetRuntimeClassName,
    property_set_iterable_GetTrustLevel,
    /* IIterable<IKeyValuePair<GUID, IInspectable *>> methods */
    property_set_iterable_First,
};

static HRESULT property_set_create( struct property_set **out )
{
    struct property_set *impl;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IMap_GUID_IInspectable_iface.lpVtbl = &property_set_vtbl;
    impl->IIterable_IKeyValuePair_GUID_IInspectable_iface.lpVtbl = &property_set_iterable_vtbl;
    impl->ref = 1;
    InitializeCriticalSectionEx( &impl->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    impl->cs.DebugInfo->Spare[0] = (DWORD_PTR)(__FILE__ ": property_set.cs");
    *out = impl;
    return S_OK;
}

static HRESULT property_set_clone( struct property_set *set, struct property_set **out )
{
    struct property_set *copy;
    HRESULT hr = S_OK;
    UINT32 i;

    if (FAILED(hr = property_set_create( &copy ))) return hr;
    EnterCriticalSection( &set->cs );
    for (i = 0; SUCCEEDED(hr) && i < set->count; i++)
        hr = property_set_insert( copy, &set->entries[i].key, set->entries[i].value, NULL );
    LeaveCriticalSection( &set->cs );
    if (FAILED(hr)) IMap_GUID_IInspectable_Release( &copy->IMap_GUID_IInspectable_iface );
    else *out = copy;
    return hr;
}

static IPropertyValue *property_set_get_value( struct property_set *set, const GUID *key )
{
    struct property_entry *entry;
    IPropertyValue *value = NULL;

    EnterCriticalSection( &set->cs );
    if ((entry = property_set_find( set, key )))
        IInspectable_QueryInterface( entry->value, &IID_IPropertyValue, (void **)&value );
    LeaveCriticalSection( &set->cs );
    return value;
}

static UINT32 property_set_get_uint32( struct property_set *set, const GUID *key )
{
    IPropertyValue *value;
    UINT32 ret = 0;

    if (!(value = property_set_get_value( set, key ))) return 0;
    if (FAILED(IPropertyValue_GetUInt32( value, &ret ))) ret = 0;
    IPropertyValue_Release( value );
    return ret;
}

static UINT64 property_set_get_uint64( struct property_set *set, const GUID *key )
{
    IPropertyValue *value;
    UINT64 ret = 0;

    if (!(value = property_set_get_value( set, key ))) return 0;
    if (FAILED(IPropertyValue_GetUInt64( value, &ret ))) ret = 0;
    IPropertyValue_Release( value );
    return ret;
}

static BOOL property_set_get_guid( struct property_set *set, const GUID *key, GUID *ret )
{
    IPropertyValue *value;
    HRESULT hr;

    if (!(value = property_set_get_value( set, key ))) return FALSE;
    hr = IPropertyValue_GetGuid( value, ret );
    IPropertyValue_Release( value );
    return SUCCEEDED(hr);
}

static HRESULT property_set_put( struct property_set *set, const GUID *key, IInspectable *value, HRESULT hr )
{
    if (FAILED(hr)) return hr;
    hr = property_set_insert( set, key, value, NULL );
    IInspectable_Release( value );
    return hr;
}

static HRESULT property_set_set_uint32( struct property_set *set, const GUID *key, UINT32 data )
{
    IPropertyValueStatics *statics;
    IInspectable *value = NULL;
    HRESULT hr;

    if (FAILED(hr = get_property_value_statics( &statics ))) return hr;
    hr = IPropertyValueStatics_CreateUInt32( statics, data, &value );
    return property_set_put( set, key, value, hr );
}

static HRESULT property_set_set_uint64( struct property_set *set, const GUID *key, UINT64 data )
{
    IPropertyValueStatics *statics;
    IInspectable *value = NULL;
    HRESULT hr;

    if (FAILED(hr = get_property_value_statics( &statics ))) return hr;
    hr = IPropertyValueStatics_CreateUInt64( statics, data, &value );
    return property_set_put( set, key, value, hr );
}

static HRESULT property_set_set_guid( struct property_set *set, const GUID *key, const GUID *data )
{
    IPropertyValueStatics *statics;
    IInspectable *value = NULL;
    HRESULT hr;

    if (FAILED(hr = get_property_value_statics( &statics ))) return hr;
    hr = IPropertyValueStatics_CreateGuid( statics, *data, &value );
    return property_set_put( set, key, value, hr );
}

static HRESULT property_set_set_bytes( struct property_set *set, const GUID *key, UINT32 size, BYTE *data )
{
    IPropertyValueStatics *statics;
    IInspectable *value = NULL;
    HRESULT hr;

    if (FAILED(hr = get_property_value_statics( &statics ))) return hr;
    hr = IPropertyValueStatics_CreateUInt8Array( statics, size, data, &value );
    return property_set_put( set, key, value, hr );
}

static HRESULT property_set_get_bytes( struct property_set *set, const GUID *key, UINT32 *size, BYTE **data )
{
    IPropertyValue *value;
    HRESULT hr;

    *size = 0;
    *data = NULL;
    if (!(value = property_set_get_value( set, key ))) return S_OK;
    hr = IPropertyValue_GetUInt8Array( value, size, data );
    IPropertyValue_Release( value );
    return hr;
}

/* MediaRatio: a view of one UINT64 (numerator << 32 | denominator) entry of a property set */

struct media_ratio
{
    IMediaRatio IMediaRatio_iface;
    LONG ref;
    struct property_set *set;
    GUID key;
};

static inline struct media_ratio *impl_from_IMediaRatio( IMediaRatio *iface )
{
    return CONTAINING_RECORD( iface, struct media_ratio, IMediaRatio_iface );
}

static HRESULT WINAPI media_ratio_QueryInterface( IMediaRatio *iface, REFIID iid, void **out )
{
    struct media_ratio *impl = impl_from_IMediaRatio( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IMediaRatio ))
    {
        *out = &impl->IMediaRatio_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI media_ratio_AddRef( IMediaRatio *iface )
{
    struct media_ratio *impl = impl_from_IMediaRatio( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI media_ratio_Release( IMediaRatio *iface )
{
    struct media_ratio *impl = impl_from_IMediaRatio( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        IMap_GUID_IInspectable_Release( &impl->set->IMap_GUID_IInspectable_iface );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI media_ratio_GetIids( IMediaRatio *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI media_ratio_GetRuntimeClassName( IMediaRatio *iface, HSTRING *class_name )
{
    TRACE( "iface %p, class_name %p.\n", iface, class_name );
    return WindowsCreateString( RuntimeClass_Windows_Media_MediaProperties_MediaRatio,
                                wcslen( RuntimeClass_Windows_Media_MediaProperties_MediaRatio ), class_name );
}

static HRESULT WINAPI media_ratio_GetTrustLevel( IMediaRatio *iface, TrustLevel *trust_level )
{
    TRACE( "iface %p, trust_level %p.\n", iface, trust_level );
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT media_ratio_update( struct media_ratio *impl, UINT64 mask, UINT64 bits )
{
    HRESULT hr;

    EnterCriticalSection( &impl->set->cs );
    hr = property_set_set_uint64( impl->set, &impl->key, (property_set_get_uint64( impl->set, &impl->key ) & ~mask) | bits );
    LeaveCriticalSection( &impl->set->cs );
    return hr;
}

static HRESULT WINAPI media_ratio_put_Numerator( IMediaRatio *iface, UINT32 value )
{
    struct media_ratio *impl = impl_from_IMediaRatio( iface );
    TRACE( "iface %p, value %u.\n", iface, value );
    return media_ratio_update( impl, (UINT64)0xffffffff << 32, (UINT64)value << 32 );
}

static HRESULT WINAPI media_ratio_get_Numerator( IMediaRatio *iface, UINT32 *value )
{
    struct media_ratio *impl = impl_from_IMediaRatio( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    *value = property_set_get_uint64( impl->set, &impl->key ) >> 32;
    return S_OK;
}

static HRESULT WINAPI media_ratio_put_Denominator( IMediaRatio *iface, UINT32 value )
{
    struct media_ratio *impl = impl_from_IMediaRatio( iface );
    TRACE( "iface %p, value %u.\n", iface, value );
    return media_ratio_update( impl, 0xffffffff, value );
}

static HRESULT WINAPI media_ratio_get_Denominator( IMediaRatio *iface, UINT32 *value )
{
    struct media_ratio *impl = impl_from_IMediaRatio( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    *value = (UINT32)property_set_get_uint64( impl->set, &impl->key );
    return S_OK;
}

static const struct IMediaRatioVtbl media_ratio_vtbl =
{
    media_ratio_QueryInterface,
    media_ratio_AddRef,
    media_ratio_Release,
    /* IInspectable methods */
    media_ratio_GetIids,
    media_ratio_GetRuntimeClassName,
    media_ratio_GetTrustLevel,
    /* IMediaRatio methods */
    media_ratio_put_Numerator,
    media_ratio_get_Numerator,
    media_ratio_put_Denominator,
    media_ratio_get_Denominator,
};

static HRESULT media_ratio_create( struct property_set *set, const GUID *key, IMediaRatio **out )
{
    struct media_ratio *impl;

    if (!out) return E_POINTER;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IMediaRatio_iface.lpVtbl = &media_ratio_vtbl;
    impl->ref = 1;
    IMap_GUID_IInspectable_AddRef( &set->IMap_GUID_IInspectable_iface );
    impl->set = set;
    impl->key = *key;
    *out = &impl->IMediaRatio_iface;
    return S_OK;
}

/* AudioEncodingProperties, VideoEncodingProperties, ContainerEncodingProperties */

enum encoding_kind
{
    ENCODING_AUDIO,
    ENCODING_VIDEO,
    ENCODING_CONTAINER,
};

struct encoding_properties
{
    IMediaEncodingProperties IMediaEncodingProperties_iface;
    IAudioEncodingProperties IAudioEncodingProperties_iface;
    IAudioEncodingPropertiesWithFormatUserData IAudioEncodingPropertiesWithFormatUserData_iface;
    IVideoEncodingProperties IVideoEncodingProperties_iface;
    IVideoEncodingProperties2 IVideoEncodingProperties2_iface;
    IContainerEncodingProperties IContainerEncodingProperties_iface;
    LONG ref;

    enum encoding_kind kind;
    struct property_set *props;
};

static inline struct encoding_properties *impl_from_IMediaEncodingProperties( IMediaEncodingProperties *iface )
{
    return CONTAINING_RECORD( iface, struct encoding_properties, IMediaEncodingProperties_iface );
}

static HRESULT WINAPI encoding_properties_QueryInterface( IMediaEncodingProperties *iface, REFIID iid, void **out )
{
    struct encoding_properties *impl = impl_from_IMediaEncodingProperties( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IMediaEncodingProperties ))
        *out = &impl->IMediaEncodingProperties_iface;
    else if (impl->kind == ENCODING_AUDIO && IsEqualGUID( iid, &IID_IAudioEncodingProperties ))
        *out = &impl->IAudioEncodingProperties_iface;
    else if (impl->kind == ENCODING_AUDIO && IsEqualGUID( iid, &IID_IAudioEncodingPropertiesWithFormatUserData ))
        *out = &impl->IAudioEncodingPropertiesWithFormatUserData_iface;
    else if (impl->kind == ENCODING_VIDEO && IsEqualGUID( iid, &IID_IVideoEncodingProperties ))
        *out = &impl->IVideoEncodingProperties_iface;
    else if (impl->kind == ENCODING_VIDEO && IsEqualGUID( iid, &IID_IVideoEncodingProperties2 ))
        *out = &impl->IVideoEncodingProperties2_iface;
    else if (impl->kind == ENCODING_CONTAINER && IsEqualGUID( iid, &IID_IContainerEncodingProperties ))
        *out = &impl->IContainerEncodingProperties_iface;

    if (*out)
    {
        IInspectable_AddRef( *out );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    return E_NOINTERFACE;
}

static ULONG WINAPI encoding_properties_AddRef( IMediaEncodingProperties *iface )
{
    struct encoding_properties *impl = impl_from_IMediaEncodingProperties( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI encoding_properties_Release( IMediaEncodingProperties *iface )
{
    struct encoding_properties *impl = impl_from_IMediaEncodingProperties( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        IMap_GUID_IInspectable_Release( &impl->props->IMap_GUID_IInspectable_iface );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI encoding_properties_GetIids( IMediaEncodingProperties *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI encoding_properties_GetRuntimeClassName( IMediaEncodingProperties *iface, HSTRING *class_name )
{
    struct encoding_properties *impl = impl_from_IMediaEncodingProperties( iface );
    const WCHAR *name;

    TRACE( "iface %p, class_name %p.\n", iface, class_name );

    switch (impl->kind)
    {
    case ENCODING_AUDIO: name = RuntimeClass_Windows_Media_MediaProperties_AudioEncodingProperties; break;
    case ENCODING_VIDEO: name = RuntimeClass_Windows_Media_MediaProperties_VideoEncodingProperties; break;
    default: name = RuntimeClass_Windows_Media_MediaProperties_ContainerEncodingProperties; break;
    }
    return WindowsCreateString( name, wcslen( name ), class_name );
}

static HRESULT WINAPI encoding_properties_GetTrustLevel( IMediaEncodingProperties *iface, TrustLevel *trust_level )
{
    TRACE( "iface %p, trust_level %p.\n", iface, trust_level );
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI encoding_properties_get_Properties( IMediaEncodingProperties *iface, IMap_GUID_IInspectable **value )
{
    struct encoding_properties *impl = impl_from_IMediaEncodingProperties( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    IMap_GUID_IInspectable_AddRef( (*value = &impl->props->IMap_GUID_IInspectable_iface) );
    return S_OK;
}

static HRESULT WINAPI encoding_properties_get_Type( IMediaEncodingProperties *iface, HSTRING *value )
{
    struct encoding_properties *impl = impl_from_IMediaEncodingProperties( iface );
    const WCHAR *type;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    switch (impl->kind)
    {
    case ENCODING_AUDIO: type = L"Audio"; break;
    case ENCODING_VIDEO: type = L"Video"; break;
    default: type = L"Container"; break;
    }
    return WindowsCreateString( type, wcslen( type ), value );
}

static void encoding_subtype_table( enum encoding_kind kind, const struct subtype_name **table, UINT32 *count, const GUID **key )
{
    switch (kind)
    {
    case ENCODING_AUDIO:
        *table = audio_subtypes;
        *count = ARRAY_SIZE(audio_subtypes);
        *key = &key_subtype;
        break;
    case ENCODING_VIDEO:
        *table = video_subtypes;
        *count = ARRAY_SIZE(video_subtypes);
        *key = &key_subtype;
        break;
    default:
        *table = container_subtypes;
        *count = ARRAY_SIZE(container_subtypes);
        *key = &key_container_type;
        break;
    }
}

static HRESULT subtype_from_name( enum encoding_kind kind, const WCHAR *name, GUID *guid )
{
    const struct subtype_name *table;
    const GUID *key;
    UINT32 i, count;

    encoding_subtype_table( kind, &table, &count, &key );
    for (i = 0; i < count; i++)
    {
        if (_wcsicmp( table[i].name, name )) continue;
        *guid = *table[i].guid;
        return S_OK;
    }
    if (name[0] == '{' && SUCCEEDED(IIDFromString( name, guid ))) return S_OK;
    return E_INVALIDARG;
}

static HRESULT WINAPI encoding_properties_put_Subtype( IMediaEncodingProperties *iface, HSTRING value )
{
    struct encoding_properties *impl = impl_from_IMediaEncodingProperties( iface );
    const struct subtype_name *table;
    const WCHAR *name;
    const GUID *key;
    UINT32 count;
    HRESULT hr;
    GUID guid;

    TRACE( "iface %p, value %s.\n", iface, debugstr_hstring( value ) );

    encoding_subtype_table( impl->kind, &table, &count, &key );
    name = WindowsGetStringRawBuffer( value, NULL );
    if (!name[0])
    {
        property_set_remove( impl->props, key );
        return S_OK;
    }
    if (FAILED(hr = subtype_from_name( impl->kind, name, &guid ))) return hr;
    return property_set_set_guid( impl->props, key, &guid );
}

static HRESULT WINAPI encoding_properties_get_Subtype( IMediaEncodingProperties *iface, HSTRING *value )
{
    struct encoding_properties *impl = impl_from_IMediaEncodingProperties( iface );
    const struct subtype_name *table;
    const GUID *key;
    WCHAR buffer[39];
    UINT32 i, count;
    GUID guid;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    encoding_subtype_table( impl->kind, &table, &count, &key );
    if (!property_set_get_guid( impl->props, key, &guid )) return WindowsCreateString( NULL, 0, value );
    for (i = 0; i < count; i++)
        if (IsEqualGUID( table[i].guid, &guid )) return WindowsCreateString( table[i].name, wcslen( table[i].name ), value );
    if (impl->kind == ENCODING_CONTAINER) return WindowsCreateString( L"Unknown", 7, value );
    swprintf( buffer, ARRAY_SIZE(buffer), L"{%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}", guid.Data1, guid.Data2,
              guid.Data3, guid.Data4[0], guid.Data4[1], guid.Data4[2], guid.Data4[3], guid.Data4[4], guid.Data4[5],
              guid.Data4[6], guid.Data4[7] );
    return WindowsCreateString( buffer, wcslen( buffer ), value );
}

static const struct IMediaEncodingPropertiesVtbl encoding_properties_vtbl =
{
    encoding_properties_QueryInterface,
    encoding_properties_AddRef,
    encoding_properties_Release,
    /* IInspectable methods */
    encoding_properties_GetIids,
    encoding_properties_GetRuntimeClassName,
    encoding_properties_GetTrustLevel,
    /* IMediaEncodingProperties methods */
    encoding_properties_get_Properties,
    encoding_properties_get_Type,
    encoding_properties_put_Subtype,
    encoding_properties_get_Subtype,
};

DEFINE_IINSPECTABLE( audio_properties, IAudioEncodingProperties, struct encoding_properties, IMediaEncodingProperties_iface )

static HRESULT WINAPI audio_properties_put_Bitrate( IAudioEncodingProperties *iface, UINT32 value )
{
    struct encoding_properties *impl = impl_from_IAudioEncodingProperties( iface );
    TRACE( "iface %p, value %u.\n", iface, value );
    return property_set_set_uint32( impl->props, &key_audio_bytes_per_second, value / 8 );
}

static HRESULT WINAPI audio_properties_get_Bitrate( IAudioEncodingProperties *iface, UINT32 *value )
{
    struct encoding_properties *impl = impl_from_IAudioEncodingProperties( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    *value = property_set_get_uint32( impl->props, &key_audio_bytes_per_second ) * 8;
    return S_OK;
}

static HRESULT WINAPI audio_properties_put_ChannelCount( IAudioEncodingProperties *iface, UINT32 value )
{
    struct encoding_properties *impl = impl_from_IAudioEncodingProperties( iface );
    TRACE( "iface %p, value %u.\n", iface, value );
    return property_set_set_uint32( impl->props, &key_audio_channels, value );
}

static HRESULT WINAPI audio_properties_get_ChannelCount( IAudioEncodingProperties *iface, UINT32 *value )
{
    struct encoding_properties *impl = impl_from_IAudioEncodingProperties( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    *value = property_set_get_uint32( impl->props, &key_audio_channels );
    return S_OK;
}

static HRESULT WINAPI audio_properties_put_SampleRate( IAudioEncodingProperties *iface, UINT32 value )
{
    struct encoding_properties *impl = impl_from_IAudioEncodingProperties( iface );
    TRACE( "iface %p, value %u.\n", iface, value );
    return property_set_set_uint32( impl->props, &key_audio_rate, value );
}

static HRESULT WINAPI audio_properties_get_SampleRate( IAudioEncodingProperties *iface, UINT32 *value )
{
    struct encoding_properties *impl = impl_from_IAudioEncodingProperties( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    *value = property_set_get_uint32( impl->props, &key_audio_rate );
    return S_OK;
}

static HRESULT WINAPI audio_properties_put_BitsPerSample( IAudioEncodingProperties *iface, UINT32 value )
{
    struct encoding_properties *impl = impl_from_IAudioEncodingProperties( iface );
    TRACE( "iface %p, value %u.\n", iface, value );
    return property_set_set_uint32( impl->props, &key_audio_bits, value );
}

static HRESULT WINAPI audio_properties_get_BitsPerSample( IAudioEncodingProperties *iface, UINT32 *value )
{
    struct encoding_properties *impl = impl_from_IAudioEncodingProperties( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    *value = property_set_get_uint32( impl->props, &key_audio_bits );
    return S_OK;
}

static const struct IAudioEncodingPropertiesVtbl audio_properties_vtbl =
{
    audio_properties_QueryInterface,
    audio_properties_AddRef,
    audio_properties_Release,
    /* IInspectable methods */
    audio_properties_GetIids,
    audio_properties_GetRuntimeClassName,
    audio_properties_GetTrustLevel,
    /* IAudioEncodingProperties methods */
    audio_properties_put_Bitrate,
    audio_properties_get_Bitrate,
    audio_properties_put_ChannelCount,
    audio_properties_get_ChannelCount,
    audio_properties_put_SampleRate,
    audio_properties_get_SampleRate,
    audio_properties_put_BitsPerSample,
    audio_properties_get_BitsPerSample,
};

DEFINE_IINSPECTABLE( audio_user_data, IAudioEncodingPropertiesWithFormatUserData, struct encoding_properties, IMediaEncodingProperties_iface )

static HRESULT WINAPI audio_user_data_SetFormatUserData( IAudioEncodingPropertiesWithFormatUserData *iface, UINT32 size, BYTE *data )
{
    struct encoding_properties *impl = impl_from_IAudioEncodingPropertiesWithFormatUserData( iface );
    TRACE( "iface %p, size %u, data %p.\n", iface, size, data );
    if (size && !data) return E_POINTER;
    return property_set_set_bytes( impl->props, &key_user_data, size, data );
}

static HRESULT WINAPI audio_user_data_GetFormatUserData( IAudioEncodingPropertiesWithFormatUserData *iface, UINT32 *size, BYTE **data )
{
    struct encoding_properties *impl = impl_from_IAudioEncodingPropertiesWithFormatUserData( iface );
    TRACE( "iface %p, size %p, data %p.\n", iface, size, data );
    if (!size || !data) return E_POINTER;
    return property_set_get_bytes( impl->props, &key_user_data, size, data );
}

static const struct IAudioEncodingPropertiesWithFormatUserDataVtbl audio_user_data_vtbl =
{
    audio_user_data_QueryInterface,
    audio_user_data_AddRef,
    audio_user_data_Release,
    /* IInspectable methods */
    audio_user_data_GetIids,
    audio_user_data_GetRuntimeClassName,
    audio_user_data_GetTrustLevel,
    /* IAudioEncodingPropertiesWithFormatUserData methods */
    audio_user_data_SetFormatUserData,
    audio_user_data_GetFormatUserData,
};

DEFINE_IINSPECTABLE( video_properties, IVideoEncodingProperties, struct encoding_properties, IMediaEncodingProperties_iface )

static HRESULT WINAPI video_properties_put_Bitrate( IVideoEncodingProperties *iface, UINT32 value )
{
    struct encoding_properties *impl = impl_from_IVideoEncodingProperties( iface );
    TRACE( "iface %p, value %u.\n", iface, value );
    return property_set_set_uint32( impl->props, &key_avg_bitrate, value );
}

static HRESULT WINAPI video_properties_get_Bitrate( IVideoEncodingProperties *iface, UINT32 *value )
{
    struct encoding_properties *impl = impl_from_IVideoEncodingProperties( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    *value = property_set_get_uint32( impl->props, &key_avg_bitrate );
    return S_OK;
}

static HRESULT video_properties_update_size( struct encoding_properties *impl, UINT64 mask, UINT64 bits )
{
    HRESULT hr;

    EnterCriticalSection( &impl->props->cs );
    hr = property_set_set_uint64( impl->props, &key_frame_size, (property_set_get_uint64( impl->props, &key_frame_size ) & ~mask) | bits );
    LeaveCriticalSection( &impl->props->cs );
    return hr;
}

static HRESULT WINAPI video_properties_put_Width( IVideoEncodingProperties *iface, UINT32 value )
{
    struct encoding_properties *impl = impl_from_IVideoEncodingProperties( iface );
    TRACE( "iface %p, value %u.\n", iface, value );
    return video_properties_update_size( impl, (UINT64)0xffffffff << 32, (UINT64)value << 32 );
}

static HRESULT WINAPI video_properties_get_Width( IVideoEncodingProperties *iface, UINT32 *value )
{
    struct encoding_properties *impl = impl_from_IVideoEncodingProperties( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    *value = property_set_get_uint64( impl->props, &key_frame_size ) >> 32;
    return S_OK;
}

static HRESULT WINAPI video_properties_put_Height( IVideoEncodingProperties *iface, UINT32 value )
{
    struct encoding_properties *impl = impl_from_IVideoEncodingProperties( iface );
    TRACE( "iface %p, value %u.\n", iface, value );
    return video_properties_update_size( impl, 0xffffffff, value );
}

static HRESULT WINAPI video_properties_get_Height( IVideoEncodingProperties *iface, UINT32 *value )
{
    struct encoding_properties *impl = impl_from_IVideoEncodingProperties( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    *value = (UINT32)property_set_get_uint64( impl->props, &key_frame_size );
    return S_OK;
}

static HRESULT WINAPI video_properties_get_FrameRate( IVideoEncodingProperties *iface, IMediaRatio **value )
{
    struct encoding_properties *impl = impl_from_IVideoEncodingProperties( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    return media_ratio_create( impl->props, &key_frame_rate, value );
}

static HRESULT WINAPI video_properties_get_PixelAspectRatio( IVideoEncodingProperties *iface, IMediaRatio **value )
{
    struct encoding_properties *impl = impl_from_IVideoEncodingProperties( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    return media_ratio_create( impl->props, &key_pixel_aspect_ratio, value );
}

static const struct IVideoEncodingPropertiesVtbl video_properties_vtbl =
{
    video_properties_QueryInterface,
    video_properties_AddRef,
    video_properties_Release,
    /* IInspectable methods */
    video_properties_GetIids,
    video_properties_GetRuntimeClassName,
    video_properties_GetTrustLevel,
    /* IVideoEncodingProperties methods */
    video_properties_put_Bitrate,
    video_properties_get_Bitrate,
    video_properties_put_Width,
    video_properties_get_Width,
    video_properties_put_Height,
    video_properties_get_Height,
    video_properties_get_FrameRate,
    video_properties_get_PixelAspectRatio,
};

DEFINE_IINSPECTABLE( video_properties2, IVideoEncodingProperties2, struct encoding_properties, IMediaEncodingProperties_iface )

static HRESULT WINAPI video_properties2_SetFormatUserData( IVideoEncodingProperties2 *iface, UINT32 size, BYTE *data )
{
    struct encoding_properties *impl = impl_from_IVideoEncodingProperties2( iface );
    TRACE( "iface %p, size %u, data %p.\n", iface, size, data );
    if (size && !data) return E_POINTER;
    return property_set_set_bytes( impl->props, &key_user_data, size, data );
}

static HRESULT WINAPI video_properties2_GetFormatUserData( IVideoEncodingProperties2 *iface, UINT32 *size, BYTE **data )
{
    struct encoding_properties *impl = impl_from_IVideoEncodingProperties2( iface );
    TRACE( "iface %p, size %p, data %p.\n", iface, size, data );
    if (!size || !data) return E_POINTER;
    return property_set_get_bytes( impl->props, &key_user_data, size, data );
}

static HRESULT WINAPI video_properties2_put_ProfileId( IVideoEncodingProperties2 *iface, INT32 value )
{
    struct encoding_properties *impl = impl_from_IVideoEncodingProperties2( iface );
    TRACE( "iface %p, value %d.\n", iface, value );
    return property_set_set_uint32( impl->props, &key_video_profile, value );
}

static HRESULT WINAPI video_properties2_get_ProfileId( IVideoEncodingProperties2 *iface, INT32 *value )
{
    struct encoding_properties *impl = impl_from_IVideoEncodingProperties2( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    *value = property_set_get_uint32( impl->props, &key_video_profile );
    return S_OK;
}

static const struct IVideoEncodingProperties2Vtbl video_properties2_vtbl =
{
    video_properties2_QueryInterface,
    video_properties2_AddRef,
    video_properties2_Release,
    /* IInspectable methods */
    video_properties2_GetIids,
    video_properties2_GetRuntimeClassName,
    video_properties2_GetTrustLevel,
    /* IVideoEncodingProperties2 methods */
    video_properties2_SetFormatUserData,
    video_properties2_GetFormatUserData,
    video_properties2_put_ProfileId,
    video_properties2_get_ProfileId,
};

DEFINE_IINSPECTABLE( container_properties, IContainerEncodingProperties, struct encoding_properties, IMediaEncodingProperties_iface )

static const struct IContainerEncodingPropertiesVtbl container_properties_vtbl =
{
    container_properties_QueryInterface,
    container_properties_AddRef,
    container_properties_Release,
    /* IInspectable methods */
    container_properties_GetIids,
    container_properties_GetRuntimeClassName,
    container_properties_GetTrustLevel,
};

/* takes the reference to props */
static HRESULT encoding_properties_create( enum encoding_kind kind, struct property_set *props, struct encoding_properties **out )
{
    struct encoding_properties *impl;
    HRESULT hr;

    if (!(impl = calloc( 1, sizeof(*impl) )))
    {
        if (props) IMap_GUID_IInspectable_Release( &props->IMap_GUID_IInspectable_iface );
        return E_OUTOFMEMORY;
    }
    impl->IMediaEncodingProperties_iface.lpVtbl = &encoding_properties_vtbl;
    impl->IAudioEncodingProperties_iface.lpVtbl = &audio_properties_vtbl;
    impl->IAudioEncodingPropertiesWithFormatUserData_iface.lpVtbl = &audio_user_data_vtbl;
    impl->IVideoEncodingProperties_iface.lpVtbl = &video_properties_vtbl;
    impl->IVideoEncodingProperties2_iface.lpVtbl = &video_properties2_vtbl;
    impl->IContainerEncodingProperties_iface.lpVtbl = &container_properties_vtbl;
    impl->ref = 1;
    impl->kind = kind;

    if (props) impl->props = props;
    else if (FAILED(hr = property_set_create( &impl->props )))
    {
        free( impl );
        return hr;
    }
    else
    {
        /* what a newly activated object holds on Windows */
        switch (kind)
        {
        case ENCODING_AUDIO:
            hr = property_set_set_guid( impl->props, &key_major_type, &major_audio );
            break;
        case ENCODING_VIDEO:
            if (SUCCEEDED(hr = property_set_set_guid( impl->props, &key_major_type, &major_video )))
                hr = property_set_set_uint32( impl->props, &key_interlace_mode, 2 /* MFVideoInterlace_Progressive */ );
            break;
        default:
            hr = property_set_set_uint32( impl->props, &key_topology_mode, 1 );
            break;
        }
        if (FAILED(hr))
        {
            IMediaEncodingProperties_Release( &impl->IMediaEncodingProperties_iface );
            return hr;
        }
    }

    *out = impl;
    return S_OK;
}

static struct encoding_properties *unsafe_impl_from_IMediaEncodingProperties( IInspectable *iface )
{
    IMediaEncodingProperties *props;
    struct encoding_properties *impl;

    if (!iface || FAILED(IInspectable_QueryInterface( iface, &IID_IMediaEncodingProperties, (void **)&props ))) return NULL;
    impl = props->lpVtbl == &encoding_properties_vtbl ? impl_from_IMediaEncodingProperties( props ) : NULL;
    IMediaEncodingProperties_Release( props );
    return impl;
}

/* MediaEncodingProfile */

struct encoding_profile
{
    IMediaEncodingProfile IMediaEncodingProfile_iface;
    LONG ref;

    CRITICAL_SECTION cs;
    struct encoding_properties *audio;
    struct encoding_properties *video;
    struct encoding_properties *container;
};

static inline struct encoding_profile *impl_from_IMediaEncodingProfile( IMediaEncodingProfile *iface )
{
    return CONTAINING_RECORD( iface, struct encoding_profile, IMediaEncodingProfile_iface );
}

static HRESULT WINAPI encoding_profile_QueryInterface( IMediaEncodingProfile *iface, REFIID iid, void **out )
{
    struct encoding_profile *impl = impl_from_IMediaEncodingProfile( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IMediaEncodingProfile ))
    {
        *out = &impl->IMediaEncodingProfile_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI encoding_profile_AddRef( IMediaEncodingProfile *iface )
{
    struct encoding_profile *impl = impl_from_IMediaEncodingProfile( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static void encoding_properties_release( struct encoding_properties *props )
{
    if (props) IMediaEncodingProperties_Release( &props->IMediaEncodingProperties_iface );
}

static ULONG WINAPI encoding_profile_Release( IMediaEncodingProfile *iface )
{
    struct encoding_profile *impl = impl_from_IMediaEncodingProfile( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        encoding_properties_release( impl->audio );
        encoding_properties_release( impl->video );
        encoding_properties_release( impl->container );
        impl->cs.DebugInfo->Spare[0] = 0;
        DeleteCriticalSection( &impl->cs );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI encoding_profile_GetIids( IMediaEncodingProfile *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI encoding_profile_GetRuntimeClassName( IMediaEncodingProfile *iface, HSTRING *class_name )
{
    TRACE( "iface %p, class_name %p.\n", iface, class_name );
    return WindowsCreateString( RuntimeClass_Windows_Media_MediaProperties_MediaEncodingProfile,
                                wcslen( RuntimeClass_Windows_Media_MediaProperties_MediaEncodingProfile ), class_name );
}

static HRESULT WINAPI encoding_profile_GetTrustLevel( IMediaEncodingProfile *iface, TrustLevel *trust_level )
{
    TRACE( "iface %p, trust_level %p.\n", iface, trust_level );
    *trust_level = BaseTrust;
    return S_OK;
}

/* the profile keeps a copy of what it is given, and hands out that copy */
static HRESULT encoding_profile_put( struct encoding_profile *impl, struct encoding_properties **slot,
                                     enum encoding_kind kind, IInspectable *value )
{
    struct encoding_properties *source, *copy = NULL;
    struct property_set *props;
    HRESULT hr;

    if (value)
    {
        if (!(source = unsafe_impl_from_IMediaEncodingProperties( value )) || source->kind != kind)
        {
            FIXME( "foreign encoding properties %p\n", value );
            return E_INVALIDARG;
        }
        if (FAILED(hr = property_set_clone( source->props, &props ))) return hr;
        if (FAILED(hr = encoding_properties_create( kind, props, &copy ))) return hr;
    }

    EnterCriticalSection( &impl->cs );
    encoding_properties_release( *slot );
    *slot = copy;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static void encoding_profile_get( struct encoding_profile *impl, struct encoding_properties *const *slot, void **out )
{
    EnterCriticalSection( &impl->cs );
    if (!*slot) *out = NULL;
    else
    {
        switch ((*slot)->kind)
        {
        case ENCODING_AUDIO: *out = &(*slot)->IAudioEncodingProperties_iface; break;
        case ENCODING_VIDEO: *out = &(*slot)->IVideoEncodingProperties_iface; break;
        default: *out = &(*slot)->IContainerEncodingProperties_iface; break;
        }
        IInspectable_AddRef( (IInspectable *)*out );
    }
    LeaveCriticalSection( &impl->cs );
}

static HRESULT WINAPI encoding_profile_put_Audio( IMediaEncodingProfile *iface, IAudioEncodingProperties *value )
{
    struct encoding_profile *impl = impl_from_IMediaEncodingProfile( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    return encoding_profile_put( impl, &impl->audio, ENCODING_AUDIO, (IInspectable *)value );
}

static HRESULT WINAPI encoding_profile_get_Audio( IMediaEncodingProfile *iface, IAudioEncodingProperties **value )
{
    struct encoding_profile *impl = impl_from_IMediaEncodingProfile( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    encoding_profile_get( impl, &impl->audio, (void **)value );
    return S_OK;
}

static HRESULT WINAPI encoding_profile_put_Video( IMediaEncodingProfile *iface, IVideoEncodingProperties *value )
{
    struct encoding_profile *impl = impl_from_IMediaEncodingProfile( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    return encoding_profile_put( impl, &impl->video, ENCODING_VIDEO, (IInspectable *)value );
}

static HRESULT WINAPI encoding_profile_get_Video( IMediaEncodingProfile *iface, IVideoEncodingProperties **value )
{
    struct encoding_profile *impl = impl_from_IMediaEncodingProfile( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    encoding_profile_get( impl, &impl->video, (void **)value );
    return S_OK;
}

static HRESULT WINAPI encoding_profile_put_Container( IMediaEncodingProfile *iface, IContainerEncodingProperties *value )
{
    struct encoding_profile *impl = impl_from_IMediaEncodingProfile( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    return encoding_profile_put( impl, &impl->container, ENCODING_CONTAINER, (IInspectable *)value );
}

static HRESULT WINAPI encoding_profile_get_Container( IMediaEncodingProfile *iface, IContainerEncodingProperties **value )
{
    struct encoding_profile *impl = impl_from_IMediaEncodingProfile( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    encoding_profile_get( impl, &impl->container, (void **)value );
    return S_OK;
}

static const struct IMediaEncodingProfileVtbl encoding_profile_vtbl =
{
    encoding_profile_QueryInterface,
    encoding_profile_AddRef,
    encoding_profile_Release,
    /* IInspectable methods */
    encoding_profile_GetIids,
    encoding_profile_GetRuntimeClassName,
    encoding_profile_GetTrustLevel,
    /* IMediaEncodingProfile methods */
    encoding_profile_put_Audio,
    encoding_profile_get_Audio,
    encoding_profile_put_Video,
    encoding_profile_get_Video,
    encoding_profile_put_Container,
    encoding_profile_get_Container,
};

/* takes the references to the streams */
static HRESULT encoding_profile_create( struct encoding_properties *audio, struct encoding_properties *video,
                                        struct encoding_properties *container, IMediaEncodingProfile **out )
{
    struct encoding_profile *impl;

    if (!(impl = calloc( 1, sizeof(*impl) )))
    {
        encoding_properties_release( audio );
        encoding_properties_release( video );
        encoding_properties_release( container );
        return E_OUTOFMEMORY;
    }
    impl->IMediaEncodingProfile_iface.lpVtbl = &encoding_profile_vtbl;
    impl->ref = 1;
    InitializeCriticalSectionEx( &impl->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    impl->cs.DebugInfo->Spare[0] = (DWORD_PTR)(__FILE__ ": encoding_profile.cs");
    impl->audio = audio;
    impl->video = video;
    impl->container = container;
    *out = &impl->IMediaEncodingProfile_iface;
    return S_OK;
}

/* the presets Windows uses, by quality */

struct video_preset
{
    UINT32 width, height, bitrate, hevc_bitrate;
    UINT32 fps_num, fps_den, par_num, par_den;
    AudioEncodingQuality audio;
};

static const struct video_preset video_presets[] =
{
    [VideoEncodingQuality_HD1080p]  = { 1920, 1080, 18000000, 15000000, 30, 1, 1, 1, AudioEncodingQuality_High },
    [VideoEncodingQuality_HD720p]   = { 1280, 720, 9000000, 7500000, 30, 1, 1, 1, AudioEncodingQuality_High },
    [VideoEncodingQuality_Wvga]     = { 800, 480, 4500000, 3800000, 30, 1, 1, 1, AudioEncodingQuality_Medium },
    [VideoEncodingQuality_Ntsc]     = { 720, 480, 3000000, 2500000, 30000, 1001, 10, 11, AudioEncodingQuality_Medium },
    [VideoEncodingQuality_Pal]      = { 720, 576, 3000000, 2500000, 25, 1, 12, 11, AudioEncodingQuality_Medium },
    [VideoEncodingQuality_Vga]      = { 640, 480, 3000000, 2500000, 30, 1, 1, 1, AudioEncodingQuality_Medium },
    [VideoEncodingQuality_Qvga]     = { 320, 240, 750000, 630000, 15, 1, 1, 1, AudioEncodingQuality_Low },
    [VideoEncodingQuality_Uhd2160p] = { 3840, 2160, 36000000, 30000000, 30, 1, 1, 1, AudioEncodingQuality_High },
    [VideoEncodingQuality_Uhd4320p] = { 7680, 4320, 72000000, 60000000, 30, 1, 1, 1, AudioEncodingQuality_High },
};

struct audio_preset
{
    UINT32 rate, channels, bitrate;
};

static const struct audio_preset audio_presets[] =
{
    [AudioEncodingQuality_High]   = { 48000, 2, 192000 },
    [AudioEncodingQuality_Medium] = { 44100, 2, 128000 },
    [AudioEncodingQuality_Low]    = { 44100, 2, 96000 },
};

static HRESULT create_audio( const GUID *subtype, UINT32 rate, UINT32 channels, UINT32 bits, UINT32 bytes_per_second,
                             struct encoding_properties **out )
{
    struct encoding_properties *impl;
    HRESULT hr;

    if (FAILED(hr = encoding_properties_create( ENCODING_AUDIO, NULL, &impl ))) return hr;
    if (SUCCEEDED(hr)) hr = property_set_set_guid( impl->props, &key_subtype, subtype );
    if (SUCCEEDED(hr)) hr = property_set_set_uint32( impl->props, &key_audio_channels, channels );
    if (SUCCEEDED(hr)) hr = property_set_set_uint32( impl->props, &key_audio_rate, rate );
    if (SUCCEEDED(hr) && bits) hr = property_set_set_uint32( impl->props, &key_audio_bits, bits );
    if (SUCCEEDED(hr)) hr = property_set_set_uint32( impl->props, &key_audio_bytes_per_second, bytes_per_second );
    if (FAILED(hr))
    {
        encoding_properties_release( impl );
        return hr;
    }
    *out = impl;
    return S_OK;
}

static HRESULT create_aac( UINT32 rate, UINT32 channels, UINT32 bitrate, UINT32 payload_type, struct encoding_properties **out )
{
    struct encoding_properties *impl;
    HRESULT hr;

    if (FAILED(hr = create_audio( &audio_aac, rate, channels, 16, bitrate / 8, &impl ))) return hr;
    if (SUCCEEDED(hr)) hr = property_set_set_uint32( impl->props, &key_audio_block_alignment, 1 );
    if (SUCCEEDED(hr)) hr = property_set_set_uint32( impl->props, &key_aac_payload_type, payload_type );
    if (SUCCEEDED(hr)) hr = property_set_set_uint32( impl->props, &key_aac_profile_level, 0xfe );
    if (FAILED(hr))
    {
        encoding_properties_release( impl );
        return hr;
    }
    *out = impl;
    return S_OK;
}

static HRESULT create_auto_stream( enum encoding_kind kind, const GUID *subtype, INT32 profile, struct encoding_properties **out )
{
    struct encoding_properties *impl;
    struct property_set *props;
    const GUID *major = kind == ENCODING_AUDIO ? &major_audio : &major_video;
    HRESULT hr;

    if (FAILED(hr = property_set_create( &props ))) return hr;
    if (FAILED(hr = encoding_properties_create( kind, props, &impl ))) return hr;
    hr = property_set_set_uint32( impl->props, &key_auto_quality, 1 );
    if (SUCCEEDED(hr)) hr = property_set_set_guid( impl->props, &key_major_type, major );
    if (SUCCEEDED(hr)) hr = property_set_set_guid( impl->props, &key_subtype, subtype );
    if (SUCCEEDED(hr) && profile) hr = property_set_set_uint32( impl->props, &key_video_profile, profile );
    if (FAILED(hr))
    {
        encoding_properties_release( impl );
        return hr;
    }
    *out = impl;
    return S_OK;
}

static HRESULT create_profile_audio( const GUID *subtype, AudioEncodingQuality quality, struct encoding_properties **out )
{
    const struct audio_preset *preset;

    if (quality == AudioEncodingQuality_Auto) return create_auto_stream( ENCODING_AUDIO, subtype, 0, out );
    preset = &audio_presets[quality];
    return create_audio( subtype, preset->rate, preset->channels, IsEqualGUID( subtype, &audio_mp3 ) ? 0 : 16,
                         preset->bitrate / 8, out );
}

static HRESULT create_profile_video( const GUID *subtype, INT32 profile, VideoEncodingQuality quality, BOOL hevc,
                                     struct encoding_properties **out )
{
    const struct video_preset *preset = &video_presets[quality];
    struct encoding_properties *impl;
    HRESULT hr;

    if (quality == VideoEncodingQuality_Auto) return create_auto_stream( ENCODING_VIDEO, subtype, profile, out );
    if (FAILED(hr = encoding_properties_create( ENCODING_VIDEO, NULL, &impl ))) return hr;
    hr = property_set_set_guid( impl->props, &key_subtype, subtype );
    if (SUCCEEDED(hr)) hr = property_set_set_uint32( impl->props, &key_video_profile, profile );
    if (SUCCEEDED(hr)) hr = property_set_set_uint32( impl->props, &key_avg_bitrate, hevc ? preset->hevc_bitrate : preset->bitrate );
    if (SUCCEEDED(hr)) hr = property_set_set_uint64( impl->props, &key_frame_size, (UINT64)preset->width << 32 | preset->height );
    if (SUCCEEDED(hr)) hr = property_set_set_uint64( impl->props, &key_frame_rate, (UINT64)preset->fps_num << 32 | preset->fps_den );
    if (SUCCEEDED(hr)) hr = property_set_set_uint64( impl->props, &key_pixel_aspect_ratio, (UINT64)preset->par_num << 32 | preset->par_den );
    if (FAILED(hr))
    {
        encoding_properties_release( impl );
        return hr;
    }
    *out = impl;
    return S_OK;
}

static HRESULT create_container( const GUID *type, struct encoding_properties **out )
{
    struct encoding_properties *impl;
    HRESULT hr;

    if (FAILED(hr = encoding_properties_create( ENCODING_CONTAINER, NULL, &impl ))) return hr;
    if (FAILED(hr = property_set_set_guid( impl->props, &key_container_type, type )))
    {
        encoding_properties_release( impl );
        return hr;
    }
    *out = impl;
    return S_OK;
}

static HRESULT create_audio_profile( const GUID *container_type, const GUID *subtype, AudioEncodingQuality quality,
                                     IMediaEncodingProfile **out )
{
    struct encoding_properties *audio, *container;
    HRESULT hr;

    if (!out) return E_POINTER;
    if ((UINT32)quality > AudioEncodingQuality_Low) return E_INVALIDARG;
    if (FAILED(hr = create_profile_audio( subtype, quality, &audio ))) return hr;
    if (FAILED(hr = create_container( container_type, &container )))
    {
        encoding_properties_release( audio );
        return hr;
    }
    return encoding_profile_create( audio, NULL, container, out );
}

static HRESULT create_video_profile( const GUID *video_subtype, INT32 profile, BOOL hevc, VideoEncodingQuality quality,
                                     IMediaEncodingProfile **out )
{
    struct encoding_properties *audio, *video, *container;
    AudioEncodingQuality audio_quality;
    HRESULT hr;

    if (!out) return E_POINTER;
    if ((UINT32)quality > VideoEncodingQuality_Uhd4320p) return E_INVALIDARG;
    audio_quality = quality == VideoEncodingQuality_Auto ? AudioEncodingQuality_Auto : video_presets[quality].audio;
    if (audio_quality == AudioEncodingQuality_Auto) hr = create_auto_stream( ENCODING_AUDIO, &audio_aac, 0, &audio );
    else hr = create_audio( &audio_aac, audio_presets[audio_quality].rate, audio_presets[audio_quality].channels, 16,
                            audio_presets[audio_quality].bitrate / 8, &audio );
    if (FAILED(hr)) return hr;
    if (FAILED(hr = create_profile_video( video_subtype, profile, quality, hevc, &video )))
    {
        encoding_properties_release( audio );
        return hr;
    }
    if (FAILED(hr = create_container( &container_mpeg4, &container )))
    {
        encoding_properties_release( audio );
        encoding_properties_release( video );
        return hr;
    }
    return encoding_profile_create( audio, video, container, out );
}

/* the activation factories */

struct factory
{
    IActivationFactory IActivationFactory_iface;
    IMediaEncodingProfileStatics IMediaEncodingProfileStatics_iface;
    IMediaEncodingProfileStatics2 IMediaEncodingProfileStatics2_iface;
    IMediaEncodingProfileStatics3 IMediaEncodingProfileStatics3_iface;
    IAudioEncodingPropertiesStatics IAudioEncodingPropertiesStatics_iface;
    IAudioEncodingPropertiesStatics2 IAudioEncodingPropertiesStatics2_iface;
    IVideoEncodingPropertiesStatics IVideoEncodingPropertiesStatics_iface;
    IVideoEncodingPropertiesStatics2 IVideoEncodingPropertiesStatics2_iface;
    LONG ref;
    const WCHAR *class_name;
};

static inline struct factory *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct factory, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct factory *impl = impl_from_IActivationFactory( iface );
    const WCHAR *name = impl->class_name;

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IActivationFactory ))
        *out = &impl->IActivationFactory_iface;
    else if (name == RuntimeClass_Windows_Media_MediaProperties_MediaEncodingProfile)
    {
        /* only this factory is agile on Windows */
        if (IsEqualGUID( iid, &IID_IAgileObject )) *out = &impl->IActivationFactory_iface;
        else if (IsEqualGUID( iid, &IID_IMediaEncodingProfileStatics )) *out = &impl->IMediaEncodingProfileStatics_iface;
        else if (IsEqualGUID( iid, &IID_IMediaEncodingProfileStatics2 )) *out = &impl->IMediaEncodingProfileStatics2_iface;
        else if (IsEqualGUID( iid, &IID_IMediaEncodingProfileStatics3 )) *out = &impl->IMediaEncodingProfileStatics3_iface;
    }
    else if (name == RuntimeClass_Windows_Media_MediaProperties_AudioEncodingProperties)
    {
        if (IsEqualGUID( iid, &IID_IAudioEncodingPropertiesStatics )) *out = &impl->IAudioEncodingPropertiesStatics_iface;
        else if (IsEqualGUID( iid, &IID_IAudioEncodingPropertiesStatics2 )) *out = &impl->IAudioEncodingPropertiesStatics2_iface;
    }
    else if (name == RuntimeClass_Windows_Media_MediaProperties_VideoEncodingProperties)
    {
        if (IsEqualGUID( iid, &IID_IVideoEncodingPropertiesStatics )) *out = &impl->IVideoEncodingPropertiesStatics_iface;
        else if (IsEqualGUID( iid, &IID_IVideoEncodingPropertiesStatics2 )) *out = &impl->IVideoEncodingPropertiesStatics2_iface;
    }

    if (*out)
    {
        IInspectable_AddRef( *out );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    return E_NOINTERFACE;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    struct factory *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    struct factory *impl = impl_from_IActivationFactory( iface );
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
    struct factory *impl = impl_from_IActivationFactory( iface );
    struct encoding_properties *audio = NULL, *video = NULL, *container = NULL;
    enum encoding_kind kind;
    struct property_set *set;
    HRESULT hr;

    TRACE( "iface %p, instance %p.\n", iface, instance );

    if (!instance) return E_POINTER;
    *instance = NULL;

    if (impl->class_name == RuntimeClass_Windows_Media_MediaProperties_MediaPropertySet)
    {
        if (FAILED(hr = property_set_create( &set ))) return hr;
        *instance = (IInspectable *)&set->IMap_GUID_IInspectable_iface;
        return S_OK;
    }
    if (impl->class_name == RuntimeClass_Windows_Media_MediaProperties_MediaEncodingProfile)
    {
        hr = encoding_properties_create( ENCODING_AUDIO, NULL, &audio );
        if (SUCCEEDED(hr)) hr = encoding_properties_create( ENCODING_VIDEO, NULL, &video );
        if (SUCCEEDED(hr)) hr = encoding_properties_create( ENCODING_CONTAINER, NULL, &container );
        if (FAILED(hr))
        {
            encoding_properties_release( audio );
            encoding_properties_release( video );
            return hr;
        }
        return encoding_profile_create( audio, video, container, (IMediaEncodingProfile **)instance );
    }

    if (impl->class_name == RuntimeClass_Windows_Media_MediaProperties_AudioEncodingProperties) kind = ENCODING_AUDIO;
    else if (impl->class_name == RuntimeClass_Windows_Media_MediaProperties_VideoEncodingProperties) kind = ENCODING_VIDEO;
    else kind = ENCODING_CONTAINER;
    if (FAILED(hr = encoding_properties_create( kind, NULL, &audio ))) return hr;
    switch (kind)
    {
    case ENCODING_AUDIO: *instance = (IInspectable *)&audio->IAudioEncodingProperties_iface; break;
    case ENCODING_VIDEO: *instance = (IInspectable *)&audio->IVideoEncodingProperties_iface; break;
    default: *instance = (IInspectable *)&audio->IContainerEncodingProperties_iface; break;
    }
    return S_OK;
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

DEFINE_IINSPECTABLE( profile_statics, IMediaEncodingProfileStatics, struct factory, IActivationFactory_iface )

static HRESULT WINAPI profile_statics_CreateM4a( IMediaEncodingProfileStatics *iface, AudioEncodingQuality quality,
                                                 IMediaEncodingProfile **value )
{
    TRACE( "iface %p, quality %d, value %p.\n", iface, quality, value );
    return create_audio_profile( &container_mpeg4, &audio_aac, quality, value );
}

static HRESULT WINAPI profile_statics_CreateMp3( IMediaEncodingProfileStatics *iface, AudioEncodingQuality quality,
                                                 IMediaEncodingProfile **value )
{
    TRACE( "iface %p, quality %d, value %p.\n", iface, quality, value );
    return create_audio_profile( &container_mp3, &audio_mp3, quality, value );
}

static HRESULT WINAPI profile_statics_CreateWma( IMediaEncodingProfileStatics *iface, AudioEncodingQuality quality,
                                                 IMediaEncodingProfile **value )
{
    FIXME( "iface %p, quality %d, value %p stub!\n", iface, quality, value );
    return E_NOTIMPL;
}

static HRESULT WINAPI profile_statics_CreateMp4( IMediaEncodingProfileStatics *iface, VideoEncodingQuality quality,
                                                 IMediaEncodingProfile **value )
{
    TRACE( "iface %p, quality %d, value %p.\n", iface, quality, value );
    return create_video_profile( &video_h264, 77 /* eAVEncH264VProfile_Main */, FALSE, quality, value );
}

static HRESULT WINAPI profile_statics_CreateWmv( IMediaEncodingProfileStatics *iface, VideoEncodingQuality quality,
                                                 IMediaEncodingProfile **value )
{
    FIXME( "iface %p, quality %d, value %p stub!\n", iface, quality, value );
    return E_NOTIMPL;
}

static HRESULT WINAPI profile_statics_CreateFromFileAsync( IMediaEncodingProfileStatics *iface, IStorageFile *file,
                                                           IAsyncOperation_MediaEncodingProfile **operation )
{
    FIXME( "iface %p, file %p, operation %p stub!\n", iface, file, operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI profile_statics_CreateFromStreamAsync( IMediaEncodingProfileStatics *iface, IRandomAccessStream *stream,
                                                             IAsyncOperation_MediaEncodingProfile **operation )
{
    FIXME( "iface %p, stream %p, operation %p stub!\n", iface, stream, operation );
    return E_NOTIMPL;
}

static const struct IMediaEncodingProfileStaticsVtbl profile_statics_vtbl =
{
    profile_statics_QueryInterface,
    profile_statics_AddRef,
    profile_statics_Release,
    /* IInspectable methods */
    profile_statics_GetIids,
    profile_statics_GetRuntimeClassName,
    profile_statics_GetTrustLevel,
    /* IMediaEncodingProfileStatics methods */
    profile_statics_CreateM4a,
    profile_statics_CreateMp3,
    profile_statics_CreateWma,
    profile_statics_CreateMp4,
    profile_statics_CreateWmv,
    profile_statics_CreateFromFileAsync,
    profile_statics_CreateFromStreamAsync,
};

DEFINE_IINSPECTABLE( profile_statics2, IMediaEncodingProfileStatics2, struct factory, IActivationFactory_iface )

static HRESULT WINAPI profile_statics2_CreateWav( IMediaEncodingProfileStatics2 *iface, AudioEncodingQuality quality,
                                                  IMediaEncodingProfile **value )
{
    FIXME( "iface %p, quality %d, value %p stub!\n", iface, quality, value );
    return E_NOTIMPL;
}

static HRESULT WINAPI profile_statics2_CreateAvi( IMediaEncodingProfileStatics2 *iface, VideoEncodingQuality quality,
                                                  IMediaEncodingProfile **value )
{
    FIXME( "iface %p, quality %d, value %p stub!\n", iface, quality, value );
    return E_NOTIMPL;
}

static const struct IMediaEncodingProfileStatics2Vtbl profile_statics2_vtbl =
{
    profile_statics2_QueryInterface,
    profile_statics2_AddRef,
    profile_statics2_Release,
    /* IInspectable methods */
    profile_statics2_GetIids,
    profile_statics2_GetRuntimeClassName,
    profile_statics2_GetTrustLevel,
    /* IMediaEncodingProfileStatics2 methods */
    profile_statics2_CreateWav,
    profile_statics2_CreateAvi,
};

DEFINE_IINSPECTABLE( profile_statics3, IMediaEncodingProfileStatics3, struct factory, IActivationFactory_iface )

static HRESULT WINAPI profile_statics3_CreateAlac( IMediaEncodingProfileStatics3 *iface, AudioEncodingQuality quality,
                                                   IMediaEncodingProfile **value )
{
    FIXME( "iface %p, quality %d, value %p stub!\n", iface, quality, value );
    return E_NOTIMPL;
}

static HRESULT WINAPI profile_statics3_CreateFlac( IMediaEncodingProfileStatics3 *iface, AudioEncodingQuality quality,
                                                   IMediaEncodingProfile **value )
{
    FIXME( "iface %p, quality %d, value %p stub!\n", iface, quality, value );
    return E_NOTIMPL;
}

static HRESULT WINAPI profile_statics3_CreateHevc( IMediaEncodingProfileStatics3 *iface, VideoEncodingQuality quality,
                                                   IMediaEncodingProfile **value )
{
    TRACE( "iface %p, quality %d, value %p.\n", iface, quality, value );
    return create_video_profile( &video_hevc, 1 /* eAVEncH265VProfile_Main_420_8 */, TRUE, quality, value );
}

static const struct IMediaEncodingProfileStatics3Vtbl profile_statics3_vtbl =
{
    profile_statics3_QueryInterface,
    profile_statics3_AddRef,
    profile_statics3_Release,
    /* IInspectable methods */
    profile_statics3_GetIids,
    profile_statics3_GetRuntimeClassName,
    profile_statics3_GetTrustLevel,
    /* IMediaEncodingProfileStatics3 methods */
    profile_statics3_CreateAlac,
    profile_statics3_CreateFlac,
    profile_statics3_CreateHevc,
};

static HRESULT return_audio( HRESULT hr, struct encoding_properties **impl, IAudioEncodingProperties **value )
{
    if (FAILED(hr)) return hr;
    *value = &(*impl)->IAudioEncodingProperties_iface;
    return S_OK;
}

DEFINE_IINSPECTABLE( audio_statics, IAudioEncodingPropertiesStatics, struct factory, IActivationFactory_iface )

static HRESULT WINAPI audio_statics_CreateAac( IAudioEncodingPropertiesStatics *iface, UINT32 rate, UINT32 channels,
                                               UINT32 bitrate, IAudioEncodingProperties **value )
{
    struct encoding_properties *impl = NULL;
    TRACE( "iface %p, rate %u, channels %u, bitrate %u, value %p.\n", iface, rate, channels, bitrate, value );
    if (!value) return E_POINTER;
    return return_audio( create_aac( rate, channels, bitrate, 0, &impl ), &impl, value );
}

static HRESULT WINAPI audio_statics_CreateAacAdts( IAudioEncodingPropertiesStatics *iface, UINT32 rate, UINT32 channels,
                                                   UINT32 bitrate, IAudioEncodingProperties **value )
{
    struct encoding_properties *impl = NULL;
    TRACE( "iface %p, rate %u, channels %u, bitrate %u, value %p.\n", iface, rate, channels, bitrate, value );
    if (!value) return E_POINTER;
    return return_audio( create_aac( rate, channels, bitrate, 1, &impl ), &impl, value );
}

static HRESULT WINAPI audio_statics_CreateMp3( IAudioEncodingPropertiesStatics *iface, UINT32 rate, UINT32 channels,
                                               UINT32 bitrate, IAudioEncodingProperties **value )
{
    struct encoding_properties *impl = NULL;
    TRACE( "iface %p, rate %u, channels %u, bitrate %u, value %p.\n", iface, rate, channels, bitrate, value );
    if (!value) return E_POINTER;
    return return_audio( create_audio( &audio_mp3, rate, channels, 0, bitrate / 8, &impl ), &impl, value );
}

static HRESULT WINAPI audio_statics_CreatePcm( IAudioEncodingPropertiesStatics *iface, UINT32 rate, UINT32 channels,
                                               UINT32 bits, IAudioEncodingProperties **value )
{
    struct encoding_properties *impl = NULL;
    UINT32 align = channels * bits / 8;
    HRESULT hr;

    TRACE( "iface %p, rate %u, channels %u, bits %u, value %p.\n", iface, rate, channels, bits, value );

    if (!value) return E_POINTER;
    if (FAILED(hr = create_audio( &audio_pcm, rate, channels, bits, rate * align, &impl ))) return hr;
    hr = property_set_set_uint32( impl->props, &key_audio_block_alignment, align );
    if (SUCCEEDED(hr)) hr = property_set_set_uint32( impl->props, &key_all_samples_independent, 1 );
    if (FAILED(hr)) encoding_properties_release( impl );
    return return_audio( hr, &impl, value );
}

static HRESULT WINAPI audio_statics_CreateWma( IAudioEncodingPropertiesStatics *iface, UINT32 rate, UINT32 channels,
                                               UINT32 bitrate, IAudioEncodingProperties **value )
{
    struct encoding_properties *impl = NULL;
    TRACE( "iface %p, rate %u, channels %u, bitrate %u, value %p.\n", iface, rate, channels, bitrate, value );
    if (!value) return E_POINTER;
    return return_audio( create_audio( &audio_wma9, rate, channels, 16, bitrate / 8, &impl ), &impl, value );
}

static const struct IAudioEncodingPropertiesStaticsVtbl audio_statics_vtbl =
{
    audio_statics_QueryInterface,
    audio_statics_AddRef,
    audio_statics_Release,
    /* IInspectable methods */
    audio_statics_GetIids,
    audio_statics_GetRuntimeClassName,
    audio_statics_GetTrustLevel,
    /* IAudioEncodingPropertiesStatics methods */
    audio_statics_CreateAac,
    audio_statics_CreateAacAdts,
    audio_statics_CreateMp3,
    audio_statics_CreatePcm,
    audio_statics_CreateWma,
};

DEFINE_IINSPECTABLE( audio_statics2, IAudioEncodingPropertiesStatics2, struct factory, IActivationFactory_iface )

static HRESULT WINAPI audio_statics2_CreateAlac( IAudioEncodingPropertiesStatics2 *iface, UINT32 rate, UINT32 channels,
                                                 UINT32 bits, IAudioEncodingProperties **value )
{
    struct encoding_properties *impl = NULL;
    TRACE( "iface %p, rate %u, channels %u, bits %u, value %p.\n", iface, rate, channels, bits, value );
    if (!value) return E_POINTER;
    return return_audio( create_audio( &audio_alac, rate, channels, bits, rate * channels * bits / 8, &impl ), &impl, value );
}

static HRESULT WINAPI audio_statics2_CreateFlac( IAudioEncodingPropertiesStatics2 *iface, UINT32 rate, UINT32 channels,
                                                 UINT32 bits, IAudioEncodingProperties **value )
{
    struct encoding_properties *impl = NULL;
    TRACE( "iface %p, rate %u, channels %u, bits %u, value %p.\n", iface, rate, channels, bits, value );
    if (!value) return E_POINTER;
    return return_audio( create_audio( &audio_flac, rate, channels, bits, rate * channels * bits / 8, &impl ), &impl, value );
}

static const struct IAudioEncodingPropertiesStatics2Vtbl audio_statics2_vtbl =
{
    audio_statics2_QueryInterface,
    audio_statics2_AddRef,
    audio_statics2_Release,
    /* IInspectable methods */
    audio_statics2_GetIids,
    audio_statics2_GetRuntimeClassName,
    audio_statics2_GetTrustLevel,
    /* IAudioEncodingPropertiesStatics2 methods */
    audio_statics2_CreateAlac,
    audio_statics2_CreateFlac,
};

static HRESULT create_coded_video( const GUID *subtype, INT32 profile, IVideoEncodingProperties **value )
{
    struct encoding_properties *impl;
    HRESULT hr;

    if (!value) return E_POINTER;
    if (FAILED(hr = create_auto_stream( ENCODING_VIDEO, subtype, profile, &impl ))) return hr;
    *value = &impl->IVideoEncodingProperties_iface;
    return S_OK;
}

DEFINE_IINSPECTABLE( video_statics, IVideoEncodingPropertiesStatics, struct factory, IActivationFactory_iface )

static HRESULT WINAPI video_statics_CreateH264( IVideoEncodingPropertiesStatics *iface, IVideoEncodingProperties **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return create_coded_video( &video_h264_es, 77, value );
}

static HRESULT WINAPI video_statics_CreateMpeg2( IVideoEncodingPropertiesStatics *iface, IVideoEncodingProperties **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return create_coded_video( &video_mpeg2, 2, value );
}

static HRESULT WINAPI video_statics_CreateUncompressed( IVideoEncodingPropertiesStatics *iface, HSTRING subtype,
                                                        UINT32 width, UINT32 height, IVideoEncodingProperties **value )
{
    struct encoding_properties *impl;
    const WCHAR *name;
    HRESULT hr;
    GUID guid;

    TRACE( "iface %p, subtype %s, width %u, height %u, value %p.\n", iface, debugstr_hstring( subtype ), width, height, value );

    if (!value) return E_POINTER;
    name = WindowsGetStringRawBuffer( subtype, NULL );
    if (!name[0] || FAILED(subtype_from_name( ENCODING_VIDEO, name, &guid ))) return E_INVALIDARG;
    if (FAILED(hr = encoding_properties_create( ENCODING_VIDEO, NULL, &impl ))) return hr;
    hr = property_set_set_guid( impl->props, &key_subtype, &guid );
    if (SUCCEEDED(hr)) hr = property_set_set_uint32( impl->props, &key_compressed, 0 );
    if (SUCCEEDED(hr)) hr = property_set_set_uint32( impl->props, &key_all_samples_independent, 1 );
    if (SUCCEEDED(hr)) hr = property_set_set_uint64( impl->props, &key_frame_size, (UINT64)width << 32 | height );
    if (FAILED(hr))
    {
        encoding_properties_release( impl );
        return hr;
    }
    *value = &impl->IVideoEncodingProperties_iface;
    return S_OK;
}

static const struct IVideoEncodingPropertiesStaticsVtbl video_statics_vtbl =
{
    video_statics_QueryInterface,
    video_statics_AddRef,
    video_statics_Release,
    /* IInspectable methods */
    video_statics_GetIids,
    video_statics_GetRuntimeClassName,
    video_statics_GetTrustLevel,
    /* IVideoEncodingPropertiesStatics methods */
    video_statics_CreateH264,
    video_statics_CreateMpeg2,
    video_statics_CreateUncompressed,
};

DEFINE_IINSPECTABLE( video_statics2, IVideoEncodingPropertiesStatics2, struct factory, IActivationFactory_iface )

static HRESULT WINAPI video_statics2_CreateHevc( IVideoEncodingPropertiesStatics2 *iface, IVideoEncodingProperties **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return create_coded_video( &video_hevc_es, 1, value );
}

static const struct IVideoEncodingPropertiesStatics2Vtbl video_statics2_vtbl =
{
    video_statics2_QueryInterface,
    video_statics2_AddRef,
    video_statics2_Release,
    /* IInspectable methods */
    video_statics2_GetIids,
    video_statics2_GetRuntimeClassName,
    video_statics2_GetTrustLevel,
    /* IVideoEncodingPropertiesStatics2 methods */
    video_statics2_CreateHevc,
};

#define FACTORY( name, class ) \
    static struct factory name = \
    { \
        {&factory_vtbl}, {&profile_statics_vtbl}, {&profile_statics2_vtbl}, {&profile_statics3_vtbl}, \
        {&audio_statics_vtbl}, {&audio_statics2_vtbl}, {&video_statics_vtbl}, {&video_statics2_vtbl}, \
        1, class \
    }

FACTORY( encoding_profile_factory_impl, RuntimeClass_Windows_Media_MediaProperties_MediaEncodingProfile );
FACTORY( audio_properties_factory_impl, RuntimeClass_Windows_Media_MediaProperties_AudioEncodingProperties );
FACTORY( video_properties_factory_impl, RuntimeClass_Windows_Media_MediaProperties_VideoEncodingProperties );
FACTORY( container_properties_factory_impl, RuntimeClass_Windows_Media_MediaProperties_ContainerEncodingProperties );
FACTORY( property_set_factory_impl, RuntimeClass_Windows_Media_MediaProperties_MediaPropertySet );

IActivationFactory *encoding_profile_factory = &encoding_profile_factory_impl.IActivationFactory_iface;
IActivationFactory *audio_properties_factory = &audio_properties_factory_impl.IActivationFactory_iface;
IActivationFactory *video_properties_factory = &video_properties_factory_impl.IActivationFactory_iface;
IActivationFactory *container_properties_factory = &container_properties_factory_impl.IActivationFactory_iface;
IActivationFactory *property_set_factory = &property_set_factory_impl.IActivationFactory_iface;

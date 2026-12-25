/* WinRT Windows.Media.Core.AudioTrack and VideoTrack: the tracks of a MediaPlaybackItem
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

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(media);

enum track_event
{
    EVENT_OPEN_FAILED,
};

/* Windows has two classes that differ in the types of the encoding properties and of the support information only */
struct track
{
    IMediaTrack IMediaTrack_iface;
    IAudioTrack IAudioTrack_iface;
    IVideoTrack IVideoTrack_iface;
    LONG ref;

    BOOL video;
    HSTRING id, language, name;
    IMFMediaType *type;
    IWeakReference *item;
    struct handler_list handlers;

    SRWLOCK lock;
    HSTRING label;
};

static inline struct track *impl_from_IMediaTrack( IMediaTrack *iface )
{
    return CONTAINING_RECORD( iface, struct track, IMediaTrack_iface );
}

static HRESULT WINAPI track_QueryInterface( IMediaTrack *iface, REFIID iid, void **out )
{
    struct track *impl = impl_from_IMediaTrack( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IMediaTrack ))
        *out = &impl->IMediaTrack_iface;
    else if (!impl->video && IsEqualGUID( iid, &IID_IAudioTrack ))
        *out = &impl->IAudioTrack_iface;
    else if (impl->video && IsEqualGUID( iid, &IID_IVideoTrack ))
        *out = &impl->IVideoTrack_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IMediaTrack_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI track_AddRef( IMediaTrack *iface )
{
    return InterlockedIncrement( &impl_from_IMediaTrack( iface )->ref );
}

static ULONG WINAPI track_Release( IMediaTrack *iface )
{
    struct track *impl = impl_from_IMediaTrack( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        WindowsDeleteString( impl->id );
        WindowsDeleteString( impl->language );
        WindowsDeleteString( impl->name );
        WindowsDeleteString( impl->label );
        if (impl->type) IMFMediaType_Release( impl->type );
        if (impl->item) IWeakReference_Release( impl->item );
        handler_list_clear( &impl->handlers );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI track_GetIids( IMediaTrack *iface, ULONG *iid_count, IID **iids )
{
    if (!(*iids = CoTaskMemAlloc( 2 * sizeof(IID) ))) return E_OUTOFMEMORY;
    (*iids)[0] = IID_IMediaTrack;
    (*iids)[1] = impl_from_IMediaTrack( iface )->video ? IID_IVideoTrack : IID_IAudioTrack;
    *iid_count = 2;
    return S_OK;
}

static HRESULT WINAPI track_GetRuntimeClassName( IMediaTrack *iface, HSTRING *class_name )
{
    const WCHAR *name = impl_from_IMediaTrack( iface )->video ? RuntimeClass_Windows_Media_Core_VideoTrack : RuntimeClass_Windows_Media_Core_AudioTrack;
    return WindowsCreateString( name, wcslen( name ), class_name );
}

static HRESULT WINAPI track_GetTrustLevel( IMediaTrack *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI track_get_Id( IMediaTrack *iface, HSTRING *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return WindowsDuplicateString( impl_from_IMediaTrack( iface )->id, value );
}

static HRESULT WINAPI track_get_Language( IMediaTrack *iface, HSTRING *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return WindowsDuplicateString( impl_from_IMediaTrack( iface )->language, value );
}

static HRESULT WINAPI track_get_TrackKind( IMediaTrack *iface, MediaTrackKind *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl_from_IMediaTrack( iface )->video ? MediaTrackKind_Video : MediaTrackKind_Audio;
    return S_OK;
}

static HRESULT WINAPI track_put_Label( IMediaTrack *iface, HSTRING value )
{
    struct track *impl = impl_from_IMediaTrack( iface );
    HSTRING label, old;
    HRESULT hr;

    TRACE( "iface %p, value %s.\n", iface, debugstr_w( WindowsGetStringRawBuffer( value, NULL ) ) );
    if (FAILED(hr = WindowsDuplicateString( value, &label ))) return hr;
    AcquireSRWLockExclusive( &impl->lock );
    old = impl->label;
    impl->label = label;
    ReleaseSRWLockExclusive( &impl->lock );
    WindowsDeleteString( old );
    return S_OK;
}

static HRESULT WINAPI track_get_Label( IMediaTrack *iface, HSTRING *value )
{
    struct track *impl = impl_from_IMediaTrack( iface );
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );
    AcquireSRWLockShared( &impl->lock );
    hr = WindowsDuplicateString( impl->label, value );
    ReleaseSRWLockShared( &impl->lock );
    return hr;
}

static const struct IMediaTrackVtbl track_vtbl =
{
    track_QueryInterface,
    track_AddRef,
    track_Release,
    /* IInspectable methods */
    track_GetIids,
    track_GetRuntimeClassName,
    track_GetTrustLevel,
    /* IMediaTrack methods */
    track_get_Id,
    track_get_Language,
    track_get_TrackKind,
    track_put_Label,
    track_get_Label,
};

/* ---- what is known of a track's decoder: a track that is told of can be decoded ---- */

struct support
{
    IAudioTrackSupportInfo IAudioTrackSupportInfo_iface;
    IVideoTrackSupportInfo IVideoTrackSupportInfo_iface;
    BOOL video;
    LONG ref;
};

static inline struct support *impl_from_IAudioTrackSupportInfo( IAudioTrackSupportInfo *iface )
{
    return CONTAINING_RECORD( iface, struct support, IAudioTrackSupportInfo_iface );
}

static HRESULT WINAPI support_QueryInterface( IAudioTrackSupportInfo *iface, REFIID iid, void **out )
{
    struct support *impl = impl_from_IAudioTrackSupportInfo( iface );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IAgileObject ))
        *out = impl->video ? (void *)&impl->IVideoTrackSupportInfo_iface : (void *)&impl->IAudioTrackSupportInfo_iface;
    else if (!impl->video && IsEqualGUID( iid, &IID_IAudioTrackSupportInfo ))
        *out = &impl->IAudioTrackSupportInfo_iface;
    else if (impl->video && IsEqualGUID( iid, &IID_IVideoTrackSupportInfo ))
        *out = &impl->IVideoTrackSupportInfo_iface;
    else
    {
        *out = NULL;
        return E_NOINTERFACE;
    }
    IAudioTrackSupportInfo_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI support_AddRef( IAudioTrackSupportInfo *iface )
{
    return InterlockedIncrement( &impl_from_IAudioTrackSupportInfo( iface )->ref );
}

static ULONG WINAPI support_Release( IAudioTrackSupportInfo *iface )
{
    struct support *impl = impl_from_IAudioTrackSupportInfo( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    if (!ref) free( impl );
    return ref;
}

static HRESULT WINAPI support_GetIids( IAudioTrackSupportInfo *iface, ULONG *iid_count, IID **iids )
{
    if (!(*iids = CoTaskMemAlloc( sizeof(IID) ))) return E_OUTOFMEMORY;
    **iids = impl_from_IAudioTrackSupportInfo( iface )->video ? IID_IVideoTrackSupportInfo : IID_IAudioTrackSupportInfo;
    *iid_count = 1;
    return S_OK;
}

static HRESULT WINAPI support_GetRuntimeClassName( IAudioTrackSupportInfo *iface, HSTRING *class_name )
{
    const WCHAR *name = impl_from_IAudioTrackSupportInfo( iface )->video ? RuntimeClass_Windows_Media_Core_VideoTrackSupportInfo
                                                                         : RuntimeClass_Windows_Media_Core_AudioTrackSupportInfo;
    return WindowsCreateString( name, wcslen( name ), class_name );
}

static HRESULT WINAPI support_GetTrustLevel( IAudioTrackSupportInfo *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI support_get_DecoderStatus( IAudioTrackSupportInfo *iface, MediaDecoderStatus *value )
{
    *value = MediaDecoderStatus_FullySupported;
    return S_OK;
}

static HRESULT WINAPI support_get_Degradation( IAudioTrackSupportInfo *iface, AudioDecoderDegradation *value )
{
    *value = AudioDecoderDegradation_None;
    return S_OK;
}

static HRESULT WINAPI support_get_DegradationReason( IAudioTrackSupportInfo *iface, AudioDecoderDegradationReason *value )
{
    *value = AudioDecoderDegradationReason_None;
    return S_OK;
}

static HRESULT WINAPI support_get_MediaSourceStatus( IAudioTrackSupportInfo *iface, MediaSourceStatus *value )
{
    *value = MediaSourceStatus_FullySupported;
    return S_OK;
}

static const struct IAudioTrackSupportInfoVtbl support_vtbl =
{
    support_QueryInterface,
    support_AddRef,
    support_Release,
    /* IInspectable methods */
    support_GetIids,
    support_GetRuntimeClassName,
    support_GetTrustLevel,
    /* IAudioTrackSupportInfo methods */
    support_get_DecoderStatus,
    support_get_Degradation,
    support_get_DegradationReason,
    support_get_MediaSourceStatus,
};

DEFINE_IINSPECTABLE( video_support, IVideoTrackSupportInfo, struct support, IAudioTrackSupportInfo_iface )

static HRESULT WINAPI video_support_get_DecoderStatus( IVideoTrackSupportInfo *iface, MediaDecoderStatus *value )
{
    *value = MediaDecoderStatus_FullySupported;
    return S_OK;
}

static HRESULT WINAPI video_support_get_MediaSourceStatus( IVideoTrackSupportInfo *iface, MediaSourceStatus *value )
{
    *value = MediaSourceStatus_FullySupported;
    return S_OK;
}

static const struct IVideoTrackSupportInfoVtbl video_support_vtbl =
{
    video_support_QueryInterface,
    video_support_AddRef,
    video_support_Release,
    /* IInspectable methods */
    video_support_GetIids,
    video_support_GetRuntimeClassName,
    video_support_GetTrustLevel,
    /* IVideoTrackSupportInfo methods */
    video_support_get_DecoderStatus,
    video_support_get_MediaSourceStatus,
};

static struct support *support_create( BOOL video )
{
    struct support *impl;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return NULL;
    impl->IAudioTrackSupportInfo_iface.lpVtbl = &support_vtbl;
    impl->IVideoTrackSupportInfo_iface.lpVtbl = &video_support_vtbl;
    impl->video = video;
    impl->ref = 1;
    return impl;
}

/* ---- the encoding properties ---- */

static HRESULT get_subtype( IMFMediaType *type, HSTRING *value )
{
    static const struct { const GUID *guid; const WCHAR *name; } names[] =
    {
        { &MFAudioFormat_AAC, L"AAC" }, { &MFAudioFormat_ALAC, L"ALAC" }, { &MFAudioFormat_FLAC, L"FLAC" }, { &MFAudioFormat_Float, L"Float" },
        { &MFAudioFormat_MP3, L"MP3" }, { &MFAudioFormat_PCM, L"PCM" }, { &MFAudioFormat_WMAudioV8, L"WMA8" }, { &MFAudioFormat_WMAudioV9, L"WMA9" },
        { &MFVideoFormat_ARGB32, L"ARGB32" }, { &MFVideoFormat_RGB32, L"RGB32" }, { &MFVideoFormat_RGB24, L"RGB24" },
    };
    WCHAR text[40];
    unsigned int i;
    GUID subtype;
    HRESULT hr;

    if (FAILED(hr = IMFMediaType_GetGUID( type, &MF_MT_SUBTYPE, &subtype ))) return hr;
    for (i = 0; i < ARRAY_SIZE(names); i++)
        if (IsEqualGUID( &subtype, names[i].guid )) return WindowsCreateString( names[i].name, wcslen( names[i].name ), value );
    /* four characters, as those of videos have (H264) */
    for (i = 0; i < 4; i++)
    {
        text[i] = (subtype.Data1 >> (8 * i)) & 0xff;
        if (text[i] <= ' ' || text[i] > '~') break;
    }
    if (i == 4) return WindowsCreateString( text, 4, value );
    StringFromGUID2( &subtype, text, ARRAY_SIZE(text) );
    return WindowsCreateString( text, wcslen( text ), value );
}

static UINT32 get_uint32( IMFMediaType *type, const GUID *key )
{
    UINT32 value = 0;
    return SUCCEEDED(IMFMediaType_GetUINT32( type, key, &value )) ? value : 0;
}

static HRESULT create_properties( struct track *impl, IActivationFactory *factory, IInspectable **out )
{
    IMediaEncodingProperties *properties;
    IInspectable *object;
    HSTRING subtype;
    HRESULT hr;

    *out = NULL;
    if (FAILED(hr = IActivationFactory_ActivateInstance( factory, &object ))) return hr;
    if (SUCCEEDED(IInspectable_QueryInterface( object, &IID_IMediaEncodingProperties, (void **)&properties )))
    {
        if (SUCCEEDED(get_subtype( impl->type, &subtype )))
        {
            IMediaEncodingProperties_put_Subtype( properties, subtype );
            WindowsDeleteString( subtype );
        }
        IMediaEncodingProperties_Release( properties );
    }
    *out = object;
    return S_OK;
}

static HRESULT get_item( struct track *impl, IInspectable **value )
{
    return IWeakReference_Resolve( impl->item, &IID_IMediaPlaybackItem, value );
}

DEFINE_IINSPECTABLE( audio, IAudioTrack, struct track, IMediaTrack_iface )

static HRESULT WINAPI audio_add_OpenFailed( IAudioTrack *iface, ITypedEventHandler_AudioTrack_AudioTrackOpenFailedEventArgs *handler,
                                            EventRegistrationToken *token )
{
    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );
    return handler_list_add( &impl_from_IAudioTrack( iface )->handlers, EVENT_OPEN_FAILED, handler, token );
}

static HRESULT WINAPI audio_remove_OpenFailed( IAudioTrack *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return handler_list_remove( &impl_from_IAudioTrack( iface )->handlers, EVENT_OPEN_FAILED, token );
}

static HRESULT WINAPI audio_GetEncodingProperties( IAudioTrack *iface, IInspectable **value )
{
    struct track *impl = impl_from_IAudioTrack( iface );
    IAudioEncodingProperties *properties;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (FAILED(hr = create_properties( impl, audio_properties_factory, value ))) return hr;
    if (SUCCEEDED(hr = IInspectable_QueryInterface( *value, &IID_IAudioEncodingProperties, (void **)&properties )))
    {
        IAudioEncodingProperties_put_Bitrate( properties, get_uint32( impl->type, &MF_MT_AUDIO_AVG_BYTES_PER_SECOND ) * 8 );
        IAudioEncodingProperties_put_BitsPerSample( properties, get_uint32( impl->type, &MF_MT_AUDIO_BITS_PER_SAMPLE ) );
        IAudioEncodingProperties_put_ChannelCount( properties, get_uint32( impl->type, &MF_MT_AUDIO_NUM_CHANNELS ) );
        IAudioEncodingProperties_put_SampleRate( properties, get_uint32( impl->type, &MF_MT_AUDIO_SAMPLES_PER_SECOND ) );
        IAudioEncodingProperties_Release( properties );
    }
    return S_OK;
}

static HRESULT WINAPI audio_get_PlaybackItem( IAudioTrack *iface, IInspectable **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return get_item( impl_from_IAudioTrack( iface ), value );
}

static HRESULT WINAPI audio_get_Name( IAudioTrack *iface, HSTRING *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return WindowsDuplicateString( impl_from_IAudioTrack( iface )->name, value );
}

static HRESULT WINAPI audio_get_SupportInfo( IAudioTrack *iface, IAudioTrackSupportInfo **value )
{
    struct support *support;

    TRACE( "iface %p, value %p.\n", iface, value );
    *value = NULL;
    if (!(support = support_create( FALSE ))) return E_OUTOFMEMORY;
    *value = &support->IAudioTrackSupportInfo_iface;
    return S_OK;
}

static const struct IAudioTrackVtbl audio_vtbl =
{
    audio_QueryInterface,
    audio_AddRef,
    audio_Release,
    /* IInspectable methods */
    audio_GetIids,
    audio_GetRuntimeClassName,
    audio_GetTrustLevel,
    /* IAudioTrack methods */
    audio_add_OpenFailed,
    audio_remove_OpenFailed,
    audio_GetEncodingProperties,
    audio_get_PlaybackItem,
    audio_get_Name,
    audio_get_SupportInfo,
};

DEFINE_IINSPECTABLE( video, IVideoTrack, struct track, IMediaTrack_iface )

static HRESULT WINAPI video_add_OpenFailed( IVideoTrack *iface, ITypedEventHandler_VideoTrack_VideoTrackOpenFailedEventArgs *handler,
                                            EventRegistrationToken *token )
{
    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );
    return handler_list_add( &impl_from_IVideoTrack( iface )->handlers, EVENT_OPEN_FAILED, handler, token );
}

static HRESULT WINAPI video_remove_OpenFailed( IVideoTrack *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return handler_list_remove( &impl_from_IVideoTrack( iface )->handlers, EVENT_OPEN_FAILED, token );
}

static HRESULT WINAPI video_GetEncodingProperties( IVideoTrack *iface, IInspectable **value )
{
    struct track *impl = impl_from_IVideoTrack( iface );
    IVideoEncodingProperties *properties;
    IMediaRatio *ratio;
    UINT64 pair;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (FAILED(hr = create_properties( impl, video_properties_factory, value ))) return hr;
    if (SUCCEEDED(hr = IInspectable_QueryInterface( *value, &IID_IVideoEncodingProperties, (void **)&properties )))
    {
        IVideoEncodingProperties_put_Bitrate( properties, get_uint32( impl->type, &MF_MT_AVG_BITRATE ) );
        if (SUCCEEDED(IMFMediaType_GetUINT64( impl->type, &MF_MT_FRAME_SIZE, &pair )))
        {
            IVideoEncodingProperties_put_Width( properties, pair >> 32 );
            IVideoEncodingProperties_put_Height( properties, pair );
        }
        if (SUCCEEDED(IMFMediaType_GetUINT64( impl->type, &MF_MT_FRAME_RATE, &pair )) &&
            SUCCEEDED(IVideoEncodingProperties_get_FrameRate( properties, &ratio )))
        {
            IMediaRatio_put_Numerator( ratio, pair >> 32 );
            IMediaRatio_put_Denominator( ratio, pair );
            IMediaRatio_Release( ratio );
        }
        IVideoEncodingProperties_Release( properties );
    }
    return S_OK;
}

static HRESULT WINAPI video_get_PlaybackItem( IVideoTrack *iface, IInspectable **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return get_item( impl_from_IVideoTrack( iface ), value );
}

static HRESULT WINAPI video_get_Name( IVideoTrack *iface, HSTRING *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return WindowsDuplicateString( impl_from_IVideoTrack( iface )->name, value );
}

static HRESULT WINAPI video_get_SupportInfo( IVideoTrack *iface, IVideoTrackSupportInfo **value )
{
    struct support *support;

    TRACE( "iface %p, value %p.\n", iface, value );
    *value = NULL;
    if (!(support = support_create( TRUE ))) return E_OUTOFMEMORY;
    *value = &support->IVideoTrackSupportInfo_iface;
    return S_OK;
}

static const struct IVideoTrackVtbl video_vtbl =
{
    video_QueryInterface,
    video_AddRef,
    video_Release,
    /* IInspectable methods */
    video_GetIids,
    video_GetRuntimeClassName,
    video_GetTrustLevel,
    /* IVideoTrack methods */
    video_add_OpenFailed,
    video_remove_OpenFailed,
    video_GetEncodingProperties,
    video_get_PlaybackItem,
    video_get_Name,
    video_get_SupportInfo,
};

static void get_text( IMFStreamDescriptor *desc, const GUID *key, HSTRING *value )
{
    WCHAR *text;
    UINT32 len;

    if (FAILED(IMFStreamDescriptor_GetAllocatedString( desc, key, &text, &len ))) return;
    WindowsCreateString( text, len, value );
    CoTaskMemFree( text );
}

HRESULT media_track_create( IMFStreamDescriptor *desc, UINT32 index, IWeakReference *item, BOOL *video, IMediaTrack **out )
{
    IMFMediaTypeHandler *types;
    IMFMediaType *type = NULL;
    struct track *impl;
    WCHAR id[12];
    HRESULT hr;
    GUID major;

    *out = NULL;
    if (FAILED(hr = IMFStreamDescriptor_GetMediaTypeHandler( desc, &types ))) return hr;
    if (SUCCEEDED(hr = IMFMediaTypeHandler_GetMajorType( types, &major )))
    {
        if (IsEqualGUID( &major, &MFMediaType_Video )) *video = TRUE;
        else if (IsEqualGUID( &major, &MFMediaType_Audio )) *video = FALSE;
        else hr = MF_E_INVALIDMEDIATYPE;
    }
    if (SUCCEEDED(hr) && FAILED(IMFMediaTypeHandler_GetCurrentMediaType( types, &type ))) hr = IMFMediaTypeHandler_GetMediaTypeByIndex( types, 0, &type );
    IMFMediaTypeHandler_Release( types );
    if (FAILED(hr)) return hr;

    if (!(impl = calloc( 1, sizeof(*impl) )))
    {
        IMFMediaType_Release( type );
        return E_OUTOFMEMORY;
    }
    impl->IMediaTrack_iface.lpVtbl = &track_vtbl;
    impl->IAudioTrack_iface.lpVtbl = &audio_vtbl;
    impl->IVideoTrack_iface.lpVtbl = &video_vtbl;
    impl->ref = 1;
    impl->video = *video;
    impl->type = type;
    impl->item = item;
    IWeakReference_AddRef( item );
    InitializeSRWLock( &impl->lock );
    swprintf( id, ARRAY_SIZE(id), L"%u", index );
    WindowsCreateString( id, wcslen( id ), &impl->id );
    get_text( desc, &MF_SD_LANGUAGE, &impl->language );
    get_text( desc, &MF_SD_STREAM_NAME, &impl->name );
    WindowsDuplicateString( impl->name, &impl->label );
    *out = &impl->IMediaTrack_iface;
    return S_OK;
}

/* ---- a collection got another element ---- */

struct inserted_args
{
    IVectorChangedEventArgs IVectorChangedEventArgs_iface;
    LONG ref;
    UINT32 index;
};

static inline struct inserted_args *impl_from_IVectorChangedEventArgs( IVectorChangedEventArgs *iface )
{
    return CONTAINING_RECORD( iface, struct inserted_args, IVectorChangedEventArgs_iface );
}

static HRESULT WINAPI inserted_QueryInterface( IVectorChangedEventArgs *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IVectorChangedEventArgs ))
    {
        IVectorChangedEventArgs_AddRef( (*out = iface) );
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI inserted_AddRef( IVectorChangedEventArgs *iface )
{
    return InterlockedIncrement( &impl_from_IVectorChangedEventArgs( iface )->ref );
}

static ULONG WINAPI inserted_Release( IVectorChangedEventArgs *iface )
{
    struct inserted_args *impl = impl_from_IVectorChangedEventArgs( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    if (!ref) free( impl );
    return ref;
}

static HRESULT WINAPI inserted_GetIids( IVectorChangedEventArgs *iface, ULONG *iid_count, IID **iids )
{
    if (!(*iids = CoTaskMemAlloc( sizeof(IID) ))) return E_OUTOFMEMORY;
    **iids = IID_IVectorChangedEventArgs;
    *iid_count = 1;
    return S_OK;
}

static HRESULT WINAPI inserted_GetRuntimeClassName( IVectorChangedEventArgs *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.Foundation.Collections.IVectorChangedEventArgs";
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, class_name );
}

static HRESULT WINAPI inserted_GetTrustLevel( IVectorChangedEventArgs *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI inserted_get_CollectionChange( IVectorChangedEventArgs *iface, CollectionChange *value )
{
    *value = CollectionChange_ItemInserted;
    return S_OK;
}

static HRESULT WINAPI inserted_get_Index( IVectorChangedEventArgs *iface, UINT32 *value )
{
    *value = impl_from_IVectorChangedEventArgs( iface )->index;
    return S_OK;
}

static const struct IVectorChangedEventArgsVtbl inserted_vtbl =
{
    inserted_QueryInterface,
    inserted_AddRef,
    inserted_Release,
    /* IInspectable methods */
    inserted_GetIids,
    inserted_GetRuntimeClassName,
    inserted_GetTrustLevel,
    /* IVectorChangedEventArgs methods */
    inserted_get_CollectionChange,
    inserted_get_Index,
};

IVectorChangedEventArgs *inserted_args_create( UINT32 index )
{
    struct inserted_args *impl;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return NULL;
    impl->IVectorChangedEventArgs_iface.lpVtbl = &inserted_vtbl;
    impl->ref = 1;
    impl->index = index;
    return &impl->IVectorChangedEventArgs_iface;
}

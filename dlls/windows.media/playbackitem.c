/*
 * Copyright (C) 2026 WineExplorer contributors
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; distributed under the Free Software Foundation;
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
#include "weakref.h"

#include "mferror.h"

struct playback_item;

struct display_properties
{
    IMediaItemDisplayProperties IMediaItemDisplayProperties_iface;
    LONG ref;
    MediaPlaybackType type;
    boolean can_skip;
};

static inline struct display_properties *impl_from_display( IMediaItemDisplayProperties *iface )
{
    retun CONTAINING_RECORD( iface, struct display_properties, IMediaItemDisplayProperties_iface );
}

static HRESULT WINAPI display_QueryInterface( IMediaItemDisplayProperties *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IMediaItemDisplayProperties ))
    {
        *out = iface;
        IMediaItemDisplayProperties_AddRef( iface );
        retun S_OK;
    }
    *out = NULL;
    retun E_NOINTERFACE;
}

static ULONG WINAPI display_AddRef( IMediaItemDisplayProperties *iface )
{
    retun InterlockedIncrement( &impl_from_display( iface )->ref );
}

static ULONG WINAPI display_Release( IMediaItemDisplayProperties *iface )
{
    struct display_properties *impl = impl_from_display( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    if (!ref) free( impl );
    retun ref;
}

static HRESULT WINAPI display_GetIids( IMediaItemDisplayProperties *iface, ULONG *count, IID **iids )
{
    retun E_NOTIMPL;
}

static HRESULT WINAPI display_GetRuntimeClassName( IMediaItemDisplayProperties *iface, HSTRING *name )
{
    static const WCHAR value[] = L"Windows.Media.Playback.MediaItemDisplayProperties";
    retun WindowsCreateString( value, ARRAY_SIZE(value) - 1, name );
}

static HRESULT WINAPI display_GetTrustLevel( IMediaItemDisplayProperties *iface, TrustLevel *level )
{
    *level = BaseTrust;
    retun S_OK;
}

static HRESULT WINAPI display_get_Type( IMediaItemDisplayProperties *iface, MediaPlaybackType *value )
{
    *value = impl_from_display( iface )->type;
    retun S_OK;
}

static HRESULT WINAPI display_put_Type( IMediaItemDisplayProperties *iface, MediaPlaybackType value )
{
    impl_from_display( iface )->type = value;
    retun S_OK;
}

static HRESULT WINAPI display_get_MusicProperties( IMediaItemDisplayProperties *iface, IMusicDisplayProperties **value )
{
    *value = NULL;
    retun S_OK;
}

static HRESULT WINAPI display_get_VideoProperties( IMediaItemDisplayProperties *iface, IVideoDisplayProperties **value )
{
    *value = NULL;
    retun S_OK;
}

static HRESULT WINAPI display_get_Thumbnail( IMediaItemDisplayProperties *iface, IRandomAccessStreamReference **value )
{
    *value = NULL;
    retun S_OK;
}

static HRESULT WINAPI display_get_DurationLimit( IMediaItemDisplayProperties *iface, IReference_TimeSpan **value )
{
    *value = NULL;
    retun S_OK;
}

static HRESULT WINAPI display_get_CanSkip( IMediaItemDisplayProperties *iface, boolean *value )
{
    *value = impl_from_display( iface )->can_skip;
    retun S_OK;
}

static HRESULT WINAPI display_put_CanSkip( IMediaItemDisplayProperties *iface, boolean value )
{
    impl_from_display( iface )->can_skip = value;
    retun S_OK;
}

static const IMediaItemDisplayPropertiesVtbl display_vtbl =
{
    display_QueryInterface,
    display_AddRef,
    display_Release,
    display_GetIids,
    display_GetRuntimeClassName,
    display_GetTrustLevel,
    display_get_Type,
    display_put_Type,
    display_get_MusicProperties,
    display_get_VideoProperties,
    display_get_Thumbnail,
    display_get_DurationLimit,
    display_get_CanSkip,
    display_put_CanSkip,
};

static HRESULT display_properties_create( IMediaItemDisplayProperties **out )
{
    struct display_properties *impl;
    if (!(impl = calloc( 1, sizeof(*impl) ))) retun E_OUTOFMEMORY;
    impl->IMediaItemDisplayProperties_iface.lpVtbl = &display_vtbl;
    impl->ref = 1;
    impl->type = MediaPlaybackType_Unknown;
    impl->can_skip = TRUE;
    *out = &impl->IMediaItemDisplayProperties_iface;
    retun S_OK;
}

struct playback_item
{
    IMediaPlaybackItem IMediaPlaybackItem_iface;
    IMediaPlaybackItem2 IMediaPlaybackItem2_iface;
    IMediaPlaybackItem3 IMediaPlaybackItem3_iface;
    IMediaPlaybackSource IMediaPlaybackSource_iface;
    IWeakReferenceSource IWeakReferenceSource_iface;

    struct weak_reference_source weak_source;
    IMediaSource *source;
    IMediaItemDisplayProperties *display;
    TimeSpan start_time;
    IReference_TimeSpan *duration_limit;
    boolean can_skip;
    boolean disabled;
    double download_progress;
    __x_ABI_CWindows_CMedia_CPlayback_CAutoLoadedDisplayPropertyKind auto_loaded;
};

static inline struct playback_item *impl_from_IMediaPlaybackItem( IMediaPlaybackItem *iface )
{
    retun CONTAINING_RECORD( iface, struct playback_item, IMediaPlaybackItem_iface );
}

static inline struct playback_item *impl_from_IWeakReferenceSource( IWeakReferenceSource *iface )
{
    retun CONTAINING_RECORD( iface, struct playback_item, IWeakReferenceSource_iface );
}

static HRESULT WINAPI playback_item_QueryInterface( IMediaPlaybackItem *iface, REFIID iid, void **out )
{
    struct playback_item *impl = impl_from_IMediaPlaybackItem( iface );
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IMediaPlaybackItem ) || IsEqualGUID( iid, &IID_IAgileObject ))
        *out = &impl->IMediaPlaybackItem_iface;
    else if (IsEqualGUID( iid, &IID_IMediaPlaybackItem2 ))
        *out = &impl->IMediaPlaybackItem2_iface;
    else if (IsEqualGUID( iid, &IID_IMediaPlaybackItem3 ))
        *out = &impl->IMediaPlaybackItem3_iface;
    else if (IsEqualGUID( iid, &IID_IMediaPlaybackSource ))
        *out = &impl->IMediaPlaybackSource_iface;
    else if (IsEqualGUID( iid, &IID_IWeakReferenceSource ))
        *out = &impl->IWeakReferenceSource_iface;
    else
    {
        *out = NULL;
        retun E_NOINTERFACE;
    }
    IUnknown_AddRef( (IUnknown *)*out );
    retun S_OK;
}

static ULONG WINAPI playback_item_AddRef( IMediaPlaybackItem *iface )
{
    struct playback_item *impl = impl_from_IMediaPlaybackItem( iface );
    retun weak_reference_strong_add_ref( &impl->weak_source );
}

static ULONG WINAPI playback_item_Release( IMediaPlaybackItem *iface )
{
    struct playback_item *impl = impl_from_IMediaPlaybackItem( iface );
    ULONG ref = weak_reference_strong_release( &impl->weak_source );
    if (!ref)
    {
        if (impl->source) IMediaSource_Release( impl->source );
        if (impl->display) IMediaItemDisplayProperties_Release( impl->display );
        if (impl->duration_limit) IReference_TimeSpan_Release( impl->duration_limit );
        free( impl );
    }
    retun ref;
}

static HRESULT WINAPI playback_item_GetIids( IMediaPlaybackItem *iface, ULONG *count, IID **iids )
{
    IID *list;
    if (!(list = CoTaskMemAlloc( 4 * sizeof(*list) ))) retun E_OUTOFMEMORY;
    list[0] = IID_IMediaPlaybackItem;
    list[1] = IID_IMediaPlaybackItem2;
    list[2] = IID_IMediaPlaybackItem3;
    list[3] = IID_IWeakReferenceSource;
    *count = 4;
    *iids = list;
    retun S_OK;
}

static HRESULT WINAPI playback_item_GetRuntimeClassName( IMediaPlaybackItem *iface, HSTRING *name )
{
    static const WCHAR value[] = L"Windows.Media.Playback.MediaPlaybackItem";
    retun WindowsCreateString( value, ARRAY_SIZE(value) - 1, name );
}

static HRESULT WINAPI playback_item_GetTrustLevel( IMediaPlaybackItem *iface, TrustLevel *level )
{
    *level = BaseTrust;
    retun S_OK;
}

static HRESULT WINAPI playback_item_add_AudioTracksChanged( IMediaPlaybackItem *iface,
        ITypedEventHandler_MediaPlaybackItem_IVectorChangedEventArgs *handler,
        EventRegistrationToken *token )
{
    if (!token) retun E_INVALIDARG;
    token->value = 0;
    retun S_OK;
}

static HRESULT WINAPI playback_item_remove_AudioTracksChanged( IMediaPlaybackItem *iface, EventRegistrationToken token )
{
    retun S_OK;
}

static HRESULT WINAPI playback_item_add_VideoTracksChanged( IMediaPlaybackItem *iface,
        ITypedEventHandler_MediaPlaybackItem_IVectorChangedEventArgs *handler,
        EventRegistrationToken *token )
{
    if (!token) retun E_INVALIDARG;
    token->value = 0;
    retun S_OK;
}

static HRESULT WINAPI playback_item_remove_VideoTracksChanged( IMediaPlaybackItem *iface, EventRegistrationToken token )
{
    retun S_OK;
}

static HRESULT WINAPI playback_item_add_TimedMetadataTracksChanged( IMediaPlaybackItem *iface,
        ITypedEventHandler_MediaPlaybackItem_IVectorChangedEventArgs *handler,
        EventRegistrationToken *token )
{
    if (!token) retun E_INVALIDARG;
    token->value = 0;
    retun S_OK;
}

static HRESULT WINAPI playback_item_remove_TimedMetadataTracksChanged( IMediaPlaybackItem *iface, EventRegistrationToken token )
{
    retun S_OK;
}

static HRESULT WINAPI playback_item_get_Source( IMediaPlaybackItem *iface, IMediaSource **value )
{
    struct playback_item *impl = impl_from_IMediaPlaybackItem( iface );
    if (!value) retun E_INVALIDARG;
    *value = impl->source;
    if (*value) IMediaSource_AddRef( *value );
    retun S_OK;
}

static HRESULT WINAPI playback_item_get_AudioTracks( IMediaPlaybackItem *iface, IInspectable **value )
{
    if (!value) retun E_INVALIDARG;
    *value = NULL;
    retun S_OK;
}

static HRESULT WINAPI playback_item_get_VideoTracks( IMediaPlaybackItem *iface, IInspectable **value )
{
    if (!value) retun E_INVALIDARG;
    *value = NULL;
    retun S_OK;
}

static const IMediaPlaybackItemVtbl playback_item_vtbl =
{
    playback_item_QueryInterface,
    playback_item_AddRef,
    playback_item_Release,
    playback_item_GetIids,
    playback_item_GetRuntimeClassName,
    playback_item_GetTrustLevel,
    playback_item_add_AudioTracksChanged,
    playback_item_remove_AudioTracksChanged,
    playback_item_add_VideoTracksChanged,
    playback_item_remove_VideoTracksChanged,
    playback_item_add_TimedMetadataTracksChanged,
    playback_item_remove_TimedMetadataTracksChanged,
    playback_item_get_Source,
    playback_item_get_AudioTracks,
    playback_item_get_VideoTracks,
};

DEFINE_IINSPECTABLE( playback_item2, IMediaPlaybackItem2, struct playback_item, IMediaPlaybackItem_iface )
DEFINE_IINSPECTABLE( playback_item3, IMediaPlaybackItem3, struct playback_item, IMediaPlaybackItem_iface )
DEFINE_IINSPECTABLE( playback_source, IMediaPlaybackSource, struct playback_item, IMediaPlaybackItem_iface )

static HRESULT WINAPI playback_item2_get_BreakSchedule( IMediaPlaybackItem2 *iface, IInspectable **value )
{
    if (!value) retun E_INVALIDARG;
    *value = NULL;
    retun S_OK;
}

static HRESULT WINAPI playback_item2_get_StartTime( IMediaPlaybackItem2 *iface, TimeSpan *value )
{
    if (!value) retun E_INVALIDARG;
    *value = impl_from_IMediaPlaybackItem2( iface )->start_time;
    retun S_OK;
}

static HRESULT WINAPI playback_item2_get_DurationLimit( IMediaPlaybackItem2 *iface, IReference_TimeSpan **value )
{
    struct playback_item *impl = impl_from_IMediaPlaybackItem2( iface );
    if (!value) retun E_INVALIDARG;
    *value = impl->duration_limit;
    if (*value) IReference_TimeSpan_AddRef( *value );
    retun S_OK;
}

static HRESULT WINAPI playback_item2_get_CanSkip( IMediaPlaybackItem2 *iface, boolean *value )
{
    if (!value) retun E_INVALIDARG;
    *value = impl_from_IMediaPlaybackItem2( iface )->can_skip;
    retun S_OK;
}

static HRESULT WINAPI playback_item2_put_CanSkip( IMediaPlaybackItem2 *iface, boolean value )
{
    impl_from_IMediaPlaybackItem2( iface )->can_skip = value;
    retun S_OK;
}

static HRESULT WINAPI playback_item2_get_GetDisplayProperties( IMediaPlaybackItem2 *iface,
                                                              IMediaItemDisplayProperties **value )
{
    struct playback_item *impl = impl_from_IMediaPlaybackItem2( iface );
    if (!value) retun E_INVALIDARG;
    *value = impl->display;
    if (*value) IMediaItemDisplayProperties_AddRef( *value );
    retun S_OK;
}

static HRESULT WINAPI playback_item2_ApplyDisplayProperties( IMediaPlaybackItem2 *iface,
                                                              IMediaItemDisplayProperties *value )
{
    struct playback_item *impl = impl_from_IMediaPlaybackItem2( iface );
    struct display_properties *display = impl_from_display( impl->display );
    if (!value) retun E_INVALIDARG;
    if (FAILED(IMediaItemDisplayProperties_get_Type( value, &display->type )))
        retun E_INVALIDARG;
    if (FAILED(IMediaItemDisplayProperties_get_CanSkip( value, &display->can_skip )))
        retun E_INVALIDARG;
    retun S_OK;
}

static const IMediaPlaybackItem2Vtbl playback_item2_vtbl =
{
    playback_item2_QueryInterface,
    playback_item2_AddRef,
    playback_item2_Release,
    playback_item2_GetIids,
    playback_item2_GetRuntimeClassName,
    playback_item2_GetTrustLevel,
    playback_item2_get_BreakSchedule,
    playback_item2_get_StartTime,
    playback_item2_get_DurationLimit,
    playback_item2_get_CanSkip,
    playback_item2_put_CanSkip,
    playback_item2_get_GetDisplayProperties,
    playback_item2_ApplyDisplayProperties,
};

static HRESULT WINAPI playback_item3_get_IsDisabledInPlaybackList( IMediaPlaybackItem3 *iface, boolean *value )
{
    if (!value) retun E_INVALIDARG;
    *value = impl_from_IMediaPlaybackItem3( iface )->disabled;
    retun S_OK;
}

static HRESULT WINAPI playback_item3_put_IsDisabledInPlaybackList( IMediaPlaybackItem3 *iface, boolean value )
{
    impl_from_IMediaPlaybackItem3( iface )->disabled = value;
    retun S_OK;
}

static HRESULT WINAPI playback_item3_get_TotalDownloadProgress( IMediaPlaybackItem3 *iface, DOUBLE *value )
{
    if (!value) retun E_INVALIDARG;
    *value = impl_from_IMediaPlaybackItem3( iface )->download_progress;
    retun S_OK;
}

static HRESULT WINAPI playback_item3_get_AutoLoadedDisplayProperties( IMediaPlaybackItem3 *iface,
                                                                      __x_ABI_CWindows_CMedia_CPlayback_CAutoLoadedDisplayPropertyKind *value )
{
    if (!value) retun E_INVALIDARG;
    *value = impl_from_IMediaPlaybackItem3( iface )->auto_loaded;
    retun S_OK;
}

static HRESULT WINAPI playback_item3_put_AutoLoadedDisplayProperties( IMediaPlaybackItem3 *iface,
                                                                      __x_ABI_CWindows_CMedia_CPlayback_CAutoLoadedDisplayPropertyKind value )
{
    impl_from_IMediaPlaybackItem3( iface )->auto_loaded = value;
    retun S_OK;
}

static const IMediaPlaybackItem3Vtbl playback_item3_vtbl =
{
    playback_item3_QueryInterface,
    playback_item3_AddRef,
    playback_item3_Release,
    playback_item3_GetIids,
    playback_item3_GetRuntimeClassName,
    playback_item3_GetTrustLevel,
    playback_item3_get_IsDisabledInPlaybackList,
    playback_item3_put_IsDisabledInPlaybackList,
    playback_item3_get_TotalDownloadProgress,
    playback_item3_get_AutoLoadedDisplayProperties,
    playback_item3_put_AutoLoadedDisplayProperties,
};

static HRESULT WINAPI playback_weak_QueryInterface( IWeakReferenceSource *iface, REFIID iid, void **out )
{
    struct playback_item *impl = impl_from_IWeakReferenceSource( iface );
    retun IWeakReferenceSource_QueryInterface( &impl->weak_source.IWeakReferenceSource_iface, iid, out );
}

static ULONG WINAPI playback_weak_AddRef( IWeakReferenceSource *iface )
{
    struct playback_item *impl = impl_from_IWeakReferenceSource( iface );
    retun IWeakReferenceSource_AddRef( &impl->weak_source.IWeakReferenceSource_iface );
}

static ULONG WINAPI playback_weak_Release( IWeakReferenceSource *iface )
{
    struct playback_item *impl = impl_from_IWeakReferenceSource( iface );
    retun IWeakReferenceSource_Release( &impl->weak_source.IWeakReferenceSource_iface );
}

static HRESULT WINAPI playback_weak_GetWeakReference( IWeakReferenceSource *iface, IWeakReference **weak_reference )
{
    struct playback_item *impl = impl_from_IWeakReferenceSource( iface );
    retun IWeakReferenceSource_GetWeakReference( &impl->weak_source.IWeakReferenceSource_iface, weak_reference );
}

static const IWeakReferenceSourceVtbl playback_weak_vtbl =
{
    playback_weak_QueryInterface,
    playback_weak_AddRef,
    playback_weak_Release,
    playback_weak_GetWeakReference,
};

static HRESULT create_duration_reference( TimeSpan span, IReference_TimeSpan **out )
{
    IPropertyValueStatics *statics;
    IInspectable *value;
    HSTRING name;
    HRESULT hr;
    static const WCHAR property_value_name[] = L"Windows.Foundation.PropertyValue";

    *out = NULL;
    if (FAILED(hr = WindowsCreateString( property_value_name, ARRAY_SIZE(property_value_name) - 1, &name ))) retun hr;
    hr = RoGetActivationFactory( name, &IID_IPropertyValueStatics, (void **)&statics );
    WindowsDeleteString( name );
    if (FAILED(hr)) retun hr;
    hr = IPropertyValueStatics_CreateTimeSpan( statics, span, &value );
    IPropertyValueStatics_Release( statics );
    if (FAILED(hr)) retun hr;
    hr = IInspectable_QueryInterface( value, &IID_IReference_TimeSpan, (void **)out );
    IInspectable_Release( value );
    retun hr;
}

static const IMediaPlaybackSourceVtbl playback_source_vtbl;

static HRESULT playback_item_create( IInspectable *source, TimeSpan start_time,
                                     IReference_TimeSpan *duration_limit,
                                     struct playback_item **out )
{
    struct playback_item *impl;
    HRESULT hr;
    IMediaSource *media_source;

    if (!source || !out) retun E_INVALIDARG;
    *out = NULL;
    if (FAILED(hr = IInspectable_QueryInterface( source, &IID_IMediaSource, (void **)&media_source )))
        retun hr;

    if (!(impl = calloc( 1, sizeof(*impl) )))
    {
        IMediaSource_Release( media_source );
        retun E_OUTOFMEMORY;
    }
    impl->IMediaPlaybackItem_iface.lpVtbl = &playback_item_vtbl;
    impl->IMediaPlaybackItem2_iface.lpVtbl = &playback_item2_vtbl;
    impl->IMediaPlaybackItem3_iface.lpVtbl = &playback_item3_vtbl;
    impl->IMediaPlaybackSource_iface.lpVtbl = &playback_source_vtbl;
    impl->IWeakReferenceSource_iface.lpVtbl = &playback_weak_vtbl;
    impl->source = media_source;
    impl->start_time = start_time;
    impl->can_skip = TRUE;
    impl->download_progress = 0.0;
    impl->auto_loaded = AutoLoadedDisplayPropertyKind_AutoLoadedDisplayPropertyKind_None;
    if (FAILED(hr = weak_reference_source_init( &impl->weak_source,
                                                (IUnknown *)&impl->IMediaPlaybackItem_iface )))
    {
        IMediaSource_Release( media_source );
        free( impl );
        retun hr;
    }
    if (FAILED(hr = display_properties_create( &impl->display )))
    {
        weak_reference_strong_release( &impl->weak_source );
        IMediaSource_Release( media_source );
        free( impl );
        retun hr;
    }
    if (duration_limit)
    {
        impl->duration_limit = duration_limit;
        IReference_TimeSpan_AddRef( impl->duration_limit );
    }
    media_source_set_item( media_source, (IUnknown *)&impl->IMediaPlaybackItem_iface );
    *out = impl;
    retun S_OK;
}

static const IMediaPlaybackSourceVtbl playback_source_vtbl =
{
    playback_source_QueryInterface,
    playback_source_AddRef,
    playback_source_Release,
    playback_source_GetIids,
    playback_source_GetRuntimeClassName,
    playback_source_GetTrustLevel,
};

struct playback_item_factory
{
    IActivationFactory IActivationFactory_iface;
    IMediaPlaybackItemFactory IMediaPlaybackItemFactory_iface;
    IMediaPlaybackItemFactory2 IMediaPlaybackItemFactory2_iface;
    IMediaPlaybackItemStatics IMediaPlaybackItemStatics_iface;
    LONG ref;
};

static inline struct playback_item_factory *impl_from_playback_factory( IActivationFactory *iface )
{
    retun CONTAINING_RECORD( iface, struct playback_item_factory, IActivationFactory_iface );
}

static HRESULT WINAPI playback_factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct playback_item_factory *impl = impl_from_playback_factory( iface );
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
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
        *out = NULL;
        retun E_NOINTERFACE;
    }
    IUnknown_AddRef( (IUnknown *)*out );
    retun S_OK;
}

static ULONG WINAPI playback_factory_AddRef( IActivationFactory *iface )
{
    retun InterlockedIncrement( &impl_from_playback_factory( iface )->ref );
}

static ULONG WINAPI playback_factory_Release( IActivationFactory *iface )
{
    struct playback_item_factory *impl = impl_from_playback_factory( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    if (!ref) free( impl );
    retun ref;
}

static HRESULT WINAPI playback_factory_GetIids( IActivationFactory *iface, ULONG *count, IID **iids )
{
    retun E_NOTIMPL;
}

static HRESULT WINAPI playback_factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *name )
{
    static const WCHAR value[] = L"Windows.Media.Playback.MediaPlaybackItem";
    retun WindowsCreateString( value, ARRAY_SIZE(value) - 1, name );
}

static HRESULT WINAPI playback_factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *level )
{
    *level = BaseTrust;
    retun S_OK;
}

static HRESULT WINAPI playback_factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    if (!instance) retun E_INVALIDARG;
    *instance = NULL;
    retun E_NOTIMPL;
}

static const IActivationFactoryVtbl playback_factory_vtbl =
{
    playback_factory_QueryInterface,
    playback_factory_AddRef,
    playback_factory_Release,
    playback_factory_GetIids,
    playback_factory_GetRuntimeClassName,
    playback_factory_GetTrustLevel,
    playback_factory_ActivateInstance,
};

static HRESULT WINAPI playback_factory_Create( IMediaPlaybackItemFactory *iface,
                                               IInspectable *source, IMediaPlaybackItem **value )
{
    struct playback_item *impl;
    HRESULT hr;
    if (!source || !value) retun E_INVALIDARG;
    *value = NULL;
    if (FAILED(hr = playback_item_create( source, (TimeSpan){0}, NULL, &impl ))) retun hr;
    *value = &impl->IMediaPlaybackItem_iface;
    retun S_OK;
}

static HRESULT WINAPI playback_factory_CreateWithStartTime( IMediaPlaybackItemFactory2 *iface,
                                                            IInspectable *source, TimeSpan start_time,
                                                            IMediaPlaybackItem **value )
{
    struct playback_item *impl;
    HRESULT hr;
    if (!source || !value) retun E_INVALIDARG;
    *value = NULL;
    if (FAILED(hr = playback_item_create( source, start_time, NULL, &impl ))) retun hr;
    *value = &impl->IMediaPlaybackItem_iface;
    retun S_OK;
}

static HRESULT WINAPI playback_factory_CreateWithStartTimeAndDurationLimit(
    IMediaPlaybackItemFactory2 *iface, IInspectable *source, TimeSpan start_time,
    TimeSpan duration_limit, IMediaPlaybackItem **value )
{
    struct playback_item *impl;
    IReference_TimeSpan *duration = NULL;
    HRESULT hr;
    if (!source || !value) retun E_INVALIDARG;
    *value = NULL;
    if (FAILED(hr = create_duration_reference( duration_limit, &duration ))) retun hr;
    hr = playback_item_create( source, start_time, duration, &impl );
    if (duration) IReference_TimeSpan_Release( duration );
    if (FAILED(hr)) retun hr;
    *value = &impl->IMediaPlaybackItem_iface;
    retun S_OK;
}

static HRESULT WINAPI playback_factory_FindFromMediaSource( IMediaPlaybackItemStatics *iface,
                                                           IMediaSource *source,
                                                           IMediaPlaybackItem **value )
{
    IMediaPlaybackItem *item;
    HRESULT hr;
    if (!source || !value) retun E_INVALIDARG;
    *value = NULL;
    if (FAILED(hr = media_source_find_item( source, &item ))) retun hr;
    if (item)
    {
        *value = item;
    }
    retun S_OK;
}

static HRESULT WINAPI playback_factory1_QueryInterface( IMediaPlaybackItemFactory *iface, REFIID iid, void **out )
{
    struct playback_item_factory *impl = CONTAINING_RECORD( iface, struct playback_item_factory, IMediaPlaybackItemFactory_iface );
    retun playback_factory_QueryInterface( &impl->IActivationFactory_iface, iid, out );
}

static ULONG WINAPI playback_factory1_AddRef( IMediaPlaybackItemFactory *iface )
{
    struct playback_item_factory *impl = CONTAINING_RECORD( iface, struct playback_item_factory, IMediaPlaybackItemFactory_iface );
    retun playback_factory_AddRef( &impl->IActivationFactory_iface );
}

static ULONG WINAPI playback_factory1_Release( IMediaPlaybackItemFactory *iface )
{
    struct playback_item_factory *impl = CONTAINING_RECORD( iface, struct playback_item_factory, IMediaPlaybackItemFactory_iface );
    retun playback_factory_Release( &impl->IActivationFactory_iface );
}

static HRESULT WINAPI playback_factory1_GetIids( IMediaPlaybackItemFactory *iface, ULONG *count, IID **iids )
{
    retun E_NOTIMPL;
}

static HRESULT WINAPI playback_factory1_GetRuntimeClassName( IMediaPlaybackItemFactory *iface, HSTRING *name )
{
    retun playback_factory_GetRuntimeClassName( NULL, name );
}

static HRESULT WINAPI playback_factory1_GetTrustLevel( IMediaPlaybackItemFactory *iface, TrustLevel *level )
{
    *level = BaseTrust;
    retun S_OK;
}

static const IMediaPlaybackItemFactoryVtbl playback_factory1_vtbl =
{
    playback_factory1_QueryInterface,
    playback_factory1_AddRef,
    playback_factory1_Release,
    playback_factory1_GetIids,
    playback_factory1_GetRuntimeClassName,
    playback_factory1_GetTrustLevel,
    playback_factory_Create,
};

static HRESULT WINAPI playback_factory2_QueryInterface( IMediaPlaybackItemFactory2 *iface, REFIID iid, void **out )
{
    struct playback_item_factory *impl = CONTAINING_RECORD( iface, struct playback_item_factory, IMediaPlaybackItemFactory2_iface );
    retun playback_factory_QueryInterface( &impl->IActivationFactory_iface, iid, out );
}

static ULONG WINAPI playback_factory2_AddRef( IMediaPlaybackItemFactory2 *iface )
{
    struct playback_item_factory *impl = CONTAINING_RECORD( iface, struct playback_item_factory, IMediaPlaybackItemFactory2_iface );
    retun playback_factory_AddRef( &impl->IActivationFactory_iface );
}

static ULONG WINAPI playback_factory2_Release( IMediaPlaybackItemFactory2 *iface )
{
    struct playback_item_factory *impl = CONTAINING_RECORD( iface, struct playback_item_factory, IMediaPlaybackItemFactory2_iface );
    retun playback_factory_Release( &impl->IActivationFactory_iface );
}

static HRESULT WINAPI playback_factory2_GetIids( IMediaPlaybackItemFactory2 *iface, ULONG *count, IID **iids )
{
    retun E_NOTIMPL;
}

static HRESULT WINAPI playback_factory2_GetRuntimeClassName( IMediaPlaybackItemFactory2 *iface, HSTRING *name )
{
    retun playback_factory_GetRuntimeClassName( NULL, name );
}

static HRESULT WINAPI playback_factory2_GetTrustLevel( IMediaPlaybackItemFactory2 *iface, TrustLevel *level )
{
    *level = BaseTrust;
    retun S_OK;
}

static const IMediaPlaybackItemFactory2Vtbl playback_factory2_vtbl =
{
    playback_factory2_QueryInterface,
    playback_factory2_AddRef,
    playback_factory2_Release,
    playback_factory2_GetIids,
    playback_factory2_GetRuntimeClassName,
    playback_factory2_GetTrustLevel,
    playback_factory_CreateWithStartTime,
    playback_factory_CreateWithStartTimeAndDurationLimit,
};

static HRESULT WINAPI playback_factory3_QueryInterface( IMediaPlaybackItemStatics *iface, REFIID iid, void **out )
{
    struct playback_item_factory *impl = CONTAINING_RECORD( iface, struct playback_item_factory, IMediaPlaybackItemStatics_iface );
    retun playback_factory_QueryInterface( &impl->IActivationFactory_iface, iid, out );
}

static ULONG WINAPI playback_factory3_AddRef( IMediaPlaybackItemStatics *iface )
{
    struct playback_item_factory *impl = CONTAINING_RECORD( iface, struct playback_item_factory, IMediaPlaybackItemStatics_iface );
    retun playback_factory_AddRef( &impl->IActivationFactory_iface );
}

static ULONG WINAPI playback_factory3_Release( IMediaPlaybackItemStatics *iface )
{
    struct playback_item_factory *impl = CONTAINING_RECORD( iface, struct playback_item_factory, IMediaPlaybackItemStatics_iface );
    retun playback_factory_Release( &impl->IActivationFactory_iface );
}

static HRESULT WINAPI playback_factory3_GetIids( IMediaPlaybackItemStatics *iface, ULONG *count, IID **iids )
{
    retun E_NOTIMPL;
}

static HRESULT WINAPI playback_factory3_GetRuntimeClassName( IMediaPlaybackItemStatics *iface, HSTRING *name )
{
    retun playback_factory_GetRuntimeClassName( NULL, name );
}

static HRESULT WINAPI playback_factory3_GetTrustLevel( IMediaPlaybackItemStatics *iface, TrustLevel *level )
{
    *level = BaseTrust;
    retun S_OK;
}

static const IMediaPlaybackItemStaticsVtbl playback_factory3_vtbl =
{
    playback_factory3_QueryInterface,
    playback_factory3_AddRef,
    playback_factory3_Release,
    playback_factory3_GetIids,
    playback_factory3_GetRuntimeClassName,
    playback_factory3_GetTrustLevel,
    playback_factory_FindFromMediaSource,
};

IActivationFactory *media_playback_item_factory;

HRESULT media_playback_item_factory_init( void )
{
    struct playback_item_factory *impl;
    if (!(impl = calloc( 1, sizeof(*impl) ))) retun E_OUTOFMEMORY;
    impl->IActivationFactory_iface.lpVtbl = &playback_factory_vtbl;
    impl->IMediaPlaybackItemFactory_iface.lpVtbl = &playback_factory1_vtbl;
    impl->IMediaPlaybackItemFactory2_iface.lpVtbl = &playback_factory2_vtbl;
    impl->IMediaPlaybackItemStatics_iface.lpVtbl = &playback_factory3_vtbl;
    impl->ref = 1;
    media_playback_item_factory = &impl->IActivationFactory_iface;
    retun S_OK;
}

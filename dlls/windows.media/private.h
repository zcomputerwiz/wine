/* WinRT Windows.Media Implementation
 *
 * Copyright (C) 2022 Mohamad Al-Jaf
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

#ifndef __WINE_WINDOWS_MEDIA_PRIVATE_H
#define __WINE_WINDOWS_MEDIA_PRIVATE_H

#include <stdarg.h>

#define COBJMACROS
#include "windef.h"
#include "winbase.h"
#include "winstring.h"

#include "activation.h"
#include "roapi.h"
#include "weakreference.h"

#define WIDL_using_Windows_Media
#define WIDL_using_Windows_Media_Core
#define WIDL_using_Windows_Media_Playback
#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#include "windows.foundation.h"
#define WIDL_using_Windows_UI
#include "windows.ui.h"
#define WIDL_using_Windows_Media_ClosedCaptioning
#include "windows.media.closedcaptioning.h"
#define WIDL_using_Windows_Storage_Streams
#define WIDL_using_Windows_Storage
#define WIDL_using_Windows_Media_MediaProperties
#define WIDL_using_Windows_Media_Transcoding
#include "windows.media.transcoding.h"
#include "windows.media.playback.h"

extern IActivationFactory *captions_factory;
extern IActivationFactory *media_transcoder_factory;
extern IActivationFactory *encoding_profile_factory;
extern IActivationFactory *audio_properties_factory;
extern IActivationFactory *video_properties_factory;
extern IActivationFactory *container_properties_factory;
extern IActivationFactory *property_set_factory;
extern IActivationFactory *media_binder_factory;
extern IActivationFactory *media_source_factory;
extern IActivationFactory *playback_item_factory;

/* handlers.c: all handlers are called alike, with the object and one more or none, so one type stands for all of them */
struct handler_list
{
    struct handler *handlers;
    UINT32 count;
};

extern HRESULT handler_list_add( struct handler_list *list, UINT32 event, void *handler, EventRegistrationToken *token );
extern HRESULT handler_list_remove( struct handler_list *list, UINT32 event, EventRegistrationToken token );
extern void handler_list_raise( struct handler_list *list, UINT32 event, void *sender, void *args );
extern void handler_list_clear( struct handler_list *list );

/* mediabinder.c: what a source is made from, one of them; a file has a reference, too */
struct media_content
{
    IUriRuntimeClass *uri;
    IRandomAccessStream *stream;
    IRandomAccessStreamReference *reference;
    IStorageItem *file;
    HSTRING type; /* of the stream or the reference */
};

extern void media_content_clear( struct media_content *content );
extern void media_content_copy( struct media_content *to, const struct media_content *from );
extern HRESULT media_content_set_file( struct media_content *content, IStorageFile *file );

struct media_binding;
extern HRESULT media_binding_create( IMediaBinder *binder, struct media_binding **out );
extern void media_binding_addref( struct media_binding *binding );
extern void media_binding_release( struct media_binding *binding );
extern void media_binding_cancel( struct media_binding *binding );
extern HRESULT media_binding_run( struct media_binding *binding, struct media_content *content );
/* A binder has one source and knows it weakly: MF_E_INVALIDREQUEST if it has one. */
extern HRESULT media_binder_set_source( IMediaBinder *binder, IWeakReference *source );

/* mediasource.c */
extern HRESULT time_span_reference_create( INT64 value, IReference_TimeSpan **out );
/* A source has one item and knows it weakly. MF_E_SHUTDOWN if it is closed, MF_E_UNEXPECTED if it has one. */
extern HRESULT media_source_set_item( IMediaSource2 *source, IWeakReference *item );
/* S_OK and NULL if it has none */
extern HRESULT media_source_get_item( IMediaSource2 *source, IMediaPlaybackItem **item );

/* the streams of an open source; MF_E_UNEXPECTED if it is not open */
struct IMFPresentationDescriptor; /* mfidl.h, which main.c cannot have: the identifiers in it are those of mfuuid */
struct IMFStreamDescriptor;
extern HRESULT media_source_get_descriptor( IMediaSource2 *source, struct IMFPresentationDescriptor **desc );

/* playbackitem.c: the source is open. The first of these makes the tracks if there are none yet, the second tells the program of them, once. */
extern void playback_item_set_tracks( IMediaPlaybackItem *item, struct IMFPresentationDescriptor *desc );
extern void playback_item_raise_tracks( IMediaPlaybackItem *item );

/* tracks.c: a stream that is neither sound nor pictures fails */
extern HRESULT media_track_create( struct IMFStreamDescriptor *desc, UINT32 index, IWeakReference *item, BOOL *video, IMediaTrack **out );
extern IVectorChangedEventArgs *inserted_args_create( UINT32 index );

/* displayprops.c */
extern HRESULT display_properties_create( IMediaItemDisplayProperties *from, IMediaItemDisplayProperties **out );

#define DEFINE_IINSPECTABLE_( pfx, iface_type, impl_type, impl_from, iface_mem, expr )             \
    static inline impl_type *impl_from( iface_type *iface )                                        \
    {                                                                                              \
        return CONTAINING_RECORD( iface, impl_type, iface_mem );                                   \
    }                                                                                              \
    static HRESULT WINAPI pfx##_QueryInterface( iface_type *iface, REFIID iid, void **out )        \
    {                                                                                              \
        impl_type *impl = impl_from( iface );                                                      \
        return IInspectable_QueryInterface( (IInspectable *)(expr), iid, out );                    \
    }                                                                                              \
    static ULONG WINAPI pfx##_AddRef( iface_type *iface )                                          \
    {                                                                                              \
        impl_type *impl = impl_from( iface );                                                      \
        return IInspectable_AddRef( (IInspectable *)(expr) );                                      \
    }                                                                                              \
    static ULONG WINAPI pfx##_Release( iface_type *iface )                                         \
    {                                                                                              \
        impl_type *impl = impl_from( iface );                                                      \
        return IInspectable_Release( (IInspectable *)(expr) );                                     \
    }                                                                                              \
    static HRESULT WINAPI pfx##_GetIids( iface_type *iface, ULONG *iid_count, IID **iids )         \
    {                                                                                              \
        impl_type *impl = impl_from( iface );                                                      \
        return IInspectable_GetIids( (IInspectable *)(expr), iid_count, iids );                    \
    }                                                                                              \
    static HRESULT WINAPI pfx##_GetRuntimeClassName( iface_type *iface, HSTRING *class_name )      \
    {                                                                                              \
        impl_type *impl = impl_from( iface );                                                      \
        return IInspectable_GetRuntimeClassName( (IInspectable *)(expr), class_name );             \
    }                                                                                              \
    static HRESULT WINAPI pfx##_GetTrustLevel( iface_type *iface, TrustLevel *trust_level )        \
    {                                                                                              \
        impl_type *impl = impl_from( iface );                                                      \
        return IInspectable_GetTrustLevel( (IInspectable *)(expr), trust_level );                  \
    }
#define DEFINE_IINSPECTABLE( pfx, iface_type, impl_type, base_iface )                              \
    DEFINE_IINSPECTABLE_( pfx, iface_type, impl_type, impl_from_##iface_type, iface_type##_iface, &impl->base_iface )

#endif

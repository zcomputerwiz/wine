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

#ifndef __WINE_WINDOWS_MEDIA_PLAYBACK_MEDIAPLAYER_PRIVATE_H
#define __WINE_WINDOWS_MEDIA_PLAYBACK_MEDIAPLAYER_PRIVATE_H

#include <stdarg.h>

#define COBJMACROS
#include "windef.h"
#include "winbase.h"
#include "winuser.h"
#include "winstring.h"

#include "activation.h"
#include "roapi.h"

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#define WIDL_using_Windows_Foundation_Numerics
#include "windows.foundation.h"
#define WIDL_using_Windows_Devices_Enumeration
#define WIDL_using_Windows_Storage
#define WIDL_using_Windows_Storage_Streams
#define WIDL_using_Windows_Media
#define WIDL_using_Windows_Media_Core
#define WIDL_using_Windows_Media_MediaProperties
#define WIDL_using_Windows_Media_Playback
#include "windows.media.playback.h"
#include "systemmediatransportcontrolsinterop.h"
#include "weakreference.h"

extern IActivationFactory *media_playback_list_factory;

/* of the player, its session and its managers */
enum media_event
{
    EVENT_MEDIA_OPENED,
    EVENT_MEDIA_ENDED,
    EVENT_MEDIA_FAILED,
    EVENT_STATE_CHANGED,
    EVENT_MARKER_REACHED,
    EVENT_RATE_CHANGED,
    EVENT_VOLUME_CHANGED,
    EVENT_MUTED_CHANGED,
    EVENT_SOURCE_CHANGED,
    EVENT_SEEK_COMPLETED,
    EVENT_BUFFERING_STARTED,
    EVENT_BUFFERING_ENDED,
    EVENT_BUFFERING_PROGRESS_CHANGED,
    EVENT_DOWNLOAD_PROGRESS_CHANGED,
    EVENT_DURATION_CHANGED,
    EVENT_POSITION_CHANGED,
    EVENT_VIDEO_SIZE_CHANGED,
    EVENT_BUFFERED_RANGES_CHANGED,
    EVENT_PLAYED_RANGES_CHANGED,
    EVENT_SEEKABLE_RANGES_CHANGED,
    EVENT_SUPPORTED_RATES_CHANGED,
    EVENT_IS_ENABLED_CHANGED,
    EVENT_PLAY_RECEIVED,
    EVENT_PAUSE_RECEIVED,
    EVENT_NEXT_RECEIVED,
    EVENT_PREVIOUS_RECEIVED,
    EVENT_FAST_FORWARD_RECEIVED,
    EVENT_REWIND_RECEIVED,
    EVENT_SHUFFLE_RECEIVED,
    EVENT_AUTO_REPEAT_MODE_RECEIVED,
    EVENT_POSITION_RECEIVED,
    EVENT_RATE_RECEIVED,
    EVENT_BREAKS_SEEKED_OVER,
    EVENT_BREAK_STARTED,
    EVENT_BREAK_ENDED,
    EVENT_BREAK_SKIPPED,
    /* of a list */
    EVENT_ITEM_FAILED,
    EVENT_ITEM_OPENED,
    EVENT_CURRENT_ITEM_CHANGED,
};

/* all handlers are called alike, with the object and one more or none, so one type stands for all of them */
struct event_handler
{
    enum media_event event;
    INT64 token;
    ITypedEventHandler_MediaPlayer_IInspectable *handler;
};

struct handler_list
{
    struct event_handler *handlers;
    UINT32 count;
};

extern HRESULT handler_list_add( struct handler_list *list, enum media_event event, void *handler, EventRegistrationToken *token );
extern HRESULT handler_list_remove( struct handler_list *list, enum media_event event, EventRegistrationToken token );
extern void handler_list_raise( struct handler_list *list, enum media_event event, void *sender, IInspectable *args );
extern void handler_list_clear( struct handler_list *list );

/* what belongs to a player keeps a weak reference to it: MF_E_SHUTDOWN once it is gone */
extern HRESULT get_weak_reference( IUnknown *object, IWeakReference **reference );
extern HRESULT resolve_player( IWeakReference *reference, IMediaPlayer **player );
extern BOOL media_player_is_closed( IMediaPlayer *player );
/* whether a source is open that can be played at other rates */
extern BOOL media_player_has_rates( IMediaPlayer *player );
extern void media_player_get_video_size( IMediaPlayer *player, UINT32 *width, UINT32 *height );

extern HRESULT media_session_create( IMediaPlayer *player, IMediaPlaybackSession **out );
extern void media_session_raise( IMediaPlaybackSession *session, enum media_event event, IInspectable *args );
extern HRESULT media_command_manager_create( IMediaPlayer *player, IMediaPlaybackCommandManager **out );
extern HRESULT media_break_manager_create( IMediaPlayer *player, IMediaBreakManager **out );

/* engine.c: what plays one source */
enum engine_event
{
    ENGINE_OPENED,
    ENGINE_FAILED,
    ENGINE_PLAYING,
    ENGINE_ENDED,
    ENGINE_SEEKED,
    ENGINE_TICK, /* four times a second while it plays */
};

struct playback_engine;
extern HRESULT playback_engine_create( IMediaPlayer *player, IUnknown *object, struct playback_engine **out );
extern void playback_engine_addref( struct playback_engine *engine );
extern void playback_engine_release( struct playback_engine *engine );
extern HRESULT playback_engine_open( struct playback_engine *engine );
extern void playback_engine_close( struct playback_engine *engine );
extern HRESULT playback_engine_play( struct playback_engine *engine, BOOL play );
extern void playback_engine_set_volume( struct playback_engine *engine, DOUBLE volume, BOOL muted );
extern void playback_engine_set_rate( struct playback_engine *engine, DOUBLE rate );
extern HRESULT playback_engine_set_position( struct playback_engine *engine, INT64 position );
extern BOOL playback_engine_get_position( struct playback_engine *engine, INT64 *position );
/* 0 before ENGINE_OPENED, and for a source without pictures */
extern void playback_engine_get_video_size( struct playback_engine *engine, UINT32 *width, UINT32 *height );
extern HRESULT playback_engine_copy_frame( struct playback_engine *engine, BYTE *bits, UINT32 stride, UINT32 width, UINT32 height, INT64 *time );
/* on a thread of the engine */
extern BOOL media_player_engine_event( IMediaPlayer *player, struct playback_engine *engine, enum engine_event event, HRESULT hr,
                                       MediaPlayerError error, INT64 duration );

/* playbacklist.c: a list as its player sees it. The player calls these in its critical section, the list calls the player outside of its own. */
enum list_move
{
    LIST_FIRST,
    LIST_NEXT,
    LIST_PREVIOUS,
    LIST_AT,
};

/* a reference if it is a list of ours, or NULL */
extern IMediaPlaybackList *media_list_from_object( IUnknown *object );
/* it plays the list; or NULL, if it still was the player's */
extern void media_list_set_player( IMediaPlaybackList *list, IWeakReference *player );
extern void media_list_clear_player( IMediaPlaybackList *list, IWeakReference *player );
extern void media_list_set_current( IMediaPlaybackList *list, IMediaPlaybackItem *item );
/* a reference to the item before or after another one, in the order that is played and without those that are disabled, or NULL */
extern IMediaPlaybackItem *media_list_pick( IMediaPlaybackList *list, enum list_move move, IMediaPlaybackItem *from, UINT32 index, BOOL wrap );
extern BOOL media_list_repeats( IMediaPlaybackList *list );
extern UINT32 media_list_count( IMediaPlaybackList *list );
extern BOOL media_list_contains( IMediaPlaybackList *list, IMediaPlaybackItem *item );
extern void media_list_raise( IMediaPlaybackList *list, enum media_event event, IInspectable *args );

/* main.c: MF_E_INVALIDREQUEST if the player does not play the list */
extern HRESULT media_player_move( IMediaPlayer *player, IMediaPlaybackList *list, enum list_move move, UINT32 index, IMediaPlaybackItem **item );
extern void media_player_list_changed( IMediaPlayer *player, IMediaPlaybackList *list );

/* list_args.c: NULL if there is no memory */
extern IInspectable *item_changed_args_create( IMediaPlaybackItem *old_item, IMediaPlaybackItem *new_item, MediaPlaybackItemChangedReason reason );
extern IInspectable *item_opened_args_create( IMediaPlaybackItem *item );
extern IInspectable *item_failed_args_create( IMediaPlaybackItem *item, MediaPlaybackItemErrorCode code, HRESULT extended );

extern HRESULT media_player_failed_args_create( MediaPlayerError error, HRESULT extended, IInspectable **out );
extern HRESULT media_player_rate_changed_args_create( DOUBLE rate, IInspectable **out );
extern HRESULT media_marker_sequence_create( IPlaybackMediaMarkerSequence **out );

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

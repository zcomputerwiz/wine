/* The arguments of the events of a MediaPlaybackList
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

WINE_DEFAULT_DEBUG_CHANNEL(mediaplayer);

struct item_changed_args
{
    ICurrentMediaPlaybackItemChangedEventArgs ICurrentMediaPlaybackItemChangedEventArgs_iface;
    ICurrentMediaPlaybackItemChangedEventArgs2 ICurrentMediaPlaybackItemChangedEventArgs2_iface;
    LONG ref;
    IMediaPlaybackItem *old_item, *new_item;
    MediaPlaybackItemChangedReason reason;
};

struct item_opened_args
{
    IMediaPlaybackItemOpenedEventArgs IMediaPlaybackItemOpenedEventArgs_iface;
    LONG ref;
    IMediaPlaybackItem *item;
};

struct item_error
{
    IMediaPlaybackItemError IMediaPlaybackItemError_iface;
    LONG ref;
    MediaPlaybackItemErrorCode code;
    HRESULT extended;
};

struct item_failed_args
{
    IMediaPlaybackItemFailedEventArgs IMediaPlaybackItemFailedEventArgs_iface;
    LONG ref;
    IMediaPlaybackItem *item;
    struct item_error *error;
};

/* What they have in common: nothing in them ever changes. */
#define DEFINE_ARGS( pfx, iface_type, impl_type, class, other_interfaces, last_release )                                   \
    static inline impl_type *impl_from_##iface_type( iface_type *iface )                                                   \
    {                                                                                                                      \
        return CONTAINING_RECORD( iface, impl_type, iface_type##_iface );                                                  \
    }                                                                                                                      \
    static HRESULT WINAPI pfx##_QueryInterface( iface_type *iface, REFIID iid, void **out )                                \
    {                                                                                                                      \
        impl_type *impl = impl_from_##iface_type( iface );                                                                 \
        TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );                                          \
        if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||                                  \
            IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_##iface_type ))                                \
            *out = &impl->iface_type##_iface;                                                                              \
        other_interfaces                                                                                                   \
        else                                                                                                               \
        {                                                                                                                  \
            FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );                               \
            *out = NULL;                                                                                                   \
            return E_NOINTERFACE;                                                                                          \
        }                                                                                                                  \
        InterlockedIncrement( &impl->ref );                                                                                \
        return S_OK;                                                                                                       \
    }                                                                                                                      \
    static ULONG WINAPI pfx##_AddRef( iface_type *iface )                                                                  \
    {                                                                                                                      \
        return InterlockedIncrement( &impl_from_##iface_type( iface )->ref );                                              \
    }                                                                                                                      \
    static ULONG WINAPI pfx##_Release( iface_type *iface )                                                                 \
    {                                                                                                                      \
        impl_type *impl = impl_from_##iface_type( iface );                                                                 \
        ULONG ref = InterlockedDecrement( &impl->ref );                                                                    \
        if (!ref)                                                                                                          \
        {                                                                                                                  \
            last_release                                                                                                   \
            free( impl );                                                                                                  \
        }                                                                                                                  \
        return ref;                                                                                                        \
    }                                                                                                                      \
    static HRESULT WINAPI pfx##_GetIids( iface_type *iface, ULONG *iid_count, IID **iids )                                 \
    {                                                                                                                      \
        FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );                                        \
        return E_NOTIMPL;                                                                                                  \
    }                                                                                                                      \
    static HRESULT WINAPI pfx##_GetRuntimeClassName( iface_type *iface, HSTRING *class_name )                              \
    {                                                                                                                      \
        return WindowsCreateString( class, wcslen( class ), class_name );                                                  \
    }                                                                                                                      \
    static HRESULT WINAPI pfx##_GetTrustLevel( iface_type *iface, TrustLevel *trust_level )                                \
    {                                                                                                                      \
        *trust_level = BaseTrust;                                                                                          \
        return S_OK;                                                                                                       \
    }

static HRESULT get_item( IMediaPlaybackItem *item, IMediaPlaybackItem **value )
{
    if ((*value = item)) IMediaPlaybackItem_AddRef( item );
    return S_OK;
}

DEFINE_ARGS( changed, ICurrentMediaPlaybackItemChangedEventArgs, struct item_changed_args,
             RuntimeClass_Windows_Media_Playback_CurrentMediaPlaybackItemChangedEventArgs,
             else if (IsEqualGUID( iid, &IID_ICurrentMediaPlaybackItemChangedEventArgs2 ))
                 *out = &impl->ICurrentMediaPlaybackItemChangedEventArgs2_iface;,
             if (impl->old_item) IMediaPlaybackItem_Release( impl->old_item );
             if (impl->new_item) IMediaPlaybackItem_Release( impl->new_item ); )

static HRESULT WINAPI changed_get_NewItem( ICurrentMediaPlaybackItemChangedEventArgs *iface, IMediaPlaybackItem **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return get_item( impl_from_ICurrentMediaPlaybackItemChangedEventArgs( iface )->new_item, value );
}

static HRESULT WINAPI changed_get_OldItem( ICurrentMediaPlaybackItemChangedEventArgs *iface, IMediaPlaybackItem **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return get_item( impl_from_ICurrentMediaPlaybackItemChangedEventArgs( iface )->old_item, value );
}

static const struct ICurrentMediaPlaybackItemChangedEventArgsVtbl changed_vtbl =
{
    changed_QueryInterface,
    changed_AddRef,
    changed_Release,
    /* IInspectable methods */
    changed_GetIids,
    changed_GetRuntimeClassName,
    changed_GetTrustLevel,
    /* ICurrentMediaPlaybackItemChangedEventArgs methods */
    changed_get_NewItem,
    changed_get_OldItem,
};

DEFINE_IINSPECTABLE( changed2, ICurrentMediaPlaybackItemChangedEventArgs2, struct item_changed_args, ICurrentMediaPlaybackItemChangedEventArgs_iface )

static HRESULT WINAPI changed2_get_Reason( ICurrentMediaPlaybackItemChangedEventArgs2 *iface, MediaPlaybackItemChangedReason *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl_from_ICurrentMediaPlaybackItemChangedEventArgs2( iface )->reason;
    return S_OK;
}

static const struct ICurrentMediaPlaybackItemChangedEventArgs2Vtbl changed2_vtbl =
{
    changed2_QueryInterface,
    changed2_AddRef,
    changed2_Release,
    /* IInspectable methods */
    changed2_GetIids,
    changed2_GetRuntimeClassName,
    changed2_GetTrustLevel,
    /* ICurrentMediaPlaybackItemChangedEventArgs2 methods */
    changed2_get_Reason,
};

IInspectable *item_changed_args_create( IMediaPlaybackItem *old_item, IMediaPlaybackItem *new_item, MediaPlaybackItemChangedReason reason )
{
    struct item_changed_args *impl;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return NULL;
    impl->ICurrentMediaPlaybackItemChangedEventArgs_iface.lpVtbl = &changed_vtbl;
    impl->ICurrentMediaPlaybackItemChangedEventArgs2_iface.lpVtbl = &changed2_vtbl;
    impl->ref = 1;
    get_item( old_item, &impl->old_item );
    get_item( new_item, &impl->new_item );
    impl->reason = reason;
    return (IInspectable *)&impl->ICurrentMediaPlaybackItemChangedEventArgs_iface;
}

DEFINE_ARGS( opened, IMediaPlaybackItemOpenedEventArgs, struct item_opened_args,
             RuntimeClass_Windows_Media_Playback_MediaPlaybackItemOpenedEventArgs, , IMediaPlaybackItem_Release( impl->item ); )

static HRESULT WINAPI opened_get_Item( IMediaPlaybackItemOpenedEventArgs *iface, IMediaPlaybackItem **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return get_item( impl_from_IMediaPlaybackItemOpenedEventArgs( iface )->item, value );
}

static const struct IMediaPlaybackItemOpenedEventArgsVtbl opened_vtbl =
{
    opened_QueryInterface,
    opened_AddRef,
    opened_Release,
    /* IInspectable methods */
    opened_GetIids,
    opened_GetRuntimeClassName,
    opened_GetTrustLevel,
    /* IMediaPlaybackItemOpenedEventArgs methods */
    opened_get_Item,
};

IInspectable *item_opened_args_create( IMediaPlaybackItem *item )
{
    struct item_opened_args *impl;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return NULL;
    impl->IMediaPlaybackItemOpenedEventArgs_iface.lpVtbl = &opened_vtbl;
    impl->ref = 1;
    get_item( item, &impl->item );
    return (IInspectable *)&impl->IMediaPlaybackItemOpenedEventArgs_iface;
}

DEFINE_ARGS( error, IMediaPlaybackItemError, struct item_error, RuntimeClass_Windows_Media_Playback_MediaPlaybackItemError, , )

static HRESULT WINAPI error_get_ErrorCode( IMediaPlaybackItemError *iface, MediaPlaybackItemErrorCode *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl_from_IMediaPlaybackItemError( iface )->code;
    return S_OK;
}

static HRESULT WINAPI error_get_ExtendedError( IMediaPlaybackItemError *iface, HRESULT *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl_from_IMediaPlaybackItemError( iface )->extended;
    return S_OK;
}

static const struct IMediaPlaybackItemErrorVtbl error_vtbl =
{
    error_QueryInterface,
    error_AddRef,
    error_Release,
    /* IInspectable methods */
    error_GetIids,
    error_GetRuntimeClassName,
    error_GetTrustLevel,
    /* IMediaPlaybackItemError methods */
    error_get_ErrorCode,
    error_get_ExtendedError,
};

DEFINE_ARGS( failed, IMediaPlaybackItemFailedEventArgs, struct item_failed_args,
             RuntimeClass_Windows_Media_Playback_MediaPlaybackItemFailedEventArgs, ,
             IMediaPlaybackItem_Release( impl->item );
             error_Release( &impl->error->IMediaPlaybackItemError_iface ); )

static HRESULT WINAPI failed_get_Item( IMediaPlaybackItemFailedEventArgs *iface, IMediaPlaybackItem **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return get_item( impl_from_IMediaPlaybackItemFailedEventArgs( iface )->item, value );
}

static HRESULT WINAPI failed_get_Error( IMediaPlaybackItemFailedEventArgs *iface, IMediaPlaybackItemError **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = &impl_from_IMediaPlaybackItemFailedEventArgs( iface )->error->IMediaPlaybackItemError_iface;
    IMediaPlaybackItemError_AddRef( *value );
    return S_OK;
}

static const struct IMediaPlaybackItemFailedEventArgsVtbl failed_vtbl =
{
    failed_QueryInterface,
    failed_AddRef,
    failed_Release,
    /* IInspectable methods */
    failed_GetIids,
    failed_GetRuntimeClassName,
    failed_GetTrustLevel,
    /* IMediaPlaybackItemFailedEventArgs methods */
    failed_get_Item,
    failed_get_Error,
};

IInspectable *item_failed_args_create( IMediaPlaybackItem *item, MediaPlaybackItemErrorCode code, HRESULT extended )
{
    struct item_failed_args *impl;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return NULL;
    if (!(impl->error = calloc( 1, sizeof(*impl->error) )))
    {
        free( impl );
        return NULL;
    }
    impl->error->IMediaPlaybackItemError_iface.lpVtbl = &error_vtbl;
    impl->error->ref = 1;
    impl->error->code = code;
    impl->error->extended = extended;
    impl->IMediaPlaybackItemFailedEventArgs_iface.lpVtbl = &failed_vtbl;
    impl->ref = 1;
    get_item( item, &impl->item );
    return (IInspectable *)&impl->IMediaPlaybackItemFailedEventArgs_iface;
}

/*
 * Windows.UI.Notifications.ToastNotification, its events, and the templates
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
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

#define COBJMACROS
#include <stdarg.h>
#include <stdlib.h>
#include <windef.h>
#include <winbase.h>
#include <roapi.h>
#include <winstring.h>

#include "private.h"

#include <wine/debug.h>
#include <wine/list.h>

WINE_DEFAULT_DEBUG_CHANNEL(wpnapps);

/* The handlers of the three events have the same Invoke but for the type of the arguments. */
typedef ITypedEventHandler_ToastNotification_IInspectable toast_handler;

struct handler
{
    struct list entry;
    INT64 token;
    IUnknown *handler;              /* an agile one, or NULL */
    IAgileReference *reference;     /* to one that is not */
    const GUID *iid;
};

struct toast
{
    IToastNotification IToastNotification_iface;
    IToastNotification2 IToastNotification2_iface;
    IToastNotification3 IToastNotification3_iface;
    IToastNotification4 IToastNotification4_iface;
    IToastNotification6 IToastNotification6_iface;
    LONG ref;

    IXmlDocument *content;
    CRITICAL_SECTION cs;            /* for all that follows */
    struct list handlers[TOAST_EVENTS];
    IReference_DateTime *expiration;
    HSTRING tag;
    HSTRING group;
    HSTRING remote_id;
    boolean suppress_popup;
    boolean expires_on_reboot;
    NotificationMirroring mirroring;
    ToastNotificationPriority priority;
    INotificationData *data;
};

static const IToastNotificationVtbl toast_vtbl;

static inline struct toast *impl_from_IToastNotification( IToastNotification *iface )
{
    return CONTAINING_RECORD( iface, struct toast, IToastNotification_iface );
}

/* only this module makes the class */
struct toast *unsafe_impl_from_IToastNotification( IToastNotification *iface )
{
    if (!iface || iface->lpVtbl != &toast_vtbl) return NULL;
    return impl_from_IToastNotification( iface );
}

static HRESULT WINAPI toast_QueryInterface( IToastNotification *iface, REFIID iid, void **out )
{
    struct toast *impl = impl_from_IToastNotification( iface );

    TRACE( "(%p, %s, %p)\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IToastNotification ))
        *out = &impl->IToastNotification_iface;
    else if (IsEqualGUID( iid, &IID_IToastNotification2 )) *out = &impl->IToastNotification2_iface;
    else if (IsEqualGUID( iid, &IID_IToastNotification3 )) *out = &impl->IToastNotification3_iface;
    else if (IsEqualGUID( iid, &IID_IToastNotification4 )) *out = &impl->IToastNotification4_iface;
    else if (IsEqualGUID( iid, &IID_IToastNotification6 )) *out = &impl->IToastNotification6_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IToastNotification_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI toast_AddRef( IToastNotification *iface )
{
    return InterlockedIncrement( &impl_from_IToastNotification( iface )->ref );
}

static void free_handler( struct handler *handler )
{
    if (handler->handler) IUnknown_Release( handler->handler );
    if (handler->reference) IAgileReference_Release( handler->reference );
    free( handler );
}

static ULONG WINAPI toast_Release( IToastNotification *iface )
{
    struct toast *impl = impl_from_IToastNotification( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    struct handler *handler, *next;
    unsigned int i;

    if (!ref)
    {
        for (i = 0; i < TOAST_EVENTS; i++)
            LIST_FOR_EACH_ENTRY_SAFE( handler, next, &impl->handlers[i], struct handler, entry ) free_handler( handler );
        IXmlDocument_Release( impl->content );
        if (impl->expiration) IReference_DateTime_Release( impl->expiration );
        if (impl->data) INotificationData_Release( impl->data );
        WindowsDeleteString( impl->tag );
        WindowsDeleteString( impl->group );
        WindowsDeleteString( impl->remote_id );
        DeleteCriticalSection( &impl->cs );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI toast_GetIids( IToastNotification *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "(%p, %p, %p): stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI toast_GetRuntimeClassName( IToastNotification *iface, HSTRING *name )
{
    return WindowsCreateString( RuntimeClass_Windows_UI_Notifications_ToastNotification,
                                wcslen( RuntimeClass_Windows_UI_Notifications_ToastNotification ), name );
}

static HRESULT WINAPI toast_GetTrustLevel( IToastNotification *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI toast_get_Content( IToastNotification *iface, IXmlDocument **value )
{
    TRACE( "(%p, %p)\n", iface, value );

    if (!value) return E_POINTER;
    IXmlDocument_AddRef( (*value = impl_from_IToastNotification( iface )->content) );
    return S_OK;
}

static HRESULT WINAPI toast_put_ExpirationTime( IToastNotification *iface, IReference_DateTime *value )
{
    struct toast *impl = impl_from_IToastNotification( iface );
    IReference_DateTime *old;

    TRACE( "(%p, %p)\n", iface, value );

    if (value) IReference_DateTime_AddRef( value );
    EnterCriticalSection( &impl->cs );
    old = impl->expiration;
    impl->expiration = value;
    LeaveCriticalSection( &impl->cs );
    if (old) IReference_DateTime_Release( old );
    return S_OK;
}

static HRESULT WINAPI toast_get_ExpirationTime( IToastNotification *iface, IReference_DateTime **value )
{
    struct toast *impl = impl_from_IToastNotification( iface );

    TRACE( "(%p, %p)\n", iface, value );

    if (!value) return E_POINTER;
    EnterCriticalSection( &impl->cs );
    if ((*value = impl->expiration)) IReference_DateTime_AddRef( *value );
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT add_handler( struct toast *impl, enum toast_event event, IUnknown *handler, const GUID *iid,
                            EventRegistrationToken *token )
{
    static LONG64 last_token;
    struct handler *entry;
    IAgileObject *agile;
    HRESULT hr;

    TRACE( "(%p, %u, %p, %p)\n", impl, event, handler, token );

    if (!handler) return E_INVALIDARG;
    if (!token) return E_POINTER;
    if (!(entry = calloc( 1, sizeof(*entry) ))) return E_OUTOFMEMORY;
    entry->iid = iid;
    /* the events come on a thread of the pool */
    if (SUCCEEDED(IUnknown_QueryInterface( handler, &IID_IAgileObject, (void **)&agile )))
    {
        IAgileObject_Release( agile );
        entry->handler = handler;
        IUnknown_AddRef( handler );
    }
    else if (FAILED(hr = RoGetAgileReference( AGILEREFERENCE_DEFAULT, iid, handler, &entry->reference )))
    {
        free( entry );
        return hr;
    }
    token->value = entry->token = InterlockedIncrement64( &last_token );
    EnterCriticalSection( &impl->cs );
    list_add_tail( &impl->handlers[event], &entry->entry );
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT remove_handler( struct toast *impl, enum toast_event event, EventRegistrationToken token )
{
    struct handler *entry, *found = NULL;

    TRACE( "(%p, %u, %#I64x)\n", impl, event, token.value );

    EnterCriticalSection( &impl->cs );
    LIST_FOR_EACH_ENTRY( entry, &impl->handlers[event], struct handler, entry )
        if (entry->token == token.value) { found = entry; break; }
    if (found) list_remove( &found->entry );
    LeaveCriticalSection( &impl->cs );
    if (found) free_handler( found );
    return S_OK;
}

static HRESULT WINAPI toast_add_Dismissed( IToastNotification *iface,
        ITypedEventHandler_ToastNotification_ToastDismissedEventArgs *handler, EventRegistrationToken *token )
{
    return add_handler( impl_from_IToastNotification( iface ), TOAST_DISMISSED, (IUnknown *)handler,
                        &IID_ITypedEventHandler_ToastNotification_ToastDismissedEventArgs, token );
}

static HRESULT WINAPI toast_remove_Dismissed( IToastNotification *iface, EventRegistrationToken token )
{
    return remove_handler( impl_from_IToastNotification( iface ), TOAST_DISMISSED, token );
}

static HRESULT WINAPI toast_add_Activated( IToastNotification *iface,
        ITypedEventHandler_ToastNotification_IInspectable *handler, EventRegistrationToken *token )
{
    return add_handler( impl_from_IToastNotification( iface ), TOAST_ACTIVATED, (IUnknown *)handler,
                        &IID_ITypedEventHandler_ToastNotification_IInspectable, token );
}

static HRESULT WINAPI toast_remove_Activated( IToastNotification *iface, EventRegistrationToken token )
{
    return remove_handler( impl_from_IToastNotification( iface ), TOAST_ACTIVATED, token );
}

static HRESULT WINAPI toast_add_Failed( IToastNotification *iface,
        ITypedEventHandler_ToastNotification_ToastFailedEventArgs *handler, EventRegistrationToken *token )
{
    return add_handler( impl_from_IToastNotification( iface ), TOAST_FAILED, (IUnknown *)handler,
                        &IID_ITypedEventHandler_ToastNotification_ToastFailedEventArgs, token );
}

static HRESULT WINAPI toast_remove_Failed( IToastNotification *iface, EventRegistrationToken token )
{
    return remove_handler( impl_from_IToastNotification( iface ), TOAST_FAILED, token );
}

static const IToastNotificationVtbl toast_vtbl =
{
    /* IUnknown */
    toast_QueryInterface,
    toast_AddRef,
    toast_Release,
    /* IInspectable */
    toast_GetIids,
    toast_GetRuntimeClassName,
    toast_GetTrustLevel,
    /* IToastNotification */
    toast_get_Content,
    toast_put_ExpirationTime,
    toast_get_ExpirationTime,
    toast_add_Dismissed,
    toast_remove_Dismissed,
    toast_add_Activated,
    toast_remove_Activated,
    toast_add_Failed,
    toast_remove_Failed,
};

static HRESULT put_string( struct toast *impl, HSTRING *member, HSTRING value )
{
    HSTRING copy, old;
    HRESULT hr;

    if (FAILED(hr = WindowsDuplicateString( value, &copy ))) return hr;
    EnterCriticalSection( &impl->cs );
    old = *member;
    *member = copy;
    LeaveCriticalSection( &impl->cs );
    WindowsDeleteString( old );
    return S_OK;
}

static HRESULT get_string( struct toast *impl, HSTRING *member, HSTRING *value )
{
    HRESULT hr;

    if (!value) return E_POINTER;
    EnterCriticalSection( &impl->cs );
    hr = WindowsDuplicateString( *member, value );
    LeaveCriticalSection( &impl->cs );
    return hr;
}

DEFINE_IINSPECTABLE( toast2, IToastNotification2, struct toast, IToastNotification_iface )

static HRESULT WINAPI toast2_put_Tag( IToastNotification2 *iface, HSTRING value )
{
    struct toast *impl = impl_from_IToastNotification2( iface );

    TRACE( "(%p, %s)\n", iface, debugstr_hstring( value ) );
    if (WindowsGetStringLen( value ) > TOAST_TAG_MAX) return WPN_E_TAG_SIZE;
    return put_string( impl, &impl->tag, value );
}

static HRESULT WINAPI toast2_get_Tag( IToastNotification2 *iface, HSTRING *value )
{
    struct toast *impl = impl_from_IToastNotification2( iface );

    TRACE( "(%p, %p)\n", iface, value );
    return get_string( impl, &impl->tag, value );
}

static HRESULT WINAPI toast2_put_Group( IToastNotification2 *iface, HSTRING value )
{
    struct toast *impl = impl_from_IToastNotification2( iface );

    TRACE( "(%p, %s)\n", iface, debugstr_hstring( value ) );
    if (WindowsGetStringLen( value ) > TOAST_TAG_MAX) return WPN_E_GROUP_SIZE;
    return put_string( impl, &impl->group, value );
}

static HRESULT WINAPI toast2_get_Group( IToastNotification2 *iface, HSTRING *value )
{
    struct toast *impl = impl_from_IToastNotification2( iface );

    TRACE( "(%p, %p)\n", iface, value );
    return get_string( impl, &impl->group, value );
}

static HRESULT WINAPI toast2_put_SuppressPopup( IToastNotification2 *iface, boolean value )
{
    TRACE( "(%p, %d)\n", iface, value );
    impl_from_IToastNotification2( iface )->suppress_popup = value;
    return S_OK;
}

static HRESULT WINAPI toast2_get_SuppressPopup( IToastNotification2 *iface, boolean *value )
{
    TRACE( "(%p, %p)\n", iface, value );
    if (!value) return E_POINTER;
    *value = impl_from_IToastNotification2( iface )->suppress_popup;
    return S_OK;
}

static const IToastNotification2Vtbl toast2_vtbl =
{
    /* IUnknown */
    toast2_QueryInterface,
    toast2_AddRef,
    toast2_Release,
    /* IInspectable */
    toast2_GetIids,
    toast2_GetRuntimeClassName,
    toast2_GetTrustLevel,
    /* IToastNotification2 */
    toast2_put_Tag,
    toast2_get_Tag,
    toast2_put_Group,
    toast2_get_Group,
    toast2_put_SuppressPopup,
    toast2_get_SuppressPopup,
};

DEFINE_IINSPECTABLE( toast3, IToastNotification3, struct toast, IToastNotification_iface )

static HRESULT WINAPI toast3_get_NotificationMirroring( IToastNotification3 *iface, NotificationMirroring *value )
{
    TRACE( "(%p, %p)\n", iface, value );
    if (!value) return E_POINTER;
    *value = impl_from_IToastNotification3( iface )->mirroring;
    return S_OK;
}

static HRESULT WINAPI toast3_put_NotificationMirroring( IToastNotification3 *iface, NotificationMirroring value )
{
    TRACE( "(%p, %d)\n", iface, value );
    impl_from_IToastNotification3( iface )->mirroring = value;
    return S_OK;
}

static HRESULT WINAPI toast3_get_RemoteId( IToastNotification3 *iface, HSTRING *value )
{
    struct toast *impl = impl_from_IToastNotification3( iface );

    TRACE( "(%p, %p)\n", iface, value );
    return get_string( impl, &impl->remote_id, value );
}

static HRESULT WINAPI toast3_put_RemoteId( IToastNotification3 *iface, HSTRING value )
{
    struct toast *impl = impl_from_IToastNotification3( iface );

    TRACE( "(%p, %s)\n", iface, debugstr_hstring( value ) );
    return put_string( impl, &impl->remote_id, value );
}

static const IToastNotification3Vtbl toast3_vtbl =
{
    /* IUnknown */
    toast3_QueryInterface,
    toast3_AddRef,
    toast3_Release,
    /* IInspectable */
    toast3_GetIids,
    toast3_GetRuntimeClassName,
    toast3_GetTrustLevel,
    /* IToastNotification3 */
    toast3_get_NotificationMirroring,
    toast3_put_NotificationMirroring,
    toast3_get_RemoteId,
    toast3_put_RemoteId,
};

DEFINE_IINSPECTABLE( toast4, IToastNotification4, struct toast, IToastNotification_iface )

static HRESULT WINAPI toast4_get_Data( IToastNotification4 *iface, INotificationData **value )
{
    struct toast *impl = impl_from_IToastNotification4( iface );

    TRACE( "(%p, %p)\n", iface, value );
    if (!value) return E_POINTER;
    EnterCriticalSection( &impl->cs );
    if ((*value = impl->data)) INotificationData_AddRef( *value );
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI toast4_put_Data( IToastNotification4 *iface, INotificationData *value )
{
    struct toast *impl = impl_from_IToastNotification4( iface );
    INotificationData *old;

    FIXME( "(%p, %p): the values are not put into the text\n", iface, value );
    if (value) INotificationData_AddRef( value );
    EnterCriticalSection( &impl->cs );
    old = impl->data;
    impl->data = value;
    LeaveCriticalSection( &impl->cs );
    if (old) INotificationData_Release( old );
    return S_OK;
}

static HRESULT WINAPI toast4_get_Priority( IToastNotification4 *iface, ToastNotificationPriority *value )
{
    TRACE( "(%p, %p)\n", iface, value );
    if (!value) return E_POINTER;
    *value = impl_from_IToastNotification4( iface )->priority;
    return S_OK;
}

static HRESULT WINAPI toast4_put_Priority( IToastNotification4 *iface, ToastNotificationPriority value )
{
    TRACE( "(%p, %d)\n", iface, value );
    impl_from_IToastNotification4( iface )->priority = value;
    return S_OK;
}

static const IToastNotification4Vtbl toast4_vtbl =
{
    /* IUnknown */
    toast4_QueryInterface,
    toast4_AddRef,
    toast4_Release,
    /* IInspectable */
    toast4_GetIids,
    toast4_GetRuntimeClassName,
    toast4_GetTrustLevel,
    /* IToastNotification4 */
    toast4_get_Data,
    toast4_put_Data,
    toast4_get_Priority,
    toast4_put_Priority,
};

DEFINE_IINSPECTABLE( toast6, IToastNotification6, struct toast, IToastNotification_iface )

static HRESULT WINAPI toast6_get_ExpiresOnReboot( IToastNotification6 *iface, boolean *value )
{
    TRACE( "(%p, %p)\n", iface, value );
    if (!value) return E_POINTER;
    *value = impl_from_IToastNotification6( iface )->expires_on_reboot;
    return S_OK;
}

static HRESULT WINAPI toast6_put_ExpiresOnReboot( IToastNotification6 *iface, boolean value )
{
    TRACE( "(%p, %d)\n", iface, value );
    impl_from_IToastNotification6( iface )->expires_on_reboot = value;
    return S_OK;
}

static const IToastNotification6Vtbl toast6_vtbl =
{
    /* IUnknown */
    toast6_QueryInterface,
    toast6_AddRef,
    toast6_Release,
    /* IInspectable */
    toast6_GetIids,
    toast6_GetRuntimeClassName,
    toast6_GetTrustLevel,
    /* IToastNotification6 */
    toast6_get_ExpiresOnReboot,
    toast6_put_ExpiresOnReboot,
};

HRESULT toast_create( IXmlDocument *content, IToastNotification **out )
{
    struct toast *impl;
    unsigned int i;

    *out = NULL;
    if (!content) return E_INVALIDARG;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IToastNotification_iface.lpVtbl = &toast_vtbl;
    impl->IToastNotification2_iface.lpVtbl = &toast2_vtbl;
    impl->IToastNotification3_iface.lpVtbl = &toast3_vtbl;
    impl->IToastNotification4_iface.lpVtbl = &toast4_vtbl;
    impl->IToastNotification6_iface.lpVtbl = &toast6_vtbl;
    impl->ref = 1;
    for (i = 0; i < TOAST_EVENTS; i++) list_init( &impl->handlers[i] );
    InitializeCriticalSection( &impl->cs );
    IXmlDocument_AddRef( (impl->content = content) );
    *out = &impl->IToastNotification_iface;
    return S_OK;
}

/* what the shell needs of a toast; the strings are the caller's */
HRESULT toast_get_values( struct toast *impl, HSTRING *xml, HSTRING *tag, HSTRING *group, INT64 *expiration, BOOL *popup )
{
    IXmlNodeSerializer *serializer;
    IReference_DateTime *reference;
    DateTime time;
    HRESULT hr;

    *xml = *tag = *group = NULL;
    *expiration = 0;
    if (FAILED(hr = IXmlDocument_QueryInterface( impl->content, &IID_IXmlNodeSerializer, (void **)&serializer ))) return hr;
    hr = IXmlNodeSerializer_GetXml( serializer, xml );
    IXmlNodeSerializer_Release( serializer );
    if (FAILED(hr)) return hr;
    get_string( impl, &impl->tag, tag );
    get_string( impl, &impl->group, group );
    *popup = !impl->suppress_popup;
    IToastNotification_get_ExpirationTime( &impl->IToastNotification_iface, &reference );
    if (reference)
    {
        if (SUCCEEDED(IReference_DateTime_get_Value( reference, &time ))) *expiration = time.UniversalTime;
        IReference_DateTime_Release( reference );
    }
    return S_OK;
}

/* ---- the arguments of the events ---- */

struct event_args
{
    IToastDismissedEventArgs IToastDismissedEventArgs_iface;
    IToastFailedEventArgs IToastFailedEventArgs_iface;
    enum toast_event event;         /* which of them it is */
    LONG ref;
    INT32 value;
};

static inline struct event_args *impl_from_IToastDismissedEventArgs( IToastDismissedEventArgs *iface )
{
    return CONTAINING_RECORD( iface, struct event_args, IToastDismissedEventArgs_iface );
}

static HRESULT WINAPI event_args_QueryInterface( IToastDismissedEventArgs *iface, REFIID iid, void **out )
{
    struct event_args *impl = impl_from_IToastDismissedEventArgs( iface );
    BOOL own = IsEqualGUID( iid, impl->event == TOAST_FAILED ? &IID_IToastFailedEventArgs : &IID_IToastDismissedEventArgs );

    TRACE( "(%p, %s, %p)\n", iface, debugstr_guid( iid ), out );

    if (own || IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IAgileObject ))
    {
        *out = impl->event == TOAST_FAILED ? (void *)&impl->IToastFailedEventArgs_iface : (void *)iface;
        InterlockedIncrement( &impl->ref );
        return S_OK;
    }
    *out = NULL;
    WARN( "%s not implemented, returning E_NOINTERFACE\n", debugstr_guid( iid ) );
    return E_NOINTERFACE;
}

static ULONG WINAPI event_args_AddRef( IToastDismissedEventArgs *iface )
{
    return InterlockedIncrement( &impl_from_IToastDismissedEventArgs( iface )->ref );
}

static ULONG WINAPI event_args_Release( IToastDismissedEventArgs *iface )
{
    struct event_args *impl = impl_from_IToastDismissedEventArgs( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref) free( impl );
    return ref;
}

static HRESULT WINAPI event_args_GetIids( IToastDismissedEventArgs *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "(%p, %p, %p): stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI event_args_GetRuntimeClassName( IToastDismissedEventArgs *iface, HSTRING *name )
{
    const WCHAR *str = impl_from_IToastDismissedEventArgs( iface )->event == TOAST_FAILED ?
                       RuntimeClass_Windows_UI_Notifications_ToastFailedEventArgs :
                       RuntimeClass_Windows_UI_Notifications_ToastDismissedEventArgs;

    return WindowsCreateString( str, wcslen( str ), name );
}

static HRESULT WINAPI event_args_GetTrustLevel( IToastDismissedEventArgs *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI event_args_get_Reason( IToastDismissedEventArgs *iface, ToastDismissalReason *value )
{
    if (!value) return E_POINTER;
    *value = impl_from_IToastDismissedEventArgs( iface )->value;
    return S_OK;
}

static const IToastDismissedEventArgsVtbl event_args_vtbl =
{
    /* IUnknown */
    event_args_QueryInterface,
    event_args_AddRef,
    event_args_Release,
    /* IInspectable */
    event_args_GetIids,
    event_args_GetRuntimeClassName,
    event_args_GetTrustLevel,
    /* IToastDismissedEventArgs */
    event_args_get_Reason,
};

DEFINE_IINSPECTABLE( failed_args, IToastFailedEventArgs, struct event_args, IToastDismissedEventArgs_iface )

static HRESULT WINAPI failed_args_get_ErrorCode( IToastFailedEventArgs *iface, HRESULT *value )
{
    if (!value) return E_POINTER;
    *value = impl_from_IToastFailedEventArgs( iface )->value;
    return S_OK;
}

static const IToastFailedEventArgsVtbl failed_args_vtbl =
{
    /* IUnknown */
    failed_args_QueryInterface,
    failed_args_AddRef,
    failed_args_Release,
    /* IInspectable */
    failed_args_GetIids,
    failed_args_GetRuntimeClassName,
    failed_args_GetTrustLevel,
    /* IToastFailedEventArgs */
    failed_args_get_ErrorCode,
};

/* ---- raising them ---- */

struct raise
{
    struct toast *toast;
    enum toast_event event;
    INT32 value;
    HMODULE module;     /* this one, so that it stays until the handlers are through */
};

static void CALLBACK raise_callback( TP_CALLBACK_INSTANCE *instance, void *context )
{
    struct raise *raise = context;
    struct toast *toast = raise->toast;
    struct handler *entry;
    struct event_args *args;
    toast_handler **handlers = NULL;
    IInspectable *arguments;
    UINT32 count = 0, i;
    HRESULT init;

    FreeLibraryWhenCallbackReturns( instance, raise->module );
    init = RoInitialize( RO_INIT_MULTITHREADED );
    if ((args = calloc( 1, sizeof(*args) )))
    {
        args->IToastDismissedEventArgs_iface.lpVtbl = &event_args_vtbl;
        args->IToastFailedEventArgs_iface.lpVtbl = &failed_args_vtbl;
        args->event = raise->event;
        args->value = raise->value;
        args->ref = 1;
        arguments = raise->event == TOAST_FAILED ? (IInspectable *)&args->IToastFailedEventArgs_iface :
                                                   (IInspectable *)&args->IToastDismissedEventArgs_iface;

        /* they are called without the lock: a handler may remove itself */
        EnterCriticalSection( &toast->cs );
        i = list_count( &toast->handlers[raise->event] );
        if (i && (handlers = calloc( i, sizeof(*handlers) )))
            LIST_FOR_EACH_ENTRY( entry, &toast->handlers[raise->event], struct handler, entry )
            {
                if (entry->handler)
                {
                    handlers[count] = (toast_handler *)entry->handler;
                    IUnknown_AddRef( entry->handler );
                }
                else if (FAILED(IAgileReference_Resolve( entry->reference, entry->iid, (void **)&handlers[count] ))) continue;
                count++;
            }
        LeaveCriticalSection( &toast->cs );
        for (i = 0; i < count; i++)
        {
            ITypedEventHandler_ToastNotification_IInspectable_Invoke( handlers[i], &toast->IToastNotification_iface, arguments );
            ITypedEventHandler_ToastNotification_IInspectable_Release( handlers[i] );
        }
        free( handlers );
        IToastDismissedEventArgs_Release( &args->IToastDismissedEventArgs_iface );
    }
    IToastNotification_Release( &toast->IToastNotification_iface );
    free( raise );
    if (SUCCEEDED(init)) RoUninitialize();
}

/* value: a ToastDismissalReason or an HRESULT. The handlers run on a thread of the pool, as they may take their time. */
void toast_raise( struct toast *toast, enum toast_event event, INT32 value )
{
    struct raise *raise;

    TRACE( "(%p, %u, %#x)\n", toast, event, value );

    if (!(raise = calloc( 1, sizeof(*raise) ))) return;
    if (!GetModuleHandleExW( GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (const WCHAR *)raise_callback, &raise->module ))
    {
        free( raise );
        return;
    }
    IToastNotification_AddRef( &toast->IToastNotification_iface );
    raise->toast = toast;
    raise->event = event;
    raise->value = value;
    if (TrySubmitThreadpoolCallback( raise_callback, raise, NULL )) return;
    FreeLibrary( raise->module );
    IToastNotification_Release( &toast->IToastNotification_iface );
    free( raise );
}

void toast_addref( struct toast *toast )
{
    IToastNotification_AddRef( &toast->IToastNotification_iface );
}

void toast_release( struct toast *toast )
{
    IToastNotification_Release( &toast->IToastNotification_iface );
}

/* ---- the templates ---- */

HRESULT xml_document_create( const WCHAR *xml, IXmlDocument **out )
{
    static const WCHAR *class_name = RuntimeClass_Windows_Data_Xml_Dom_XmlDocument;
    IInspectable *inspectable;
    HSTRING_HEADER header;
    IXmlDocumentIO *io;
    HSTRING str;
    HRESULT hr;

    *out = NULL;
    WindowsCreateStringReference( class_name, wcslen( class_name ), &header, &str );
    if (FAILED(hr = RoActivateInstance( str, &inspectable ))) return hr;
    if (SUCCEEDED(hr = IInspectable_QueryInterface( inspectable, &IID_IXmlDocumentIO, (void **)&io )))
    {
        WindowsCreateStringReference( xml, wcslen( xml ), &header, &str );
        hr = IXmlDocumentIO_LoadXml( io, str );
        IXmlDocumentIO_Release( io );
    }
    if (SUCCEEDED(hr)) hr = IInspectable_QueryInterface( inspectable, &IID_IXmlDocument, (void **)out );
    IInspectable_Release( inspectable );
    return hr;
}

/* the documented contents of the eight templates of Windows 8 */
HRESULT toast_template( ToastTemplateType type, IXmlDocument **out )
{
    static const WCHAR *names[] =
    {
        L"ToastImageAndText01", L"ToastImageAndText02", L"ToastImageAndText03", L"ToastImageAndText04",
        L"ToastText01", L"ToastText02", L"ToastText03", L"ToastText04",
    };
    static const unsigned int texts[] = { 1, 2, 2, 3 };
    WCHAR buffer[512], *p = buffer;
    unsigned int i;

    *out = NULL;
    if ((unsigned int)type >= ARRAY_SIZE(names)) return E_INVALIDARG;
    p += swprintf( p, ARRAY_SIZE(buffer), L"<toast><visual><binding template=\"%s\">", names[type] );
    if (type < ARRAY_SIZE(texts))
    {
        wcscpy( p, L"<image id=\"1\" src=\"\"/>" );
        p += wcslen( p );
    }
    for (i = 1; i <= texts[type % ARRAY_SIZE(texts)]; i++)
        p += swprintf( p, buffer + ARRAY_SIZE(buffer) - p, L"<text id=\"%u\"></text>", i );
    wcscpy( p, L"</binding></visual></toast>" );
    return xml_document_create( buffer, out );
}

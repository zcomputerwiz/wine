/*
 * Copyright 2026 Vibhav Pant for CodeWeavers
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
#include <winstring.h>
#include <appmodel.h>

#include "private.h"

#include <wine/debug.h>

WINE_DEFAULT_DEBUG_CHANNEL(wpnapps);

struct toast_manager_statics
{
    IActivationFactory IActivationFactory_iface;
    IToastNotificationManagerStatics IToastNotificationManagerStatics_iface;
    IToastNotificationManagerStatics2 IToastNotificationManagerStatics2_iface;
    LONG ref;
};

static inline struct toast_manager_statics *impl_toast_manager_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct toast_manager_statics, IActivationFactory_iface );
}

static HRESULT WINAPI toast_manager_factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct toast_manager_statics *impl = impl_toast_manager_from_IActivationFactory( iface );

    TRACE( "(%p, %s, %p)\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IActivationFactory ))
    {
        IActivationFactory_AddRef( (*out = &impl->IActivationFactory_iface ) );
        return S_OK;
    }
    if (IsEqualGUID( iid, &IID_IToastNotificationManagerStatics ))
    {
        IToastNotificationManagerStatics_AddRef( (*out = &impl->IToastNotificationManagerStatics_iface) );
        return S_OK;
    }
    if (IsEqualGUID( iid, &IID_IToastNotificationManagerStatics2 ))
    {
        IToastNotificationManagerStatics2_AddRef( (*out = &impl->IToastNotificationManagerStatics2_iface) );
        return S_OK;
    }

    *out = NULL;
    FIXME( "%s not implemented, returning E_NOINTERFACE\n", debugstr_guid( iid ) );
    return E_NOINTERFACE;
}

static ULONG WINAPI toast_manager_factory_AddRef( IActivationFactory *iface )
{
    struct toast_manager_statics *impl = impl_toast_manager_from_IActivationFactory( iface );
    TRACE( "(%p)\n", iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI toast_manager_factory_Release( IActivationFactory *iface )
{
    struct toast_manager_statics *impl = impl_toast_manager_from_IActivationFactory( iface );
    TRACE( "(%p)\n", iface );
    return InterlockedDecrement( &impl->ref );
}

static HRESULT WINAPI toast_manager_factory_GetIids( IActivationFactory *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "(%p, %p, %p): stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI toast_manager_factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *name )
{
    FIXME( "(%p, %p): stub!\n", iface, name );
    return E_NOTIMPL;
}

static HRESULT WINAPI toast_manager_factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *level )
{
    FIXME( "(%p, %p): stub!\n", iface, level );
    return E_NOTIMPL;
}

static HRESULT WINAPI toast_manager_factory_ActivateInstance( IActivationFactory *iface, IInspectable **out )
{
    FIXME("(%p, %p): stub!\n", iface, out );
    return E_NOTIMPL;
}

static const IActivationFactoryVtbl toast_manager_factory_vtbl =
{
    /* IUnknown */
    toast_manager_factory_QueryInterface,
    toast_manager_factory_AddRef,
    toast_manager_factory_Release,
    /* IInspectable */
    toast_manager_factory_GetIids,
    toast_manager_factory_GetRuntimeClassName,
    toast_manager_factory_GetTrustLevel,
    /* IActivationFactory */
    toast_manager_factory_ActivateInstance,
};

DEFINE_IINSPECTABLE( toast_manager_statics, IToastNotificationManagerStatics, struct toast_manager_statics, IActivationFactory_iface );

static HRESULT create_toast_notifier( HSTRING id, IToastNotifier **out );

static HRESULT WINAPI toast_manager_statics_CreateToastNotifier( IToastNotificationManagerStatics *iface, IToastNotifier **out )
{
    UINT32 len = 0;

    TRACE( "(%p, %p)\n", iface, out );

    *out = NULL;
    /* the notifier of the calling application: only a packaged one has an identity to take (measured on Windows 11) */
    if (GetCurrentPackageFullName( &len, NULL ) == APPMODEL_ERROR_NO_PACKAGE) return HRESULT_FROM_WIN32( ERROR_NOT_FOUND );
    return create_toast_notifier( NULL, out );
}

static HRESULT WINAPI toast_manager_statics_CreateToastNotifierWithId( IToastNotificationManagerStatics *iface, HSTRING app_id, IToastNotifier **out )
{
    TRACE( "(%p, %s, %p)\n", iface, debugstr_hstring( app_id ), out );
    *out = NULL;
    if (!app_id) return E_INVALIDARG;
    return create_toast_notifier( app_id, out );
}

static const char *debugstr_ToastTemplateType( ToastTemplateType type )
{
    static const char *str[] =
    {
        "ToastImageAndText01",
        "ToastImageAndText02",
        "ToastImageAndText03",
        "ToastImageAndText04",
        "ToastText01",
        "ToastText02",
        "ToastText03",
        "ToastText04"
    };
    if (type < ARRAY_SIZE(str)) return wine_dbg_sprintf( "ToastTemplateType_%s", str[type] );
    return wine_dbg_sprintf( "{unknown %#x}", type );
}

static HRESULT WINAPI toast_manager_statics_GetTemplateContent( IToastNotificationManagerStatics *iface, ToastTemplateType type, IXmlDocument **out )
{
    TRACE( "(%p, %s, %p)\n", iface, debugstr_ToastTemplateType( type ), out );
    return toast_template( type, out );
}

static const IToastNotificationManagerStaticsVtbl toast_manager_statics_vtbl =
{
    /* IUnknown */
    toast_manager_statics_QueryInterface,
    toast_manager_statics_AddRef,
    toast_manager_statics_Release,
    /* IInspectable */
    toast_manager_statics_GetIids,
    toast_manager_statics_GetRuntimeClassName,
    toast_manager_statics_GetTrustLevel,
    /* IToastNotificationManagerStatics */
    toast_manager_statics_CreateToastNotifier,
    toast_manager_statics_CreateToastNotifierWithId,
    toast_manager_statics_GetTemplateContent,
};

struct toast_notification_history
{
    IToastNotificationHistory IToastNotificationHistory_iface;
    LONG ref;
};

static inline struct toast_notification_history *impl_from_IToastNotificationHistory( IToastNotificationHistory *iface )
{
    return CONTAINING_RECORD( iface, struct toast_notification_history, IToastNotificationHistory_iface );
}

static HRESULT WINAPI toast_notification_history_QueryInterface( IToastNotificationHistory *iface, REFIID iid, void **out )
{
    struct toast_notification_history *impl = impl_from_IToastNotificationHistory( iface );

    TRACE( "(%p, %s, %p)\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown )
            || IsEqualGUID( iid, &IID_IInspectable )
	    || IsEqualGUID( iid, &IID_IToastNotificationHistory ))
    {
        IToastNotifier_AddRef( (*out = &impl->IToastNotificationHistory_iface) );
        return S_OK;
    }

    *out = NULL;
    FIXME( "%s not implemented, returning E_NOINTERFACE\n", debugstr_guid( iid ) );
    return E_NOINTERFACE;
}

static ULONG WINAPI toast_notification_history_AddRef( IToastNotificationHistory *iface )
{
    struct toast_notification_history *impl = impl_from_IToastNotificationHistory( iface );
    TRACE( "(%p)\n", iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI toast_notification_history_Release( IToastNotificationHistory *iface )
{
    struct toast_notification_history *impl = impl_from_IToastNotificationHistory( iface );
    ULONG ref;

    TRACE( "(%p)\n", iface );

    ref = InterlockedDecrement( &impl->ref );
    if (!ref) free( iface );
    return ref;
}

static HRESULT WINAPI toast_notification_history_GetIids( IToastNotificationHistory *iface, ULONG *iids_count, IID **iids )
{
    FIXME( "(%p, %p, %p): stub!\n", iface, iids_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI toast_notification_history_GetRuntimeClassName( IToastNotificationHistory *iface, HSTRING *out )
{
    FIXME( "(%p, %p): stub!\n", iface, out );
    return E_NOTIMPL;
}

static HRESULT WINAPI toast_notification_history_GetTrustLevel( IToastNotificationHistory *iface, TrustLevel *level )
{
    FIXME( "(%p, %p): stub!\n", iface, level );
    return E_NOTIMPL;
}

static HRESULT WINAPI toast_notification_history_RemoveGroup( IToastNotificationHistory *iface, HSTRING group)
{
    FIXME( "(%p, %s): stub!\n", iface, debugstr_hstring(group) );
    return E_NOTIMPL;
}

static HRESULT WINAPI toast_notification_history_RemoveGroupWithId( IToastNotificationHistory *iface, HSTRING group, HSTRING id )
{
    FIXME( "(%p, %s, %s): stub!\n", iface, debugstr_hstring(group), debugstr_hstring(id) );
    return E_NOTIMPL;
}

static HRESULT WINAPI toast_notification_history_RemoveGroupedTagWithId( IToastNotificationHistory *iface, HSTRING tag, HSTRING group, HSTRING id )
{
    FIXME( "(%p, %s, %s, %s): stub!\n", iface, debugstr_hstring(tag), debugstr_hstring(group), debugstr_hstring(id) );
    return E_NOTIMPL;
}

static HRESULT WINAPI toast_notification_history_RemoveGroupedTag( IToastNotificationHistory *iface, HSTRING tag, HSTRING group )
{
    FIXME( "(%p, %s, %s): stub!\n", iface, debugstr_hstring(tag), debugstr_hstring(group) );
    return E_NOTIMPL;
}

static HRESULT WINAPI toast_notification_history_Remove( IToastNotificationHistory *iface, HSTRING tag )
{
    FIXME( "(%p, %s): stub!\n", iface, debugstr_hstring(tag) );
    return E_NOTIMPL;
}

static HRESULT WINAPI toast_notification_history_Clear( IToastNotificationHistory *iface )
{
    FIXME( "(%p): stub!\n", iface );
    return E_NOTIMPL;
}

static HRESULT WINAPI toast_notification_history_ClearWithId( IToastNotificationHistory *iface, HSTRING id )
{
    FIXME( "(%p, %s): stub!\n", iface, debugstr_hstring(id) );
    return E_NOTIMPL;
}

static const IToastNotificationHistoryVtbl toast_notification_history_vtbl =
{
    toast_notification_history_QueryInterface,
    toast_notification_history_AddRef,
    toast_notification_history_Release,
    toast_notification_history_GetIids,
    toast_notification_history_GetRuntimeClassName,
    toast_notification_history_GetTrustLevel,
    toast_notification_history_RemoveGroup,
    toast_notification_history_RemoveGroupWithId,
    toast_notification_history_RemoveGroupedTagWithId,
    toast_notification_history_RemoveGroupedTag,
    toast_notification_history_Remove,
    toast_notification_history_Clear,
    toast_notification_history_ClearWithId,
};

static HRESULT create_toast_notification_history( IToastNotificationHistory **out )
{
    struct toast_notification_history *impl;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;

    impl->IToastNotificationHistory_iface.lpVtbl = &toast_notification_history_vtbl;
    impl->ref = 1;
    *out = &impl->IToastNotificationHistory_iface;
    return S_OK;
}

DEFINE_IINSPECTABLE( toast_manager_statics2, IToastNotificationManagerStatics2, struct toast_manager_statics, IActivationFactory_iface );

static HRESULT WINAPI toast_manager_statics2_get_History( IToastNotificationManagerStatics2 *iface, IToastNotificationHistory **out )
{
    TRACE( "(%p, %p)\n", iface, out );

    return create_toast_notification_history( out );
}

static const IToastNotificationManagerStatics2Vtbl toast_manager_statics2_vtbl =
{
    /* IUnknown */
    toast_manager_statics2_QueryInterface,
    toast_manager_statics2_AddRef,
    toast_manager_statics2_Release,
    /* IInspectable */
    toast_manager_statics2_GetIids,
    toast_manager_statics2_GetRuntimeClassName,
    toast_manager_statics2_GetTrustLevel,
    /* IToastNotificationManagerStatics2 */
    toast_manager_statics2_get_History,
};

static struct toast_manager_statics toast_manager_statics =
{
    { &toast_manager_factory_vtbl },
    { &toast_manager_statics_vtbl },
    { &toast_manager_statics2_vtbl },
    1
};

IActivationFactory *toast_manager_factory = &toast_manager_statics.IActivationFactory_iface;

struct toast_factory
{
    IActivationFactory IActivationFactory_iface;
    IToastNotificationFactory IToastNotificationFactory_iface;
    LONG ref;
};

static inline struct toast_factory *impl_toast_factory_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct toast_factory, IActivationFactory_iface );
}

static HRESULT WINAPI toast_act_factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct toast_factory *impl = impl_toast_factory_from_IActivationFactory( iface );

    TRACE( "(%p, %s, %p)\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IActivationFactory ))
    {
        IActivationFactory_AddRef( (*out = &impl->IActivationFactory_iface) );
        return S_OK;
    }
    if (IsEqualGUID( iid, &IID_IToastNotificationFactory ))
    {
        IToastNotificationFactory_AddRef( (*out = &impl->IToastNotificationFactory_iface) );
        return S_OK;
    }

    *out = NULL;
    FIXME( "%s not implemented, returning E_NOINTERFACE\n", debugstr_guid( iid ) );
    return E_NOINTERFACE;
}

static ULONG WINAPI toast_act_factory_AddRef( IActivationFactory *iface )
{
    struct toast_factory *impl = impl_toast_factory_from_IActivationFactory( iface );
    TRACE( "(%p)\n", iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI toast_act_factory_Release( IActivationFactory *iface )
{
    struct toast_factory *impl = impl_toast_factory_from_IActivationFactory( iface );
    TRACE( "(%p)\n", iface );
    return InterlockedDecrement( &impl->ref );
}

static HRESULT WINAPI toast_act_factory_GetIids( IActivationFactory *iface, ULONG *iids_count, IID **iids )
{
    FIXME( "(%p, %p, %p): stub!\n", iface, iids_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI toast_act_factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *name )
{
    FIXME( "(%p, %p): stub!\n", iface, name );
    return E_NOTIMPL;
}

static HRESULT WINAPI toast_act_factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *level )
{
    FIXME( "(%p, %p): stub!\n", iface, level );
    return E_NOTIMPL;
}

static HRESULT WINAPI toast_act_factory_ActivateInstance( IActivationFactory *iface, IInspectable **out )
{
    FIXME( "(%p, %p): stub!\n", iface, out );
    return E_NOTIMPL;
}

static const IActivationFactoryVtbl toast_act_factory_vtbl =
{
    /* IUnknown */
    toast_act_factory_QueryInterface,
    toast_act_factory_AddRef,
    toast_act_factory_Release,
    /* IInspectable */
    toast_act_factory_GetIids,
    toast_act_factory_GetRuntimeClassName,
    toast_act_factory_GetTrustLevel,
    /* IActivactionFactory */
    toast_act_factory_ActivateInstance
};

DEFINE_IINSPECTABLE( toast_factory, IToastNotificationFactory, struct toast_factory, IActivationFactory_iface );

static HRESULT WINAPI toast_factory_CreateToastNotification( IToastNotificationFactory *iface, IXmlDocument *content, IToastNotification **out )
{
    TRACE( "(%p, %p, %p)\n", iface, content, out );
    return toast_create( content, out );
}

static const IToastNotificationFactoryVtbl toast_factory_vtbl =
{
    /* IUnknown */
    toast_factory_QueryInterface,
    toast_factory_AddRef,
    toast_factory_Release,
    /* IInspectable */
    toast_factory_GetIids,
    toast_factory_GetRuntimeClassName,
    toast_factory_GetTrustLevel,
    /* IToastNotificationFactory */
    toast_factory_CreateToastNotification
};

static struct toast_factory toast_factory =
{
    { &toast_act_factory_vtbl },
    { &toast_factory_vtbl },
    1
};

IActivationFactory *toast_notification_factory = &toast_factory.IActivationFactory_iface;

/* The scheduled notifications: nothing can be scheduled here, so there are none. One object each, without state. */
static HRESULT WINAPI empty_iterator_QueryInterface( IIterator_ScheduledToastNotification *iface, REFIID iid, void **out )
{
    TRACE( "(%p, %s, %p)\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IIterator_ScheduledToastNotification ))
    {
        *out = iface;
        return S_OK;
    }

    *out = NULL;
    FIXME( "%s not implemented, returning E_NOINTERFACE\n", debugstr_guid( iid ) );
    return E_NOINTERFACE;
}

static ULONG WINAPI empty_iterator_AddRef( IIterator_ScheduledToastNotification *iface )
{
    return 2;
}

static ULONG WINAPI empty_iterator_Release( IIterator_ScheduledToastNotification *iface )
{
    return 1;
}

static HRESULT WINAPI empty_iterator_GetIids( IIterator_ScheduledToastNotification *iface, ULONG *iids_count, IID **iids )
{
    FIXME( "(%p, %p, %p): stub!\n", iface, iids_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI empty_iterator_GetRuntimeClassName( IIterator_ScheduledToastNotification *iface, HSTRING *out )
{
    static const WCHAR name[] = L"Windows.Foundation.Collections.IIterator`1<Windows.UI.Notifications.ScheduledToastNotification>";
    TRACE( "(%p, %p)\n", iface, out );
    return WindowsCreateString( name, ARRAY_SIZE( name ) - 1, out );
}

static HRESULT WINAPI empty_iterator_GetTrustLevel( IIterator_ScheduledToastNotification *iface, TrustLevel *level )
{
    TRACE( "(%p, %p)\n", iface, level );
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI empty_iterator_get_Current( IIterator_ScheduledToastNotification *iface, IScheduledToastNotification **value )
{
    TRACE( "(%p, %p)\n", iface, value );
    *value = NULL;
    return E_BOUNDS;
}

static HRESULT WINAPI empty_iterator_get_HasCurrent( IIterator_ScheduledToastNotification *iface, boolean *value )
{
    TRACE( "(%p, %p)\n", iface, value );
    *value = FALSE;
    return S_OK;
}

static HRESULT WINAPI empty_iterator_MoveNext( IIterator_ScheduledToastNotification *iface, boolean *value )
{
    TRACE( "(%p, %p)\n", iface, value );
    *value = FALSE;
    return E_BOUNDS;   /* as measured on Windows 11, for an iterator that is at its end already */
}

static HRESULT WINAPI empty_iterator_GetMany( IIterator_ScheduledToastNotification *iface, UINT32 size,
                                              IScheduledToastNotification **items, UINT32 *count )
{
    TRACE( "(%p, %u, %p, %p)\n", iface, size, items, count );
    *count = 0;
    return S_OK;
}

static const IIterator_ScheduledToastNotificationVtbl empty_iterator_vtbl =
{
    /* IUnknown */
    empty_iterator_QueryInterface,
    empty_iterator_AddRef,
    empty_iterator_Release,
    /* IInspectable */
    empty_iterator_GetIids,
    empty_iterator_GetRuntimeClassName,
    empty_iterator_GetTrustLevel,
    /* IIterator<ScheduledToastNotification> */
    empty_iterator_get_Current,
    empty_iterator_get_HasCurrent,
    empty_iterator_MoveNext,
    empty_iterator_GetMany,
};

static IIterator_ScheduledToastNotification empty_iterator = { &empty_iterator_vtbl };

static IIterable_ScheduledToastNotification empty_iterable;

static HRESULT WINAPI empty_view_QueryInterface( IVectorView_ScheduledToastNotification *iface, REFIID iid, void **out )
{
    TRACE( "(%p, %s, %p)\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IVectorView_ScheduledToastNotification ))
    {
        *out = iface;
        return S_OK;
    }
    if (IsEqualGUID( iid, &IID_IIterable_ScheduledToastNotification ))
    {
        *out = &empty_iterable;
        return S_OK;
    }

    *out = NULL;
    FIXME( "%s not implemented, returning E_NOINTERFACE\n", debugstr_guid( iid ) );
    return E_NOINTERFACE;
}

static ULONG WINAPI empty_view_AddRef( IVectorView_ScheduledToastNotification *iface )
{
    return 2;
}

static ULONG WINAPI empty_view_Release( IVectorView_ScheduledToastNotification *iface )
{
    return 1;
}

static HRESULT WINAPI empty_view_GetIids( IVectorView_ScheduledToastNotification *iface, ULONG *iids_count, IID **iids )
{
    FIXME( "(%p, %p, %p): stub!\n", iface, iids_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI empty_view_GetRuntimeClassName( IVectorView_ScheduledToastNotification *iface, HSTRING *out )
{
    static const WCHAR name[] = L"Windows.Foundation.Collections.IVectorView`1<Windows.UI.Notifications.ScheduledToastNotification>";
    TRACE( "(%p, %p)\n", iface, out );
    return WindowsCreateString( name, ARRAY_SIZE( name ) - 1, out );
}

static HRESULT WINAPI empty_view_GetTrustLevel( IVectorView_ScheduledToastNotification *iface, TrustLevel *level )
{
    TRACE( "(%p, %p)\n", iface, level );
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI empty_view_GetAt( IVectorView_ScheduledToastNotification *iface, UINT32 index, IScheduledToastNotification **value )
{
    TRACE( "(%p, %u, %p)\n", iface, index, value );
    *value = NULL;
    return E_BOUNDS;
}

static HRESULT WINAPI empty_view_get_Size( IVectorView_ScheduledToastNotification *iface, UINT32 *value )
{
    TRACE( "(%p, %p)\n", iface, value );
    *value = 0;
    return S_OK;
}

static HRESULT WINAPI empty_view_IndexOf( IVectorView_ScheduledToastNotification *iface, IScheduledToastNotification *element,
                                          UINT32 *index, BOOLEAN *found )
{
    TRACE( "(%p, %p, %p, %p)\n", iface, element, index, found );
    *index = 0;
    *found = FALSE;
    return S_OK;
}

static HRESULT WINAPI empty_view_GetMany( IVectorView_ScheduledToastNotification *iface, UINT32 start, UINT32 size,
                                          IScheduledToastNotification **items, UINT32 *count )
{
    TRACE( "(%p, %u, %u, %p, %p)\n", iface, start, size, items, count );
    *count = 0;
    return start ? E_BOUNDS : S_OK;
}

static const IVectorView_ScheduledToastNotificationVtbl empty_view_vtbl =
{
    /* IUnknown */
    empty_view_QueryInterface,
    empty_view_AddRef,
    empty_view_Release,
    /* IInspectable */
    empty_view_GetIids,
    empty_view_GetRuntimeClassName,
    empty_view_GetTrustLevel,
    /* IVectorView<ScheduledToastNotification> */
    empty_view_GetAt,
    empty_view_get_Size,
    empty_view_IndexOf,
    empty_view_GetMany,
};

static IVectorView_ScheduledToastNotification empty_view = { &empty_view_vtbl };

static HRESULT WINAPI empty_iterable_QueryInterface( IIterable_ScheduledToastNotification *iface, REFIID iid, void **out )
{
    TRACE( "(%p, %s, %p)\n", iface, debugstr_guid( iid ), out );

    return IVectorView_ScheduledToastNotification_QueryInterface( &empty_view, iid, out );
}

static ULONG WINAPI empty_iterable_AddRef( IIterable_ScheduledToastNotification *iface )
{
    return 2;
}

static ULONG WINAPI empty_iterable_Release( IIterable_ScheduledToastNotification *iface )
{
    return 1;
}

static HRESULT WINAPI empty_iterable_GetIids( IIterable_ScheduledToastNotification *iface, ULONG *iids_count, IID **iids )
{
    FIXME( "(%p, %p, %p): stub!\n", iface, iids_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI empty_iterable_GetRuntimeClassName( IIterable_ScheduledToastNotification *iface, HSTRING *out )
{
    static const WCHAR name[] = L"Windows.Foundation.Collections.IVectorView`1<Windows.UI.Notifications.ScheduledToastNotification>";
    TRACE( "(%p, %p)\n", iface, out );
    return WindowsCreateString( name, ARRAY_SIZE( name ) - 1, out );
}

static HRESULT WINAPI empty_iterable_GetTrustLevel( IIterable_ScheduledToastNotification *iface, TrustLevel *level )
{
    TRACE( "(%p, %p)\n", iface, level );
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI empty_iterable_First( IIterable_ScheduledToastNotification *iface, IIterator_ScheduledToastNotification **value )
{
    TRACE( "(%p, %p)\n", iface, value );
    *value = &empty_iterator;
    return S_OK;
}

static const IIterable_ScheduledToastNotificationVtbl empty_iterable_vtbl =
{
    /* IUnknown */
    empty_iterable_QueryInterface,
    empty_iterable_AddRef,
    empty_iterable_Release,
    /* IInspectable */
    empty_iterable_GetIids,
    empty_iterable_GetRuntimeClassName,
    empty_iterable_GetTrustLevel,
    /* IIterable<ScheduledToastNotification> */
    empty_iterable_First,
};

static IIterable_ScheduledToastNotification empty_iterable = { &empty_iterable_vtbl };

struct toast_notifier
{
    IToastNotifier IToastNotifier_iface;
    HSTRING id;                 /* the name a program gave (CreateToastNotifierWithId), NULL for the calling application's */
    LONG ref;
};

static inline struct toast_notifier *impl_from_IToastNotifier( IToastNotifier *iface )
{
    return CONTAINING_RECORD( iface, struct toast_notifier, IToastNotifier_iface );
}

static HRESULT WINAPI toast_notifier_QueryInterface( IToastNotifier *iface, REFIID iid, void **out )
{
    struct toast_notifier *impl = impl_from_IToastNotifier( iface );

    TRACE( "(%p, %s, %p)\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IToastNotifier ))
    {
        IToastNotifier_AddRef( (*out = &impl->IToastNotifier_iface) );
        return S_OK;
    }

    *out = NULL;
    FIXME( "%s not implemented, returning E_NOINTERFACE\n", debugstr_guid( iid ) );
    return E_NOINTERFACE;
}

static ULONG WINAPI toast_notifier_AddRef( IToastNotifier *iface )
{
    struct toast_notifier *impl = impl_from_IToastNotifier( iface );
    TRACE( "(%p)\n", iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI toast_notifier_Release( IToastNotifier *iface )
{
    struct toast_notifier *impl = impl_from_IToastNotifier( iface );
    ULONG ref;

    TRACE( "(%p)\n", iface );

    ref = InterlockedDecrement( &impl->ref );
    if (!ref)
    {
        WindowsDeleteString( impl->id );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI toast_notifier_GetIids( IToastNotifier *iface, ULONG *iids_count, IID **iids )
{
    FIXME( "(%p, %p, %p): stub!\n", iface, iids_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI toast_notifier_GetRuntimeClassName( IToastNotifier *iface, HSTRING *out )
{
    static const WCHAR *name = RuntimeClass_Windows_UI_Notifications_ToastNotifier;
    TRACE( "(%p, %p)\n", iface, out );
    return WindowsCreateString( name, wcslen( name ), out );
}

static HRESULT WINAPI toast_notifier_GetTrustLevel( IToastNotifier *iface, TrustLevel *level )
{
    TRACE( "(%p, %p)\n", iface, level );
    *level = BaseTrust;
    return S_OK;
}

/* The id to give the shell, NULL for an application, whose token says who it is. A desktop program's must be registered. */
static HRESULT get_shell_id( struct toast_notifier *impl, const WCHAR **id )
{
    UINT32 len = 0;

    *id = NULL;
    if (GetCurrentPackageFullName( &len, NULL ) != APPMODEL_ERROR_NO_PACKAGE) return S_OK;
    *id = WindowsGetStringRawBuffer( impl->id, NULL );
    return shell_id_registered( *id ) ? S_OK : HRESULT_FROM_WIN32( ERROR_NOT_FOUND );
}

static HRESULT WINAPI toast_notifier_Show( IToastNotifier *iface, IToastNotification *notification )
{
    struct toast *toast = unsafe_impl_from_IToastNotification( notification );
    const WCHAR *id;
    HRESULT hr;

    TRACE( "(%p, %p)\n", iface, notification );

    if (!toast) return E_INVALIDARG;
    if (FAILED(hr = get_shell_id( impl_from_IToastNotifier( iface ), &id ))) return hr;
    return shell_show_toast( id, toast );
}

static HRESULT WINAPI toast_notifier_Hide( IToastNotifier *iface, IToastNotification *notification )
{
    struct toast *toast = unsafe_impl_from_IToastNotification( notification );

    TRACE( "(%p, %p)\n", iface, notification );

    if (!toast) return E_INVALIDARG;
    return shell_hide_toast( toast );
}

static HRESULT WINAPI toast_notifier_get_Setting( IToastNotifier *iface, NotificationSetting *setting )
{
    const WCHAR *id;
    HRESULT hr;

    TRACE( "(%p, %p)\n", iface, setting );

    if (!setting) return E_POINTER;
    if (FAILED(hr = get_shell_id( impl_from_IToastNotifier( iface ), &id ))) return hr;
    return shell_get_setting( id, setting );
}

static HRESULT WINAPI toast_notifier_AddToSchedule( IToastNotifier *iface, IScheduledToastNotification *scheduled )
{
    FIXME( "(%p, %p): stub!\n", iface, scheduled );
    return E_NOTIMPL;
}

static HRESULT WINAPI toast_notifier_RemoveFromSchedule( IToastNotifier *iface, IScheduledToastNotification *scheduled )
{
    FIXME( "(%p, %p): stub!\n", iface, scheduled );
    return E_NOTIMPL;
}

static HRESULT WINAPI toast_notifier_GetScheduledToastNotifications( IToastNotifier *iface, IVectorView_ScheduledToastNotification **notifications )
{
    TRACE( "(%p, %p)\n", iface, notifications );
    *notifications = &empty_view;
    return S_OK;
}

static const IToastNotifierVtbl toast_notifier_vtbl =
{
    /* IUnknown */
    toast_notifier_QueryInterface,
    toast_notifier_AddRef,
    toast_notifier_Release,
    /* IInspectable */
    toast_notifier_GetIids,
    toast_notifier_GetRuntimeClassName,
    toast_notifier_GetTrustLevel,
    /* IToastNotifier */
    toast_notifier_Show,
    toast_notifier_Hide,
    toast_notifier_get_Setting,
    toast_notifier_AddToSchedule,
    toast_notifier_RemoveFromSchedule,
    toast_notifier_GetScheduledToastNotifications
};

static HRESULT create_toast_notifier( HSTRING id, IToastNotifier **out )
{
    struct toast_notifier *impl;
    HRESULT hr;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;

    impl->IToastNotifier_iface.lpVtbl = &toast_notifier_vtbl;
    if (FAILED(hr = WindowsDuplicateString( id, &impl->id )))
    {
        free( impl );
        return hr;
    }
    impl->ref = 1;
    *out = &impl->IToastNotifier_iface;
    return S_OK;
}

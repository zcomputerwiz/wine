/*
 * Windows.UI.Notifications.BadgeUpdateManager, BadgeUpdater and BadgeNotification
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

/* The number or glyph on an application's taskbar button. The taskbar does not show them yet, so an update succeeds and is not
 * seen, as with badges turned off in Windows' settings. */

#define COBJMACROS
#include <stdarg.h>
#include <stdlib.h>
#include <windef.h>
#include <winbase.h>
#include <roapi.h>
#include <winstring.h>
#include <appmodel.h>

#include "private.h"

#include <wine/debug.h>

WINE_DEFAULT_DEBUG_CHANNEL(wpnapps);

/* ---- BadgeNotification ---- */

struct badge
{
    IBadgeNotification IBadgeNotification_iface;
    LONG ref;
    IXmlDocument *content;
    SRWLOCK lock;
    IReference_DateTime *expiration;
};

static inline struct badge *impl_from_IBadgeNotification( IBadgeNotification *iface )
{
    return CONTAINING_RECORD( iface, struct badge, IBadgeNotification_iface );
}

static HRESULT WINAPI badge_QueryInterface( IBadgeNotification *iface, REFIID iid, void **out )
{
    TRACE( "(%p, %s, %p)\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IBadgeNotification ))
    {
        *out = iface;
        IBadgeNotification_AddRef( iface );
        return S_OK;
    }
    FIXME( "%s not implemented, returning E_NOINTERFACE\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI badge_AddRef( IBadgeNotification *iface )
{
    return InterlockedIncrement( &impl_from_IBadgeNotification( iface )->ref );
}

static ULONG WINAPI badge_Release( IBadgeNotification *iface )
{
    struct badge *impl = impl_from_IBadgeNotification( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        IXmlDocument_Release( impl->content );
        if (impl->expiration) IReference_DateTime_Release( impl->expiration );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI badge_GetIids( IBadgeNotification *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "(%p, %p, %p): stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI badge_GetRuntimeClassName( IBadgeNotification *iface, HSTRING *name )
{
    const WCHAR *str = RuntimeClass_Windows_UI_Notifications_BadgeNotification;
    return WindowsCreateString( str, wcslen( str ), name );
}

static HRESULT WINAPI badge_GetTrustLevel( IBadgeNotification *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI badge_get_Content( IBadgeNotification *iface, IXmlDocument **value )
{
    TRACE( "(%p, %p)\n", iface, value );

    if (!value) return E_POINTER;
    *value = impl_from_IBadgeNotification( iface )->content;
    IXmlDocument_AddRef( *value );
    return S_OK;
}

static HRESULT WINAPI badge_put_ExpirationTime( IBadgeNotification *iface, IReference_DateTime *value )
{
    struct badge *impl = impl_from_IBadgeNotification( iface );
    IReference_DateTime *old;

    TRACE( "(%p, %p)\n", iface, value );

    if (value) IReference_DateTime_AddRef( value );
    AcquireSRWLockExclusive( &impl->lock );
    old = impl->expiration;
    impl->expiration = value;
    ReleaseSRWLockExclusive( &impl->lock );
    if (old) IReference_DateTime_Release( old );
    return S_OK;
}

static HRESULT WINAPI badge_get_ExpirationTime( IBadgeNotification *iface, IReference_DateTime **value )
{
    struct badge *impl = impl_from_IBadgeNotification( iface );

    TRACE( "(%p, %p)\n", iface, value );

    if (!value) return E_POINTER;
    AcquireSRWLockShared( &impl->lock );
    if ((*value = impl->expiration)) IReference_DateTime_AddRef( *value );
    ReleaseSRWLockShared( &impl->lock );
    return S_OK;
}

static const IBadgeNotificationVtbl badge_vtbl =
{
    /* IUnknown */
    badge_QueryInterface,
    badge_AddRef,
    badge_Release,
    /* IInspectable */
    badge_GetIids,
    badge_GetRuntimeClassName,
    badge_GetTrustLevel,
    /* IBadgeNotification */
    badge_get_Content,
    badge_put_ExpirationTime,
    badge_get_ExpirationTime,
};

/* ---- BadgeUpdater ---- */

struct updater
{
    IBadgeUpdater IBadgeUpdater_iface;
    LONG ref;
};

static inline struct updater *impl_from_IBadgeUpdater( IBadgeUpdater *iface )
{
    return CONTAINING_RECORD( iface, struct updater, IBadgeUpdater_iface );
}

static HRESULT WINAPI updater_QueryInterface( IBadgeUpdater *iface, REFIID iid, void **out )
{
    TRACE( "(%p, %s, %p)\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IBadgeUpdater ))
    {
        *out = iface;
        IBadgeUpdater_AddRef( iface );
        return S_OK;
    }
    FIXME( "%s not implemented, returning E_NOINTERFACE\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI updater_AddRef( IBadgeUpdater *iface )
{
    return InterlockedIncrement( &impl_from_IBadgeUpdater( iface )->ref );
}

static ULONG WINAPI updater_Release( IBadgeUpdater *iface )
{
    struct updater *impl = impl_from_IBadgeUpdater( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref) free( impl );
    return ref;
}

static HRESULT WINAPI updater_GetIids( IBadgeUpdater *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "(%p, %p, %p): stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI updater_GetRuntimeClassName( IBadgeUpdater *iface, HSTRING *name )
{
    const WCHAR *str = RuntimeClass_Windows_UI_Notifications_BadgeUpdater;
    return WindowsCreateString( str, wcslen( str ), name );
}

static HRESULT WINAPI updater_GetTrustLevel( IBadgeUpdater *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI updater_Update( IBadgeUpdater *iface, IBadgeNotification *notification )
{
    static LONG once;

    TRACE( "(%p, %p)\n", iface, notification );

    if (!notification) return E_INVALIDARG;
    if (!InterlockedExchange( &once, 1 )) FIXME( "badges are not shown\n" );
    return S_OK;
}

static HRESULT WINAPI updater_Clear( IBadgeUpdater *iface )
{
    TRACE( "(%p)\n", iface );
    return S_OK;
}

static HRESULT WINAPI updater_StartPeriodicUpdate( IBadgeUpdater *iface, IUriRuntimeClass *uri, PeriodicUpdateRecurrence interval )
{
    FIXME( "(%p, %p, %d): stub!\n", iface, uri, interval );
    return E_NOTIMPL;
}

static HRESULT WINAPI updater_StartPeriodicUpdateAtTime( IBadgeUpdater *iface, IUriRuntimeClass *uri, DateTime start,
                                                         PeriodicUpdateRecurrence interval )
{
    FIXME( "(%p, %p, %#I64x, %d): stub!\n", iface, uri, start.UniversalTime, interval );
    return E_NOTIMPL;
}

static HRESULT WINAPI updater_StopPeriodicUpdate( IBadgeUpdater *iface )
{
    TRACE( "(%p)\n", iface );
    return S_OK;
}

static const IBadgeUpdaterVtbl updater_vtbl =
{
    /* IUnknown */
    updater_QueryInterface,
    updater_AddRef,
    updater_Release,
    /* IInspectable */
    updater_GetIids,
    updater_GetRuntimeClassName,
    updater_GetTrustLevel,
    /* IBadgeUpdater */
    updater_Update,
    updater_Clear,
    updater_StartPeriodicUpdate,
    updater_StartPeriodicUpdateAtTime,
    updater_StopPeriodicUpdate,
};

static HRESULT updater_create( IBadgeUpdater **out )
{
    struct updater *impl;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IBadgeUpdater_iface.lpVtbl = &updater_vtbl;
    impl->ref = 1;
    *out = &impl->IBadgeUpdater_iface;
    return S_OK;
}

/* ---- the factories of BadgeUpdateManager and BadgeNotification ---- */

struct badge_statics
{
    IActivationFactory IActivationFactory_iface;
    IBadgeUpdateManagerStatics IBadgeUpdateManagerStatics_iface;
    IBadgeNotificationFactory IBadgeNotificationFactory_iface;
    BOOL manager;       /* which of the two it is */
    LONG ref;
};

static inline struct badge_statics *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct badge_statics, IActivationFactory_iface );
}

static HRESULT WINAPI badge_factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct badge_statics *impl = impl_from_IActivationFactory( iface );

    TRACE( "(%p, %s, %p)\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IActivationFactory ))
        *out = &impl->IActivationFactory_iface;
    else if (impl->manager && IsEqualGUID( iid, &IID_IBadgeUpdateManagerStatics ))
        *out = &impl->IBadgeUpdateManagerStatics_iface;
    else if (!impl->manager && IsEqualGUID( iid, &IID_IBadgeNotificationFactory ))
        *out = &impl->IBadgeNotificationFactory_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IActivationFactory_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI badge_factory_AddRef( IActivationFactory *iface )
{
    return InterlockedIncrement( &impl_from_IActivationFactory( iface )->ref );
}

static ULONG WINAPI badge_factory_Release( IActivationFactory *iface )
{
    return InterlockedDecrement( &impl_from_IActivationFactory( iface )->ref );
}

static HRESULT WINAPI badge_factory_GetIids( IActivationFactory *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "(%p, %p, %p): stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI badge_factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *name )
{
    FIXME( "(%p, %p): stub!\n", iface, name );
    return E_NOTIMPL;
}

static HRESULT WINAPI badge_factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *level )
{
    FIXME( "(%p, %p): stub!\n", iface, level );
    return E_NOTIMPL;
}

static HRESULT WINAPI badge_factory_ActivateInstance( IActivationFactory *iface, IInspectable **out )
{
    TRACE( "(%p, %p)\n", iface, out );
    *out = NULL;
    return E_NOTIMPL;
}

static const IActivationFactoryVtbl badge_factory_vtbl =
{
    /* IUnknown */
    badge_factory_QueryInterface,
    badge_factory_AddRef,
    badge_factory_Release,
    /* IInspectable */
    badge_factory_GetIids,
    badge_factory_GetRuntimeClassName,
    badge_factory_GetTrustLevel,
    /* IActivationFactory */
    badge_factory_ActivateInstance,
};

DEFINE_IINSPECTABLE( manager_statics, IBadgeUpdateManagerStatics, struct badge_statics, IActivationFactory_iface )

static HRESULT WINAPI manager_statics_CreateBadgeUpdaterForApplication( IBadgeUpdateManagerStatics *iface, IBadgeUpdater **out )
{
    UINT32 len = 0;

    TRACE( "(%p, %p)\n", iface, out );

    *out = NULL;
    /* the calling application's: a program without a package has none, as with its toast notifier */
    if (GetCurrentPackageFullName( &len, NULL ) == APPMODEL_ERROR_NO_PACKAGE) return HRESULT_FROM_WIN32( ERROR_NOT_FOUND );
    return updater_create( out );
}

static HRESULT WINAPI manager_statics_CreateBadgeUpdaterForApplicationWithId( IBadgeUpdateManagerStatics *iface, HSTRING id, IBadgeUpdater **out )
{
    TRACE( "(%p, %s, %p)\n", iface, debugstr_hstring( id ), out );

    *out = NULL;
    if (!id) return E_INVALIDARG;
    return updater_create( out );
}

static HRESULT WINAPI manager_statics_CreateBadgeUpdaterForSecondaryTile( IBadgeUpdateManagerStatics *iface, HSTRING id, IBadgeUpdater **out )
{
    FIXME( "(%p, %s, %p): stub!\n", iface, debugstr_hstring( id ), out );
    *out = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI manager_statics_GetTemplateContent( IBadgeUpdateManagerStatics *iface, BadgeTemplateType type, IXmlDocument **out )
{
    TRACE( "(%p, %d, %p)\n", iface, type, out );

    *out = NULL;
    if (type != BadgeTemplateType_BadgeGlyph && type != BadgeTemplateType_BadgeNumber) return E_INVALIDARG;
    return xml_document_create( L"<badge value=\"\"/>", out );
}

static const IBadgeUpdateManagerStaticsVtbl manager_statics_vtbl =
{
    /* IUnknown */
    manager_statics_QueryInterface,
    manager_statics_AddRef,
    manager_statics_Release,
    /* IInspectable */
    manager_statics_GetIids,
    manager_statics_GetRuntimeClassName,
    manager_statics_GetTrustLevel,
    /* IBadgeUpdateManagerStatics */
    manager_statics_CreateBadgeUpdaterForApplication,
    manager_statics_CreateBadgeUpdaterForApplicationWithId,
    manager_statics_CreateBadgeUpdaterForSecondaryTile,
    manager_statics_GetTemplateContent,
};

DEFINE_IINSPECTABLE( notification_statics, IBadgeNotificationFactory, struct badge_statics, IActivationFactory_iface )

static HRESULT WINAPI notification_statics_CreateBadgeNotification( IBadgeNotificationFactory *iface, IXmlDocument *content, IBadgeNotification **out )
{
    struct badge *impl;

    TRACE( "(%p, %p, %p)\n", iface, content, out );

    *out = NULL;
    if (!content) return E_INVALIDARG;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IBadgeNotification_iface.lpVtbl = &badge_vtbl;
    impl->ref = 1;
    impl->content = content;
    IXmlDocument_AddRef( content );
    InitializeSRWLock( &impl->lock );
    *out = &impl->IBadgeNotification_iface;
    return S_OK;
}

static const IBadgeNotificationFactoryVtbl notification_statics_vtbl =
{
    /* IUnknown */
    notification_statics_QueryInterface,
    notification_statics_AddRef,
    notification_statics_Release,
    /* IInspectable */
    notification_statics_GetIids,
    notification_statics_GetRuntimeClassName,
    notification_statics_GetTrustLevel,
    /* IBadgeNotificationFactory */
    notification_statics_CreateBadgeNotification,
};

static struct badge_statics badge_manager = { {&badge_factory_vtbl}, {&manager_statics_vtbl}, {&notification_statics_vtbl}, TRUE, 1 };
static struct badge_statics badge_notification = { {&badge_factory_vtbl}, {&manager_statics_vtbl}, {&notification_statics_vtbl}, FALSE, 1 };

IActivationFactory *badge_manager_factory = &badge_manager.IActivationFactory_iface;
IActivationFactory *badge_notification_factory = &badge_notification.IActivationFactory_iface;

/*
 * Windows.UI.Notifications.TileUpdateManager, TileUpdater and TileNotification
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

/* The contents of an application's live tile. The Start menu has no live tiles, as Windows 11's has none: an update succeeds and
 * is not seen, and Setting says that they are turned off. Nothing can be scheduled. */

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

/* ---- TileNotification ---- */

struct tile
{
    ITileNotification ITileNotification_iface;
    LONG ref;
    IXmlDocument *content;
    SRWLOCK lock;
    IReference_DateTime *expiration;
    HSTRING tag;
};

static inline struct tile *impl_from_ITileNotification( ITileNotification *iface )
{
    return CONTAINING_RECORD( iface, struct tile, ITileNotification_iface );
}

static HRESULT WINAPI tile_QueryInterface( ITileNotification *iface, REFIID iid, void **out )
{
    TRACE( "(%p, %s, %p)\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_ITileNotification ))
    {
        *out = iface;
        ITileNotification_AddRef( iface );
        return S_OK;
    }
    FIXME( "%s not implemented, returning E_NOINTERFACE\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI tile_AddRef( ITileNotification *iface )
{
    return InterlockedIncrement( &impl_from_ITileNotification( iface )->ref );
}

static ULONG WINAPI tile_Release( ITileNotification *iface )
{
    struct tile *impl = impl_from_ITileNotification( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        IXmlDocument_Release( impl->content );
        if (impl->expiration) IReference_DateTime_Release( impl->expiration );
        WindowsDeleteString( impl->tag );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI tile_GetIids( ITileNotification *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "(%p, %p, %p): stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI tile_GetRuntimeClassName( ITileNotification *iface, HSTRING *name )
{
    const WCHAR *str = RuntimeClass_Windows_UI_Notifications_TileNotification;
    return WindowsCreateString( str, wcslen( str ), name );
}

static HRESULT WINAPI tile_GetTrustLevel( ITileNotification *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI tile_get_Content( ITileNotification *iface, IXmlDocument **value )
{
    TRACE( "(%p, %p)\n", iface, value );

    if (!value) return E_POINTER;
    *value = impl_from_ITileNotification( iface )->content;
    IXmlDocument_AddRef( *value );
    return S_OK;
}

static HRESULT WINAPI tile_put_ExpirationTime( ITileNotification *iface, IReference_DateTime *value )
{
    struct tile *impl = impl_from_ITileNotification( iface );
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

static HRESULT WINAPI tile_get_ExpirationTime( ITileNotification *iface, IReference_DateTime **value )
{
    struct tile *impl = impl_from_ITileNotification( iface );

    TRACE( "(%p, %p)\n", iface, value );

    if (!value) return E_POINTER;
    AcquireSRWLockShared( &impl->lock );
    if ((*value = impl->expiration)) IReference_DateTime_AddRef( *value );
    ReleaseSRWLockShared( &impl->lock );
    return S_OK;
}

static HRESULT WINAPI tile_put_Tag( ITileNotification *iface, HSTRING value )
{
    struct tile *impl = impl_from_ITileNotification( iface );
    HSTRING copy, old;
    HRESULT hr;

    TRACE( "(%p, %s)\n", iface, debugstr_hstring( value ) );

    if (FAILED(hr = WindowsDuplicateString( value, &copy ))) return hr;
    AcquireSRWLockExclusive( &impl->lock );
    old = impl->tag;
    impl->tag = copy;
    ReleaseSRWLockExclusive( &impl->lock );
    WindowsDeleteString( old );
    return S_OK;
}

static HRESULT WINAPI tile_get_Tag( ITileNotification *iface, HSTRING *value )
{
    struct tile *impl = impl_from_ITileNotification( iface );
    HRESULT hr;

    TRACE( "(%p, %p)\n", iface, value );

    if (!value) return E_POINTER;
    AcquireSRWLockShared( &impl->lock );
    hr = WindowsDuplicateString( impl->tag, value );
    ReleaseSRWLockShared( &impl->lock );
    return hr;
}

static const ITileNotificationVtbl tile_vtbl =
{
    /* IUnknown */
    tile_QueryInterface,
    tile_AddRef,
    tile_Release,
    /* IInspectable */
    tile_GetIids,
    tile_GetRuntimeClassName,
    tile_GetTrustLevel,
    /* ITileNotification */
    tile_get_Content,
    tile_put_ExpirationTime,
    tile_get_ExpirationTime,
    tile_put_Tag,
    tile_get_Tag,
};

/* ---- the scheduled tiles: always none, so the list has no state and there is one, which is never freed ---- */

static HRESULT WINAPI scheduled_QueryInterface( IVectorView_ScheduledTileNotification *iface, REFIID iid, void **out )
{
    TRACE( "(%p, %s, %p)\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IVectorView_ScheduledTileNotification ))
    {
        *out = iface;
        return S_OK;
    }
    FIXME( "%s not implemented, returning E_NOINTERFACE\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI scheduled_AddRef( IVectorView_ScheduledTileNotification *iface )
{
    return 2;
}

static ULONG WINAPI scheduled_Release( IVectorView_ScheduledTileNotification *iface )
{
    return 1;
}

static HRESULT WINAPI scheduled_GetIids( IVectorView_ScheduledTileNotification *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "(%p, %p, %p): stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI scheduled_GetRuntimeClassName( IVectorView_ScheduledTileNotification *iface, HSTRING *name )
{
    static const WCHAR str[] = L"Windows.Foundation.Collections.IVectorView`1<Windows.UI.Notifications.ScheduledTileNotification>";
    return WindowsCreateString( str, ARRAY_SIZE(str) - 1, name );
}

static HRESULT WINAPI scheduled_GetTrustLevel( IVectorView_ScheduledTileNotification *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI scheduled_GetAt( IVectorView_ScheduledTileNotification *iface, UINT32 index, IScheduledTileNotification **value )
{
    *value = NULL;
    return E_BOUNDS;
}

static HRESULT WINAPI scheduled_get_Size( IVectorView_ScheduledTileNotification *iface, UINT32 *value )
{
    *value = 0;
    return S_OK;
}

static HRESULT WINAPI scheduled_IndexOf( IVectorView_ScheduledTileNotification *iface, IScheduledTileNotification *element,
                                         UINT32 *index, boolean *found )
{
    *index = 0;
    *found = FALSE;
    return S_OK;
}

static HRESULT WINAPI scheduled_GetMany( IVectorView_ScheduledTileNotification *iface, UINT32 start, UINT32 size,
                                         IScheduledTileNotification **items, UINT32 *count )
{
    *count = 0;
    return start ? E_BOUNDS : S_OK;
}

static const IVectorView_ScheduledTileNotificationVtbl scheduled_vtbl =
{
    /* IUnknown */
    scheduled_QueryInterface,
    scheduled_AddRef,
    scheduled_Release,
    /* IInspectable */
    scheduled_GetIids,
    scheduled_GetRuntimeClassName,
    scheduled_GetTrustLevel,
    /* IVectorView<ScheduledTileNotification> */
    scheduled_GetAt,
    scheduled_get_Size,
    scheduled_IndexOf,
    scheduled_GetMany,
};

static IVectorView_ScheduledTileNotification no_scheduled_tiles = { &scheduled_vtbl };

/* ---- TileUpdater ---- */

struct updater
{
    ITileUpdater ITileUpdater_iface;
    ITileUpdater2 ITileUpdater2_iface;
    LONG ref;
};

static inline struct updater *impl_from_ITileUpdater( ITileUpdater *iface )
{
    return CONTAINING_RECORD( iface, struct updater, ITileUpdater_iface );
}

static HRESULT WINAPI updater_QueryInterface( ITileUpdater *iface, REFIID iid, void **out )
{
    TRACE( "(%p, %s, %p)\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_ITileUpdater ))
    {
        *out = iface;
        ITileUpdater_AddRef( iface );
        return S_OK;
    }
    if (IsEqualGUID( iid, &IID_ITileUpdater2 ))
    {
        *out = &impl_from_ITileUpdater( iface )->ITileUpdater2_iface;
        ITileUpdater_AddRef( iface );
        return S_OK;
    }
    FIXME( "%s not implemented, returning E_NOINTERFACE\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI updater_AddRef( ITileUpdater *iface )
{
    return InterlockedIncrement( &impl_from_ITileUpdater( iface )->ref );
}

static ULONG WINAPI updater_Release( ITileUpdater *iface )
{
    struct updater *impl = impl_from_ITileUpdater( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref) free( impl );
    return ref;
}

static HRESULT WINAPI updater_GetIids( ITileUpdater *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "(%p, %p, %p): stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI updater_GetRuntimeClassName( ITileUpdater *iface, HSTRING *name )
{
    const WCHAR *str = RuntimeClass_Windows_UI_Notifications_TileUpdater;
    return WindowsCreateString( str, wcslen( str ), name );
}

static HRESULT WINAPI updater_GetTrustLevel( ITileUpdater *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI updater_Update( ITileUpdater *iface, ITileNotification *notification )
{
    static LONG once;

    TRACE( "(%p, %p)\n", iface, notification );

    if (!notification) return E_INVALIDARG;
    if (!InterlockedExchange( &once, 1 )) FIXME( "live tiles are not shown\n" );
    return S_OK;
}

static HRESULT WINAPI updater_Clear( ITileUpdater *iface )
{
    TRACE( "(%p)\n", iface );
    return S_OK;
}

static HRESULT WINAPI updater_EnableNotificationQueue( ITileUpdater *iface, boolean enable )
{
    TRACE( "(%p, %d)\n", iface, enable );
    return S_OK;
}

static HRESULT WINAPI updater_get_Setting( ITileUpdater *iface, NotificationSetting *value )
{
    TRACE( "(%p, %p)\n", iface, value );

    if (!value) return E_POINTER;
    *value = NotificationSetting_DisabledForUser;
    return S_OK;
}

static HRESULT WINAPI updater_AddToSchedule( ITileUpdater *iface, IScheduledTileNotification *notification )
{
    FIXME( "(%p, %p): stub!\n", iface, notification );
    return E_NOTIMPL;
}

static HRESULT WINAPI updater_RemoveFromSchedule( ITileUpdater *iface, IScheduledTileNotification *notification )
{
    FIXME( "(%p, %p): stub!\n", iface, notification );
    return E_NOTIMPL;
}

static HRESULT WINAPI updater_GetScheduledTileNotifications( ITileUpdater *iface, IVectorView_ScheduledTileNotification **value )
{
    TRACE( "(%p, %p)\n", iface, value );

    if (!value) return E_POINTER;
    *value = &no_scheduled_tiles;
    return S_OK;
}

static HRESULT WINAPI updater_StartPeriodicUpdate( ITileUpdater *iface, IUriRuntimeClass *uri, PeriodicUpdateRecurrence interval )
{
    FIXME( "(%p, %p, %d): stub!\n", iface, uri, interval );
    return E_NOTIMPL;
}

static HRESULT WINAPI updater_StartPeriodicUpdateAtTime( ITileUpdater *iface, IUriRuntimeClass *uri, DateTime start,
                                                         PeriodicUpdateRecurrence interval )
{
    FIXME( "(%p, %p, %#I64x, %d): stub!\n", iface, uri, start.UniversalTime, interval );
    return E_NOTIMPL;
}

static HRESULT WINAPI updater_StopPeriodicUpdate( ITileUpdater *iface )
{
    TRACE( "(%p)\n", iface );
    return S_OK;
}

static HRESULT WINAPI updater_StartPeriodicUpdateBatch( ITileUpdater *iface, IIterable_Uri *uris, PeriodicUpdateRecurrence interval )
{
    FIXME( "(%p, %p, %d): stub!\n", iface, uris, interval );
    return E_NOTIMPL;
}

static HRESULT WINAPI updater_StartPeriodicUpdateBatchAtTime( ITileUpdater *iface, IIterable_Uri *uris, DateTime start,
                                                              PeriodicUpdateRecurrence interval )
{
    FIXME( "(%p, %p, %#I64x, %d): stub!\n", iface, uris, start.UniversalTime, interval );
    return E_NOTIMPL;
}

static const ITileUpdaterVtbl updater_vtbl =
{
    /* IUnknown */
    updater_QueryInterface,
    updater_AddRef,
    updater_Release,
    /* IInspectable */
    updater_GetIids,
    updater_GetRuntimeClassName,
    updater_GetTrustLevel,
    /* ITileUpdater */
    updater_Update,
    updater_Clear,
    updater_EnableNotificationQueue,
    updater_get_Setting,
    updater_AddToSchedule,
    updater_RemoveFromSchedule,
    updater_GetScheduledTileNotifications,
    updater_StartPeriodicUpdate,
    updater_StartPeriodicUpdateAtTime,
    updater_StopPeriodicUpdate,
    updater_StartPeriodicUpdateBatch,
    updater_StartPeriodicUpdateBatchAtTime,
};

DEFINE_IINSPECTABLE( updater2, ITileUpdater2, struct updater, ITileUpdater_iface )

static HRESULT WINAPI updater2_EnableNotificationQueueForSquare150x150( ITileUpdater2 *iface, boolean enable )
{
    TRACE( "(%p, %d)\n", iface, enable );
    return S_OK;
}

static HRESULT WINAPI updater2_EnableNotificationQueueForWide310x150( ITileUpdater2 *iface, boolean enable )
{
    TRACE( "(%p, %d)\n", iface, enable );
    return S_OK;
}

static HRESULT WINAPI updater2_EnableNotificationQueueForSquare310x310( ITileUpdater2 *iface, boolean enable )
{
    TRACE( "(%p, %d)\n", iface, enable );
    return S_OK;
}

static const ITileUpdater2Vtbl updater2_vtbl =
{
    /* IUnknown */
    updater2_QueryInterface,
    updater2_AddRef,
    updater2_Release,
    /* IInspectable */
    updater2_GetIids,
    updater2_GetRuntimeClassName,
    updater2_GetTrustLevel,
    /* ITileUpdater2 */
    updater2_EnableNotificationQueueForSquare150x150,
    updater2_EnableNotificationQueueForWide310x150,
    updater2_EnableNotificationQueueForSquare310x310,
};

static HRESULT updater_create( ITileUpdater **out )
{
    struct updater *impl;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->ITileUpdater_iface.lpVtbl = &updater_vtbl;
    impl->ITileUpdater2_iface.lpVtbl = &updater2_vtbl;
    impl->ref = 1;
    *out = &impl->ITileUpdater_iface;
    return S_OK;
}

/* ---- the factories of TileUpdateManager and TileNotification ---- */

struct tile_statics
{
    IActivationFactory IActivationFactory_iface;
    ITileUpdateManagerStatics ITileUpdateManagerStatics_iface;
    ITileNotificationFactory ITileNotificationFactory_iface;
    BOOL manager;       /* which of the two it is */
    LONG ref;
};

static inline struct tile_statics *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct tile_statics, IActivationFactory_iface );
}

static HRESULT WINAPI tile_factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct tile_statics *impl = impl_from_IActivationFactory( iface );

    TRACE( "(%p, %s, %p)\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IActivationFactory ))
        *out = &impl->IActivationFactory_iface;
    else if (impl->manager && IsEqualGUID( iid, &IID_ITileUpdateManagerStatics ))
        *out = &impl->ITileUpdateManagerStatics_iface;
    else if (!impl->manager && IsEqualGUID( iid, &IID_ITileNotificationFactory ))
        *out = &impl->ITileNotificationFactory_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IActivationFactory_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI tile_factory_AddRef( IActivationFactory *iface )
{
    return InterlockedIncrement( &impl_from_IActivationFactory( iface )->ref );
}

static ULONG WINAPI tile_factory_Release( IActivationFactory *iface )
{
    return InterlockedDecrement( &impl_from_IActivationFactory( iface )->ref );
}

static HRESULT WINAPI tile_factory_GetIids( IActivationFactory *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "(%p, %p, %p): stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI tile_factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *name )
{
    FIXME( "(%p, %p): stub!\n", iface, name );
    return E_NOTIMPL;
}

static HRESULT WINAPI tile_factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *level )
{
    FIXME( "(%p, %p): stub!\n", iface, level );
    return E_NOTIMPL;
}

static HRESULT WINAPI tile_factory_ActivateInstance( IActivationFactory *iface, IInspectable **out )
{
    TRACE( "(%p, %p)\n", iface, out );
    *out = NULL;
    return E_NOTIMPL;
}

static const IActivationFactoryVtbl tile_factory_vtbl =
{
    /* IUnknown */
    tile_factory_QueryInterface,
    tile_factory_AddRef,
    tile_factory_Release,
    /* IInspectable */
    tile_factory_GetIids,
    tile_factory_GetRuntimeClassName,
    tile_factory_GetTrustLevel,
    /* IActivationFactory */
    tile_factory_ActivateInstance,
};

DEFINE_IINSPECTABLE( manager_statics, ITileUpdateManagerStatics, struct tile_statics, IActivationFactory_iface )

static HRESULT WINAPI manager_statics_CreateTileUpdaterForApplication( ITileUpdateManagerStatics *iface, ITileUpdater **out )
{
    UINT32 len = 0;

    TRACE( "(%p, %p)\n", iface, out );

    *out = NULL;
    /* the calling application's: a program without a package has none, as with its toast notifier */
    if (GetCurrentPackageFullName( &len, NULL ) == APPMODEL_ERROR_NO_PACKAGE) return HRESULT_FROM_WIN32( ERROR_NOT_FOUND );
    return updater_create( out );
}

static HRESULT WINAPI manager_statics_CreateTileUpdaterForApplicationWithId( ITileUpdateManagerStatics *iface, HSTRING id, ITileUpdater **out )
{
    TRACE( "(%p, %s, %p)\n", iface, debugstr_hstring( id ), out );

    *out = NULL;
    if (!WindowsGetStringLen( id )) return E_INVALIDARG;
    return updater_create( out );
}

static HRESULT WINAPI manager_statics_CreateTileUpdaterForSecondaryTile( ITileUpdateManagerStatics *iface, HSTRING id, ITileUpdater **out )
{
    FIXME( "(%p, %s, %p): stub!\n", iface, debugstr_hstring( id ), out );
    *out = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI manager_statics_GetTemplateContent( ITileUpdateManagerStatics *iface, TileTemplateType type, IXmlDocument **out )
{
    FIXME( "(%p, %d, %p): stub!\n", iface, type, out );
    *out = NULL;
    return E_NOTIMPL;
}

static const ITileUpdateManagerStaticsVtbl manager_statics_vtbl =
{
    /* IUnknown */
    manager_statics_QueryInterface,
    manager_statics_AddRef,
    manager_statics_Release,
    /* IInspectable */
    manager_statics_GetIids,
    manager_statics_GetRuntimeClassName,
    manager_statics_GetTrustLevel,
    /* ITileUpdateManagerStatics */
    manager_statics_CreateTileUpdaterForApplication,
    manager_statics_CreateTileUpdaterForApplicationWithId,
    manager_statics_CreateTileUpdaterForSecondaryTile,
    manager_statics_GetTemplateContent,
};

DEFINE_IINSPECTABLE( notification_statics, ITileNotificationFactory, struct tile_statics, IActivationFactory_iface )

static HRESULT WINAPI notification_statics_CreateTileNotification( ITileNotificationFactory *iface, IXmlDocument *content, ITileNotification **out )
{
    struct tile *impl;

    TRACE( "(%p, %p, %p)\n", iface, content, out );

    *out = NULL;
    if (!content) return E_INVALIDARG;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->ITileNotification_iface.lpVtbl = &tile_vtbl;
    impl->ref = 1;
    impl->content = content;
    IXmlDocument_AddRef( content );
    InitializeSRWLock( &impl->lock );
    *out = &impl->ITileNotification_iface;
    return S_OK;
}

static const ITileNotificationFactoryVtbl notification_statics_vtbl =
{
    /* IUnknown */
    notification_statics_QueryInterface,
    notification_statics_AddRef,
    notification_statics_Release,
    /* IInspectable */
    notification_statics_GetIids,
    notification_statics_GetRuntimeClassName,
    notification_statics_GetTrustLevel,
    /* ITileNotificationFactory */
    notification_statics_CreateTileNotification,
};

static struct tile_statics tile_manager = { {&tile_factory_vtbl}, {&manager_statics_vtbl}, {&notification_statics_vtbl}, TRUE, 1 };
static struct tile_statics tile_notification = { {&tile_factory_vtbl}, {&manager_statics_vtbl}, {&notification_statics_vtbl}, FALSE, 1 };

IActivationFactory *tile_manager_factory = &tile_manager.IActivationFactory_iface;
IActivationFactory *tile_notification_factory = &tile_notification.IActivationFactory_iface;

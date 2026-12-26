/*
 * WinRT Windows.System.Profile.WindowsIntegrityPolicy Implementation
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

#include "initguid.h"
#include "private.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(integrity);

struct handler_entry
{
    struct list entry;
    INT64 token;
    IUnknown *handler;
};

struct integrity_policy_statics
{
    IActivationFactory IActivationFactory_iface;
    IWindowsIntegrityPolicyStatics IWindowsIntegrityPolicyStatics_iface;
    LONG ref;
    SRWLOCK lock;
    struct list policy_changed_handlers;
    LONG64 next_token;
};

static inline struct integrity_policy_statics *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct integrity_policy_statics, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct integrity_policy_statics *impl = impl_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IActivationFactory ))
        *out = &impl->IActivationFactory_iface;
    else if (IsEqualGUID( iid, &IID_IWindowsIntegrityPolicyStatics ))
        *out = &impl->IWindowsIntegrityPolicyStatics_iface;

    if (*out)
    {
        IInspectable_AddRef( (IInspectable *)*out );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    return E_NOINTERFACE;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    struct integrity_policy_statics *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p, ref %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    struct integrity_policy_statics *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    TRACE( "iface %p, ref %lu.\n", iface, ref );
    return ref;
}

static HRESULT WINAPI factory_GetIids( IActivationFactory *iface, ULONG *iid_count, IID **iids )
{
    IID *list;

    TRACE( "iface %p, iid_count %p, iids %p.\n", iface, iid_count, iids );

    if (!(list = CoTaskMemAlloc( sizeof(*list) ))) return E_OUTOFMEMORY;
    *list = IID_IWindowsIntegrityPolicyStatics;
    *iid_count = 1;
    *iids = list;
    return S_OK;
}

static HRESULT WINAPI factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *class_name )
{
    const WCHAR *name = RuntimeClass_Windows_System_Profile_WindowsIntegrityPolicy;

    TRACE( "iface %p, class_name %p.\n", iface, class_name );
    return WindowsCreateString( name, wcslen( name ), class_name );
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *trust_level )
{
    TRACE( "iface %p, trust_level %p.\n", iface, trust_level );
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    FIXME( "iface %p, instance %p stub!\n", iface, instance );
    return E_NOTIMPL;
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

DEFINE_IINSPECTABLE( statics, IWindowsIntegrityPolicyStatics, struct integrity_policy_statics, IActivationFactory_iface )

static HRESULT WINAPI statics_get_IsEnabled( IWindowsIntegrityPolicyStatics *iface, boolean *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = FALSE;
    return S_OK;
}

static HRESULT WINAPI statics_get_IsEnabledForTrial( IWindowsIntegrityPolicyStatics *iface, boolean *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = FALSE;
    return S_OK;
}

static HRESULT WINAPI statics_get_CanDisable( IWindowsIntegrityPolicyStatics *iface, boolean *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = FALSE;
    return S_OK;
}

static HRESULT WINAPI statics_get_IsDisableSupported( IWindowsIntegrityPolicyStatics *iface, boolean *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = FALSE;
    return S_OK;
}

static HRESULT WINAPI statics_add_PolicyChanged( IWindowsIntegrityPolicyStatics *iface,
                                                 IEventHandler_IInspectable *handler,
                                                 EventRegistrationToken *token )
{
    struct integrity_policy_statics *impl = impl_from_IWindowsIntegrityPolicyStatics( iface );
    struct handler_entry *entry;

    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );

    if (!token) return E_POINTER;
    token->value = 0;
    if (!handler) return E_INVALIDARG;
    if (!(entry = calloc( 1, sizeof(*entry) ))) return E_OUTOFMEMORY;
    entry->handler = (IUnknown *)handler;
    IUnknown_AddRef( entry->handler );
    entry->token = InterlockedIncrement64( &impl->next_token );
    AcquireSRWLockExclusive( &impl->lock );
    list_add_tail( &impl->policy_changed_handlers, &entry->entry );
    ReleaseSRWLockExclusive( &impl->lock );
    token->value = entry->token;
    return S_OK;
}

static HRESULT WINAPI statics_remove_PolicyChanged( IWindowsIntegrityPolicyStatics *iface,
                                                    EventRegistrationToken token )
{
    struct integrity_policy_statics *impl = impl_from_IWindowsIntegrityPolicyStatics( iface );
    struct handler_entry *entry;
    IUnknown *handler = NULL;

    TRACE( "iface %p, token %I64d.\n", iface, token.value );

    AcquireSRWLockExclusive( &impl->lock );
    LIST_FOR_EACH_ENTRY( entry, &impl->policy_changed_handlers, struct handler_entry, entry )
    {
        if (entry->token != token.value) continue;
        list_remove( &entry->entry );
        handler = entry->handler;
        free( entry );
        break;
    }
    ReleaseSRWLockExclusive( &impl->lock );
    if (handler) IUnknown_Release( handler );
    return S_OK;
}

static const struct IWindowsIntegrityPolicyStaticsVtbl statics_vtbl =
{
    statics_QueryInterface,
    statics_AddRef,
    statics_Release,
    /* IInspectable methods */
    statics_GetIids,
    statics_GetRuntimeClassName,
    statics_GetTrustLevel,
    /* IWindowsIntegrityPolicyStatics methods */
    statics_get_IsEnabled,
    statics_get_IsEnabledForTrial,
    statics_get_CanDisable,
    statics_get_IsDisableSupported,
    statics_add_PolicyChanged,
    statics_remove_PolicyChanged,
};

static struct integrity_policy_statics integrity_policy_statics =
{
    {&factory_vtbl},
    {&statics_vtbl},
    1,
    SRWLOCK_INIT,
    LIST_INIT( integrity_policy_statics.policy_changed_handlers ),
};

static IActivationFactory *integrity_policy_factory = &integrity_policy_statics.IActivationFactory_iface;

HRESULT WINAPI DllGetClassObject( REFCLSID clsid, REFIID riid, void **out )
{
    FIXME( "clsid %s, riid %s, out %p stub!\n", debugstr_guid( clsid ), debugstr_guid( riid ), out );
    return CLASS_E_CLASSNOTAVAILABLE;
}

HRESULT WINAPI DllGetActivationFactory( HSTRING classid, IActivationFactory **factory )
{
    const WCHAR *name = WindowsGetStringRawBuffer( classid, NULL );

    TRACE( "classid %s, factory %p.\n", debugstr_hstring( classid ), factory );

    *factory = NULL;

    if (!wcscmp( name, RuntimeClass_Windows_System_Profile_WindowsIntegrityPolicy ))
        IActivationFactory_QueryInterface( integrity_policy_factory, &IID_IActivationFactory, (void **)factory );

    if (*factory) return S_OK;
    return CLASS_E_CLASSNOTAVAILABLE;
}

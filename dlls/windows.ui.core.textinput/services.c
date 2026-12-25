/*
 * Copyright 2026 Alistair Leslie-Hughes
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
#include "weakref.h"

WINE_DEFAULT_DEBUG_CHANNEL(coreinputview);

extern const struct ICoreTextEditContextVtbl core_text_edit_context_vtbl;

struct core_text_services_manager_statics
{
    IActivationFactory IActivationFactory_iface;
    ICoreTextServicesManagerStatics ICoreTextServicesManagerStatics_iface;
    LONG ref;
};

/* The manager of a view, that is of its thread. It stays in the list, which holds a reference. The handle keeps the thread's
 * number from being given to a new thread, which would find the handlers of the old one and a hook that is gone. */
struct core_text_services_manager
{
    ICoreTextServicesManager ICoreTextServicesManager_iface;
    struct weak_reference_source weak_reference_source;

    struct list entry;
    DWORD tid;
    HANDLE thread;
    struct list handlers;   /* InputLanguageChanged */
    HHOOK hook;             /* watches the thread's windows while there are handlers */
    HKL layout;             /* the one the handlers were told of last */
};

struct language_handler
{
    struct list entry;
    ITypedEventHandler_CoreTextServicesManager_IInspectable *handler;
    EventRegistrationToken token;
};

static SRWLOCK managers_lock = SRWLOCK_INIT;   /* the list, and the handlers of each manager */
static struct list managers = LIST_INIT( managers );

static inline struct core_text_services_manager_statics *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct core_text_services_manager_statics, IActivationFactory_iface );
}

static inline struct core_text_services_manager *impl_from_ICoreTextServicesManager( ICoreTextServicesManager *iface )
{
    return CONTAINING_RECORD( iface, struct core_text_services_manager, ICoreTextServicesManager_iface );
}


static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct core_text_services_manager_statics *impl = impl_from_IActivationFactory( iface );

    TRACE( "xiface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IActivationFactory ))
    {
        *out = &impl->IActivationFactory_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    if (IsEqualGUID( iid, &IID_ICoreTextServicesManagerStatics ))
    {
        *out = &impl->ICoreTextServicesManagerStatics_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    struct core_text_services_manager_statics *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    struct core_text_services_manager_statics *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );
    return ref;
}

static HRESULT WINAPI factory_GetIids( IActivationFactory *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    FIXME( "iface %p, instance %p stub!\n", iface, instance );
    return S_OK;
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



static HRESULT WINAPI core_text_services_manager_QueryInterface( ICoreTextServicesManager *iface, REFIID iid, void **out )
{
    struct core_text_services_manager *impl = impl_from_ICoreTextServicesManager( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_ICoreTextServicesManager ))
    {
        *out = &impl->ICoreTextServicesManager_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    if (IsEqualGUID( iid, &IID_IWeakReferenceSource ))
    {
        *out = &impl->weak_reference_source.IWeakReferenceSource_iface;
        IWeakReferenceSource_AddRef( *out );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI core_text_services_manager_AddRef( ICoreTextServicesManager *iface )
{
    struct core_text_services_manager *impl = impl_from_ICoreTextServicesManager( iface );
    ULONG ref = weak_reference_strong_add_ref( &impl->weak_reference_source );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI core_text_services_manager_Release( ICoreTextServicesManager *iface )
{
    struct core_text_services_manager *impl = impl_from_ICoreTextServicesManager( iface );
    ULONG ref = weak_reference_strong_release( &impl->weak_reference_source );
    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );
    return ref;
}

static HRESULT WINAPI core_text_services_manager_GetIids( ICoreTextServicesManager *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI core_text_services_manager_GetRuntimeClassName( ICoreTextServicesManager *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.UI.Text.Core.CoreTextServicesManager";
    TRACE( "iface %p, class_name %p.\n", iface, class_name );
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, class_name );
}

static HRESULT WINAPI core_text_services_manager_GetTrustLevel( ICoreTextServicesManager *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p not stub!\n", iface, trust_level );
    *trust_level = FullTrust;
    return S_OK;
}

static HRESULT WINAPI core_text_services_manager_get_InputLanguage( ICoreTextServicesManager *iface, ILanguage **value )
{
    static const WCHAR class_name[] = L"Windows.Globalization.Language";
    struct core_text_services_manager *impl = impl_from_ICoreTextServicesManager( iface );
    WCHAR name[LOCALE_NAME_MAX_LENGTH];
    ILanguageFactory *factory;
    HSTRING str;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    *value = NULL;
    if (!LCIDToLocaleName( MAKELCID( LOWORD(GetKeyboardLayout( impl->tid )), SORT_DEFAULT ), name, ARRAY_SIZE(name), 0 ) &&
        !GetUserDefaultLocaleName( name, ARRAY_SIZE(name) ))
        return HRESULT_FROM_WIN32( GetLastError() );

    if (FAILED(hr = WindowsCreateString( class_name, ARRAY_SIZE(class_name) - 1, &str ))) return hr;
    hr = RoGetActivationFactory( str, &IID_ILanguageFactory, (void **)&factory );
    WindowsDeleteString( str );
    if (FAILED(hr)) return hr;
    if (SUCCEEDED(hr = WindowsCreateString( name, wcslen( name ), &str )))
    {
        hr = ILanguageFactory_CreateLanguage( factory, str, value );
        WindowsDeleteString( str );
    }
    ILanguageFactory_Release( factory );
    return hr;
}

/* called on the manager's thread, when one of its windows was told of a new keyboard layout; the message goes on to the
 * window's children, so it comes several times. Wine keeps the user's language when the layout changes (ActivateKeyboardLayout), so
 * the handlers hear of every other layout: the keys have moved, which is what programs ask for. (Not measured: whether Windows
 * tells them of a second layout of the same language.) */
static void input_language_changed(void)
{
    ITypedEventHandler_CoreTextServicesManager_IInspectable **handlers = NULL;
    struct core_text_services_manager *impl, *found = NULL;
    DWORD tid = GetCurrentThreadId();
    HKL layout = GetKeyboardLayout( 0 );
    struct language_handler *entry;
    UINT i, count = 0;

    AcquireSRWLockExclusive( &managers_lock );
    LIST_FOR_EACH_ENTRY( impl, &managers, struct core_text_services_manager, entry )
        if (impl->tid == tid) { found = impl; break; }
    if (found && found->layout != layout && (handlers = malloc( list_count( &found->handlers ) * sizeof(*handlers) )))
    {
        found->layout = layout;
        LIST_FOR_EACH_ENTRY( entry, &found->handlers, struct language_handler, entry )
        {
            handlers[count++] = entry->handler;
            ITypedEventHandler_CoreTextServicesManager_IInspectable_AddRef( entry->handler );
        }
    }
    ReleaseSRWLockExclusive( &managers_lock );

    for (i = 0; i < count; i++)
    {
        ITypedEventHandler_CoreTextServicesManager_IInspectable_Invoke( handlers[i], &found->ICoreTextServicesManager_iface, NULL );
        ITypedEventHandler_CoreTextServicesManager_IInspectable_Release( handlers[i] );
    }
    free( handlers );
}

static LRESULT CALLBACK language_hook( int code, WPARAM wparam, LPARAM lparam )
{
    if (code == HC_ACTION && ((CWPSTRUCT *)lparam)->message == WM_INPUTLANGCHANGE) input_language_changed();
    return CallNextHookEx( 0, code, wparam, lparam );
}

static HRESULT WINAPI core_text_services_manager_add_InputLanguageChanged( ICoreTextServicesManager *iface, ITypedEventHandler_CoreTextServicesManager_IInspectable *handler, EventRegistrationToken* cookie )
{
    struct core_text_services_manager *impl = impl_from_ICoreTextServicesManager( iface );
    static INT64 last_token;
    struct language_handler *entry;

    TRACE( "iface %p, handler %p, cookie %p.\n", iface, handler, cookie );

    if (!handler) return E_INVALIDARG;
    if (!(entry = calloc( 1, sizeof(*entry) ))) return E_OUTOFMEMORY;
    ITypedEventHandler_CoreTextServicesManager_IInspectable_AddRef( (entry->handler = handler) );

    AcquireSRWLockExclusive( &managers_lock );
    *cookie = entry->token = (EventRegistrationToken){ .value = ++last_token };
    if (list_empty( &impl->handlers )) impl->layout = 0; /* the first message is news: it is sent for a new layout only */
    if (!impl->hook && !(impl->hook = SetWindowsHookExW( WH_CALLWNDPROC, language_hook, NULL, impl->tid )))
        WARN( "no hook for thread %04lx, error %lu.\n", impl->tid, GetLastError() );
    list_add_tail( &impl->handlers, &entry->entry );
    ReleaseSRWLockExclusive( &managers_lock );
    return S_OK;
}

static HRESULT WINAPI core_text_services_manager_remove_InputLanguageChanged( ICoreTextServicesManager *iface, EventRegistrationToken cookie )
{
    struct core_text_services_manager *impl = impl_from_ICoreTextServicesManager( iface );
    struct language_handler *entry, *found = NULL;
    HHOOK hook = NULL;

    TRACE( "iface %p, cookie %#I64x.\n", iface, cookie.value );

    AcquireSRWLockExclusive( &managers_lock );
    LIST_FOR_EACH_ENTRY( entry, &impl->handlers, struct language_handler, entry )
        if (entry->token.value == cookie.value) { found = entry; break; }
    if (found)
    {
        list_remove( &found->entry );
        if (list_empty( &impl->handlers ))
        {
            hook = impl->hook;
            impl->hook = NULL;
        }
    }
    ReleaseSRWLockExclusive( &managers_lock );

    if (hook) UnhookWindowsHookEx( hook );
    if (found)
    {
        ITypedEventHandler_CoreTextServicesManager_IInspectable_Release( found->handler );
        free( found );
    }
    return S_OK;
}

static HRESULT WINAPI core_text_services_manager_CreateEditContext( ICoreTextServicesManager *iface, ICoreTextEditContext **value )
{
    FIXME( "iface %p out %p created\n", iface, value );
    return E_NOTIMPL;
}

static const struct ICoreTextServicesManagerVtbl core_text_services_manager_vtbl =
{
    core_text_services_manager_QueryInterface,
    core_text_services_manager_AddRef,
    core_text_services_manager_Release,
    /* IInspectable methods */
    core_text_services_manager_GetIids,
    core_text_services_manager_GetRuntimeClassName,
    core_text_services_manager_GetTrustLevel,
    /* ICoreTextServicesManager methods */
    core_text_services_manager_get_InputLanguage,
    core_text_services_manager_add_InputLanguageChanged,
    core_text_services_manager_remove_InputLanguageChanged,
    core_text_services_manager_CreateEditContext
};

DEFINE_IINSPECTABLE( core_text_services_manager_statics, ICoreTextServicesManagerStatics, struct core_text_services_manager_statics, IActivationFactory_iface )

static struct core_text_services_manager *manager_create( DWORD tid )
{
    struct core_text_services_manager *impl;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return NULL;
    if (!(impl->thread = OpenThread( SYNCHRONIZE, FALSE, tid )))
    {
        ERR( "failed to open thread %04lx, error %lu.\n", tid, GetLastError() );
        free( impl );
        return NULL;
    }
    impl->ICoreTextServicesManager_iface.lpVtbl = &core_text_services_manager_vtbl;
    if (FAILED(weak_reference_source_init( &impl->weak_reference_source, (IUnknown *)&impl->ICoreTextServicesManager_iface )))
    {
        CloseHandle( impl->thread );
        free( impl );
        return NULL;
    }
    impl->tid = tid;
    list_init( &impl->handlers );
    return impl;
}

static HRESULT WINAPI core_text_services_manager_statics_GetForCurrentView( ICoreTextServicesManagerStatics *iface, ICoreTextServicesManager **out )
{
    struct core_text_services_manager *manager, *found = NULL;
    DWORD tid = GetCurrentThreadId();

    TRACE( "iface %p out %p\n", iface, out );

    *out = NULL;
    AcquireSRWLockExclusive( &managers_lock );
    LIST_FOR_EACH_ENTRY( manager, &managers, struct core_text_services_manager, entry )
        if (manager->tid == tid) { found = manager; break; }
    if (!found && (found = manager_create( tid ))) list_add_tail( &managers, &found->entry );
    if (found) ICoreTextServicesManager_AddRef( (*out = &found->ICoreTextServicesManager_iface) );
    ReleaseSRWLockExclusive( &managers_lock );
    return found ? S_OK : E_OUTOFMEMORY;
}

static const struct ICoreTextServicesManagerStaticsVtbl core_text_services_manager_statics_vtbl =
{
    core_text_services_manager_statics_QueryInterface,
    core_text_services_manager_statics_AddRef,
    core_text_services_manager_statics_Release,
    /* IInspectable methods */
    core_text_services_manager_statics_GetIids,
    core_text_services_manager_statics_GetRuntimeClassName,
    core_text_services_manager_statics_GetTrustLevel,
    /* ICoreTextServicesManagerStatics methods */
    core_text_services_manager_statics_GetForCurrentView
};

static struct core_text_services_manager_statics core_text_services_manager_statics =
{
    {&factory_vtbl},
    {&core_text_services_manager_statics_vtbl},
    1,
};

IActivationFactory *core_text_services_manager_factory = &core_text_services_manager_statics.IActivationFactory_iface;

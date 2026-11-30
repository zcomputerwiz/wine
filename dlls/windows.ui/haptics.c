/* WinRT Windows.Devices.Haptics.InputHapticsManager Implementation
 *
 * Copyright (C) 2026 WineExplorer contributors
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

/* Measured on Windows 11 without a haptic device (WineExplorer tests/uwp/alpc/haptics-probe.c), in an MTA and an STA:
 * IsSupported TRUE, IsHapticDevicePresent FALSE; GetForCurrentThread returns one agile manager per thread, the object
 * TryGetForThread returns for that thread, and TryGetForThread returns S_OK and NULL for a thread without one. The
 * manager reports its thread, the device type None and no controller, and sending a waveform returns FALSE. The
 * Windows App SDK's input code asks for the manager when a pointer is pressed on an island. */

/* InputHapticsManager is UniversalApiContract 19; only this file needs it. The same value is in main.c (the GUIDs) and
 * tests/haptics.c: change all three together. */
#define WINDOWS_FOUNDATION_UNIVERSALAPICONTRACT_VERSION 0x130000
#include "private.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(ui);

struct manager
{
    IInputHapticsManager IInputHapticsManager_iface;
    LONG ref;
    struct list entry;
    DWORD thread_id;
    INT64 next_token;
};

/* The list holds a reference on the manager of each live thread that asked for one. Measured on Windows 11
 * (WineExplorer tests/uwp/alpc/haptics-exit-probe.c): TryGetForThread returns NULL for a thread that has exited, also
 * while a caller still holds that thread's manager, so the entry leaves the list at thread exit
 * (input_haptics_thread_detach); a manager that is still held stays valid until its last Release. */
static struct list managers = LIST_INIT( managers );
static CRITICAL_SECTION managers_cs;
static CRITICAL_SECTION_DEBUG managers_cs_debug =
{
    0, 0, &managers_cs,
    { &managers_cs_debug.ProcessLocksList, &managers_cs_debug.ProcessLocksList },
      0, 0, { (DWORD_PTR)(__FILE__ ": managers_cs") }
};
static CRITICAL_SECTION managers_cs = { &managers_cs_debug, -1, 0, 0, 0, 0 };

static inline struct manager *impl_from_IInputHapticsManager( IInputHapticsManager *iface )
{
    return CONTAINING_RECORD( iface, struct manager, IInputHapticsManager_iface );
}

static HRESULT WINAPI manager_QueryInterface( IInputHapticsManager *iface, REFIID iid, void **out )
{
    struct manager *impl = impl_from_IInputHapticsManager( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IInputHapticsManager ))
    {
        IInputHapticsManager_AddRef( (*out = &impl->IInputHapticsManager_iface) );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI manager_AddRef( IInputHapticsManager *iface )
{
    struct manager *impl = impl_from_IInputHapticsManager( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI manager_Release( IInputHapticsManager *iface )
{
    struct manager *impl = impl_from_IInputHapticsManager( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    /* while the manager is listed, the list's reference keeps it */
    if (!ref) free( impl );
    return ref;
}

static HRESULT WINAPI manager_GetIids( IInputHapticsManager *iface, ULONG *count, IID **iids )
{
    FIXME( "iface %p, count %p, iids %p stub!\n", iface, count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI manager_GetRuntimeClassName( IInputHapticsManager *iface, HSTRING *name )
{
    return WindowsCreateString( RuntimeClass_Windows_Devices_Haptics_InputHapticsManager,
                                wcslen( RuntimeClass_Windows_Devices_Haptics_InputHapticsManager ), name );
}

static HRESULT WINAPI manager_GetTrustLevel( IInputHapticsManager *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI manager_get_ThreadId( IInputHapticsManager *iface, UINT32 *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl_from_IInputHapticsManager( iface )->thread_id;
    return S_OK;
}

static HRESULT WINAPI manager_get_CurrentHapticsControllerDeviceType( IInputHapticsManager *iface, HapticDeviceType *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = HapticDeviceType_None;
    return S_OK;
}

static HRESULT WINAPI manager_get_CurrentHapticsController( IInputHapticsManager *iface, ISimpleHapticsController **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = NULL;
    return S_OK;
}

static HRESULT WINAPI manager_TrySendHapticWaveform( IInputHapticsManager *iface, UINT16 waveform, UINT16 fallback,
                                                     boolean *result )
{
    TRACE( "iface %p, waveform %#x, fallback %#x: no haptic device.\n", iface, waveform, fallback );
    *result = FALSE;
    return S_OK;
}

static HRESULT WINAPI manager_TrySendHapticWaveformWithIntensity( IInputHapticsManager *iface, UINT16 waveform,
                                                                  UINT16 fallback, DOUBLE intensity, boolean *result )
{
    TRACE( "iface %p, waveform %#x, fallback %#x, intensity %f: no haptic device.\n", iface, waveform, fallback, intensity );
    *result = FALSE;
    return S_OK;
}

static HRESULT WINAPI manager_TrySendHapticWaveformForDuration( IInputHapticsManager *iface, UINT16 waveform,
                                                                UINT16 fallback, DOUBLE intensity, TimeSpan duration,
                                                                boolean *result )
{
    TRACE( "iface %p, waveform %#x: no haptic device.\n", iface, waveform );
    *result = FALSE;
    return S_OK;
}

static HRESULT WINAPI manager_TrySendHapticWaveformForPlayCount( IInputHapticsManager *iface, UINT16 waveform,
                                                                 UINT16 fallback, DOUBLE intensity, INT32 count,
                                                                 TimeSpan interval, boolean *result )
{
    TRACE( "iface %p, waveform %#x: no haptic device.\n", iface, waveform );
    *result = FALSE;
    return S_OK;
}

static HRESULT WINAPI manager_TryStopFeedback( IInputHapticsManager *iface, boolean *result )
{
    TRACE( "iface %p, result %p.\n", iface, result );
    *result = FALSE;
    return S_OK;
}

static HRESULT WINAPI manager_SetOverrideHapticsController( IInputHapticsManager *iface, HapticDeviceType type,
                                                            ISimpleHapticsController *controller,
                                                            HapticsControllerOverrideToken *result )
{
    struct manager *impl = impl_from_IInputHapticsManager( iface );

    FIXME( "iface %p, type %d, controller %p: not used, no haptic device.\n", iface, type, controller );
    result->Value = InterlockedIncrement64( &impl->next_token );
    return S_OK;
}

static HRESULT WINAPI manager_ClearOverrideHapticsController( IInputHapticsManager *iface,
                                                              HapticsControllerOverrideToken token )
{
    TRACE( "iface %p, token %s.\n", iface, wine_dbgstr_longlong( token.Value ) );
    return S_OK;
}

static const struct IInputHapticsManagerVtbl manager_vtbl =
{
    manager_QueryInterface,
    manager_AddRef,
    manager_Release,
    /* IInspectable methods */
    manager_GetIids,
    manager_GetRuntimeClassName,
    manager_GetTrustLevel,
    /* IInputHapticsManager methods */
    manager_get_ThreadId,
    manager_get_CurrentHapticsControllerDeviceType,
    manager_get_CurrentHapticsController,
    manager_TrySendHapticWaveform,
    manager_TrySendHapticWaveformWithIntensity,
    manager_TrySendHapticWaveformForDuration,
    manager_TrySendHapticWaveformForPlayCount,
    manager_TryStopFeedback,
    manager_SetOverrideHapticsController,
    manager_ClearOverrideHapticsController,
};

/* under managers_cs */
static struct manager *find_manager( DWORD thread_id )
{
    struct manager *manager;

    LIST_FOR_EACH_ENTRY( manager, &managers, struct manager, entry )
        if (manager->thread_id == thread_id) return manager;
    return NULL;
}

/* DLL_THREAD_DETACH: the exiting thread's manager leaves the list */
void input_haptics_thread_detach( void )
{
    struct manager *manager;

    EnterCriticalSection( &managers_cs );
    if ((manager = find_manager( GetCurrentThreadId() ))) list_remove( &manager->entry );
    LeaveCriticalSection( &managers_cs );
    if (manager)
    {
        TRACE( "thread %#lx exits: manager %p leaves the list.\n", GetCurrentThreadId(), manager );
        IInputHapticsManager_Release( &manager->IInputHapticsManager_iface );
    }
}

struct statics
{
    IActivationFactory IActivationFactory_iface;
    IInputHapticsManagerStatics IInputHapticsManagerStatics_iface;
    LONG ref;
};

static inline struct statics *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct statics, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct statics *impl = impl_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IActivationFactory ))
        *out = &impl->IActivationFactory_iface;
    else if (IsEqualGUID( iid, &IID_IInputHapticsManagerStatics ))
        *out = &impl->IInputHapticsManagerStatics_iface;
    if (!*out)
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        return E_NOINTERFACE;
    }
    IUnknown_AddRef( (IUnknown *)*out );
    return S_OK;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    struct statics *impl = impl_from_IActivationFactory( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    struct statics *impl = impl_from_IActivationFactory( iface );
    return InterlockedDecrement( &impl->ref );
}

static HRESULT WINAPI factory_GetIids( IActivationFactory *iface, ULONG *count, IID **iids )
{
    FIXME( "iface %p, count %p, iids %p stub!\n", iface, count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *name )
{
    return WindowsCreateString( RuntimeClass_Windows_Devices_Haptics_InputHapticsManager,
                                wcslen( RuntimeClass_Windows_Devices_Haptics_InputHapticsManager ), name );
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    TRACE( "iface %p, instance %p: not activatable.\n", iface, instance );
    *instance = NULL;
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

DEFINE_IINSPECTABLE( statics, IInputHapticsManagerStatics, struct statics, IActivationFactory_iface );

static HRESULT WINAPI statics_IsSupported( IInputHapticsManagerStatics *iface, boolean *result )
{
    TRACE( "iface %p, result %p.\n", iface, result );
    *result = TRUE;
    return S_OK;
}

static HRESULT WINAPI statics_IsHapticDevicePresent( IInputHapticsManagerStatics *iface, boolean *result )
{
    TRACE( "iface %p, result %p.\n", iface, result );
    *result = FALSE;
    return S_OK;
}

static HRESULT WINAPI statics_GetForCurrentThread( IInputHapticsManagerStatics *iface, IInputHapticsManager **result )
{
    DWORD thread_id = GetCurrentThreadId();
    struct manager *manager;

    TRACE( "iface %p, result %p.\n", iface, result );

    EnterCriticalSection( &managers_cs );
    if (!(manager = find_manager( thread_id )))
    {
        if (!(manager = calloc( 1, sizeof(*manager) )))
        {
            LeaveCriticalSection( &managers_cs );
            *result = NULL;
            return E_OUTOFMEMORY;
        }
        manager->IInputHapticsManager_iface.lpVtbl = &manager_vtbl;
        manager->ref = 1;
        manager->thread_id = thread_id;
        list_add_tail( &managers, &manager->entry );
        TRACE( "created manager %p for thread %#lx.\n", manager, thread_id );
    }
    IInputHapticsManager_AddRef( (*result = &manager->IInputHapticsManager_iface) );
    LeaveCriticalSection( &managers_cs );
    return S_OK;
}

static HRESULT WINAPI statics_TryGetForThread( IInputHapticsManagerStatics *iface, UINT32 thread_id,
                                               IInputHapticsManager **result )
{
    struct manager *manager;

    TRACE( "iface %p, thread_id %#x, result %p.\n", iface, thread_id, result );

    *result = NULL;
    EnterCriticalSection( &managers_cs );
    if ((manager = find_manager( thread_id )))
        IInputHapticsManager_AddRef( (*result = &manager->IInputHapticsManager_iface) );
    LeaveCriticalSection( &managers_cs );
    return S_OK;
}

static const struct IInputHapticsManagerStaticsVtbl statics_vtbl =
{
    statics_QueryInterface,
    statics_AddRef,
    statics_Release,
    /* IInspectable methods */
    statics_GetIids,
    statics_GetRuntimeClassName,
    statics_GetTrustLevel,
    /* IInputHapticsManagerStatics methods */
    statics_IsSupported,
    statics_IsHapticDevicePresent,
    statics_GetForCurrentThread,
    statics_TryGetForThread,
};

static struct statics statics_impl =
{
    {&factory_vtbl},
    {&statics_vtbl},
    1,
};

IActivationFactory *input_haptics_manager_factory = &statics_impl.IActivationFactory_iface;

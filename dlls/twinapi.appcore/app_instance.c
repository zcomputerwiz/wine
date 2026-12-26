/* WinRT Windows.ApplicationModel.AppInstance implementation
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

/*
 * The instances of a packaged application that registered a key. Each process of a package family registers at most
 * one key; the registrations live in a table in a named section of the session, one per package family, guarded by a
 * named mutex, so every instance of the application sees them. A registration ends with Unregister or with its
 * process: an entry whose process has exited (or whose process id was reused, the creation time differs) is dropped
 * when the table is next read. The activation arguments are those of the launch, made from the command line, as
 * CoreApplication gives them to its view.
 */

#include "private.h"
#include "appmodel.h"

WINE_DEFAULT_DEBUG_CHANNEL(twinapi);

#define MAX_INSTANCES 64
#define MAX_KEY_LENGTH 511

struct instance_entry
{
    DWORD pid;
    DWORD key_length;                   /* 0: the slot is free */
    ULONGLONG creation_time;
    WCHAR key[MAX_KEY_LENGTH + 1];
};

struct instance_table
{
    struct instance_entry entries[MAX_INSTANCES];
};

static CRITICAL_SECTION table_cs;
static CRITICAL_SECTION_DEBUG table_cs_debug =
{
    0, 0, &table_cs,
    { &table_cs_debug.ProcessLocksList, &table_cs_debug.ProcessLocksList },
      0, 0, { (DWORD_PTR)(__FILE__ ": table_cs") }
};
static CRITICAL_SECTION table_cs = { &table_cs_debug, -1, 0, 0, 0, 0 };

static HANDLE table_mutex, table_section;
static struct instance_table *table;

static ULONGLONG process_creation_time( HANDLE process )
{
    FILETIME creation, exit, kernel, user;

    if (!GetProcessTimes( process, &creation, &exit, &kernel, &user )) return 0;
    return ((ULONGLONG)creation.dwHighDateTime << 32) | creation.dwLowDateTime;
}

/* open the table of this package family once; the handles stay open for the life of the process */
static HRESULT open_table(void)
{
    WCHAR family[PACKAGE_FAMILY_NAME_MAX_LENGTH + 1], name[PACKAGE_FAMILY_NAME_MAX_LENGTH + 64];
    UINT32 len = ARRAY_SIZE(family);
    LONG error;
    HRESULT hr = S_OK;

    EnterCriticalSection( &table_cs );
    if (table) goto done;
    if ((error = GetCurrentPackageFamilyName( &len, family )))
    {
        hr = HRESULT_FROM_WIN32( error );
        goto done;
    }
    swprintf( name, ARRAY_SIZE(name), L"Local\\WineAppInstanceLock-%s", family );
    if (!(table_mutex = CreateMutexW( NULL, FALSE, name )))
    {
        hr = HRESULT_FROM_WIN32( GetLastError() );
        goto done;
    }
    swprintf( name, ARRAY_SIZE(name), L"Local\\WineAppInstance-%s", family );
    if (!(table_section = CreateFileMappingW( INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0,
                                              sizeof(struct instance_table), name )) ||
        !(table = MapViewOfFile( table_section, FILE_MAP_WRITE, 0, 0, sizeof(struct instance_table) )))
    {
        hr = HRESULT_FROM_WIN32( GetLastError() );
        if (table_section) CloseHandle( table_section );
        CloseHandle( table_mutex );
        table_section = table_mutex = NULL;
    }
done:
    LeaveCriticalSection( &table_cs );
    return hr;
}

static void lock_table(void)
{
    WaitForSingleObject( table_mutex, INFINITE );
}

static void unlock_table(void)
{
    ReleaseMutex( table_mutex );
}

static BOOL entry_alive( const struct instance_entry *entry )
{
    HANDLE process;
    DWORD code;
    BOOL alive;

    if (entry->pid == GetCurrentProcessId()) return TRUE;
    if (!(process = OpenProcess( PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry->pid ))) return FALSE;
    alive = GetExitCodeProcess( process, &code ) && code == STILL_ACTIVE &&
            process_creation_time( process ) == entry->creation_time;
    CloseHandle( process );
    return alive;
}

/* drop the entries of processes that are gone; called with the table locked */
static void prune_table(void)
{
    unsigned int i;

    for (i = 0; i < MAX_INSTANCES; i++)
        if (table->entries[i].key_length && !entry_alive( &table->entries[i] ))
            memset( &table->entries[i], 0, sizeof(table->entries[i]) );
}

/* the process is an application of a package; without one, Windows answers as below (observed on Windows 11) */
static BOOL has_application(void)
{
    WCHAR id[65];

    return get_application_id( id, ARRAY_SIZE(id) );
}

/* ---- AppInstance ---- */

struct app_instance
{
    struct simple_object object;
    HSTRING key;
    DWORD pid;
};

static inline struct app_instance *impl_from_IAppInstance( IAppInstance *iface )
{
    return CONTAINING_RECORD( (struct simple_object *)iface, struct app_instance, object );
}

DEFINE_SIMPLE_IINSPECTABLE( instance, IAppInstance )

static HRESULT WINAPI instance_get_Key( IAppInstance *iface, HSTRING *value )
{
    struct app_instance *impl = impl_from_IAppInstance( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    return WindowsDuplicateString( impl->key, value );
}

static HRESULT WINAPI instance_get_IsCurrentInstance( IAppInstance *iface, boolean *value )
{
    struct app_instance *impl = impl_from_IAppInstance( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->pid == GetCurrentProcessId();
    return S_OK;
}

static HRESULT WINAPI instance_RedirectActivationTo( IAppInstance *iface )
{
    struct app_instance *impl = impl_from_IAppInstance( iface );

    FIXME( "iface %p, pid %#lx: handing the activation to another instance is not implemented.\n", iface, impl->pid );
    return E_NOTIMPL;
}

static const struct IAppInstanceVtbl instance_vtbl =
{
    instance_QueryInterface,
    instance_AddRef,
    instance_Release,
    /* IInspectable methods */
    instance_GetIids,
    instance_GetRuntimeClassName,
    instance_GetTrustLevel,
    /* IAppInstance methods */
    instance_get_Key,
    instance_get_IsCurrentInstance,
    instance_RedirectActivationTo,
};

static void instance_destroy( struct simple_object *object )
{
    WindowsDeleteString( CONTAINING_RECORD( object, struct app_instance, object )->key );
}

static HRESULT instance_create( const struct instance_entry *entry, IAppInstance **out )
{
    struct simple_object *object;
    struct app_instance *impl;
    HRESULT hr;

    if (FAILED(hr = simple_object_create( sizeof(*impl), &instance_vtbl, &IID_IAppInstance,
                                          L"Windows.ApplicationModel.AppInstance", instance_destroy, &object )))
        return hr;
    impl = CONTAINING_RECORD( object, struct app_instance, object );
    impl->pid = entry->pid;
    if (FAILED(hr = WindowsCreateString( entry->key, entry->key_length, &impl->key )))
    {
        IAppInstance_Release( (IAppInstance *)object );
        return hr;
    }
    *out = (IAppInstance *)object;
    return S_OK;
}

/* ---- the statics ---- */

DEFINE_STATICS_IINSPECTABLE( statics, IAppInstanceStatics )

static HRESULT WINAPI statics_get_RecommendedInstance( IAppInstanceStatics *iface, IAppInstance **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );

    /* only the shell recommends an instance, for an activation it redirects; it never does here */
    *value = NULL;
    return S_OK;
}

static HRESULT WINAPI statics_GetActivatedEventArgs( IAppInstanceStatics *iface, IActivatedEventArgs **result )
{
    WCHAR id[65];

    TRACE( "iface %p, result %p.\n", iface, result );

    *result = NULL;
    if (!get_application_id( id, ARRAY_SIZE(id) )) return HRESULT_FROM_NT( 0xc0000225 /* STATUS_NOT_FOUND */ );
    if (activation_get_start( result )) return S_OK;
    return launch_args_create( launch_arguments(), id, result );
}

static HRESULT WINAPI statics_FindOrRegisterInstanceForKey( IAppInstanceStatics *iface, HSTRING key,
                                                            IAppInstance **result )
{
    struct instance_entry *own = NULL, *free_entry = NULL, *found = NULL;
    const WCHAR *str;
    UINT32 len;
    unsigned int i;
    HANDLE process;
    HRESULT hr;

    TRACE( "iface %p, key %s, result %p.\n", iface, debugstr_hstring( key ), result );

    *result = NULL;
    if (!has_application()) return HRESULT_FROM_NT( 0xc0000225 /* STATUS_NOT_FOUND */ );
    str = WindowsGetStringRawBuffer( key, &len );
    if (!len || len > MAX_KEY_LENGTH) return E_INVALIDARG;
    if (FAILED(hr = open_table())) return hr;

    lock_table();
    prune_table();
    for (i = 0; i < MAX_INSTANCES; i++)
    {
        struct instance_entry *entry = &table->entries[i];

        if (!entry->key_length)
        {
            if (!free_entry) free_entry = entry;
            continue;
        }
        if (entry->pid == GetCurrentProcessId()) own = entry;
        if (entry->key_length == len && !memcmp( entry->key, str, len * sizeof(WCHAR) ) && !found) found = entry;
    }
    if (!found)
    {
        /* register this instance; a process has one key, a new one replaces it */
        if (!(found = own ? own : free_entry)) hr = E_OUTOFMEMORY;
        else
        {
            process = GetCurrentProcess();
            memset( found, 0, sizeof(*found) );
            found->pid = GetCurrentProcessId();
            found->creation_time = process_creation_time( process );
            memcpy( found->key, str, len * sizeof(WCHAR) );
            found->key_length = len;
            TRACE( "registered key %s.\n", debugstr_hstring( key ) );
        }
    }
    if (SUCCEEDED(hr)) hr = instance_create( found, result );
    unlock_table();
    return hr;
}

static HRESULT WINAPI statics_Unregister( IAppInstanceStatics *iface )
{
    unsigned int i;
    HRESULT hr;

    TRACE( "iface %p.\n", iface );

    if (!has_application()) return HRESULT_FROM_WIN32( APPMODEL_ERROR_NO_APPLICATION );
    if (FAILED(hr = open_table())) return hr;
    lock_table();
    for (i = 0; i < MAX_INSTANCES; i++)
        if (table->entries[i].key_length && table->entries[i].pid == GetCurrentProcessId())
            memset( &table->entries[i], 0, sizeof(table->entries[i]) );
    unlock_table();
    return S_OK;
}

static HRESULT WINAPI statics_GetInstances( IAppInstanceStatics *iface, IVector_AppInstance **result )
{
    *result = NULL;
    if (!has_application()) return HRESULT_FROM_WIN32( APPMODEL_ERROR_NO_APPLICATION );
    FIXME( "iface %p, result %p: not implemented.\n", iface, result );
    return E_NOTIMPL;
}

static const struct IAppInstanceStaticsVtbl statics_vtbl =
{
    statics_QueryInterface,
    statics_AddRef,
    statics_Release,
    /* IInspectable methods */
    statics_GetIids,
    statics_GetRuntimeClassName,
    statics_GetTrustLevel,
    /* IAppInstanceStatics methods */
    statics_get_RecommendedInstance,
    statics_GetActivatedEventArgs,
    statics_FindOrRegisterInstanceForKey,
    statics_Unregister,
    statics_GetInstances,
};

static struct static_factory app_instance_static_factory =
{
    {&static_factory_vtbl}, 1, L"Windows.ApplicationModel.AppInstance", NULL, 1,
    {{ &IID_IAppInstanceStatics, { &statics_vtbl, &app_instance_static_factory } }},
};

IActivationFactory *app_instance_factory = &app_instance_static_factory.IActivationFactory_iface;

/*
 * Windows.Storage.AccessCache: StorageApplicationPermissions, the FutureAccessList and the MostRecentlyUsedList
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

/* An access list maps a token to the absolute path of a file or folder, with the application's metadata. The lists
 * of a package are kept under HKCU\Software\Wine\AccessCache\<package family>\<list>\<token> (values Path, Metadata
 * and Time); an unpackaged process has its own. Windows keeps them in the package's settings; the files only hold
 * paths here, since there is no broker to grant access to. The MostRecentlyUsedList holds an item once (adding it
 * again moves it to the front) and drops its oldest entry beyond 25; the FutureAccessList takes 1000. */

#include "private.h"
#include "wine/weakref.h"
#include "objbase.h"
#include "appmodel.h"
#include "winreg.h"

WINE_DEFAULT_DEBUG_CHANNEL(storage);

enum list_kind { FUTURE_ACCESS_LIST, MOST_RECENTLY_USED_LIST };

static const WCHAR *const list_names[] = { L"FutureAccessList", L"MostRecentlyUsedList" };
static const WCHAR *const list_classes[] =
{
    L"Windows.Storage.AccessCache.StorageItemAccessList",
    L"Windows.Storage.AccessCache.StorageItemMostRecentlyUsedList",
};
static const UINT32 list_maximum[] = { 1000, 25 };

static SRWLOCK lists_lock = SRWLOCK_INIT;
static ULONGLONG last_time;

struct entry
{
    WCHAR token[64];
    WCHAR *path;
    WCHAR *metadata;
    ULONGLONG time;
};

static void free_entries( struct entry *entries, UINT32 count )
{
    UINT32 i;
    for (i = 0; i < count; i++)
    {
        free( entries[i].path );
        free( entries[i].metadata );
    }
    free( entries );
}

static HRESULT open_list( enum list_kind kind, BOOL create, HKEY *key )
{
    WCHAR family[PACKAGE_FAMILY_NAME_MAX_LENGTH + 1], name[MAX_PATH];
    UINT32 length = ARRAY_SIZE(family);
    LSTATUS status;

    if (GetCurrentPackageFamilyName( &length, family ) != ERROR_SUCCESS) wcscpy( family, L"unpackaged" );
    swprintf( name, ARRAY_SIZE(name), L"Software\\Wine\\AccessCache\\%s\\%s", family, list_names[kind] );
    if (create) status = RegCreateKeyExW( HKEY_CURRENT_USER, name, 0, NULL, 0, KEY_ALL_ACCESS, NULL, key, NULL );
    else status = RegOpenKeyExW( HKEY_CURRENT_USER, name, 0, KEY_ALL_ACCESS, key );
    return HRESULT_FROM_WIN32( status );
}

static WCHAR *read_string( HKEY key, const WCHAR *value )
{
    DWORD size = 0, type;
    WCHAR *data;

    if (RegQueryValueExW( key, value, NULL, &type, NULL, &size ) || type != REG_SZ) return wcsdup( L"" );
    if (!(data = calloc( 1, size + sizeof(WCHAR) ))) return NULL;
    if (RegQueryValueExW( key, value, NULL, NULL, (BYTE *)data, &size )) data[0] = 0;
    return data;
}

static int __cdecl compare_newest_first( const void *a, const void *b )
{
    const struct entry *x = a, *y = b;
    return x->time < y->time ? 1 : x->time > y->time ? -1 : 0;
}

static int __cdecl compare_oldest_first( const void *a, const void *b )
{
    return -compare_newest_first( a, b );
}

/* the entries of a list: the MostRecentlyUsedList's newest first, the FutureAccessList's in the order they came */
static HRESULT read_entries( enum list_kind kind, struct entry **out, UINT32 *count )
{
    struct entry *entries = NULL;
    DWORD subkeys = 0, i, size;
    HKEY key, item;
    HRESULT hr;

    *out = NULL;
    *count = 0;
    if (FAILED(hr = open_list( kind, FALSE, &key ))) return hr == HRESULT_FROM_WIN32( ERROR_FILE_NOT_FOUND ) ? S_OK : hr;
    if (RegQueryInfoKeyW( key, NULL, NULL, NULL, &subkeys, NULL, NULL, NULL, NULL, NULL, NULL, NULL ) ||
        (subkeys && !(entries = calloc( subkeys, sizeof(*entries) ))))
    {
        RegCloseKey( key );
        return subkeys ? E_OUTOFMEMORY : E_FAIL;
    }
    for (i = 0; i < subkeys; i++)
    {
        struct entry *e = &entries[*count];
        size = ARRAY_SIZE(e->token);
        if (RegEnumKeyExW( key, i, e->token, &size, NULL, NULL, NULL, NULL )) break;
        if (RegOpenKeyExW( key, e->token, 0, KEY_READ, &item )) continue;
        e->path = read_string( item, L"Path" );
        e->metadata = read_string( item, L"Metadata" );
        size = sizeof(e->time);
        if (RegQueryValueExW( item, L"Time", NULL, NULL, (BYTE *)&e->time, &size )) e->time = 0;
        RegCloseKey( item );
        if (!e->path || !e->metadata)
        {
            free( e->path );
            free( e->metadata );
            continue;
        }
        (*count)++;
    }
    RegCloseKey( key );
    qsort( entries, *count, sizeof(*entries), kind == MOST_RECENTLY_USED_LIST ? compare_newest_first : compare_oldest_first );
    *out = entries;
    return S_OK;
}

static HRESULT write_entry( enum list_kind kind, const WCHAR *token, const WCHAR *path, const WCHAR *metadata )
{
    ULONGLONG time;
    FILETIME now;
    HKEY key, item;
    LSTATUS status;
    HRESULT hr;

    GetSystemTimeAsFileTime( &now );
    time = ((ULONGLONG)now.dwHighDateTime << 32) | now.dwLowDateTime;
    if (time <= last_time) time = last_time + 1;   /* keeps the order of entries added within one tick */
    last_time = time;

    if (FAILED(hr = open_list( kind, TRUE, &key ))) return hr;
    status = RegCreateKeyExW( key, token, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &item, NULL );
    RegCloseKey( key );
    if (status) return HRESULT_FROM_WIN32( status );
    if (!(status = RegSetValueExW( item, L"Path", 0, REG_SZ, (const BYTE *)path, (wcslen( path ) + 1) * sizeof(WCHAR) )) &&
        !(status = RegSetValueExW( item, L"Metadata", 0, REG_SZ, (const BYTE *)metadata, (wcslen( metadata ) + 1) * sizeof(WCHAR) )))
        status = RegSetValueExW( item, L"Time", 0, REG_QWORD, (const BYTE *)&time, sizeof(time) );
    RegCloseKey( item );
    return HRESULT_FROM_WIN32( status );
}

static void delete_entry( enum list_kind kind, const WCHAR *token )
{
    HKEY key;
    if (FAILED(open_list( kind, FALSE, &key ))) return;
    RegDeleteTreeW( key, token );
    RegDeleteKeyW( key, token );
    RegCloseKey( key );
}

/* a token is a registry key name here: not empty, no backslash, shorter than 64 characters */
static HRESULT check_token( HSTRING token, const WCHAR **text )
{
    UINT32 length;
    *text = WindowsGetStringRawBuffer( token, &length );
    if (!length || length >= 64 || wcschr( *text, '\\' ) || wcslen( *text ) != length) return E_INVALIDARG;
    return S_OK;
}

/* the stored path of token, or NULL */
static WCHAR *entry_path( enum list_kind kind, const WCHAR *token )
{
    WCHAR *path = NULL;
    HKEY key, item;

    if (FAILED(open_list( kind, FALSE, &key ))) return NULL;
    if (!RegOpenKeyExW( key, token, 0, KEY_READ, &item ))
    {
        path = read_string( item, L"Path" );
        RegCloseKey( item );
    }
    RegCloseKey( key );
    if (path && !path[0])
    {
        free( path );
        path = NULL;
    }
    return path;
}

/* store file under token (a new token when token is NULL); the MostRecentlyUsedList keeps an item once */
static HRESULT add_entry( enum list_kind kind, const WCHAR *token, IStorageItem *file, HSTRING metadata, HSTRING *out )
{
    struct entry *entries;
    WCHAR new_token[64], *path;
    UINT32 count, i;
    HRESULT hr;
    GUID guid;

    if (!file) return E_INVALIDARG;
    if (FAILED(hr = storage_item_get_path( file, &path ))) return hr;

    AcquireSRWLockExclusive( &lists_lock );
    if (FAILED(hr = read_entries( kind, &entries, &count ))) goto done;
    if (!token && kind == MOST_RECENTLY_USED_LIST)
    {
        for (i = 0; i < count; i++) if (!wcsicmp( entries[i].path, path )) break;
        if (i < count)
        {
            wcscpy( new_token, entries[i].token );
            token = new_token;
        }
    }
    if (!token)
    {
        if (FAILED(hr = CoCreateGuid( &guid ))) goto done;
        StringFromGUID2( &guid, new_token, ARRAY_SIZE(new_token) );
        token = new_token;
    }
    if (kind == FUTURE_ACCESS_LIST && count >= list_maximum[kind])
    {
        WCHAR *existing = entry_path( kind, token );
        free( existing );
        if (!existing)
        {
            WARN( "the FutureAccessList is full\n" );
            hr = E_FAIL;
            goto done;
        }
    }
    if (kind == MOST_RECENTLY_USED_LIST)
    {
        /* one entry per item: another token of the same item goes */
        for (i = 0; i < count; i++)
            if (!wcsicmp( entries[i].path, path ) && wcscmp( entries[i].token, token )) delete_entry( kind, entries[i].token );
    }
    if (FAILED(hr = write_entry( kind, token, path, metadata ? WindowsGetStringRawBuffer( metadata, NULL ) : L"" ))) goto done;
    if (kind == MOST_RECENTLY_USED_LIST)
    {
        free_entries( entries, count );
        if (SUCCEEDED(read_entries( kind, &entries, &count )))
            for (i = list_maximum[kind]; i < count; i++)
            {
                FIXME( "dropping %s from the MostRecentlyUsedList without raising ItemRemoved\n", debugstr_w( entries[i].token ) );
                delete_entry( kind, entries[i].token );
            }
    }
    if (out) hr = WindowsCreateString( token, wcslen( token ), out );

done:
    ReleaseSRWLockExclusive( &lists_lock );
    free_entries( entries, count );
    free( path );
    return hr;
}

/* ---- AccessListEntryView -------------------------------------------------------------------------------------- */

struct entry_view
{
    IVectorView_AccessListEntry IVectorView_AccessListEntry_iface;
    IIterable_AccessListEntry IIterable_AccessListEntry_iface;
    LONG ref;
    UINT32 count;
    struct entry *entries;
};

struct entry_iterator
{
    IIterator_AccessListEntry IIterator_AccessListEntry_iface;
    LONG ref;
    struct entry_view *view;
    UINT32 index;
};

static HRESULT copy_entry( const struct entry *e, AccessListEntry *value )
{
    HRESULT hr;
    value->Token = value->Metadata = NULL;
    if (FAILED(hr = WindowsCreateString( e->token, wcslen( e->token ), &value->Token ))) return hr;
    if (FAILED(hr = WindowsCreateString( e->metadata, wcslen( e->metadata ), &value->Metadata )))
    {
        WindowsDeleteString( value->Token );
        value->Token = NULL;
    }
    return hr;
}

static inline struct entry_view *impl_from_IVectorView_AccessListEntry( IVectorView_AccessListEntry *iface )
{
    return CONTAINING_RECORD( iface, struct entry_view, IVectorView_AccessListEntry_iface );
}

static HRESULT WINAPI entry_view_QueryInterface( IVectorView_AccessListEntry *iface, REFIID iid, void **out )
{
    struct entry_view *impl = impl_from_IVectorView_AccessListEntry( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IVectorView_AccessListEntry ))
        *out = &impl->IVectorView_AccessListEntry_iface;
    else if (IsEqualGUID( iid, &IID_IIterable_AccessListEntry ))
        *out = &impl->IIterable_AccessListEntry_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IInspectable_AddRef( (IInspectable *)*out );
    return S_OK;
}

static ULONG WINAPI entry_view_AddRef( IVectorView_AccessListEntry *iface )
{
    struct entry_view *impl = impl_from_IVectorView_AccessListEntry( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p, ref %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI entry_view_Release( IVectorView_AccessListEntry *iface )
{
    struct entry_view *impl = impl_from_IVectorView_AccessListEntry( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p, ref %lu.\n", iface, ref );

    if (!ref)
    {
        free_entries( impl->entries, impl->count );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI entry_view_GetIids( IVectorView_AccessListEntry *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI entry_view_GetRuntimeClassName( IVectorView_AccessListEntry *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.Storage.AccessCache.AccessListEntryView";
    TRACE( "iface %p, class_name %p.\n", iface, class_name );
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, class_name );
}

static HRESULT WINAPI entry_view_GetTrustLevel( IVectorView_AccessListEntry *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI entry_view_GetAt( IVectorView_AccessListEntry *iface, UINT32 index, AccessListEntry *value )
{
    struct entry_view *impl = impl_from_IVectorView_AccessListEntry( iface );

    TRACE( "iface %p, index %u, value %p.\n", iface, index, value );

    if (!value) return E_POINTER;
    if (index >= impl->count)
    {
        value->Token = value->Metadata = NULL;
        return E_BOUNDS;
    }
    return copy_entry( &impl->entries[index], value );
}

static HRESULT WINAPI entry_view_get_Size( IVectorView_AccessListEntry *iface, UINT32 *value )
{
    struct entry_view *impl = impl_from_IVectorView_AccessListEntry( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    *value = impl->count;
    return S_OK;
}

static HRESULT WINAPI entry_view_IndexOf( IVectorView_AccessListEntry *iface, AccessListEntry element, UINT32 *index, boolean *found )
{
    struct entry_view *impl = impl_from_IVectorView_AccessListEntry( iface );
    const WCHAR *token = WindowsGetStringRawBuffer( element.Token, NULL );
    UINT32 i;

    TRACE( "iface %p, element %s, index %p, found %p.\n", iface, debugstr_hstring( element.Token ), index, found );

    if (!index || !found) return E_POINTER;
    for (i = 0; i < impl->count; i++) if (!wcscmp( impl->entries[i].token, token )) break;
    *found = i < impl->count;
    *index = *found ? i : 0;
    return S_OK;
}

static HRESULT WINAPI entry_view_GetMany( IVectorView_AccessListEntry *iface, UINT32 start, UINT32 size,
                                          AccessListEntry *items, UINT32 *count )
{
    struct entry_view *impl = impl_from_IVectorView_AccessListEntry( iface );
    UINT32 i;
    HRESULT hr;

    TRACE( "iface %p, start %u, size %u, items %p, count %p.\n", iface, start, size, items, count );

    if (!count || (size && !items)) return E_POINTER;
    *count = 0;
    if (start > impl->count) return E_BOUNDS;
    for (i = start; i < impl->count && *count < size; i++)
    {
        if (FAILED(hr = copy_entry( &impl->entries[i], &items[*count] )))
        {
            while (*count)
            {
                (*count)--;
                WindowsDeleteString( items[*count].Token );
                WindowsDeleteString( items[*count].Metadata );
            }
            return hr;
        }
        (*count)++;
    }
    return S_OK;
}

static const struct IVectorView_AccessListEntryVtbl entry_view_vtbl =
{
    entry_view_QueryInterface,
    entry_view_AddRef,
    entry_view_Release,
    /* IInspectable methods */
    entry_view_GetIids,
    entry_view_GetRuntimeClassName,
    entry_view_GetTrustLevel,
    /* IVectorView<AccessListEntry> methods */
    entry_view_GetAt,
    entry_view_get_Size,
    entry_view_IndexOf,
    entry_view_GetMany,
};

static inline struct entry_iterator *impl_from_IIterator_AccessListEntry( IIterator_AccessListEntry *iface )
{
    return CONTAINING_RECORD( iface, struct entry_iterator, IIterator_AccessListEntry_iface );
}

static HRESULT WINAPI entry_iterator_QueryInterface( IIterator_AccessListEntry *iface, REFIID iid, void **out )
{
    struct entry_iterator *impl = impl_from_IIterator_AccessListEntry( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IIterator_AccessListEntry ))
    {
        IInspectable_AddRef( (*out = &impl->IIterator_AccessListEntry_iface) );
        return S_OK;
    }
    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI entry_iterator_AddRef( IIterator_AccessListEntry *iface )
{
    struct entry_iterator *impl = impl_from_IIterator_AccessListEntry( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI entry_iterator_Release( IIterator_AccessListEntry *iface )
{
    struct entry_iterator *impl = impl_from_IIterator_AccessListEntry( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        IVectorView_AccessListEntry_Release( &impl->view->IVectorView_AccessListEntry_iface );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI entry_iterator_GetIids( IIterator_AccessListEntry *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI entry_iterator_GetRuntimeClassName( IIterator_AccessListEntry *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI entry_iterator_GetTrustLevel( IIterator_AccessListEntry *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI entry_iterator_get_Current( IIterator_AccessListEntry *iface, AccessListEntry *value )
{
    struct entry_iterator *impl = impl_from_IIterator_AccessListEntry( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    return IVectorView_AccessListEntry_GetAt( &impl->view->IVectorView_AccessListEntry_iface, impl->index, value );
}

static HRESULT WINAPI entry_iterator_get_HasCurrent( IIterator_AccessListEntry *iface, boolean *value )
{
    struct entry_iterator *impl = impl_from_IIterator_AccessListEntry( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    *value = impl->index < impl->view->count;
    return S_OK;
}

static HRESULT WINAPI entry_iterator_MoveNext( IIterator_AccessListEntry *iface, boolean *value )
{
    struct entry_iterator *impl = impl_from_IIterator_AccessListEntry( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    if (impl->index < impl->view->count) impl->index++;
    *value = impl->index < impl->view->count;
    return S_OK;
}

static HRESULT WINAPI entry_iterator_GetMany( IIterator_AccessListEntry *iface, UINT32 size, AccessListEntry *items, UINT32 *count )
{
    struct entry_iterator *impl = impl_from_IIterator_AccessListEntry( iface );
    HRESULT hr;

    TRACE( "iface %p, size %u, items %p, count %p.\n", iface, size, items, count );

    hr = IVectorView_AccessListEntry_GetMany( &impl->view->IVectorView_AccessListEntry_iface, impl->index, size, items, count );
    if (SUCCEEDED(hr)) impl->index += *count;
    return hr;
}

static const struct IIterator_AccessListEntryVtbl entry_iterator_vtbl =
{
    entry_iterator_QueryInterface,
    entry_iterator_AddRef,
    entry_iterator_Release,
    /* IInspectable methods */
    entry_iterator_GetIids,
    entry_iterator_GetRuntimeClassName,
    entry_iterator_GetTrustLevel,
    /* IIterator<AccessListEntry> methods */
    entry_iterator_get_Current,
    entry_iterator_get_HasCurrent,
    entry_iterator_MoveNext,
    entry_iterator_GetMany,
};

DEFINE_IINSPECTABLE( entry_iterable, IIterable_AccessListEntry, struct entry_view, IVectorView_AccessListEntry_iface )

static HRESULT WINAPI entry_iterable_First( IIterable_AccessListEntry *iface, IIterator_AccessListEntry **value )
{
    struct entry_view *impl = impl_from_IIterable_AccessListEntry( iface );
    struct entry_iterator *iterator;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    if (!(iterator = calloc( 1, sizeof(*iterator) ))) return E_OUTOFMEMORY;
    iterator->IIterator_AccessListEntry_iface.lpVtbl = &entry_iterator_vtbl;
    iterator->ref = 1;
    IVectorView_AccessListEntry_AddRef( (iterator->view = impl, &impl->IVectorView_AccessListEntry_iface) );
    *value = &iterator->IIterator_AccessListEntry_iface;
    return S_OK;
}

static const struct IIterable_AccessListEntryVtbl entry_iterable_vtbl =
{
    entry_iterable_QueryInterface,
    entry_iterable_AddRef,
    entry_iterable_Release,
    /* IInspectable methods */
    entry_iterable_GetIids,
    entry_iterable_GetRuntimeClassName,
    entry_iterable_GetTrustLevel,
    /* IIterable<AccessListEntry> methods */
    entry_iterable_First,
};

/* ---- StorageItemAccessList and StorageItemMostRecentlyUsedList ----------------------------------------------- */

struct access_list
{
    IStorageItemAccessList IStorageItemAccessList_iface;
    IStorageItemMostRecentlyUsedList IStorageItemMostRecentlyUsedList_iface;
    IStorageItemMostRecentlyUsedList2 IStorageItemMostRecentlyUsedList2_iface;
    enum list_kind kind;
    INIT_ONCE weak_init;
    struct weak_reference_source weak_source;
};

static inline struct access_list *impl_from_IStorageItemAccessList( IStorageItemAccessList *iface )
{
    return CONTAINING_RECORD( iface, struct access_list, IStorageItemAccessList_iface );
}

static HRESULT WINAPI access_list_QueryInterface( IStorageItemAccessList *iface, REFIID iid, void **out )
{
    struct access_list *impl = impl_from_IStorageItemAccessList( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IStorageItemAccessList ))
        *out = &impl->IStorageItemAccessList_iface;
    else if (impl->kind == MOST_RECENTLY_USED_LIST && IsEqualGUID( iid, &IID_IStorageItemMostRecentlyUsedList ))
        *out = &impl->IStorageItemMostRecentlyUsedList_iface;
    else if (impl->kind == MOST_RECENTLY_USED_LIST && IsEqualGUID( iid, &IID_IStorageItemMostRecentlyUsedList2 ))
        *out = &impl->IStorageItemMostRecentlyUsedList2_iface;
    else if (IsEqualGUID( iid, &IID_IWeakReferenceSource ))
        *out = &impl->weak_source.IWeakReferenceSource_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IInspectable_AddRef( (IInspectable *)*out );
    return S_OK;
}

/* the two lists live as long as the module */
static ULONG WINAPI access_list_AddRef( IStorageItemAccessList *iface )
{
    TRACE( "iface %p.\n", iface );
    weak_reference_strong_add_ref( &impl_from_IStorageItemAccessList( iface )->weak_source );
    return 2;
}

static ULONG WINAPI access_list_Release( IStorageItemAccessList *iface )
{
    TRACE( "iface %p.\n", iface );
    weak_reference_strong_release( &impl_from_IStorageItemAccessList( iface )->weak_source );
    return 1;
}

static HRESULT WINAPI access_list_GetIids( IStorageItemAccessList *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI access_list_GetRuntimeClassName( IStorageItemAccessList *iface, HSTRING *class_name )
{
    struct access_list *impl = impl_from_IStorageItemAccessList( iface );
    TRACE( "iface %p, class_name %p.\n", iface, class_name );
    return WindowsCreateString( list_classes[impl->kind], wcslen( list_classes[impl->kind] ), class_name );
}

static HRESULT WINAPI access_list_GetTrustLevel( IStorageItemAccessList *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI access_list_Add( IStorageItemAccessList *iface, IStorageItem *file, HSTRING metadata, HSTRING *token )
{
    struct access_list *impl = impl_from_IStorageItemAccessList( iface );

    TRACE( "iface %p, file %p, metadata %s, token %p.\n", iface, file, debugstr_hstring( metadata ), token );

    if (!token) return E_POINTER;
    *token = NULL;
    return add_entry( impl->kind, NULL, file, metadata, token );
}

static HRESULT WINAPI access_list_AddOverloadDefaultMetadata( IStorageItemAccessList *iface, IStorageItem *file, HSTRING *token )
{
    return access_list_Add( iface, file, NULL, token );
}

static HRESULT WINAPI access_list_AddOrReplace( IStorageItemAccessList *iface, HSTRING token, IStorageItem *file, HSTRING metadata )
{
    struct access_list *impl = impl_from_IStorageItemAccessList( iface );
    const WCHAR *text;
    HRESULT hr;

    TRACE( "iface %p, token %s, file %p, metadata %s.\n", iface, debugstr_hstring( token ), file, debugstr_hstring( metadata ) );

    if (FAILED(hr = check_token( token, &text ))) return hr;
    return add_entry( impl->kind, text, file, metadata, NULL );
}

static HRESULT WINAPI access_list_AddOrReplaceOverloadDefaultMetadata( IStorageItemAccessList *iface, HSTRING token, IStorageItem *file )
{
    return access_list_AddOrReplace( iface, token, file, NULL );
}

/* kind: 0 any item, 1 a file, 2 a folder */
static HRESULT get_item( struct access_list *impl, HSTRING token, UINT32 kind, void **operation )
{
    const WCHAR *text;
    WCHAR *path;
    HRESULT hr;

    if (!operation) return E_POINTER;
    *operation = NULL;
    if (FAILED(hr = check_token( token, &text ))) return hr;
    AcquireSRWLockShared( &lists_lock );
    path = entry_path( impl->kind, text );
    ReleaseSRWLockShared( &lists_lock );
    if (!path) return E_INVALIDARG;
    hr = storage_item_from_path_async( path, kind, operation );
    free( path );
    return hr;
}

static HRESULT WINAPI access_list_GetItemAsync( IStorageItemAccessList *iface, HSTRING token, IAsyncOperation_IStorageItem **operation )
{
    TRACE( "iface %p, token %s, operation %p.\n", iface, debugstr_hstring( token ), operation );
    return get_item( impl_from_IStorageItemAccessList( iface ), token, 0, (void **)operation );
}

static HRESULT WINAPI access_list_GetFileAsync( IStorageItemAccessList *iface, HSTRING token, IAsyncOperation_StorageFile **operation )
{
    TRACE( "iface %p, token %s, operation %p.\n", iface, debugstr_hstring( token ), operation );
    return get_item( impl_from_IStorageItemAccessList( iface ), token, 1, (void **)operation );
}

static HRESULT WINAPI access_list_GetFolderAsync( IStorageItemAccessList *iface, HSTRING token, IAsyncOperation_StorageFolder **operation )
{
    TRACE( "iface %p, token %s, operation %p.\n", iface, debugstr_hstring( token ), operation );
    return get_item( impl_from_IStorageItemAccessList( iface ), token, 2, (void **)operation );
}

/* the options concern Windows' broker and its cached copies: no difference here */
static HRESULT WINAPI access_list_GetItemWithOptionsAsync( IStorageItemAccessList *iface, HSTRING token, AccessCacheOptions options,
                                                           IAsyncOperation_IStorageItem **operation )
{
    TRACE( "iface %p, token %s, options %#x, operation %p.\n", iface, debugstr_hstring( token ), options, operation );
    return get_item( impl_from_IStorageItemAccessList( iface ), token, 0, (void **)operation );
}

static HRESULT WINAPI access_list_GetFileWithOptionsAsync( IStorageItemAccessList *iface, HSTRING token, AccessCacheOptions options,
                                                           IAsyncOperation_StorageFile **operation )
{
    TRACE( "iface %p, token %s, options %#x, operation %p.\n", iface, debugstr_hstring( token ), options, operation );
    return get_item( impl_from_IStorageItemAccessList( iface ), token, 1, (void **)operation );
}

static HRESULT WINAPI access_list_GetFolderWithOptionsAsync( IStorageItemAccessList *iface, HSTRING token, AccessCacheOptions options,
                                                             IAsyncOperation_StorageFolder **operation )
{
    TRACE( "iface %p, token %s, options %#x, operation %p.\n", iface, debugstr_hstring( token ), options, operation );
    return get_item( impl_from_IStorageItemAccessList( iface ), token, 2, (void **)operation );
}

static HRESULT WINAPI access_list_Remove( IStorageItemAccessList *iface, HSTRING token )
{
    struct access_list *impl = impl_from_IStorageItemAccessList( iface );
    const WCHAR *text;
    WCHAR *path;
    HRESULT hr;

    TRACE( "iface %p, token %s.\n", iface, debugstr_hstring( token ) );

    if (FAILED(hr = check_token( token, &text ))) return hr;
    AcquireSRWLockExclusive( &lists_lock );
    /* a token that is not in the list is E_INVALIDARG, as on Windows */
    if ((path = entry_path( impl->kind, text )))
    {
        delete_entry( impl->kind, text );
        free( path );
        hr = S_OK;
    }
    else hr = E_INVALIDARG;
    ReleaseSRWLockExclusive( &lists_lock );
    return hr;
}

static HRESULT WINAPI access_list_ContainsItem( IStorageItemAccessList *iface, HSTRING token, boolean *value )
{
    struct access_list *impl = impl_from_IStorageItemAccessList( iface );
    const WCHAR *text;
    WCHAR *path;

    TRACE( "iface %p, token %s, value %p.\n", iface, debugstr_hstring( token ), value );

    if (!value) return E_POINTER;
    *value = FALSE;
    if (FAILED(check_token( token, &text ))) return S_OK;
    AcquireSRWLockShared( &lists_lock );
    path = entry_path( impl->kind, text );
    ReleaseSRWLockShared( &lists_lock );
    *value = !!path;
    free( path );
    return S_OK;
}

static HRESULT WINAPI access_list_Clear( IStorageItemAccessList *iface )
{
    struct access_list *impl = impl_from_IStorageItemAccessList( iface );
    HKEY key;

    TRACE( "iface %p.\n", iface );

    AcquireSRWLockExclusive( &lists_lock );
    if (SUCCEEDED(open_list( impl->kind, FALSE, &key )))
    {
        RegDeleteTreeW( key, NULL );
        RegCloseKey( key );
    }
    ReleaseSRWLockExclusive( &lists_lock );
    return S_OK;
}

static HRESULT WINAPI access_list_CheckAccess( IStorageItemAccessList *iface, IStorageItem *file, boolean *value )
{
    struct access_list *impl = impl_from_IStorageItemAccessList( iface );
    struct entry *entries;
    UINT32 count, i;
    WCHAR *path;
    HRESULT hr;

    TRACE( "iface %p, file %p, value %p.\n", iface, file, value );

    if (!value) return E_POINTER;
    *value = FALSE;
    if (FAILED(hr = storage_item_get_path( file, &path ))) return hr;
    AcquireSRWLockShared( &lists_lock );
    hr = read_entries( impl->kind, &entries, &count );
    ReleaseSRWLockShared( &lists_lock );
    if (SUCCEEDED(hr))
    {
        for (i = 0; i < count; i++) if (!wcsicmp( entries[i].path, path )) *value = TRUE;
        free_entries( entries, count );
    }
    free( path );
    return hr;
}

static HRESULT WINAPI access_list_get_Entries( IStorageItemAccessList *iface, IVectorView_AccessListEntry **value )
{
    struct access_list *impl = impl_from_IStorageItemAccessList( iface );
    struct entry_view *view;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    *value = NULL;
    if (!(view = calloc( 1, sizeof(*view) ))) return E_OUTOFMEMORY;
    view->IVectorView_AccessListEntry_iface.lpVtbl = &entry_view_vtbl;
    view->IIterable_AccessListEntry_iface.lpVtbl = &entry_iterable_vtbl;
    view->ref = 1;
    AcquireSRWLockShared( &lists_lock );
    hr = read_entries( impl->kind, &view->entries, &view->count );
    ReleaseSRWLockShared( &lists_lock );
    if (FAILED(hr))
    {
        free( view );
        return hr;
    }
    *value = &view->IVectorView_AccessListEntry_iface;
    return S_OK;
}

static HRESULT WINAPI access_list_get_MaximumItemsAllowed( IStorageItemAccessList *iface, UINT32 *value )
{
    struct access_list *impl = impl_from_IStorageItemAccessList( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    *value = list_maximum[impl->kind];
    return S_OK;
}

static const struct IStorageItemAccessListVtbl access_list_vtbl =
{
    access_list_QueryInterface,
    access_list_AddRef,
    access_list_Release,
    /* IInspectable methods */
    access_list_GetIids,
    access_list_GetRuntimeClassName,
    access_list_GetTrustLevel,
    /* IStorageItemAccessList methods */
    access_list_AddOverloadDefaultMetadata,
    access_list_Add,
    access_list_AddOrReplaceOverloadDefaultMetadata,
    access_list_AddOrReplace,
    access_list_GetItemAsync,
    access_list_GetFileAsync,
    access_list_GetFolderAsync,
    access_list_GetItemWithOptionsAsync,
    access_list_GetFileWithOptionsAsync,
    access_list_GetFolderWithOptionsAsync,
    access_list_Remove,
    access_list_ContainsItem,
    access_list_Clear,
    access_list_CheckAccess,
    access_list_get_Entries,
    access_list_get_MaximumItemsAllowed,
};

DEFINE_IINSPECTABLE( recent_list, IStorageItemMostRecentlyUsedList, struct access_list, IStorageItemAccessList_iface )

static HRESULT WINAPI recent_list_add_ItemRemoved( IStorageItemMostRecentlyUsedList *iface,
        ITypedEventHandler_StorageItemMostRecentlyUsedList_ItemRemovedEventArgs *handler, EventRegistrationToken *token )
{
    static LONG next_token;

    FIXME( "iface %p, handler %p, token %p: ItemRemoved is not raised.\n", iface, handler, token );

    if (!handler) return E_INVALIDARG;
    if (!token) return E_POINTER;
    token->value = InterlockedIncrement( &next_token );
    return S_OK;
}

static HRESULT WINAPI recent_list_remove_ItemRemoved( IStorageItemMostRecentlyUsedList *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %s.\n", iface, wine_dbgstr_longlong( token.value ) );
    return S_OK;
}

static const struct IStorageItemMostRecentlyUsedListVtbl recent_list_vtbl =
{
    recent_list_QueryInterface,
    recent_list_AddRef,
    recent_list_Release,
    /* IInspectable methods */
    recent_list_GetIids,
    recent_list_GetRuntimeClassName,
    recent_list_GetTrustLevel,
    /* IStorageItemMostRecentlyUsedList methods */
    recent_list_add_ItemRemoved,
    recent_list_remove_ItemRemoved,
};

DEFINE_IINSPECTABLE( recent_list2, IStorageItemMostRecentlyUsedList2, struct access_list, IStorageItemAccessList_iface )

/* the visibility (the item in the system's own recent list too) is not kept */
static HRESULT WINAPI recent_list2_AddWithMetadataAndVisibility( IStorageItemMostRecentlyUsedList2 *iface, IStorageItem *file,
        HSTRING metadata, RecentStorageItemVisibility visibility, HSTRING *token )
{
    struct access_list *impl = impl_from_IStorageItemMostRecentlyUsedList2( iface );
    TRACE( "iface %p, file %p, metadata %s, visibility %d, token %p.\n", iface, file, debugstr_hstring( metadata ), visibility, token );
    return access_list_Add( &impl->IStorageItemAccessList_iface, file, metadata, token );
}

static HRESULT WINAPI recent_list2_AddOrReplaceWithMetadataAndVisibility( IStorageItemMostRecentlyUsedList2 *iface, HSTRING token,
        IStorageItem *file, HSTRING metadata, RecentStorageItemVisibility visibility )
{
    struct access_list *impl = impl_from_IStorageItemMostRecentlyUsedList2( iface );
    TRACE( "iface %p, token %s, file %p, metadata %s, visibility %d.\n", iface, debugstr_hstring( token ), file,
           debugstr_hstring( metadata ), visibility );
    return access_list_AddOrReplace( &impl->IStorageItemAccessList_iface, token, file, metadata );
}

static const struct IStorageItemMostRecentlyUsedList2Vtbl recent_list2_vtbl =
{
    recent_list2_QueryInterface,
    recent_list2_AddRef,
    recent_list2_Release,
    /* IInspectable methods */
    recent_list2_GetIids,
    recent_list2_GetRuntimeClassName,
    recent_list2_GetTrustLevel,
    /* IStorageItemMostRecentlyUsedList2 methods */
    recent_list2_AddWithMetadataAndVisibility,
    recent_list2_AddOrReplaceWithMetadataAndVisibility,
};

static struct access_list future_access_list =
{
    {&access_list_vtbl},
    {&recent_list_vtbl},
    {&recent_list2_vtbl},
    FUTURE_ACCESS_LIST,
    INIT_ONCE_STATIC_INIT,
};

static struct access_list most_recently_used_list =
{
    {&access_list_vtbl},
    {&recent_list_vtbl},
    {&recent_list2_vtbl},
    MOST_RECENTLY_USED_LIST,
    INIT_ONCE_STATIC_INIT,
};

static BOOL WINAPI access_list_init( INIT_ONCE *once, void *param, void **context )
{
    struct access_list *list = param;

    return SUCCEEDED(weak_reference_source_init( &list->weak_source, (IUnknown *)&list->IStorageItemAccessList_iface ));
}

/* ---- StorageApplicationPermissions --------------------------------------------------------------------------- */

struct permissions_statics
{
    IActivationFactory IActivationFactory_iface;
    IStorageApplicationPermissionsStatics IStorageApplicationPermissionsStatics_iface;
    IStorageApplicationPermissionsStatics2 IStorageApplicationPermissionsStatics2_iface;
    LONG ref;
};

static inline struct permissions_statics *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct permissions_statics, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct permissions_statics *impl = impl_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IActivationFactory ))
        *out = &impl->IActivationFactory_iface;
    else if (IsEqualGUID( iid, &IID_IStorageApplicationPermissionsStatics ))
        *out = &impl->IStorageApplicationPermissionsStatics_iface;
    else if (IsEqualGUID( iid, &IID_IStorageApplicationPermissionsStatics2 ))
        *out = &impl->IStorageApplicationPermissionsStatics2_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IInspectable_AddRef( (IInspectable *)*out );
    return S_OK;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    struct permissions_statics *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p, ref %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    struct permissions_statics *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    TRACE( "iface %p, ref %lu.\n", iface, ref );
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
    TRACE( "iface %p, instance %p: a static class.\n", iface, instance );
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

DEFINE_IINSPECTABLE( permissions_statics, IStorageApplicationPermissionsStatics, struct permissions_statics, IActivationFactory_iface )

static HRESULT WINAPI permissions_statics_get_FutureAccessList( IStorageApplicationPermissionsStatics *iface, IStorageItemAccessList **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    *value = NULL;
    if (!InitOnceExecuteOnce( &future_access_list.weak_init, access_list_init, &future_access_list, NULL )) return E_OUTOFMEMORY;
    IStorageItemAccessList_AddRef( (*value = &future_access_list.IStorageItemAccessList_iface) );
    return S_OK;
}

static HRESULT WINAPI permissions_statics_get_MostRecentlyUsedList( IStorageApplicationPermissionsStatics *iface,
                                                                   IStorageItemMostRecentlyUsedList **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    *value = NULL;
    if (!InitOnceExecuteOnce( &most_recently_used_list.weak_init, access_list_init, &most_recently_used_list, NULL )) return E_OUTOFMEMORY;
    IStorageItemMostRecentlyUsedList_AddRef( (*value = &most_recently_used_list.IStorageItemMostRecentlyUsedList_iface) );
    return S_OK;
}

static const struct IStorageApplicationPermissionsStaticsVtbl permissions_statics_vtbl =
{
    permissions_statics_QueryInterface,
    permissions_statics_AddRef,
    permissions_statics_Release,
    /* IInspectable methods */
    permissions_statics_GetIids,
    permissions_statics_GetRuntimeClassName,
    permissions_statics_GetTrustLevel,
    /* IStorageApplicationPermissionsStatics methods */
    permissions_statics_get_FutureAccessList,
    permissions_statics_get_MostRecentlyUsedList,
};

DEFINE_IINSPECTABLE( permissions_statics2, IStorageApplicationPermissionsStatics2, struct permissions_statics, IActivationFactory_iface )

/* one user per session here: the lists of another user are the current user's */
static HRESULT WINAPI permissions_statics2_GetFutureAccessListForUser( IStorageApplicationPermissionsStatics2 *iface, __x_ABI_CWindows_CSystem_CIUser *user,
                                                                      IStorageItemAccessList **value )
{
    FIXME( "iface %p, user %p, value %p: the current user's list.\n", iface, user, value );
    return permissions_statics_get_FutureAccessList( NULL, value );
}

static HRESULT WINAPI permissions_statics2_GetMostRecentlyUsedListForUser( IStorageApplicationPermissionsStatics2 *iface, __x_ABI_CWindows_CSystem_CIUser *user,
                                                                          IStorageItemMostRecentlyUsedList **value )
{
    FIXME( "iface %p, user %p, value %p: the current user's list.\n", iface, user, value );
    return permissions_statics_get_MostRecentlyUsedList( NULL, value );
}

static const struct IStorageApplicationPermissionsStatics2Vtbl permissions_statics2_vtbl =
{
    permissions_statics2_QueryInterface,
    permissions_statics2_AddRef,
    permissions_statics2_Release,
    /* IInspectable methods */
    permissions_statics2_GetIids,
    permissions_statics2_GetRuntimeClassName,
    permissions_statics2_GetTrustLevel,
    /* IStorageApplicationPermissionsStatics2 methods */
    permissions_statics2_GetFutureAccessListForUser,
    permissions_statics2_GetMostRecentlyUsedListForUser,
};

static struct permissions_statics permissions_statics =
{
    {&factory_vtbl},
    {&permissions_statics_vtbl},
    {&permissions_statics2_vtbl},
    1,
};

IActivationFactory *storage_application_permissions_factory = &permissions_statics.IActivationFactory_iface;

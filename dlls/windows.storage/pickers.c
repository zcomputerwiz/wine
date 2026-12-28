/* WinRT Windows.Storage.Pickers Implementation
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
 * FileOpenPicker, FileSavePicker and FolderPicker show the shell's file dialog (IFileOpenDialog, IFileSaveDialog),
 * owned by the window given with IInitializeWithWindow, or else by the CoreWindow of the calling thread. What they do
 * was measured on Windows 11 build 26300 (tests/uwp/u1_1 of WineExplorer and dlls/windows.storage/tests):
 *  - the file type lists take "*" (not in the save picker's choices) and extensions of one dot and no other dot
 *    (".txt", "." and ".t xt" are taken; "txt", "*.txt", "" and ".tar.gz" give E_INVALIDARG); ReplaceAll checks nothing.
 *  - a save choice with no extension gives E_FAIL; every insert appends, a name given again too (Lookup and Remove
 *    find the first entry of a name); Remove of a missing name gives E_FAIL; the choices are not iterable
 *    (E_NOINTERFACE), GetView gives E_NOTIMPL. The pickers and the choices are not agile, the extension vectors are.
 *  - ViewMode is List or Thumbnail, SuggestedStartLocation DocumentsLibrary to Objects3D (Unspecified is refused),
 *    else E_INVALIDARG. DefaultFileExtension takes an extension as above and reads it back.
 *  - an open picker with no file types and a save picker with no choices fail in the call (E_FAIL); a folder picker
 *    needs no file types.
 *  - with no window to own the dialog, the operation fails with ERROR_INVALID_WINDOW_HANDLE.
 *  - a cancelled pick gives null, or an empty list for PickMultipleFilesAsync. The save picker creates the chosen
 *    file (empty) if it is missing, and adds the first extension of the chosen type to a name whose extension is not
 *    one of the type's ("new" and "new.md" become "new.txt" and "new.md.txt").
 * Windows shows the dialog in another process (PickerHost.exe); here it is shown on a thread of its own, started from
 * the thread pool once the pick call has returned, so that the owner window's thread keeps answering.
 */

#include <stdlib.h>

#include "private.h"
#include "objbase.h"
#include "winuser.h"
#include "roapi.h"
#include "shlobj.h"
#include "knownfolders.h"

#include "initguid.h"
#define WIDL_using_Windows_Storage_Pickers
#include "windows.storage.pickers.h"
#define WIDL_using_Windows_UI_Core
#include "windows.ui.core.h"
#include "windows.ui.core.corewindow.interop.h"

WINE_DEFAULT_DEBUG_CHANNEL(storage);

/* the module links no uuid library (main.c defines its interfaces): the shell's ones are defined here */
DEFINE_GUID(CLSID_FileOpenDialog, 0xdc1c5a9c, 0xe88a, 0x4dde, 0xa5, 0xa1, 0x60, 0xf8, 0x2a, 0x20, 0xae, 0xf7);
DEFINE_GUID(CLSID_FileSaveDialog, 0xc0b4e2f3, 0xba21, 0x4773, 0x8d, 0xba, 0x33, 0x5e, 0xc9, 0x46, 0xeb, 0x8b);
DEFINE_GUID(IID_IFileOpenDialog, 0xd57c7288, 0xd4ad, 0x4768, 0xbe, 0x02, 0x9d, 0x96, 0x95, 0x32, 0xd9, 0x60);
DEFINE_GUID(IID_IFileSaveDialog, 0x84bccd23, 0x5fde, 0x4cdb, 0xae, 0xa4, 0xaf, 0x64, 0xb8, 0x3d, 0x78, 0xab);
DEFINE_GUID(IID_IShellItem, 0x43826d1e, 0xe718, 0x42ee, 0xbc, 0x55, 0xa1, 0xe2, 0x61, 0xc3, 0x7b, 0xfe);
DEFINE_GUID(IID_IInitializeWithWindow, 0x3e68d4bd, 0x7135, 0x4d10, 0x80, 0x18, 0x9f, 0xb6, 0xd9, 0xf3, 0x3f, 0xa1);
DEFINE_GUID(IID_IFileDialogEvents, 0x973510db, 0x7d7f, 0x452b, 0x89, 0x75, 0x74, 0xa8, 0x58, 0x28, 0xd3, 0x54);
DEFINE_GUID(IID_IServiceProvider, 0x6d5140c1, 0x7436, 0x11ce, 0x80, 0x34, 0x00, 0xaa, 0x00, 0x60, 0x09, 0xfa);
DEFINE_GUID(IID_IFolderView, 0xcde725b0, 0xccc9, 0x4519, 0x91, 0x7e, 0x32, 0x5d, 0x72, 0xfa, 0xb4, 0xce);

enum picker_kind { PICK_OPEN, PICK_SAVE, PICK_FOLDER };

/* ".txt", "." or "*" (when allowed): one dot, first, and no wildcard (Windows 11) */
static BOOL extension_valid( HSTRING value, BOOL allow_star )
{
    UINT32 len, i;
    const WCHAR *s = WindowsGetStringRawBuffer( value, &len );

    if (!len) return FALSE;
    if (len == 1 && s[0] == '*') return allow_star;
    if (s[0] != '.') return FALSE;
    for (i = 1; i < len; i++) if (s[i] == '.' || s[i] == '*' || s[i] == '?') return FALSE;
    return TRUE;
}

/*
 * FileExtensionVector: a vector of strings (vector.c) whose Append, InsertAt and SetAt check the extension; of the pickers and of
 * the QueryOptions (query.c)
 */

struct extension_vector
{
    IVector_HSTRING IVector_HSTRING_iface;
    IIterable_HSTRING IIterable_HSTRING_iface;
    LONG ref;
    IVector_HSTRING *inner;
    BOOL allow_star;
};

static inline struct extension_vector *impl_from_IVector_HSTRING( IVector_HSTRING *iface )
{
    return CONTAINING_RECORD( iface, struct extension_vector, IVector_HSTRING_iface );
}

static HRESULT WINAPI extensions_QueryInterface( IVector_HSTRING *iface, REFIID iid, void **out )
{
    struct extension_vector *impl = impl_from_IVector_HSTRING( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IVector_HSTRING ))
        *out = &impl->IVector_HSTRING_iface;
    else if (IsEqualGUID( iid, &IID_IIterable_HSTRING ))
        *out = &impl->IIterable_HSTRING_iface;
    else
    {
        *out = NULL;
        return E_NOINTERFACE;
    }
    IInspectable_AddRef( (IInspectable *)*out );
    return S_OK;
}

static ULONG WINAPI extensions_AddRef( IVector_HSTRING *iface )
{
    return InterlockedIncrement( &impl_from_IVector_HSTRING( iface )->ref );
}

static ULONG WINAPI extensions_Release( IVector_HSTRING *iface )
{
    struct extension_vector *impl = impl_from_IVector_HSTRING( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        IVector_HSTRING_Release( impl->inner );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI extensions_GetIids( IVector_HSTRING *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI extensions_GetRuntimeClassName( IVector_HSTRING *iface, HSTRING *class_name )
{
    return WindowsCreateString( RuntimeClass_Windows_Storage_Pickers_FileExtensionVector,
                                wcslen( RuntimeClass_Windows_Storage_Pickers_FileExtensionVector ), class_name );
}

static HRESULT WINAPI extensions_GetTrustLevel( IVector_HSTRING *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI extensions_GetAt( IVector_HSTRING *iface, UINT32 index, HSTRING *value )
{
    return IVector_HSTRING_GetAt( impl_from_IVector_HSTRING( iface )->inner, index, value );
}

static HRESULT WINAPI extensions_get_Size( IVector_HSTRING *iface, UINT32 *value )
{
    return IVector_HSTRING_get_Size( impl_from_IVector_HSTRING( iface )->inner, value );
}

static HRESULT WINAPI extensions_GetView( IVector_HSTRING *iface, IVectorView_HSTRING **value )
{
    return IVector_HSTRING_GetView( impl_from_IVector_HSTRING( iface )->inner, value );
}

static HRESULT WINAPI extensions_IndexOf( IVector_HSTRING *iface, HSTRING element, UINT32 *index, BOOLEAN *found )
{
    return IVector_HSTRING_IndexOf( impl_from_IVector_HSTRING( iface )->inner, element, index, found );
}

static HRESULT WINAPI extensions_SetAt( IVector_HSTRING *iface, UINT32 index, HSTRING value )
{
    struct extension_vector *impl = impl_from_IVector_HSTRING( iface );

    TRACE( "iface %p, index %u, value %s.\n", iface, index, debugstr_w( WindowsGetStringRawBuffer( value, NULL ) ) );

    if (!extension_valid( value, impl->allow_star )) return E_INVALIDARG;
    return IVector_HSTRING_SetAt( impl->inner, index, value );
}

static HRESULT WINAPI extensions_InsertAt( IVector_HSTRING *iface, UINT32 index, HSTRING value )
{
    struct extension_vector *impl = impl_from_IVector_HSTRING( iface );

    TRACE( "iface %p, index %u, value %s.\n", iface, index, debugstr_w( WindowsGetStringRawBuffer( value, NULL ) ) );

    if (!extension_valid( value, impl->allow_star )) return E_INVALIDARG;
    return IVector_HSTRING_InsertAt( impl->inner, index, value );
}

static HRESULT WINAPI extensions_RemoveAt( IVector_HSTRING *iface, UINT32 index )
{
    return IVector_HSTRING_RemoveAt( impl_from_IVector_HSTRING( iface )->inner, index );
}

static HRESULT WINAPI extensions_Append( IVector_HSTRING *iface, HSTRING value )
{
    struct extension_vector *impl = impl_from_IVector_HSTRING( iface );

    TRACE( "iface %p, value %s.\n", iface, debugstr_w( WindowsGetStringRawBuffer( value, NULL ) ) );

    if (!extension_valid( value, impl->allow_star )) return E_INVALIDARG;
    return IVector_HSTRING_Append( impl->inner, value );
}

static HRESULT WINAPI extensions_RemoveAtEnd( IVector_HSTRING *iface )
{
    return IVector_HSTRING_RemoveAtEnd( impl_from_IVector_HSTRING( iface )->inner );
}

static HRESULT WINAPI extensions_Clear( IVector_HSTRING *iface )
{
    return IVector_HSTRING_Clear( impl_from_IVector_HSTRING( iface )->inner );
}

static HRESULT WINAPI extensions_GetMany( IVector_HSTRING *iface, UINT32 start_index, UINT32 items_size,
                                          HSTRING *items, UINT32 *count )
{
    return IVector_HSTRING_GetMany( impl_from_IVector_HSTRING( iface )->inner, start_index, items_size, items, count );
}

/* Windows checks nothing here */
static HRESULT WINAPI extensions_ReplaceAll( IVector_HSTRING *iface, UINT32 count, HSTRING *items )
{
    return IVector_HSTRING_ReplaceAll( impl_from_IVector_HSTRING( iface )->inner, count, items );
}

static const struct IVector_HSTRINGVtbl extensions_vtbl =
{
    extensions_QueryInterface,
    extensions_AddRef,
    extensions_Release,
    /* IInspectable methods */
    extensions_GetIids,
    extensions_GetRuntimeClassName,
    extensions_GetTrustLevel,
    /* IVector<HSTRING> methods */
    extensions_GetAt,
    extensions_get_Size,
    extensions_GetView,
    extensions_IndexOf,
    extensions_SetAt,
    extensions_InsertAt,
    extensions_RemoveAt,
    extensions_Append,
    extensions_RemoveAtEnd,
    extensions_Clear,
    extensions_GetMany,
    extensions_ReplaceAll,
};

DEFINE_IINSPECTABLE( extensions_iterable, IIterable_HSTRING, struct extension_vector, IVector_HSTRING_iface )

static HRESULT WINAPI extensions_iterable_First( IIterable_HSTRING *iface, IIterator_HSTRING **value )
{
    struct extension_vector *impl = impl_from_IIterable_HSTRING( iface );
    IIterable_HSTRING *iterable;
    HRESULT hr;

    if (FAILED(hr = IVector_HSTRING_QueryInterface( impl->inner, &IID_IIterable_HSTRING, (void **)&iterable ))) return hr;
    hr = IIterable_HSTRING_First( iterable, value );
    IIterable_HSTRING_Release( iterable );
    return hr;
}

static const struct IIterable_HSTRINGVtbl extensions_iterable_vtbl =
{
    extensions_iterable_QueryInterface,
    extensions_iterable_AddRef,
    extensions_iterable_Release,
    /* IInspectable methods */
    extensions_iterable_GetIids,
    extensions_iterable_GetRuntimeClassName,
    extensions_iterable_GetTrustLevel,
    /* IIterable<HSTRING> methods */
    extensions_iterable_First,
};

HRESULT extension_vector_create( BOOL allow_star, IVector_HSTRING **out )
{
    struct extension_vector *impl;
    HRESULT hr;

    *out = NULL;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    if (FAILED(hr = vector_hstring_create( &impl->inner )))
    {
        free( impl );
        return hr;
    }
    impl->IVector_HSTRING_iface.lpVtbl = &extensions_vtbl;
    impl->IIterable_HSTRING_iface.lpVtbl = &extensions_iterable_vtbl;
    impl->ref = 1;
    impl->allow_star = allow_star;
    *out = &impl->IVector_HSTRING_iface;
    return S_OK;
}

/*
 * FilePickerFileTypesOrderedMap: the save picker's choices, in the order they were added
 */

struct choice
{
    HSTRING name;
    IVector_HSTRING *extensions;
};

struct type_map
{
    IMap_HSTRING_IVector_HSTRING IMap_HSTRING_IVector_HSTRING_iface;
    LONG ref;
    CRITICAL_SECTION cs;
    struct choice *choices;
    UINT32 count;
    UINT32 capacity;
};

static inline struct type_map *impl_from_IMap_HSTRING_IVector_HSTRING( IMap_HSTRING_IVector_HSTRING *iface )
{
    return CONTAINING_RECORD( iface, struct type_map, IMap_HSTRING_IVector_HSTRING_iface );
}

/* Windows does not give IIterable here (a range-for over the choices fails with E_NOINTERFACE), nor IAgileObject */
static HRESULT WINAPI type_map_QueryInterface( IMap_HSTRING_IVector_HSTRING *iface, REFIID iid, void **out )
{
    struct type_map *impl = impl_from_IMap_HSTRING_IVector_HSTRING( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IMap_HSTRING_IVector_HSTRING ))
    {
        *out = &impl->IMap_HSTRING_IVector_HSTRING_iface;
        IInspectable_AddRef( (IInspectable *)*out );
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI type_map_AddRef( IMap_HSTRING_IVector_HSTRING *iface )
{
    return InterlockedIncrement( &impl_from_IMap_HSTRING_IVector_HSTRING( iface )->ref );
}

static void choice_free( struct choice *choice )
{
    WindowsDeleteString( choice->name );
    IVector_HSTRING_Release( choice->extensions );
}

static ULONG WINAPI type_map_Release( IMap_HSTRING_IVector_HSTRING *iface )
{
    struct type_map *impl = impl_from_IMap_HSTRING_IVector_HSTRING( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    UINT32 i;

    if (!ref)
    {
        for (i = 0; i < impl->count; i++) choice_free( &impl->choices[i] );
        free( impl->choices );
        impl->cs.DebugInfo->Spare[0] = 0;
        DeleteCriticalSection( &impl->cs );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI type_map_GetIids( IMap_HSTRING_IVector_HSTRING *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI type_map_GetRuntimeClassName( IMap_HSTRING_IVector_HSTRING *iface, HSTRING *class_name )
{
    return WindowsCreateString( RuntimeClass_Windows_Storage_Pickers_FilePickerFileTypesOrderedMap,
                                wcslen( RuntimeClass_Windows_Storage_Pickers_FilePickerFileTypesOrderedMap ), class_name );
}

static HRESULT WINAPI type_map_GetTrustLevel( IMap_HSTRING_IVector_HSTRING *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static int type_map_find( struct type_map *impl, HSTRING key )
{
    INT32 order;
    UINT32 i;

    for (i = 0; i < impl->count; i++)
        if (SUCCEEDED(WindowsCompareStringOrdinal( impl->choices[i].name, key, &order )) && !order) return i;
    return -1;
}

static HRESULT WINAPI type_map_Lookup( IMap_HSTRING_IVector_HSTRING *iface, HSTRING key, IVector_HSTRING **value )
{
    struct type_map *impl = impl_from_IMap_HSTRING_IVector_HSTRING( iface );
    HRESULT hr = E_BOUNDS;
    int i;

    TRACE( "iface %p, key %s, value %p.\n", iface, debugstr_w( WindowsGetStringRawBuffer( key, NULL ) ), value );

    if (!value) return E_POINTER;
    *value = NULL;
    EnterCriticalSection( &impl->cs );
    if ((i = type_map_find( impl, key )) >= 0)
    {
        IVector_HSTRING_AddRef( (*value = impl->choices[i].extensions) );
        hr = S_OK;
    }
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static HRESULT WINAPI type_map_get_Size( IMap_HSTRING_IVector_HSTRING *iface, UINT32 *size )
{
    struct type_map *impl = impl_from_IMap_HSTRING_IVector_HSTRING( iface );

    if (!size) return E_POINTER;
    EnterCriticalSection( &impl->cs );
    *size = impl->count;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI type_map_HasKey( IMap_HSTRING_IVector_HSTRING *iface, HSTRING key, boolean *found )
{
    struct type_map *impl = impl_from_IMap_HSTRING_IVector_HSTRING( iface );

    if (!found) return E_POINTER;
    EnterCriticalSection( &impl->cs );
    *found = type_map_find( impl, key ) >= 0;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI type_map_GetView( IMap_HSTRING_IVector_HSTRING *iface, IMapView_HSTRING_IVector_HSTRING **view )
{
    TRACE( "iface %p, view %p: E_NOTIMPL, as Windows.\n", iface, view );
    if (view) *view = NULL;
    return E_NOTIMPL;
}

/* the extensions are copied into a FileExtensionVector of the choice's own; as on Windows every insert appends, a
 * name given again included (Lookup and Remove then find the first one), and nothing is ever reported replaced */
static HRESULT WINAPI type_map_Insert( IMap_HSTRING_IVector_HSTRING *iface, HSTRING key, IVector_HSTRING *value,
                                       boolean *replaced )
{
    struct type_map *impl = impl_from_IMap_HSTRING_IVector_HSTRING( iface );
    IVector_HSTRING *copy;
    UINT32 size, i;
    HSTRING name;
    HRESULT hr;

    TRACE( "iface %p, key %s, value %p, replaced %p.\n", iface, debugstr_w( WindowsGetStringRawBuffer( key, NULL ) ),
           value, replaced );

    if (!value || !replaced) return E_POINTER;
    *replaced = FALSE;
    if (FAILED(hr = IVector_HSTRING_get_Size( value, &size ))) return hr;
    if (!size) return E_FAIL;
    if (FAILED(hr = extension_vector_create( FALSE, &copy ))) return hr;
    for (i = 0; i < size && SUCCEEDED(hr); i++)
    {
        HSTRING extension;
        if (FAILED(hr = IVector_HSTRING_GetAt( value, i, &extension ))) break;
        hr = IVector_HSTRING_Append( copy, extension );
        WindowsDeleteString( extension );
    }
    if (FAILED(hr))
    {
        IVector_HSTRING_Release( copy );
        return hr;
    }

    EnterCriticalSection( &impl->cs );
    if (impl->count == impl->capacity)
    {
        UINT32 capacity = max( 4, impl->capacity * 2 );
        struct choice *choices = realloc( impl->choices, capacity * sizeof(*choices) );

        if (!choices) hr = E_OUTOFMEMORY;
        else
        {
            impl->choices = choices;
            impl->capacity = capacity;
        }
    }
    if (SUCCEEDED(hr) && SUCCEEDED(hr = WindowsDuplicateString( key, &name )))
    {
        impl->choices[impl->count].name = name;
        impl->choices[impl->count].extensions = copy;
        impl->count++;
        copy = NULL;
    }
    LeaveCriticalSection( &impl->cs );
    if (copy) IVector_HSTRING_Release( copy );
    return hr;
}

static HRESULT WINAPI type_map_Remove( IMap_HSTRING_IVector_HSTRING *iface, HSTRING key )
{
    struct type_map *impl = impl_from_IMap_HSTRING_IVector_HSTRING( iface );
    HRESULT hr = E_FAIL;
    int i;

    TRACE( "iface %p, key %s.\n", iface, debugstr_w( WindowsGetStringRawBuffer( key, NULL ) ) );

    EnterCriticalSection( &impl->cs );
    if ((i = type_map_find( impl, key )) >= 0)
    {
        choice_free( &impl->choices[i] );
        memmove( &impl->choices[i], &impl->choices[i + 1], (impl->count - i - 1) * sizeof(*impl->choices) );
        impl->count--;
        hr = S_OK;
    }
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static HRESULT WINAPI type_map_Clear( IMap_HSTRING_IVector_HSTRING *iface )
{
    struct type_map *impl = impl_from_IMap_HSTRING_IVector_HSTRING( iface );
    UINT32 i;

    EnterCriticalSection( &impl->cs );
    for (i = 0; i < impl->count; i++) choice_free( &impl->choices[i] );
    impl->count = 0;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static const struct IMap_HSTRING_IVector_HSTRINGVtbl type_map_vtbl =
{
    type_map_QueryInterface,
    type_map_AddRef,
    type_map_Release,
    /* IInspectable methods */
    type_map_GetIids,
    type_map_GetRuntimeClassName,
    type_map_GetTrustLevel,
    /* IMap<HSTRING, IVector<HSTRING>> methods */
    type_map_Lookup,
    type_map_get_Size,
    type_map_HasKey,
    type_map_GetView,
    type_map_Insert,
    type_map_Remove,
    type_map_Clear,
};

static HRESULT type_map_create( IMap_HSTRING_IVector_HSTRING **out )
{
    struct type_map *impl;

    *out = NULL;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IMap_HSTRING_IVector_HSTRING_iface.lpVtbl = &type_map_vtbl;
    impl->ref = 1;
    InitializeCriticalSectionEx( &impl->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    impl->cs.DebugInfo->Spare[0] = (DWORD_PTR)(__FILE__ ": type_map.cs");
    *out = &impl->IMap_HSTRING_IVector_HSTRING_iface;
    return S_OK;
}

/*
 * The pick: everything the dialog needs is copied when the pick starts, the dialog runs on a thread of its own
 */

struct file_type
{
    WCHAR *name;
    WCHAR *spec;       /* "*.txt;*.md" */
    WCHAR *extension;  /* the first one, with its dot */
    WCHAR **all;       /* every extension of a save choice, with their dots */
    UINT32 all_count;
};

struct pick_params
{
    IUnknown IUnknown_iface;
    LONG ref;
    enum picker_kind kind;
    BOOL multiple;
    HWND owner;
    PickerLocationId start;
    PickerViewMode view_mode;
    WCHAR *settings;
    WCHAR *commit;
    WCHAR *file_name;
    WCHAR *save_path;
    struct file_type *types;
    UINT32 type_count;
    /* the result */
    HRESULT hr;
    WCHAR **paths;
    UINT32 path_count;
};

static void pick_params_destroy( struct pick_params *params )
{
    UINT32 i, j;

    free( params->settings );
    free( params->commit );
    free( params->file_name );
    free( params->save_path );
    for (i = 0; i < params->type_count; i++)
    {
        free( params->types[i].name );
        free( params->types[i].spec );
        free( params->types[i].extension );
        for (j = 0; j < params->types[i].all_count; j++) free( params->types[i].all[j] );
        free( params->types[i].all );
    }
    free( params->types );
    for (i = 0; i < params->path_count; i++) free( params->paths[i] );
    free( params->paths );
    free( params );
}

DEFINE_ASYNC_PARAMS( pick_params )

static WCHAR *hstring_dup( HSTRING value )
{
    UINT32 len;
    const WCHAR *s = WindowsGetStringRawBuffer( value, &len );
    WCHAR *copy;

    if (!len) return NULL;
    if ((copy = malloc( (len + 1) * sizeof(WCHAR) ))) { memcpy( copy, s, len * sizeof(WCHAR) ); copy[len] = 0; }
    return copy;
}

/* a file type of the extensions of a vector: the spec, the first extension, and all of them */
static HRESULT file_type_fill( struct file_type *type, IVector_HSTRING *extensions )
{
    UINT32 size, i, len = 0;
    HSTRING value;
    HRESULT hr;

    if (FAILED(hr = IVector_HSTRING_get_Size( extensions, &size ))) return hr;
    if (!(type->all = calloc( size ? size : 1, sizeof(*type->all) ))) return E_OUTOFMEMORY;
    for (i = 0; i < size; i++)
    {
        if (FAILED(hr = IVector_HSTRING_GetAt( extensions, i, &value ))) return hr;
        type->all[type->all_count] = hstring_dup( value );
        WindowsDeleteString( value );
        if (!type->all[type->all_count]) continue;
        len += wcslen( type->all[type->all_count] ) + 3;
        type->all_count++;
    }
    if (!(type->spec = calloc( len + 4, sizeof(WCHAR) ))) return E_OUTOFMEMORY;
    for (i = 0; i < type->all_count; i++)
    {
        if (!wcscmp( type->all[i], L"*" ))
        {
            wcscpy( type->spec, L"*.*" );
            break;
        }
        if (i) wcscat( type->spec, L";" );
        wcscat( type->spec, L"*" );
        wcscat( type->spec, type->all[i] );
    }
    if (type->all_count && wcscmp( type->all[0], L"*" )) type->extension = wcsdup( type->all[0] );
    return S_OK;
}

static const GUID *start_folder( PickerLocationId start )
{
    switch (start)
    {
    case PickerLocationId_DocumentsLibrary: return &FOLDERID_Documents;
    case PickerLocationId_ComputerFolder: return &FOLDERID_ComputerFolder;
    case PickerLocationId_Desktop: return &FOLDERID_Desktop;
    case PickerLocationId_Downloads: return &FOLDERID_Downloads;
    case PickerLocationId_HomeGroup: return &FOLDERID_HomeGroup;
    case PickerLocationId_MusicLibrary: return &FOLDERID_Music;
    case PickerLocationId_PicturesLibrary: return &FOLDERID_Pictures;
    case PickerLocationId_VideosLibrary: return &FOLDERID_Videos;
    case PickerLocationId_Objects3D: return &FOLDERID_Objects3D;
    default: return NULL;
    }
}

static HRESULT add_path( struct pick_params *params, IShellItem *item )
{
    WCHAR *path, **paths;
    HRESULT hr;

    if (FAILED(hr = IShellItem_GetDisplayName( item, SIGDN_FILESYSPATH, &path ))) return hr;
    if (!(paths = realloc( params->paths, (params->path_count + 1) * sizeof(*paths) )))
    {
        CoTaskMemFree( path );
        return E_OUTOFMEMORY;
    }
    params->paths = paths;
    params->paths[params->path_count] = wcsdup( path );
    CoTaskMemFree( path );
    if (!params->paths[params->path_count]) return E_OUTOFMEMORY;
    params->path_count++;
    return S_OK;
}

/* a saved name whose extension is not one of the chosen type's gets the type's first extension */
static HRESULT save_path_fixup( struct pick_params *params, IFileDialog *dialog )
{
    WCHAR *path = params->paths[0], *dot, *slash, *fixed;
    struct file_type *type;
    UINT index = 1, i;

    IFileDialog_GetFileTypeIndex( dialog, &index );
    if (!params->type_count) return S_OK;
    type = &params->types[index >= 1 && index <= params->type_count ? index - 1 : 0];
    if (!type->extension) return S_OK;
    slash = wcsrchr( path, '\\' );
    if ((dot = wcsrchr( path, '.' )) && (!slash || dot > slash))
        for (i = 0; i < type->all_count; i++) if (!wcsicmp( dot, type->all[i] )) return S_OK;
    if (!(fixed = malloc( (wcslen( path ) + wcslen( type->extension ) + 1) * sizeof(WCHAR) ))) return E_OUTOFMEMORY;
    wcscpy( fixed, path );
    wcscat( fixed, type->extension );
    free( path );
    params->paths[0] = fixed;
    return S_OK;
}

/* Per-app + SettingsIdentifier last-folder memory (HKCU\Software\Wine\Windows.Storage\Pickers\<app>_<hash>\<id>).
 * Per Windows documentation, a remembered folder for SettingsIdentifier takes precedence over SuggestedStartLocation. */
static BOOL picker_settings_key( const WCHAR *ident, WCHAR *out, DWORD out_len )
{
    WCHAR exe[MAX_PATH], clean_id[128];
    const WCHAR *base;
    unsigned __int64 hash = 14695981039346656037ull;
    DWORD len, i, j = 0;

    if (!ident || !ident[0]) return FALSE;
    len = GetModuleFileNameW( NULL, exe, ARRAY_SIZE(exe) );
    if (!len || len >= ARRAY_SIZE(exe)) return FALSE;
    for (i = 0; i < len; i++)
    {
        WCHAR ch = exe[i];
        if (ch >= 'A' && ch <= 'Z') ch += 'a' - 'A';
        hash ^= ch;
        hash *= 1099511628211ull;
    }
    base = wcsrchr( exe, '\\' );
    base = base ? base + 1 : exe;

    for (i = 0; ident[i] && j + 1 < ARRAY_SIZE(clean_id); i++)
    {
        WCHAR ch = ident[i];
        if (ch == '\\' || ch == '/' || ch == ':') ch = '_';
        clean_id[j++] = ch;
    }
    clean_id[j] = 0;
    swprintf( out, out_len, L"Software\\Wine\\Windows.Storage\\Pickers\\%s_%016I64x\\%s", base, hash, clean_id );
    return TRUE;
}

static BOOL picker_load_folder( const WCHAR *ident, WCHAR *out, DWORD out_len )
{
    WCHAR subkey[MAX_PATH + 192];
    DWORD type = 0, bytes = out_len * sizeof(WCHAR), attr;
    HKEY key;
    LONG err;

    if (!picker_settings_key( ident, subkey, ARRAY_SIZE(subkey) )) return FALSE;
    if (RegOpenKeyExW( HKEY_CURRENT_USER, subkey, 0, KEY_QUERY_VALUE, &key )) return FALSE;
    err = RegQueryValueExW( key, L"LastFolder", NULL, &type, (BYTE *)out, &bytes );
    RegCloseKey( key );
    if (err || type != REG_SZ || !out[0]) return FALSE;
    attr = GetFileAttributesW( out );
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY);
}

static void picker_save_folder( const WCHAR *ident, const WCHAR *path, BOOL is_folder )
{
    WCHAR subkey[MAX_PATH + 192], dir[MAX_PATH];
    DWORD bytes;
    HKEY key;

    if (!path || !path[0] || !picker_settings_key( ident, subkey, ARRAY_SIZE(subkey) )) return;
    lstrcpynW( dir, path, ARRAY_SIZE(dir) );
    if (!is_folder)
    {
        WCHAR *slash = wcsrchr( dir, '\\' );
        if (!slash) return;
        if (slash > dir && slash[-1] == ':') slash[1] = 0;
        else *slash = 0;
    }
    if (!dir[0]) return;
    if (!RegCreateKeyExW( HKEY_CURRENT_USER, subkey, 0, NULL, 0, KEY_SET_VALUE, NULL, &key, NULL ))
    {
        bytes = (wcslen( dir ) + 1) * sizeof(WCHAR);
        RegSetValueExW( key, L"LastFolder", 0, REG_SZ, (const BYTE *)dir, bytes );
        RegCloseKey( key );
    }
}

struct picker_dialog_events
{
    IFileDialogEvents IFileDialogEvents_iface;
    LONG ref;
    PickerViewMode view_mode;
    BOOL applied;
};

static inline struct picker_dialog_events *impl_from_IFileDialogEvents( IFileDialogEvents *iface )
{
    return CONTAINING_RECORD( iface, struct picker_dialog_events, IFileDialogEvents_iface );
}

static HRESULT WINAPI dlg_events_QueryInterface( IFileDialogEvents *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IFileDialogEvents ))
    {
        *out = iface;
        IFileDialogEvents_AddRef( iface );
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI dlg_events_AddRef( IFileDialogEvents *iface )
{
    return InterlockedIncrement( &impl_from_IFileDialogEvents( iface )->ref );
}

static ULONG WINAPI dlg_events_Release( IFileDialogEvents *iface )
{
    return InterlockedDecrement( &impl_from_IFileDialogEvents( iface )->ref );
}

static HRESULT WINAPI dlg_events_OnFileOk( IFileDialogEvents *iface, IFileDialog *pfd )
{
    return S_OK;
}

static HRESULT WINAPI dlg_events_OnFolderChanging( IFileDialogEvents *iface, IFileDialog *pfd, IShellItem *folder )
{
    return S_OK;
}

static HRESULT WINAPI dlg_events_OnFolderChange( IFileDialogEvents *iface, IFileDialog *pfd )
{
    struct picker_dialog_events *impl = impl_from_IFileDialogEvents( iface );
    IServiceProvider *sp;
    IFolderView *fv;

    if (impl->applied) return S_OK;
    impl->applied = TRUE;
    if (SUCCEEDED(IFileDialog_QueryInterface( pfd, &IID_IServiceProvider, (void **)&sp )))
    {
        if (SUCCEEDED(IServiceProvider_QueryService( sp, &IID_IFolderView, &IID_IFolderView, (void **)&fv )))
        {
            IFolderView_SetCurrentViewMode( fv, impl->view_mode == PickerViewMode_Thumbnail ? FVM_THUMBNAIL : FVM_LIST );
            IFolderView_Release( fv );
        }
        IServiceProvider_Release( sp );
    }
    return S_OK;
}

static HRESULT WINAPI dlg_events_OnSelectionChange( IFileDialogEvents *iface, IFileDialog *pfd )
{
    return S_OK;
}

static HRESULT WINAPI dlg_events_OnShareViolation( IFileDialogEvents *iface, IFileDialog *pfd, IShellItem *item,
                                                   FDE_SHAREVIOLATION_RESPONSE *response )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI dlg_events_OnTypeChange( IFileDialogEvents *iface, IFileDialog *pfd )
{
    return S_OK;
}

static HRESULT WINAPI dlg_events_OnOverwrite( IFileDialogEvents *iface, IFileDialog *pfd, IShellItem *item,
                                              FDE_OVERWRITE_RESPONSE *response )
{
    return E_NOTIMPL;
}

static const IFileDialogEventsVtbl dlg_events_vtbl =
{
    dlg_events_QueryInterface,
    dlg_events_AddRef,
    dlg_events_Release,
    dlg_events_OnFileOk,
    dlg_events_OnFolderChanging,
    dlg_events_OnFolderChange,
    dlg_events_OnSelectionChange,
    dlg_events_OnShareViolation,
    dlg_events_OnTypeChange,
    dlg_events_OnOverwrite,
};

static HRESULT run_dialog( struct pick_params *params )
{
    struct picker_dialog_events events = { { &dlg_events_vtbl }, 1, params->view_mode, FALSE };
    COMDLG_FILTERSPEC *specs = NULL;
    IFileOpenDialog *open = NULL;
    IFileSaveDialog *save = NULL;
    IFileDialog *dialog;
    FILEOPENDIALOGOPTIONS options;
    WCHAR remembered[MAX_PATH];
    IShellItem *item;
    const GUID *folder;
    DWORD cookie = 0;
    BOOL advised = FALSE;
    HRESULT hr;
    UINT32 i;

    if (params->kind == PICK_SAVE)
    {
        if (FAILED(hr = CoCreateInstance( &CLSID_FileSaveDialog, NULL, CLSCTX_INPROC_SERVER, &IID_IFileSaveDialog, (void **)&save )))
            return hr;
        dialog = (IFileDialog *)save;
    }
    else
    {
        if (FAILED(hr = CoCreateInstance( &CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER, &IID_IFileOpenDialog, (void **)&open )))
            return hr;
        dialog = (IFileDialog *)open;
    }

    IFileDialog_GetOptions( dialog, &options );
    options |= FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST;
    if (params->kind == PICK_OPEN) options |= FOS_FILEMUSTEXIST | (params->multiple ? FOS_ALLOWMULTISELECT : 0);
    else if (params->kind == PICK_FOLDER) options |= FOS_PICKFOLDERS;
    else options |= FOS_OVERWRITEPROMPT | FOS_NOREADONLYRETURN;
    IFileDialog_SetOptions( dialog, options );

    if (params->kind != PICK_FOLDER && params->type_count)
    {
        if (!(specs = calloc( params->type_count, sizeof(*specs) ))) hr = E_OUTOFMEMORY;
        else
        {
            for (i = 0; i < params->type_count; i++)
            {
                specs[i].pszName = params->types[i].name ? params->types[i].name : params->types[i].spec;
                specs[i].pszSpec = params->types[i].spec;
            }
            IFileDialog_SetFileTypes( dialog, params->type_count, specs );
        }
    }
    if (params->commit) IFileDialog_SetOkButtonLabel( dialog, params->commit );
    if (params->settings && picker_load_folder( params->settings, remembered, ARRAY_SIZE(remembered) ) &&
        SUCCEEDED(SHCreateItemFromParsingName( remembered, NULL, &IID_IShellItem, (void **)&item )))
    {
        IFileDialog_SetFolder( dialog, item );
        IShellItem_Release( item );
    }
    else if ((folder = start_folder( params->start )) &&
             SUCCEEDED(SHCreateItemInKnownFolder( folder, 0, NULL, &IID_IShellItem, (void **)&item )))
    {
        IFileDialog_SetDefaultFolder( dialog, item );
        IShellItem_Release( item );
    }
    if (save && params->save_path && SUCCEEDED(SHCreateItemFromParsingName( params->save_path, NULL, &IID_IShellItem, (void **)&item )))
    {
        IFileSaveDialog_SetSaveAsItem( save, item );
        IShellItem_Release( item );
    }
    if (params->file_name) IFileDialog_SetFileName( dialog, params->file_name );
    if (params->kind != PICK_SAVE && SUCCEEDED(IFileDialog_Advise( dialog, &events.IFileDialogEvents_iface, &cookie )))
        advised = TRUE;

    if (SUCCEEDED(hr)) hr = IFileDialog_Show( dialog, params->owner );
    if (advised) IFileDialog_Unadvise( dialog, cookie );
    if (hr == HRESULT_FROM_WIN32( ERROR_CANCELLED )) hr = S_OK;
    else if (SUCCEEDED(hr) && open && params->multiple)
    {
        IShellItemArray *items;
        DWORD count, n;

        if (SUCCEEDED(hr = IFileOpenDialog_GetResults( open, &items )))
        {
            if (SUCCEEDED(hr = IShellItemArray_GetCount( items, &count )))
                for (n = 0; n < count && SUCCEEDED(hr); n++)
                {
                    if (FAILED(hr = IShellItemArray_GetItemAt( items, n, &item ))) break;
                    hr = add_path( params, item );
                    IShellItem_Release( item );
                }
            IShellItemArray_Release( items );
        }
    }
    else if (SUCCEEDED(hr) && SUCCEEDED(hr = IFileDialog_GetResult( dialog, &item )))
    {
        hr = add_path( params, item );
        IShellItem_Release( item );
        if (SUCCEEDED(hr) && save) hr = save_path_fixup( params, dialog );
    }

    if (SUCCEEDED(hr) && params->path_count && params->settings)
        picker_save_folder( params->settings, params->paths[0], params->kind == PICK_FOLDER );

    free( specs );
    IFileDialog_Release( dialog );
    return hr;
}

static DWORD WINAPI dialog_thread( void *arg )
{
    struct pick_params *params = arg;
    HRESULT hr;

    if (SUCCEEDED(hr = CoInitializeEx( NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE )))
    {
        params->hr = run_dialog( params );
        CoUninitialize();
    }
    else params->hr = hr;
    return 0;
}

/* the dialog has a thread of its own (an STA); this thread pool thread waits for it, answering any messages */
static HRESULT pick_run( struct pick_params *params )
{
    HANDLE thread;
    DWORD ret;
    MSG msg;

    if (!(thread = CreateThread( NULL, 0, dialog_thread, params, 0, NULL ))) return HRESULT_FROM_WIN32( GetLastError() );
    for (;;)
    {
        ret = MsgWaitForMultipleObjectsEx( 1, &thread, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE );
        if (ret != WAIT_OBJECT_0 + 1) break;
        while (PeekMessageW( &msg, NULL, 0, 0, PM_REMOVE ))
        {
            TranslateMessage( &msg );
            DispatchMessageW( &msg );
        }
    }
    CloseHandle( thread );
    return params->hr;
}

static HRESULT pick_async( IUnknown *invoker, IUnknown *param, PROPVARIANT *result, BOOL called_async )
{
    struct pick_params *params = pick_params_from_IUnknown( param );
    IStorageFolder *folder;
    IStorageFile *file;
    HRESULT hr;

    if (!params->owner) return HRESULT_FROM_WIN32( ERROR_INVALID_WINDOW_HANDLE );
    /* the pick call returns at once and the dialog runs from the thread pool, as the caller's thread must stay free
     * to answer for the owner window (and may itself wait on the operation) */
    if (!called_async) return STATUS_PENDING;
    if (FAILED(hr = pick_run( params ))) return hr;
    TRACE( "%u item(s) picked.\n", params->path_count );

    if (params->multiple)
    {
        BOOL *folders;
        if (!(folders = calloc( params->path_count ? params->path_count : 1, sizeof(*folders) ))) return E_OUTOFMEMORY;
        result->vt = VT_UNKNOWN;
        hr = storage_items_view( params->paths, folders, params->path_count, 1, (void **)&result->punkVal );
        free( folders );
        return hr;
    }

    result->vt = VT_UNKNOWN;
    result->punkVal = NULL;
    if (!params->path_count) return S_OK;
    if (params->kind == PICK_FOLDER)
    {
        if (FAILED(hr = storage_folder_from_path( params->paths[0], &folder ))) return hr;
        result->punkVal = (IUnknown *)folder;
        return S_OK;
    }
    if (params->kind == PICK_SAVE)
    {
        /* Windows creates the chosen file (empty) when it is not there */
        HANDLE handle = CreateFileW( params->paths[0], GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                     NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL );
        if (handle == INVALID_HANDLE_VALUE) return HRESULT_FROM_WIN32( GetLastError() );
        CloseHandle( handle );
    }
    if (FAILED(hr = storage_file_from_path( params->paths[0], &file ))) return hr;
    result->punkVal = (IUnknown *)file;
    return S_OK;
}

/* the owner: the window of IInitializeWithWindow, or the calling thread's CoreWindow */
static HWND pick_owner( HWND window )
{
    static const WCHAR class_name[] = L"Windows.UI.Core.CoreWindow";
    ICoreWindowStatic *statics;
    ICoreWindowInterop *interop;
    ICoreWindow *core = NULL;
    HSTRING name;
    HWND hwnd = NULL;

    if (window) return window;
    if (FAILED(WindowsCreateString( class_name, wcslen( class_name ), &name ))) return NULL;
    if (SUCCEEDED(RoGetActivationFactory( name, &IID_ICoreWindowStatic, (void **)&statics )))
    {
        ICoreWindowStatic_GetForCurrentThread( statics, &core );
        ICoreWindowStatic_Release( statics );
    }
    WindowsDeleteString( name );
    if (!core) return NULL;
    if (SUCCEEDED(ICoreWindow_QueryInterface( core, &IID_ICoreWindowInterop, (void **)&interop )))
    {
        ICoreWindowInterop_get_WindowHandle( interop, &hwnd );
        ICoreWindowInterop_Release( interop );
    }
    ICoreWindow_Release( core );
    return hwnd;
}

/*
 * The pickers
 */

struct picker
{
    IFileOpenPicker IFileOpenPicker_iface;
    IFileSavePicker IFileSavePicker_iface;
    IFolderPicker IFolderPicker_iface;
    IInitializeWithWindow IInitializeWithWindow_iface;
    LONG ref;
    enum picker_kind kind;

    CRITICAL_SECTION cs;
    HWND window;
    PickerViewMode view_mode;
    PickerLocationId start;
    HSTRING settings;
    HSTRING commit;
    HSTRING file_name;
    HSTRING default_extension;
    IStorageFile *save_file;
    IVector_HSTRING *filter;
    IMap_HSTRING_IVector_HSTRING *choices;
};

static IInspectable *picker_outer( struct picker *impl )
{
    if (impl->kind == PICK_OPEN) return (IInspectable *)&impl->IFileOpenPicker_iface;
    if (impl->kind == PICK_SAVE) return (IInspectable *)&impl->IFileSavePicker_iface;
    return (IInspectable *)&impl->IFolderPicker_iface;
}

static HRESULT picker_query( struct picker *impl, REFIID iid, void **out )
{
    TRACE( "picker %p, iid %s, out %p.\n", impl, debugstr_guid( iid ), out );

    /* not agile on Windows */
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        (impl->kind == PICK_OPEN && IsEqualGUID( iid, &IID_IFileOpenPicker )) ||
        (impl->kind == PICK_SAVE && IsEqualGUID( iid, &IID_IFileSavePicker )) ||
        (impl->kind == PICK_FOLDER && IsEqualGUID( iid, &IID_IFolderPicker )))
        *out = picker_outer( impl );
    else if (IsEqualGUID( iid, &IID_IInitializeWithWindow ))
        *out = &impl->IInitializeWithWindow_iface;
    else
    {
        *out = NULL;
        WARN( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        return E_NOINTERFACE;
    }
    IUnknown_AddRef( (IUnknown *)*out );
    return S_OK;
}

static ULONG picker_addref( struct picker *impl )
{
    return InterlockedIncrement( &impl->ref );
}

static ULONG picker_release( struct picker *impl )
{
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        WindowsDeleteString( impl->settings );
        WindowsDeleteString( impl->commit );
        WindowsDeleteString( impl->file_name );
        WindowsDeleteString( impl->default_extension );
        if (impl->save_file) IStorageFile_Release( impl->save_file );
        if (impl->filter) IVector_HSTRING_Release( impl->filter );
        if (impl->choices) IMap_HSTRING_IVector_HSTRING_Release( impl->choices );
        impl->cs.DebugInfo->Spare[0] = 0;
        DeleteCriticalSection( &impl->cs );
        free( impl );
    }
    return ref;
}

static HRESULT picker_class_name( struct picker *impl, HSTRING *class_name )
{
    const WCHAR *name = impl->kind == PICK_OPEN ? RuntimeClass_Windows_Storage_Pickers_FileOpenPicker :
                        impl->kind == PICK_SAVE ? RuntimeClass_Windows_Storage_Pickers_FileSavePicker :
                                                  RuntimeClass_Windows_Storage_Pickers_FolderPicker;
    return WindowsCreateString( name, wcslen( name ), class_name );
}

static HRESULT get_string( struct picker *impl, HSTRING *field, HSTRING *value )
{
    HRESULT hr;

    if (!value) return E_POINTER;
    EnterCriticalSection( &impl->cs );
    hr = WindowsDuplicateString( *field, value );
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static HRESULT put_string( struct picker *impl, HSTRING *field, HSTRING value )
{
    HSTRING copy;
    HRESULT hr;

    if (FAILED(hr = WindowsDuplicateString( value, &copy ))) return hr;
    EnterCriticalSection( &impl->cs );
    WindowsDeleteString( *field );
    *field = copy;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT put_view_mode( struct picker *impl, PickerViewMode value )
{
    if (value != PickerViewMode_List && value != PickerViewMode_Thumbnail) return E_INVALIDARG;
    impl->view_mode = value;
    return S_OK;
}

static HRESULT put_start( struct picker *impl, PickerLocationId value )
{
    if (value < PickerLocationId_DocumentsLibrary || value > PickerLocationId_Objects3D) return E_INVALIDARG;
    impl->start = value;
    return S_OK;
}

static HRESULT get_filter( struct picker *impl, IVector_HSTRING **value )
{
    if (!value) return E_POINTER;
    IVector_HSTRING_AddRef( (*value = impl->filter) );
    return S_OK;
}

/* the settings of the pick, taken now: later changes of the picker do not reach a running pick */
static HRESULT pick_start( struct picker *impl, BOOL multiple, struct pick_params **out )
{
    struct pick_params *params;
    HRESULT hr = S_OK;
    UINT32 size, i;

    *out = NULL;
    if (!(params = pick_params_alloc())) return E_OUTOFMEMORY;
    params->kind = impl->kind;
    params->multiple = multiple;
    params->owner = pick_owner( impl->window );

    EnterCriticalSection( &impl->cs );
    params->start = impl->start;
    params->view_mode = impl->view_mode;
    params->settings = hstring_dup( impl->settings );
    params->commit = hstring_dup( impl->commit );
    params->file_name = hstring_dup( impl->file_name );
    if (impl->save_file) storage_item_get_path( impl->save_file, &params->save_path );
    if (impl->kind == PICK_OPEN)
    {
        if (FAILED(hr = IVector_HSTRING_get_Size( impl->filter, &size ))) ;
        else if (!size) hr = E_FAIL;
        else if (!(params->types = calloc( 1, sizeof(*params->types) ))) hr = E_OUTOFMEMORY;
        else
        {
            params->type_count = 1;
            hr = file_type_fill( &params->types[0], impl->filter );
        }
    }
    else if (impl->kind == PICK_SAVE)
    {
        struct type_map *map = impl_from_IMap_HSTRING_IVector_HSTRING( impl->choices );

        EnterCriticalSection( &map->cs );
        if (!map->count) hr = E_FAIL;
        else if (!(params->types = calloc( map->count, sizeof(*params->types) ))) hr = E_OUTOFMEMORY;
        for (i = 0; SUCCEEDED(hr) && i < map->count; i++)
        {
            params->types[i].name = hstring_dup( map->choices[i].name );
            params->type_count++;
            hr = file_type_fill( &params->types[i], map->choices[i].extensions );
        }
        LeaveCriticalSection( &map->cs );
    }
    LeaveCriticalSection( &impl->cs );

    if (FAILED(hr))
    {
        IUnknown_Release( &params->IUnknown_iface );
        return hr;
    }
    *out = params;
    return S_OK;
}

#define PICKER_INSPECTABLE( pfx, iface_type )                                                      \
    static inline struct picker *impl_from_##iface_type( iface_type *iface )                       \
    {                                                                                              \
        return CONTAINING_RECORD( iface, struct picker, iface_type##_iface );                      \
    }                                                                                              \
    static HRESULT WINAPI pfx##_QueryInterface( iface_type *iface, REFIID iid, void **out )        \
    {                                                                                              \
        return picker_query( impl_from_##iface_type( iface ), iid, out );                          \
    }                                                                                              \
    static ULONG WINAPI pfx##_AddRef( iface_type *iface )                                          \
    {                                                                                              \
        return picker_addref( impl_from_##iface_type( iface ) );                                   \
    }                                                                                              \
    static ULONG WINAPI pfx##_Release( iface_type *iface )                                         \
    {                                                                                              \
        return picker_release( impl_from_##iface_type( iface ) );                                  \
    }                                                                                              \
    static HRESULT WINAPI pfx##_GetIids( iface_type *iface, ULONG *iid_count, IID **iids )         \
    {                                                                                              \
        FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );                \
        return E_NOTIMPL;                                                                          \
    }                                                                                              \
    static HRESULT WINAPI pfx##_GetRuntimeClassName( iface_type *iface, HSTRING *class_name )      \
    {                                                                                              \
        return picker_class_name( impl_from_##iface_type( iface ), class_name );                   \
    }                                                                                              \
    static HRESULT WINAPI pfx##_GetTrustLevel( iface_type *iface, TrustLevel *trust_level )        \
    {                                                                                              \
        *trust_level = BaseTrust;                                                                  \
        return S_OK;                                                                               \
    }

/* IFileOpenPicker */

PICKER_INSPECTABLE( open_picker, IFileOpenPicker )

static HRESULT WINAPI open_picker_get_ViewMode( IFileOpenPicker *iface, PickerViewMode *value )
{
    if (!value) return E_POINTER;
    *value = impl_from_IFileOpenPicker( iface )->view_mode;
    return S_OK;
}

static HRESULT WINAPI open_picker_put_ViewMode( IFileOpenPicker *iface, PickerViewMode value )
{
    TRACE( "iface %p, value %d.\n", iface, value );
    return put_view_mode( impl_from_IFileOpenPicker( iface ), value );
}

static HRESULT WINAPI open_picker_get_SettingsIdentifier( IFileOpenPicker *iface, HSTRING *value )
{
    struct picker *impl = impl_from_IFileOpenPicker( iface );
    return get_string( impl, &impl->settings, value );
}

static HRESULT WINAPI open_picker_put_SettingsIdentifier( IFileOpenPicker *iface, HSTRING value )
{
    struct picker *impl = impl_from_IFileOpenPicker( iface );
    return put_string( impl, &impl->settings, value );
}

static HRESULT WINAPI open_picker_get_SuggestedStartLocation( IFileOpenPicker *iface, PickerLocationId *value )
{
    if (!value) return E_POINTER;
    *value = impl_from_IFileOpenPicker( iface )->start;
    return S_OK;
}

static HRESULT WINAPI open_picker_put_SuggestedStartLocation( IFileOpenPicker *iface, PickerLocationId value )
{
    TRACE( "iface %p, value %d.\n", iface, value );
    return put_start( impl_from_IFileOpenPicker( iface ), value );
}

static HRESULT WINAPI open_picker_get_CommitButtonText( IFileOpenPicker *iface, HSTRING *value )
{
    struct picker *impl = impl_from_IFileOpenPicker( iface );
    return get_string( impl, &impl->commit, value );
}

static HRESULT WINAPI open_picker_put_CommitButtonText( IFileOpenPicker *iface, HSTRING value )
{
    struct picker *impl = impl_from_IFileOpenPicker( iface );
    return put_string( impl, &impl->commit, value );
}

static HRESULT WINAPI open_picker_get_FileTypeFilter( IFileOpenPicker *iface, IVector_HSTRING **value )
{
    return get_filter( impl_from_IFileOpenPicker( iface ), value );
}

static HRESULT WINAPI open_picker_PickSingleFileAsync( IFileOpenPicker *iface, IAsyncOperation_StorageFile **operation )
{
    struct pick_params *params;
    HRESULT hr;

    TRACE( "iface %p, operation %p.\n", iface, operation );

    if (!operation) return E_POINTER;
    *operation = NULL;
    if (FAILED(hr = pick_start( impl_from_IFileOpenPicker( iface ), FALSE, &params ))) return hr;
    hr = async_operation_storage_file_create( NULL, &params->IUnknown_iface, pick_async, operation );
    IUnknown_Release( &params->IUnknown_iface );
    return hr;
}

static HRESULT WINAPI open_picker_PickMultipleFilesAsync( IFileOpenPicker *iface, IAsyncOperation_IVectorView_StorageFile **operation )
{
    struct pick_params *params;
    HRESULT hr;

    TRACE( "iface %p, operation %p.\n", iface, operation );

    if (!operation) return E_POINTER;
    *operation = NULL;
    if (FAILED(hr = pick_start( impl_from_IFileOpenPicker( iface ), TRUE, &params ))) return hr;
    hr = async_operation_file_view_create( NULL, &params->IUnknown_iface, pick_async, operation );
    IUnknown_Release( &params->IUnknown_iface );
    return hr;
}

static const struct IFileOpenPickerVtbl open_picker_vtbl =
{
    open_picker_QueryInterface,
    open_picker_AddRef,
    open_picker_Release,
    /* IInspectable methods */
    open_picker_GetIids,
    open_picker_GetRuntimeClassName,
    open_picker_GetTrustLevel,
    /* IFileOpenPicker methods */
    open_picker_get_ViewMode,
    open_picker_put_ViewMode,
    open_picker_get_SettingsIdentifier,
    open_picker_put_SettingsIdentifier,
    open_picker_get_SuggestedStartLocation,
    open_picker_put_SuggestedStartLocation,
    open_picker_get_CommitButtonText,
    open_picker_put_CommitButtonText,
    open_picker_get_FileTypeFilter,
    open_picker_PickSingleFileAsync,
    open_picker_PickMultipleFilesAsync,
};

/* IFileSavePicker */

PICKER_INSPECTABLE( save_picker, IFileSavePicker )

static HRESULT WINAPI save_picker_get_SettingsIdentifier( IFileSavePicker *iface, HSTRING *value )
{
    struct picker *impl = impl_from_IFileSavePicker( iface );
    return get_string( impl, &impl->settings, value );
}

static HRESULT WINAPI save_picker_put_SettingsIdentifier( IFileSavePicker *iface, HSTRING value )
{
    struct picker *impl = impl_from_IFileSavePicker( iface );
    return put_string( impl, &impl->settings, value );
}

static HRESULT WINAPI save_picker_get_SuggestedStartLocation( IFileSavePicker *iface, PickerLocationId *value )
{
    if (!value) return E_POINTER;
    *value = impl_from_IFileSavePicker( iface )->start;
    return S_OK;
}

static HRESULT WINAPI save_picker_put_SuggestedStartLocation( IFileSavePicker *iface, PickerLocationId value )
{
    TRACE( "iface %p, value %d.\n", iface, value );
    return put_start( impl_from_IFileSavePicker( iface ), value );
}

static HRESULT WINAPI save_picker_get_CommitButtonText( IFileSavePicker *iface, HSTRING *value )
{
    struct picker *impl = impl_from_IFileSavePicker( iface );
    return get_string( impl, &impl->commit, value );
}

static HRESULT WINAPI save_picker_put_CommitButtonText( IFileSavePicker *iface, HSTRING value )
{
    struct picker *impl = impl_from_IFileSavePicker( iface );
    return put_string( impl, &impl->commit, value );
}

static HRESULT WINAPI save_picker_get_FileTypeChoices( IFileSavePicker *iface, IMap_HSTRING_IVector_HSTRING **value )
{
    struct picker *impl = impl_from_IFileSavePicker( iface );

    if (!value) return E_POINTER;
    IMap_HSTRING_IVector_HSTRING_AddRef( (*value = impl->choices) );
    return S_OK;
}

/* kept and read back; the extension a typed name gets comes from the chosen file type, as on Windows */
static HRESULT WINAPI save_picker_get_DefaultFileExtension( IFileSavePicker *iface, HSTRING *value )
{
    struct picker *impl = impl_from_IFileSavePicker( iface );
    return get_string( impl, &impl->default_extension, value );
}

static HRESULT WINAPI save_picker_put_DefaultFileExtension( IFileSavePicker *iface, HSTRING value )
{
    struct picker *impl = impl_from_IFileSavePicker( iface );

    TRACE( "iface %p, value %s.\n", iface, debugstr_w( WindowsGetStringRawBuffer( value, NULL ) ) );
    if (!extension_valid( value, FALSE )) return E_INVALIDARG;
    return put_string( impl, &impl->default_extension, value );
}

static HRESULT WINAPI save_picker_get_SuggestedSaveFile( IFileSavePicker *iface, IStorageFile **value )
{
    struct picker *impl = impl_from_IFileSavePicker( iface );

    if (!value) return E_POINTER;
    EnterCriticalSection( &impl->cs );
    if ((*value = impl->save_file)) IStorageFile_AddRef( *value );
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI save_picker_put_SuggestedSaveFile( IFileSavePicker *iface, IStorageFile *value )
{
    struct picker *impl = impl_from_IFileSavePicker( iface );
    IStorageFile *old;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (value) IStorageFile_AddRef( value );
    EnterCriticalSection( &impl->cs );
    old = impl->save_file;
    impl->save_file = value;
    LeaveCriticalSection( &impl->cs );
    if (old) IStorageFile_Release( old );
    return S_OK;
}

static HRESULT WINAPI save_picker_get_SuggestedFileName( IFileSavePicker *iface, HSTRING *value )
{
    struct picker *impl = impl_from_IFileSavePicker( iface );
    return get_string( impl, &impl->file_name, value );
}

static HRESULT WINAPI save_picker_put_SuggestedFileName( IFileSavePicker *iface, HSTRING value )
{
    struct picker *impl = impl_from_IFileSavePicker( iface );
    return put_string( impl, &impl->file_name, value );
}

static HRESULT WINAPI save_picker_PickSaveFileAsync( IFileSavePicker *iface, IAsyncOperation_StorageFile **operation )
{
    struct pick_params *params;
    HRESULT hr;

    TRACE( "iface %p, operation %p.\n", iface, operation );

    if (!operation) return E_POINTER;
    *operation = NULL;
    if (FAILED(hr = pick_start( impl_from_IFileSavePicker( iface ), FALSE, &params ))) return hr;
    hr = async_operation_storage_file_create( NULL, &params->IUnknown_iface, pick_async, operation );
    IUnknown_Release( &params->IUnknown_iface );
    return hr;
}

static const struct IFileSavePickerVtbl save_picker_vtbl =
{
    save_picker_QueryInterface,
    save_picker_AddRef,
    save_picker_Release,
    /* IInspectable methods */
    save_picker_GetIids,
    save_picker_GetRuntimeClassName,
    save_picker_GetTrustLevel,
    /* IFileSavePicker methods */
    save_picker_get_SettingsIdentifier,
    save_picker_put_SettingsIdentifier,
    save_picker_get_SuggestedStartLocation,
    save_picker_put_SuggestedStartLocation,
    save_picker_get_CommitButtonText,
    save_picker_put_CommitButtonText,
    save_picker_get_FileTypeChoices,
    save_picker_get_DefaultFileExtension,
    save_picker_put_DefaultFileExtension,
    save_picker_get_SuggestedSaveFile,
    save_picker_put_SuggestedSaveFile,
    save_picker_get_SuggestedFileName,
    save_picker_put_SuggestedFileName,
    save_picker_PickSaveFileAsync,
};

/* IFolderPicker */

PICKER_INSPECTABLE( folder_picker, IFolderPicker )

static HRESULT WINAPI folder_picker_get_ViewMode( IFolderPicker *iface, PickerViewMode *value )
{
    if (!value) return E_POINTER;
    *value = impl_from_IFolderPicker( iface )->view_mode;
    return S_OK;
}

static HRESULT WINAPI folder_picker_put_ViewMode( IFolderPicker *iface, PickerViewMode value )
{
    TRACE( "iface %p, value %d.\n", iface, value );
    return put_view_mode( impl_from_IFolderPicker( iface ), value );
}

static HRESULT WINAPI folder_picker_get_SettingsIdentifier( IFolderPicker *iface, HSTRING *value )
{
    struct picker *impl = impl_from_IFolderPicker( iface );
    return get_string( impl, &impl->settings, value );
}

static HRESULT WINAPI folder_picker_put_SettingsIdentifier( IFolderPicker *iface, HSTRING value )
{
    struct picker *impl = impl_from_IFolderPicker( iface );
    return put_string( impl, &impl->settings, value );
}

static HRESULT WINAPI folder_picker_get_SuggestedStartLocation( IFolderPicker *iface, PickerLocationId *value )
{
    if (!value) return E_POINTER;
    *value = impl_from_IFolderPicker( iface )->start;
    return S_OK;
}

static HRESULT WINAPI folder_picker_put_SuggestedStartLocation( IFolderPicker *iface, PickerLocationId value )
{
    TRACE( "iface %p, value %d.\n", iface, value );
    return put_start( impl_from_IFolderPicker( iface ), value );
}

static HRESULT WINAPI folder_picker_get_CommitButtonText( IFolderPicker *iface, HSTRING *value )
{
    struct picker *impl = impl_from_IFolderPicker( iface );
    return get_string( impl, &impl->commit, value );
}

static HRESULT WINAPI folder_picker_put_CommitButtonText( IFolderPicker *iface, HSTRING value )
{
    struct picker *impl = impl_from_IFolderPicker( iface );
    return put_string( impl, &impl->commit, value );
}

static HRESULT WINAPI folder_picker_get_FileTypeFilter( IFolderPicker *iface, IVector_HSTRING **value )
{
    return get_filter( impl_from_IFolderPicker( iface ), value );
}

static HRESULT WINAPI folder_picker_PickSingleFolderAsync( IFolderPicker *iface, IAsyncOperation_StorageFolder **operation )
{
    struct pick_params *params;
    HRESULT hr;

    TRACE( "iface %p, operation %p.\n", iface, operation );

    if (!operation) return E_POINTER;
    *operation = NULL;
    if (FAILED(hr = pick_start( impl_from_IFolderPicker( iface ), FALSE, &params ))) return hr;
    hr = async_operation_storage_folder_create( NULL, &params->IUnknown_iface, pick_async, operation );
    IUnknown_Release( &params->IUnknown_iface );
    return hr;
}

static const struct IFolderPickerVtbl folder_picker_vtbl =
{
    folder_picker_QueryInterface,
    folder_picker_AddRef,
    folder_picker_Release,
    /* IInspectable methods */
    folder_picker_GetIids,
    folder_picker_GetRuntimeClassName,
    folder_picker_GetTrustLevel,
    /* IFolderPicker methods */
    folder_picker_get_ViewMode,
    folder_picker_put_ViewMode,
    folder_picker_get_SettingsIdentifier,
    folder_picker_put_SettingsIdentifier,
    folder_picker_get_SuggestedStartLocation,
    folder_picker_put_SuggestedStartLocation,
    folder_picker_get_CommitButtonText,
    folder_picker_put_CommitButtonText,
    folder_picker_get_FileTypeFilter,
    folder_picker_PickSingleFolderAsync,
};

/* IInitializeWithWindow */

static inline struct picker *impl_from_IInitializeWithWindow( IInitializeWithWindow *iface )
{
    return CONTAINING_RECORD( iface, struct picker, IInitializeWithWindow_iface );
}

static HRESULT WINAPI init_window_QueryInterface( IInitializeWithWindow *iface, REFIID iid, void **out )
{
    return picker_query( impl_from_IInitializeWithWindow( iface ), iid, out );
}

static ULONG WINAPI init_window_AddRef( IInitializeWithWindow *iface )
{
    return picker_addref( impl_from_IInitializeWithWindow( iface ) );
}

static ULONG WINAPI init_window_Release( IInitializeWithWindow *iface )
{
    return picker_release( impl_from_IInitializeWithWindow( iface ) );
}

static HRESULT WINAPI init_window_Initialize( IInitializeWithWindow *iface, HWND hwnd )
{
    TRACE( "iface %p, hwnd %p.\n", iface, hwnd );
    impl_from_IInitializeWithWindow( iface )->window = hwnd;
    return S_OK;
}

static const struct IInitializeWithWindowVtbl init_window_vtbl =
{
    init_window_QueryInterface,
    init_window_AddRef,
    init_window_Release,
    init_window_Initialize,
};

static HRESULT picker_create( enum picker_kind kind, IInspectable **out )
{
    struct picker *impl;
    HRESULT hr;

    *out = NULL;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IFileOpenPicker_iface.lpVtbl = &open_picker_vtbl;
    impl->IFileSavePicker_iface.lpVtbl = &save_picker_vtbl;
    impl->IFolderPicker_iface.lpVtbl = &folder_picker_vtbl;
    impl->IInitializeWithWindow_iface.lpVtbl = &init_window_vtbl;
    impl->ref = 1;
    impl->kind = kind;
    InitializeCriticalSectionEx( &impl->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    impl->cs.DebugInfo->Spare[0] = (DWORD_PTR)(__FILE__ ": picker.cs");
    if (kind == PICK_SAVE) hr = type_map_create( &impl->choices );
    else hr = extension_vector_create( TRUE, &impl->filter );
    if (FAILED(hr))
    {
        picker_release( impl );
        return hr;
    }
    *out = picker_outer( impl );
    return S_OK;
}

/*
 * The activation factories of the three classes
 */

struct picker_factory
{
    IActivationFactory IActivationFactory_iface;
    LONG ref;
    enum picker_kind kind;
};

static inline struct picker_factory *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct picker_factory, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct picker_factory *impl = impl_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IActivationFactory ))
    {
        *out = &impl->IActivationFactory_iface;
        IInspectable_AddRef( (IInspectable *)*out );
        return S_OK;
    }
    *out = NULL;
    WARN( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    return E_NOINTERFACE;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    return InterlockedIncrement( &impl_from_IActivationFactory( iface )->ref );
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    return InterlockedDecrement( &impl_from_IActivationFactory( iface )->ref );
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
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    TRACE( "iface %p, instance %p.\n", iface, instance );

    if (!instance) return E_POINTER;
    return picker_create( impl_from_IActivationFactory( iface )->kind, instance );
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

static struct picker_factory open_factory = { {&factory_vtbl}, 1, PICK_OPEN };
static struct picker_factory save_factory = { {&factory_vtbl}, 1, PICK_SAVE };
static struct picker_factory folder_factory = { {&factory_vtbl}, 1, PICK_FOLDER };

IActivationFactory *file_open_picker_factory = &open_factory.IActivationFactory_iface;
IActivationFactory *file_save_picker_factory = &save_factory.IActivationFactory_iface;
IActivationFactory *folder_picker_factory = &folder_factory.IActivationFactory_iface;

/*
 * Windows.Storage.StorageLibrary, in a file of its own: it only reads, while storage.c opens dialogs on Windows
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

/* storage.c owns the module's interface identifiers (initguid.h) */
#define COBJMACROS
#include <stdarg.h>

#include "windef.h"
#include "winbase.h"
#include "wingdi.h"
#include "winstring.h"

#include "roapi.h"

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#include "windows.foundation.h"
#define WIDL_using_Windows_Storage
#include "windows.storage.h"

#include "shlobj.h"
#include "knownfolders.h"

#include "wine/test.h"

static void test_StorageLibrary(void)
{
    static const KNOWNFOLDERID *known[] = {&FOLDERID_Music, &FOLDERID_Pictures, &FOLDERID_Videos, &FOLDERID_Documents};
    static const WCHAR *name = L"Windows.Storage.StorageLibrary";
    IObservableVector_StorageFolder *observable, *observable2;
    IAsyncOperation_StorageLibrary *operation;
    IStorageLibraryChangeTracker *tracker;
    IIterable_StorageFolder *iterable;
    IIterator_StorageFolder *iterator;
    IVectorView_StorageFolder *view;
    IStorageLibraryStatics *statics;
    IVector_StorageFolder *vector;
    IStorageLibrary2 *library2;
    IStorageLibrary *library;
    IStorageFolder *folder;
    IStorageItem *item;
    UINT32 i, size;
    boolean flag;
    WCHAR *path;
    HSTRING str;
    HRESULT hr;
    LONG ref;

    WindowsCreateString( name, wcslen( name ), &str );
    hr = RoGetActivationFactory( str, &IID_IStorageLibraryStatics, (void **)&statics );
    WindowsDeleteString( str );
    ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ), "got hr %#lx.\n", hr );
    if (hr != S_OK) return;
    for (i = 0; i < ARRAY_SIZE(known); i++)
    {
        IAsyncInfo *info;
        AsyncStatus status = Started;
        DWORD start = GetTickCount();

        winetest_push_context( "library %u", i );
        hr = IStorageLibraryStatics_GetLibraryAsync( statics, i, &operation );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = IAsyncOperation_StorageLibrary_QueryInterface( operation, &IID_IAsyncInfo, (void **)&info );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        while (IAsyncInfo_get_Status( info, &status ) == S_OK && status == Started && GetTickCount() - start < 20000) Sleep( 10 );
        ok( status == Completed, "got status %d.\n", status );
        IAsyncInfo_Release( info );
        library = NULL;
        hr = IAsyncOperation_StorageLibrary_GetResults( operation, &library );
        ok( hr == S_OK && library, "got hr %#lx.\n", hr );
        IAsyncOperation_StorageLibrary_Release( operation );
        if (!library)
        {
            winetest_pop_context();
            continue;
        }

        hr = SHGetKnownFolderPath( known[i], 0, NULL, &path );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = IStorageLibrary_get_SaveFolder( library, &folder );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = IStorageFolder_QueryInterface( folder, &IID_IStorageItem, (void **)&item );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        IStorageFolder_Release( folder );
        hr = IStorageItem_get_Path( item, &str );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        /* a user can choose another one */
        ok( !wcsicmp( WindowsGetStringRawBuffer( str, NULL ), path ) || broken( TRUE ), "got %s, expected %s.\n", debugstr_hstring( str ), wine_dbgstr_w( path ) );
        WindowsDeleteString( str );
        IStorageItem_Release( item );
        CoTaskMemFree( path );

        hr = IStorageLibrary_get_Folders( library, &observable );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = IStorageLibrary_get_Folders( library, &observable2 );
        ok( hr == S_OK && observable == observable2, "got hr %#lx, %p, %p.\n", hr, observable, observable2 );
        IObservableVector_StorageFolder_Release( observable2 );
        hr = IObservableVector_StorageFolder_QueryInterface( observable, &IID_IVector_StorageFolder, (void **)&vector );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        size = 0;
        hr = IVector_StorageFolder_get_Size( vector, &size );
        ok( hr == S_OK && size, "got hr %#lx, %u.\n", hr, size );
        hr = IVector_StorageFolder_GetAt( vector, 0, &folder );
        ok( hr == S_OK && folder, "got hr %#lx.\n", hr );
        IStorageFolder_Release( folder );
        hr = IVector_StorageFolder_GetAt( vector, size, &folder );
        ok( hr == E_BOUNDS, "got hr %#lx.\n", hr );
        hr = IVector_StorageFolder_GetView( vector, &view );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        IVectorView_StorageFolder_Release( view );
        hr = IObservableVector_StorageFolder_QueryInterface( observable, &IID_IIterable_StorageFolder, (void **)&iterable );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = IIterable_StorageFolder_First( iterable, &iterator );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        flag = FALSE;
        hr = IIterator_StorageFolder_get_HasCurrent( iterator, &flag );
        ok( hr == S_OK && flag == TRUE, "got hr %#lx, %d.\n", hr, flag );
        IIterator_StorageFolder_Release( iterator );
        IIterable_StorageFolder_Release( iterable );
        IVector_StorageFolder_Release( vector );
        IObservableVector_StorageFolder_Release( observable );

        /* there is none for a program without a package */
        hr = IStorageLibrary_QueryInterface( library, &IID_IStorageLibrary2, (void **)&library2 );
        ok( hr == S_OK || broken( hr == E_NOINTERFACE ), "got hr %#lx.\n", hr );
        if (hr == S_OK)
        {
            tracker = (void *)0xdeadbeef;
            hr = IStorageLibrary2_get_ChangeTracker( library2, &tracker );
            ok( hr == S_OK && !tracker, "got hr %#lx, %p.\n", hr, tracker );
            IStorageLibrary2_Release( library2 );
        }
        ref = IStorageLibrary_Release( library );
        ok( !ref, "got ref %ld.\n", ref );
        winetest_pop_context();
    }
    IStorageLibraryStatics_Release( statics );
}

START_TEST(library)
{
    HRESULT hr;

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    test_StorageLibrary();
    RoUninitialize();
}

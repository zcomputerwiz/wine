/*
 * Tests for the delta compression API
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

#include <stdarg.h>

#include "windef.h"
#include "winbase.h"
#include "msdelta.h"

#include "wine/test.h"

static BOOL (WINAPI *pApplyDeltaA)( DELTA_FLAG_TYPE, const char *, const char *, const char * );
static BOOL (WINAPI *pApplyDeltaB)( DELTA_FLAG_TYPE, DELTA_INPUT, DELTA_INPUT, DELTA_OUTPUT * );
static BOOL (WINAPI *pApplyDeltaProvidedB)( DELTA_FLAG_TYPE, DELTA_INPUT, DELTA_INPUT, void *, SIZE_T );
static BOOL (WINAPI *pApplyDeltaW)( DELTA_FLAG_TYPE, const WCHAR *, const WCHAR *, const WCHAR * );
static BOOL (WINAPI *pDeltaFree)( void * );
static BOOL (WINAPI *pGetDeltaInfoA)( const char *, DELTA_HEADER_INFO * );
static BOOL (WINAPI *pGetDeltaInfoB)( DELTA_INPUT, DELTA_HEADER_INFO * );
static BOOL (WINAPI *pGetDeltaInfoW)( const WCHAR *, DELTA_HEADER_INFO * );

/* data that is not a delta: every call fails with the same error, and ApplyDeltaB leaves its output alone */
static void test_not_a_delta(void)
{
    static const struct
    {
        const char *name;
        const char *data;
        SIZE_T size;
        DELTA_FLAG_TYPE flags;
    }
    tests[] =
    {
        { "nothing",              "",                 0,  DELTA_FLAG_NONE },
        { "text",                 "This is no delta", 16, DELTA_FLAG_NONE },
        { "text, PA19 allowed",   "This is no delta", 16, DELTA_APPLY_FLAG_ALLOW_PA19 },
        { "signature alone",      "PA30",             4,  DELTA_FLAG_NONE },
        { "signature and zeroes", "PA30\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0", 20, DELTA_FLAG_NONE },
    };
    char dir[MAX_PATH], source_name[MAX_PATH], delta_name[MAX_PATH], target_name[MAX_PATH], buffer[64];
    WCHAR sourceW[MAX_PATH], deltaW[MAX_PATH], targetW[MAX_PATH];
    DELTA_INPUT source = {{ "source" }, 6, FALSE }, delta = {{ 0 }};
    DELTA_HEADER_INFO info;
    DELTA_OUTPUT output, unchanged;
    unsigned int i;
    HANDLE file;
    DWORD size;
    BOOL ret;

    GetTempPathA( ARRAY_SIZE(dir), dir );
    GetTempFileNameA( dir, "dls", 0, source_name );
    GetTempFileNameA( dir, "dld", 0, delta_name );
    GetTempFileNameA( dir, "dlt", 0, target_name );
    MultiByteToWideChar( CP_ACP, 0, source_name, -1, sourceW, ARRAY_SIZE(sourceW) );
    MultiByteToWideChar( CP_ACP, 0, delta_name, -1, deltaW, ARRAY_SIZE(deltaW) );
    MultiByteToWideChar( CP_ACP, 0, target_name, -1, targetW, ARRAY_SIZE(targetW) );

    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        winetest_push_context( "%s", tests[i].name );
        delta.lpcStart = tests[i].data;
        delta.uSize = tests[i].size;

        memset( &output, 0xcc, sizeof(output) );
        unchanged = output;
        SetLastError( 0xdeadbeef );
        ret = pApplyDeltaB( tests[i].flags, source, delta, &output );
        ok( !ret, "ApplyDeltaB succeeded\n" );
        ok( GetLastError() == ERROR_INVALID_DATA, "ApplyDeltaB: got error %lu\n", GetLastError() );
        ok( output.lpStart == unchanged.lpStart && output.uSize == unchanged.uSize, "ApplyDeltaB: got %p, %Iu\n",
            output.lpStart, output.uSize );

        SetLastError( 0xdeadbeef );
        ret = pApplyDeltaProvidedB( tests[i].flags, source, delta, buffer, sizeof(buffer) );
        ok( !ret, "ApplyDeltaProvidedB succeeded\n" );
        ok( GetLastError() == ERROR_INVALID_DATA, "ApplyDeltaProvidedB: got error %lu\n", GetLastError() );

        if (tests[i].flags == DELTA_FLAG_NONE)
        {
            SetLastError( 0xdeadbeef );
            ret = pGetDeltaInfoB( delta, &info );
            ok( !ret, "GetDeltaInfoB succeeded\n" );
            ok( GetLastError() == ERROR_INVALID_DATA, "GetDeltaInfoB: got error %lu\n", GetLastError() );
        }

        if (tests[i].size)
        {
            file = CreateFileA( delta_name, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL );
            ok( file != INVALID_HANDLE_VALUE, "got error %lu\n", GetLastError() );
            WriteFile( file, tests[i].data, tests[i].size, &size, NULL );
            CloseHandle( file );

            SetLastError( 0xdeadbeef );
            ret = pApplyDeltaA( tests[i].flags, source_name, delta_name, target_name );
            ok( !ret, "ApplyDeltaA succeeded\n" );
            ok( GetLastError() == ERROR_INVALID_DATA, "ApplyDeltaA: got error %lu\n", GetLastError() );

            SetLastError( 0xdeadbeef );
            ret = pApplyDeltaW( tests[i].flags, sourceW, deltaW, targetW );
            ok( !ret, "ApplyDeltaW succeeded\n" );
            ok( GetLastError() == ERROR_INVALID_DATA, "ApplyDeltaW: got error %lu\n", GetLastError() );

            SetLastError( 0xdeadbeef );
            ret = pGetDeltaInfoA( delta_name, &info );
            ok( !ret, "GetDeltaInfoA succeeded\n" );
            ok( GetLastError() == ERROR_INVALID_DATA, "GetDeltaInfoA: got error %lu\n", GetLastError() );

            SetLastError( 0xdeadbeef );
            ret = pGetDeltaInfoW( deltaW, &info );
            ok( !ret, "GetDeltaInfoW succeeded\n" );
            ok( GetLastError() == ERROR_INVALID_DATA, "GetDeltaInfoW: got error %lu\n", GetLastError() );
        }
        winetest_pop_context();
    }

    DeleteFileA( source_name );
    DeleteFileA( delta_name );
    DeleteFileA( target_name );

    ret = pDeltaFree( NULL );
    ok( ret, "DeltaFree failed, error %lu\n", GetLastError() );
}

START_TEST(msdelta)
{
    HMODULE module = LoadLibraryA( "msdelta.dll" );

    if (!module)
    {
        win_skip( "msdelta.dll is not there\n" );
        return;
    }
#define X(f) p##f = (void *)GetProcAddress( module, #f ); ok( !!p##f, #f " is missing\n" )
    X(ApplyDeltaA);
    X(ApplyDeltaB);
    X(ApplyDeltaProvidedB);
    X(ApplyDeltaW);
    X(DeltaFree);
    X(GetDeltaInfoA);
    X(GetDeltaInfoB);
    X(GetDeltaInfoW);
#undef X

    test_not_a_delta();
}

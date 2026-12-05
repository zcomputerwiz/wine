/*
 * Unit tests for GetCurrentHwProfileA/W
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
#include <string.h>
#include "windef.h"
#include "winbase.h"
#include "winerror.h"
#include "winnls.h"
#include "wine/test.h"

static BOOL is_hex_digit( WCHAR c )
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

static BOOL is_valid_hw_profile_guid_w( const WCHAR *guid )
{
    int i;

    if (wcsnlen( guid, HW_PROFILE_GUIDLEN ) != HW_PROFILE_GUIDLEN - 1)
        return FALSE;
    if (guid[0] != '{' || guid[37] != '}')
        return FALSE;
    for (i = 1; i < 37; i++)
    {
        if (i == 9 || i == 14 || i == 19 || i == 24)
        {
            if (guid[i] != '-') return FALSE;
        }
        else if (!is_hex_digit( guid[i] ))
            return FALSE;
    }
    return TRUE;
}

static BOOL is_valid_hw_profile_guid_a( const char *guid )
{
    int i;

    if (strnlen( guid, HW_PROFILE_GUIDLEN ) != HW_PROFILE_GUIDLEN - 1)
        return FALSE;
    if (guid[0] != '{' || guid[37] != '}')
        return FALSE;
    for (i = 1; i < 37; i++)
    {
        if (i == 9 || i == 14 || i == 19 || i == 24)
        {
            if (guid[i] != '-') return FALSE;
        }
        else if (!is_hex_digit( (unsigned char)guid[i] ))
            return FALSE;
    }
    return TRUE;
}

static void test_GetCurrentHwProfile(void)
{
    static const DWORD valid_dock_mask = DOCKINFO_UNDOCKED | DOCKINFO_DOCKED | DOCKINFO_USER_SUPPLIED;
    HW_PROFILE_INFOW infoW1, infoW2;
    HW_PROFILE_INFOA infoA1, infoA2;
    char expected_guidA[HW_PROFILE_GUIDLEN];
    char expected_nameA[MAX_PROFILE_LEN];
    DWORD err;
    BOOL ret;
    int len;

    SetLastError( 0xdeadbeef );
    ret = GetCurrentHwProfileW( NULL );
    err = GetLastError();
    trace( "GetCurrentHwProfileW(NULL): ret=%d err=%lu\n", ret, err );
    ok( !ret, "GetCurrentHwProfileW(NULL) unexpectedly succeeded\n" );
    ok( err == ERROR_INVALID_PARAMETER,
        "GetCurrentHwProfileW(NULL) got error %lu\n", err );

    SetLastError( 0xdeadbeef );
    ret = GetCurrentHwProfileA( NULL );
    err = GetLastError();
    trace( "GetCurrentHwProfileA(NULL): ret=%d err=%lu\n", ret, err );
    ok( !ret, "GetCurrentHwProfileA(NULL) unexpectedly succeeded\n" );
    ok( err == ERROR_INVALID_PARAMETER,
        "GetCurrentHwProfileA(NULL) got error %lu\n", err );

    memset( &infoW1, 0x55, sizeof(infoW1) );
    SetLastError( 0xdeadbeef );
    ret = GetCurrentHwProfileW( &infoW1 );
    err = GetLastError();
    ok( ret, "GetCurrentHwProfileW failed, error %lu\n", err );
    if (ret)
    {
        trace( "GetCurrentHwProfileW: dwDockInfo=%#lx guid=%s name=%s err=%lu\n",
               infoW1.dwDockInfo, wine_dbgstr_w( infoW1.szHwProfileGuid ),
               wine_dbgstr_w( infoW1.szHwProfileName ), err );
        ok( infoW1.dwDockInfo != 0 && !(infoW1.dwDockInfo & ~valid_dock_mask),
            "unexpected dwDockInfo %#lx\n", infoW1.dwDockInfo );
        ok( is_valid_hw_profile_guid_w( infoW1.szHwProfileGuid ),
            "invalid W szHwProfileGuid %s\n", wine_dbgstr_w( infoW1.szHwProfileGuid ) );
        ok( wcsnlen( infoW1.szHwProfileName, MAX_PROFILE_LEN ) > 0 &&
            wcsnlen( infoW1.szHwProfileName, MAX_PROFILE_LEN ) < MAX_PROFILE_LEN,
            "invalid W szHwProfileName %s\n", wine_dbgstr_w( infoW1.szHwProfileName ) );
    }

    memset( &infoW2, 0xaa, sizeof(infoW2) );
    ret = GetCurrentHwProfileW( &infoW2 );
    ok( ret, "second GetCurrentHwProfileW failed, error %lu\n", GetLastError() );
    if (ret)
    {
        ok( infoW2.dwDockInfo == infoW1.dwDockInfo,
            "dwDockInfo changed: %#lx vs %#lx\n", infoW1.dwDockInfo, infoW2.dwDockInfo );
        ok( !wcscmp( infoW2.szHwProfileGuid, infoW1.szHwProfileGuid ),
            "szHwProfileGuid changed: %s vs %s\n",
            wine_dbgstr_w( infoW1.szHwProfileGuid ), wine_dbgstr_w( infoW2.szHwProfileGuid ) );
        ok( !wcscmp( infoW2.szHwProfileName, infoW1.szHwProfileName ),
            "szHwProfileName changed: %s vs %s\n",
            wine_dbgstr_w( infoW1.szHwProfileName ), wine_dbgstr_w( infoW2.szHwProfileName ) );
    }

    memset( &infoA1, 0x55, sizeof(infoA1) );
    SetLastError( 0xdeadbeef );
    ret = GetCurrentHwProfileA( &infoA1 );
    err = GetLastError();
    ok( ret, "GetCurrentHwProfileA failed, error %lu\n", err );
    if (ret)
    {
        trace( "GetCurrentHwProfileA: dwDockInfo=%#lx guid=%s name=%s err=%lu\n",
               infoA1.dwDockInfo, debugstr_a( infoA1.szHwProfileGuid ),
               debugstr_a( infoA1.szHwProfileName ), err );
        ok( infoA1.dwDockInfo != 0 && !(infoA1.dwDockInfo & ~valid_dock_mask),
            "unexpected A dwDockInfo %#lx\n", infoA1.dwDockInfo );
        ok( is_valid_hw_profile_guid_a( infoA1.szHwProfileGuid ),
            "invalid A szHwProfileGuid %s\n", debugstr_a( infoA1.szHwProfileGuid ) );
        ok( strnlen( infoA1.szHwProfileName, MAX_PROFILE_LEN ) > 0 &&
            strnlen( infoA1.szHwProfileName, MAX_PROFILE_LEN ) < MAX_PROFILE_LEN,
            "invalid A szHwProfileName %s\n", debugstr_a( infoA1.szHwProfileName ) );

        ok( infoA1.dwDockInfo == infoW1.dwDockInfo,
            "A/W dwDockInfo mismatch: %#lx vs %#lx\n", infoA1.dwDockInfo, infoW1.dwDockInfo );
        len = WideCharToMultiByte( CP_ACP, 0, infoW1.szHwProfileGuid, -1,
                                   expected_guidA, sizeof(expected_guidA), NULL, NULL );
        ok( len == HW_PROFILE_GUIDLEN && !strcmp( infoA1.szHwProfileGuid, expected_guidA ),
            "A/W szHwProfileGuid mismatch: %s vs %s\n",
            debugstr_a( infoA1.szHwProfileGuid ), debugstr_a( expected_guidA ) );
        len = WideCharToMultiByte( CP_ACP, 0, infoW1.szHwProfileName, -1,
                                   expected_nameA, sizeof(expected_nameA), NULL, NULL );
        ok( len > 0 && !strcmp( infoA1.szHwProfileName, expected_nameA ),
            "A/W szHwProfileName mismatch: %s vs %s\n",
            debugstr_a( infoA1.szHwProfileName ), debugstr_a( expected_nameA ) );
    }

    memset( &infoA2, 0xaa, sizeof(infoA2) );
    ret = GetCurrentHwProfileA( &infoA2 );
    ok( ret, "second GetCurrentHwProfileA failed, error %lu\n", GetLastError() );
    if (ret)
    {
        ok( infoA2.dwDockInfo == infoA1.dwDockInfo,
            "A dwDockInfo changed: %#lx vs %#lx\n", infoA1.dwDockInfo, infoA2.dwDockInfo );
        ok( !strcmp( infoA2.szHwProfileGuid, infoA1.szHwProfileGuid ),
            "A szHwProfileGuid changed: %s vs %s\n",
            debugstr_a( infoA1.szHwProfileGuid ), debugstr_a( infoA2.szHwProfileGuid ) );
        ok( !strcmp( infoA2.szHwProfileName, infoA1.szHwProfileName ),
            "A szHwProfileName changed: %s vs %s\n",
            debugstr_a( infoA1.szHwProfileName ), debugstr_a( infoA2.szHwProfileName ) );
    }
}

START_TEST(hwprofile)
{
    test_GetCurrentHwProfile();
}

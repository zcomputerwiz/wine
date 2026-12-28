/*
 * Unit tests for security functions
 *
 * Copyright (c) 2004 Mike McCormack
 * Copyright (c) 2011 Dmitry Timoshkov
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
#include <stdio.h>

#include "ntstatus.h"
#define WIN32_NO_STATUS
#include "windef.h"
#include "winbase.h"
#include "winerror.h"
#include "winternl.h"
#include "winioctl.h"
#include "aclapi.h"
#include "winnt.h"
#include "sddl.h"
#include "ntsecapi.h"
#include "lmcons.h"

#include "wine/test.h"
#include "wine/server.h"  /* B369: requests as a client that talks to the server directly would make them (Wine only) */

#ifndef PROCESS_QUERY_LIMITED_INFORMATION
#define PROCESS_QUERY_LIMITED_INFORMATION 0x1000
#endif

/* PROCESS_ALL_ACCESS in Vista+ PSDKs is incompatible with older Windows versions */
#define PROCESS_ALL_ACCESS_NT4 (PROCESS_ALL_ACCESS & ~0xf000)
#define PROCESS_ALL_ACCESS_VISTA (PROCESS_ALL_ACCESS | 0xf000)

#ifndef EVENT_QUERY_STATE
#define EVENT_QUERY_STATE 0x0001
#endif

#ifndef SEMAPHORE_QUERY_STATE
#define SEMAPHORE_QUERY_STATE 0x0001
#endif

#ifndef PROTECTED_DACL_SECURITY_INFORMATION
#define PROTECTED_DACL_SECURITY_INFORMATION 0x80000000
#endif

#ifndef UNPROTECTED_DACL_SECURITY_INFORMATION
#define UNPROTECTED_DACL_SECURITY_INFORMATION 0x20000000
#endif

#ifndef THREAD_SET_LIMITED_INFORMATION
#define THREAD_SET_LIMITED_INFORMATION 0x0400
#define THREAD_QUERY_LIMITED_INFORMATION 0x0800
#endif

#define THREAD_ALL_ACCESS_NT4 (STANDARD_RIGHTS_REQUIRED | SYNCHRONIZE | 0x3ff)
#define THREAD_ALL_ACCESS_VISTA (STANDARD_RIGHTS_REQUIRED | SYNCHRONIZE | 0xffff)

#define expect_eq(expr, value, type, format) { type ret_ = expr; ok((value) == ret_, #expr " expected " format "  got " format "\n", (value), (ret_)); }

static BOOL (WINAPI *pAddMandatoryAce)(PACL,DWORD,DWORD,DWORD,PSID);
static VOID (WINAPI *pBuildTrusteeWithSidA)( PTRUSTEEA pTrustee, PSID pSid );
static VOID (WINAPI *pBuildTrusteeWithNameA)( PTRUSTEEA pTrustee, LPSTR pName );
static VOID (WINAPI *pBuildTrusteeWithObjectsAndNameA)( PTRUSTEEA pTrustee,
                                                          POBJECTS_AND_NAME_A pObjName,
                                                          SE_OBJECT_TYPE ObjectType,
                                                          LPSTR ObjectTypeName,
                                                          LPSTR InheritedObjectTypeName,
                                                          LPSTR Name );
static VOID (WINAPI *pBuildTrusteeWithObjectsAndSidA)( PTRUSTEEA pTrustee,
                                                         POBJECTS_AND_SID pObjSid,
                                                         GUID* pObjectGuid,
                                                         GUID* pInheritedObjectGuid,
                                                         PSID pSid );
static LPSTR (WINAPI *pGetTrusteeNameA)( PTRUSTEEA pTrustee );
static DWORD (WINAPI *pRtlAdjustPrivilege)(ULONG,BOOLEAN,BOOLEAN,PBOOLEAN);
static NTSTATUS (WINAPI *pNtAccessCheck)(PSECURITY_DESCRIPTOR, HANDLE, ACCESS_MASK, PGENERIC_MAPPING,
                                         PPRIVILEGE_SET, PULONG, PULONG, NTSTATUS*);
static BOOL     (WINAPI *pRtlDosPathNameToNtPathName_U)(LPCWSTR,PUNICODE_STRING,PWSTR*,CURDIR*);
static NTSTATUS (WINAPI *pNtCreateLowBoxToken)(HANDLE*,HANDLE,ACCESS_MASK,OBJECT_ATTRIBUTES*,SID*,ULONG,SID_AND_ATTRIBUTES*,ULONG,HANDLE*);

static HMODULE hmod;
static int     myARGC;
static char**  myARGV;

static const char* debugstr_sid(PSID sid)
{
    LPSTR sidstr;
    DWORD le = GetLastError();
    const char *res;

    if (!ConvertSidToStringSidA(sid, &sidstr))
        res = wine_dbg_sprintf("ConvertSidToStringSidA failed le=%lu", GetLastError());
    else
    {
        res = __wine_dbg_strdup(sidstr);
        LocalFree(sidstr);
    }
    /* Restore the last error in case ConvertSidToStringSidA() modified it */
    SetLastError(le);
    return res;
}

struct sidRef
{
    SID_IDENTIFIER_AUTHORITY auth;
    const char *refStr;
};

static void init(void)
{
    HMODULE hntdll;

    hntdll = GetModuleHandleA("ntdll.dll");
    pNtAccessCheck = (void *)GetProcAddress( hntdll, "NtAccessCheck" );
    pRtlDosPathNameToNtPathName_U = (void *)GetProcAddress(hntdll, "RtlDosPathNameToNtPathName_U");
    pNtCreateLowBoxToken = (void *)GetProcAddress(hntdll, "NtCreateLowBoxToken");

    hmod = GetModuleHandleA("advapi32.dll");
    pAddMandatoryAce = (void *)GetProcAddress(hmod, "AddMandatoryAce");

    myARGC = winetest_get_mainargs( &myARGV );
}

static SECURITY_DESCRIPTOR* test_get_security_descriptor(HANDLE handle, int line)
{
    /* use free(sd); when done */
    DWORD ret, length, needed;
    SECURITY_DESCRIPTOR *sd;

    needed = 0xdeadbeef;
    SetLastError(0xdeadbeef);
    ret = GetKernelObjectSecurity(handle, OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
                                  NULL, 0, &needed);
    ok_(__FILE__, line)(!ret, "GetKernelObjectSecurity should fail\n");
    ok_(__FILE__, line)(GetLastError() == ERROR_INSUFFICIENT_BUFFER, "expected ERROR_INSUFFICIENT_BUFFER, got %ld\n", GetLastError());
    ok_(__FILE__, line)(needed != 0xdeadbeef, "GetKernelObjectSecurity should return required buffer length\n");

    length = needed;
    sd = malloc(length);

    needed = 0xdeadbeef;
    SetLastError(0xdeadbeef);
    ret = GetKernelObjectSecurity(handle, OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
                                  sd, length, &needed);
    ok_(__FILE__, line)(ret, "GetKernelObjectSecurity error %ld\n", GetLastError());
    ok_(__FILE__, line)(needed == length || needed == 0 /* file, pipe */, "GetKernelObjectSecurity should return %lu instead of %lu\n", length, needed);
    return sd;
}

static void test_owner_equal(HANDLE Handle, PSID expected, int line)
{
    BOOL res;
    SECURITY_DESCRIPTOR *queriedSD = NULL;
    PSID owner;
    BOOL owner_defaulted;

    queriedSD = test_get_security_descriptor( Handle, line );

    res = GetSecurityDescriptorOwner(queriedSD, &owner, &owner_defaulted);
    ok_(__FILE__, line)(res, "GetSecurityDescriptorOwner failed with error %ld\n", GetLastError());

    ok_(__FILE__, line)(EqualSid(owner, expected), "Owner SIDs are not equal %s != %s\n",
                        debugstr_sid(owner), debugstr_sid(expected));
    ok_(__FILE__, line)(!owner_defaulted, "Defaulted is true\n");

    free(queriedSD);
}

static void test_group_equal(HANDLE Handle, PSID expected, int line)
{
    BOOL res;
    SECURITY_DESCRIPTOR *queriedSD = NULL;
    PSID group;
    BOOL group_defaulted;

    queriedSD = test_get_security_descriptor( Handle, line );

    res = GetSecurityDescriptorGroup(queriedSD, &group, &group_defaulted);
    ok_(__FILE__, line)(res, "GetSecurityDescriptorGroup failed with error %ld\n", GetLastError());

    ok_(__FILE__, line)(EqualSid(group, expected), "Group SIDs are not equal %s != %s\n",
                        debugstr_sid(group), debugstr_sid(expected));
    ok_(__FILE__, line)(!group_defaulted, "Defaulted is true\n");

    free(queriedSD);
}

static void test_ConvertStringSidToSid(void)
{
    struct sidRef refs[] = {
     { { {0x00,0x00,0x33,0x44,0x55,0x66} }, "S-1-860116326-1" },
     { { {0x00,0x00,0x01,0x02,0x03,0x04} }, "S-1-16909060-1"  },
     { { {0x00,0x00,0x00,0x01,0x02,0x03} }, "S-1-66051-1"     },
     { { {0x00,0x00,0x00,0x00,0x01,0x02} }, "S-1-258-1"       },
     { { {0x00,0x00,0x00,0x00,0x00,0x02} }, "S-1-2-1"         },
     { { {0x00,0x00,0x00,0x00,0x00,0x0c} }, "S-1-12-1"        },
    };
    static const struct
    {
        const char *name;
        const char *sid;
        unsigned int optional;
    }
    str_to_sid_tests[] =
    {
        { "WD", "S-1-1-0" },
        { "wD", "S-1-1-0" },
        { "CO", "S-1-3-0" },
        { "CG", "S-1-3-1" },
        { "OW", "S-1-3-4", 1 }, /* Vista+ */
        { "NU", "S-1-5-2" },
        { "IU", "S-1-5-4" },
        { "SU", "S-1-5-6" },
        { "AN", "S-1-5-7" },
        { "ED", "S-1-5-9" },
        { "PS", "S-1-5-10" },
        { "AU", "S-1-5-11" },
        { "RC", "S-1-5-12" },
        { "SY", "S-1-5-18" },
        { "LS", "S-1-5-19" },
        { "NS", "S-1-5-20" },
        { "LA", "S-1-5-21-*-*-*-500" },
        { "LG", "S-1-5-21-*-*-*-501" },
        { "BO", "S-1-5-32-551" },
        { "BA", "S-1-5-32-544" },
        { "BU", "S-1-5-32-545" },
        { "BG", "S-1-5-32-546" },
        { "PU", "S-1-5-32-547" },
        { "AO", "S-1-5-32-548" },
        { "SO", "S-1-5-32-549" },
        { "PO", "S-1-5-32-550" },
        { "RE", "S-1-5-32-552" },
        { "RU", "S-1-5-32-554" },
        { "RD", "S-1-5-32-555" },
        { "NO", "S-1-5-32-556" },
        { "AC", "S-1-15-2-1", 1 }, /* Win8+ */
        { "CA", "", 1 },
        { "DA", "", 1 },
        { "DC", "", 1 },
        { "DD", "", 1 },
        { "DG", "", 1 },
        { "DU", "", 1 },
        { "EA", "", 1 },
        { "PA", "", 1 },
        { "RS", "", 1 },
        { "SA", "", 1 },
        { "s-1-12-1", "S-1-12-1" },
        { "S-0x1-0XC-0x1a", "S-1-12-26" },
    };

    const char noSubAuthStr[] = "S-1-5";
    unsigned int i;
    PSID psid = NULL;
    SID *pisid;
    BOOL r, ret;
    LPSTR str = NULL;

    r = ConvertStringSidToSidA( NULL, NULL );
    ok( !r, "expected failure with NULL parameters\n" );
    if( GetLastError() == ERROR_CALL_NOT_IMPLEMENTED )
        return;
    ok( GetLastError() == ERROR_INVALID_PARAMETER,
     "expected GetLastError() is ERROR_INVALID_PARAMETER, got %ld\n",
     GetLastError() );

    r = ConvertStringSidToSidA( refs[0].refStr, NULL );
    ok( !r && GetLastError() == ERROR_INVALID_PARAMETER,
     "expected GetLastError() is ERROR_INVALID_PARAMETER, got %ld\n",
     GetLastError() );

    r = ConvertStringSidToSidA( NULL, &psid );
    ok( !r && GetLastError() == ERROR_INVALID_PARAMETER,
     "expected GetLastError() is ERROR_INVALID_PARAMETER, got %ld\n",
     GetLastError() );

    r = ConvertStringSidToSidA( noSubAuthStr, &psid );
    ok( !r,
     "expected failure with no sub authorities\n" );
    ok( GetLastError() == ERROR_INVALID_SID,
     "expected GetLastError() is ERROR_INVALID_SID, got %ld\n",
     GetLastError() );

    r = ConvertStringSidToSidA( "WDandmorecharacters", &psid );
    ok( !r,
     "expected failure with too many characters\n" );
    ok( GetLastError() == ERROR_INVALID_SID,
     "expected GetLastError() is ERROR_INVALID_SID, got %ld\n",
     GetLastError() );

    r = ConvertStringSidToSidA( "WD)", &psid );
    ok( !r,
     "expected failure with too many characters\n" );
    ok( GetLastError() == ERROR_INVALID_SID,
     "expected GetLastError() is ERROR_INVALID_SID, got %ld\n",
     GetLastError() );

    ok(ConvertStringSidToSidA("S-1-5-21-93476-23408-4576", &psid), "ConvertStringSidToSidA failed\n");
    pisid = psid;
    ok(pisid->SubAuthorityCount == 4, "Invalid sub authority count - expected 4, got %d\n", pisid->SubAuthorityCount);
    ok(pisid->SubAuthority[0] == 21, "Invalid subauthority 0 - expected 21, got %ld\n", pisid->SubAuthority[0]);
    ok(pisid->SubAuthority[3] == 4576, "Invalid subauthority 0 - expected 4576, got %ld\n", pisid->SubAuthority[3]);
    LocalFree(str);
    LocalFree(psid);

    for( i = 0; i < ARRAY_SIZE(refs); i++ )
    {
        r = AllocateAndInitializeSid( &refs[i].auth, 1,1,0,0,0,0,0,0,0,
         &psid );
        ok( r, "failed to allocate sid\n" );
        r = ConvertSidToStringSidA( psid, &str );
        ok( r, "failed to convert sid\n" );
        if (r)
        {
            ok( !strcmp( str, refs[i].refStr ),
                "incorrect sid, expected %s, got %s\n", refs[i].refStr, str );
            LocalFree( str );
        }
        if( psid )
            FreeSid( psid );

        r = ConvertStringSidToSidA( refs[i].refStr, &psid );
        ok( r, "failed to parse sid string\n" );
        pisid = psid;
        ok( pisid &&
         !memcmp( pisid->IdentifierAuthority.Value, refs[i].auth.Value,
         sizeof(refs[i].auth) ),
         "string sid %s didn't parse to expected value\n"
         "(got 0x%04x%08lx, expected 0x%04x%08lx)\n",
         refs[i].refStr,
         MAKEWORD( pisid->IdentifierAuthority.Value[1],
         pisid->IdentifierAuthority.Value[0] ),
         MAKELONG( MAKEWORD( pisid->IdentifierAuthority.Value[5],
         pisid->IdentifierAuthority.Value[4] ),
         MAKEWORD( pisid->IdentifierAuthority.Value[3],
         pisid->IdentifierAuthority.Value[2] ) ),
         MAKEWORD( refs[i].auth.Value[1], refs[i].auth.Value[0] ),
         MAKELONG( MAKEWORD( refs[i].auth.Value[5], refs[i].auth.Value[4] ),
         MAKEWORD( refs[i].auth.Value[3], refs[i].auth.Value[2] ) ) );
        if( psid )
            LocalFree( psid );
    }

    for (i = 0; i < ARRAY_SIZE(str_to_sid_tests); i++)
    {
        char *str;

        ret = ConvertStringSidToSidA(str_to_sid_tests[i].name, &psid);
        if (!ret && str_to_sid_tests[i].optional)
        {
            skip("%u: failed to convert %s.\n", i, str_to_sid_tests[i].name);
            continue;
        }
        ok(ret, "%u: failed to convert string to sid.\n", i);

        if (str_to_sid_tests[i].optional || !strcmp(str_to_sid_tests[i].name, "LA") ||
            !strcmp(str_to_sid_tests[i].name, "LG"))
        {
            LocalFree(psid);
            continue;
        }

        ret = ConvertSidToStringSidA(psid, &str);
        ok(ret, "%u: failed to convert SID to string.\n", i);
        ok(!strcmp(str, str_to_sid_tests[i].sid), "%u: unexpected sid %s.\n", i, str);
        LocalFree(psid);
        LocalFree(str);
    }
}

static void test_trustee(void)
{
    GUID ObjectType = {0x12345678, 0x1234, 0x5678, {0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88}};
    GUID InheritedObjectType = {0x23456789, 0x2345, 0x6786, {0x2, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99}};
    GUID ZeroGuid;
    OBJECTS_AND_NAME_A oan;
    OBJECTS_AND_SID oas;
    TRUSTEEA trustee;
    PSID psid;
    char szObjectTypeName[] = "ObjectTypeName";
    char szInheritedObjectTypeName[] = "InheritedObjectTypeName";
    char szTrusteeName[] = "szTrusteeName";
    SID_IDENTIFIER_AUTHORITY auth = { {0x11,0x22,0,0,0, 0} };

    memset( &ZeroGuid, 0x00, sizeof (ZeroGuid) );

    pBuildTrusteeWithSidA = (void *)GetProcAddress( hmod, "BuildTrusteeWithSidA" );
    pBuildTrusteeWithNameA = (void *)GetProcAddress( hmod, "BuildTrusteeWithNameA" );
    pBuildTrusteeWithObjectsAndNameA = (void *)GetProcAddress (hmod, "BuildTrusteeWithObjectsAndNameA" );
    pBuildTrusteeWithObjectsAndSidA = (void *)GetProcAddress (hmod, "BuildTrusteeWithObjectsAndSidA" );
    pGetTrusteeNameA = (void *)GetProcAddress (hmod, "GetTrusteeNameA" );
    if( !pBuildTrusteeWithSidA || !pBuildTrusteeWithNameA ||
        !pBuildTrusteeWithObjectsAndNameA || !pBuildTrusteeWithObjectsAndSidA ||
        !pGetTrusteeNameA )
        return;

    if ( ! AllocateAndInitializeSid( &auth, 1, 42, 0,0,0,0,0,0,0,&psid ) )
    {
        trace( "failed to init SID\n" );
       return;
    }

    /* test BuildTrusteeWithSidA */
    memset( &trustee, 0xff, sizeof trustee );
    pBuildTrusteeWithSidA( &trustee, psid );

    ok( trustee.pMultipleTrustee == NULL, "pMultipleTrustee wrong\n");
    ok( trustee.MultipleTrusteeOperation == NO_MULTIPLE_TRUSTEE, 
        "MultipleTrusteeOperation wrong\n");
    ok( trustee.TrusteeForm == TRUSTEE_IS_SID, "TrusteeForm wrong\n");
    ok( trustee.TrusteeType == TRUSTEE_IS_UNKNOWN, "TrusteeType wrong\n");
    ok( trustee.ptstrName == psid, "ptstrName wrong\n" );

    /* test BuildTrusteeWithObjectsAndSidA (test 1) */
    memset( &trustee, 0xff, sizeof trustee );
    memset( &oas, 0xff, sizeof(oas) );
    pBuildTrusteeWithObjectsAndSidA(&trustee, &oas, &ObjectType,
                                    &InheritedObjectType, psid);

    ok(trustee.pMultipleTrustee == NULL, "pMultipleTrustee wrong\n");
    ok(trustee.MultipleTrusteeOperation == NO_MULTIPLE_TRUSTEE, "MultipleTrusteeOperation wrong\n");
    ok(trustee.TrusteeForm == TRUSTEE_IS_OBJECTS_AND_SID, "TrusteeForm wrong\n");
    ok(trustee.TrusteeType == TRUSTEE_IS_UNKNOWN, "TrusteeType wrong\n");
    ok(trustee.ptstrName == (LPSTR)&oas, "ptstrName wrong\n");
 
    ok(oas.ObjectsPresent == (ACE_OBJECT_TYPE_PRESENT | ACE_INHERITED_OBJECT_TYPE_PRESENT), "ObjectsPresent wrong\n");
    ok(!memcmp(&oas.ObjectTypeGuid, &ObjectType, sizeof(GUID)), "ObjectTypeGuid wrong\n");
    ok(!memcmp(&oas.InheritedObjectTypeGuid, &InheritedObjectType, sizeof(GUID)), "InheritedObjectTypeGuid wrong\n");
    ok(oas.pSid == psid, "pSid wrong\n");

    /* test GetTrusteeNameA */
    ok(pGetTrusteeNameA(&trustee) == (LPSTR)&oas, "GetTrusteeName returned wrong value\n");

    /* test BuildTrusteeWithObjectsAndSidA (test 2) */
    memset( &trustee, 0xff, sizeof trustee );
    memset( &oas, 0xff, sizeof(oas) );
    pBuildTrusteeWithObjectsAndSidA(&trustee, &oas, NULL,
                                    &InheritedObjectType, psid);

    ok(trustee.pMultipleTrustee == NULL, "pMultipleTrustee wrong\n");
    ok(trustee.MultipleTrusteeOperation == NO_MULTIPLE_TRUSTEE, "MultipleTrusteeOperation wrong\n");
    ok(trustee.TrusteeForm == TRUSTEE_IS_OBJECTS_AND_SID, "TrusteeForm wrong\n");
    ok(trustee.TrusteeType == TRUSTEE_IS_UNKNOWN, "TrusteeType wrong\n");
    ok(trustee.ptstrName == (LPSTR)&oas, "ptstrName wrong\n");
 
    ok(oas.ObjectsPresent == ACE_INHERITED_OBJECT_TYPE_PRESENT, "ObjectsPresent wrong\n");
    ok(!memcmp(&oas.ObjectTypeGuid, &ZeroGuid, sizeof(GUID)), "ObjectTypeGuid wrong\n");
    ok(!memcmp(&oas.InheritedObjectTypeGuid, &InheritedObjectType, sizeof(GUID)), "InheritedObjectTypeGuid wrong\n");
    ok(oas.pSid == psid, "pSid wrong\n");

    FreeSid( psid );

    /* test BuildTrusteeWithNameA */
    memset( &trustee, 0xff, sizeof trustee );
    pBuildTrusteeWithNameA( &trustee, szTrusteeName );

    ok( trustee.pMultipleTrustee == NULL, "pMultipleTrustee wrong\n");
    ok( trustee.MultipleTrusteeOperation == NO_MULTIPLE_TRUSTEE, 
        "MultipleTrusteeOperation wrong\n");
    ok( trustee.TrusteeForm == TRUSTEE_IS_NAME, "TrusteeForm wrong\n");
    ok( trustee.TrusteeType == TRUSTEE_IS_UNKNOWN, "TrusteeType wrong\n");
    ok( trustee.ptstrName == szTrusteeName, "ptstrName wrong\n" );

    /* test BuildTrusteeWithObjectsAndNameA (test 1) */
    memset( &trustee, 0xff, sizeof trustee );
    memset( &oan, 0xff, sizeof(oan) );
    pBuildTrusteeWithObjectsAndNameA(&trustee, &oan, SE_KERNEL_OBJECT, szObjectTypeName,
                                     szInheritedObjectTypeName, szTrusteeName);

    ok(trustee.pMultipleTrustee == NULL, "pMultipleTrustee wrong\n");
    ok(trustee.MultipleTrusteeOperation == NO_MULTIPLE_TRUSTEE, "MultipleTrusteeOperation wrong\n");
    ok(trustee.TrusteeForm == TRUSTEE_IS_OBJECTS_AND_NAME, "TrusteeForm wrong\n");
    ok(trustee.TrusteeType == TRUSTEE_IS_UNKNOWN, "TrusteeType wrong\n");
    ok(trustee.ptstrName == (LPSTR)&oan, "ptstrName wrong\n");
 
    ok(oan.ObjectsPresent == (ACE_OBJECT_TYPE_PRESENT | ACE_INHERITED_OBJECT_TYPE_PRESENT), "ObjectsPresent wrong\n");
    ok(oan.ObjectType == SE_KERNEL_OBJECT, "ObjectType wrong\n");
    ok(oan.InheritedObjectTypeName == szInheritedObjectTypeName, "InheritedObjectTypeName wrong\n");
    ok(oan.ptstrName == szTrusteeName, "szTrusteeName wrong\n");

    /* test GetTrusteeNameA */
    ok(pGetTrusteeNameA(&trustee) == (LPSTR)&oan, "GetTrusteeName returned wrong value\n");

    /* test BuildTrusteeWithObjectsAndNameA (test 2) */
    memset( &trustee, 0xff, sizeof trustee );
    memset( &oan, 0xff, sizeof(oan) );
    pBuildTrusteeWithObjectsAndNameA(&trustee, &oan, SE_KERNEL_OBJECT, NULL,
                                     szInheritedObjectTypeName, szTrusteeName);

    ok(trustee.pMultipleTrustee == NULL, "pMultipleTrustee wrong\n");
    ok(trustee.MultipleTrusteeOperation == NO_MULTIPLE_TRUSTEE, "MultipleTrusteeOperation wrong\n");
    ok(trustee.TrusteeForm == TRUSTEE_IS_OBJECTS_AND_NAME, "TrusteeForm wrong\n");
    ok(trustee.TrusteeType == TRUSTEE_IS_UNKNOWN, "TrusteeType wrong\n");
    ok(trustee.ptstrName == (LPSTR)&oan, "ptstrName wrong\n");
 
    ok(oan.ObjectsPresent == ACE_INHERITED_OBJECT_TYPE_PRESENT, "ObjectsPresent wrong\n");
    ok(oan.ObjectType == SE_KERNEL_OBJECT, "ObjectType wrong\n");
    ok(oan.InheritedObjectTypeName == szInheritedObjectTypeName, "InheritedObjectTypeName wrong\n");
    ok(oan.ptstrName == szTrusteeName, "szTrusteeName wrong\n");

    /* test BuildTrusteeWithObjectsAndNameA (test 3) */
    memset( &trustee, 0xff, sizeof trustee );
    memset( &oan, 0xff, sizeof(oan) );
    pBuildTrusteeWithObjectsAndNameA(&trustee, &oan, SE_KERNEL_OBJECT, szObjectTypeName,
                                     NULL, szTrusteeName);

    ok(trustee.pMultipleTrustee == NULL, "pMultipleTrustee wrong\n");
    ok(trustee.MultipleTrusteeOperation == NO_MULTIPLE_TRUSTEE, "MultipleTrusteeOperation wrong\n");
    ok(trustee.TrusteeForm == TRUSTEE_IS_OBJECTS_AND_NAME, "TrusteeForm wrong\n");
    ok(trustee.TrusteeType == TRUSTEE_IS_UNKNOWN, "TrusteeType wrong\n");
    ok(trustee.ptstrName == (LPSTR)&oan, "ptstrName wrong\n");
 
    ok(oan.ObjectsPresent == ACE_OBJECT_TYPE_PRESENT, "ObjectsPresent wrong\n");
    ok(oan.ObjectType == SE_KERNEL_OBJECT, "ObjectType wrong\n");
    ok(oan.InheritedObjectTypeName == NULL, "InheritedObjectTypeName wrong\n");
    ok(oan.ptstrName == szTrusteeName, "szTrusteeName wrong\n");
}
 
/* If the first isn't defined, assume none is */
#ifndef SE_MIN_WELL_KNOWN_PRIVILEGE
#define SE_MIN_WELL_KNOWN_PRIVILEGE       2L
#define SE_CREATE_TOKEN_PRIVILEGE         2L
#define SE_ASSIGNPRIMARYTOKEN_PRIVILEGE   3L
#define SE_LOCK_MEMORY_PRIVILEGE          4L
#define SE_INCREASE_QUOTA_PRIVILEGE       5L
#define SE_MACHINE_ACCOUNT_PRIVILEGE      6L
#define SE_TCB_PRIVILEGE                  7L
#define SE_SECURITY_PRIVILEGE             8L
#define SE_TAKE_OWNERSHIP_PRIVILEGE       9L
#define SE_LOAD_DRIVER_PRIVILEGE         10L
#define SE_SYSTEM_PROFILE_PRIVILEGE      11L
#define SE_SYSTEMTIME_PRIVILEGE          12L
#define SE_PROF_SINGLE_PROCESS_PRIVILEGE 13L
#define SE_INC_BASE_PRIORITY_PRIVILEGE   14L
#define SE_CREATE_PAGEFILE_PRIVILEGE     15L
#define SE_CREATE_PERMANENT_PRIVILEGE    16L
#define SE_BACKUP_PRIVILEGE              17L
#define SE_RESTORE_PRIVILEGE             18L
#define SE_SHUTDOWN_PRIVILEGE            19L
#define SE_DEBUG_PRIVILEGE               20L
#define SE_AUDIT_PRIVILEGE               21L
#define SE_SYSTEM_ENVIRONMENT_PRIVILEGE  22L
#define SE_CHANGE_NOTIFY_PRIVILEGE       23L
#define SE_REMOTE_SHUTDOWN_PRIVILEGE     24L
#define SE_UNDOCK_PRIVILEGE              25L
#define SE_SYNC_AGENT_PRIVILEGE          26L
#define SE_ENABLE_DELEGATION_PRIVILEGE   27L
#define SE_MANAGE_VOLUME_PRIVILEGE       28L
#define SE_IMPERSONATE_PRIVILEGE         29L
#define SE_CREATE_GLOBAL_PRIVILEGE       30L
#define SE_MAX_WELL_KNOWN_PRIVILEGE      SE_CREATE_GLOBAL_PRIVILEGE
#endif /* ndef SE_MIN_WELL_KNOWN_PRIVILEGE */

static void test_allocateLuid(void)
{
    BOOL (WINAPI *pAllocateLocallyUniqueId)(PLUID);
    LUID luid1, luid2;
    BOOL ret;

    pAllocateLocallyUniqueId = (void*)GetProcAddress(hmod, "AllocateLocallyUniqueId");
    if (!pAllocateLocallyUniqueId) return;

    ret = pAllocateLocallyUniqueId(&luid1);
    if (!ret && GetLastError() == ERROR_CALL_NOT_IMPLEMENTED)
        return;

    ok(ret,
     "AllocateLocallyUniqueId failed: %ld\n", GetLastError());
    ret = pAllocateLocallyUniqueId(&luid2);
    ok( ret,
     "AllocateLocallyUniqueId failed: %ld\n", GetLastError());
    ok(luid1.LowPart > SE_MAX_WELL_KNOWN_PRIVILEGE || luid1.HighPart != 0,
     "AllocateLocallyUniqueId returned a well-known LUID\n");
    ok(luid1.LowPart != luid2.LowPart || luid1.HighPart != luid2.HighPart,
     "AllocateLocallyUniqueId returned non-unique LUIDs\n");
    ret = pAllocateLocallyUniqueId(NULL);
    ok( !ret && GetLastError() == ERROR_NOACCESS,
     "AllocateLocallyUniqueId(NULL) didn't return ERROR_NOACCESS: %ld\n",
     GetLastError());
}

static void test_lookupPrivilegeName(void)
{
    BOOL (WINAPI *pLookupPrivilegeNameA)(LPCSTR, PLUID, LPSTR, LPDWORD);
    char buf[MAX_PATH]; /* arbitrary, seems long enough */
    DWORD cchName = sizeof(buf);
    LUID luid = { 0, 0 };
    LONG i;
    BOOL ret;

    /* check whether it's available first */
    pLookupPrivilegeNameA = (void*)GetProcAddress(hmod, "LookupPrivilegeNameA");
    if (!pLookupPrivilegeNameA) return;
    luid.LowPart = SE_CREATE_TOKEN_PRIVILEGE;
    ret = pLookupPrivilegeNameA(NULL, &luid, buf, &cchName);
    if (!ret && GetLastError() == ERROR_CALL_NOT_IMPLEMENTED)
        return;

    /* check with a short buffer */
    cchName = 0;
    luid.LowPart = SE_CREATE_TOKEN_PRIVILEGE;
    ret = pLookupPrivilegeNameA(NULL, &luid, NULL, &cchName);
    ok( !ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER,
     "LookupPrivilegeNameA didn't fail with ERROR_INSUFFICIENT_BUFFER: %ld\n",
     GetLastError());
    ok(cchName == strlen("SeCreateTokenPrivilege") + 1,
     "LookupPrivilegeNameA returned an incorrect required length for\n"
     "SeCreateTokenPrivilege (got %ld, expected %d)\n", cchName,
     lstrlenA("SeCreateTokenPrivilege") + 1);
    /* check a known value and its returned length on success */
    cchName = sizeof(buf);
    ok(pLookupPrivilegeNameA(NULL, &luid, buf, &cchName) &&
     cchName == strlen("SeCreateTokenPrivilege"),
     "LookupPrivilegeNameA returned an incorrect output length for\n"
     "SeCreateTokenPrivilege (got %ld, expected %d)\n", cchName,
     (int)strlen("SeCreateTokenPrivilege"));
    /* check known values */
    for (i = SE_MIN_WELL_KNOWN_PRIVILEGE; i <= SE_MAX_WELL_KNOWN_PRIVILEGE; i++)
    {
        luid.LowPart = i;
        cchName = sizeof(buf);
        ret = pLookupPrivilegeNameA(NULL, &luid, buf, &cchName);
        ok( ret || GetLastError() == ERROR_NO_SUCH_PRIVILEGE,
         "LookupPrivilegeNameA(0.%ld) failed: %ld\n", i, GetLastError());
    }
    /* check a bogus LUID */
    luid.LowPart = 0xdeadbeef;
    cchName = sizeof(buf);
    ret = pLookupPrivilegeNameA(NULL, &luid, buf, &cchName);
    ok( !ret && GetLastError() == ERROR_NO_SUCH_PRIVILEGE,
     "LookupPrivilegeNameA didn't fail with ERROR_NO_SUCH_PRIVILEGE: %ld\n",
     GetLastError());
    /* check on a bogus system */
    luid.LowPart = SE_CREATE_TOKEN_PRIVILEGE;
    cchName = sizeof(buf);
    ret = pLookupPrivilegeNameA("b0gu5.Nam3", &luid, buf, &cchName);
    ok( !ret && (GetLastError() == RPC_S_SERVER_UNAVAILABLE ||
                 GetLastError() == RPC_S_INVALID_NET_ADDR) /* w2k8 */,
     "LookupPrivilegeNameA didn't fail with RPC_S_SERVER_UNAVAILABLE or RPC_S_INVALID_NET_ADDR: %ld\n",
     GetLastError());
}

struct NameToLUID
{
    const char *name;
    DWORD lowPart;
};

static void test_lookupPrivilegeValue(void)
{
    static const struct NameToLUID privs[] = {
     { "SeCreateTokenPrivilege", SE_CREATE_TOKEN_PRIVILEGE },
     { "SeAssignPrimaryTokenPrivilege", SE_ASSIGNPRIMARYTOKEN_PRIVILEGE },
     { "SeLockMemoryPrivilege", SE_LOCK_MEMORY_PRIVILEGE },
     { "SeIncreaseQuotaPrivilege", SE_INCREASE_QUOTA_PRIVILEGE },
     { "SeMachineAccountPrivilege", SE_MACHINE_ACCOUNT_PRIVILEGE },
     { "SeTcbPrivilege", SE_TCB_PRIVILEGE },
     { "SeSecurityPrivilege", SE_SECURITY_PRIVILEGE },
     { "SeTakeOwnershipPrivilege", SE_TAKE_OWNERSHIP_PRIVILEGE },
     { "SeLoadDriverPrivilege", SE_LOAD_DRIVER_PRIVILEGE },
     { "SeSystemProfilePrivilege", SE_SYSTEM_PROFILE_PRIVILEGE },
     { "SeSystemtimePrivilege", SE_SYSTEMTIME_PRIVILEGE },
     { "SeProfileSingleProcessPrivilege", SE_PROF_SINGLE_PROCESS_PRIVILEGE },
     { "SeIncreaseBasePriorityPrivilege", SE_INC_BASE_PRIORITY_PRIVILEGE },
     { "SeCreatePagefilePrivilege", SE_CREATE_PAGEFILE_PRIVILEGE },
     { "SeCreatePermanentPrivilege", SE_CREATE_PERMANENT_PRIVILEGE },
     { "SeBackupPrivilege", SE_BACKUP_PRIVILEGE },
     { "SeRestorePrivilege", SE_RESTORE_PRIVILEGE },
     { "SeShutdownPrivilege", SE_SHUTDOWN_PRIVILEGE },
     { "SeDebugPrivilege", SE_DEBUG_PRIVILEGE },
     { "SeAuditPrivilege", SE_AUDIT_PRIVILEGE },
     { "SeSystemEnvironmentPrivilege", SE_SYSTEM_ENVIRONMENT_PRIVILEGE },
     { "SeChangeNotifyPrivilege", SE_CHANGE_NOTIFY_PRIVILEGE },
     { "SeRemoteShutdownPrivilege", SE_REMOTE_SHUTDOWN_PRIVILEGE },
     { "SeUndockPrivilege", SE_UNDOCK_PRIVILEGE },
     { "SeSyncAgentPrivilege", SE_SYNC_AGENT_PRIVILEGE },
     { "SeEnableDelegationPrivilege", SE_ENABLE_DELEGATION_PRIVILEGE },
     { "SeManageVolumePrivilege", SE_MANAGE_VOLUME_PRIVILEGE },
     { "SeImpersonatePrivilege", SE_IMPERSONATE_PRIVILEGE },
     { "SeCreateGlobalPrivilege", SE_CREATE_GLOBAL_PRIVILEGE },
     { "SeTrustedCredManAccessPrivilege", SE_TRUSTED_CREDMAN_ACCESS_PRIVILEGE },
     { "SeRelabelPrivilege", SE_RELABEL_PRIVILEGE },
     { "SeIncreaseWorkingSetPrivilege", SE_INC_WORKING_SET_PRIVILEGE },
     { "SeTimeZonePrivilege", SE_TIME_ZONE_PRIVILEGE },
     { "SeCreateSymbolicLinkPrivilege", SE_CREATE_SYMBOLIC_LINK_PRIVILEGE },
     { "SeDelegateSessionUserImpersonatePrivilege", SE_DELEGATE_SESSION_USER_IMPERSONATE_PRIVILEGE },
    };
    BOOL (WINAPI *pLookupPrivilegeValueA)(LPCSTR, LPCSTR, PLUID);
    unsigned int i;
    LUID luid;
    BOOL ret;

    /* check whether it's available first */
    pLookupPrivilegeValueA = (void*)GetProcAddress(hmod, "LookupPrivilegeValueA");
    if (!pLookupPrivilegeValueA) return;
    ret = pLookupPrivilegeValueA(NULL, "SeCreateTokenPrivilege", &luid);
    if (!ret && GetLastError() == ERROR_CALL_NOT_IMPLEMENTED)
        return;

    /* check a bogus system name */
    ret = pLookupPrivilegeValueA("b0gu5.Nam3", "SeCreateTokenPrivilege", &luid);
    ok( !ret && (GetLastError() == RPC_S_SERVER_UNAVAILABLE ||
                GetLastError() == RPC_S_INVALID_NET_ADDR) /* w2k8 */,
     "LookupPrivilegeValueA didn't fail with RPC_S_SERVER_UNAVAILABLE or RPC_S_INVALID_NET_ADDR: %ld\n",
     GetLastError());
    /* check a NULL string */
    ret = pLookupPrivilegeValueA(NULL, 0, &luid);
    ok( !ret && GetLastError() == ERROR_NO_SUCH_PRIVILEGE,
     "LookupPrivilegeValueA didn't fail with ERROR_NO_SUCH_PRIVILEGE: %ld\n",
     GetLastError());
    /* check a bogus privilege name */
    ret = pLookupPrivilegeValueA(NULL, "SeBogusPrivilege", &luid);
    ok( !ret && GetLastError() == ERROR_NO_SUCH_PRIVILEGE,
     "LookupPrivilegeValueA didn't fail with ERROR_NO_SUCH_PRIVILEGE: %ld\n",
     GetLastError());
    /* check case insensitive */
    ret = pLookupPrivilegeValueA(NULL, "sEcREATEtOKENpRIVILEGE", &luid);
    ok( ret,
     "LookupPrivilegeValueA(NULL, sEcREATEtOKENpRIVILEGE, &luid) failed: %ld\n",
     GetLastError());
    for (i = 0; i < ARRAY_SIZE(privs); i++)
    {
        /* Not all privileges are implemented on all Windows versions, so
         * don't worry if the call fails
         */
        if (pLookupPrivilegeValueA(NULL, privs[i].name, &luid))
        {
            ok(luid.LowPart == privs[i].lowPart,
             "LookupPrivilegeValueA returned an invalid LUID for %s\n",
             privs[i].name);
        }
    }
}

static void test_FileSecurity(void)
{
    char wintmpdir [MAX_PATH];
    char path [MAX_PATH];
    char file [MAX_PATH];
    HANDLE fh, token;
    DWORD sdSize, retSize, rc, granted, priv_set_len;
    PRIVILEGE_SET priv_set;
    BOOL status;
    BYTE *sd;
    GENERIC_MAPPING mapping = { FILE_READ_DATA, FILE_WRITE_DATA, FILE_EXECUTE, FILE_ALL_ACCESS };
    const SECURITY_INFORMATION request = OWNER_SECURITY_INFORMATION
                                       | GROUP_SECURITY_INFORMATION
                                       | DACL_SECURITY_INFORMATION;

    if (!GetTempPathA (sizeof (wintmpdir), wintmpdir)) {
        win_skip ("GetTempPathA failed\n");
        return;
    }

    /* Create a temporary directory and in it a temporary file */
    strcat (strcpy (path, wintmpdir), "rary");
    SetLastError(0xdeadbeef);
    rc = CreateDirectoryA (path, NULL);
    ok (rc || GetLastError() == ERROR_ALREADY_EXISTS, "CreateDirectoryA "
        "failed for '%s' with %ld\n", path, GetLastError());

    strcat (strcpy (file, path), "\\ess");
    SetLastError(0xdeadbeef);
    fh = CreateFileA (file, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    ok (fh != INVALID_HANDLE_VALUE, "CreateFileA "
        "failed for '%s' with %ld\n", file, GetLastError());
    CloseHandle (fh);

    /* For the temporary file ... */

    /* Get size needed */
    retSize = 0;
    SetLastError(0xdeadbeef);
    rc = GetFileSecurityA (file, request, NULL, 0, &retSize);
    if (!rc && (GetLastError() == ERROR_CALL_NOT_IMPLEMENTED)) {
        win_skip("GetFileSecurityA is not implemented\n");
        goto cleanup;
    }
    ok (!rc, "GetFileSecurityA "
        "was expected to fail for '%s'\n", file);
    ok (GetLastError() == ERROR_INSUFFICIENT_BUFFER, "GetFileSecurityA "
        "returned %ld; expected ERROR_INSUFFICIENT_BUFFER\n", GetLastError());
    ok (retSize > sizeof (SECURITY_DESCRIPTOR), "GetFileSecurityA returned size %ld\n", retSize);

    sdSize = retSize;
    sd = malloc(sdSize);

    /* Get security descriptor for real */
    retSize = -1;
    SetLastError(0xdeadbeef);
    rc = GetFileSecurityA (file, request, sd, sdSize, &retSize);
    ok (rc, "GetFileSecurityA "
        "was not expected to fail '%s': %ld\n", file, GetLastError());
    ok (retSize == sdSize,
        "GetFileSecurityA returned size %ld; expected %ld\n", retSize, sdSize);

    /* Use it to set security descriptor */
    SetLastError(0xdeadbeef);
    rc = SetFileSecurityA (file, request, sd);
    ok (rc, "SetFileSecurityA "
        "was not expected to fail '%s': %ld\n", file, GetLastError());

    free(sd);

    /* Repeat for the temporary directory ... */

    /* Get size needed */
    retSize = 0;
    SetLastError(0xdeadbeef);
    rc = GetFileSecurityA (path, request, NULL, 0, &retSize);
    ok (!rc, "GetFileSecurityA "
        "was expected to fail for '%s'\n", path);
    ok (GetLastError() == ERROR_INSUFFICIENT_BUFFER, "GetFileSecurityA "
        "returned %ld; expected ERROR_INSUFFICIENT_BUFFER\n", GetLastError());
    ok (retSize > sizeof (SECURITY_DESCRIPTOR), "GetFileSecurityA returned size %ld\n", retSize);

    sdSize = retSize;
    sd = malloc(sdSize);

    /* Get security descriptor for real */
    retSize = -1;
    SetLastError(0xdeadbeef);
    rc = GetFileSecurityA (path, request, sd, sdSize, &retSize);
    ok (rc, "GetFileSecurityA "
        "was not expected to fail '%s': %ld\n", path, GetLastError());
    ok (retSize == sdSize,
        "GetFileSecurityA returned size %ld; expected %ld\n", retSize, sdSize);

    /* Use it to set security descriptor */
    SetLastError(0xdeadbeef);
    rc = SetFileSecurityA (path, request, sd);
    ok (rc, "SetFileSecurityA "
        "was not expected to fail '%s': %ld\n", path, GetLastError());
    free(sd);

    /* Old test */
    strcpy (wintmpdir, "\\Should not exist");
    SetLastError(0xdeadbeef);
    rc = GetFileSecurityA (wintmpdir, OWNER_SECURITY_INFORMATION, NULL, 0, &sdSize);
    ok (!rc, "GetFileSecurityA should fail for not existing directories/files\n");
    ok (GetLastError() == ERROR_FILE_NOT_FOUND,
        "last error ERROR_FILE_NOT_FOUND expected, got %ld\n", GetLastError());

cleanup:
    /* Remove temporary file and directory */
    DeleteFileA(file);
    RemoveDirectoryA(path);

    /* Test file access permissions for a file with FILE_ATTRIBUTE_ARCHIVE */
    SetLastError(0xdeadbeef);
    rc = GetTempPathA(sizeof(wintmpdir), wintmpdir);
    ok(rc, "GetTempPath error %ld\n", GetLastError());

    SetLastError(0xdeadbeef);
    rc = GetTempFileNameA(wintmpdir, "tmp", 0, file);
    ok(rc, "GetTempFileName error %ld\n", GetLastError());

    rc = GetFileAttributesA(file);
    rc &= ~(FILE_ATTRIBUTE_NOT_CONTENT_INDEXED|FILE_ATTRIBUTE_COMPRESSED);
    ok(rc == FILE_ATTRIBUTE_ARCHIVE, "expected FILE_ATTRIBUTE_ARCHIVE got %#lx\n", rc);

    rc = GetFileSecurityA(file, OWNER_SECURITY_INFORMATION|GROUP_SECURITY_INFORMATION|DACL_SECURITY_INFORMATION,
                          NULL, 0, &sdSize);
    ok(!rc, "GetFileSecurity should fail\n");
    ok(GetLastError() == ERROR_INSUFFICIENT_BUFFER,
       "expected ERROR_INSUFFICIENT_BUFFER got %ld\n", GetLastError());
    ok(sdSize > sizeof(SECURITY_DESCRIPTOR), "got sd size %ld\n", sdSize);

    sd = malloc(sdSize);
    retSize = 0xdeadbeef;
    SetLastError(0xdeadbeef);
    rc = GetFileSecurityA(file, OWNER_SECURITY_INFORMATION|GROUP_SECURITY_INFORMATION|DACL_SECURITY_INFORMATION,
                          sd, sdSize, &retSize);
    ok(rc, "GetFileSecurity error %ld\n", GetLastError());
    ok(retSize == sdSize, "expected %ld, got %ld\n", sdSize, retSize);

    SetLastError(0xdeadbeef);
    rc = OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &token);
    ok(!rc, "OpenThreadToken should fail\n");
    ok(GetLastError() == ERROR_NO_TOKEN, "expected ERROR_NO_TOKEN, got %ld\n", GetLastError());

    SetLastError(0xdeadbeef);
    rc = ImpersonateSelf(SecurityIdentification);
    ok(rc, "ImpersonateSelf error %ld\n", GetLastError());

    SetLastError(0xdeadbeef);
    rc = OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &token);
    ok(rc, "OpenThreadToken error %ld\n", GetLastError());

    SetLastError(0xdeadbeef);
    rc = RevertToSelf();
    ok(rc, "RevertToSelf error %ld\n", GetLastError());

    priv_set_len = sizeof(priv_set);
    granted = 0xdeadbeef;
    status = 0xdeadbeef;
    SetLastError(0xdeadbeef);
    rc = AccessCheck(sd, token, FILE_READ_DATA, &mapping, &priv_set, &priv_set_len, &granted, &status);
    ok(rc, "AccessCheck error %ld\n", GetLastError());
    ok(status == 1, "expected 1, got %d\n", status);
    ok(granted == FILE_READ_DATA, "expected FILE_READ_DATA, got %#lx\n", granted);

    granted = 0xdeadbeef;
    status = 0xdeadbeef;
    SetLastError(0xdeadbeef);
    rc = AccessCheck(sd, token, FILE_WRITE_DATA, &mapping, &priv_set, &priv_set_len, &granted, &status);
    ok(rc, "AccessCheck error %ld\n", GetLastError());
    ok(status == 1, "expected 1, got %d\n", status);
    ok(granted == FILE_WRITE_DATA, "expected FILE_WRITE_DATA, got %#lx\n", granted);

    granted = 0xdeadbeef;
    status = 0xdeadbeef;
    SetLastError(0xdeadbeef);
    rc = AccessCheck(sd, token, FILE_EXECUTE, &mapping, &priv_set, &priv_set_len, &granted, &status);
    ok(rc, "AccessCheck error %ld\n", GetLastError());
    ok(status == 1, "expected 1, got %d\n", status);
    ok(granted == FILE_EXECUTE, "expected FILE_EXECUTE, got %#lx\n", granted);

    granted = 0xdeadbeef;
    status = 0xdeadbeef;
    SetLastError(0xdeadbeef);
    rc = AccessCheck(sd, token, DELETE, &mapping, &priv_set, &priv_set_len, &granted, &status);
    ok(rc, "AccessCheck error %ld\n", GetLastError());
    ok(status == 1, "expected 1, got %d\n", status);
    ok(granted == DELETE, "expected DELETE, got %#lx\n", granted);

    granted = 0xdeadbeef;
    status = 0xdeadbeef;
    SetLastError(0xdeadbeef);
    rc = AccessCheck(sd, token, FILE_DELETE_CHILD, &mapping, &priv_set, &priv_set_len, &granted, &status);
    ok(rc, "AccessCheck error %ld\n", GetLastError());
    ok(status == 1, "expected 1, got %d\n", status);
    ok(granted == FILE_DELETE_CHILD, "expected FILE_DELETE_CHILD, got %#lx\n", granted);

    granted = 0xdeadbeef;
    status = 0xdeadbeef;
    SetLastError(0xdeadbeef);
    rc = AccessCheck(sd, token, 0x1ff, &mapping, &priv_set, &priv_set_len, &granted, &status);
    ok(rc, "AccessCheck error %ld\n", GetLastError());
    ok(status == 1, "expected 1, got %d\n", status);
    ok(granted == 0x1ff, "expected 0x1ff, got %#lx\n", granted);

    granted = 0xdeadbeef;
    status = 0xdeadbeef;
    SetLastError(0xdeadbeef);
    rc = AccessCheck(sd, token, FILE_ALL_ACCESS, &mapping, &priv_set, &priv_set_len, &granted, &status);
    ok(rc, "AccessCheck error %ld\n", GetLastError());
    ok(status == 1, "expected 1, got %d\n", status);
    ok(granted == FILE_ALL_ACCESS, "expected FILE_ALL_ACCESS, got %#lx\n", granted);

    SetLastError(0xdeadbeef);
    rc = AccessCheck(sd, token, 0xffffffff, &mapping, &priv_set, &priv_set_len, &granted, &status);
    ok(!rc, "AccessCheck should fail\n");
    ok(GetLastError() == ERROR_GENERIC_NOT_MAPPED, "expected ERROR_GENERIC_NOT_MAPPED, got %ld\n", GetLastError());

    /* Test file access permissions for a file with FILE_ATTRIBUTE_READONLY */
    SetLastError(0xdeadbeef);
    fh = CreateFileA(file, FILE_READ_DATA, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_READONLY, 0);
    ok(fh != INVALID_HANDLE_VALUE, "CreateFile error %ld\n", GetLastError());
    retSize = 0xdeadbeef;
    SetLastError(0xdeadbeef);
    rc = WriteFile(fh, "1", 1, &retSize, NULL);
    ok(!rc, "WriteFile should fail\n");
    ok(GetLastError() == ERROR_ACCESS_DENIED, "expected ERROR_ACCESS_DENIED, got %ld\n", GetLastError());
    ok(retSize == 0, "expected 0, got %ld\n", retSize);
    CloseHandle(fh);

    rc = GetFileAttributesA(file);
    rc &= ~(FILE_ATTRIBUTE_NOT_CONTENT_INDEXED|FILE_ATTRIBUTE_COMPRESSED);
    todo_wine
    ok(rc == (FILE_ATTRIBUTE_ARCHIVE|FILE_ATTRIBUTE_READONLY),
       "expected FILE_ATTRIBUTE_ARCHIVE|FILE_ATTRIBUTE_READONLY got %#lx\n", rc);

    SetLastError(0xdeadbeef);
    rc = SetFileAttributesA(file, FILE_ATTRIBUTE_ARCHIVE);
    ok(rc, "SetFileAttributes error %ld\n", GetLastError());
    SetLastError(0xdeadbeef);
    rc = DeleteFileA(file);
    ok(rc, "DeleteFile error %ld\n", GetLastError());

    SetLastError(0xdeadbeef);
    fh = CreateFileA(file, FILE_READ_DATA, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_READONLY, 0);
    ok(fh != INVALID_HANDLE_VALUE, "CreateFile error %ld\n", GetLastError());
    retSize = 0xdeadbeef;
    SetLastError(0xdeadbeef);
    rc = WriteFile(fh, "1", 1, &retSize, NULL);
    ok(!rc, "WriteFile should fail\n");
    ok(GetLastError() == ERROR_ACCESS_DENIED, "expected ERROR_ACCESS_DENIED, got %ld\n", GetLastError());
    ok(retSize == 0, "expected 0, got %ld\n", retSize);
    CloseHandle(fh);

    rc = GetFileAttributesA(file);
    rc &= ~(FILE_ATTRIBUTE_NOT_CONTENT_INDEXED|FILE_ATTRIBUTE_COMPRESSED);
    ok(rc == (FILE_ATTRIBUTE_ARCHIVE|FILE_ATTRIBUTE_READONLY),
       "expected FILE_ATTRIBUTE_ARCHIVE|FILE_ATTRIBUTE_READONLY got %#lx\n", rc);

    retSize = 0xdeadbeef;
    SetLastError(0xdeadbeef);
    rc = GetFileSecurityA(file, OWNER_SECURITY_INFORMATION|GROUP_SECURITY_INFORMATION|DACL_SECURITY_INFORMATION,
                          sd, sdSize, &retSize);
    ok(rc, "GetFileSecurity error %ld\n", GetLastError());
    ok(retSize == sdSize, "expected %ld, got %ld\n", sdSize, retSize);

    priv_set_len = sizeof(priv_set);
    granted = 0xdeadbeef;
    status = 0xdeadbeef;
    SetLastError(0xdeadbeef);
    rc = AccessCheck(sd, token, FILE_READ_DATA, &mapping, &priv_set, &priv_set_len, &granted, &status);
    ok(rc, "AccessCheck error %ld\n", GetLastError());
    ok(status == 1, "expected 1, got %d\n", status);
    ok(granted == FILE_READ_DATA, "expected FILE_READ_DATA, got %#lx\n", granted);

    granted = 0xdeadbeef;
    status = 0xdeadbeef;
    SetLastError(0xdeadbeef);
    rc = AccessCheck(sd, token, FILE_WRITE_DATA, &mapping, &priv_set, &priv_set_len, &granted, &status);
    ok(rc, "AccessCheck error %ld\n", GetLastError());
todo_wine {
    ok(status == 1, "expected 1, got %d\n", status);
    ok(granted == FILE_WRITE_DATA, "expected FILE_WRITE_DATA, got %#lx\n", granted);
}
    granted = 0xdeadbeef;
    status = 0xdeadbeef;
    SetLastError(0xdeadbeef);
    rc = AccessCheck(sd, token, FILE_EXECUTE, &mapping, &priv_set, &priv_set_len, &granted, &status);
    ok(rc, "AccessCheck error %ld\n", GetLastError());
    ok(status == 1, "expected 1, got %d\n", status);
    ok(granted == FILE_EXECUTE, "expected FILE_EXECUTE, got %#lx\n", granted);

    granted = 0xdeadbeef;
    status = 0xdeadbeef;
    SetLastError(0xdeadbeef);
    rc = AccessCheck(sd, token, DELETE, &mapping, &priv_set, &priv_set_len, &granted, &status);
    ok(rc, "AccessCheck error %ld\n", GetLastError());
    ok(status == 1, "expected 1, got %d\n", status);
    ok(granted == DELETE, "expected DELETE, got %#lx\n", granted);

    granted = 0xdeadbeef;
    status = 0xdeadbeef;
    SetLastError(0xdeadbeef);
    rc = AccessCheck(sd, token, WRITE_OWNER, &mapping, &priv_set, &priv_set_len, &granted, &status);
    ok(rc, "AccessCheck error %ld\n", GetLastError());
    ok(status == 1, "expected 1, got %d\n", status);
    ok(granted == WRITE_OWNER, "expected WRITE_OWNER, got %#lx\n", granted);

    granted = 0xdeadbeef;
    status = 0xdeadbeef;
    SetLastError(0xdeadbeef);
    rc = AccessCheck(sd, token, SYNCHRONIZE, &mapping, &priv_set, &priv_set_len, &granted, &status);
    ok(rc, "AccessCheck error %ld\n", GetLastError());
    ok(status == 1, "expected 1, got %d\n", status);
    ok(granted == SYNCHRONIZE, "expected SYNCHRONIZE, got %#lx\n", granted);

    granted = 0xdeadbeef;
    status = 0xdeadbeef;
    SetLastError(0xdeadbeef);
    rc = AccessCheck(sd, token, FILE_DELETE_CHILD, &mapping, &priv_set, &priv_set_len, &granted, &status);
    ok(rc, "AccessCheck error %ld\n", GetLastError());
todo_wine {
    ok(status == 1, "expected 1, got %d\n", status);
    ok(granted == FILE_DELETE_CHILD, "expected FILE_DELETE_CHILD, got %#lx\n", granted);
}
    granted = 0xdeadbeef;
    status = 0xdeadbeef;
    SetLastError(0xdeadbeef);
    rc = AccessCheck(sd, token, 0x1ff, &mapping, &priv_set, &priv_set_len, &granted, &status);
    ok(rc, "AccessCheck error %ld\n", GetLastError());
todo_wine {
    ok(status == 1, "expected 1, got %d\n", status);
    ok(granted == 0x1ff, "expected 0x1ff, got %#lx\n", granted);
}
    granted = 0xdeadbeef;
    status = 0xdeadbeef;
    SetLastError(0xdeadbeef);
    rc = AccessCheck(sd, token, FILE_ALL_ACCESS, &mapping, &priv_set, &priv_set_len, &granted, &status);
    ok(rc, "AccessCheck error %ld\n", GetLastError());
todo_wine {
    ok(status == 1, "expected 1, got %d\n", status);
    ok(granted == FILE_ALL_ACCESS, "expected FILE_ALL_ACCESS, got %#lx\n", granted);
}
    SetLastError(0xdeadbeef);
    rc = DeleteFileA(file);
    ok(!rc, "DeleteFile should fail\n");
    ok(GetLastError() == ERROR_ACCESS_DENIED, "expected ERROR_ACCESS_DENIED, got %ld\n", GetLastError());
    SetLastError(0xdeadbeef);
    rc = SetFileAttributesA(file, FILE_ATTRIBUTE_ARCHIVE);
    ok(rc, "SetFileAttributes error %ld\n", GetLastError());
    SetLastError(0xdeadbeef);
    rc = DeleteFileA(file);
    ok(rc, "DeleteFile error %ld\n", GetLastError());

    CloseHandle(token);
    free(sd);
}

static void test_accesscheck_owner_rights(void)
{
    static const struct
    {
        const WCHAR *dacl;
        DWORD desired, granted;
    } tests[] =
    {
        {L"D:", MAXIMUM_ALLOWED, READ_CONTROL | WRITE_DAC},
        {L"D:", DELETE, 0},
        {L"D:(D;;0x60000;;;OW)", MAXIMUM_ALLOWED, 0},
        {L"D:(D;;0x20000;;;WD)", MAXIMUM_ALLOWED, READ_CONTROL | WRITE_DAC},
        {L"D:(D;;0x20000;;;WD)", READ_CONTROL, READ_CONTROL},
        {L"D:(D;;0x20000;;;OW)(A;;0x1;;;WD)", MAXIMUM_ALLOWED, 1},
        {L"D:(A;;0x20000;;;OW)", MAXIMUM_ALLOWED, READ_CONTROL},
        {L"D:(A;;0x20000;;;OW)", WRITE_DAC, 0},
        {L"D:(A;IO;0x20000;;;OW)", MAXIMUM_ALLOWED, READ_CONTROL | WRITE_DAC},
    };
    GENERIC_MAPPING mapping = {FILE_GENERIC_READ, FILE_GENERIC_WRITE, FILE_GENERIC_EXECUTE, FILE_ALL_ACCESS};
    BYTE user_buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    TOKEN_USER *user = (TOKEN_USER *)user_buffer;
    HANDLE primary, token;
    DWORD size, i;
    WCHAR sddl[256], *sid;
    BOOL ret;

    ret = OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE, &primary);
    ok(ret, "Failed to open token, error %lu.\n", GetLastError());
    if (!ret) return;
    ret = DuplicateToken(primary, SecurityIdentification, &token);
    CloseHandle(primary);
    ok(ret, "Failed to duplicate token, error %lu.\n", GetLastError());
    if (!ret) return;

    ret = GetTokenInformation(token, TokenUser, user_buffer, sizeof(user_buffer), &size) &&
          ConvertSidToStringSidW(user->User.Sid, &sid);
    ok(ret, "Failed to get token SID, error %lu.\n", GetLastError());
    if (ret)
    {
        for (i = 0; i < ARRAY_SIZE(tests); ++i)
        {
            PRIVILEGE_SET privileges;
            PSECURITY_DESCRIPTOR sd;
            DWORD granted;
            BOOL allowed;

            swprintf(sddl, ARRAY_SIZE(sddl), L"O:%lsG:BU%ls", sid, tests[i].dacl);
            ret = ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &sd, NULL);
            ok(ret, "Test %lu: failed to create security descriptor, error %lu.\n", i, GetLastError());
            if (!ret) continue;
            size = sizeof(privileges);
            ret = AccessCheck(sd, token, tests[i].desired, &mapping, &privileges, &size, &granted, &allowed);
            ok(ret, "Test %lu: AccessCheck failed, error %lu.\n", i, GetLastError());
            if (ret)
                ok(allowed == !!tests[i].granted && granted == tests[i].granted,
                   "Test %lu: got allowed %d and access %#lx, expected access %#lx.\n",
                   i, allowed, granted, tests[i].granted);
            LocalFree(sd);
        }
        LocalFree(sid);
    }
    CloseHandle(token);
}

/* a mandatory label that is inherit-only is for children: it does not label the object itself (B158) */
static void test_accesscheck_inherit_only_label(void)
{
    /* measured on Windows with a Low token: below a no-write-up label only read and execute remain; an object without
     * a label counts as Medium no-write-up; an inherit-only label is not the object's */
    static const struct
    {
        const WCHAR *sddl;
        DWORD granted;
        BOOL todo;
    } tests[] =
    {
        /* Wine has no default Medium label for an unlabelled object */
        {L"O:BAG:BAD:(A;;FA;;;WD)", FILE_GENERIC_READ | FILE_GENERIC_EXECUTE, TRUE},
        /* the label refuses FILE_DELETE_CHILD too: it is no read or execute right (test_label_policy) */
        {L"O:BAG:BAD:(A;;FA;;;WD)S:(ML;;NW;;;HI)", FILE_GENERIC_READ | FILE_GENERIC_EXECUTE, FALSE},
        {L"O:BAG:BAD:(A;;FA;;;WD)S:(ML;;NW;;;LW)", FILE_ALL_ACCESS, FALSE},
        /* the High label is inherit-only: the object's label is the Low one */
        {L"O:BAG:BAD:(A;;FA;;;WD)S:(ML;;NW;;;LW)(ML;OICIIO;NW;;;HI)", FILE_ALL_ACCESS, FALSE},
    };
    GENERIC_MAPPING mapping = {FILE_GENERIC_READ, FILE_GENERIC_WRITE, FILE_GENERIC_EXECUTE, FILE_ALL_ACCESS};
    SID_IDENTIFIER_AUTHORITY authority = {SECURITY_MANDATORY_LABEL_AUTHORITY};
    TOKEN_MANDATORY_LABEL label = {{0}};
    HANDLE primary, token;
    PSID low = NULL;
    DWORD size, i;
    BOOL ret;

    ret = OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE, &primary);
    ok(ret, "Failed to open token, error %lu.\n", GetLastError());
    if (!ret) return;
    ret = DuplicateTokenEx(primary, TOKEN_QUERY | TOKEN_ADJUST_DEFAULT, NULL, SecurityIdentification,
                           TokenImpersonation, &token);
    CloseHandle(primary);
    ok(ret, "Failed to duplicate token, error %lu.\n", GetLastError());
    if (!ret) return;
    AllocateAndInitializeSid(&authority, 1, SECURITY_MANDATORY_LOW_RID, 0, 0, 0, 0, 0, 0, 0, &low);
    label.Label.Attributes = SE_GROUP_INTEGRITY;
    label.Label.Sid = low;
    ret = SetTokenInformation(token, TokenIntegrityLevel, &label, sizeof(label) + GetLengthSid(low));
    ok(ret, "Failed to set the integrity level, error %lu.\n", GetLastError());

    for (i = 0; ret && i < ARRAY_SIZE(tests); ++i)
    {
        PRIVILEGE_SET privileges;
        PSECURITY_DESCRIPTOR sd;
        DWORD granted;
        BOOL allowed, res;

        res = ConvertStringSecurityDescriptorToSecurityDescriptorW(tests[i].sddl, SDDL_REVISION_1, &sd, NULL);
        ok(res, "Test %lu: failed to create security descriptor, error %lu.\n", i, GetLastError());
        if (!res) continue;
        size = sizeof(privileges);
        res = AccessCheck(sd, token, MAXIMUM_ALLOWED, &mapping, &privileges, &size, &granted, &allowed);
        ok(res, "Test %lu: AccessCheck failed, error %lu.\n", i, GetLastError());
        if (res)
            todo_wine_if(tests[i].todo)
            ok(allowed && granted == tests[i].granted, "Test %lu: got allowed %d and access %#lx, expected %#lx.\n",
               i, allowed, granted, tests[i].granted);
        LocalFree(sd);
    }
    FreeSid(low);
    CloseHandle(token);
}

/* what a label lets through to a token below it (Windows 11, measured): its type's read rights unless "no read up", those
 * execute rights that are no read right and SYNCHRONIZE (also where the execute rights lack it) unless "no execute up";
 * nothing else: rights only in write never, whether "no write up" is set or not (a right in read and write counts as read) */
static DWORD label_allows(DWORD bits, const GENERIC_MAPPING *mapping)
{
    DWORD allowed = 0;

    if (!(bits & SYSTEM_MANDATORY_LABEL_NO_READ_UP)) allowed |= mapping->GenericRead;
    if (!(bits & SYSTEM_MANDATORY_LABEL_NO_EXECUTE_UP))
        allowed |= (mapping->GenericExecute | SYNCHRONIZE) & ~(mapping->GenericRead & ~SYNCHRONIZE);
    return allowed;
}

/* each bit of a label's policy, in AccessCheck and on an open */
static void test_label_policy(void)
{
    /* the types' mappings as NtQueryObject reports them on Windows 11, and one with a right (4) in read and in write */
    static GENERIC_MAPPING maps[] =
    {
        {FILE_GENERIC_READ, FILE_GENERIC_WRITE, FILE_GENERIC_EXECUTE, FILE_ALL_ACCESS},
        {STANDARD_RIGHTS_READ | EVENT_QUERY_STATE, STANDARD_RIGHTS_WRITE | EVENT_MODIFY_STATE,
         STANDARD_RIGHTS_EXECUTE | SYNCHRONIZE, EVENT_ALL_ACCESS},
        {0x020410, 0x020bea, 0x121001, 0x1fffff},
        {0x020048, 0x020437, 0x121800, 0x1fffff},
        {0x020019, 0x020006, 0x020039, 0x0f003f},
        {0x020005, 0x020006, 0x120000, 0x1f0007},
    };
    static const char *map_names[] = {"file", "event", "process", "thread", "key", "custom"};
    static const struct
    {
        const WCHAR *policy;
        DWORD bits;
        DWORD max[6];  /* AccessCheck's MAXIMUM_ALLOWED on Windows 11 under a DACL granting 0x1fffff, per mapping */
    }
    policies[] =
    {
        {L"NW", SYSTEM_MANDATORY_LABEL_NO_WRITE_UP, {0x1200a9, 0x120001, 0x121411, 0x121848, 0x120039, 0x120005}},
        {L"NR", SYSTEM_MANDATORY_LABEL_NO_READ_UP, {0x100020, 0x100000, 0x101001, 0x101800, 0x100020, 0x100000}},
        {L"NX", SYSTEM_MANDATORY_LABEL_NO_EXECUTE_UP, {0x120089, 0x020001, 0x020410, 0x020048, 0x020019, 0x020005}},
        {L"NWNR", SYSTEM_MANDATORY_LABEL_NO_WRITE_UP | SYSTEM_MANDATORY_LABEL_NO_READ_UP,
         {0x100020, 0x100000, 0x101001, 0x101800, 0x100020, 0x100000}},
        {L"NRNX", SYSTEM_MANDATORY_LABEL_NO_READ_UP | SYSTEM_MANDATORY_LABEL_NO_EXECUTE_UP, {0}},
        {L"NWNRNX", SYSTEM_MANDATORY_LABEL_NO_WRITE_UP | SYSTEM_MANDATORY_LABEL_NO_READ_UP |
                    SYSTEM_MANDATORY_LABEL_NO_EXECUTE_UP, {0}},
    };
    static const DWORD file_rights[] =
    {
        FILE_READ_DATA, FILE_READ_ATTRIBUTES, READ_CONTROL, FILE_WRITE_DATA, WRITE_DAC, DELETE, FILE_DELETE_CHILD,
        FILE_EXECUTE, SYNCHRONIZE,
    },
    event_rights[] =
    {
        EVENT_QUERY_STATE, READ_CONTROL, EVENT_MODIFY_STATE, WRITE_DAC, SYNCHRONIZE,
    };
    GENERIC_MAPPING mapping = {FILE_GENERIC_READ, FILE_GENERIC_WRITE, FILE_GENERIC_EXECUTE, FILE_ALL_ACCESS};
    GENERIC_MAPPING event_mapping = {STANDARD_RIGHTS_READ | EVENT_QUERY_STATE, STANDARD_RIGHTS_WRITE | EVENT_MODIFY_STATE,
                                     STANDARD_RIGHTS_EXECUTE | SYNCHRONIZE, EVENT_ALL_ACCESS};
    SID_IDENTIFIER_AUTHORITY authority = {SECURITY_MANDATORY_LABEL_AUTHORITY};
    TOKEN_MANDATORY_LABEL label = {{0}};
    HANDLE primary, token, imp;
    PSID low = NULL;
    WCHAR sddl[128], name[64];
    DWORD i, j;
    BOOL ret;

    ret = OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE, &primary);
    ok(ret, "Failed to open token, error %lu.\n", GetLastError());
    if (!ret) return;
    ret = DuplicateTokenEx(primary, TOKEN_QUERY | TOKEN_ADJUST_DEFAULT, NULL, SecurityIdentification,
                           TokenImpersonation, &token);
    ok(ret, "Failed to duplicate token, error %lu.\n", GetLastError());
    ret = ret && DuplicateTokenEx(primary, TOKEN_QUERY | TOKEN_ADJUST_DEFAULT | TOKEN_IMPERSONATE, NULL,
                                  SecurityImpersonation, TokenImpersonation, &imp);
    ok(ret, "Failed to duplicate token, error %lu.\n", GetLastError());
    CloseHandle(primary);
    if (!ret) return;
    AllocateAndInitializeSid(&authority, 1, SECURITY_MANDATORY_LOW_RID, 0, 0, 0, 0, 0, 0, 0, &low);
    label.Label.Attributes = SE_GROUP_INTEGRITY;
    label.Label.Sid = low;
    ret = SetTokenInformation(token, TokenIntegrityLevel, &label, sizeof(label) + GetLengthSid(low)) &&
          SetTokenInformation(imp, TokenIntegrityLevel, &label, sizeof(label) + GetLengthSid(low));
    ok(ret, "Failed to set the integrity level, error %lu.\n", GetLastError());

    for (i = 0; ret && i < ARRAY_SIZE(policies); ++i)
    {
        PRIVILEGE_SET privileges;
        SECURITY_ATTRIBUTES sa = {sizeof(sa), NULL, FALSE};
        HANDLE event, opened;
        DWORD granted, size;
        BOOL allowed, res;

        /* AccessCheck maps no generic right in an ACE: every standard and specific right, not GA */
        swprintf(sddl, ARRAY_SIZE(sddl), L"O:BAG:BAD:(A;;0x1fffff;;;WD)S:(ML;;%s;;;ME)", policies[i].policy);
        res = ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &sa.lpSecurityDescriptor, NULL);
        ok(res, "%s: failed to create security descriptor, error %lu.\n", debugstr_w(policies[i].policy), GetLastError());
        if (!res) continue;

        /* AccessCheck, as NtAccessCheck */
        for (j = 0; j < ARRAY_SIZE(file_rights); ++j)
        {
            BOOL expect = !(file_rights[j] & ~label_allows(policies[i].bits, &mapping));

            size = sizeof(privileges);
            res = AccessCheck(sa.lpSecurityDescriptor, token, file_rights[j], &mapping, &privileges, &size,
                              &granted, &allowed);
            ok(res, "%s %#lx: AccessCheck failed, error %lu.\n", debugstr_w(policies[i].policy),
               file_rights[j], GetLastError());
            ok(res && allowed == expect, "%s %#lx: AccessCheck allowed %d, expected %d.\n",
               debugstr_w(policies[i].policy), file_rights[j], allowed, expect);
        }
        /* the maximum per type: the label refuses also what the DACL grants beyond the type's all */
        for (j = 0; j < ARRAY_SIZE(maps); ++j)
        {
            size = sizeof(privileges);
            granted = 0xdeadbeef;
            res = AccessCheck(sa.lpSecurityDescriptor, token, MAXIMUM_ALLOWED, &maps[j], &privileges, &size, &granted,
                              &allowed);
            ok(res && granted == (allowed ? policies[i].max[j] : 0) && allowed == !!policies[i].max[j],
               "%s: %s maximum %#lx (allowed %d), expected %#lx.\n", debugstr_w(policies[i].policy), map_names[j],
               granted, allowed, policies[i].max[j]);
            ok(policies[i].max[j] == label_allows(policies[i].bits, &maps[j]), "%s: %s: the rule gives %#lx.\n",
               debugstr_w(policies[i].policy), map_names[j], label_allows(policies[i].bits, &maps[j]));
        }

        /* the open of an object, by the thread's (Low) impersonation token; the creator's own owner (an unelevated one may
         * not set BA) */
        LocalFree(sa.lpSecurityDescriptor);
        swprintf(sddl, ARRAY_SIZE(sddl), L"D:(A;;GA;;;WD)S:(ML;;%s;;;ME)", policies[i].policy);
        res = ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &sa.lpSecurityDescriptor, NULL);
        ok(res, "%s: failed to create security descriptor, error %lu.\n", debugstr_w(policies[i].policy), GetLastError());
        if (!res) continue;
        swprintf(name, ARRAY_SIZE(name), L"wine_test_label_policy_%lu_%lu", GetCurrentProcessId(), i);
        event = CreateEventW(&sa, TRUE, FALSE, name);
        ok(event != NULL, "%s: CreateEvent failed, error %lu.\n", debugstr_w(policies[i].policy), GetLastError());
        for (j = 0; event && j < ARRAY_SIZE(event_rights); ++j)
        {
            BOOL expect = !(event_rights[j] & ~label_allows(policies[i].bits, &event_mapping));
            DWORD error;

            res = SetThreadToken(NULL, imp);
            ok(res, "SetThreadToken failed, error %lu.\n", GetLastError());
            SetLastError(0xdeadbeef);
            opened = OpenEventW(event_rights[j], FALSE, name);
            error = GetLastError();
            RevertToSelf();
            ok(!opened == !expect, "%s %#lx: OpenEvent gave %p, error %lu, expected %s.\n",
               debugstr_w(policies[i].policy), event_rights[j], opened, error, expect ? "a handle" : "none");
            if (!opened) ok(error == ERROR_ACCESS_DENIED, "%s %#lx: got error %lu.\n",
                            debugstr_w(policies[i].policy), event_rights[j], error);
            else CloseHandle(opened);
        }
        if (event) CloseHandle(event);
        LocalFree(sa.lpSecurityDescriptor);
    }
    /* a label at the token's own level refuses nothing: the maximum is what the DACL grants, also beyond the mapping's
     * GenericAll (so the event maxima above are the label's own doing) */
    if (ret)
    {
        PRIVILEGE_SET privileges;
        PSECURITY_DESCRIPTOR sd;
        DWORD granted, size = sizeof(privileges);
        BOOL allowed, res;

        res = ConvertStringSecurityDescriptorToSecurityDescriptorW(L"O:BAG:BAD:(A;;FA;;;WD)S:(ML;;NW;;;LW)", SDDL_REVISION_1,
                                                                   &sd, NULL);
        ok(res, "failed to create security descriptor, error %lu.\n", GetLastError());
        if (res)
        {
            res = AccessCheck(sd, token, MAXIMUM_ALLOWED, &event_mapping, &privileges, &size, &granted, &allowed);
            ok(res && allowed && granted == FILE_ALL_ACCESS, "own level: event maximum %#lx, allowed %d.\n", granted, allowed);
            size = sizeof(privileges);
            res = AccessCheck(sd, token, MAXIMUM_ALLOWED, &mapping, &privileges, &size, &granted, &allowed);
            ok(res && allowed && granted == FILE_ALL_ACCESS, "own level: file maximum %#lx, allowed %d.\n", granted, allowed);
            LocalFree(sd);
        }
    }
    FreeSid(low);
    CloseHandle(imp);
    CloseHandle(token);
}

/* the Low child of test_label_process: what it gets on its parent and the parent's thread is the label's whitelist */
static void test_label_process_child(DWORD pid, DWORD tid, DWORD policy)
{
    static GENERIC_MAPPING process_map = {0x020410, 0x020bea, 0x121001, 0x1fffff},
                           thread_map = {0x020048, 0x020437, 0x121800, 0x1fffff};
    static const DWORD process_rights[] =
    {
        PROCESS_TERMINATE, PROCESS_QUERY_LIMITED_INFORMATION, PROCESS_QUERY_INFORMATION, PROCESS_VM_READ, SYNCHRONIZE,
        READ_CONTROL, PROCESS_DUP_HANDLE, PROCESS_VM_WRITE, PROCESS_SUSPEND_RESUME,
    },
    thread_rights[] =
    {
        THREAD_TERMINATE, THREAD_QUERY_LIMITED_INFORMATION, THREAD_QUERY_INFORMATION, THREAD_GET_CONTEXT, SYNCHRONIZE,
        THREAD_SUSPEND_RESUME, THREAD_RESUME,
    };
    OBJECT_BASIC_INFORMATION info;
    DWORD i, allows;
    HANDLE handle;

    allows = label_allows(policy, &process_map);
    for (i = 0; i < ARRAY_SIZE(process_rights); i++)
    {
        BOOL expect = !(process_rights[i] & ~allows);
        handle = OpenProcess(process_rights[i], FALSE, pid);
        ok(!handle == !expect, "process %#lx: got %p (error %lu), expected %s.\n", process_rights[i], handle,
           GetLastError(), expect ? "a handle" : "none");
        if (handle) CloseHandle(handle);
    }
    handle = OpenProcess(MAXIMUM_ALLOWED, FALSE, pid);
    ok(handle != NULL, "process maximum: error %lu.\n", GetLastError());
    if (handle && !NtQueryObject(handle, ObjectBasicInformation, &info, sizeof(info), NULL))
        ok(info.GrantedAccess == allows, "process maximum %#lx, expected %#lx.\n", info.GrantedAccess, allows);
    if (handle) CloseHandle(handle);

    allows = label_allows(policy, &thread_map);
    for (i = 0; i < ARRAY_SIZE(thread_rights); i++)
    {
        BOOL expect = !(thread_rights[i] & ~allows);
        handle = OpenThread(thread_rights[i], FALSE, tid);
        ok(!handle == !expect, "thread %#lx: got %p (error %lu), expected %s.\n", thread_rights[i], handle,
           GetLastError(), expect ? "a handle" : "none");
        if (handle) CloseHandle(handle);
    }
    handle = OpenThread(MAXIMUM_ALLOWED, FALSE, tid);
    ok(handle != NULL, "thread maximum: error %lu.\n", GetLastError());
    if (handle && !NtQueryObject(handle, ObjectBasicInformation, &info, sizeof(info), NULL))
        ok(info.GrantedAccess == allows, "thread maximum %#lx, expected %#lx.\n", info.GrantedAccess, allows);
    if (handle) CloseHandle(handle);
}

/* a Low process on its Medium (or higher) parent: the label of the parent's process object decides (Windows 11: a Low child
 * gets PROCESS_TERMINATE, QUERY_LIMITED and SYNCHRONIZE). Wine gives processes a label only while elevation is enforced */
static void test_label_process(void)
{
    SID_IDENTIFIER_AUTHORITY authority = {SECURITY_MANDATORY_LABEL_AUTHORITY};
    TOKEN_MANDATORY_LABEL label = {{0}};
    STARTUPINFOA si = {sizeof(si)};
    PROCESS_INFORMATION pi;
    SYSTEM_MANDATORY_LABEL_ACE *ace;
    PSECURITY_DESCRIPTOR sd;
    HANDLE primary, token;
    BOOL present, defaulted, ret;
    char cmdline[MAX_PATH + 64];
    DWORD size = 0, policy;
    PACL sacl;
    PSID low;

    GetKernelObjectSecurity(GetCurrentProcess(), LABEL_SECURITY_INFORMATION, NULL, 0, &size);
    sd = HeapAlloc(GetProcessHeap(), 0, size ? size : 1);
    ret = GetKernelObjectSecurity(GetCurrentProcess(), LABEL_SECURITY_INFORMATION, sd, size, &size);
    ok(ret, "GetKernelObjectSecurity failed, error %lu.\n", GetLastError());
    sacl = NULL;
    if (ret) GetSecurityDescriptorSacl(sd, &present, &sacl, &defaulted);
    if (!sacl || !sacl->AceCount || !GetAce(sacl, 0, (void **)&ace) || ace->Header.AceType != SYSTEM_MANDATORY_LABEL_ACE_TYPE)
    {
        skip("the process has no label (Wine: elevation not enforced), skipping the two-process case.\n");
        HeapFree(GetProcessHeap(), 0, sd);
        return;
    }
    policy = ace->Mask;
    HeapFree(GetProcessHeap(), 0, sd);

    ret = OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ADJUST_DEFAULT | TOKEN_ASSIGN_PRIMARY,
                           &primary);
    ok(ret, "OpenProcessToken failed, error %lu.\n", GetLastError());
    if (!ret) return;
    ret = DuplicateTokenEx(primary, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenPrimary, &token);
    CloseHandle(primary);
    ok(ret, "DuplicateTokenEx failed, error %lu.\n", GetLastError());
    if (!ret) return;
    AllocateAndInitializeSid(&authority, 1, SECURITY_MANDATORY_LOW_RID, 0, 0, 0, 0, 0, 0, 0, &low);
    label.Label.Attributes = SE_GROUP_INTEGRITY;
    label.Label.Sid = low;
    ret = SetTokenInformation(token, TokenIntegrityLevel, &label, sizeof(label) + GetLengthSid(low));
    ok(ret, "SetTokenInformation failed, error %lu.\n", GetLastError());
    FreeSid(low);
    sprintf(cmdline, "%s security label_child %lu %lu %lu", myARGV[0], GetCurrentProcessId(), GetCurrentThreadId(), policy);
    ret = ret && CreateProcessAsUserA(token, NULL, cmdline, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi);
    ok(ret, "CreateProcessAsUser failed, error %lu.\n", GetLastError());
    CloseHandle(token);
    if (!ret) return;
    wait_child_process(&pi);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}

static void test_AccessCheck(void)
{
    PSID EveryoneSid = NULL, AdminSid = NULL, UsersSid = NULL;
    PACL Acl = NULL;
    SECURITY_DESCRIPTOR *SecurityDescriptor = NULL;
    SID_IDENTIFIER_AUTHORITY SIDAuthWorld = { SECURITY_WORLD_SID_AUTHORITY };
    SID_IDENTIFIER_AUTHORITY SIDAuthNT = { SECURITY_NT_AUTHORITY };
    GENERIC_MAPPING Mapping = { KEY_READ, KEY_WRITE, KEY_EXECUTE, KEY_ALL_ACCESS };
    ACCESS_MASK Access;
    BOOL AccessStatus;
    HANDLE Token;
    HANDLE ProcessToken;
    BOOL ret;
    DWORD PrivSetLen;
    PRIVILEGE_SET *PrivSet;
    BOOL res;
    HMODULE NtDllModule;
    BOOLEAN Enabled;
    DWORD err;
    NTSTATUS ntret, ntAccessStatus;

    NtDllModule = GetModuleHandleA("ntdll.dll");
    if (!NtDllModule)
    {
        skip("not running on NT, skipping test\n");
        return;
    }
    pRtlAdjustPrivilege = (void *)GetProcAddress(NtDllModule, "RtlAdjustPrivilege");
    if (!pRtlAdjustPrivilege)
    {
        win_skip("missing RtlAdjustPrivilege, skipping test\n");
        return;
    }

    Acl = malloc(256);
    res = InitializeAcl(Acl, 256, ACL_REVISION);
    if(!res && GetLastError() == ERROR_CALL_NOT_IMPLEMENTED)
    {
        skip("ACLs not implemented - skipping tests\n");
        free(Acl);
        return;
    }
    ok(res, "InitializeAcl failed with error %ld\n", GetLastError());

    res = AllocateAndInitializeSid( &SIDAuthWorld, 1, SECURITY_WORLD_RID, 0, 0, 0, 0, 0, 0, 0, &EveryoneSid);
    ok(res, "AllocateAndInitializeSid failed with error %ld\n", GetLastError());

    res = AllocateAndInitializeSid( &SIDAuthNT, 2, SECURITY_BUILTIN_DOMAIN_RID,
        DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &AdminSid);
    ok(res, "AllocateAndInitializeSid failed with error %ld\n", GetLastError());

    res = AllocateAndInitializeSid( &SIDAuthNT, 2, SECURITY_BUILTIN_DOMAIN_RID,
        DOMAIN_ALIAS_RID_USERS, 0, 0, 0, 0, 0, 0, &UsersSid);
    ok(res, "AllocateAndInitializeSid failed with error %ld\n", GetLastError());

    SecurityDescriptor = malloc(SECURITY_DESCRIPTOR_MIN_LENGTH);

    res = InitializeSecurityDescriptor(SecurityDescriptor, SECURITY_DESCRIPTOR_REVISION);
    ok(res, "InitializeSecurityDescriptor failed with error %ld\n", GetLastError());

    res = SetSecurityDescriptorDacl(SecurityDescriptor, TRUE, Acl, FALSE);
    ok(res, "SetSecurityDescriptorDacl failed with error %ld\n", GetLastError());

    PrivSetLen = FIELD_OFFSET(PRIVILEGE_SET, Privilege[16]);
    PrivSet = calloc(1, PrivSetLen);
    PrivSet->PrivilegeCount = 16;

    res = OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE|TOKEN_QUERY, &ProcessToken);
    ok(res, "OpenProcessToken failed with error %ld\n", GetLastError());

    pRtlAdjustPrivilege(SE_SECURITY_PRIVILEGE, FALSE, TRUE, &Enabled);

    res = DuplicateToken(ProcessToken, SecurityImpersonation, &Token);
    ok(res, "DuplicateToken failed with error %ld\n", GetLastError());

    /* SD without owner/group */
    SetLastError(0xdeadbeef);
    Access = AccessStatus = 0x1abe11ed;
    ret = AccessCheck(SecurityDescriptor, Token, KEY_QUERY_VALUE, &Mapping,
                      PrivSet, &PrivSetLen, &Access, &AccessStatus);
    err = GetLastError();
    ok(!ret && err == ERROR_INVALID_SECURITY_DESCR, "AccessCheck should have "
       "failed with ERROR_INVALID_SECURITY_DESCR, instead of %ld\n", err);
    ok(Access == 0x1abe11ed && AccessStatus == 0x1abe11ed,
       "Access and/or AccessStatus were changed!\n");

    /* Set owner and group */
    res = SetSecurityDescriptorOwner(SecurityDescriptor, AdminSid, FALSE);
    ok(res, "SetSecurityDescriptorOwner failed with error %ld\n", GetLastError());
    res = SetSecurityDescriptorGroup(SecurityDescriptor, UsersSid, TRUE);
    ok(res, "SetSecurityDescriptorGroup failed with error %ld\n", GetLastError());

    /* Generic access mask */
    SetLastError(0xdeadbeef);
    Access = AccessStatus = 0x1abe11ed;
    ret = AccessCheck(SecurityDescriptor, Token, GENERIC_READ, &Mapping,
                      PrivSet, &PrivSetLen, &Access, &AccessStatus);
    err = GetLastError();
    ok(!ret && err == ERROR_GENERIC_NOT_MAPPED, "AccessCheck should have failed "
       "with ERROR_GENERIC_NOT_MAPPED, instead of %ld\n", err);
    ok(Access == 0x1abe11ed && AccessStatus == 0x1abe11ed,
       "Access and/or AccessStatus were changed!\n");

    /* Generic access mask - no privilegeset buffer */
    SetLastError(0xdeadbeef);
    Access = AccessStatus = 0x1abe11ed;
    ret = AccessCheck(SecurityDescriptor, Token, GENERIC_READ, &Mapping,
                      NULL, &PrivSetLen, &Access, &AccessStatus);
    err = GetLastError();
    ok(!ret && err == ERROR_NOACCESS, "AccessCheck should have failed "
       "with ERROR_NOACCESS, instead of %ld\n", err);
    ok(Access == 0x1abe11ed && AccessStatus == 0x1abe11ed,
       "Access and/or AccessStatus were changed!\n");

    /* Generic access mask - no returnlength */
    SetLastError(0xdeadbeef);
    Access = AccessStatus = 0x1abe11ed;
    ret = AccessCheck(SecurityDescriptor, Token, GENERIC_READ, &Mapping,
                      PrivSet, NULL, &Access, &AccessStatus);
    err = GetLastError();
    ok(!ret && err == ERROR_NOACCESS, "AccessCheck should have failed "
       "with ERROR_NOACCESS, instead of %ld\n", err);
    ok(Access == 0x1abe11ed && AccessStatus == 0x1abe11ed,
       "Access and/or AccessStatus were changed!\n");

    /* Generic access mask - no privilegeset buffer, no returnlength */
    SetLastError(0xdeadbeef);
    Access = AccessStatus = 0x1abe11ed;
    ret = AccessCheck(SecurityDescriptor, Token, GENERIC_READ, &Mapping,
                      NULL, NULL, &Access, &AccessStatus);
    err = GetLastError();
    ok(!ret && err == ERROR_NOACCESS, "AccessCheck should have failed "
       "with ERROR_NOACCESS, instead of %ld\n", err);
    ok(Access == 0x1abe11ed && AccessStatus == 0x1abe11ed,
       "Access and/or AccessStatus were changed!\n");

    /* sd with no dacl present */
    Access = AccessStatus = 0x1abe11ed;
    ret = SetSecurityDescriptorDacl(SecurityDescriptor, FALSE, NULL, FALSE);
    ok(ret, "SetSecurityDescriptorDacl failed with error %ld\n", GetLastError());
    ret = AccessCheck(SecurityDescriptor, Token, KEY_READ, &Mapping,
                      PrivSet, &PrivSetLen, &Access, &AccessStatus);
    ok(ret, "AccessCheck failed with error %ld\n", GetLastError());
    ok(AccessStatus && (Access == KEY_READ),
        "AccessCheck failed to grant access with error %ld\n",
        GetLastError());

    /* sd with no dacl present - no privilegeset buffer */
    SetLastError(0xdeadbeef);
    Access = AccessStatus = 0x1abe11ed;
    ret = AccessCheck(SecurityDescriptor, Token, GENERIC_READ, &Mapping,
                      NULL, &PrivSetLen, &Access, &AccessStatus);
    err = GetLastError();
    ok(!ret && err == ERROR_NOACCESS, "AccessCheck should have failed "
       "with ERROR_NOACCESS, instead of %ld\n", err);
    ok(Access == 0x1abe11ed && AccessStatus == 0x1abe11ed,
       "Access and/or AccessStatus were changed!\n");

    if(pNtAccessCheck)
    {
       DWORD ntPrivSetLen = sizeof(PRIVILEGE_SET);

       /* Generic access mask - no privilegeset buffer */
       SetLastError(0xdeadbeef);
       Access = ntAccessStatus = 0x1abe11ed;
       ntret = pNtAccessCheck(SecurityDescriptor, Token, GENERIC_READ, &Mapping,
                              NULL, &ntPrivSetLen, &Access, &ntAccessStatus);
       err = GetLastError();
       ok(ntret == STATUS_ACCESS_VIOLATION,
          "NtAccessCheck should have failed with STATUS_ACCESS_VIOLATION, got %lx\n", ntret);
       ok(err == 0xdeadbeef,
          "NtAccessCheck shouldn't set last error, got %ld\n", err);
       ok(Access == 0x1abe11ed && ntAccessStatus == 0x1abe11ed,
          "Access and/or AccessStatus were changed!\n");
       ok(ntPrivSetLen == sizeof(PRIVILEGE_SET), "PrivSetLen returns %ld\n", ntPrivSetLen);

      /* Generic access mask - no returnlength */
      SetLastError(0xdeadbeef);
      Access = ntAccessStatus = 0x1abe11ed;
      ntret = pNtAccessCheck(SecurityDescriptor, Token, GENERIC_READ, &Mapping,
                             PrivSet, NULL, &Access, &ntAccessStatus);
      err = GetLastError();
      ok(ntret == STATUS_ACCESS_VIOLATION,
         "NtAccessCheck should have failed with STATUS_ACCESS_VIOLATION, got %lx\n", ntret);
      ok(err == 0xdeadbeef,
         "NtAccessCheck shouldn't set last error, got %ld\n", err);
      ok(Access == 0x1abe11ed && ntAccessStatus == 0x1abe11ed,
         "Access and/or AccessStatus were changed!\n");

      /* Generic access mask - no privilegeset buffer, no returnlength */
      SetLastError(0xdeadbeef);
      Access = ntAccessStatus = 0x1abe11ed;
      ntret = pNtAccessCheck(SecurityDescriptor, Token, GENERIC_READ, &Mapping,
                             NULL, NULL, &Access, &ntAccessStatus);
      err = GetLastError();
      ok(ntret == STATUS_ACCESS_VIOLATION,
         "NtAccessCheck should have failed with STATUS_ACCESS_VIOLATION, got %lx\n", ntret);
      ok(err == 0xdeadbeef,
         "NtAccessCheck shouldn't set last error, got %ld\n", err);
      ok(Access == 0x1abe11ed && ntAccessStatus == 0x1abe11ed,
         "Access and/or AccessStatus were changed!\n");

      /* Generic access mask - zero returnlength */
      SetLastError(0xdeadbeef);
      Access = ntAccessStatus = 0x1abe11ed;
      ntPrivSetLen = 0;
      ntret = pNtAccessCheck(SecurityDescriptor, Token, GENERIC_READ, &Mapping,
                             PrivSet, &ntPrivSetLen, &Access, &ntAccessStatus);
      err = GetLastError();
      ok(ntret == STATUS_GENERIC_NOT_MAPPED,
         "NtAccessCheck should have failed with STATUS_GENERIC_NOT_MAPPED, got %lx\n", ntret);
      ok(err == 0xdeadbeef,
         "NtAccessCheck shouldn't set last error, got %ld\n", err);
      ok(Access == 0x1abe11ed && ntAccessStatus == 0x1abe11ed,
         "Access and/or AccessStatus were changed!\n");
      ok(ntPrivSetLen == 0, "PrivSetLen returns %ld\n", ntPrivSetLen);

      /* Generic access mask - insufficient returnlength */
      SetLastError(0xdeadbeef);
      Access = ntAccessStatus = 0x1abe11ed;
      ntPrivSetLen = sizeof(PRIVILEGE_SET)-1;
      ntret = pNtAccessCheck(SecurityDescriptor, Token, GENERIC_READ, &Mapping,
                             PrivSet, &ntPrivSetLen, &Access, &ntAccessStatus);
      err = GetLastError();
      ok(ntret == STATUS_GENERIC_NOT_MAPPED,
         "NtAccessCheck should have failed with STATUS_GENERIC_NOT_MAPPED, got %lx\n", ntret);
      ok(err == 0xdeadbeef,
         "NtAccessCheck shouldn't set last error, got %ld\n", err);
      ok(Access == 0x1abe11ed && ntAccessStatus == 0x1abe11ed,
         "Access and/or AccessStatus were changed!\n");
      ok(ntPrivSetLen == sizeof(PRIVILEGE_SET)-1, "PrivSetLen returns %ld\n", ntPrivSetLen);

      /* Key access mask - zero returnlength */
      SetLastError(0xdeadbeef);
      Access = ntAccessStatus = 0x1abe11ed;
      ntPrivSetLen = 0;
      ntret = pNtAccessCheck(SecurityDescriptor, Token, KEY_READ, &Mapping,
                             PrivSet, &ntPrivSetLen, &Access, &ntAccessStatus);
      err = GetLastError();
      ok(ntret == STATUS_BUFFER_TOO_SMALL,
         "NtAccessCheck should have failed with STATUS_BUFFER_TOO_SMALL, got %lx\n", ntret);
      ok(err == 0xdeadbeef,
         "NtAccessCheck shouldn't set last error, got %ld\n", err);
      ok(Access == 0x1abe11ed && ntAccessStatus == 0x1abe11ed,
         "Access and/or AccessStatus were changed!\n");
      ok(ntPrivSetLen == sizeof(PRIVILEGE_SET), "PrivSetLen returns %ld\n", ntPrivSetLen);

      /* Key access mask - insufficient returnlength */
      SetLastError(0xdeadbeef);
      Access = ntAccessStatus = 0x1abe11ed;
      ntPrivSetLen = sizeof(PRIVILEGE_SET)-1;
      ntret = pNtAccessCheck(SecurityDescriptor, Token, KEY_READ, &Mapping,
                             PrivSet, &ntPrivSetLen, &Access, &ntAccessStatus);
      err = GetLastError();
      ok(ntret == STATUS_BUFFER_TOO_SMALL,
         "NtAccessCheck should have failed with STATUS_BUFFER_TOO_SMALL, got %lx\n", ntret);
      ok(err == 0xdeadbeef,
         "NtAccessCheck shouldn't set last error, got %ld\n", err);
      ok(Access == 0x1abe11ed && ntAccessStatus == 0x1abe11ed,
         "Access and/or AccessStatus were changed!\n");
      ok(ntPrivSetLen == sizeof(PRIVILEGE_SET), "PrivSetLen returns %ld\n", ntPrivSetLen);
    }
    else
       win_skip("NtAccessCheck unavailable. Skipping.\n");

    /* sd with NULL dacl */
    Access = AccessStatus = 0x1abe11ed;
    ret = SetSecurityDescriptorDacl(SecurityDescriptor, TRUE, NULL, FALSE);
    ok(ret, "SetSecurityDescriptorDacl failed with error %ld\n", GetLastError());
    ret = AccessCheck(SecurityDescriptor, Token, KEY_READ, &Mapping,
                      PrivSet, &PrivSetLen, &Access, &AccessStatus);
    ok(ret, "AccessCheck failed with error %ld\n", GetLastError());
    ok(AccessStatus && (Access == KEY_READ),
        "AccessCheck failed to grant access with error %ld\n",
        GetLastError());
    ret = AccessCheck(SecurityDescriptor, Token, MAXIMUM_ALLOWED, &Mapping,
                      PrivSet, &PrivSetLen, &Access, &AccessStatus);
    ok(ret, "AccessCheck failed with error %ld\n", GetLastError());
    ok(AccessStatus && (Access == KEY_ALL_ACCESS),
        "AccessCheck failed to grant access with error %ld\n",
        GetLastError());

    /* sd with blank dacl */
    ret = SetSecurityDescriptorDacl(SecurityDescriptor, TRUE, Acl, FALSE);
    ok(ret, "SetSecurityDescriptorDacl failed with error %ld\n", GetLastError());
    ret = AccessCheck(SecurityDescriptor, Token, KEY_READ, &Mapping,
                      PrivSet, &PrivSetLen, &Access, &AccessStatus);
    ok(ret, "AccessCheck failed with error %ld\n", GetLastError());
    err = GetLastError();
    ok(!AccessStatus && err == ERROR_ACCESS_DENIED, "AccessCheck should have failed "
       "with ERROR_ACCESS_DENIED, instead of %ld\n", err);
    ok(!Access, "Should have failed to grant any access, got 0x%08lx\n", Access);

    res = AddAccessAllowedAce(Acl, ACL_REVISION, KEY_READ, EveryoneSid);
    ok(res, "AddAccessAllowedAce failed with error %ld\n", GetLastError());

    res = AddAccessDeniedAce(Acl, ACL_REVISION, KEY_SET_VALUE, AdminSid);
    ok(res, "AddAccessDeniedAce failed with error %ld\n", GetLastError());

    /* sd with dacl */
    Access = AccessStatus = 0x1abe11ed;
    ret = AccessCheck(SecurityDescriptor, Token, KEY_READ, &Mapping,
                      PrivSet, &PrivSetLen, &Access, &AccessStatus);
    ok(ret, "AccessCheck failed with error %ld\n", GetLastError());
    ok(AccessStatus && (Access == KEY_READ),
        "AccessCheck failed to grant access with error %ld\n",
        GetLastError());

    ret = AccessCheck(SecurityDescriptor, Token, MAXIMUM_ALLOWED, &Mapping,
                      PrivSet, &PrivSetLen, &Access, &AccessStatus);
    ok(ret, "AccessCheck failed with error %ld\n", GetLastError());
    ok(AccessStatus,
        "AccessCheck failed to grant any access with error %ld\n",
        GetLastError());
    trace("AccessCheck with MAXIMUM_ALLOWED got Access 0x%08lx\n", Access);

    /* Null PrivSet with null PrivSetLen pointer */
    SetLastError(0xdeadbeef);
    Access = AccessStatus = 0x1abe11ed;
    ret = AccessCheck(SecurityDescriptor, Token, KEY_READ, &Mapping,
                      NULL, NULL, &Access, &AccessStatus);
    err = GetLastError();
    ok(!ret && err == ERROR_NOACCESS, "AccessCheck should have "
       "failed with ERROR_NOACCESS, instead of %ld\n", err);
    ok(Access == 0x1abe11ed && AccessStatus == 0x1abe11ed,
       "Access and/or AccessStatus were changed!\n");

    /* Null PrivSet with zero PrivSetLen */
    SetLastError(0xdeadbeef);
    Access = AccessStatus = 0x1abe11ed;
    PrivSetLen = 0;
    ret = AccessCheck(SecurityDescriptor, Token, KEY_READ, &Mapping,
                      0, &PrivSetLen, &Access, &AccessStatus);
    err = GetLastError();
    todo_wine
    ok(!ret && err == ERROR_INSUFFICIENT_BUFFER, "AccessCheck should have "
       "failed with ERROR_INSUFFICIENT_BUFFER, instead of %ld\n", err);
    todo_wine
    ok(PrivSetLen == sizeof(PRIVILEGE_SET), "PrivSetLen returns %ld\n", PrivSetLen);
    ok(Access == 0x1abe11ed && AccessStatus == 0x1abe11ed,
       "Access and/or AccessStatus were changed!\n");

    /* Null PrivSet with insufficient PrivSetLen */
    SetLastError(0xdeadbeef);
    Access = AccessStatus = 0x1abe11ed;
    PrivSetLen = 1;
    ret = AccessCheck(SecurityDescriptor, Token, KEY_READ, &Mapping,
                      0, &PrivSetLen, &Access, &AccessStatus);
    err = GetLastError();
    ok(!ret && err == ERROR_NOACCESS, "AccessCheck should have "
       "failed with ERROR_NOACCESS, instead of %ld\n", err);
    ok(PrivSetLen == 1, "PrivSetLen returns %ld\n", PrivSetLen);
    ok(Access == 0x1abe11ed && AccessStatus == 0x1abe11ed,
       "Access and/or AccessStatus were changed!\n");

    /* Null PrivSet with insufficient PrivSetLen */
    SetLastError(0xdeadbeef);
    Access = AccessStatus = 0x1abe11ed;
    PrivSetLen = sizeof(PRIVILEGE_SET) - 1;
    ret = AccessCheck(SecurityDescriptor, Token, KEY_READ, &Mapping,
                      0, &PrivSetLen, &Access, &AccessStatus);
    err = GetLastError();
    ok(!ret && err == ERROR_NOACCESS, "AccessCheck should have "
       "failed with ERROR_NOACCESS, instead of %ld\n", err);
    ok(PrivSetLen == sizeof(PRIVILEGE_SET) - 1, "PrivSetLen returns %ld\n", PrivSetLen);
    ok(Access == 0x1abe11ed && AccessStatus == 0x1abe11ed,
       "Access and/or AccessStatus were changed!\n");

    /* Null PrivSet with minimal sufficient PrivSetLen */
    SetLastError(0xdeadbeef);
    Access = AccessStatus = 0x1abe11ed;
    PrivSetLen = sizeof(PRIVILEGE_SET);
    ret = AccessCheck(SecurityDescriptor, Token, KEY_READ, &Mapping,
                      0, &PrivSetLen, &Access, &AccessStatus);
    err = GetLastError();
    ok(!ret && err == ERROR_NOACCESS, "AccessCheck should have "
       "failed with ERROR_NOACCESS, instead of %ld\n", err);
    ok(PrivSetLen == sizeof(PRIVILEGE_SET), "PrivSetLen returns %ld\n", PrivSetLen);
    ok(Access == 0x1abe11ed && AccessStatus == 0x1abe11ed,
       "Access and/or AccessStatus were changed!\n");

    /* Valid PrivSet with zero PrivSetLen */
    SetLastError(0xdeadbeef);
    Access = AccessStatus = 0x1abe11ed;
    PrivSetLen = 0;
    ret = AccessCheck(SecurityDescriptor, Token, KEY_READ, &Mapping,
                      PrivSet, &PrivSetLen, &Access, &AccessStatus);
    err = GetLastError();
    ok(!ret && err == ERROR_INSUFFICIENT_BUFFER, "AccessCheck should have "
       "failed with ERROR_INSUFFICIENT_BUFFER, instead of %ld\n", err);
    ok(PrivSetLen == sizeof(PRIVILEGE_SET), "PrivSetLen returns %ld\n", PrivSetLen);
    ok(Access == 0x1abe11ed && AccessStatus == 0x1abe11ed,
       "Access and/or AccessStatus were changed!\n");

    /* Valid PrivSet with insufficient PrivSetLen */
    SetLastError(0xdeadbeef);
    Access = AccessStatus = 0x1abe11ed;
    PrivSetLen = 1;
    ret = AccessCheck(SecurityDescriptor, Token, KEY_READ, &Mapping,
                      PrivSet, &PrivSetLen, &Access, &AccessStatus);
    err = GetLastError();
    ok(!ret && err == ERROR_INSUFFICIENT_BUFFER, "AccessCheck should have "
       "failed with ERROR_INSUFFICIENT_BUFFER, instead of %ld\n", err);
    ok(PrivSetLen == sizeof(PRIVILEGE_SET), "PrivSetLen returns %ld\n", PrivSetLen);
    ok(Access == 0x1abe11ed && AccessStatus == 0x1abe11ed,
       "Access and/or AccessStatus were changed!\n");

    /* Valid PrivSet with insufficient PrivSetLen */
    SetLastError(0xdeadbeef);
    Access = AccessStatus = 0x1abe11ed;
    PrivSetLen = sizeof(PRIVILEGE_SET) - 1;
    PrivSet->PrivilegeCount = 0xdeadbeef;
    ret = AccessCheck(SecurityDescriptor, Token, KEY_READ, &Mapping,
                      PrivSet, &PrivSetLen, &Access, &AccessStatus);
    err = GetLastError();
    ok(!ret && err == ERROR_INSUFFICIENT_BUFFER, "AccessCheck should have "
       "failed with ERROR_INSUFFICIENT_BUFFER, instead of %ld\n", err);
    ok(PrivSetLen == sizeof(PRIVILEGE_SET), "PrivSetLen returns %ld\n", PrivSetLen);
    ok(Access == 0x1abe11ed && AccessStatus == 0x1abe11ed,
       "Access and/or AccessStatus were changed!\n");
    ok(PrivSet->PrivilegeCount == 0xdeadbeef, "buffer contents should not be changed\n");

    /* Valid PrivSet with minimal sufficient PrivSetLen */
    SetLastError(0xdeadbeef);
    Access = AccessStatus = 0x1abe11ed;
    PrivSetLen = sizeof(PRIVILEGE_SET);
    memset(PrivSet, 0xcc, PrivSetLen);
    ret = AccessCheck(SecurityDescriptor, Token, KEY_READ, &Mapping,
                      PrivSet, &PrivSetLen, &Access, &AccessStatus);
    err = GetLastError();
    ok(ret, "AccessCheck failed with error %ld\n", GetLastError());
    ok(PrivSetLen == sizeof(PRIVILEGE_SET), "PrivSetLen returns %ld\n", PrivSetLen);
    ok(AccessStatus && (Access == KEY_READ),
        "AccessCheck failed to grant access with error %ld\n", GetLastError());
    ok(PrivSet->PrivilegeCount == 0, "PrivilegeCount returns %ld, expects 0\n",
        PrivSet->PrivilegeCount);

    /* Valid PrivSet with sufficient PrivSetLen */
    SetLastError(0xdeadbeef);
    Access = AccessStatus = 0x1abe11ed;
    PrivSetLen = sizeof(PRIVILEGE_SET) + 1;
    memset(PrivSet, 0xcc, PrivSetLen);
    ret = AccessCheck(SecurityDescriptor, Token, KEY_READ, &Mapping,
                      PrivSet, &PrivSetLen, &Access, &AccessStatus);
    err = GetLastError();
    ok(ret, "AccessCheck failed with error %ld\n", GetLastError());
    todo_wine
    ok(PrivSetLen == sizeof(PRIVILEGE_SET) + 1, "PrivSetLen returns %ld\n", PrivSetLen);
    ok(AccessStatus && (Access == KEY_READ),
        "AccessCheck failed to grant access with error %ld\n", GetLastError());
    ok(PrivSet->PrivilegeCount == 0, "PrivilegeCount returns %ld, expects 0\n",
        PrivSet->PrivilegeCount);

    PrivSetLen = FIELD_OFFSET(PRIVILEGE_SET, Privilege[16]);

    /* Null PrivSet with valid PrivSetLen */
    SetLastError(0xdeadbeef);
    Access = AccessStatus = 0x1abe11ed;
    ret = AccessCheck(SecurityDescriptor, Token, KEY_READ, &Mapping,
                      0, &PrivSetLen, &Access, &AccessStatus);
    err = GetLastError();
    ok(!ret && err == ERROR_NOACCESS, "AccessCheck should have "
       "failed with ERROR_NOACCESS, instead of %ld\n", err);
    ok(Access == 0x1abe11ed && AccessStatus == 0x1abe11ed,
       "Access and/or AccessStatus were changed!\n");

    /* Access denied by SD */
    SetLastError(0xdeadbeef);
    Access = AccessStatus = 0x1abe11ed;
    ret = AccessCheck(SecurityDescriptor, Token, KEY_WRITE, &Mapping,
                      PrivSet, &PrivSetLen, &Access, &AccessStatus);
    ok(ret, "AccessCheck failed with error %ld\n", GetLastError());
    err = GetLastError();
    ok(!AccessStatus && err == ERROR_ACCESS_DENIED, "AccessCheck should have failed "
       "with ERROR_ACCESS_DENIED, instead of %ld\n", err);
    ok(!Access, "Should have failed to grant any access, got 0x%08lx\n", Access);

    SetLastError(0xdeadbeef);
    PrivSet->PrivilegeCount = 16;
    ret = AccessCheck(SecurityDescriptor, Token, ACCESS_SYSTEM_SECURITY, &Mapping,
                      PrivSet, &PrivSetLen, &Access, &AccessStatus);
    ok(ret && !AccessStatus && GetLastError() == ERROR_PRIVILEGE_NOT_HELD,
        "AccessCheck should have failed with ERROR_PRIVILEGE_NOT_HELD, instead of %ld\n",
        GetLastError());

    ret = ImpersonateLoggedOnUser(Token);
    ok(ret, "ImpersonateLoggedOnUser failed with error %ld\n", GetLastError());
    ret = pRtlAdjustPrivilege(SE_SECURITY_PRIVILEGE, TRUE, TRUE, &Enabled);
    if (!ret)
    {
        /* Valid PrivSet with zero PrivSetLen */
        SetLastError(0xdeadbeef);
        Access = AccessStatus = 0x1abe11ed;
        PrivSetLen = 0;
        ret = AccessCheck(SecurityDescriptor, Token, KEY_READ, &Mapping,
                          PrivSet, &PrivSetLen, &Access, &AccessStatus);
        err = GetLastError();
        ok(!ret && err == ERROR_INSUFFICIENT_BUFFER, "AccessCheck should have "
           "failed with ERROR_INSUFFICIENT_BUFFER, instead of %ld\n", err);
        ok(PrivSetLen == sizeof(PRIVILEGE_SET), "PrivSetLen returns %ld\n", PrivSetLen);
        ok(Access == 0x1abe11ed && AccessStatus == 0x1abe11ed,
           "Access and/or AccessStatus were changed!\n");

        /* Valid PrivSet with insufficient PrivSetLen */
        SetLastError(0xdeadbeef);
        Access = AccessStatus = 0x1abe11ed;
        PrivSetLen = sizeof(PRIVILEGE_SET) - 1;
        ret = AccessCheck(SecurityDescriptor, Token, KEY_READ, &Mapping,
                          PrivSet, &PrivSetLen, &Access, &AccessStatus);
        err = GetLastError();
        ok(!ret && err == ERROR_INSUFFICIENT_BUFFER, "AccessCheck should have "
           "failed with ERROR_INSUFFICIENT_BUFFER, instead of %ld\n", err);
        ok(PrivSetLen == sizeof(PRIVILEGE_SET), "PrivSetLen returns %ld\n", PrivSetLen);
        ok(Access == 0x1abe11ed && AccessStatus == 0x1abe11ed,
           "Access and/or AccessStatus were changed!\n");

        /* Valid PrivSet with minimal sufficient PrivSetLen */
        SetLastError(0xdeadbeef);
        Access = AccessStatus = 0x1abe11ed;
        PrivSetLen = sizeof(PRIVILEGE_SET);
        memset(PrivSet, 0xcc, PrivSetLen);
        ret = AccessCheck(SecurityDescriptor, Token, ACCESS_SYSTEM_SECURITY, &Mapping,
                          PrivSet, &PrivSetLen, &Access, &AccessStatus);
        ok(ret && AccessStatus && GetLastError() == 0xdeadbeef,
            "AccessCheck should have succeeded, error %ld\n",
            GetLastError());
        ok(Access == ACCESS_SYSTEM_SECURITY,
            "Access should be equal to ACCESS_SYSTEM_SECURITY instead of 0x%08lx\n",
            Access);
        ok(PrivSet->PrivilegeCount == 1, "PrivilegeCount returns %ld, expects 1\n",
            PrivSet->PrivilegeCount);

        /* Valid PrivSet with large PrivSetLen */
        SetLastError(0xdeadbeef);
        Access = AccessStatus = 0x1abe11ed;
        PrivSetLen = FIELD_OFFSET(PRIVILEGE_SET, Privilege[16]);
        memset(PrivSet, 0xcc, PrivSetLen);
        ret = AccessCheck(SecurityDescriptor, Token, ACCESS_SYSTEM_SECURITY, &Mapping,
                          PrivSet, &PrivSetLen, &Access, &AccessStatus);
        ok(ret && AccessStatus && GetLastError() == 0xdeadbeef,
            "AccessCheck should have succeeded, error %ld\n",
            GetLastError());
        ok(Access == ACCESS_SYSTEM_SECURITY,
            "Access should be equal to ACCESS_SYSTEM_SECURITY instead of 0x%08lx\n",
            Access);
        ok(PrivSet->PrivilegeCount == 1, "PrivilegeCount returns %ld, expects 1\n",
            PrivSet->PrivilegeCount);
    }
    else
        trace("Couldn't get SE_SECURITY_PRIVILEGE (0x%08x), skipping ACCESS_SYSTEM_SECURITY test\n",
            ret);
    ret = RevertToSelf();
    ok(ret, "RevertToSelf failed with error %ld\n", GetLastError());

    /* test INHERIT_ONLY_ACE */
    ret = InitializeAcl(Acl, 256, ACL_REVISION);
    ok(ret, "InitializeAcl failed with error %ld\n", GetLastError());

    ret = AddAccessAllowedAceEx(Acl, ACL_REVISION, INHERIT_ONLY_ACE, KEY_READ, EveryoneSid);
    ok(ret, "AddAccessAllowedAceEx failed with error %ld\n", GetLastError());

    ret = AccessCheck(SecurityDescriptor, Token, KEY_READ, &Mapping,
                      PrivSet, &PrivSetLen, &Access, &AccessStatus);
    ok(ret, "AccessCheck failed with error %ld\n", GetLastError());
    err = GetLastError();
    ok(!AccessStatus && err == ERROR_ACCESS_DENIED, "AccessCheck should have failed "
       "with ERROR_ACCESS_DENIED, instead of %ld\n", err);
    ok(!Access, "Should have failed to grant any access, got 0x%08lx\n", Access);

    CloseHandle(Token);

    res = DuplicateToken(ProcessToken, SecurityAnonymous, &Token);
    ok(res, "DuplicateToken failed with error %ld\n", GetLastError());

    SetLastError(0xdeadbeef);
    ret = AccessCheck(SecurityDescriptor, Token, MAXIMUM_ALLOWED, &Mapping,
                      PrivSet, &PrivSetLen, &Access, &AccessStatus);
    err = GetLastError();
    ok(!ret && err == ERROR_BAD_IMPERSONATION_LEVEL, "AccessCheck should have failed "
       "with ERROR_BAD_IMPERSONATION_LEVEL, instead of %ld\n", err);

    CloseHandle(Token);

    SetLastError(0xdeadbeef);
    ret = AccessCheck(SecurityDescriptor, ProcessToken, KEY_READ, &Mapping,
                      PrivSet, &PrivSetLen, &Access, &AccessStatus);
    err = GetLastError();
    ok(!ret && err == ERROR_NO_IMPERSONATION_TOKEN, "AccessCheck should have failed "
       "with ERROR_NO_IMPERSONATION_TOKEN, instead of %ld\n", err);

    CloseHandle(ProcessToken);

    if (EveryoneSid)
        FreeSid(EveryoneSid);
    if (AdminSid)
        FreeSid(AdminSid);
    if (UsersSid)
        FreeSid(UsersSid);
    free(Acl);
    free(SecurityDescriptor);
    free(PrivSet);
}

static TOKEN_USER *get_alloc_token_user( HANDLE token )
{
    TOKEN_USER *token_user;
    DWORD size;
    BOOL ret;

    ret = GetTokenInformation( token, TokenUser, NULL, 0, &size );
    ok(!ret, "Expected failure, got %d\n", ret);
    ok(GetLastError() == ERROR_INSUFFICIENT_BUFFER,
       "Expected ERROR_INSUFFICIENT_BUFFER, got %ld\n", GetLastError());

    token_user = malloc( size );
    ret = GetTokenInformation( token, TokenUser, token_user, size, &size );
    ok(ret, "GetTokenInformation failed with error %ld\n", GetLastError());

    return token_user;
}

static TOKEN_OWNER *get_alloc_token_owner( HANDLE token )
{
    TOKEN_OWNER *token_owner;
    DWORD size;
    BOOL ret;

    ret = GetTokenInformation( token, TokenOwner, NULL, 0, &size );
    ok(!ret, "Expected failure, got %d\n", ret);
    ok(GetLastError() == ERROR_INSUFFICIENT_BUFFER,
       "Expected ERROR_INSUFFICIENT_BUFFER, got %ld\n", GetLastError());

    token_owner = malloc( size );
    ret = GetTokenInformation( token, TokenOwner, token_owner, size, &size );
    ok(ret, "GetTokenInformation failed with error %ld\n", GetLastError());

    return token_owner;
}

static TOKEN_PRIMARY_GROUP *get_alloc_token_primary_group( HANDLE token )
{
    TOKEN_PRIMARY_GROUP *token_primary_group;
    DWORD size;
    BOOL ret;

    ret = GetTokenInformation( token, TokenPrimaryGroup, NULL, 0, &size );
    ok(!ret, "Expected failure, got %d\n", ret);
    ok(GetLastError() == ERROR_INSUFFICIENT_BUFFER,
       "Expected ERROR_INSUFFICIENT_BUFFER, got %ld\n", GetLastError());

    token_primary_group = malloc( size );
    ret = GetTokenInformation( token, TokenPrimaryGroup, token_primary_group, size, &size );
    ok(ret, "GetTokenInformation failed with error %ld\n", GetLastError());

    return token_primary_group;
}

/* test GetTokenInformation for the various attributes */
static void test_token_attr(void)
{
    HANDLE Token, ImpersonationToken;
    DWORD Size, Size2;
    TOKEN_PRIVILEGES *Privileges;
    TOKEN_GROUPS *Groups;
    TOKEN_USER *User;
    TOKEN_OWNER *Owner;
    TOKEN_DEFAULT_DACL *Dacl;
    BOOL ret;
    DWORD i, GLE;
    char *SidString, *SidString2;
    SECURITY_IMPERSONATION_LEVEL ImpersonationLevel;
    ACL *acl;

    /* cygwin-like use case */
    SetLastError(0xdeadbeef);
    ret = OpenProcessToken(GetCurrentProcess(), MAXIMUM_ALLOWED, &Token);
    if(!ret && (GetLastError() == ERROR_CALL_NOT_IMPLEMENTED))
    {
        win_skip("OpenProcessToken is not implemented\n");
        return;
    }
    ok(ret, "OpenProcessToken failed with error %ld\n", GetLastError());
    if (ret)
    {
        DWORD buf[256]; /* GetTokenInformation wants a dword-aligned buffer */
        Size = sizeof(buf);
        ret = GetTokenInformation(Token, TokenUser,(void*)buf, Size, &Size);
        ok(ret, "GetTokenInformation failed with error %ld\n", GetLastError());
        Size = sizeof(ImpersonationLevel);
        ret = GetTokenInformation(Token, TokenImpersonationLevel, &ImpersonationLevel, Size, &Size);
        GLE = GetLastError();
        ok(!ret && (GLE == ERROR_INVALID_PARAMETER), "GetTokenInformation(TokenImpersonationLevel) on primary token should have failed with ERROR_INVALID_PARAMETER instead of %ld\n", GLE);
        CloseHandle(Token);
    }

    SetLastError(0xdeadbeef);
    ret = OpenProcessToken(GetCurrentProcess(), TOKEN_ALL_ACCESS, &Token);
    ok(ret, "OpenProcessToken failed with error %ld\n", GetLastError());

    /* groups */
    /* insufficient buffer length */
    SetLastError(0xdeadbeef);
    Size2 = 0;
    ret = GetTokenInformation(Token, TokenGroups, NULL, 0, &Size2);
    ok(Size2 > 1, "got %ld\n", Size2);
    ok(!ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER,
        "%d with error %ld\n", ret, GetLastError());
    Size2 -= 1;
    Groups = malloc(Size2);
    memset(Groups, 0xcc, Size2);
    Size = 0;
    ret = GetTokenInformation(Token, TokenGroups, Groups, Size2, &Size);
    ok(Size > 1, "got %ld\n", Size);
    ok((!ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER) || broken(ret) /* wow64 */,
        "%d with error %ld\n", ret, GetLastError());
    if(!ret)
        ok(*((BYTE*)Groups) == 0xcc, "buffer altered\n");

    free(Groups);

    SetLastError(0xdeadbeef);
    ret = GetTokenInformation(Token, TokenGroups, NULL, 0, &Size);
    ok(!ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER,
        "GetTokenInformation(TokenGroups) %s with error %ld\n",
        ret ? "succeeded" : "failed", GetLastError());
    Groups = malloc(Size);
    SetLastError(0xdeadbeef);
    ret = GetTokenInformation(Token, TokenGroups, Groups, Size, &Size);
    ok(ret, "GetTokenInformation(TokenGroups) failed with error %ld\n", GetLastError());
    ok(GetLastError() == 0xdeadbeef,
       "GetTokenInformation shouldn't have set last error to %ld\n",
       GetLastError());
    trace("TokenGroups:\n");
    for (i = 0; i < Groups->GroupCount; i++)
    {
        DWORD NameLength = 255;
        CHAR Name[255];
        DWORD DomainLength = 255;
        CHAR Domain[255];
        SID_NAME_USE SidNameUse;
        Name[0] = '\0';
        Domain[0] = '\0';
        ret = LookupAccountSidA(NULL, Groups->Groups[i].Sid, Name, &NameLength, Domain, &DomainLength, &SidNameUse);
        if (ret)
        {
            ConvertSidToStringSidA(Groups->Groups[i].Sid, &SidString);
            trace("%s, %s\\%s use: %d attr: 0x%08lx\n", SidString, Domain, Name, SidNameUse, Groups->Groups[i].Attributes);
            LocalFree(SidString);
        }
        else trace("attr: 0x%08lx LookupAccountSid failed with error %ld\n", Groups->Groups[i].Attributes, GetLastError());
    }
    free(Groups);

    /* user */
    ret = GetTokenInformation(Token, TokenUser, NULL, 0, &Size);
    ok(!ret && (GetLastError() == ERROR_INSUFFICIENT_BUFFER),
        "GetTokenInformation(TokenUser) failed with error %ld\n", GetLastError());
    User = malloc(Size);
    ret = GetTokenInformation(Token, TokenUser, User, Size, &Size);
    ok(ret,
        "GetTokenInformation(TokenUser) failed with error %ld\n", GetLastError());

    ConvertSidToStringSidA(User->User.Sid, &SidString);
    trace("TokenUser: %s attr: 0x%08lx\n", SidString, User->User.Attributes);
    free(User);

    /* owner */
    ret = GetTokenInformation(Token, TokenOwner, NULL, 0, &Size);
    ok(!ret && (GetLastError() == ERROR_INSUFFICIENT_BUFFER),
        "GetTokenInformation(TokenOwner) failed with error %ld\n", GetLastError());
    Owner = malloc(Size);
    ret = GetTokenInformation(Token, TokenOwner, Owner, Size, &Size);
    ok(ret,
        "GetTokenInformation(TokenOwner) failed with error %ld\n", GetLastError());

    ConvertSidToStringSidA(Owner->Owner, &SidString2);
    trace("TokenOwner: %s\n", SidString2);
    ok(!strcmp(SidString, SidString2), "user %s <> owner %s\n", SidString, SidString2);
    LocalFree(SidString);
    LocalFree(SidString2);
    free(Owner);

    /* logon */
    ret = GetTokenInformation(Token, TokenLogonSid, NULL, 0, &Size);
    if (!ret && (GetLastError() == ERROR_INVALID_PARAMETER))
        todo_wine win_skip("TokenLogonSid not supported. Skipping tests\n");
    else if (!ret && GetLastError() == ERROR_NOT_FOUND)
        skip("The token has no logon SID.\n");  /* LocalSystem */
    else
    {
        ok(!ret && (GetLastError() == ERROR_INSUFFICIENT_BUFFER),
            "GetTokenInformation(TokenLogonSid) failed with error %ld\n", GetLastError());
        Groups = malloc(Size);
        ret = GetTokenInformation(Token, TokenLogonSid, Groups, Size, &Size);
        ok(ret,
            "GetTokenInformation(TokenLogonSid) failed with error %ld\n", GetLastError());
        if (ret)
        {
            ok(Groups->GroupCount == 1, "got %ld\n", Groups->GroupCount);
            if(Groups->GroupCount == 1)
            {
                ConvertSidToStringSidA(Groups->Groups[0].Sid, &SidString);
                trace("TokenLogon: %s\n", SidString);
                LocalFree(SidString);

                /* S-1-5-5-0-XXXXXX */
                ret = IsWellKnownSid(Groups->Groups[0].Sid, WinLogonIdsSid);
                ok(ret, "Unknown SID\n");

                ok(Groups->Groups[0].Attributes == (SE_GROUP_MANDATORY | SE_GROUP_ENABLED_BY_DEFAULT | SE_GROUP_ENABLED | SE_GROUP_LOGON_ID),
                    "got %lx\n", Groups->Groups[0].Attributes);
            }
        }

        free(Groups);
    }

    /* privileges */
    ret = GetTokenInformation(Token, TokenPrivileges, NULL, 0, &Size);
    ok(!ret && (GetLastError() == ERROR_INSUFFICIENT_BUFFER),
        "GetTokenInformation(TokenPrivileges) failed with error %ld\n", GetLastError());
    Privileges = malloc(Size);
    ret = GetTokenInformation(Token, TokenPrivileges, Privileges, Size, &Size);
    ok(ret,
        "GetTokenInformation(TokenPrivileges) failed with error %ld\n", GetLastError());
    trace("TokenPrivileges:\n");
    for (i = 0; i < Privileges->PrivilegeCount; i++)
    {
        CHAR Name[256];
        DWORD NameLen = ARRAY_SIZE(Name);
        LookupPrivilegeNameA(NULL, &Privileges->Privileges[i].Luid, Name, &NameLen);
        trace("\t%s, 0x%lx\n", Name, Privileges->Privileges[i].Attributes);
    }
    free(Privileges);

    ret = DuplicateToken(Token, SecurityAnonymous, &ImpersonationToken);
    ok(ret, "DuplicateToken failed with error %ld\n", GetLastError());

    Size = sizeof(ImpersonationLevel);
    ret = GetTokenInformation(ImpersonationToken, TokenImpersonationLevel, &ImpersonationLevel, Size, &Size);
    ok(ret, "GetTokenInformation(TokenImpersonationLevel) failed with error %ld\n", GetLastError());
    ok(ImpersonationLevel == SecurityAnonymous, "ImpersonationLevel should have been SecurityAnonymous instead of %d\n", ImpersonationLevel);

    CloseHandle(ImpersonationToken);

    /* default dacl */
    ret = GetTokenInformation(Token, TokenDefaultDacl, NULL, 0, &Size);
    ok(!ret && (GetLastError() == ERROR_INSUFFICIENT_BUFFER),
        "GetTokenInformation(TokenDefaultDacl) failed with error %lu\n", GetLastError());

    Dacl = malloc(Size);
    ret = GetTokenInformation(Token, TokenDefaultDacl, Dacl, Size, &Size);
    ok(ret, "GetTokenInformation(TokenDefaultDacl) failed with error %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    ret = SetTokenInformation(Token, TokenDefaultDacl, NULL, 0);
    GLE = GetLastError();
    ok(!ret, "SetTokenInformation(TokenDefaultDacl) succeeded\n");
    ok(GLE == ERROR_BAD_LENGTH, "expected ERROR_BAD_LENGTH got %lu\n", GLE);

    SetLastError(0xdeadbeef);
    ret = SetTokenInformation(Token, TokenDefaultDacl, NULL, Size);
    GLE = GetLastError();
    ok(!ret, "SetTokenInformation(TokenDefaultDacl) succeeded\n");
    ok(GLE == ERROR_NOACCESS, "expected ERROR_NOACCESS got %lu\n", GLE);

    acl = Dacl->DefaultDacl;
    Dacl->DefaultDacl = NULL;

    ret = SetTokenInformation(Token, TokenDefaultDacl, Dacl, Size);
    ok(ret, "SetTokenInformation(TokenDefaultDacl) succeeded\n");

    Size2 = 0;
    Dacl->DefaultDacl = (ACL *)0xdeadbeef;
    ret = GetTokenInformation(Token, TokenDefaultDacl, Dacl, Size, &Size2);
    ok(ret, "GetTokenInformation(TokenDefaultDacl) failed with error %lu\n", GetLastError());
    ok(Dacl->DefaultDacl == NULL, "expected NULL, got %p\n", Dacl->DefaultDacl);
    ok(Size2 == sizeof(TOKEN_DEFAULT_DACL) || broken(Size2 == 2*sizeof(TOKEN_DEFAULT_DACL)), /* WoW64 */
       "got %lu expected sizeof(TOKEN_DEFAULT_DACL)\n", Size2);

    Dacl->DefaultDacl = acl;
    ret = SetTokenInformation(Token, TokenDefaultDacl, Dacl, Size);
    ok(ret, "SetTokenInformation(TokenDefaultDacl) failed with error %lu\n", GetLastError());

    if (Size2 == sizeof(TOKEN_DEFAULT_DACL)) {
        ret = GetTokenInformation(Token, TokenDefaultDacl, Dacl, Size, &Size2);
        ok(ret, "GetTokenInformation(TokenDefaultDacl) failed with error %lu\n", GetLastError());
    } else
        win_skip("TOKEN_DEFAULT_DACL size too small on WoW64\n");

    free(Dacl);
    CloseHandle(Token);
}

static void test_GetTokenInformation(void)
{
    DWORD is_app_container, size;
    HANDLE token;
    BOOL ret;

    ret = OpenProcessToken(GetCurrentProcess(), MAXIMUM_ALLOWED, &token);
    ok(ret, "OpenProcessToken failed: %lu\n", GetLastError());

    size = 0;
    is_app_container = 0xdeadbeef;
    ret = GetTokenInformation(token, TokenIsAppContainer, &is_app_container,
                              sizeof(is_app_container), &size);
    ok(ret || broken(GetLastError() == ERROR_INVALID_PARAMETER ||
                     GetLastError() == ERROR_INVALID_FUNCTION), /* pre-win8 */
       "GetTokenInformation failed: %lu\n", GetLastError());
    if(ret) {
        ok(size == sizeof(is_app_container), "size = %lu\n", size);
        ok(!is_app_container, "is_app_container = %lx\n", is_app_container);
    }

    CloseHandle(token);
}

typedef union _MAX_SID
{
    SID sid;
    char max[SECURITY_MAX_SID_SIZE];
} MAX_SID;

static void test_sid_str(PSID * sid)
{
    char *str_sid;
    BOOL ret = ConvertSidToStringSidA(sid, &str_sid);
    ok(ret, "ConvertSidToStringSidA() failed: %ld\n", GetLastError());
    if (ret)
    {
        char account[MAX_PATH], domain[MAX_PATH];
        SID_NAME_USE use;
        DWORD acc_size = MAX_PATH;
        DWORD dom_size = MAX_PATH;
        ret = LookupAccountSidA (NULL, sid, account, &acc_size, domain, &dom_size, &use);
        ok(ret || GetLastError() == ERROR_NONE_MAPPED,
           "LookupAccountSid(%s) failed: %ld\n", str_sid, GetLastError());
        if (ret)
            trace(" %s %s\\%s %d\n", str_sid, domain, account, use);
        else if (GetLastError() == ERROR_NONE_MAPPED)
            trace(" %s couldn't be mapped\n", str_sid);
        LocalFree(str_sid);
    }
}

static const struct well_known_sid_value
{
    BOOL without_domain;
    const char *sid_string;
} well_known_sid_values[] = {
/*  0 */ {TRUE, "S-1-0-0"},  {TRUE, "S-1-1-0"},  {TRUE, "S-1-2-0"},  {TRUE, "S-1-3-0"},
/*  4 */ {TRUE, "S-1-3-1"},  {TRUE, "S-1-3-2"},  {TRUE, "S-1-3-3"},  {TRUE, "S-1-5"},
/*  8 */ {FALSE, "S-1-5-1"}, {TRUE, "S-1-5-2"},  {TRUE, "S-1-5-3"},  {TRUE, "S-1-5-4"},
/* 12 */ {TRUE, "S-1-5-6"},  {TRUE, "S-1-5-7"},  {TRUE, "S-1-5-8"},  {TRUE, "S-1-5-9"},
/* 16 */ {TRUE, "S-1-5-10"}, {TRUE, "S-1-5-11"}, {TRUE, "S-1-5-12"}, {TRUE, "S-1-5-13"},
/* 20 */ {TRUE, "S-1-5-14"}, {FALSE, NULL},      {TRUE, "S-1-5-18"}, {TRUE, "S-1-5-19"},
/* 24 */ {TRUE, "S-1-5-20"}, {TRUE, "S-1-5-32"},
/* 26 */ {FALSE, "S-1-5-32-544"}, {TRUE, "S-1-5-32-545"}, {TRUE, "S-1-5-32-546"},
/* 29 */ {TRUE, "S-1-5-32-547"},  {TRUE, "S-1-5-32-548"}, {TRUE, "S-1-5-32-549"},
/* 32 */ {TRUE, "S-1-5-32-550"},  {TRUE, "S-1-5-32-551"}, {TRUE, "S-1-5-32-552"},
/* 35 */ {TRUE, "S-1-5-32-554"},  {TRUE, "S-1-5-32-555"}, {TRUE, "S-1-5-32-556"},
/* 38 */ {FALSE, "S-1-5-21-12-23-34-45-56-500"}, {FALSE, "S-1-5-21-12-23-34-45-56-501"},
/* 40 */ {FALSE, "S-1-5-21-12-23-34-45-56-502"}, {FALSE, "S-1-5-21-12-23-34-45-56-512"},
/* 42 */ {FALSE, "S-1-5-21-12-23-34-45-56-513"}, {FALSE, "S-1-5-21-12-23-34-45-56-514"},
/* 44 */ {FALSE, "S-1-5-21-12-23-34-45-56-515"}, {FALSE, "S-1-5-21-12-23-34-45-56-516"},
/* 46 */ {FALSE, "S-1-5-21-12-23-34-45-56-517"}, {FALSE, "S-1-5-21-12-23-34-45-56-518"},
/* 48 */ {FALSE, "S-1-5-21-12-23-34-45-56-519"}, {FALSE, "S-1-5-21-12-23-34-45-56-520"},
/* 50 */ {FALSE, "S-1-5-21-12-23-34-45-56-553"},
/* Added in Windows Server 2003 */
/* 51 */ {TRUE, "S-1-5-64-10"},   {TRUE, "S-1-5-64-21"},   {TRUE, "S-1-5-64-14"},
/* 54 */ {TRUE, "S-1-5-15"},      {TRUE, "S-1-5-1000"},    {FALSE, "S-1-5-32-557"},
/* 57 */ {TRUE, "S-1-5-32-558"},  {TRUE, "S-1-5-32-559"},  {TRUE, "S-1-5-32-560"},
/* 60 */ {TRUE, "S-1-5-32-561"}, {TRUE, "S-1-5-32-562"},
/* Added in Windows Vista: */
/* 62 */ {TRUE, "S-1-5-32-568"},
/* 63 */ {TRUE, "S-1-5-17"},      {FALSE, "S-1-5-32-569"}, {TRUE, "S-1-16-0"},
/* 66 */ {TRUE, "S-1-16-4096"},   {TRUE, "S-1-16-8192"},   {TRUE, "S-1-16-12288"},
/* 69 */ {TRUE, "S-1-16-16384"},  {TRUE, "S-1-5-33"},      {TRUE, "S-1-3-4"},
/* 72 */ {FALSE, "S-1-5-21-12-23-34-45-56-571"},  {FALSE, "S-1-5-21-12-23-34-45-56-572"},
/* 74 */ {TRUE, "S-1-5-22"}, {FALSE, "S-1-5-21-12-23-34-45-56-521"}, {TRUE, "S-1-5-32-573"},
/* 77 */ {FALSE, "S-1-5-21-12-23-34-45-56-498"}, {TRUE, "S-1-5-32-574"}, {TRUE, "S-1-16-8448"},
/* 80 */ {FALSE, NULL}, {TRUE, "S-1-2-1"}, {TRUE, "S-1-5-65-1"}, {FALSE, NULL},
/* 84 */ {TRUE, "S-1-15-2-1"},
};

static void test_CreateWellKnownSid(void)
{
    SID_IDENTIFIER_AUTHORITY ident = { SECURITY_NT_AUTHORITY };
    PSID domainsid, sid;
    DWORD size, error;
    BOOL ret;
    unsigned int i;

    size = 0;
    SetLastError(0xdeadbeef);
    ret = CreateWellKnownSid(WinInteractiveSid, NULL, NULL, &size);
    error = GetLastError();
    ok(!ret, "CreateWellKnownSid succeeded\n");
    ok(error == ERROR_INSUFFICIENT_BUFFER, "expected ERROR_INSUFFICIENT_BUFFER, got %lu\n", error);
    ok(size, "expected size > 0\n");

    SetLastError(0xdeadbeef);
    ret = CreateWellKnownSid(WinInteractiveSid, NULL, NULL, &size);
    error = GetLastError();
    ok(!ret, "CreateWellKnownSid succeeded\n");
    ok(error == ERROR_INVALID_PARAMETER, "expected ERROR_INVALID_PARAMETER, got %lu\n", error);

    sid = malloc(size);
    ret = CreateWellKnownSid(WinInteractiveSid, NULL, sid, &size);
    ok(ret, "CreateWellKnownSid failed %lu\n", GetLastError());
    free(sid);

    /* a domain sid usually have three subauthorities but we test that CreateWellKnownSid doesn't check it */
    AllocateAndInitializeSid(&ident, 6, SECURITY_NT_NON_UNIQUE, 12, 23, 34, 45, 56, 0, 0, &domainsid);

    for (i = 0; i < ARRAY_SIZE(well_known_sid_values); i++)
    {
        const struct well_known_sid_value *value = &well_known_sid_values[i];
        char sid_buffer[SECURITY_MAX_SID_SIZE];
        LPSTR str;
        DWORD cb;

        if (value->sid_string == NULL)
            continue;

        /* some SIDs aren't implemented by all Windows versions - detect it */
        cb = sizeof(sid_buffer);
        if (!CreateWellKnownSid(i, NULL, sid_buffer, &cb))
        {
            skip("Well known SID %u not implemented\n", i);
            continue;
        }

        cb = sizeof(sid_buffer);
        ok(CreateWellKnownSid(i, value->without_domain ? NULL : domainsid, sid_buffer, &cb), "Couldn't create well known sid %u\n", i);
        expect_eq(GetSidLengthRequired(*GetSidSubAuthorityCount(sid_buffer)), cb, DWORD, "%ld");
        ok(IsValidSid(sid_buffer), "The sid is not valid\n");
        ok(ConvertSidToStringSidA(sid_buffer, &str), "Couldn't convert SID to string\n");
        ok(strcmp(str, value->sid_string) == 0, "%d: SID mismatch - expected %s, got %s\n", i,
            value->sid_string, str);
        LocalFree(str);

        if (value->without_domain)
        {
            char buf2[SECURITY_MAX_SID_SIZE];
            cb = sizeof(buf2);
            ok(CreateWellKnownSid(i, domainsid, buf2, &cb), "Couldn't create well known sid %u with optional domain\n", i);
            expect_eq(GetSidLengthRequired(*GetSidSubAuthorityCount(sid_buffer)), cb, DWORD, "%ld");
            ok(memcmp(buf2, sid_buffer, cb) == 0, "SID create with domain is different than without (%u)\n", i);
        }
    }

    FreeSid(domainsid);
}

static void test_LookupAccountSid(void)
{
    SID_IDENTIFIER_AUTHORITY SIDAuthNT = { SECURITY_NT_AUTHORITY };
    CHAR accountA[MAX_PATH], domainA[MAX_PATH], usernameA[MAX_PATH];
    DWORD acc_sizeA, dom_sizeA, user_sizeA;
    DWORD real_acc_sizeA, real_dom_sizeA;
    WCHAR accountW[MAX_PATH], domainW[MAX_PATH];
    LSA_OBJECT_ATTRIBUTES object_attributes;
    DWORD acc_sizeW, dom_sizeW;
    DWORD real_acc_sizeW, real_dom_sizeW;
    PSID pUsersSid = NULL;
    SID_NAME_USE use;
    BOOL ret;
    DWORD error, size, cbti = 0;
    MAX_SID  max_sid;
    CHAR *str_sidA;
    int i;
    HANDLE hToken;
    PTOKEN_USER ptiUser = NULL;
    LSA_HANDLE handle;
    NTSTATUS status;

    /* native windows crashes if account size, domain size, or name use is NULL */

    ret = AllocateAndInitializeSid(&SIDAuthNT, 2, SECURITY_BUILTIN_DOMAIN_RID,
        DOMAIN_ALIAS_RID_USERS, 0, 0, 0, 0, 0, 0, &pUsersSid);
    ok(ret || (GetLastError() == ERROR_CALL_NOT_IMPLEMENTED),
       "AllocateAndInitializeSid failed with error %ld\n", GetLastError());

    /* not running on NT so give up */
    if (!ret && (GetLastError() == ERROR_CALL_NOT_IMPLEMENTED))
        return;

    real_acc_sizeA = MAX_PATH;
    real_dom_sizeA = MAX_PATH;
    ret = LookupAccountSidA(NULL, pUsersSid, accountA, &real_acc_sizeA, domainA, &real_dom_sizeA, &use);
    ok(ret, "LookupAccountSidA() Expected TRUE, got FALSE\n");

    /* try NULL account */
    acc_sizeA = MAX_PATH;
    dom_sizeA = MAX_PATH;
    ret = LookupAccountSidA(NULL, pUsersSid, NULL, &acc_sizeA, domainA, &dom_sizeA, &use);
    ok(ret, "LookupAccountSidA() Expected TRUE, got FALSE\n");

    /* try NULL domain */
    acc_sizeA = MAX_PATH;
    dom_sizeA = MAX_PATH;
    ret = LookupAccountSidA(NULL, pUsersSid, accountA, &acc_sizeA, NULL, &dom_sizeA, &use);
    ok(ret, "LookupAccountSidA() Expected TRUE, got FALSE\n");

    /* try a small account buffer */
    acc_sizeA = 1;
    dom_sizeA = MAX_PATH;
    accountA[0] = 0;
    ret = LookupAccountSidA(NULL, pUsersSid, accountA, &acc_sizeA, domainA, &dom_sizeA, &use);
    ok(!ret, "LookupAccountSidA() Expected FALSE got TRUE\n");
    ok(GetLastError() == ERROR_INSUFFICIENT_BUFFER,
       "LookupAccountSidA() Expected ERROR_NOT_ENOUGH_MEMORY, got %lu\n", GetLastError());

    /* try a 0 sized account buffer */
    acc_sizeA = 0;
    dom_sizeA = MAX_PATH;
    accountA[0] = 0;
    LookupAccountSidA(NULL, pUsersSid, accountA, &acc_sizeA, domainA, &dom_sizeA, &use);
    /* this can fail or succeed depending on OS version but the size will always be returned */
    ok(acc_sizeA == real_acc_sizeA + 1,
       "LookupAccountSidA() Expected acc_size = %lu, got %lu\n",
       real_acc_sizeA + 1, acc_sizeA);

    /* try a 0 sized account buffer */
    acc_sizeA = 0;
    dom_sizeA = MAX_PATH;
    LookupAccountSidA(NULL, pUsersSid, NULL, &acc_sizeA, domainA, &dom_sizeA, &use);
    /* this can fail or succeed depending on OS version but the size will always be returned */
    ok(acc_sizeA == real_acc_sizeA + 1,
       "LookupAccountSid() Expected acc_size = %lu, got %lu\n",
       real_acc_sizeA + 1, acc_sizeA);

    /* try a small domain buffer */
    dom_sizeA = 1;
    acc_sizeA = MAX_PATH;
    accountA[0] = 0;
    ret = LookupAccountSidA(NULL, pUsersSid, accountA, &acc_sizeA, domainA, &dom_sizeA, &use);
    ok(!ret, "LookupAccountSidA() Expected FALSE got TRUE\n");
    ok(GetLastError() == ERROR_INSUFFICIENT_BUFFER,
       "LookupAccountSidA() Expected ERROR_NOT_ENOUGH_MEMORY, got %lu\n", GetLastError());

    /* try a 0 sized domain buffer */
    dom_sizeA = 0;
    acc_sizeA = MAX_PATH;
    accountA[0] = 0;
    LookupAccountSidA(NULL, pUsersSid, accountA, &acc_sizeA, domainA, &dom_sizeA, &use);
    /* this can fail or succeed depending on OS version but the size will always be returned */
    ok(dom_sizeA == real_dom_sizeA + 1,
       "LookupAccountSidA() Expected dom_size = %lu, got %lu\n",
       real_dom_sizeA + 1, dom_sizeA);

    /* try a 0 sized domain buffer */
    dom_sizeA = 0;
    acc_sizeA = MAX_PATH;
    LookupAccountSidA(NULL, pUsersSid, accountA, &acc_sizeA, NULL, &dom_sizeA, &use);
    /* this can fail or succeed depending on OS version but the size will always be returned */
    ok(dom_sizeA == real_dom_sizeA + 1,
       "LookupAccountSidA() Expected dom_size = %lu, got %lu\n",
       real_dom_sizeA + 1, dom_sizeA);

    real_acc_sizeW = MAX_PATH;
    real_dom_sizeW = MAX_PATH;
    ret = LookupAccountSidW(NULL, pUsersSid, accountW, &real_acc_sizeW, domainW, &real_dom_sizeW, &use);
    ok(ret, "LookupAccountSidW() Expected TRUE, got FALSE\n");

    /* try an invalid system name */
    real_acc_sizeA = MAX_PATH;
    real_dom_sizeA = MAX_PATH;
    ret = LookupAccountSidA("deepthought", pUsersSid, accountA, &real_acc_sizeA, domainA, &real_dom_sizeA, &use);
    ok(!ret, "LookupAccountSidA() Expected FALSE got TRUE\n");
    ok(GetLastError() == RPC_S_SERVER_UNAVAILABLE || GetLastError() == RPC_S_INVALID_NET_ADDR /* Vista */,
       "LookupAccountSidA() Expected RPC_S_SERVER_UNAVAILABLE or RPC_S_INVALID_NET_ADDR, got %lu\n", GetLastError());

    /* native windows crashes if domainW or accountW is NULL */

    /* try a small account buffer */
    acc_sizeW = 1;
    dom_sizeW = MAX_PATH;
    accountW[0] = 0;
    ret = LookupAccountSidW(NULL, pUsersSid, accountW, &acc_sizeW, domainW, &dom_sizeW, &use);
    ok(!ret, "LookupAccountSidW() Expected FALSE got TRUE\n");
    ok(GetLastError() == ERROR_INSUFFICIENT_BUFFER,
       "LookupAccountSidW() Expected ERROR_NOT_ENOUGH_MEMORY, got %lu\n", GetLastError());

    /* try a 0 sized account buffer */
    acc_sizeW = 0;
    dom_sizeW = MAX_PATH;
    accountW[0] = 0;
    LookupAccountSidW(NULL, pUsersSid, accountW, &acc_sizeW, domainW, &dom_sizeW, &use);
    /* this can fail or succeed depending on OS version but the size will always be returned */
    ok(acc_sizeW == real_acc_sizeW + 1,
       "LookupAccountSidW() Expected acc_size = %lu, got %lu\n",
       real_acc_sizeW + 1, acc_sizeW);

    /* try a 0 sized account buffer */
    acc_sizeW = 0;
    dom_sizeW = MAX_PATH;
    LookupAccountSidW(NULL, pUsersSid, NULL, &acc_sizeW, domainW, &dom_sizeW, &use);
    /* this can fail or succeed depending on OS version but the size will always be returned */
    ok(acc_sizeW == real_acc_sizeW + 1,
       "LookupAccountSidW() Expected acc_size = %lu, got %lu\n",
       real_acc_sizeW + 1, acc_sizeW);

    /* try a small domain buffer */
    dom_sizeW = 1;
    acc_sizeW = MAX_PATH;
    accountW[0] = 0;
    ret = LookupAccountSidW(NULL, pUsersSid, accountW, &acc_sizeW, domainW, &dom_sizeW, &use);
    ok(!ret, "LookupAccountSidW() Expected FALSE got TRUE\n");
    ok(GetLastError() == ERROR_INSUFFICIENT_BUFFER,
       "LookupAccountSidW() Expected ERROR_NOT_ENOUGH_MEMORY, got %lu\n", GetLastError());

    /* try a 0 sized domain buffer */
    dom_sizeW = 0;
    acc_sizeW = MAX_PATH;
    accountW[0] = 0;
    LookupAccountSidW(NULL, pUsersSid, accountW, &acc_sizeW, domainW, &dom_sizeW, &use);
    /* this can fail or succeed depending on OS version but the size will always be returned */
    ok(dom_sizeW == real_dom_sizeW + 1,
       "LookupAccountSidW() Expected dom_size = %lu, got %lu\n",
       real_dom_sizeW + 1, dom_sizeW);

    /* try a 0 sized domain buffer */
    dom_sizeW = 0;
    acc_sizeW = MAX_PATH;
    LookupAccountSidW(NULL, pUsersSid, accountW, &acc_sizeW, NULL, &dom_sizeW, &use);
    /* this can fail or succeed depending on OS version but the size will always be returned */
    ok(dom_sizeW == real_dom_sizeW + 1,
       "LookupAccountSidW() Expected dom_size = %lu, got %lu\n",
       real_dom_sizeW + 1, dom_sizeW);

    acc_sizeW = dom_sizeW = use = 0;
    SetLastError(0xdeadbeef);
    ret = LookupAccountSidW(NULL, pUsersSid, NULL, &acc_sizeW, NULL, &dom_sizeW, &use);
    error = GetLastError();
    ok(!ret, "LookupAccountSidW failed %lu\n", GetLastError());
    ok(error == ERROR_INSUFFICIENT_BUFFER, "expected ERROR_INSUFFICIENT_BUFFER, got %lu\n", error);
    ok(acc_sizeW, "expected non-zero account size\n");
    ok(dom_sizeW, "expected non-zero domain size\n");
    ok(!use, "expected zero use %u\n", use);

    FreeSid(pUsersSid);

    /* Test LookupAccountSid with Sid retrieved from token information.
     This assumes this process is running under the account of the current user.*/
    ret = OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY|TOKEN_DUPLICATE, &hToken);
    ok(ret, "OpenProcessToken failed with error %ld\n", GetLastError());
    ret = GetTokenInformation(hToken, TokenUser, NULL, 0, &cbti);
    ok(!ret, "GetTokenInformation failed with error %ld\n", GetLastError());
    ptiUser = malloc(cbti);
    if (GetTokenInformation(hToken, TokenUser, ptiUser, cbti, &cbti))
    {
        acc_sizeA = dom_sizeA = MAX_PATH;
        ret = LookupAccountSidA(NULL, ptiUser->User.Sid, accountA, &acc_sizeA, domainA, &dom_sizeA, &use);
        ok(ret, "LookupAccountSidA() Expected TRUE, got FALSE\n");
        user_sizeA = MAX_PATH;
        ret = GetUserNameA(usernameA , &user_sizeA);
        ok(ret, "GetUserNameA() Expected TRUE, got FALSE\n");
        ok(lstrcmpA(usernameA, accountA) == 0, "LookupAccountSidA() Expected account name: %s got: %s\n", usernameA, accountA );
    }
    free(ptiUser);

    trace("Well Known SIDs:\n");
    for (i = 0; i <= 60; i++)
    {
        size = SECURITY_MAX_SID_SIZE;
        if (CreateWellKnownSid(i, NULL, &max_sid.sid, &size))
        {
            if (ConvertSidToStringSidA(&max_sid.sid, &str_sidA))
            {
                acc_sizeA = MAX_PATH;
                dom_sizeA = MAX_PATH;
                if (LookupAccountSidA(NULL, &max_sid.sid, accountA, &acc_sizeA, domainA, &dom_sizeA, &use))
                    trace(" %d: %s %s\\%s %d\n", i, str_sidA, domainA, accountA, use);
                LocalFree(str_sidA);
            }
        }
        else
        {
            if (GetLastError() != ERROR_INVALID_PARAMETER)
                trace(" CreateWellKnownSid(%d) failed: %ld\n", i, GetLastError());
            else
                trace(" %d: not supported\n", i);
        }
    }

    ZeroMemory(&object_attributes, sizeof(object_attributes));
    object_attributes.Length = sizeof(object_attributes);

    status = LsaOpenPolicy( NULL, &object_attributes, POLICY_ALL_ACCESS, &handle);
    ok(status == STATUS_SUCCESS || status == STATUS_ACCESS_DENIED,
       "LsaOpenPolicy(POLICY_ALL_ACCESS) returned 0x%08lx\n", status);

    /* try a more restricted access mask if necessary */
    if (status == STATUS_ACCESS_DENIED) {
        trace("LsaOpenPolicy(POLICY_ALL_ACCESS) failed, trying POLICY_VIEW_LOCAL_INFORMATION\n");
        status = LsaOpenPolicy( NULL, &object_attributes, POLICY_VIEW_LOCAL_INFORMATION, &handle);
        ok(status == STATUS_SUCCESS, "LsaOpenPolicy(POLICY_VIEW_LOCAL_INFORMATION) returned 0x%08lx\n", status);
    }

    if (status == STATUS_SUCCESS)
    {
        PPOLICY_ACCOUNT_DOMAIN_INFO info;
        status = LsaQueryInformationPolicy(handle, PolicyAccountDomainInformation, (PVOID*)&info);
        ok(status == STATUS_SUCCESS, "LsaQueryInformationPolicy() failed, returned 0x%08lx\n", status);
        if (status == STATUS_SUCCESS)
        {
            ok(info->DomainSid!=0, "LsaQueryInformationPolicy(PolicyAccountDomainInformation) missing SID\n");
            if (info->DomainSid)
            {
                int count = *GetSidSubAuthorityCount(info->DomainSid);
                CopySid(GetSidLengthRequired(count), &max_sid, info->DomainSid);
                test_sid_str((PSID)&max_sid.sid);
                max_sid.sid.SubAuthority[count] = DOMAIN_USER_RID_ADMIN;
                max_sid.sid.SubAuthorityCount = count + 1;
                test_sid_str((PSID)&max_sid.sid);
                max_sid.sid.SubAuthority[count] = DOMAIN_USER_RID_GUEST;
                test_sid_str((PSID)&max_sid.sid);
                max_sid.sid.SubAuthority[count] = DOMAIN_GROUP_RID_ADMINS;
                test_sid_str((PSID)&max_sid.sid);
                max_sid.sid.SubAuthority[count] = DOMAIN_GROUP_RID_USERS;
                test_sid_str((PSID)&max_sid.sid);
                max_sid.sid.SubAuthority[count] = DOMAIN_GROUP_RID_GUESTS;
                test_sid_str((PSID)&max_sid.sid);
                max_sid.sid.SubAuthority[count] = DOMAIN_GROUP_RID_COMPUTERS;
                test_sid_str((PSID)&max_sid.sid);
                max_sid.sid.SubAuthority[count] = DOMAIN_GROUP_RID_CONTROLLERS;
                test_sid_str((PSID)&max_sid.sid);
                max_sid.sid.SubAuthority[count] = DOMAIN_GROUP_RID_CERT_ADMINS;
                test_sid_str((PSID)&max_sid.sid);
                max_sid.sid.SubAuthority[count] = DOMAIN_GROUP_RID_SCHEMA_ADMINS;
                test_sid_str((PSID)&max_sid.sid);
                max_sid.sid.SubAuthority[count] = DOMAIN_GROUP_RID_ENTERPRISE_ADMINS;
                test_sid_str((PSID)&max_sid.sid);
                max_sid.sid.SubAuthority[count] = DOMAIN_GROUP_RID_POLICY_ADMINS;
                test_sid_str((PSID)&max_sid.sid);
                max_sid.sid.SubAuthority[count] = DOMAIN_ALIAS_RID_RAS_SERVERS;
                test_sid_str((PSID)&max_sid.sid);
                max_sid.sid.SubAuthority[count] = 1000;	/* first user account */
                test_sid_str((PSID)&max_sid.sid);
            }

            LsaFreeMemory(info);
        }

        status = LsaClose(handle);
        ok(status == STATUS_SUCCESS, "LsaClose() failed, returned 0x%08lx\n", status);
    }
}

static BOOL get_sid_info(PSID psid, LPSTR *user, LPSTR *dom)
{
    static CHAR account[UNLEN + 1];
    static CHAR domain[UNLEN + 1];
    DWORD size, dom_size;
    SID_NAME_USE use;

    *user = account;
    *dom = domain;

    size = dom_size = UNLEN + 1;
    account[0] = '\0';
    domain[0] = '\0';
    SetLastError(0xdeadbeef);
    return LookupAccountSidA(NULL, psid, account, &size, domain, &dom_size, &use);
}

static void check_wellknown_name(const char* name, WELL_KNOWN_SID_TYPE result)
{
    SID_IDENTIFIER_AUTHORITY ident = { SECURITY_NT_AUTHORITY };
    PSID domainsid = NULL;
    char wk_sid[SECURITY_MAX_SID_SIZE];
    DWORD cb;

    DWORD sid_size, domain_size;
    SID_NAME_USE sid_use;
    LPSTR domain, account, sid_domain, wk_domain, wk_account;
    PSID psid;
    BOOL ret ,ret2;

    sid_size = 0;
    domain_size = 0;
    ret = LookupAccountNameA(NULL, name, NULL, &sid_size, NULL, &domain_size, &sid_use);
    ok(!ret, " %s Should have failed to lookup account name\n", name);
    psid = malloc(sid_size);
    domain = malloc(domain_size);
    ret = LookupAccountNameA(NULL, name, psid, &sid_size, domain, &domain_size, &sid_use);

    if (!result)
    {
        ok(!ret, " %s Should have failed to lookup account name\n",name);
        goto cleanup;
    }

    AllocateAndInitializeSid(&ident, 6, SECURITY_NT_NON_UNIQUE, 12, 23, 34, 45, 56, 0, 0, &domainsid);
    cb = sizeof(wk_sid);
    if (!CreateWellKnownSid(result, domainsid, wk_sid, &cb))
    {
        win_skip("SID %i is not available on the system\n",result);
        goto cleanup;
    }

    ret2 = get_sid_info(wk_sid, &wk_account, &wk_domain);
    if (!ret2 && GetLastError() == ERROR_NONE_MAPPED)
    {
        win_skip("CreateWellKnownSid() succeeded but the account '%s' is not present (W2K)\n", name);
        goto cleanup;
    }

    get_sid_info(psid, &account, &sid_domain);

    ok(ret, "Failed to lookup account name %s\n",name);
    ok(sid_size != 0, "sid_size was zero\n");

    ok(EqualSid(psid,wk_sid),"%s Sid %s fails to match well known sid %s!\n",
       name, debugstr_sid(psid), debugstr_sid(wk_sid));

    ok(!lstrcmpA(account, wk_account), "Expected %s , got %s\n", account, wk_account);
    ok(!lstrcmpA(domain, wk_domain), "Expected %s, got %s\n", wk_domain, domain);
    ok(sid_use == SidTypeWellKnownGroup , "Expected Use (5), got %d\n", sid_use);

cleanup:
    FreeSid(domainsid);
    free(psid);
    free(domain);
}

static void test_LookupAccountName(void)
{
    DWORD sid_size, domain_size, user_size;
    DWORD sid_save, domain_save;
    CHAR user_name[UNLEN + 1];
    CHAR computer_name[UNLEN + 1];
    SID_NAME_USE sid_use;
    LPSTR domain, account, sid_dom;
    PSID psid;
    BOOL ret;

    /* native crashes if (assuming all other parameters correct):
     *  - peUse is NULL
     *  - Sid is NULL and cbSid is > 0
     *  - cbSid or cchReferencedDomainName are NULL
     *  - ReferencedDomainName is NULL and cchReferencedDomainName is the correct size
     */

    user_size = UNLEN + 1;
    SetLastError(0xdeadbeef);
    ret = GetUserNameA(user_name, &user_size);
    ok(ret, "Failed to get user name : %ld\n", GetLastError());

    /* get sizes */
    sid_size = 0;
    domain_size = 0;
    sid_use = 0xcafebabe;
    SetLastError(0xdeadbeef);
    ret = LookupAccountNameA(NULL, user_name, NULL, &sid_size, NULL, &domain_size, &sid_use);
    if(!ret && (GetLastError() == ERROR_CALL_NOT_IMPLEMENTED))
    {
        win_skip("LookupAccountNameA is not implemented\n");
        return;
    }
    ok(!ret, "Expected 0, got %d\n", ret);
    ok(GetLastError() == ERROR_INSUFFICIENT_BUFFER,
       "Expected ERROR_INSUFFICIENT_BUFFER, got %ld\n", GetLastError());
    ok(sid_size != 0, "Expected non-zero sid size\n");
    ok(domain_size != 0, "Expected non-zero domain size\n");
    ok(sid_use == (SID_NAME_USE)0xcafebabe, "Expected 0xcafebabe, got %d\n", sid_use);

    sid_save = sid_size;
    domain_save = domain_size;

    psid = malloc(sid_size);
    domain = malloc(domain_size);

    /* try valid account name */
    ret = LookupAccountNameA(NULL, user_name, psid, &sid_size, domain, &domain_size, &sid_use);
    get_sid_info(psid, &account, &sid_dom);
    ok(ret, "Failed to lookup account name\n");
    ok(sid_size == GetLengthSid(psid), "Expected %ld, got %ld\n", GetLengthSid(psid), sid_size);
    ok(!lstrcmpA(account, user_name), "Expected %s, got %s\n", user_name, account);
    ok(!lstrcmpiA(domain, sid_dom), "Expected %s, got %s\n", sid_dom, domain);
    ok(domain_size == domain_save - 1, "Expected %ld, got %ld\n", domain_save - 1, domain_size);
    ok(strlen(domain) == domain_size, "Expected %d, got %ld\n", lstrlenA(domain), domain_size);
    ok(sid_use == SidTypeUser, "Expected SidTypeUser (%d), got %d\n", SidTypeUser, sid_use);
    domain_size = domain_save;
    sid_size = sid_save;

    if (PRIMARYLANGID(GetSystemDefaultLangID()) != LANG_ENGLISH)
    {
        skip("Non-English locale (test with hardcoded 'Everyone')\n");
    }
    else
    {
        ret = LookupAccountNameA(NULL, "Everyone", psid, &sid_size, domain, &domain_size, &sid_use);
        get_sid_info(psid, &account, &sid_dom);
        ok(ret, "Failed to lookup account name\n");
        ok(sid_size != 0, "sid_size was zero\n");
        ok(!lstrcmpA(account, "Everyone"), "Expected Everyone, got %s\n", account);
        ok(!lstrcmpiA(domain, sid_dom), "Expected %s, got %s\n", sid_dom, domain);
        ok(domain_size == 0, "Expected 0, got %ld\n", domain_size);
        ok(strlen(domain) == domain_size, "Expected %d, got %ld\n", lstrlenA(domain), domain_size);
        ok(sid_use == SidTypeWellKnownGroup, "Expected SidTypeWellKnownGroup (%d), got %d\n", SidTypeWellKnownGroup, sid_use);
        domain_size = domain_save;
    }

    /* NULL Sid with zero sid size */
    SetLastError(0xdeadbeef);
    sid_size = 0;
    ret = LookupAccountNameA(NULL, user_name, NULL, &sid_size, domain, &domain_size, &sid_use);
    ok(!ret, "Expected 0, got %d\n", ret);
    ok(GetLastError() == ERROR_INSUFFICIENT_BUFFER,
       "Expected ERROR_INSUFFICIENT_BUFFER, got %ld\n", GetLastError());
    ok(sid_size == sid_save, "Expected %ld, got %ld\n", sid_save, sid_size);
    ok(domain_size == domain_save, "Expected %ld, got %ld\n", domain_save, domain_size);

    /* try cchReferencedDomainName - 1 */
    SetLastError(0xdeadbeef);
    domain_size--;
    ret = LookupAccountNameA(NULL, user_name, NULL, &sid_size, domain, &domain_size, &sid_use);
    ok(!ret, "Expected 0, got %d\n", ret);
    ok(GetLastError() == ERROR_INSUFFICIENT_BUFFER,
       "Expected ERROR_INSUFFICIENT_BUFFER, got %ld\n", GetLastError());
    ok(sid_size == sid_save, "Expected %ld, got %ld\n", sid_save, sid_size);
    ok(domain_size == domain_save, "Expected %ld, got %ld\n", domain_save, domain_size);

    /* NULL ReferencedDomainName with zero domain name size */
    SetLastError(0xdeadbeef);
    domain_size = 0;
    ret = LookupAccountNameA(NULL, user_name, psid, &sid_size, NULL, &domain_size, &sid_use);
    ok(!ret, "Expected 0, got %d\n", ret);
    ok(GetLastError() == ERROR_INSUFFICIENT_BUFFER,
       "Expected ERROR_INSUFFICIENT_BUFFER, got %ld\n", GetLastError());
    ok(sid_size == sid_save, "Expected %ld, got %ld\n", sid_save, sid_size);
    ok(domain_size == domain_save, "Expected %ld, got %ld\n", domain_save, domain_size);

    free(psid);
    free(domain);

    /* get sizes for NULL account name */
    sid_size = 0;
    domain_size = 0;
    sid_use = 0xcafebabe;
    SetLastError(0xdeadbeef);
    ret = LookupAccountNameA(NULL, NULL, NULL, &sid_size, NULL, &domain_size, &sid_use);
    ok(!ret, "Expected 0, got %d\n", ret);
    ok(GetLastError() == ERROR_INSUFFICIENT_BUFFER,
       "Expected ERROR_INSUFFICIENT_BUFFER, got %ld\n", GetLastError());
    ok(sid_size != 0, "Expected non-zero sid size\n");
    ok(domain_size != 0, "Expected non-zero domain size\n");
    ok(sid_use == (SID_NAME_USE)0xcafebabe, "Expected 0xcafebabe, got %d\n", sid_use);

    psid = malloc(sid_size);
    domain = malloc(domain_size);

    /* try NULL account name */
    ret = LookupAccountNameA(NULL, NULL, psid, &sid_size, domain, &domain_size, &sid_use);
    get_sid_info(psid, &account, &sid_dom);
    ok(ret, "Failed to lookup account name\n");
    /* Using a fixed string will not work on different locales */
    ok(!lstrcmpiA(account, domain),
       "Got %s for account and %s for domain, these should be the same\n", account, domain);
    ok(sid_use == SidTypeDomain, "Expected SidTypeDomain (%d), got %d\n", SidTypeDomain, sid_use);

    free(psid);
    free(domain);

    /* try an invalid account name */
    SetLastError(0xdeadbeef);
    sid_size = 0;
    domain_size = 0;
    ret = LookupAccountNameA(NULL, "oogabooga", NULL, &sid_size, NULL, &domain_size, &sid_use);
    ok(!ret, "Expected 0, got %d\n", ret);
    ok(GetLastError() == ERROR_NONE_MAPPED ||
       broken(GetLastError() == ERROR_TRUSTED_RELATIONSHIP_FAILURE),
       "Expected ERROR_NONE_MAPPED, got %ld\n", GetLastError());
    ok(sid_size == 0, "Expected 0, got %ld\n", sid_size);
    ok(domain_size == 0, "Expected 0, got %ld\n", domain_size);

    /* try an invalid system name */
    SetLastError(0xdeadbeef);
    sid_size = 0;
    domain_size = 0;
    ret = LookupAccountNameA("deepthought", NULL, NULL, &sid_size, NULL, &domain_size, &sid_use);
    ok(!ret, "Expected 0, got %d\n", ret);
    ok(GetLastError() == RPC_S_SERVER_UNAVAILABLE || GetLastError() == RPC_S_INVALID_NET_ADDR /* Vista */,
       "Expected RPC_S_SERVER_UNAVAILABLE or RPC_S_INVALID_NET_ADDR, got %ld\n", GetLastError());
    ok(sid_size == 0, "Expected 0, got %ld\n", sid_size);
    ok(domain_size == 0, "Expected 0, got %ld\n", domain_size);

    /* try with the computer name as the account name */
    domain_size = sizeof(computer_name);
    GetComputerNameA(computer_name, &domain_size);
    sid_size = 0;
    domain_size = 0;
    ret = LookupAccountNameA(NULL, computer_name, NULL, &sid_size, NULL, &domain_size, &sid_use);
    ok(!ret && (GetLastError() == ERROR_INSUFFICIENT_BUFFER ||
       GetLastError() == ERROR_NONE_MAPPED /* in a domain */ ||
       broken(GetLastError() == ERROR_TRUSTED_DOMAIN_FAILURE) ||
       broken(GetLastError() == ERROR_TRUSTED_RELATIONSHIP_FAILURE)),
       "LookupAccountNameA failed: %ld\n", GetLastError());
    if (GetLastError() == ERROR_INSUFFICIENT_BUFFER)
    {
        psid = malloc(sid_size);
        domain = malloc(domain_size);
        ret = LookupAccountNameA(NULL, computer_name, psid, &sid_size, domain, &domain_size, &sid_use);
        ok(ret, "LookupAccountNameA failed: %ld\n", GetLastError());
        ok(sid_use == SidTypeDomain ||
           (sid_use == SidTypeUser && ! strcmp(computer_name, user_name)), "expected SidTypeDomain for %s, got %d\n", computer_name, sid_use);
        free(domain);
        free(psid);
    }

    /* Well Known names */
    if (PRIMARYLANGID(GetSystemDefaultLangID()) != LANG_ENGLISH)
    {
        skip("Non-English locale (skipping well known name creation tests)\n");
        return;
    }

    check_wellknown_name("LocalService", WinLocalServiceSid);
    check_wellknown_name("Local Service", WinLocalServiceSid);
    /* 2 spaces */
    check_wellknown_name("Local  Service", 0);
    check_wellknown_name("NetworkService", WinNetworkServiceSid);
    check_wellknown_name("Network Service", WinNetworkServiceSid);

    /* example of some names where the spaces are not optional */
    check_wellknown_name("Terminal Server User", WinTerminalServerSid);
    check_wellknown_name("TerminalServer User", 0);
    check_wellknown_name("TerminalServerUser", 0);
    check_wellknown_name("Terminal ServerUser", 0);

    check_wellknown_name("enterprise domain controllers",WinEnterpriseControllersSid);
    check_wellknown_name("enterprisedomain controllers", 0);
    check_wellknown_name("enterprise domaincontrollers", 0);
    check_wellknown_name("enterprisedomaincontrollers", 0);

    /* case insensitivity */
    check_wellknown_name("lOCAlServICE", WinLocalServiceSid);

    /* fully qualified account names */
    check_wellknown_name("NT AUTHORITY\\LocalService", WinLocalServiceSid);
    check_wellknown_name("nt authority\\Network Service", WinNetworkServiceSid);
    check_wellknown_name("nt authority test\\Network Service", 0);
    check_wellknown_name("Dummy\\Network Service", 0);
    check_wellknown_name("ntauthority\\Network Service", 0);
}

static void test_security_descriptor(void)
{
    SECURITY_DESCRIPTOR sd, *sd_rel, *sd_rel2, *sd_abs;
    char buf[8192];
    DWORD size, size_dacl, size_sacl, size_owner, size_group;
    BOOL isDefault, isPresent, ret;
    PACL pacl, dacl, sacl;
    PSID psid, owner, group;

    SetLastError(0xdeadbeef);
    ret = InitializeSecurityDescriptor(&sd, SECURITY_DESCRIPTOR_REVISION);
    if (ret && GetLastError() == ERROR_CALL_NOT_IMPLEMENTED)
    {
        win_skip("InitializeSecurityDescriptor is not implemented\n");
        return;
    }

    ok(GetSecurityDescriptorOwner(&sd, &psid, &isDefault), "GetSecurityDescriptorOwner failed\n");
    expect_eq(psid, NULL, PSID, "%p");
    expect_eq(isDefault, FALSE, BOOL, "%d");
    sd.Control |= SE_DACL_PRESENT | SE_SACL_PRESENT;

    SetLastError(0xdeadbeef);
    size = 5;
    expect_eq(MakeSelfRelativeSD(&sd, buf, &size), FALSE, BOOL, "%d");
    expect_eq(GetLastError(), (DWORD)ERROR_INSUFFICIENT_BUFFER, DWORD, "%lu");
    ok(size > 5, "Size not increased\n");
    if (size <= 8192)
    {
        expect_eq(MakeSelfRelativeSD(&sd, buf, &size), TRUE, BOOL, "%d");
        ok(GetSecurityDescriptorOwner(&sd, &psid, &isDefault), "GetSecurityDescriptorOwner failed\n");
        expect_eq(psid, NULL, PSID, "%p");
        expect_eq(isDefault, FALSE, BOOL, "%d");
        ok(GetSecurityDescriptorGroup(&sd, &psid, &isDefault), "GetSecurityDescriptorGroup failed\n");
        expect_eq(psid, NULL, PSID, "%p");
        expect_eq(isDefault, FALSE, BOOL, "%d");
        ok(GetSecurityDescriptorDacl(&sd, &isPresent, &pacl, &isDefault), "GetSecurityDescriptorDacl failed\n");
        expect_eq(isPresent, TRUE, BOOL, "%d");
        expect_eq(psid, NULL, PSID, "%p");
        expect_eq(isDefault, FALSE, BOOL, "%d");
        ok(GetSecurityDescriptorSacl(&sd, &isPresent, &pacl, &isDefault), "GetSecurityDescriptorSacl failed\n");
        expect_eq(isPresent, TRUE, BOOL, "%d");
        expect_eq(psid, NULL, PSID, "%p");
        expect_eq(isDefault, FALSE, BOOL, "%d");
    }

    ret = ConvertStringSecurityDescriptorToSecurityDescriptorA(
        "O:SYG:S-1-5-21-93476-23408-4576D:(A;NP;GAGXGWGR;;;SU)(A;IOID;CCDC;;;SU)"
        "(D;OICI;0xffffffff;;;S-1-5-21-93476-23408-4576)S:(AU;OICINPIOIDSAFA;CCDCLCSWRPRC;;;SU)"
        "(AU;NPSA;0x12019f;;;SU)", SDDL_REVISION_1, (void **)&sd_rel, NULL);
    ok(ret, "got %lu\n", GetLastError());

    size = 0;
    ret = MakeSelfRelativeSD(sd_rel, NULL, &size);
    todo_wine ok(!ret && GetLastError() == ERROR_BAD_DESCRIPTOR_FORMAT, "got %lu\n", GetLastError());

    /* convert to absolute form */
    size = size_dacl = size_sacl = size_owner = size_group = 0;
    ret = MakeAbsoluteSD(sd_rel, NULL, &size, NULL, &size_dacl, NULL, &size_sacl, NULL, &size_owner, NULL,
                         &size_group);
    ok(!ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER, "got %lu\n", GetLastError());

    sd_abs = malloc(size + size_dacl + size_sacl + size_owner + size_group);
    dacl = (PACL)(sd_abs + 1);
    sacl = (PACL)((char *)dacl + size_dacl);
    owner = (PSID)((char *)sacl + size_sacl);
    group = (PSID)((char *)owner + size_owner);
    ret = MakeAbsoluteSD(sd_rel, sd_abs, &size, dacl, &size_dacl, sacl, &size_sacl, owner, &size_owner,
                         group, &size_group);
    ok(ret, "got %lu\n", GetLastError());

    size = 0;
    ret = MakeSelfRelativeSD(sd_abs, NULL, &size);
    ok(!ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER, "got %lu\n", GetLastError());
    ok(size == 184, "got %lu\n", size);

    size += 4;
    sd_rel2 = malloc(size);
    ret = MakeSelfRelativeSD(sd_abs, sd_rel2, &size);
    ok(ret, "got %lu\n", GetLastError());
    ok(size == 188, "got %lu\n", size);

    free(sd_abs);
    free(sd_rel2);
    LocalFree(sd_rel);
}

#define TEST_GRANTED_ACCESS(a,b) test_granted_access(a,b,0,__LINE__)
#define TEST_GRANTED_ACCESS2(a,b,c) test_granted_access(a,b,c,__LINE__)
static void test_granted_access(HANDLE handle, ACCESS_MASK access,
                                ACCESS_MASK alt, int line)
{
    OBJECT_BASIC_INFORMATION obj_info;
    NTSTATUS status;

    status = NtQueryObject( handle, ObjectBasicInformation, &obj_info,
                            sizeof(obj_info), NULL );
    ok_(__FILE__, line)(!status, "NtQueryObject with err: %08lx\n", status);
    if (alt)
        ok_(__FILE__, line)(obj_info.GrantedAccess == access ||
            obj_info.GrantedAccess == alt, "Granted access should be 0x%08lx "
            "or 0x%08lx, instead of 0x%08lx\n", access, alt, obj_info.GrantedAccess);
    else
        ok_(__FILE__, line)(obj_info.GrantedAccess == access, "Granted access should "
            "be 0x%08lx, instead of 0x%08lx\n", access, obj_info.GrantedAccess);
}

#define CHECK_SET_SECURITY(o,i,e) \
    do{ \
        BOOL res_; \
        DWORD err; \
        SetLastError( 0xdeadbeef ); \
        res_ = SetKernelObjectSecurity( o, i, SecurityDescriptor ); \
        err = GetLastError(); \
        if (e == ERROR_SUCCESS) \
            ok(res_, "SetKernelObjectSecurity failed with %ld\n", err); \
        else \
            ok(!res_ && err == e, "SetKernelObjectSecurity should have failed " \
               "with %s, instead of %ld\n", #e, err); \
    }while(0)

static void test_process_security(void)
{
    BOOL res;
    PTOKEN_USER user;
    PTOKEN_OWNER owner;
    PTOKEN_PRIMARY_GROUP group;
    PSID AdminSid = NULL, UsersSid = NULL, UserSid = NULL;
    PACL Acl = NULL, ThreadAcl = NULL;
    SECURITY_DESCRIPTOR *SecurityDescriptor = NULL, *ThreadSecurityDescriptor = NULL;
    char buffer[MAX_PATH], account[MAX_PATH], domain[MAX_PATH];
    PROCESS_INFORMATION info;
    STARTUPINFOA startup;
    SECURITY_ATTRIBUTES psa, tsa;
    HANDLE token, event;
    DWORD size, acc_size, dom_size, ret;
    SID_IDENTIFIER_AUTHORITY SIDAuthWorld = { SECURITY_WORLD_SID_AUTHORITY };
    PSID EveryoneSid = NULL;
    SID_NAME_USE use;

    Acl = malloc(256);
    res = InitializeAcl(Acl, 256, ACL_REVISION);
    if (!res && GetLastError() == ERROR_CALL_NOT_IMPLEMENTED)
    {
        win_skip("ACLs not implemented - skipping tests\n");
        free(Acl);
        return;
    }
    ok(res, "InitializeAcl failed with error %ld\n", GetLastError());

    res = AllocateAndInitializeSid( &SIDAuthWorld, 1, SECURITY_WORLD_RID, 0, 0, 0, 0, 0, 0, 0, &EveryoneSid);
    ok(res, "AllocateAndInitializeSid failed with error %ld\n", GetLastError());

    /* get owner from the token we might be running as a user not admin */
    res = OpenProcessToken( GetCurrentProcess(), MAXIMUM_ALLOWED, &token );
    ok(res, "OpenProcessToken failed with error %ld\n", GetLastError());
    if (!res)
    {
        free(Acl);
        return;
    }

    res = GetTokenInformation( token, TokenOwner, NULL, 0, &size );
    ok(!res, "Expected failure, got %d\n", res);
    ok(GetLastError() == ERROR_INSUFFICIENT_BUFFER,
       "Expected ERROR_INSUFFICIENT_BUFFER, got %ld\n", GetLastError());

    owner = malloc(size);
    res = GetTokenInformation( token, TokenOwner, owner, size, &size );
    ok(res, "GetTokenInformation failed with error %ld\n", GetLastError());
    AdminSid = owner->Owner;
    test_sid_str(AdminSid);

    res = GetTokenInformation( token, TokenPrimaryGroup, NULL, 0, &size );
    ok(!res, "Expected failure, got %d\n", res);
    ok(GetLastError() == ERROR_INSUFFICIENT_BUFFER,
       "Expected ERROR_INSUFFICIENT_BUFFER, got %ld\n", GetLastError());

    group = malloc(size);
    res = GetTokenInformation( token, TokenPrimaryGroup, group, size, &size );
    ok(res, "GetTokenInformation failed with error %ld\n", GetLastError());
    UsersSid = group->PrimaryGroup;
    test_sid_str(UsersSid);

    acc_size = sizeof(account);
    dom_size = sizeof(domain);
    ret = LookupAccountSidA( NULL, UsersSid, account, &acc_size, domain, &dom_size, &use );
    ok(ret, "LookupAccountSid failed with %ld\n", ret);
    ok(use == SidTypeGroup, "expect SidTypeGroup, got %d\n", use);
    if (PRIMARYLANGID(GetSystemDefaultLangID()) != LANG_ENGLISH)
        skip("Non-English locale (test with hardcoded 'None')\n");
    else
        ok(!strcmp(account, "None"), "expect None, got %s\n", account);

    res = GetTokenInformation( token, TokenUser, NULL, 0, &size );
    ok(!res, "Expected failure, got %d\n", res);
    ok(GetLastError() == ERROR_INSUFFICIENT_BUFFER,
       "Expected ERROR_INSUFFICIENT_BUFFER, got %ld\n", GetLastError());

    user = malloc(size);
    res = GetTokenInformation( token, TokenUser, user, size, &size );
    ok(res, "GetTokenInformation failed with error %ld\n", GetLastError());
    UserSid = user->User.Sid;
    test_sid_str(UserSid);
    ok(EqualPrefixSid(UsersSid, UserSid), "TokenPrimaryGroup Sid and TokenUser Sid don't match.\n");

    CloseHandle( token );
    if (!res)
    {
        free(group);
        free(owner);
        free(user);
        free(Acl);
        return;
    }

    res = AddAccessDeniedAce(Acl, ACL_REVISION, PROCESS_VM_READ, AdminSid);
    ok(res, "AddAccessDeniedAce failed with error %ld\n", GetLastError());
    res = AddAccessAllowedAce(Acl, ACL_REVISION, PROCESS_ALL_ACCESS, AdminSid);
    ok(res, "AddAccessAllowedAce failed with error %ld\n", GetLastError());

    SecurityDescriptor = malloc(SECURITY_DESCRIPTOR_MIN_LENGTH);
    res = InitializeSecurityDescriptor(SecurityDescriptor, SECURITY_DESCRIPTOR_REVISION);
    ok(res, "InitializeSecurityDescriptor failed with error %ld\n", GetLastError());

    event = CreateEventA( NULL, TRUE, TRUE, "test_event" );
    ok(event != NULL, "CreateEvent %ld\n", GetLastError());

    SecurityDescriptor->Revision = 0;
    CHECK_SET_SECURITY( event, OWNER_SECURITY_INFORMATION, ERROR_UNKNOWN_REVISION );
    SecurityDescriptor->Revision = SECURITY_DESCRIPTOR_REVISION;

    CHECK_SET_SECURITY( event, OWNER_SECURITY_INFORMATION, ERROR_INVALID_SECURITY_DESCR );
    CHECK_SET_SECURITY( event, GROUP_SECURITY_INFORMATION, ERROR_INVALID_SECURITY_DESCR );
    CHECK_SET_SECURITY( event, SACL_SECURITY_INFORMATION, ERROR_ACCESS_DENIED );
    CHECK_SET_SECURITY( event, DACL_SECURITY_INFORMATION, ERROR_SUCCESS );
    /* NULL DACL is valid and means that everyone has access */
    SecurityDescriptor->Control |= SE_DACL_PRESENT;
    CHECK_SET_SECURITY( event, DACL_SECURITY_INFORMATION, ERROR_SUCCESS );

    /* Set owner and group and dacl */
    res = SetSecurityDescriptorOwner(SecurityDescriptor, AdminSid, FALSE);
    ok(res, "SetSecurityDescriptorOwner failed with error %ld\n", GetLastError());
    CHECK_SET_SECURITY( event, OWNER_SECURITY_INFORMATION, ERROR_SUCCESS );
    test_owner_equal( event, AdminSid, __LINE__ );

    res = SetSecurityDescriptorGroup(SecurityDescriptor, EveryoneSid, FALSE);
    ok(res, "SetSecurityDescriptorGroup failed with error %ld\n", GetLastError());
    CHECK_SET_SECURITY( event, GROUP_SECURITY_INFORMATION, ERROR_SUCCESS );
    test_group_equal( event, EveryoneSid, __LINE__ );

    res = SetSecurityDescriptorDacl(SecurityDescriptor, TRUE, Acl, FALSE);
    ok(res, "SetSecurityDescriptorDacl failed with error %ld\n", GetLastError());
    CHECK_SET_SECURITY( event, DACL_SECURITY_INFORMATION, ERROR_SUCCESS );
    /* setting a dacl should not change the owner or group */
    test_owner_equal( event, AdminSid, __LINE__ );
    test_group_equal( event, EveryoneSid, __LINE__ );

    /* Test again with a different SID in case the previous SID also happens to
     * be the one that is incorrectly replacing the group. */
    res = SetSecurityDescriptorGroup(SecurityDescriptor, UsersSid, FALSE);
    ok(res, "SetSecurityDescriptorGroup failed with error %ld\n", GetLastError());
    CHECK_SET_SECURITY( event, GROUP_SECURITY_INFORMATION, ERROR_SUCCESS );
    test_group_equal( event, UsersSid, __LINE__ );

    res = SetSecurityDescriptorDacl(SecurityDescriptor, TRUE, Acl, FALSE);
    ok(res, "SetSecurityDescriptorDacl failed with error %ld\n", GetLastError());
    CHECK_SET_SECURITY( event, DACL_SECURITY_INFORMATION, ERROR_SUCCESS );
    test_group_equal( event, UsersSid, __LINE__ );

    sprintf(buffer, "%s security test", myARGV[0]);
    memset(&startup, 0, sizeof(startup));
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESHOWWINDOW;
    startup.wShowWindow = SW_SHOWNORMAL;

    psa.nLength = sizeof(psa);
    psa.lpSecurityDescriptor = SecurityDescriptor;
    psa.bInheritHandle = TRUE;

    ThreadSecurityDescriptor = malloc( SECURITY_DESCRIPTOR_MIN_LENGTH );
    res = InitializeSecurityDescriptor( ThreadSecurityDescriptor, SECURITY_DESCRIPTOR_REVISION );
    ok(res, "InitializeSecurityDescriptor failed with error %ld\n", GetLastError());

    ThreadAcl = malloc( 256 );
    res = InitializeAcl( ThreadAcl, 256, ACL_REVISION );
    ok(res, "InitializeAcl failed with error %ld\n", GetLastError());
    res = AddAccessDeniedAce( ThreadAcl, ACL_REVISION, THREAD_SET_THREAD_TOKEN, AdminSid );
    ok(res, "AddAccessDeniedAce failed with error %ld\n", GetLastError() );
    res = AddAccessAllowedAce( ThreadAcl, ACL_REVISION, THREAD_ALL_ACCESS, AdminSid );
    ok(res, "AddAccessAllowedAce failed with error %ld\n", GetLastError());

    res = SetSecurityDescriptorOwner( ThreadSecurityDescriptor, AdminSid, FALSE );
    ok(res, "SetSecurityDescriptorOwner failed with error %ld\n", GetLastError());
    res = SetSecurityDescriptorGroup( ThreadSecurityDescriptor, UsersSid, FALSE );
    ok(res, "SetSecurityDescriptorGroup failed with error %ld\n", GetLastError());
    res = SetSecurityDescriptorDacl( ThreadSecurityDescriptor, TRUE, ThreadAcl, FALSE );
    ok(res, "SetSecurityDescriptorDacl failed with error %ld\n", GetLastError());

    tsa.nLength = sizeof(tsa);
    tsa.lpSecurityDescriptor = ThreadSecurityDescriptor;
    tsa.bInheritHandle = TRUE;

    /* Doesn't matter what ACL say we should get full access for ourselves */
    res = CreateProcessA( NULL, buffer, &psa, &tsa, FALSE, 0, NULL, NULL, &startup, &info );
    ok(res, "CreateProcess with err:%ld\n", GetLastError());
    TEST_GRANTED_ACCESS2( info.hProcess, PROCESS_ALL_ACCESS_NT4,
                          STANDARD_RIGHTS_ALL | SPECIFIC_RIGHTS_ALL );
    TEST_GRANTED_ACCESS2( info.hThread, THREAD_ALL_ACCESS_NT4,
                          STANDARD_RIGHTS_ALL | SPECIFIC_RIGHTS_ALL );
    wait_child_process( &info );

    FreeSid(EveryoneSid);
    CloseHandle( event );
    free(group);
    free(owner);
    free(user);
    free(Acl);
    free(SecurityDescriptor);
    free(ThreadAcl);
    free(ThreadSecurityDescriptor);
}

static void test_process_security_child(void)
{
    HANDLE handle, handle1;
    BOOL ret;
    DWORD err;

    handle = OpenProcess( PROCESS_TERMINATE, FALSE, GetCurrentProcessId() );
    ok(handle != NULL, "OpenProcess(PROCESS_TERMINATE) with err:%ld\n", GetLastError());
    TEST_GRANTED_ACCESS( handle, PROCESS_TERMINATE );

    ret = DuplicateHandle( GetCurrentProcess(), handle, GetCurrentProcess(),
                           &handle1, 0, TRUE, DUPLICATE_SAME_ACCESS );
    ok(ret, "duplicating handle err:%ld\n", GetLastError());
    TEST_GRANTED_ACCESS( handle1, PROCESS_TERMINATE );

    CloseHandle( handle1 );

    SetLastError( 0xdeadbeef );
    ret = DuplicateHandle( GetCurrentProcess(), handle, GetCurrentProcess(),
                           &handle1, PROCESS_ALL_ACCESS, TRUE, 0 );
    err = GetLastError();
    ok(!ret && err == ERROR_ACCESS_DENIED, "duplicating handle should have failed "
       "with STATUS_ACCESS_DENIED, instead of err:%ld\n", err);

    CloseHandle( handle );

    /* These two should fail - they are denied by ACL */
    handle = OpenProcess( PROCESS_VM_READ, FALSE, GetCurrentProcessId() );
    ok(handle == NULL, "OpenProcess(PROCESS_VM_READ) should have failed\n");
    handle = OpenProcess( PROCESS_ALL_ACCESS, FALSE, GetCurrentProcessId() );
    ok(handle == NULL, "OpenProcess(PROCESS_ALL_ACCESS) should have failed\n");

    /* Documented privilege elevation */
    ret = DuplicateHandle( GetCurrentProcess(), GetCurrentProcess(), GetCurrentProcess(),
                           &handle, 0, TRUE, DUPLICATE_SAME_ACCESS );
    ok(ret, "duplicating handle err:%ld\n", GetLastError());
    TEST_GRANTED_ACCESS2( handle, PROCESS_ALL_ACCESS_NT4,
                          STANDARD_RIGHTS_ALL | SPECIFIC_RIGHTS_ALL );

    CloseHandle( handle );

    /* Same only explicitly asking for all access rights */
    ret = DuplicateHandle( GetCurrentProcess(), GetCurrentProcess(), GetCurrentProcess(),
                           &handle, PROCESS_ALL_ACCESS, TRUE, 0 );
    ok(ret, "duplicating handle err:%ld\n", GetLastError());
    TEST_GRANTED_ACCESS2( handle, PROCESS_ALL_ACCESS_NT4,
                          PROCESS_ALL_ACCESS | PROCESS_QUERY_LIMITED_INFORMATION );
    ret = DuplicateHandle( GetCurrentProcess(), handle, GetCurrentProcess(),
                           &handle1, PROCESS_VM_READ, TRUE, 0 );
    ok(ret, "duplicating handle err:%ld\n", GetLastError());
    TEST_GRANTED_ACCESS( handle1, PROCESS_VM_READ );
    CloseHandle( handle1 );
    CloseHandle( handle );

    /* Test thread security */
    handle = OpenThread( THREAD_TERMINATE, FALSE, GetCurrentThreadId() );
    ok(handle != NULL, "OpenThread(THREAD_TERMINATE) with err:%ld\n", GetLastError());
    TEST_GRANTED_ACCESS( handle, THREAD_TERMINATE );
    CloseHandle( handle );

    handle = OpenThread( THREAD_SET_THREAD_TOKEN, FALSE, GetCurrentThreadId() );
    ok(handle == NULL, "OpenThread(THREAD_SET_THREAD_TOKEN) should have failed\n");
}

static void test_impersonation_level(void)
{
    HANDLE Token, ProcessToken;
    HANDLE Token2;
    DWORD Size;
    TOKEN_PRIVILEGES *Privileges;
    TOKEN_USER *User;
    PRIVILEGE_SET *PrivilegeSet;
    BOOL AccessGranted;
    BOOL ret;
    HKEY hkey;
    DWORD error;

    SetLastError(0xdeadbeef);
    ret = ImpersonateSelf(SecurityAnonymous);
    if(!ret && (GetLastError() == ERROR_CALL_NOT_IMPLEMENTED))
    {
        win_skip("ImpersonateSelf is not implemented\n");
        return;
    }
    ok(ret, "ImpersonateSelf(SecurityAnonymous) failed with error %ld\n", GetLastError());
    ret = OpenThreadToken(GetCurrentThread(), TOKEN_QUERY | TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY_SOURCE | TOKEN_IMPERSONATE | TOKEN_ADJUST_DEFAULT, TRUE, &Token);
    ok(!ret, "OpenThreadToken should have failed\n");
    error = GetLastError();
    ok(error == ERROR_CANT_OPEN_ANONYMOUS, "OpenThreadToken on anonymous token should have returned ERROR_CANT_OPEN_ANONYMOUS instead of %ld\n", error);
    /* can't perform access check when opening object against an anonymous impersonation token */
    todo_wine {
    error = RegOpenKeyExA(HKEY_CURRENT_USER, "Software", 0, KEY_READ, &hkey);
    ok(error == ERROR_INVALID_HANDLE || error == ERROR_CANT_OPEN_ANONYMOUS || error == ERROR_BAD_IMPERSONATION_LEVEL,
       "RegOpenKeyEx failed with %ld\n", error);
    }
    RevertToSelf();

    ret = OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE, &ProcessToken);
    ok(ret, "OpenProcessToken failed with error %ld\n", GetLastError());

    ret = DuplicateTokenEx(ProcessToken,
        TOKEN_QUERY | TOKEN_DUPLICATE | TOKEN_IMPERSONATE, NULL,
        SecurityAnonymous, TokenImpersonation, &Token);
    ok(ret, "DuplicateTokenEx failed with error %ld\n", GetLastError());
    /* can't increase the impersonation level */
    ret = DuplicateToken(Token, SecurityIdentification, &Token2);
    error = GetLastError();
    ok(!ret && error == ERROR_BAD_IMPERSONATION_LEVEL,
        "Duplicating a token and increasing the impersonation level should have failed with ERROR_BAD_IMPERSONATION_LEVEL instead of %ld\n", error);
    /* we can query anything from an anonymous token, including the user */
    ret = GetTokenInformation(Token, TokenUser, NULL, 0, &Size);
    error = GetLastError();
    ok(!ret && error == ERROR_INSUFFICIENT_BUFFER, "GetTokenInformation(TokenUser) should have failed with ERROR_INSUFFICIENT_BUFFER instead of %ld\n", error);
    User = malloc(Size);
    ret = GetTokenInformation(Token, TokenUser, User, Size, &Size);
    ok(ret, "GetTokenInformation(TokenUser) failed with error %ld\n", GetLastError());
    free(User);

    /* PrivilegeCheck fails with SecurityAnonymous level */
    ret = GetTokenInformation(Token, TokenPrivileges, NULL, 0, &Size);
    error = GetLastError();
    ok(!ret && error == ERROR_INSUFFICIENT_BUFFER, "GetTokenInformation(TokenPrivileges) should have failed with ERROR_INSUFFICIENT_BUFFER instead of %ld\n", error);
    Privileges = malloc(Size);
    ret = GetTokenInformation(Token, TokenPrivileges, Privileges, Size, &Size);
    ok(ret, "GetTokenInformation(TokenPrivileges) failed with error %ld\n", GetLastError());

    PrivilegeSet = malloc(FIELD_OFFSET(PRIVILEGE_SET, Privilege[Privileges->PrivilegeCount]));
    PrivilegeSet->PrivilegeCount = Privileges->PrivilegeCount;
    memcpy(PrivilegeSet->Privilege, Privileges->Privileges, PrivilegeSet->PrivilegeCount * sizeof(PrivilegeSet->Privilege[0]));
    PrivilegeSet->Control = PRIVILEGE_SET_ALL_NECESSARY;
    free(Privileges);

    ret = PrivilegeCheck(Token, PrivilegeSet, &AccessGranted);
    error = GetLastError();
    ok(!ret && error == ERROR_BAD_IMPERSONATION_LEVEL, "PrivilegeCheck for SecurityAnonymous token should have failed with ERROR_BAD_IMPERSONATION_LEVEL instead of %ld\n", error);

    CloseHandle(Token);

    ret = ImpersonateSelf(SecurityIdentification);
    ok(ret, "ImpersonateSelf(SecurityIdentification) failed with error %ld\n", GetLastError());
    ret = OpenThreadToken(GetCurrentThread(), TOKEN_QUERY | TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY_SOURCE | TOKEN_IMPERSONATE | TOKEN_ADJUST_DEFAULT, TRUE, &Token);
    ok(ret, "OpenThreadToken failed with error %ld\n", GetLastError());

    /* can't perform access check when opening object against an identification impersonation token */
    error = RegOpenKeyExA(HKEY_CURRENT_USER, "Software", 0, KEY_READ, &hkey);
    todo_wine {
    ok(error == ERROR_INVALID_HANDLE || error == ERROR_BAD_IMPERSONATION_LEVEL || error == ERROR_ACCESS_DENIED,
       "RegOpenKeyEx should have failed with ERROR_INVALID_HANDLE, ERROR_BAD_IMPERSONATION_LEVEL or ERROR_ACCESS_DENIED instead of %ld\n", error);
    }
    ret = PrivilegeCheck(Token, PrivilegeSet, &AccessGranted);
    ok(ret, "PrivilegeCheck for SecurityIdentification failed with error %ld\n", GetLastError());
    CloseHandle(Token);
    RevertToSelf();

    ret = ImpersonateSelf(SecurityImpersonation);
    ok(ret, "ImpersonateSelf(SecurityImpersonation) failed with error %ld\n", GetLastError());
    ret = OpenThreadToken(GetCurrentThread(), TOKEN_QUERY | TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY_SOURCE | TOKEN_IMPERSONATE | TOKEN_ADJUST_DEFAULT, TRUE, &Token);
    ok(ret, "OpenThreadToken failed with error %ld\n", GetLastError());
    error = RegOpenKeyExA(HKEY_CURRENT_USER, "Software", 0, KEY_READ, &hkey);
    ok(error == ERROR_SUCCESS, "RegOpenKeyEx should have succeeded instead of failing with %ld\n", error);
    RegCloseKey(hkey);
    ret = PrivilegeCheck(Token, PrivilegeSet, &AccessGranted);
    ok(ret, "PrivilegeCheck for SecurityImpersonation failed with error %ld\n", GetLastError());
    RevertToSelf();

    CloseHandle(Token);
    CloseHandle(ProcessToken);

    free(PrivilegeSet);
}

static void test_SetEntriesInAclW(void)
{
    DWORD res;
    PSID EveryoneSid = NULL, UsersSid = NULL;
    PACL OldAcl = NULL, NewAcl;
    SID_IDENTIFIER_AUTHORITY SIDAuthWorld = { SECURITY_WORLD_SID_AUTHORITY };
    SID_IDENTIFIER_AUTHORITY SIDAuthNT = { SECURITY_NT_AUTHORITY };
    EXPLICIT_ACCESSW ExplicitAccess;

    NewAcl = (PACL)0xdeadbeef;
    res = SetEntriesInAclW(0, NULL, NULL, &NewAcl);
    ok(res == ERROR_SUCCESS, "SetEntriesInAclW failed: %lu\n", res);
    ok(NewAcl == NULL, "NewAcl=%p, expected NULL\n", NewAcl);
    LocalFree(NewAcl);

    OldAcl = malloc(256);
    res = InitializeAcl(OldAcl, 256, ACL_REVISION);
    if(!res && GetLastError() == ERROR_CALL_NOT_IMPLEMENTED)
    {
        win_skip("ACLs not implemented - skipping tests\n");
        free(OldAcl);
        return;
    }
    ok(res, "InitializeAcl failed with error %ld\n", GetLastError());

    res = AllocateAndInitializeSid( &SIDAuthWorld, 1, SECURITY_WORLD_RID, 0, 0, 0, 0, 0, 0, 0, &EveryoneSid);
    ok(res, "AllocateAndInitializeSid failed with error %ld\n", GetLastError());

    res = AllocateAndInitializeSid( &SIDAuthNT, 2, SECURITY_BUILTIN_DOMAIN_RID,
        DOMAIN_ALIAS_RID_USERS, 0, 0, 0, 0, 0, 0, &UsersSid);
    ok(res, "AllocateAndInitializeSid failed with error %ld\n", GetLastError());

    res = AddAccessAllowedAce(OldAcl, ACL_REVISION, KEY_READ, UsersSid);
    ok(res, "AddAccessAllowedAce failed with error %ld\n", GetLastError());

    ExplicitAccess.grfAccessPermissions = KEY_WRITE;
    ExplicitAccess.grfAccessMode = GRANT_ACCESS;
    ExplicitAccess.grfInheritance = NO_INHERITANCE;
    ExplicitAccess.Trustee.TrusteeType = TRUSTEE_IS_WELL_KNOWN_GROUP;
    ExplicitAccess.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    ExplicitAccess.Trustee.ptstrName = EveryoneSid;
    ExplicitAccess.Trustee.MultipleTrusteeOperation = 0xDEADBEEF;
    ExplicitAccess.Trustee.pMultipleTrustee = (PVOID)0xDEADBEEF;
    res = SetEntriesInAclW(1, &ExplicitAccess, OldAcl, &NewAcl);
    ok(res == ERROR_SUCCESS, "SetEntriesInAclW failed: %lu\n", res);
    ok(NewAcl != NULL, "returned acl was NULL\n");
    LocalFree(NewAcl);

    ExplicitAccess.Trustee.TrusteeType = TRUSTEE_IS_UNKNOWN;
    ExplicitAccess.Trustee.pMultipleTrustee = NULL;
    ExplicitAccess.Trustee.MultipleTrusteeOperation = NO_MULTIPLE_TRUSTEE;
    res = SetEntriesInAclW(1, &ExplicitAccess, OldAcl, &NewAcl);
    ok(res == ERROR_SUCCESS, "SetEntriesInAclW failed: %lu\n", res);
    ok(NewAcl != NULL, "returned acl was NULL\n");
    LocalFree(NewAcl);

    if (PRIMARYLANGID(GetSystemDefaultLangID()) != LANG_ENGLISH)
    {
        skip("Non-English locale (test with hardcoded 'Everyone')\n");
    }
    else
    {
        ExplicitAccess.Trustee.TrusteeForm = TRUSTEE_IS_NAME;
        ExplicitAccess.Trustee.ptstrName = (WCHAR *)L"Everyone";
        res = SetEntriesInAclW(1, &ExplicitAccess, OldAcl, &NewAcl);
        ok(res == ERROR_SUCCESS, "SetEntriesInAclW failed: %lu\n", res);
        ok(NewAcl != NULL, "returned acl was NULL\n");
        LocalFree(NewAcl);

        ExplicitAccess.Trustee.TrusteeForm = TRUSTEE_BAD_FORM;
        res = SetEntriesInAclW(1, &ExplicitAccess, OldAcl, &NewAcl);
        ok(res == ERROR_INVALID_PARAMETER,
            "SetEntriesInAclW failed: %lu\n", res);
        ok(NewAcl == NULL,
            "returned acl wasn't NULL: %p\n", NewAcl);

        ExplicitAccess.Trustee.TrusteeForm = TRUSTEE_IS_NAME;
        ExplicitAccess.Trustee.MultipleTrusteeOperation = TRUSTEE_IS_IMPERSONATE;
        res = SetEntriesInAclW(1, &ExplicitAccess, OldAcl, &NewAcl);
        ok(res == ERROR_INVALID_PARAMETER,
            "SetEntriesInAclW failed: %lu\n", res);
        ok(NewAcl == NULL,
            "returned acl wasn't NULL: %p\n", NewAcl);

        ExplicitAccess.Trustee.MultipleTrusteeOperation = NO_MULTIPLE_TRUSTEE;
        ExplicitAccess.grfAccessMode = SET_ACCESS;
        res = SetEntriesInAclW(1, &ExplicitAccess, OldAcl, &NewAcl);
        ok(res == ERROR_SUCCESS, "SetEntriesInAclW failed: %lu\n", res);
        ok(NewAcl != NULL, "returned acl was NULL\n");
        LocalFree(NewAcl);
    }

    ExplicitAccess.Trustee.TrusteeForm = TRUSTEE_IS_NAME;
    ExplicitAccess.Trustee.ptstrName = (WCHAR *)L"CURRENT_USER";
    res = SetEntriesInAclW(1, &ExplicitAccess, OldAcl, &NewAcl);
    ok(res == ERROR_SUCCESS, "SetEntriesInAclW failed: %lu\n", res);
    ok(NewAcl != NULL, "returned acl was NULL\n");
    LocalFree(NewAcl);

    ExplicitAccess.grfAccessMode = REVOKE_ACCESS;
    ExplicitAccess.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    ExplicitAccess.Trustee.ptstrName = UsersSid;
    res = SetEntriesInAclW(1, &ExplicitAccess, OldAcl, &NewAcl);
    ok(res == ERROR_SUCCESS, "SetEntriesInAclW failed: %lu\n", res);
    ok(NewAcl != NULL, "returned acl was NULL\n");
    LocalFree(NewAcl);

    FreeSid(UsersSid);
    FreeSid(EveryoneSid);
    free(OldAcl);
}

static void test_SetEntriesInAclA(void)
{
    DWORD res;
    PSID EveryoneSid = NULL, UsersSid = NULL;
    PACL OldAcl = NULL, NewAcl;
    SID_IDENTIFIER_AUTHORITY SIDAuthWorld = { SECURITY_WORLD_SID_AUTHORITY };
    SID_IDENTIFIER_AUTHORITY SIDAuthNT = { SECURITY_NT_AUTHORITY };
    EXPLICIT_ACCESSA ExplicitAccess;

    NewAcl = (PACL)0xdeadbeef;
    res = SetEntriesInAclA(0, NULL, NULL, &NewAcl);
    if(res == ERROR_CALL_NOT_IMPLEMENTED)
    {
        win_skip("SetEntriesInAclA is not implemented\n");
        return;
    }
    ok(res == ERROR_SUCCESS, "SetEntriesInAclA failed: %lu\n", res);
    ok(NewAcl == NULL,
        "NewAcl=%p, expected NULL\n", NewAcl);
    LocalFree(NewAcl);

    OldAcl = malloc(256);
    res = InitializeAcl(OldAcl, 256, ACL_REVISION);
    if(!res && GetLastError() == ERROR_CALL_NOT_IMPLEMENTED)
    {
        win_skip("ACLs not implemented - skipping tests\n");
        free(OldAcl);
        return;
    }
    ok(res, "InitializeAcl failed with error %ld\n", GetLastError());

    res = AllocateAndInitializeSid( &SIDAuthWorld, 1, SECURITY_WORLD_RID, 0, 0, 0, 0, 0, 0, 0, &EveryoneSid);
    ok(res, "AllocateAndInitializeSid failed with error %ld\n", GetLastError());

    res = AllocateAndInitializeSid( &SIDAuthNT, 2, SECURITY_BUILTIN_DOMAIN_RID,
        DOMAIN_ALIAS_RID_USERS, 0, 0, 0, 0, 0, 0, &UsersSid);
    ok(res, "AllocateAndInitializeSid failed with error %ld\n", GetLastError());

    res = AddAccessAllowedAce(OldAcl, ACL_REVISION, KEY_READ, UsersSid);
    ok(res, "AddAccessAllowedAce failed with error %ld\n", GetLastError());

    ExplicitAccess.grfAccessPermissions = KEY_WRITE;
    ExplicitAccess.grfAccessMode = GRANT_ACCESS;
    ExplicitAccess.grfInheritance = NO_INHERITANCE;
    ExplicitAccess.Trustee.TrusteeType = TRUSTEE_IS_WELL_KNOWN_GROUP;
    ExplicitAccess.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    ExplicitAccess.Trustee.ptstrName = EveryoneSid;
    ExplicitAccess.Trustee.MultipleTrusteeOperation = NO_MULTIPLE_TRUSTEE;
    ExplicitAccess.Trustee.pMultipleTrustee = NULL;
    res = SetEntriesInAclA(1, &ExplicitAccess, OldAcl, &NewAcl);
    ok(res == ERROR_SUCCESS, "SetEntriesInAclA failed: %lu\n", res);
    ok(NewAcl != NULL, "returned acl was NULL\n");
    LocalFree(NewAcl);

    ExplicitAccess.Trustee.TrusteeType = TRUSTEE_IS_UNKNOWN;
    ExplicitAccess.Trustee.pMultipleTrustee = NULL;
    ExplicitAccess.Trustee.MultipleTrusteeOperation = NO_MULTIPLE_TRUSTEE;
    res = SetEntriesInAclA(1, &ExplicitAccess, OldAcl, &NewAcl);
    ok(res == ERROR_SUCCESS, "SetEntriesInAclA failed: %lu\n", res);
    ok(NewAcl != NULL, "returned acl was NULL\n");
    LocalFree(NewAcl);

    if (PRIMARYLANGID(GetSystemDefaultLangID()) != LANG_ENGLISH)
    {
        skip("Non-English locale (test with hardcoded 'Everyone')\n");
    }
    else
    {
        ExplicitAccess.Trustee.TrusteeForm = TRUSTEE_IS_NAME;
        ExplicitAccess.Trustee.ptstrName = (char*)"Everyone";
        res = SetEntriesInAclA(1, &ExplicitAccess, OldAcl, &NewAcl);
        ok(res == ERROR_SUCCESS, "SetEntriesInAclA failed: %lu\n", res);
        ok(NewAcl != NULL, "returned acl was NULL\n");
        LocalFree(NewAcl);

        ExplicitAccess.Trustee.TrusteeForm = TRUSTEE_BAD_FORM;
        res = SetEntriesInAclA(1, &ExplicitAccess, OldAcl, &NewAcl);
        ok(res == ERROR_INVALID_PARAMETER,
            "SetEntriesInAclA failed: %lu\n", res);
        ok(NewAcl == NULL,
            "returned acl wasn't NULL: %p\n", NewAcl);

        ExplicitAccess.Trustee.TrusteeForm = TRUSTEE_IS_NAME;
        ExplicitAccess.Trustee.MultipleTrusteeOperation = TRUSTEE_IS_IMPERSONATE;
        res = SetEntriesInAclA(1, &ExplicitAccess, OldAcl, &NewAcl);
        ok(res == ERROR_INVALID_PARAMETER,
            "SetEntriesInAclA failed: %lu\n", res);
        ok(NewAcl == NULL,
            "returned acl wasn't NULL: %p\n", NewAcl);

        ExplicitAccess.Trustee.MultipleTrusteeOperation = NO_MULTIPLE_TRUSTEE;
        ExplicitAccess.grfAccessMode = SET_ACCESS;
        res = SetEntriesInAclA(1, &ExplicitAccess, OldAcl, &NewAcl);
        ok(res == ERROR_SUCCESS, "SetEntriesInAclA failed: %lu\n", res);
        ok(NewAcl != NULL, "returned acl was NULL\n");
        LocalFree(NewAcl);
    }

    ExplicitAccess.Trustee.TrusteeForm = TRUSTEE_IS_NAME;
    ExplicitAccess.Trustee.ptstrName = (char *)"CURRENT_USER";
    res = SetEntriesInAclA(1, &ExplicitAccess, OldAcl, &NewAcl);
    ok(res == ERROR_SUCCESS, "SetEntriesInAclA failed: %lu\n", res);
    ok(NewAcl != NULL, "returned acl was NULL\n");
    LocalFree(NewAcl);

    ExplicitAccess.grfAccessMode = REVOKE_ACCESS;
    ExplicitAccess.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    ExplicitAccess.Trustee.ptstrName = UsersSid;
    res = SetEntriesInAclA(1, &ExplicitAccess, OldAcl, &NewAcl);
    ok(res == ERROR_SUCCESS, "SetEntriesInAclA failed: %lu\n", res);
    ok(NewAcl != NULL, "returned acl was NULL\n");
    LocalFree(NewAcl);

    FreeSid(UsersSid);
    FreeSid(EveryoneSid);
    free(OldAcl);
}

/* helper function for test_CreateDirectoryA */
static void get_nt_pathW(const char *name, UNICODE_STRING *nameW)
{
    UNICODE_STRING strW;
    ANSI_STRING str;
    NTSTATUS status;
    BOOLEAN ret;

    RtlInitAnsiString(&str, name);

    status = RtlAnsiStringToUnicodeString(&strW, &str, TRUE);
    ok(!status, "RtlAnsiStringToUnicodeString failed with %08lx\n", status);

    ret = pRtlDosPathNameToNtPathName_U(strW.Buffer, nameW, NULL, NULL);
    ok(ret, "RtlDosPathNameToNtPathName_U failed\n");

    RtlFreeUnicodeString(&strW);
}

static void test_inherited_dacl(PACL dacl, PSID admin_sid, PSID user_sid, DWORD flags, DWORD mask,
                                BOOL todo_count, BOOL todo_sid, BOOL todo_flags, int line)
{
    ACL_SIZE_INFORMATION acl_size;
    ACCESS_ALLOWED_ACE *ace;
    BOOL bret;

    bret = GetAclInformation(dacl, &acl_size, sizeof(acl_size), AclSizeInformation);
    ok_(__FILE__, line)(bret, "GetAclInformation failed\n");

    todo_wine_if (todo_count)
        ok_(__FILE__, line)(acl_size.AceCount == 2,
            "GetAclInformation returned unexpected entry count (%ld != 2)\n",
            acl_size.AceCount);

    if (acl_size.AceCount > 0)
    {
        bret = GetAce(dacl, 0, (VOID **)&ace);
        ok_(__FILE__, line)(bret, "Failed to get Current User ACE\n");

        bret = EqualSid(&ace->SidStart, user_sid);
        todo_wine_if (todo_sid)
            ok_(__FILE__, line)(bret, "Current User ACE (%s) != Current User SID (%s)\n", debugstr_sid(&ace->SidStart), debugstr_sid(user_sid));

        todo_wine_if (todo_flags)
            ok_(__FILE__, line)(((ACE_HEADER *)ace)->AceFlags == flags,
                "Current User ACE has unexpected flags (0x%x != 0x%lx)\n",
                ((ACE_HEADER *)ace)->AceFlags, flags);

        ok_(__FILE__, line)(ace->Mask == mask,
            "Current User ACE has unexpected mask (0x%lx != 0x%lx)\n",
            ace->Mask, mask);
    }
    if (acl_size.AceCount > 1)
    {
        bret = GetAce(dacl, 1, (VOID **)&ace);
        ok_(__FILE__, line)(bret, "Failed to get Administators Group ACE\n");

        bret = EqualSid(&ace->SidStart, admin_sid);
        todo_wine_if (todo_sid)
            ok_(__FILE__, line)(bret, "Administators Group ACE (%s) != Administators Group SID (%s)\n", debugstr_sid(&ace->SidStart), debugstr_sid(admin_sid));

        todo_wine_if (todo_flags)
            ok_(__FILE__, line)(((ACE_HEADER *)ace)->AceFlags == flags,
                "Administators Group ACE has unexpected flags (0x%x != 0x%lx)\n",
                ((ACE_HEADER *)ace)->AceFlags, flags);

        ok_(__FILE__, line)(ace->Mask == mask,
            "Administators Group ACE has unexpected mask (0x%lx != 0x%lx)\n",
            ace->Mask, mask);
    }
}

static void test_CreateDirectoryA(void)
{
    char admin_ptr[sizeof(SID)+sizeof(ULONG)*SID_MAX_SUB_AUTHORITIES], *user;
    DWORD sid_size = sizeof(admin_ptr), user_size;
    PSID admin_sid = (PSID) admin_ptr, user_sid;
    char sd[SECURITY_DESCRIPTOR_MIN_LENGTH];
    PSECURITY_DESCRIPTOR pSD = &sd;
    ACL_SIZE_INFORMATION acl_size;
    UNICODE_STRING tmpfileW;
    SECURITY_ATTRIBUTES sa;
    OBJECT_ATTRIBUTES attr;
    char tmpfile[MAX_PATH];
    char tmpdir[MAX_PATH];
    HANDLE token, hTemp;
    IO_STATUS_BLOCK io;
    struct _SID *owner;
    BOOL bret = TRUE;
    NTSTATUS status;
    DWORD error;
    PACL pDacl;

    if (!OpenThreadToken(GetCurrentThread(), TOKEN_READ, TRUE, &token))
    {
        if (GetLastError() != ERROR_NO_TOKEN) bret = FALSE;
        else if (!OpenProcessToken(GetCurrentProcess(), TOKEN_READ, &token)) bret = FALSE;
    }
    if (!bret)
    {
        win_skip("Failed to get current user token\n");
        return;
    }
    bret = GetTokenInformation(token, TokenUser, NULL, 0, &user_size);
    ok(!bret && (GetLastError() == ERROR_INSUFFICIENT_BUFFER),
        "GetTokenInformation(TokenUser) failed with error %ld\n", GetLastError());
    user = malloc(user_size);
    bret = GetTokenInformation(token, TokenUser, user, user_size, &user_size);
    ok(bret, "GetTokenInformation(TokenUser) failed with error %ld\n", GetLastError());
    CloseHandle( token );
    user_sid = ((TOKEN_USER *)user)->User.Sid;

    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = pSD;
    sa.bInheritHandle = TRUE;
    InitializeSecurityDescriptor(pSD, SECURITY_DESCRIPTOR_REVISION);
    CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, admin_sid, &sid_size);
    pDacl = calloc(1, 100);
    bret = InitializeAcl(pDacl, 100, ACL_REVISION);
    ok(bret, "Failed to initialize ACL.\n");
    bret = AddAccessAllowedAceEx(pDacl, ACL_REVISION, OBJECT_INHERIT_ACE|CONTAINER_INHERIT_ACE,
                                 GENERIC_ALL, user_sid);
    ok(bret, "Failed to add Current User to ACL.\n");
    bret = AddAccessAllowedAceEx(pDacl, ACL_REVISION, OBJECT_INHERIT_ACE|CONTAINER_INHERIT_ACE,
                                 GENERIC_ALL, admin_sid);
    ok(bret, "Failed to add Administrator Group to ACL.\n");
    bret = SetSecurityDescriptorDacl(pSD, TRUE, pDacl, FALSE);
    ok(bret, "Failed to add ACL to security descriptor.\n");

    GetTempPathA(MAX_PATH, tmpdir);
    lstrcatA(tmpdir, "Please Remove Me");
    bret = CreateDirectoryA(tmpdir, &sa);
    ok(bret == TRUE, "CreateDirectoryA(%s) failed err=%ld\n", tmpdir, GetLastError());
    free(pDacl);

    SetLastError(0xdeadbeef);
    error = GetNamedSecurityInfoA(tmpdir, SE_FILE_OBJECT,
                                  OWNER_SECURITY_INFORMATION|DACL_SECURITY_INFORMATION, (PSID*)&owner,
                                  NULL, &pDacl, NULL, &pSD);
    if (error != ERROR_SUCCESS && (GetLastError() == ERROR_CALL_NOT_IMPLEMENTED))
    {
        win_skip("GetNamedSecurityInfoA is not implemented\n");
        goto done;
    }
    ok(!error, "GetNamedSecurityInfo failed with error %ld\n", error);
    test_inherited_dacl(pDacl, admin_sid, user_sid, OBJECT_INHERIT_ACE|CONTAINER_INHERIT_ACE,
                        0x1f01ff, FALSE, FALSE, FALSE, __LINE__);
    LocalFree(pSD);

    /* Test inheritance of ACLs in CreateFile without security descriptor */
    strcpy(tmpfile, tmpdir);
    lstrcatA(tmpfile, "/tmpfile");

    hTemp = CreateFileA(tmpfile, GENERIC_WRITE, FILE_SHARE_READ, NULL,
                        CREATE_NEW, FILE_FLAG_DELETE_ON_CLOSE, NULL);
    ok(hTemp != INVALID_HANDLE_VALUE, "CreateFile error %lu\n", GetLastError());

    error = GetNamedSecurityInfoA(tmpfile, SE_FILE_OBJECT,
                                  OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
                                  (PSID *)&owner, NULL, &pDacl, NULL, &pSD);
    ok(error == ERROR_SUCCESS, "Failed to get permissions on file\n");
    test_inherited_dacl(pDacl, admin_sid, user_sid, INHERITED_ACE,
                        0x1f01ff, FALSE, FALSE, FALSE, __LINE__);
    LocalFree(pSD);
    CloseHandle(hTemp);

    /* Test inheritance of ACLs in CreateFile with security descriptor -
     * When a security descriptor is set, then inheritance doesn't take effect */
    pSD = &sd;
    InitializeSecurityDescriptor(pSD, SECURITY_DESCRIPTOR_REVISION);
    pDacl = malloc(sizeof(ACL));
    bret = InitializeAcl(pDacl, sizeof(ACL), ACL_REVISION);
    ok(bret, "Failed to initialize ACL\n");
    bret = SetSecurityDescriptorDacl(pSD, TRUE, pDacl, FALSE);
    ok(bret, "Failed to add ACL to security descriptor\n");

    strcpy(tmpfile, tmpdir);
    lstrcatA(tmpfile, "/tmpfile");

    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = pSD;
    sa.bInheritHandle = TRUE;
    hTemp = CreateFileA(tmpfile, GENERIC_WRITE, FILE_SHARE_READ, &sa,
                        CREATE_NEW, FILE_FLAG_DELETE_ON_CLOSE, NULL);
    ok(hTemp != INVALID_HANDLE_VALUE, "CreateFile error %lu\n", GetLastError());
    free(pDacl);

    error = GetSecurityInfo(hTemp, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
            (PSID *)&owner, NULL, &pDacl, NULL, &pSD);
    ok(error == ERROR_SUCCESS, "GetNamedSecurityInfo failed with error %ld\n", error);
    bret = GetAclInformation(pDacl, &acl_size, sizeof(acl_size), AclSizeInformation);
    ok(bret, "GetAclInformation failed\n");
    ok(acl_size.AceCount == 0, "GetAclInformation returned unexpected entry count (%ld != 0).\n",
                               acl_size.AceCount);
    LocalFree(pSD);

    error = GetNamedSecurityInfoA(tmpfile, SE_FILE_OBJECT,
                                  OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
                                  (PSID *)&owner, NULL, &pDacl, NULL, &pSD);
    ok(error == ERROR_SUCCESS, "GetNamedSecurityInfo failed with error %ld\n", error);
    if (error == ERROR_SUCCESS)
    {
        bret = GetAclInformation(pDacl, &acl_size, sizeof(acl_size), AclSizeInformation);
        ok(bret, "GetAclInformation failed\n");
        ok(acl_size.AceCount == 0, "GetAclInformation returned unexpected entry count (%ld != 0).\n",
                                   acl_size.AceCount);
        LocalFree(pSD);
    }
    CloseHandle(hTemp);

    /* Test inheritance of ACLs in NtCreateFile without security descriptor */
    strcpy(tmpfile, tmpdir);
    lstrcatA(tmpfile, "/tmpfile");
    get_nt_pathW(tmpfile, &tmpfileW);

    attr.Length = sizeof(attr);
    attr.RootDirectory = 0;
    attr.ObjectName = &tmpfileW;
    attr.Attributes = OBJ_CASE_INSENSITIVE;
    attr.SecurityDescriptor = NULL;
    attr.SecurityQualityOfService = NULL;

    status = NtCreateFile(&hTemp, GENERIC_WRITE | DELETE, &attr, &io, NULL, 0,
                          FILE_SHARE_READ, FILE_CREATE, FILE_DELETE_ON_CLOSE, NULL, 0);
    ok(!status, "NtCreateFile failed with %08lx\n", status);
    RtlFreeUnicodeString(&tmpfileW);

    error = GetNamedSecurityInfoA(tmpfile, SE_FILE_OBJECT,
                                  OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
                                  (PSID *)&owner, NULL, &pDacl, NULL, &pSD);
    ok(error == ERROR_SUCCESS, "Failed to get permissions on file\n");
    test_inherited_dacl(pDacl, admin_sid, user_sid, INHERITED_ACE,
                        0x1f01ff, FALSE, FALSE, FALSE, __LINE__);
    LocalFree(pSD);
    CloseHandle(hTemp);

    /* Test inheritance of ACLs in NtCreateFile with security descriptor -
     * When a security descriptor is set, then inheritance doesn't take effect */
    pSD = &sd;
    InitializeSecurityDescriptor(pSD, SECURITY_DESCRIPTOR_REVISION);
    pDacl = malloc(sizeof(ACL));
    bret = InitializeAcl(pDacl, sizeof(ACL), ACL_REVISION);
    ok(bret, "Failed to initialize ACL\n");
    bret = SetSecurityDescriptorDacl(pSD, TRUE, pDacl, FALSE);
    ok(bret, "Failed to add ACL to security descriptor\n");

    strcpy(tmpfile, tmpdir);
    lstrcatA(tmpfile, "/tmpfile");
    get_nt_pathW(tmpfile, &tmpfileW);

    attr.Length = sizeof(attr);
    attr.RootDirectory = 0;
    attr.ObjectName = &tmpfileW;
    attr.Attributes = OBJ_CASE_INSENSITIVE;
    attr.SecurityDescriptor = pSD;
    attr.SecurityQualityOfService = NULL;

    status = NtCreateFile(&hTemp, GENERIC_WRITE | DELETE, &attr, &io, NULL, 0,
                          FILE_SHARE_READ, FILE_CREATE, FILE_DELETE_ON_CLOSE, NULL, 0);
    ok(!status, "NtCreateFile failed with %08lx\n", status);
    RtlFreeUnicodeString(&tmpfileW);
    free(pDacl);

    error = GetSecurityInfo(hTemp, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
            (PSID *)&owner, NULL, &pDacl, NULL, &pSD);
    ok(error == ERROR_SUCCESS, "GetNamedSecurityInfo failed with error %ld\n", error);
    bret = GetAclInformation(pDacl, &acl_size, sizeof(acl_size), AclSizeInformation);
    ok(bret, "GetAclInformation failed\n");
    ok(acl_size.AceCount == 0, "GetAclInformation returned unexpected entry count (%ld != 0).\n",
                               acl_size.AceCount);
    LocalFree(pSD);

    error = GetNamedSecurityInfoA(tmpfile, SE_FILE_OBJECT,
                                  OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
                                  (PSID *)&owner, NULL, &pDacl, NULL, &pSD);
    ok(error == ERROR_SUCCESS, "GetNamedSecurityInfo failed with error %ld\n", error);
    if (error == ERROR_SUCCESS)
    {
        bret = GetAclInformation(pDacl, &acl_size, sizeof(acl_size), AclSizeInformation);
        ok(bret, "GetAclInformation failed\n");
        ok(acl_size.AceCount == 0, "GetAclInformation returned unexpected entry count (%ld != 0).\n",
                                   acl_size.AceCount);
        LocalFree(pSD);
    }
    CloseHandle(hTemp);

done:
    free(user);
    bret = RemoveDirectoryA(tmpdir);
    ok(bret == TRUE, "RemoveDirectoryA should always succeed\n");
}

static NTSTATUS open_for_rights( const WCHAR *path, HANDLE root, ACCESS_MASK access, HANDLE *handle )
{
    UNICODE_STRING name = { 0 };
    OBJECT_ATTRIBUTES attr;
    IO_STATUS_BLOCK io;
    NTSTATUS status;

    if (path) RtlDosPathNameToNtPathName_U( path, &name, NULL, NULL );
    InitializeObjectAttributes( &attr, &name, OBJ_CASE_INSENSITIVE, root, NULL );
    *handle = 0;
    status = NtOpenFile( handle, access, &attr, &io, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                         FILE_OPEN_FOR_BACKUP_INTENT );
    if (path) RtlFreeUnicodeString( &name );
    return status;
}

static ACCESS_MASK granted_access( HANDLE handle )
{
    OBJECT_BASIC_INFORMATION info = { 0 };
    NTSTATUS status = NtQueryObject( handle, ObjectBasicInformation, &info, sizeof(info), NULL );

    ok( !status, "NtQueryObject failed %#lx\n", status );
    return info.GrantedAccess;
}

/* replaces the DACL of a file through a handle with WRITE_DAC; protected, so that nothing is inherited */
static DWORD set_file_dacl( WCHAR *path, ACL *acl )
{
    return SetNamedSecurityInfoW( path, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                                  NULL, NULL, acl, NULL );
}

/* the owner of a file may read and set its descriptor whatever the DACL says, and nothing else */
static void test_file_owner_rights(void)
{
    static const struct { ACCESS_MASK access; BOOL allowed; } opens[] =
    {
        { READ_CONTROL, TRUE },
        { WRITE_DAC, TRUE },
        { READ_CONTROL | WRITE_DAC, TRUE },
        { READ_CONTROL | SYNCHRONIZE, FALSE },
        { WRITE_DAC | SYNCHRONIZE, FALSE },
        { READ_CONTROL | WRITE_OWNER, FALSE },
        { READ_CONTROL | FILE_READ_DATA, FALSE },
        { WRITE_DAC | FILE_WRITE_DATA, FALSE },
        { READ_CONTROL | FILE_READ_ATTRIBUTES, TRUE },  /* this one and DELETE come from the parent directory */
        { READ_CONTROL | DELETE, TRUE },
        { FILE_READ_DATA, FALSE },
        { 0, FALSE },
    };
    static const DWORD levels[] = { SecurityIdentification, SecurityImpersonation };
    char acl_buf[256], owner_rights[SECURITY_MAX_SID_SIZE], low_sid[SECURITY_MAX_SID_SIZE], info_buf[600];
    SECURITY_DESCRIPTOR dacl_sd;
    WCHAR dir[MAX_PATH], path[MAX_PATH], other[MAX_PATH];
    ACL empty_acl, *acl = (ACL *)acl_buf;
    FILE_RENAME_INFORMATION *rename = (FILE_RENAME_INFORMATION *)info_buf;
    FILE_LINK_INFORMATION *link = (FILE_LINK_INFORMATION *)info_buf;
    /* a REPARSE_GUID_DATA_BUFFER: the tag, 4 bytes of data, the GUID and the data */
    DWORD reparse[] = { 0x2a, 4, 0x12345678, 0, 0, 0, 0 };
    TOKEN_MANDATORY_LABEL label;
    HANDLE handle, handle2, process_token, token;
    PSECURITY_DESCRIPTOR sd;
    UNICODE_STRING nt_name;
    IO_STATUS_BLOCK io;
    NTSTATUS status;
    ACCESS_MASK access;
    DWORD i, kind, size, err;
    BOOL ret;

    GetTempPathW( ARRAY_SIZE(dir), dir );
    lstrcatW( dir, L"wine_owner_rights" );
    ret = CreateDirectoryW( dir, NULL );
    ok( ret, "CreateDirectoryW error %lu\n", GetLastError() );
    InitializeAcl( &empty_acl, sizeof(empty_acl), ACL_REVISION );
    ret = OpenProcessToken( GetCurrentProcess(), TOKEN_ALL_ACCESS, &process_token );
    ok( ret, "OpenProcessToken error %lu\n", GetLastError() );

    for (kind = 0; kind < 2; kind++)  /* a file, then a directory */
    {
        winetest_push_context( kind ? "directory" : "file" );
        lstrcpyW( path, dir );
        lstrcatW( path, kind ? L"\\dir" : L"\\file" );
        lstrcpyW( other, dir );
        lstrcatW( other, L"\\other" );
        if (kind) ret = CreateDirectoryW( path, NULL );
        else
        {
            handle = CreateFileW( path, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, 0 );
            if ((ret = (handle != INVALID_HANDLE_VALUE))) CloseHandle( handle );
        }
        ok( ret, "create error %lu\n", GetLastError() );
        err = set_file_dacl( path, &empty_acl );
        ok( !err, "set empty DACL error %lu\n", err );

        if (!open_for_rights( path, 0, FILE_READ_DATA | SYNCHRONIZE, &handle ))
        {
            CloseHandle( handle );
            skip( "file permissions do not stop this user here\n" );
            goto next;
        }

        for (i = 0; i < ARRAY_SIZE(opens); i++)
        {
            status = open_for_rights( path, 0, opens[i].access, &handle );
            todo_wine_if( opens[i].access & (FILE_READ_ATTRIBUTES | DELETE) )
            ok( opens[i].allowed ? !status : status == STATUS_ACCESS_DENIED, "%#lx: got %#lx\n", opens[i].access, status );
            if (status) continue;
            access = granted_access( handle );
            ok( access == opens[i].access, "%#lx: granted %#lx\n", opens[i].access, access );
            CloseHandle( handle );
        }
        status = open_for_rights( path, 0, MAXIMUM_ALLOWED, &handle );
        ok( !status, "MAXIMUM_ALLOWED: got %#lx\n", status );
        if (!status)
        {
            access = granted_access( handle );
            ok( (access & (READ_CONTROL | WRITE_DAC)) == (READ_CONTROL | WRITE_DAC), "granted %#lx\n", access );
            ok( !(access & (FILE_READ_DATA | FILE_WRITE_DATA | FILE_APPEND_DATA | WRITE_OWNER)), "granted %#lx\n", access );
            CloseHandle( handle );
        }
        /* CreateFile adds SYNCHRONIZE and FILE_READ_ATTRIBUTES */
        handle = CreateFileW( path, READ_CONTROL, 7, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, 0 );
        ok( handle == INVALID_HANDLE_VALUE && GetLastError() == ERROR_ACCESS_DENIED, "got %p, error %lu\n",
            handle, GetLastError() );
        if (handle != INVALID_HANDLE_VALUE) CloseHandle( handle );

        /* a handle gives no other rights to a duplicate, before and after the file's descriptor was read; not even one
         * that the owner could open the file for */
        status = open_for_rights( path, 0, READ_CONTROL, &handle );
        ok( !status, "got %#lx\n", status );
        for (i = 0; i < 2; i++)
        {
            winetest_push_context( i ? "after a query" : "before a query" );
            SetLastError( 0xdeadbeef );
            ret = DuplicateHandle( GetCurrentProcess(), handle, GetCurrentProcess(), &handle2, WRITE_DAC, FALSE, 0 );
            ok( !ret && GetLastError() == ERROR_ACCESS_DENIED, "WRITE_DAC: got %d, error %lu\n", ret, GetLastError() );
            if (ret) CloseHandle( handle2 );
            SetLastError( 0xdeadbeef );
            ret = DuplicateHandle( GetCurrentProcess(), handle, GetCurrentProcess(), &handle2, FILE_READ_DATA, FALSE, 0 );
            ok( !ret && GetLastError() == ERROR_ACCESS_DENIED, "FILE_READ_DATA: got %d, error %lu\n", ret, GetLastError() );
            if (ret) CloseHandle( handle2 );
            SetLastError( 0xdeadbeef );
            ret = DuplicateHandle( GetCurrentProcess(), handle, GetCurrentProcess(), &handle2, WRITE_OWNER, FALSE, 0 );
            ok( !ret && GetLastError() == ERROR_ACCESS_DENIED, "WRITE_OWNER: got %d, error %lu\n", ret, GetLastError() );
            if (ret) CloseHandle( handle2 );

            /* nor to a handle opened from it with an empty name */
            status = open_for_rights( NULL, handle, MAXIMUM_ALLOWED, &handle2 );
            /* Linux does not look anything up in a directory without the search permission, not even itself */
            todo_wine_if( kind )
            ok( !status, "reopen: got %#lx\n", status );
            if (!status)
            {
                access = granted_access( handle2 );
                ok( !(access & (FILE_READ_DATA | FILE_WRITE_DATA | FILE_APPEND_DATA | WRITE_OWNER)), "granted %#lx\n", access );
                ok( (access & (READ_CONTROL | WRITE_DAC)) == (READ_CONTROL | WRITE_DAC), "granted %#lx\n", access );
                CloseHandle( handle2 );
            }
            status = open_for_rights( NULL, handle, FILE_READ_DATA, &handle2 );
            todo_wine_if( kind )
            ok( status == STATUS_ACCESS_DENIED, "reopen FILE_READ_DATA: got %#lx\n", status );
            if (!status) CloseHandle( handle2 );

            size = 0;
            GetKernelObjectSecurity( handle, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, NULL, 0, &size );
            sd = malloc( size );
            ret = GetKernelObjectSecurity( handle, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, sd, size, &size );
            ok( ret, "GetKernelObjectSecurity error %lu\n", GetLastError() );
            free( sd );
            winetest_pop_context();
        }

        /* nor does it change the file by a request */
        RtlDosPathNameToNtPathName_U( other, &nt_name, NULL, NULL );
        memset( info_buf, 0, sizeof(info_buf) );
        rename->FileNameLength = nt_name.Length;
        memcpy( rename->FileName, nt_name.Buffer, nt_name.Length );
        status = NtSetInformationFile( handle, &io, rename, sizeof(*rename) + nt_name.Length, FileRenameInformation );
        ok( status == STATUS_ACCESS_DENIED, "rename: got %#lx\n", status );
        if (!kind)
        {
            memset( info_buf, 0, sizeof(info_buf) );
            link->FileNameLength = nt_name.Length;
            memcpy( link->FileName, nt_name.Buffer, nt_name.Length );
            status = NtSetInformationFile( handle, &io, link, sizeof(*link) + nt_name.Length, FileLinkInformation );
            ok( status == STATUS_ACCESS_DENIED, "link: got %#lx\n", status );
        }
        ok( GetFileAttributesW( other ) == INVALID_FILE_ATTRIBUTES, "the new name exists\n" );
        RtlFreeUnicodeString( &nt_name );
        status = NtFsControlFile( handle, 0, NULL, NULL, &io, FSCTL_SET_REPARSE_POINT, reparse, sizeof(reparse), NULL, 0 );
        ok( status == STATUS_ACCESS_DENIED, "set reparse point: got %#lx\n", status );
        CloseHandle( handle );

        /* the functions that take a name */
        sd = NULL;
        err = GetNamedSecurityInfoW( path, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
                                     NULL, NULL, NULL, NULL, &sd );
        ok( !err, "GetNamedSecurityInfoW error %lu\n", err );
        LocalFree( sd );
        sd = NULL;
        err = GetNamedSecurityInfoW( path, SE_FILE_OBJECT, 0, NULL, NULL, NULL, NULL, &sd );
        ok( !err, "GetNamedSecurityInfoW without information: error %lu\n", err );
        LocalFree( sd );
        err = SetNamedSecurityInfoW( path, SE_FILE_OBJECT, 0, NULL, NULL, NULL, NULL );
        ok( err == ERROR_ACCESS_DENIED, "SetNamedSecurityInfoW without information: error %lu\n", err );
        ret = GetFileSecurityW( path, DACL_SECURITY_INFORMATION, NULL, 0, &size );
        ok( !ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER, "GetFileSecurityW: got %d, error %lu\n", ret, GetLastError() );

        /* the thread's token decides */
        for (i = 0; i < ARRAY_SIZE(levels); i++)
        {
            ret = DuplicateTokenEx( process_token, TOKEN_ALL_ACCESS, NULL, levels[i], TokenImpersonation, &token );
            ok( ret, "DuplicateTokenEx error %lu\n", GetLastError() );
            ret = SetThreadToken( NULL, token );
            ok( ret, "SetThreadToken error %lu\n", GetLastError() );
            status = open_for_rights( path, 0, READ_CONTROL | WRITE_DAC, &handle );
            RevertToSelf();
            if (levels[i] == SecurityIdentification) ok( !NT_SUCCESS(status), "identification level: got %#lx\n", status );
            else ok( !status, "impersonation level: got %#lx\n", status );
            if (!status) CloseHandle( handle );
            if (levels[i] != SecurityImpersonation)
            {
                CloseHandle( token );
                continue;
            }
            size = sizeof(low_sid);
            CreateWellKnownSid( WinLowLabelSid, NULL, low_sid, &size );
            label.Label.Sid = low_sid;
            label.Label.Attributes = SE_GROUP_INTEGRITY;
            ret = SetTokenInformation( token, TokenIntegrityLevel, &label, sizeof(label) );
            ok( ret, "TokenIntegrityLevel error %lu\n", GetLastError() );
            ret = SetThreadToken( NULL, token );
            ok( ret, "SetThreadToken error %lu\n", GetLastError() );
            status = open_for_rights( path, 0, READ_CONTROL, &handle );
            if (!status) CloseHandle( handle );
            err = open_for_rights( path, 0, WRITE_DAC, &handle2 );
            if (!err) CloseHandle( handle2 );
            RevertToSelf();
            ok( !status, "low, READ_CONTROL: got %#lx\n", status );
            ok( err == STATUS_ACCESS_DENIED, "low, WRITE_DAC: got %#lx\n", err );
            CloseHandle( token );
        }

        /* an OWNER RIGHTS ACE replaces the implicit rights; every server keeps the ACE in the stored descriptor.
         * Afterwards the DACL can only be set through a handle opened before */
        if (kind) goto next;
        status = open_for_rights( path, 0, WRITE_DAC, &handle2 );
        ok( !status, "got %#lx\n", status );
        size = sizeof(owner_rights);
        CreateWellKnownSid( WinCreatorOwnerRightsSid, NULL, owner_rights, &size );
        InitializeAcl( acl, sizeof(acl_buf), ACL_REVISION );
        AddAccessAllowedAce( acl, ACL_REVISION, READ_CONTROL, owner_rights );
        err = set_file_dacl( path, acl );
        ok( !err, "set OWNER RIGHTS error %lu\n", err );
        status = open_for_rights( path, 0, READ_CONTROL, &handle );
        ok( !status, "OWNER RIGHTS, READ_CONTROL: got %#lx\n", status );
        if (!status) CloseHandle( handle );
        status = open_for_rights( path, 0, WRITE_DAC, &handle );
        ok( status == STATUS_ACCESS_DENIED, "OWNER RIGHTS, WRITE_DAC: got %#lx\n", status );
        if (!status) CloseHandle( handle );
        InitializeSecurityDescriptor( &dacl_sd, SECURITY_DESCRIPTOR_REVISION );
        SetSecurityDescriptorDacl( &dacl_sd, TRUE, &empty_acl, FALSE );
        ret = SetKernelObjectSecurity( handle2, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, &dacl_sd );
        ok( ret, "SetKernelObjectSecurity error %lu\n", GetLastError() );
        CloseHandle( handle2 );
        status = open_for_rights( path, 0, WRITE_DAC, &handle );
        ok( !status, "without OWNER RIGHTS, WRITE_DAC: got %#lx\n", status );
        if (!status) CloseHandle( handle );

next:
        size = sizeof(owner_rights);
        CreateWellKnownSid( WinWorldSid, NULL, owner_rights, &size );
        InitializeAcl( acl, sizeof(acl_buf), ACL_REVISION );
        AddAccessAllowedAce( acl, ACL_REVISION, GENERIC_ALL, owner_rights );
        set_file_dacl( path, acl );  /* RemoveDirectory needs more than the parent's permission */
        ret = kind ? RemoveDirectoryW( path ) : DeleteFileW( path );
        ok( ret, "delete error %lu\n", GetLastError() );
        winetest_pop_context();
    }
    CloseHandle( process_token );
    ret = RemoveDirectoryW( dir );
    ok( ret, "RemoveDirectoryW error %lu\n", GetLastError() );
}

static void test_GetNamedSecurityInfoA(void)
{
    char admin_ptr[sizeof(SID)+sizeof(ULONG)*SID_MAX_SUB_AUTHORITIES], *user;
    char system_ptr[sizeof(SID)+sizeof(ULONG)*SID_MAX_SUB_AUTHORITIES];
    char users_ptr[sizeof(SID)+sizeof(ULONG)*SID_MAX_SUB_AUTHORITIES];
    SID_IDENTIFIER_AUTHORITY SIDAuthNT = { SECURITY_NT_AUTHORITY };
    PSID admin_sid = (PSID) admin_ptr, users_sid = (PSID) users_ptr;
    PSID system_sid = (PSID) system_ptr, user_sid, localsys_sid;
    DWORD sid_size = sizeof(admin_ptr), user_size;
    char invalid_path[] = "/an invalid file path";
    int users_ace_id = -1, admins_ace_id = -1, i;
    char software_key[] = "MACHINE\\Software";
    char sd[SECURITY_DESCRIPTOR_MIN_LENGTH+sizeof(void*)];
    SECURITY_DESCRIPTOR_CONTROL control;
    ACL_SIZE_INFORMATION acl_size;
    CHAR windows_dir[MAX_PATH];
    PSECURITY_DESCRIPTOR pSD;
    ACCESS_ALLOWED_ACE *ace;
    BOOL bret = TRUE;
    char tmpfile[MAX_PATH];
    DWORD error, revision;
    BOOL owner_defaulted;
    BOOL group_defaulted;
    BOOL dacl_defaulted;
    HANDLE token, hTemp, h;
    PSID owner, group;
    BOOL dacl_present;
    PACL pDacl;
    BYTE flags;
    NTSTATUS status;

    if (!OpenThreadToken(GetCurrentThread(), TOKEN_READ, TRUE, &token))
    {
        if (GetLastError() != ERROR_NO_TOKEN) bret = FALSE;
        else if (!OpenProcessToken(GetCurrentProcess(), TOKEN_READ, &token)) bret = FALSE;
    }
    if (!bret)
    {
        win_skip("Failed to get current user token\n");
        return;
    }
    bret = GetTokenInformation(token, TokenUser, NULL, 0, &user_size);
    ok(!bret && (GetLastError() == ERROR_INSUFFICIENT_BUFFER),
        "GetTokenInformation(TokenUser) failed with error %ld\n", GetLastError());
    user = malloc(user_size);
    bret = GetTokenInformation(token, TokenUser, user, user_size, &user_size);
    ok(bret, "GetTokenInformation(TokenUser) failed with error %ld\n", GetLastError());
    CloseHandle( token );
    user_sid = ((TOKEN_USER *)user)->User.Sid;

    bret = GetWindowsDirectoryA(windows_dir, MAX_PATH);
    ok(bret, "GetWindowsDirectory failed with error %ld\n", GetLastError());

    SetLastError(0xdeadbeef);
    error = GetNamedSecurityInfoA(windows_dir, SE_FILE_OBJECT,
        OWNER_SECURITY_INFORMATION|GROUP_SECURITY_INFORMATION|DACL_SECURITY_INFORMATION,
        NULL, NULL, NULL, NULL, &pSD);
    if (error != ERROR_SUCCESS && (GetLastError() == ERROR_CALL_NOT_IMPLEMENTED))
    {
        win_skip("GetNamedSecurityInfoA is not implemented\n");
        free(user);
        return;
    }
    ok(!error, "GetNamedSecurityInfo failed with error %ld\n", error);

    bret = GetSecurityDescriptorControl(pSD, &control, &revision);
    ok(bret, "GetSecurityDescriptorControl failed with error %ld\n", GetLastError());
    ok((control & (SE_SELF_RELATIVE|SE_DACL_PRESENT)) == (SE_SELF_RELATIVE|SE_DACL_PRESENT),
        "control (0x%x) doesn't have (SE_SELF_RELATIVE|SE_DACL_PRESENT) flags set\n", control);
    ok(revision == SECURITY_DESCRIPTOR_REVISION1, "revision was %ld instead of 1\n", revision);

    bret = GetSecurityDescriptorOwner(pSD, &owner, &owner_defaulted);
    ok(bret, "GetSecurityDescriptorOwner failed with error %ld\n", GetLastError());
    ok(owner != NULL, "owner should not be NULL\n");

    bret = GetSecurityDescriptorGroup(pSD, &group, &group_defaulted);
    ok(bret, "GetSecurityDescriptorGroup failed with error %ld\n", GetLastError());
    ok(group != NULL, "group should not be NULL\n");
    LocalFree(pSD);


    /* NULL descriptor tests */

    error = GetNamedSecurityInfoA(windows_dir, SE_FILE_OBJECT,DACL_SECURITY_INFORMATION,
        NULL, NULL, NULL, NULL, NULL);
    ok(error==ERROR_INVALID_PARAMETER, "GetNamedSecurityInfo failed with error %ld\n", error);

    pDacl = NULL;
    error = GetNamedSecurityInfoA(windows_dir, SE_FILE_OBJECT,DACL_SECURITY_INFORMATION,
        NULL, NULL, &pDacl, NULL, &pSD);
    ok(!error, "GetNamedSecurityInfo failed with error %ld\n", error);
    ok(pDacl != NULL, "DACL should not be NULL\n");
    LocalFree(pSD);

    error = GetNamedSecurityInfoA(windows_dir, SE_FILE_OBJECT,OWNER_SECURITY_INFORMATION,
        NULL, NULL, &pDacl, NULL, NULL);
    ok(error==ERROR_INVALID_PARAMETER, "GetNamedSecurityInfo failed with error %ld\n", error);

    /* Test behavior of SetNamedSecurityInfo with an invalid path */
    SetLastError(0xdeadbeef);
    error = SetNamedSecurityInfoA(invalid_path, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL,
                                  NULL, NULL, NULL);
    ok(error == ERROR_FILE_NOT_FOUND, "Unexpected error returned: 0x%lx\n", error);
    ok(GetLastError() == 0xdeadbeef, "Expected last error to remain unchanged.\n");

    /* Create security descriptor information and test that it comes back the same */
    pSD = &sd;
    pDacl = malloc(100);
    InitializeSecurityDescriptor(pSD, SECURITY_DESCRIPTOR_REVISION);
    CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, admin_sid, &sid_size);
    bret = InitializeAcl(pDacl, 100, ACL_REVISION);
    ok(bret, "Failed to initialize ACL.\n");
    bret = AddAccessAllowedAceEx(pDacl, ACL_REVISION, 0, GENERIC_ALL, user_sid);
    ok(bret, "Failed to add Current User to ACL.\n");
    bret = AddAccessAllowedAceEx(pDacl, ACL_REVISION, 0, GENERIC_ALL, admin_sid);
    ok(bret, "Failed to add Administrator Group to ACL.\n");
    bret = SetSecurityDescriptorDacl(pSD, TRUE, pDacl, FALSE);
    ok(bret, "Failed to add ACL to security descriptor.\n");
    GetTempFileNameA(".", "foo", 0, tmpfile);
    hTemp = CreateFileA(tmpfile, WRITE_DAC|GENERIC_WRITE, FILE_SHARE_DELETE|FILE_SHARE_READ,
                        NULL, OPEN_EXISTING, FILE_FLAG_DELETE_ON_CLOSE, NULL);
    SetLastError(0xdeadbeef);
    error = SetNamedSecurityInfoA(tmpfile, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL,
                                  NULL, pDacl, NULL);
    free(pDacl);
    if (error != ERROR_SUCCESS && (GetLastError() == ERROR_CALL_NOT_IMPLEMENTED))
    {
        win_skip("SetNamedSecurityInfoA is not implemented\n");
        free(user);
        CloseHandle(hTemp);
        return;
    }
    ok(!error, "SetNamedSecurityInfoA failed with error %ld\n", error);
    SetLastError(0xdeadbeef);
    error = GetNamedSecurityInfoA(tmpfile, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
                                   NULL, NULL, &pDacl, NULL, &pSD);
    if (error != ERROR_SUCCESS && (GetLastError() == ERROR_CALL_NOT_IMPLEMENTED))
    {
        win_skip("GetNamedSecurityInfoA is not implemented\n");
        free(user);
        CloseHandle(hTemp);
        return;
    }
    ok(!error, "GetNamedSecurityInfo failed with error %ld\n", error);

    /* the DACL set without PROTECTED_DACL_SECURITY_INFORMATION takes part in automatic inheritance; Wine reads it
     * back from the file's mode outside a stored descriptor */
    bret = GetSecurityDescriptorControl(pSD, &control, &revision);
    ok(bret, "GetSecurityDescriptorControl failed\n");
    ok((control & (SE_DACL_AUTO_INHERITED|SE_DACL_PROTECTED)) == SE_DACL_AUTO_INHERITED,
                 "unexpected control 0x%x\n", control);

    bret = GetAclInformation(pDacl, &acl_size, sizeof(acl_size), AclSizeInformation);
    ok(bret, "GetAclInformation failed\n");
    if (acl_size.AceCount > 0)
    {
        bret = GetAce(pDacl, 0, (VOID **)&ace);
        ok(bret, "Failed to get Current User ACE.\n");
        bret = EqualSid(&ace->SidStart, user_sid);
        ok(bret, "Current User ACE (%s) != Current User SID (%s).\n",
                     debugstr_sid(&ace->SidStart), debugstr_sid(user_sid));
        ok(((ACE_HEADER *)ace)->AceFlags == 0,
           "Current User ACE has unexpected flags (0x%x != 0x0)\n", ((ACE_HEADER *)ace)->AceFlags);
        ok(ace->Mask == 0x1f01ff, "Current User ACE has unexpected mask (0x%lx != 0x1f01ff)\n",
                                  ace->Mask);
    }
    if (acl_size.AceCount > 1)
    {
        bret = GetAce(pDacl, 1, (VOID **)&ace);
        ok(bret, "Failed to get Administators Group ACE.\n");
        bret = EqualSid(&ace->SidStart, admin_sid);
        ok(bret || broken(!bret) /* win2k */,
                     "Administators Group ACE (%s) != Administators Group SID (%s).\n",
                     debugstr_sid(&ace->SidStart), debugstr_sid(admin_sid));
        ok(((ACE_HEADER *)ace)->AceFlags == 0,
           "Administators Group ACE has unexpected flags (0x%x != 0x0)\n", ((ACE_HEADER *)ace)->AceFlags);
        ok(ace->Mask == 0x1f01ff || broken(ace->Mask == GENERIC_ALL) /* win2k */,
           "Administators Group ACE has unexpected mask (0x%lx != 0x1f01ff)\n", ace->Mask);
    }
    LocalFree(pSD);

    /* show that setting empty DACL is not removing all file permissions */
    pDacl = malloc(sizeof(ACL));
    bret = InitializeAcl(pDacl, sizeof(ACL), ACL_REVISION);
    ok(bret, "Failed to initialize ACL.\n");
    error = SetNamedSecurityInfoA(tmpfile, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
            NULL, NULL, pDacl, NULL);
    ok(!error, "SetNamedSecurityInfoA failed with error %ld\n", error);
    free(pDacl);

    error = GetNamedSecurityInfoA(tmpfile, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
            NULL, NULL, &pDacl, NULL, &pSD);
    ok(!error, "GetNamedSecurityInfo failed with error %ld\n", error);

    bret = GetAclInformation(pDacl, &acl_size, sizeof(acl_size), AclSizeInformation);
    ok(bret, "GetAclInformation failed\n");
    if (acl_size.AceCount > 0)
    {
        bret = GetAce(pDacl, 0, (VOID **)&ace);
        ok(bret, "Failed to get ACE.\n");
        ok(((ACE_HEADER *)ace)->AceFlags & INHERITED_ACE,
                "ACE has unexpected flags: 0x%x\n", ((ACE_HEADER *)ace)->AceFlags);
    }
    LocalFree(pSD);

    h = CreateFileA(tmpfile, GENERIC_READ, FILE_SHARE_DELETE|FILE_SHARE_WRITE|FILE_SHARE_READ,
            NULL, OPEN_EXISTING, 0, NULL);
    ok(h != INVALID_HANDLE_VALUE, "CreateFile error %ld\n", GetLastError());
    CloseHandle(h);

    /* test setting NULL DACL */
    error = SetNamedSecurityInfoA(tmpfile, SE_FILE_OBJECT,
            DACL_SECURITY_INFORMATION, NULL, NULL, NULL, NULL);
    ok(!error, "SetNamedSecurityInfoA failed with error %ld\n", error);

    error = GetNamedSecurityInfoA(tmpfile, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
                NULL, NULL, &pDacl, NULL, &pSD);
    ok(!error, "GetNamedSecurityInfo failed with error %ld\n", error);
    ok(!pDacl, "pDacl != NULL\n");
    LocalFree(pSD);

    h = CreateFileA(tmpfile, GENERIC_READ, FILE_SHARE_DELETE|FILE_SHARE_WRITE|FILE_SHARE_READ,
            NULL, OPEN_EXISTING, 0, NULL);
    ok(h != INVALID_HANDLE_VALUE, "CreateFile error %ld\n", GetLastError());
    CloseHandle(h);

    /* NtSetSecurityObject doesn't inherit DACL entries */
    pSD = sd+sizeof(void*)-((ULONG_PTR)sd)%sizeof(void*);
    InitializeSecurityDescriptor(pSD, SECURITY_DESCRIPTOR_REVISION);
    pDacl = malloc(100);
    bret = InitializeAcl(pDacl, sizeof(ACL), ACL_REVISION);
    ok(bret, "Failed to initialize ACL.\n");
    bret = SetSecurityDescriptorDacl(pSD, TRUE, pDacl, FALSE);
    ok(bret, "Failed to add ACL to security descriptor.\n");
    status = NtSetSecurityObject(hTemp, DACL_SECURITY_INFORMATION, pSD);
    ok(status == ERROR_SUCCESS, "NtSetSecurityObject returned %lx\n", status);

    h = CreateFileA(tmpfile, GENERIC_READ, FILE_SHARE_DELETE|FILE_SHARE_WRITE|FILE_SHARE_READ,
            NULL, OPEN_EXISTING, 0, NULL);
    ok(h == INVALID_HANDLE_VALUE, "CreateFile error %ld\n", GetLastError());
    CloseHandle(h);

    SetSecurityDescriptorControl(pSD, SE_DACL_AUTO_INHERIT_REQ, SE_DACL_AUTO_INHERIT_REQ);
    status = NtSetSecurityObject(hTemp, DACL_SECURITY_INFORMATION, pSD);
    ok(status == ERROR_SUCCESS, "NtSetSecurityObject returned %lx\n", status);

    h = CreateFileA(tmpfile, GENERIC_READ, FILE_SHARE_DELETE|FILE_SHARE_WRITE|FILE_SHARE_READ,
            NULL, OPEN_EXISTING, 0, NULL);
    ok(h == INVALID_HANDLE_VALUE, "CreateFile error %ld\n", GetLastError());
    CloseHandle(h);

    SetSecurityDescriptorControl(pSD, SE_DACL_AUTO_INHERIT_REQ|SE_DACL_AUTO_INHERITED,
            SE_DACL_AUTO_INHERIT_REQ|SE_DACL_AUTO_INHERITED);
    status = NtSetSecurityObject(hTemp, DACL_SECURITY_INFORMATION, pSD);
    ok(status == ERROR_SUCCESS, "NtSetSecurityObject returned %lx\n", status);

    h = CreateFileA(tmpfile, GENERIC_READ, FILE_SHARE_DELETE|FILE_SHARE_WRITE|FILE_SHARE_READ,
            NULL, OPEN_EXISTING, 0, NULL);
    ok(h == INVALID_HANDLE_VALUE, "CreateFile error %ld\n", GetLastError());
    CloseHandle(h);

    /* test if DACL is properly mapped to permission */
    bret = InitializeAcl(pDacl, 100, ACL_REVISION);
    ok(bret, "Failed to initialize ACL.\n");
    bret = AddAccessAllowedAceEx(pDacl, ACL_REVISION, 0, GENERIC_ALL, user_sid);
    ok(bret, "Failed to add Current User to ACL.\n");
    bret = AddAccessDeniedAceEx(pDacl, ACL_REVISION, 0, GENERIC_ALL, user_sid);
    ok(bret, "Failed to add Current User to ACL.\n");
    bret = SetSecurityDescriptorDacl(pSD, TRUE, pDacl, FALSE);
    ok(bret, "Failed to add ACL to security descriptor.\n");
    status = NtSetSecurityObject(hTemp, DACL_SECURITY_INFORMATION, pSD);
    ok(status == ERROR_SUCCESS, "NtSetSecurityObject returned %lx\n", status);

    h = CreateFileA(tmpfile, GENERIC_READ, FILE_SHARE_DELETE|FILE_SHARE_WRITE|FILE_SHARE_READ,
            NULL, OPEN_EXISTING, 0, NULL);
    ok(h != INVALID_HANDLE_VALUE, "CreateFile error %ld\n", GetLastError());
    CloseHandle(h);

    bret = InitializeAcl(pDacl, 100, ACL_REVISION);
    ok(bret, "Failed to initialize ACL.\n");
    bret = AddAccessDeniedAceEx(pDacl, ACL_REVISION, 0, GENERIC_ALL, user_sid);
    ok(bret, "Failed to add Current User to ACL.\n");
    bret = AddAccessAllowedAceEx(pDacl, ACL_REVISION, 0, GENERIC_ALL, user_sid);
    ok(bret, "Failed to add Current User to ACL.\n");
    bret = SetSecurityDescriptorDacl(pSD, TRUE, pDacl, FALSE);
    ok(bret, "Failed to add ACL to security descriptor.\n");
    status = NtSetSecurityObject(hTemp, DACL_SECURITY_INFORMATION, pSD);
    ok(status == ERROR_SUCCESS, "NtSetSecurityObject returned %lx\n", status);

    h = CreateFileA(tmpfile, GENERIC_READ, FILE_SHARE_DELETE|FILE_SHARE_WRITE|FILE_SHARE_READ,
            NULL, OPEN_EXISTING, 0, NULL);
    ok(h == INVALID_HANDLE_VALUE, "CreateFile error %ld\n", GetLastError());
    free(pDacl);
    free(user);
    CloseHandle(hTemp);

    /* Test querying the ownership of a built-in registry key */
    sid_size = sizeof(system_ptr);
    CreateWellKnownSid(WinLocalSystemSid, NULL, system_sid, &sid_size);
    error = GetNamedSecurityInfoA(software_key, SE_REGISTRY_KEY,
                                   OWNER_SECURITY_INFORMATION|GROUP_SECURITY_INFORMATION,
                                   NULL, NULL, NULL, NULL, &pSD);
    ok(!error, "GetNamedSecurityInfo failed with error %ld\n", error);

    bret = AllocateAndInitializeSid(&SIDAuthNT, 1, SECURITY_LOCAL_SYSTEM_RID, 0, 0, 0, 0, 0, 0, 0, &localsys_sid);
    ok(bret, "AllocateAndInitializeSid failed with error %ld\n", GetLastError());

    bret = GetSecurityDescriptorOwner(pSD, &owner, &owner_defaulted);
    ok(bret, "GetSecurityDescriptorOwner failed with error %ld\n", GetLastError());
    ok(owner != NULL, "owner should not be NULL\n");
    ok(EqualSid(owner, admin_sid) || EqualSid(owner, localsys_sid),
                "MACHINE\\Software owner SID (%s) != Administrators SID (%s) or Local System Sid (%s).\n",
                debugstr_sid(owner), debugstr_sid(admin_sid), debugstr_sid(localsys_sid));

    bret = GetSecurityDescriptorGroup(pSD, &group, &group_defaulted);
    ok(bret, "GetSecurityDescriptorGroup failed with error %ld\n", GetLastError());
    ok(group != NULL, "group should not be NULL\n");
    ok(EqualSid(group, admin_sid) || broken(EqualSid(group, system_sid)) /* before Win7 */
       || broken(((SID*)group)->SubAuthority[0] == SECURITY_NT_NON_UNIQUE) /* Vista */,
       "MACHINE\\Software group SID (%s) != Local System SID (%s or %s)\n",
       debugstr_sid(group), debugstr_sid(admin_sid), debugstr_sid(system_sid));
    LocalFree(pSD);

    /* Test querying the DACL of a built-in registry key */
    sid_size = sizeof(users_ptr);
    CreateWellKnownSid(WinBuiltinUsersSid, NULL, users_sid, &sid_size);
    error = GetNamedSecurityInfoA(software_key, SE_REGISTRY_KEY, DACL_SECURITY_INFORMATION,
                                   NULL, NULL, NULL, NULL, &pSD);
    ok(!error, "GetNamedSecurityInfo failed with error %ld\n", error);

    bret = GetSecurityDescriptorDacl(pSD, &dacl_present, &pDacl, &dacl_defaulted);
    ok(bret, "GetSecurityDescriptorDacl failed with error %ld\n", GetLastError());
    ok(dacl_present, "DACL should be present\n");
    ok(pDacl && IsValidAcl(pDacl), "GetSecurityDescriptorDacl returned invalid DACL.\n");
    bret = GetAclInformation(pDacl, &acl_size, sizeof(acl_size), AclSizeInformation);
    ok(bret, "GetAclInformation failed\n");
    ok(acl_size.AceCount != 0, "GetAclInformation returned no ACLs\n");
    for (i=0; i<acl_size.AceCount; i++)
    {
        bret = GetAce(pDacl, i, (VOID **)&ace);
        ok(bret, "Failed to get ACE %d.\n", i);
        bret = EqualSid(&ace->SidStart, users_sid);
        if (bret) users_ace_id = i;
        bret = EqualSid(&ace->SidStart, admin_sid);
        if (bret) admins_ace_id = i;
    }
    ok(users_ace_id != -1 || broken(users_ace_id == -1) /* win2k */,
       "Builtin Users ACE not found.\n");
    if (users_ace_id != -1)
    {
        bret = GetAce(pDacl, users_ace_id, (VOID **)&ace);
        ok(bret, "Failed to get Builtin Users ACE.\n");
        flags = ((ACE_HEADER *)ace)->AceFlags;
        ok(flags == (INHERIT_ONLY_ACE|CONTAINER_INHERIT_ACE)
           || broken(flags == (INHERIT_ONLY_ACE|CONTAINER_INHERIT_ACE|INHERITED_ACE)) /* w2k8 */
           || broken(flags == (CONTAINER_INHERIT_ACE|INHERITED_ACE)) /* win 10 wow64 */
           || broken(flags == CONTAINER_INHERIT_ACE), /* win 10 */
           "Builtin Users ACE has unexpected flags (0x%x != 0x%x)\n", flags,
           INHERIT_ONLY_ACE|CONTAINER_INHERIT_ACE);
        ok(ace->Mask == GENERIC_READ
           || broken(ace->Mask == KEY_READ), /* win 10 */
           "Builtin Users ACE has unexpected mask (0x%lx != 0x%x)\n",
                                      ace->Mask, GENERIC_READ);
    }
    ok(admins_ace_id != -1, "Builtin Admins ACE not found.\n");
    if (admins_ace_id != -1)
    {
        bret = GetAce(pDacl, admins_ace_id, (VOID **)&ace);
        ok(bret, "Failed to get Builtin Admins ACE.\n");
        flags = ((ACE_HEADER *)ace)->AceFlags;
        /* Windows 10 and 11: full control of the key and the keys below (WineExplorer follows them, so that a DACL read
         * from SOFTWARE and set on a key again leaves Administrators their subkeys) */
        ok(flags == CONTAINER_INHERIT_ACE
           || broken(flags == 0x0) /* xp */
           || broken(flags == (INHERIT_ONLY_ACE|CONTAINER_INHERIT_ACE|INHERITED_ACE)) /* w2k8 */
           || broken(flags == (OBJECT_INHERIT_ACE|CONTAINER_INHERIT_ACE)) /* win7 */
           || broken(flags == (INHERIT_ONLY_ACE|CONTAINER_INHERIT_ACE)) /* win8+ */
           || broken(flags == (CONTAINER_INHERIT_ACE|INHERITED_ACE)), /* win 10 wow64 */
           "Builtin Admins ACE has unexpected flags (0x%x != 0x%x)\n", flags, CONTAINER_INHERIT_ACE);
        ok(ace->Mask == KEY_ALL_ACCESS || broken(ace->Mask == GENERIC_ALL) /* w2k8 */,
           "Builtin Admins ACE has unexpected mask (0x%lx != 0x%x)\n", ace->Mask, KEY_ALL_ACCESS);
    }

    FreeSid(localsys_sid);
    LocalFree(pSD);
}

static void test_named_security_info_label(void)
{
    static SID low_level = {SID_REVISION, 1, {SECURITY_MANDATORY_LABEL_AUTHORITY},
                            {SECURITY_MANDATORY_LOW_RID}};
    static SID_IDENTIFIER_AUTHORITY sia_world = {SECURITY_WORLD_SID_AUTHORITY};
    const SECURITY_INFORMATION info = DACL_SECURITY_INFORMATION | LABEL_SECURITY_INFORMATION
                                      | UNPROTECTED_DACL_SECURITY_INFORMATION;
    char dacl_buffer[64], sacl_buffer[64];
    ACL *dacl = (ACL *)dacl_buffer, *sacl = (ACL *)sacl_buffer, *sacl2;
    SYSTEM_MANDATORY_LABEL_ACE *ace;
    ACL_SIZE_INFORMATION acl_size_info;
    WCHAR tmp[MAX_PATH], dir[MAX_PATH], file[MAX_PATH];
    PSECURITY_DESCRIPTOR sd;
    HANDLE handle;
    SID *everyone;
    DWORD ret;
    BOOL bret;

    if (!pAddMandatoryAce)
    {
        win_skip("Mandatory integrity control is not supported.\n");
        return;
    }

    bret = AllocateAndInitializeSid(&sia_world, 1, SECURITY_WORLD_RID, 0, 0, 0, 0, 0, 0, 0, (PSID *)&everyone);
    ok(bret, "AllocateAndInitializeSid failed with error %lu\n", GetLastError());

    bret = InitializeAcl(dacl, sizeof(dacl_buffer), ACL_REVISION);
    ok(bret, "InitializeAcl failed with error %lu\n", GetLastError());
    bret = AddAccessAllowedAceEx(dacl, ACL_REVISION, OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE,
                                 GENERIC_ALL, everyone);
    ok(bret, "AddAccessAllowedAceEx failed with error %lu\n", GetLastError());

    bret = InitializeAcl(sacl, sizeof(sacl_buffer), ACL_REVISION);
    ok(bret, "InitializeAcl failed with error %lu\n", GetLastError());
    bret = pAddMandatoryAce(sacl, ACL_REVISION, OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE,
                            SYSTEM_MANDATORY_LABEL_NO_WRITE_UP, &low_level);
    ok(bret, "AddMandatoryAce failed with error %lu\n", GetLastError());

    GetTempPathW(MAX_PATH, tmp);
    GetTempFileNameW(tmp, L"lbl", 0, dir);
    DeleteFileW(dir);
    bret = CreateDirectoryW(dir, NULL);
    ok(bret, "CreateDirectoryW failed with error %lu\n", GetLastError());
    lstrcpyW(file, dir);
    lstrcatW(file, L"\\file");
    handle = CreateFileW(file, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    ok(handle != INVALID_HANDLE_VALUE, "CreateFileW failed with error %lu\n", GetLastError());
    CloseHandle(handle);

    /* The call that creates an AppContainer profile directory. */
    ret = SetNamedSecurityInfoW(dir, SE_FILE_OBJECT, info, NULL, NULL, dacl, sacl);
    ok(!ret, "SetNamedSecurityInfoW failed with error %lu\n", ret);

    ret = SetNamedSecurityInfoW(dir, SE_FILE_OBJECT, LABEL_SECURITY_INFORMATION, NULL, NULL, NULL, sacl);
    ok(!ret, "SetNamedSecurityInfoW failed with error %lu\n", ret);

    ret = SetNamedSecurityInfoW(file, SE_FILE_OBJECT, LABEL_SECURITY_INFORMATION, NULL, NULL, NULL, sacl);
    ok(!ret, "SetNamedSecurityInfoW failed with error %lu\n", ret);

    sd = NULL;
    sacl2 = (void *)0xdeadbeef;
    ret = GetNamedSecurityInfoW(file, SE_FILE_OBJECT, LABEL_SECURITY_INFORMATION, NULL, NULL, NULL, &sacl2, &sd);
    ok(!ret, "GetNamedSecurityInfoW failed with error %lu\n", ret);
    todo_wine ok(sacl2 && sacl2 != (void *)0xdeadbeef, "Label not returned.\n");
    if (!ret && sacl2 && sacl2 != (void *)0xdeadbeef)
    {
        bret = GetAclInformation(sacl2, &acl_size_info, sizeof(acl_size_info), AclSizeInformation);
        ok(bret, "GetAclInformation failed with error %lu\n", GetLastError());
        ok(acl_size_info.AceCount == 1, "Unexpected ACE count %lu\n", acl_size_info.AceCount);

        bret = GetAce(sacl2, 0, (void **)&ace);
        ok(bret, "GetAce failed with error %lu\n", GetLastError());
        ok(ace->Header.AceType == SYSTEM_MANDATORY_LABEL_ACE_TYPE, "Unexpected ACE type %#x\n",
           ace->Header.AceType);
        ok(ace->Mask == SYSTEM_MANDATORY_LABEL_NO_WRITE_UP, "Unexpected ACE mask %#lx\n", ace->Mask);
        ok(EqualSid(&ace->SidStart, &low_level), "Expected low integrity level.\n");
    }
    LocalFree(sd);

    /* GetFileSecurityW opens the file with READ_CONTROL for the label too (B401) */
    {
        DWORD needed = 0;

        SetLastError(0xdeadbeef);
        bret = GetFileSecurityW(file, LABEL_SECURITY_INFORMATION, NULL, 0, &needed);
        ok(!bret && GetLastError() == ERROR_INSUFFICIENT_BUFFER,
           "GetFileSecurityW returned %d, error %lu\n", bret, GetLastError());
        ok(needed >= sizeof(SECURITY_DESCRIPTOR_RELATIVE), "needed %lu\n", needed);
    }

    /* and SetFileSecurityW opens it with WRITE_OWNER to set the label (B401) */
    {
        SECURITY_DESCRIPTOR label_sd;
        DWORD needed = 0;

        InitializeSecurityDescriptor(&label_sd, SECURITY_DESCRIPTOR_REVISION);
        SetSecurityDescriptorSacl(&label_sd, TRUE, sacl, FALSE);
        SetLastError(0xdeadbeef);
        bret = SetFileSecurityW(file, LABEL_SECURITY_INFORMATION, &label_sd);
        ok(bret, "SetFileSecurityW failed with error %lu\n", GetLastError());
        bret = GetFileSecurityW(file, LABEL_SECURITY_INFORMATION, NULL, 0, &needed);
        ok(!bret && GetLastError() == ERROR_INSUFFICIENT_BUFFER,
           "GetFileSecurityW returned %d, error %lu\n", bret, GetLastError());
    }

    /* Setting a label requires WRITE_OWNER access to the object. */
    handle = CreateFileW(dir, WRITE_DAC | READ_CONTROL | SYNCHRONIZE,
                         FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                         NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    ok(handle != INVALID_HANDLE_VALUE, "CreateFileW failed with error %lu\n", GetLastError());
    ret = SetSecurityInfo(handle, SE_FILE_OBJECT, LABEL_SECURITY_INFORMATION, NULL, NULL, NULL, sacl);
    ok(ret == ERROR_ACCESS_DENIED, "Unexpected SetSecurityInfo result %lu\n", ret);
    CloseHandle(handle);

    handle = CreateFileW(dir, WRITE_OWNER | READ_CONTROL | SYNCHRONIZE,
                         FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                         NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    ok(handle != INVALID_HANDLE_VALUE, "CreateFileW failed with error %lu\n", GetLastError());
    ret = SetSecurityInfo(handle, SE_FILE_OBJECT, LABEL_SECURITY_INFORMATION, NULL, NULL, NULL, sacl);
    ok(!ret, "SetSecurityInfo failed with error %lu\n", ret);
    CloseHandle(handle);

    DeleteFileW(file);
    RemoveDirectoryW(dir);
    FreeSid(everyone);
}

static void test_ConvertStringSecurityDescriptor(void)
{
    static const struct
    {
        const char *rights;
        BOOL        ret;
        DWORD       mask;
    } zero_rights[] =
    {
        { "0x0",   TRUE },
        { "0",     TRUE },
        { "00",    TRUE },
        { "",      TRUE },
        { "0x0GA", TRUE, GENERIC_ALL },
        { "GA0x0", TRUE, GENERIC_ALL },
        { "0x",    FALSE },
        { "0x0 ",  FALSE },
        { "0x0x0", FALSE },
        { "GAZZ",  FALSE },
    };
    BOOL ret;
    PSECURITY_DESCRIPTOR pSD;
    static const WCHAR Blank[] = { 0 };
    unsigned int i;
    ULONG size;
    ACL *acl;
    static const struct
    {
        const char *sidstring;
        DWORD      revision;
        BOOL       ret;
        DWORD      GLE;
        DWORD      altGLE;
        DWORD      ace_Mask;
    } cssd[] =
    {
        { "D:(A;;GA;;;WD)",                  0xdeadbeef,      FALSE, ERROR_UNKNOWN_REVISION },
        /* test ACE string type */
        { "D:(A;;GA;;;WD)",                  SDDL_REVISION_1, TRUE },
        { "D:(D;;GA;;;WD)",                  SDDL_REVISION_1, TRUE },
        { "ERROR:(D;;GA;;;WD)",              SDDL_REVISION_1, FALSE, ERROR_INVALID_PARAMETER },
        /* test ACE string with spaces */
        { " D:(D;;GA;;;WD)",                SDDL_REVISION_1, TRUE },
        { "D: (D;;GA;;;WD)",                SDDL_REVISION_1, TRUE },
        { "D:( D;;GA;;;WD)",                SDDL_REVISION_1, TRUE },
        { "D:(D ;;GA;;;WD)",                SDDL_REVISION_1, FALSE, RPC_S_INVALID_STRING_UUID, ERROR_INVALID_ACL }, /* Vista+ */
        { "D:(D; ;GA;;;WD)",                SDDL_REVISION_1, TRUE },
        { "D:(D;; GA;;;WD)",                SDDL_REVISION_1, TRUE },
        { "D:(D;;GA ;;;WD)",                SDDL_REVISION_1, FALSE, ERROR_INVALID_ACL },
        { "D:(D;;GA; ;;WD)",                SDDL_REVISION_1, TRUE },
        { "D:(D;;GA;; ;WD)",                SDDL_REVISION_1, TRUE },
        { "D:(D;;GA;;; WD)",                SDDL_REVISION_1, TRUE },
        { "D:(D;;GA;;;WD )",                SDDL_REVISION_1, TRUE },
        /* test ACE string access rights */
        { "D:(A;;GA;;;WD)",                  SDDL_REVISION_1, TRUE, 0, 0, GENERIC_ALL },
        { "D:(A;;1;;;WD)",                   SDDL_REVISION_1, TRUE, 0, 0, 1 },
        { "D:(A;;020000000000;;;WD)",        SDDL_REVISION_1, TRUE, 0, 0, GENERIC_READ },
        { "D:(A;;0X40000000;;;WD)",          SDDL_REVISION_1, TRUE, 0, 0, GENERIC_WRITE },
        { "D:(A;;GRGWGX;;;WD)",              SDDL_REVISION_1, TRUE, 0, 0, GENERIC_READ | GENERIC_WRITE | GENERIC_EXECUTE },
        { "D:(A;;RCSDWDWO;;;WD)",            SDDL_REVISION_1, TRUE, 0, 0, READ_CONTROL | DELETE | WRITE_DAC | WRITE_OWNER },
        { "D:(A;;RPWPCCDCLCSWLODTCR;;;WD)",  SDDL_REVISION_1, TRUE },
        { "D:(A;;FAFRFWFX;;;WD)",            SDDL_REVISION_1, TRUE },
        { "D:(A;;KAKRKWKX;;;WD)",            SDDL_REVISION_1, TRUE },
        { "D:(A;;0xFFFFFFFF;;;WD)",          SDDL_REVISION_1, TRUE },
        { "S:(AU;;0xFFFFFFFF;;;WD)",         SDDL_REVISION_1, TRUE },
        { "S:(AU;;0xDeAdBeEf;;;WD)",         SDDL_REVISION_1, TRUE },
        { "S:(AU;;GR0xFFFFFFFF;;;WD)",       SDDL_REVISION_1, TRUE },
        { "S:(AU;;0xFFFFFFFFGR;;;WD)",       SDDL_REVISION_1, TRUE },
        { "S:(AU;;0xFFFFFGR;;;WD)",          SDDL_REVISION_1, TRUE },
        /* test ACE string access right error case */
        { "D:(A;;ROB;;;WD)",                 SDDL_REVISION_1, FALSE, ERROR_INVALID_ACL },
        /* test behaviour with empty strings */
        { "",                                SDDL_REVISION_1, TRUE },
        /* test ACE string SID */
        { "D:(D;;GA;;;S-1-0-0)",             SDDL_REVISION_1, TRUE },
        { "D:(D;;GA;;;WDANDSUCH)",           SDDL_REVISION_1, FALSE, ERROR_INVALID_ACL },
        { "D:(D;;GA;;;Nonexistent account)", SDDL_REVISION_1, FALSE, ERROR_INVALID_ACL, ERROR_INVALID_SID }, /* W2K */
    };

    for (i = 0; i < ARRAY_SIZE(cssd); i++)
    {
        DWORD GLE;

        SetLastError(0xdeadbeef);
        ret = ConvertStringSecurityDescriptorToSecurityDescriptorA(
            cssd[i].sidstring, cssd[i].revision, &pSD, NULL);
        GLE = GetLastError();
        ok(ret == cssd[i].ret, "(%02u) Expected %s (%ld)\n", i, cssd[i].ret ? "success" : "failure", GLE);
        if (!cssd[i].ret)
            ok(GLE == cssd[i].GLE ||
               (cssd[i].altGLE && GLE == cssd[i].altGLE),
               "(%02u) Unexpected last error %ld\n", i, GLE);
        if (ret)
        {
            if (cssd[i].ace_Mask)
            {
                ACCESS_ALLOWED_ACE *ace;

                acl = (ACL *)((char *)pSD + sizeof(SECURITY_DESCRIPTOR_RELATIVE));
                ok(acl->AclRevision == ACL_REVISION, "(%02u) Got %u\n", i, acl->AclRevision);

                ace = (ACCESS_ALLOWED_ACE *)(acl + 1);
                ok(ace->Mask == cssd[i].ace_Mask, "(%02u) Expected %08lx, got %08lx\n",
                   i, cssd[i].ace_Mask, ace->Mask);
            }
            LocalFree(pSD);
        }
    }

    /* test behaviour with NULL parameters */
    SetLastError(0xdeadbeef);
    ret = ConvertStringSecurityDescriptorToSecurityDescriptorA(
        NULL, 0xdeadbeef, &pSD, NULL);
    todo_wine
    ok(!ret && GetLastError() == ERROR_INVALID_PARAMETER,
        "ConvertStringSecurityDescriptorToSecurityDescriptor should have failed with ERROR_INVALID_PARAMETER instead of %ld\n",
        GetLastError());

    SetLastError(0xdeadbeef);
    ret = ConvertStringSecurityDescriptorToSecurityDescriptorW(
        NULL, 0xdeadbeef, &pSD, NULL);
    ok(!ret && GetLastError() == ERROR_INVALID_PARAMETER,
        "ConvertStringSecurityDescriptorToSecurityDescriptor should have failed with ERROR_INVALID_PARAMETER instead of %ld\n",
        GetLastError());

    SetLastError(0xdeadbeef);
    ret = ConvertStringSecurityDescriptorToSecurityDescriptorA(
        "D:(A;;ROB;;;WD)", 0xdeadbeef, NULL, NULL);
    ok(!ret && GetLastError() == ERROR_INVALID_PARAMETER,
        "ConvertStringSecurityDescriptorToSecurityDescriptor should have failed with ERROR_INVALID_PARAMETER instead of %ld\n",
        GetLastError());

    SetLastError(0xdeadbeef);
    ret = ConvertStringSecurityDescriptorToSecurityDescriptorA(
        "D:(A;;ROB;;;WD)", SDDL_REVISION_1, NULL, NULL);
    ok(!ret && GetLastError() == ERROR_INVALID_PARAMETER,
        "ConvertStringSecurityDescriptorToSecurityDescriptor should have failed with ERROR_INVALID_PARAMETER instead of %ld\n",
        GetLastError());

    /* test behaviour with empty strings */
    SetLastError(0xdeadbeef);
    ret = ConvertStringSecurityDescriptorToSecurityDescriptorW(
        Blank, SDDL_REVISION_1, &pSD, NULL);
    ok(ret, "ConvertStringSecurityDescriptorToSecurityDescriptor failed with error %ld\n", GetLastError());
    LocalFree(pSD);

    SetLastError(0xdeadbeef);
    ret = ConvertStringSecurityDescriptorToSecurityDescriptorA(
        "D:P(A;;GRGW;;;BA)(A;;GRGW;;;S-1-5-21-0-0-0-1000)S:(ML;;NWNR;;;S-1-16-12288)", SDDL_REVISION_1, &pSD, NULL);
    ok(ret || broken(!ret && GetLastError() == ERROR_INVALID_DATATYPE) /* win2k */,
       "ConvertStringSecurityDescriptorToSecurityDescriptor failed with error %lu\n", GetLastError());
    if (ret) LocalFree(pSD);

    SetLastError(0xdeadbeef);
    ret = ConvertStringSecurityDescriptorToSecurityDescriptorA(
        "D: (D;OICI;GA;;;BG) (D;OICI;GA;;;AN) (A;OICI;GAGRGWGX;;;AU) (A;OICI;GA;;;BA)", SDDL_REVISION_1, &pSD, NULL);
    ok(ret || broken(!ret && GetLastError() == ERROR_INVALID_DATATYPE) /* win2k */,
       "ConvertStringSecurityDescriptorToSecurityDescriptor failed with error %lu\n", GetLastError());
    acl = (ACL *)((char *)pSD + sizeof(SECURITY_DESCRIPTOR_RELATIVE));
    ok(acl->AclSize == sizeof(*acl) * 12 /* 96 */, "got %u\n", acl->AclSize);
    ok(acl->AceCount == 4, "got %u\n", acl->AceCount);
    if (ret) LocalFree(pSD);

    /* empty DACL */
    size = 0;
    SetLastError(0xdeadbeef);
    ret = ConvertStringSecurityDescriptorToSecurityDescriptorA("D:", SDDL_REVISION_1, &pSD, &size);
    ok(ret, "unexpected error %lu\n", GetLastError());
    ok(size == sizeof(SECURITY_DESCRIPTOR_RELATIVE) + sizeof(ACL), "got %lu\n", size);
    acl = (ACL *)((char *)pSD + sizeof(SECURITY_DESCRIPTOR_RELATIVE));
    ok(acl->AclRevision == ACL_REVISION, "got %u\n", acl->AclRevision);
    ok(!acl->Sbz1, "got %u\n", acl->Sbz1);
    ok(acl->AclSize == sizeof(*acl), "got %u\n", acl->AclSize);
    ok(!acl->AceCount, "got %u\n", acl->AceCount);
    ok(!acl->Sbz2, "got %u\n", acl->Sbz2);
    LocalFree(pSD);

    /* empty SACL */
    size = 0;
    SetLastError(0xdeadbeef);
    ret = ConvertStringSecurityDescriptorToSecurityDescriptorA("S:", SDDL_REVISION_1, &pSD, &size);
    ok(ret, "unexpected error %lu\n", GetLastError());
    ok(size == sizeof(SECURITY_DESCRIPTOR_RELATIVE) + sizeof(ACL), "got %lu\n", size);
    acl = (ACL *)((char *)pSD + sizeof(SECURITY_DESCRIPTOR_RELATIVE));
    ok(!acl->Sbz1, "got %u\n", acl->Sbz1);
    ok(acl->AclSize == sizeof(*acl), "got %u\n", acl->AclSize);
    ok(!acl->AceCount, "got %u\n", acl->AceCount);
    ok(!acl->Sbz2, "got %u\n", acl->Sbz2);
    LocalFree(pSD);

    /* access rights given as 0 */
    for (i = 0; i < ARRAY_SIZE(zero_rights); i++)
    {
        ACCESS_ALLOWED_ACE *ace;
        char sddl[64];

        sprintf(sddl, "D:(A;;%s;;;WD)", zero_rights[i].rights);
        SetLastError(0xdeadbeef);
        ret = ConvertStringSecurityDescriptorToSecurityDescriptorA(sddl, SDDL_REVISION_1, &pSD, NULL);
        ok(ret == zero_rights[i].ret, "%s: got %d, error %lu\n", sddl, ret, GetLastError());
        if (!ret)
        {
            ok(GetLastError() == ERROR_INVALID_ACL, "%s: got error %lu\n", sddl, GetLastError());
            continue;
        }
        acl = (ACL *)((char *)pSD + sizeof(SECURITY_DESCRIPTOR_RELATIVE));
        ok(acl->AceCount == 1, "%s: got %u entries\n", sddl, acl->AceCount);
        ace = (ACCESS_ALLOWED_ACE *)(acl + 1);
        ok(ace->Mask == zero_rights[i].mask, "%s: got mask %#lx\n", sddl, ace->Mask);
        LocalFree(pSD);
    }
}

static void test_ConvertSecurityDescriptorToString(void)
{
    SECURITY_DESCRIPTOR desc;
    SECURITY_INFORMATION sec_info = OWNER_SECURITY_INFORMATION|GROUP_SECURITY_INFORMATION|DACL_SECURITY_INFORMATION|SACL_SECURITY_INFORMATION;
    LPSTR string;
    DWORD size;
    PSID psid, psid2;
    PACL pacl;
    char sid_buf[256];
    char acl_buf[8192];
    ULONG len;

/* It seems Windows XP adds an extra character to the length of the string for each ACE in an ACL. We
 * don't replicate this feature so we only test len >= strlen+1. */
#define CHECK_RESULT_AND_FREE(exp_str) \
    ok(strcmp(string, (exp_str)) == 0, "String mismatch (expected \"%s\", got \"%s\")\n", (exp_str), string); \
    ok(len >= (strlen(exp_str) + 1), "Length mismatch (expected %d, got %ld)\n", lstrlenA(exp_str) + 1, len); \
    LocalFree(string);

#define CHECK_ONE_OF_AND_FREE(exp_str1, exp_str2) \
    ok(strcmp(string, (exp_str1)) == 0 || strcmp(string, (exp_str2)) == 0, "String mismatch (expected\n\"%s\" or\n\"%s\", got\n\"%s\")\n", (exp_str1), (exp_str2), string); \
    ok(len >= (strlen(exp_str1) + 1) || len >= (strlen(exp_str2) + 1), "Length mismatch (expected %d or %d, got %ld)\n", lstrlenA(exp_str1) + 1, lstrlenA(exp_str2) + 1, len); \
    LocalFree(string);

    InitializeSecurityDescriptor(&desc, SECURITY_DESCRIPTOR_REVISION);
    ok(ConvertSecurityDescriptorToStringSecurityDescriptorA(&desc, SDDL_REVISION_1, sec_info, &string, &len), "Conversion failed\n");
    CHECK_RESULT_AND_FREE("");

    size = 4096;
    CreateWellKnownSid(WinLocalSid, NULL, sid_buf, &size);
    SetSecurityDescriptorOwner(&desc, sid_buf, FALSE);
    ok(ConvertSecurityDescriptorToStringSecurityDescriptorA(&desc, SDDL_REVISION_1, sec_info, &string, &len), "Conversion failed\n");
    CHECK_RESULT_AND_FREE("O:S-1-2-0");

    SetSecurityDescriptorOwner(&desc, sid_buf, TRUE);
    ok(ConvertSecurityDescriptorToStringSecurityDescriptorA(&desc, SDDL_REVISION_1, sec_info, &string, &len), "Conversion failed\n");
    CHECK_RESULT_AND_FREE("O:S-1-2-0");

    size = sizeof(sid_buf);
    CreateWellKnownSid(WinLocalSystemSid, NULL, sid_buf, &size);
    SetSecurityDescriptorOwner(&desc, sid_buf, TRUE);
    ok(ConvertSecurityDescriptorToStringSecurityDescriptorA(&desc, SDDL_REVISION_1, sec_info, &string, &len), "Conversion failed\n");
    CHECK_RESULT_AND_FREE("O:SY");

    ConvertStringSidToSidA("S-1-5-21-93476-23408-4576", &psid);
    SetSecurityDescriptorGroup(&desc, psid, TRUE);
    ok(ConvertSecurityDescriptorToStringSecurityDescriptorA(&desc, SDDL_REVISION_1, sec_info, &string, &len), "Conversion failed\n");
    CHECK_RESULT_AND_FREE("O:SYG:S-1-5-21-93476-23408-4576");

    ok(ConvertSecurityDescriptorToStringSecurityDescriptorA(&desc, SDDL_REVISION_1, GROUP_SECURITY_INFORMATION, &string, &len), "Conversion failed\n");
    CHECK_RESULT_AND_FREE("G:S-1-5-21-93476-23408-4576");

    pacl = (PACL)acl_buf;
    InitializeAcl(pacl, sizeof(acl_buf), ACL_REVISION);
    SetSecurityDescriptorDacl(&desc, TRUE, pacl, TRUE);
    ok(ConvertSecurityDescriptorToStringSecurityDescriptorA(&desc, SDDL_REVISION_1, sec_info, &string, &len), "Conversion failed\n");
    CHECK_RESULT_AND_FREE("O:SYG:S-1-5-21-93476-23408-4576D:");

    SetSecurityDescriptorDacl(&desc, TRUE, pacl, FALSE);
    ok(ConvertSecurityDescriptorToStringSecurityDescriptorA(&desc, SDDL_REVISION_1, sec_info, &string, &len), "Conversion failed\n");
    CHECK_RESULT_AND_FREE("O:SYG:S-1-5-21-93476-23408-4576D:");

    ConvertStringSidToSidA("S-1-5-6", &psid2);
    AddAccessAllowedAceEx(pacl, ACL_REVISION, NO_PROPAGATE_INHERIT_ACE, 0xf0000000, psid2);
    ok(ConvertSecurityDescriptorToStringSecurityDescriptorA(&desc, SDDL_REVISION_1, sec_info, &string, &len), "Conversion failed\n");
    CHECK_RESULT_AND_FREE("O:SYG:S-1-5-21-93476-23408-4576D:(A;NP;GAGXGWGR;;;SU)");

    AddAccessAllowedAceEx(pacl, ACL_REVISION, INHERIT_ONLY_ACE|INHERITED_ACE, 0x00000003, psid2);
    ok(ConvertSecurityDescriptorToStringSecurityDescriptorA(&desc, SDDL_REVISION_1, sec_info, &string, &len), "Conversion failed\n");
    CHECK_RESULT_AND_FREE("O:SYG:S-1-5-21-93476-23408-4576D:(A;NP;GAGXGWGR;;;SU)(A;IOID;CCDC;;;SU)");

    AddAccessDeniedAceEx(pacl, ACL_REVISION, OBJECT_INHERIT_ACE|CONTAINER_INHERIT_ACE, 0xffffffff, psid);
    ok(ConvertSecurityDescriptorToStringSecurityDescriptorA(&desc, SDDL_REVISION_1, sec_info, &string, &len), "Conversion failed\n");
    CHECK_RESULT_AND_FREE("O:SYG:S-1-5-21-93476-23408-4576D:(A;NP;GAGXGWGR;;;SU)(A;IOID;CCDC;;;SU)(D;OICI;0xffffffff;;;S-1-5-21-93476-23408-4576)");


    pacl = (PACL)acl_buf;
    InitializeAcl(pacl, sizeof(acl_buf), ACL_REVISION);
    SetSecurityDescriptorSacl(&desc, TRUE, pacl, FALSE);
    ok(ConvertSecurityDescriptorToStringSecurityDescriptorA(&desc, SDDL_REVISION_1, sec_info, &string, &len), "Conversion failed\n");
    CHECK_RESULT_AND_FREE("O:SYG:S-1-5-21-93476-23408-4576D:S:");

    /* fails in win2k */
    SetSecurityDescriptorDacl(&desc, TRUE, NULL, FALSE);
    AddAuditAccessAceEx(pacl, ACL_REVISION, VALID_INHERIT_FLAGS, KEY_READ|KEY_WRITE, psid2, TRUE, TRUE);
    ok(ConvertSecurityDescriptorToStringSecurityDescriptorA(&desc, SDDL_REVISION_1, sec_info, &string, &len), "Conversion failed\n");
    CHECK_ONE_OF_AND_FREE("O:SYG:S-1-5-21-93476-23408-4576D:S:(AU;OICINPIOIDSAFA;CCDCLCSWRPRC;;;SU)", /* XP */
        "O:SYG:S-1-5-21-93476-23408-4576D:NO_ACCESS_CONTROLS:(AU;OICINPIOIDSAFA;CCDCLCSWRPRC;;;SU)" /* Vista */);

    /* fails in win2k */
    AddAuditAccessAceEx(pacl, ACL_REVISION, NO_PROPAGATE_INHERIT_ACE, FILE_GENERIC_READ|FILE_GENERIC_WRITE, psid2, TRUE, FALSE);
    ok(ConvertSecurityDescriptorToStringSecurityDescriptorA(&desc, SDDL_REVISION_1, sec_info, &string, &len), "Conversion failed\n");
    CHECK_ONE_OF_AND_FREE("O:SYG:S-1-5-21-93476-23408-4576D:S:(AU;OICINPIOIDSAFA;CCDCLCSWRPRC;;;SU)(AU;NPSA;0x12019f;;;SU)", /* XP */
        "O:SYG:S-1-5-21-93476-23408-4576D:NO_ACCESS_CONTROLS:(AU;OICINPIOIDSAFA;CCDCLCSWRPRC;;;SU)(AU;NPSA;0x12019f;;;SU)" /* Vista */);

    LocalFree(psid2);
    LocalFree(psid);
}

static void test_SetSecurityDescriptorControl (PSECURITY_DESCRIPTOR sec)
{
    SECURITY_DESCRIPTOR_CONTROL ref;
    SECURITY_DESCRIPTOR_CONTROL test;

    SECURITY_DESCRIPTOR_CONTROL const mutable
        = SE_DACL_AUTO_INHERIT_REQ | SE_SACL_AUTO_INHERIT_REQ
        | SE_DACL_AUTO_INHERITED   | SE_SACL_AUTO_INHERITED
        | SE_DACL_PROTECTED        | SE_SACL_PROTECTED
        | 0x00000040               | 0x00000080        /* not defined in winnt.h */
        ;
    SECURITY_DESCRIPTOR_CONTROL const immutable
        = SE_OWNER_DEFAULTED       | SE_GROUP_DEFAULTED
        | SE_DACL_PRESENT          | SE_DACL_DEFAULTED
        | SE_SACL_PRESENT          | SE_SACL_DEFAULTED
        | SE_RM_CONTROL_VALID      | SE_SELF_RELATIVE
        ;

    int     bit;
    DWORD   dwRevision;
    LPCSTR  fmt = "Expected error %s, got %u\n";

    GetSecurityDescriptorControl (sec, &ref, &dwRevision);

    /* The mutable bits are mutable regardless of the truth of
       SE_DACL_PRESENT and/or SE_SACL_PRESENT */

    /* Check call barfs if any bit-of-interest is immutable */
    for (bit = 0; bit < 16; ++bit)
    {
        SECURITY_DESCRIPTOR_CONTROL const bitOfInterest = 1 << bit;
        SECURITY_DESCRIPTOR_CONTROL setOrClear = ref & bitOfInterest;

        SECURITY_DESCRIPTOR_CONTROL ctrl;

        DWORD   dwExpect  = (bitOfInterest & immutable)
                          ?  ERROR_INVALID_PARAMETER  :  0xbebecaca;
        LPCSTR  strExpect = (bitOfInterest & immutable)
                          ? "ERROR_INVALID_PARAMETER" : "0xbebecaca";

        ctrl = (bitOfInterest & mutable) ? ref + bitOfInterest : ref;
        setOrClear ^= bitOfInterest;
        SetLastError (0xbebecaca);
        SetSecurityDescriptorControl (sec, bitOfInterest, setOrClear);
        ok (GetLastError () == dwExpect, fmt, strExpect, GetLastError ());
        GetSecurityDescriptorControl(sec, &test, &dwRevision);
        expect_eq(test, ctrl, int, "%x");

        setOrClear ^= bitOfInterest;
        SetLastError (0xbebecaca);
        SetSecurityDescriptorControl (sec, bitOfInterest, setOrClear);
        ok (GetLastError () == dwExpect, fmt, strExpect, GetLastError ());
        GetSecurityDescriptorControl (sec, &test, &dwRevision);
        expect_eq(test, ref, int, "%x");
    }

    /* Check call barfs if any bit-to-set is immutable
       even when not a bit-of-interest */
    for (bit = 0; bit < 16; ++bit)
    {
        SECURITY_DESCRIPTOR_CONTROL const bitsOfInterest = mutable;
        SECURITY_DESCRIPTOR_CONTROL setOrClear = ref & bitsOfInterest;

        SECURITY_DESCRIPTOR_CONTROL ctrl;

        DWORD   dwExpect  = ((1 << bit) & immutable)
                          ?  ERROR_INVALID_PARAMETER  :  0xbebecaca;
        LPCSTR  strExpect = ((1 << bit) & immutable)
                          ? "ERROR_INVALID_PARAMETER" : "0xbebecaca";

        ctrl = ((1 << bit) & immutable) ? test : ref | mutable;
        setOrClear ^= bitsOfInterest;
        SetLastError (0xbebecaca);
        SetSecurityDescriptorControl (sec, bitsOfInterest, setOrClear | (1 << bit));
        ok (GetLastError () == dwExpect, fmt, strExpect, GetLastError ());
        GetSecurityDescriptorControl(sec, &test, &dwRevision);
        expect_eq(test, ctrl, int, "%x");

        ctrl = ((1 << bit) & immutable) ? test : ref | (1 << bit);
        setOrClear ^= bitsOfInterest;
        SetLastError (0xbebecaca);
        SetSecurityDescriptorControl (sec, bitsOfInterest, setOrClear | (1 << bit));
        ok (GetLastError () == dwExpect, fmt, strExpect, GetLastError ());
        GetSecurityDescriptorControl(sec, &test, &dwRevision);
        expect_eq(test, ctrl, int, "%x");
    }
}

static void test_PrivateObjectSecurity(void)
{
    SECURITY_INFORMATION sec_info = OWNER_SECURITY_INFORMATION|GROUP_SECURITY_INFORMATION|DACL_SECURITY_INFORMATION|SACL_SECURITY_INFORMATION;
    SECURITY_DESCRIPTOR_CONTROL ctrl;
    PSECURITY_DESCRIPTOR sec;
    DWORD dwDescSize;
    DWORD dwRevision;
    DWORD retSize;
    LPSTR string;
    ULONG len;
    PSECURITY_DESCRIPTOR buf;
    BOOL ret;

    ok(ConvertStringSecurityDescriptorToSecurityDescriptorA(
        "O:SY"
        "G:S-1-5-21-93476-23408-4576"
        "D:(A;NP;GAGXGWGR;;;SU)(A;IOID;CCDC;;;SU)"
          "(D;OICI;0xffffffff;;;S-1-5-21-93476-23408-4576)"
        "S:(AU;OICINPIOIDSAFA;CCDCLCSWRPRC;;;SU)(AU;NPSA;0x12019f;;;SU)",
        SDDL_REVISION_1, &sec, &dwDescSize), "Creating descriptor failed\n");

    test_SetSecurityDescriptorControl(sec);

    LocalFree(sec);

    ok(ConvertStringSecurityDescriptorToSecurityDescriptorA(
        "O:SY"
        "G:S-1-5-21-93476-23408-4576",
        SDDL_REVISION_1, &sec, &dwDescSize), "Creating descriptor failed\n");

    test_SetSecurityDescriptorControl(sec);

    LocalFree(sec);

    ok(ConvertStringSecurityDescriptorToSecurityDescriptorA(
        "O:SY"
        "G:S-1-5-21-93476-23408-4576"
        "D:(A;NP;GAGXGWGR;;;SU)(A;IOID;CCDC;;;SU)(D;OICI;0xffffffff;;;S-1-5-21-93476-23408-4576)"
        "S:(AU;OICINPIOIDSAFA;CCDCLCSWRPRC;;;SU)(AU;NPSA;0x12019f;;;SU)", SDDL_REVISION_1, &sec, &dwDescSize), "Creating descriptor failed\n");
    buf = malloc(dwDescSize);
    SetSecurityDescriptorControl(sec, SE_DACL_PROTECTED, SE_DACL_PROTECTED);
    GetSecurityDescriptorControl(sec, &ctrl, &dwRevision);
    expect_eq(ctrl, 0x9014, int, "%x");

    ret = GetPrivateObjectSecurity(sec, GROUP_SECURITY_INFORMATION, buf, dwDescSize, &retSize);
    ok(ret, "GetPrivateObjectSecurity failed (err=%lu)\n", GetLastError());
    ok(retSize <= dwDescSize, "Buffer too small (%ld vs %ld)\n", retSize, dwDescSize);
    ok(ConvertSecurityDescriptorToStringSecurityDescriptorA(buf, SDDL_REVISION_1, sec_info, &string, &len), "Conversion failed\n");
    CHECK_RESULT_AND_FREE("G:S-1-5-21-93476-23408-4576");
    GetSecurityDescriptorControl(buf, &ctrl, &dwRevision);
    expect_eq(ctrl, 0x8000, int, "%x");

    ret = GetPrivateObjectSecurity(sec, GROUP_SECURITY_INFORMATION|DACL_SECURITY_INFORMATION, buf, dwDescSize, &retSize);
    ok(ret, "GetPrivateObjectSecurity failed (err=%lu)\n", GetLastError());
    ok(retSize <= dwDescSize, "Buffer too small (%ld vs %ld)\n", retSize, dwDescSize);
    ret = ConvertSecurityDescriptorToStringSecurityDescriptorA(buf, SDDL_REVISION_1, sec_info, &string, &len);
    ok(ret, "Conversion failed err=%lu\n", GetLastError());
    CHECK_ONE_OF_AND_FREE("G:S-1-5-21-93476-23408-4576D:(A;NP;GAGXGWGR;;;SU)(A;IOID;CCDC;;;SU)(D;OICI;0xffffffff;;;S-1-5-21-93476-23408-4576)",
        "G:S-1-5-21-93476-23408-4576D:P(A;NP;GAGXGWGR;;;SU)(A;IOID;CCDC;;;SU)(D;OICI;0xffffffff;;;S-1-5-21-93476-23408-4576)"); /* Win7 */
    GetSecurityDescriptorControl(buf, &ctrl, &dwRevision);
    expect_eq(ctrl & (~ SE_DACL_PROTECTED), 0x8004, int, "%x");

    ret = GetPrivateObjectSecurity(sec, sec_info, buf, dwDescSize, &retSize);
    ok(ret, "GetPrivateObjectSecurity failed (err=%lu)\n", GetLastError());
    ok(retSize == dwDescSize, "Buffer too small (%ld vs %ld)\n", retSize, dwDescSize);
    ok(ConvertSecurityDescriptorToStringSecurityDescriptorA(buf, SDDL_REVISION_1, sec_info, &string, &len), "Conversion failed\n");
    CHECK_ONE_OF_AND_FREE("O:SY"
        "G:S-1-5-21-93476-23408-4576"
        "D:(A;NP;GAGXGWGR;;;SU)(A;IOID;CCDC;;;SU)(D;OICI;0xffffffff;;;S-1-5-21-93476-23408-4576)"
        "S:(AU;OICINPIOIDSAFA;CCDCLCSWRPRC;;;SU)(AU;NPSA;0x12019f;;;SU)",
      "O:SY"
        "G:S-1-5-21-93476-23408-4576"
        "D:P(A;NP;GAGXGWGR;;;SU)(A;IOID;CCDC;;;SU)(D;OICI;0xffffffff;;;S-1-5-21-93476-23408-4576)"
        "S:(AU;OICINPIOIDSAFA;CCDCLCSWRPRC;;;SU)(AU;NPSA;0x12019f;;;SU)"); /* Win7 */
    GetSecurityDescriptorControl(buf, &ctrl, &dwRevision);
    expect_eq(ctrl & (~ SE_DACL_PROTECTED), 0x8014, int, "%x");

    SetLastError(0xdeadbeef);
    ok(GetPrivateObjectSecurity(sec, sec_info, buf, 5, &retSize) == FALSE, "GetPrivateObjectSecurity should have failed\n");
    ok(GetLastError() == ERROR_INSUFFICIENT_BUFFER, "Expected error ERROR_INSUFFICIENT_BUFFER, got %lu\n", GetLastError());

    LocalFree(sec);
    free(buf);
}
#undef CHECK_RESULT_AND_FREE
#undef CHECK_ONE_OF_AND_FREE

static void test_InitializeAcl(void)
{
    char buffer[256];
    PACL pAcl = (PACL)buffer;
    BOOL ret;

    SetLastError(0xdeadbeef);
    ret = InitializeAcl(pAcl, sizeof(ACL) - 1, ACL_REVISION);
    if (!ret && GetLastError() == ERROR_CALL_NOT_IMPLEMENTED)
    {
        win_skip("InitializeAcl is not implemented\n");
        return;
    }

    ok(!ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER, "InitializeAcl with too small a buffer should have failed with ERROR_INSUFFICIENT_BUFFER instead of %ld\n", GetLastError());

    SetLastError(0xdeadbeef);
    ret = InitializeAcl(pAcl, 0xffffffff, ACL_REVISION);
    ok(!ret && GetLastError() == ERROR_INVALID_PARAMETER, "InitializeAcl with too large a buffer should have failed with ERROR_INVALID_PARAMETER instead of %ld\n", GetLastError());

    SetLastError(0xdeadbeef);
    ret = InitializeAcl(pAcl, sizeof(buffer), ACL_REVISION1);
    ok(!ret && GetLastError() == ERROR_INVALID_PARAMETER, "InitializeAcl(ACL_REVISION1) should have failed with ERROR_INVALID_PARAMETER instead of %ld\n", GetLastError());

    ret = InitializeAcl(pAcl, sizeof(buffer), ACL_REVISION2);
    ok(ret, "InitializeAcl(ACL_REVISION2) failed with error %ld\n", GetLastError());

    ret = IsValidAcl(pAcl);
    ok(ret, "IsValidAcl failed with error %ld\n", GetLastError());

    ret = InitializeAcl(pAcl, sizeof(buffer), ACL_REVISION3);
    ok(ret, "InitializeAcl(ACL_REVISION3) failed with error %ld\n", GetLastError());

    ret = IsValidAcl(pAcl);
    ok(ret, "IsValidAcl failed with error %ld\n", GetLastError());

    SetLastError(0xdeadbeef);
    ret = InitializeAcl(pAcl, sizeof(buffer), ACL_REVISION4);
    ok(ret, "InitializeAcl(ACL_REVISION4) failed with error %ld\n", GetLastError());

    ret = IsValidAcl(pAcl);
    ok(ret, "IsValidAcl failed with error %ld\n", GetLastError());

    SetLastError(0xdeadbeef);
    ret = InitializeAcl(pAcl, sizeof(buffer), -1);
    ok(!ret && GetLastError() == ERROR_INVALID_PARAMETER, "InitializeAcl(-1) failed with error %ld\n", GetLastError());
}

static void test_GetSecurityInfo(void)
{
    char domain_users_ptr[sizeof(TOKEN_USER) + sizeof(SID) + sizeof(DWORD)*SID_MAX_SUB_AUTHORITIES];
    char b[sizeof(TOKEN_USER) + sizeof(SID) + sizeof(DWORD)*SID_MAX_SUB_AUTHORITIES];
    char admin_ptr[sizeof(SID)+sizeof(ULONG)*SID_MAX_SUB_AUTHORITIES], dacl[100];
    PSID domain_users_sid = (PSID) domain_users_ptr, domain_sid;
    SID_IDENTIFIER_AUTHORITY sia = { SECURITY_NT_AUTHORITY };
    int domain_users_ace_id = -1, admins_ace_id = -1, i;
    DWORD sid_size = sizeof(admin_ptr), l = sizeof(b);
    SECURITY_ATTRIBUTES sa = {.nLength = sizeof(sa)};
    PSID admin_sid = (PSID) admin_ptr, user_sid;
    char sd[SECURITY_DESCRIPTOR_MIN_LENGTH];
    BOOL owner_defaulted, group_defaulted;
    BOOL dacl_defaulted, dacl_present;
    ACL_SIZE_INFORMATION acl_size;
    PSECURITY_DESCRIPTOR pSD;
    ACCESS_ALLOWED_ACE *ace;
    HANDLE token, obj;
    PSID owner, group;
    BOOL bret = TRUE;
    PACL pDacl;
    BYTE flags;
    DWORD ret;

    static const SE_OBJECT_TYPE kernel_types[] =
    {
        SE_FILE_OBJECT,
        SE_KERNEL_OBJECT,
        SE_WMIGUID_OBJECT,
    };

    static const SE_OBJECT_TYPE invalid_types[] =
    {
        SE_UNKNOWN_OBJECT_TYPE,
        SE_DS_OBJECT,
        SE_DS_OBJECT_ALL,
        SE_PROVIDER_DEFINED_OBJECT,
        SE_REGISTRY_WOW64_32KEY,
        SE_REGISTRY_WOW64_64KEY,
        0xdeadbeef,
    };

    if (!OpenThreadToken(GetCurrentThread(), TOKEN_READ, TRUE, &token))
    {
        if (GetLastError() != ERROR_NO_TOKEN) bret = FALSE;
        else if (!OpenProcessToken(GetCurrentProcess(), TOKEN_READ, &token)) bret = FALSE;
    }
    if (!bret)
    {
        win_skip("Failed to get current user token\n");
        return;
    }
    bret = GetTokenInformation(token, TokenUser, b, l, &l);
    ok(bret, "GetTokenInformation(TokenUser) failed with error %ld\n", GetLastError());
    CloseHandle( token );
    user_sid = ((TOKEN_USER *)b)->User.Sid;

    /* Create something.  Files have lots of associated security info.  */
    obj = CreateFileA(myARGV[0], GENERIC_READ|WRITE_DAC, FILE_SHARE_READ, NULL,
                      OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (obj == INVALID_HANDLE_VALUE)
    {
        skip("Couldn't create an object for GetSecurityInfo test\n");
        return;
    }

    ret = GetSecurityInfo(obj, SE_FILE_OBJECT,
                          OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
                          &owner, &group, &pDacl, NULL, &pSD);
    if (ret == ERROR_CALL_NOT_IMPLEMENTED)
    {
        win_skip("GetSecurityInfo is not implemented\n");
        CloseHandle(obj);
        return;
    }
    ok(ret == ERROR_SUCCESS, "GetSecurityInfo returned %ld\n", ret);
    ok(pSD != NULL, "GetSecurityInfo\n");
    ok(owner != NULL, "GetSecurityInfo\n");
    ok(group != NULL, "GetSecurityInfo\n");
    if (pDacl != NULL)
        ok(IsValidAcl(pDacl), "GetSecurityInfo\n");
    else
        win_skip("No ACL information returned\n");

    LocalFree(pSD);

    /* If we don't ask for the security descriptor, Windows will still give us
       the other stuff, leaving us no way to free it.  */
    ret = GetSecurityInfo(obj, SE_FILE_OBJECT,
                          OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
                          &owner, &group, &pDacl, NULL, NULL);
    ok(ret == ERROR_SUCCESS, "GetSecurityInfo returned %ld\n", ret);
    ok(owner != NULL, "GetSecurityInfo\n");
    ok(group != NULL, "GetSecurityInfo\n");
    if (pDacl != NULL)
        ok(IsValidAcl(pDacl), "GetSecurityInfo\n");
    else
        win_skip("No ACL information returned\n");

    /* Create security descriptor information and test that it comes back the same */
    pSD = &sd;
    pDacl = (PACL)&dacl;
    InitializeSecurityDescriptor(pSD, SECURITY_DESCRIPTOR_REVISION);
    CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, admin_sid, &sid_size);
    bret = InitializeAcl(pDacl, sizeof(dacl), ACL_REVISION);
    ok(bret, "Failed to initialize ACL.\n");
    bret = AddAccessAllowedAceEx(pDacl, ACL_REVISION, 0, GENERIC_ALL, user_sid);
    ok(bret, "Failed to add Current User to ACL.\n");
    bret = AddAccessAllowedAceEx(pDacl, ACL_REVISION, 0, GENERIC_ALL, admin_sid);
    ok(bret, "Failed to add Administrator Group to ACL.\n");
    bret = SetSecurityDescriptorDacl(pSD, TRUE, pDacl, FALSE);
    ok(bret, "Failed to add ACL to security descriptor.\n");
    ret = SetSecurityInfo(obj, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
                         NULL, NULL, pDacl, NULL);
    ok(ret == ERROR_SUCCESS, "SetSecurityInfo returned %ld\n", ret);
    ret = GetSecurityInfo(obj, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
                          NULL, NULL, &pDacl, NULL, &pSD);
    ok(ret == ERROR_SUCCESS, "GetSecurityInfo returned %ld\n", ret);
    ok(pDacl && IsValidAcl(pDacl), "GetSecurityInfo returned invalid DACL.\n");
    bret = GetAclInformation(pDacl, &acl_size, sizeof(acl_size), AclSizeInformation);
    ok(bret, "GetAclInformation failed\n");
    if (acl_size.AceCount > 0)
    {
        bret = GetAce(pDacl, 0, (VOID **)&ace);
        ok(bret, "Failed to get Current User ACE.\n");
        bret = EqualSid(&ace->SidStart, user_sid);
        ok(bret, "Current User ACE (%s) != Current User SID (%s).\n",
                     debugstr_sid(&ace->SidStart), debugstr_sid(user_sid));
        ok(((ACE_HEADER *)ace)->AceFlags == 0,
           "Current User ACE has unexpected flags (0x%x != 0x0)\n", ((ACE_HEADER *)ace)->AceFlags);
        ok(ace->Mask == 0x1f01ff, "Current User ACE has unexpected mask (0x%lx != 0x1f01ff)\n",
                                    ace->Mask);
    }
    if (acl_size.AceCount > 1)
    {
        bret = GetAce(pDacl, 1, (VOID **)&ace);
        ok(bret, "Failed to get Administators Group ACE.\n");
        bret = EqualSid(&ace->SidStart, admin_sid);
        ok(bret, "Administators Group ACE (%s) != Administators Group SID (%s).\n", debugstr_sid(&ace->SidStart), debugstr_sid(admin_sid));
        ok(((ACE_HEADER *)ace)->AceFlags == 0,
           "Administators Group ACE has unexpected flags (0x%x != 0x0)\n", ((ACE_HEADER *)ace)->AceFlags);
        ok(ace->Mask == 0x1f01ff, "Administators Group ACE has unexpected mask (0x%lx != 0x1f01ff)\n",
                                  ace->Mask);
    }
    LocalFree(pSD);
    CloseHandle(obj);

    /* Obtain the "domain users" SID from the user SID */
    if (!AllocateAndInitializeSid(&sia, 4, *GetSidSubAuthority(user_sid, 0),
                                  *GetSidSubAuthority(user_sid, 1),
                                  *GetSidSubAuthority(user_sid, 2),
                                  *GetSidSubAuthority(user_sid, 3), 0, 0, 0, 0, &domain_sid))
    {
        win_skip("Failed to get current domain SID\n");
        return;
    }
    sid_size = sizeof(domain_users_ptr);
    CreateWellKnownSid(WinAccountDomainUsersSid, domain_sid, domain_users_sid, &sid_size);
    FreeSid(domain_sid);

    /* Test querying the ownership of a process */
    ret = GetSecurityInfo(GetCurrentProcess(), SE_KERNEL_OBJECT,
                           OWNER_SECURITY_INFORMATION|GROUP_SECURITY_INFORMATION,
                           NULL, NULL, NULL, NULL, &pSD);
    ok(!ret, "GetNamedSecurityInfo failed with error %ld\n", ret);

    bret = GetSecurityDescriptorOwner(pSD, &owner, &owner_defaulted);
    ok(bret, "GetSecurityDescriptorOwner failed with error %ld\n", GetLastError());
    ok(owner != NULL, "owner should not be NULL\n");
    ok(EqualSid(owner, admin_sid) || EqualSid(owner, user_sid),
       "Process owner SID != Administrators SID.\n");

    bret = GetSecurityDescriptorGroup(pSD, &group, &group_defaulted);
    ok(bret, "GetSecurityDescriptorGroup failed with error %ld\n", GetLastError());
    ok(group != NULL, "group should not be NULL\n");
    ok(EqualSid(group, domain_users_sid), "Process group SID != Domain Users SID.\n");
    LocalFree(pSD);

    /* Test querying the DACL of a process */
    ret = GetSecurityInfo(GetCurrentProcess(), SE_KERNEL_OBJECT, DACL_SECURITY_INFORMATION,
                                   NULL, NULL, NULL, NULL, &pSD);
    ok(!ret, "GetSecurityInfo failed with error %ld\n", ret);

    bret = GetSecurityDescriptorDacl(pSD, &dacl_present, &pDacl, &dacl_defaulted);
    ok(bret, "GetSecurityDescriptorDacl failed with error %ld\n", GetLastError());
    ok(dacl_present, "DACL should be present\n");
    ok(pDacl && IsValidAcl(pDacl), "GetSecurityDescriptorDacl returned invalid DACL.\n");
    bret = GetAclInformation(pDacl, &acl_size, sizeof(acl_size), AclSizeInformation);
    ok(bret, "GetAclInformation failed\n");
    ok(acl_size.AceCount != 0, "GetAclInformation returned no ACLs\n");
    for (i=0; i<acl_size.AceCount; i++)
    {
        bret = GetAce(pDacl, i, (VOID **)&ace);
        ok(bret, "Failed to get ACE %d.\n", i);
        bret = EqualSid(&ace->SidStart, domain_users_sid);
        if (bret) domain_users_ace_id = i;
        bret = EqualSid(&ace->SidStart, admin_sid);
        if (bret) admins_ace_id = i;
    }
    ok(domain_users_ace_id != -1 || broken(domain_users_ace_id == -1) /* win2k */,
       "Domain Users ACE not found.\n");
    if (domain_users_ace_id != -1)
    {
        bret = GetAce(pDacl, domain_users_ace_id, (VOID **)&ace);
        ok(bret, "Failed to get Domain Users ACE.\n");
        flags = ((ACE_HEADER *)ace)->AceFlags;
        ok(flags == (INHERIT_ONLY_ACE|CONTAINER_INHERIT_ACE),
           "Domain Users ACE has unexpected flags (0x%x != 0x%x)\n", flags,
           INHERIT_ONLY_ACE|CONTAINER_INHERIT_ACE);
        ok(ace->Mask == GENERIC_READ, "Domain Users ACE has unexpected mask (0x%lx != 0x%x)\n",
                                      ace->Mask, GENERIC_READ);
    }
    ok(admins_ace_id != -1 || broken(admins_ace_id == -1) /* xp */,
       "Builtin Admins ACE not found.\n");
    if (admins_ace_id != -1)
    {
        bret = GetAce(pDacl, admins_ace_id, (VOID **)&ace);
        ok(bret, "Failed to get Builtin Admins ACE.\n");
        flags = ((ACE_HEADER *)ace)->AceFlags;
        ok(flags == 0x0, "Builtin Admins ACE has unexpected flags (0x%x != 0x0)\n", flags);
        ok(ace->Mask == PROCESS_ALL_ACCESS || broken(ace->Mask == 0x1f0fff) /* win2k */,
           "Builtin Admins ACE has unexpected mask (0x%lx != 0x%x)\n", ace->Mask, PROCESS_ALL_ACCESS);
    }
    LocalFree(pSD);

    ret = GetSecurityInfo(NULL, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, NULL, NULL, &pSD);
    ok(ret == ERROR_INVALID_HANDLE, "got error %lu\n", ret);

    ret = GetSecurityInfo(GetCurrentProcess(), SE_FILE_OBJECT,
            DACL_SECURITY_INFORMATION, NULL, NULL, NULL, NULL, &pSD);
    ok(!ret, "got error %lu\n", ret);
    LocalFree(pSD);

    sa.lpSecurityDescriptor = sd;
    obj = CreateEventA(&sa, TRUE, TRUE, NULL);
    pDacl = (PACL)&dacl;

    for (size_t i = 0; i < ARRAY_SIZE(kernel_types); ++i)
    {
        winetest_push_context("Type %#x", kernel_types[i]);

        ret = GetSecurityInfo(NULL, kernel_types[i],
                DACL_SECURITY_INFORMATION, NULL, NULL, NULL, NULL, &pSD);
        ok(ret == ERROR_INVALID_HANDLE, "got error %lu\n", ret);

        ret = GetSecurityInfo(GetCurrentProcess(), kernel_types[i],
                DACL_SECURITY_INFORMATION, NULL, NULL, NULL, NULL, &pSD);
        ok(!ret, "got error %lu\n", ret);
        LocalFree(pSD);

        ret = GetSecurityInfo(obj, kernel_types[i],
                DACL_SECURITY_INFORMATION, NULL, NULL, NULL, NULL, &pSD);
        ok(!ret, "got error %lu\n", ret);
        LocalFree(pSD);

        ret = SetSecurityInfo(NULL, kernel_types[i],
                DACL_SECURITY_INFORMATION, NULL, NULL, pDacl, NULL);
        ok(ret == ERROR_INVALID_HANDLE, "got error %lu\n", ret);

        ret = SetSecurityInfo(obj, kernel_types[i],
                DACL_SECURITY_INFORMATION, NULL, NULL, pDacl, NULL);
        ok(!ret || ret == ERROR_NO_SECURITY_ON_OBJECT /* win 7 */, "got error %lu\n", ret);

        winetest_pop_context();
    }

    ret = GetSecurityInfo(GetCurrentProcess(), SE_REGISTRY_KEY,
            DACL_SECURITY_INFORMATION, NULL, NULL, NULL, NULL, &pSD);
    todo_wine ok(ret == ERROR_INVALID_HANDLE, "got error %lu\n", ret);

    ret = GetSecurityInfo(obj, SE_REGISTRY_KEY,
            DACL_SECURITY_INFORMATION, NULL, NULL, NULL, NULL, &pSD);
    todo_wine ok(ret == ERROR_INVALID_HANDLE, "got error %lu\n", ret);

    CloseHandle(obj);

    for (size_t i = 0; i < ARRAY_SIZE(invalid_types); ++i)
    {
        winetest_push_context("Type %#x", invalid_types[i]);

        ret = GetSecurityInfo(NULL, invalid_types[i],
                DACL_SECURITY_INFORMATION, NULL, NULL, NULL, NULL, &pSD);
        ok(ret == ERROR_INVALID_HANDLE, "got error %lu\n", ret);

        ret = GetSecurityInfo((HANDLE)0xdeadbeef, invalid_types[i],
                DACL_SECURITY_INFORMATION, NULL, NULL, NULL, NULL, &pSD);
        todo_wine ok(ret == ERROR_INVALID_PARAMETER, "got error %lu\n", ret);

        ret = SetSecurityInfo(NULL, invalid_types[i],
                DACL_SECURITY_INFORMATION, NULL, NULL, pDacl, NULL);
        ok(ret == ERROR_INVALID_HANDLE, "got error %lu\n", ret);

        ret = SetSecurityInfo((HANDLE)0xdeadbeef, invalid_types[i],
                DACL_SECURITY_INFORMATION, NULL, NULL, pDacl, NULL);
        todo_wine ok(ret == ERROR_INVALID_PARAMETER, "got error %lu\n", ret);

        winetest_pop_context();
    }
}

static void test_GetSidSubAuthority(void)
{
    PSID psid = NULL;

    /* Note: on windows passing in an invalid index like -1, lets GetSidSubAuthority return 0x05000000 but
             still GetLastError returns ERROR_SUCCESS then. We don't test these unlikely cornercases here for now */
    ok(ConvertStringSidToSidA("S-1-5-21-93476-23408-4576",&psid),"ConvertStringSidToSidA failed\n");
    ok(IsValidSid(psid),"Sid is not valid\n");
    SetLastError(0xbebecaca);
    ok(*GetSidSubAuthorityCount(psid) == 4,"GetSidSubAuthorityCount gave %d expected 4\n", *GetSidSubAuthorityCount(psid));
    ok(GetLastError() == 0,"GetLastError returned %ld instead of 0\n",GetLastError());
    SetLastError(0xbebecaca);
    ok(*GetSidSubAuthority(psid,0) == 21,"GetSidSubAuthority gave %ld expected 21\n", *GetSidSubAuthority(psid,0));
    ok(GetLastError() == 0,"GetLastError returned %ld instead of 0\n",GetLastError());
    SetLastError(0xbebecaca);
    ok(*GetSidSubAuthority(psid,1) == 93476,"GetSidSubAuthority gave %ld expected 93476\n", *GetSidSubAuthority(psid,1));
    ok(GetLastError() == 0,"GetLastError returned %ld instead of 0\n",GetLastError());
    SetLastError(0xbebecaca);
    ok(GetSidSubAuthority(psid,4) != NULL,"Expected out of bounds GetSidSubAuthority to return a non-NULL pointer\n");
    ok(GetLastError() == 0,"GetLastError returned %ld instead of 0\n",GetLastError());
    LocalFree(psid);
}

static void test_CheckTokenMembership(void)
{
    static const struct
    {
        const char *name;
        DWORD flags;
        BOOL disable_user, restrict_user, restrict_everyone;
        BOOL user, everyone;
    }
    tests[] =
    {
        { "as it is",                     0, FALSE, FALSE, FALSE, TRUE,  TRUE },
        { "user for denial only",         0, TRUE,  FALSE, FALSE, FALSE, TRUE },
        { "restricted to the user",       0, FALSE, TRUE,  FALSE, TRUE,  FALSE },
        { "restricted to Everyone",       0, FALSE, FALSE, TRUE,  FALSE, TRUE },
        { "write-restricted to Everyone", WRITE_RESTRICTED, FALSE, FALSE, TRUE, TRUE, TRUE },
    };
    char user_buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE], everyone[SECURITY_MAX_SID_SIZE];
    char owner_rights[SECURITY_MAX_SID_SIZE];
    PTOKEN_GROUPS token_groups;
    SECURITY_ATTRIBUTES sa = { sizeof(sa) };
    HANDLE restricted;
    NTSTATUS status;
    PSID user;
    DWORD size, error;
    HANDLE process_token, token;
    BOOL is_member;
    BOOL ret;
    DWORD i;

    ret = OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE|TOKEN_QUERY, &process_token);
    ok(ret, "OpenProcessToken failed with error %ld\n", GetLastError());

    ret = DuplicateToken(process_token, SecurityImpersonation, &token);
    ok(ret, "DuplicateToken failed with error %ld\n", GetLastError());

    /* groups */
    ret = GetTokenInformation(token, TokenGroups, NULL, 0, &size);
    ok(!ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER,
        "GetTokenInformation(TokenGroups) %s with error %ld\n",
        ret ? "succeeded" : "failed", GetLastError());
    token_groups = malloc(size);
    ret = GetTokenInformation(token, TokenGroups, token_groups, size, &size);
    ok(ret, "GetTokenInformation(TokenGroups) failed with error %ld\n", GetLastError());

    for (i = 0; i < token_groups->GroupCount; i++)
    {
        if (token_groups->Groups[i].Attributes & SE_GROUP_ENABLED)
            break;
    }

    if (i == token_groups->GroupCount)
    {
        free(token_groups);
        CloseHandle(token);
        skip("user not a member of any group\n");
        return;
    }

    is_member = FALSE;
    ret = CheckTokenMembership(token, token_groups->Groups[i].Sid, &is_member);
    ok(ret, "CheckTokenMembership failed with error %ld\n", GetLastError());
    ok(is_member, "CheckTokenMembership should have detected sid as member\n");

    is_member = FALSE;
    ret = CheckTokenMembership(NULL, token_groups->Groups[i].Sid, &is_member);
    ok(ret, "CheckTokenMembership failed with error %ld\n", GetLastError());
    ok(is_member, "CheckTokenMembership should have detected sid as member\n");

    is_member = TRUE;
    SetLastError(0xdeadbeef);
    ret = CheckTokenMembership(process_token, token_groups->Groups[i].Sid, &is_member);
    ok(!ret && GetLastError() == ERROR_NO_IMPERSONATION_TOKEN,
        "CheckTokenMembership with process token %s with error %ld\n",
        ret ? "succeeded" : "failed", GetLastError());
    ok(!is_member, "CheckTokenMembership should have cleared is_member\n");
    CloseHandle(token);

    /* it is an access check: the user counts too, a SID for denial only does not, and restricting SIDs count as well */
    ret = GetTokenInformation(process_token, TokenUser, user_buffer, sizeof(user_buffer), &size);
    ok(ret, "GetTokenInformation(TokenUser) failed with error %ld\n", GetLastError());
    user = ((TOKEN_USER *)user_buffer)->User.Sid;
    size = sizeof(everyone);
    CreateWellKnownSid(WinWorldSid, NULL, everyone, &size);
    size = sizeof(owner_rights);
    CreateWellKnownSid(WinCreatorOwnerRightsSid, NULL, owner_rights, &size);
    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        SID_AND_ATTRIBUTES disable = { user }, restrict_sid = { tests[i].restrict_user ? user : everyone };

        winetest_push_context("%s", tests[i].name);
        ret = CreateRestrictedToken(process_token, tests[i].flags, tests[i].disable_user, &disable, 0, NULL,
                                    tests[i].restrict_user || tests[i].restrict_everyone, &restrict_sid, &restricted);
        ok(ret, "CreateRestrictedToken failed with error %ld\n", GetLastError());
        ret = DuplicateTokenEx(restricted, TOKEN_QUERY, NULL, SecurityIdentification, TokenImpersonation, &token);
        ok(ret, "DuplicateTokenEx failed with error %ld\n", GetLastError());
        CloseHandle(restricted);

        is_member = 0xdead;
        ret = CheckTokenMembership(token, user, &is_member);
        ok(ret, "CheckTokenMembership failed with error %ld\n", GetLastError());
        ok(is_member == tests[i].user, "user: got %d\n", is_member);
        is_member = 0xdead;
        ret = CheckTokenMembership(token, everyone, &is_member);
        ok(ret, "CheckTokenMembership failed with error %ld\n", GetLastError());
        ok(is_member == tests[i].everyone, "Everyone: got %d\n", is_member);
        is_member = 0xdead;
        ret = CheckTokenMembership(token, owner_rights, &is_member);
        ok(ret, "CheckTokenMembership failed with error %ld\n", GetLastError());
        ok(!is_member, "owner rights: got %d\n", is_member);
        CloseHandle(token);
        winetest_pop_context();
    }

    ret = DuplicateToken(process_token, SecurityAnonymous, &token);
    ok(ret, "DuplicateToken failed with error %ld\n", GetLastError());
    is_member = TRUE;
    SetLastError(0xdeadbeef);
    ret = CheckTokenMembership(token, everyone, &is_member);
    ok(!ret && GetLastError() == ERROR_BAD_IMPERSONATION_LEVEL, "got %d, error %ld\n", ret, GetLastError());
    ok(!is_member, "CheckTokenMembership should have cleared is_member\n");
    CloseHandle(token);

    /* without a token it is the thread's that counts, and the process's only when the thread has none */
    is_member = 0xdead;
    ret = CheckTokenMembership(NULL, user, &is_member);
    ok(ret, "CheckTokenMembership failed with error %ld\n", GetLastError());
    ok(is_member == TRUE, "got %d\n", is_member);

    ret = ImpersonateAnonymousToken(GetCurrentThread());
    ok(ret, "ImpersonateAnonymousToken failed with error %ld\n", GetLastError());
    is_member = 0xdead;
    ret = CheckTokenMembership(NULL, user, &is_member);
    error = GetLastError();
    RevertToSelf();
    ok(ret, "CheckTokenMembership failed with error %ld\n", error);
    ok(!is_member, "got %d\n", is_member);

    ret = ImpersonateSelf(SecurityAnonymous);
    ok(ret, "ImpersonateSelf failed with error %ld\n", GetLastError());
    is_member = 0xdead;
    ret = CheckTokenMembership(NULL, user, &is_member);
    error = GetLastError();
    RevertToSelf();
    ok(!ret && error == ERROR_CANT_OPEN_ANONYMOUS, "got %d, error %ld\n", ret, error);
    ok(!is_member, "got %d\n", is_member);

    ConvertStringSecurityDescriptorToSecurityDescriptorA("D:P(D;;GA;;;WD)", SDDL_REVISION_1, &sa.lpSecurityDescriptor, NULL);
    ret = DuplicateTokenEx(process_token, TOKEN_IMPERSONATE, &sa, SecurityImpersonation, TokenImpersonation, &token);
    ok(ret, "DuplicateTokenEx failed with error %ld\n", GetLastError());
    LocalFree(sa.lpSecurityDescriptor);
    ret = SetThreadToken(NULL, token);
    ok(ret, "SetThreadToken failed with error %ld\n", GetLastError());
    is_member = 0xdead;
    ret = CheckTokenMembership(NULL, user, &is_member);
    error = GetLastError();
    RevertToSelf();
    ok(!ret && error == ERROR_ACCESS_DENIED, "got %d, error %ld\n", ret, error);
    ok(!is_member, "got %d\n", is_member);

    /* the token of an AppContainer is a member of nothing */
    if (pNtCreateLowBoxToken)
    {
        SID_AND_ATTRIBUTES capability = { NULL, SE_GROUP_ENABLED };
        PSID sids[4];

        CloseHandle(token);
        ConvertStringSidToSidA("S-1-15-2-1-2-3-4-5-6-7", &sids[0]);
        ConvertStringSidToSidA("S-1-15-3-1", &sids[1]);
        ConvertStringSidToSidA("S-1-15-2-1", &sids[2]);
        sids[3] = user;
        capability.Sid = sids[1];
        status = pNtCreateLowBoxToken(&restricted, process_token, TOKEN_ALL_ACCESS, NULL, sids[0], 1, &capability, 0, NULL);
        ok(!status, "NtCreateLowBoxToken failed with status %#lx\n", status);
        ret = DuplicateTokenEx(restricted, TOKEN_QUERY, NULL, SecurityIdentification, TokenImpersonation, &token);
        ok(ret, "DuplicateTokenEx failed with error %ld\n", GetLastError());
        CloseHandle(restricted);
        for (i = 0; i < ARRAY_SIZE(sids); i++)
        {
            is_member = 0xdead;
            ret = CheckTokenMembership(token, sids[i], &is_member);
            ok(ret, "%lu: CheckTokenMembership failed with error %ld\n", i, GetLastError());
            ok(!is_member, "%lu: got %d\n", i, is_member);
        }
        for (i = 0; i < 3; i++) LocalFree(sids[i]);
    }

    free(token_groups);
    CloseHandle(token);
    CloseHandle(process_token);
}

static void test_EqualSid(void)
{
    PSID sid1, sid2;
    BOOL ret;
    SID_IDENTIFIER_AUTHORITY SIDAuthWorld = { SECURITY_WORLD_SID_AUTHORITY };
    SID_IDENTIFIER_AUTHORITY SIDAuthNT = { SECURITY_NT_AUTHORITY };

    SetLastError(0xdeadbeef);
    ret = AllocateAndInitializeSid(&SIDAuthNT, 2, SECURITY_BUILTIN_DOMAIN_RID,
        DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &sid1);
    if (!ret && GetLastError() == ERROR_CALL_NOT_IMPLEMENTED)
    {
        win_skip("AllocateAndInitializeSid is not implemented\n");
        return;
    }
    ok(ret, "AllocateAndInitializeSid failed with error %ld\n", GetLastError());
    ok(GetLastError() == 0xdeadbeef,
       "AllocateAndInitializeSid shouldn't have set last error to %ld\n",
       GetLastError());

    ret = AllocateAndInitializeSid(&SIDAuthWorld, 1, SECURITY_WORLD_RID,
        0, 0, 0, 0, 0, 0, 0, &sid2);
    ok(ret, "AllocateAndInitializeSid failed with error %ld\n", GetLastError());

    SetLastError(0xdeadbeef);
    ret = EqualSid(sid1, sid2);
    ok(!ret, "World and domain admins sids shouldn't have been equal\n");
    ok(GetLastError() == ERROR_SUCCESS,
       "EqualSid should have set last error to ERROR_SUCCESS instead of %ld\n",
       GetLastError());

    SetLastError(0xdeadbeef);
    sid2 = FreeSid(sid2);
    ok(!sid2, "FreeSid should have returned NULL instead of %p\n", sid2);
    ok(GetLastError() == 0xdeadbeef,
       "FreeSid shouldn't have set last error to %ld\n",
       GetLastError());

    ret = AllocateAndInitializeSid(&SIDAuthNT, 2, SECURITY_BUILTIN_DOMAIN_RID,
        DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &sid2);
    ok(ret, "AllocateAndInitializeSid failed with error %ld\n", GetLastError());

    SetLastError(0xdeadbeef);
    ret = EqualSid(sid1, sid2);
    ok(ret, "Same sids should have been equal %s != %s\n",
       debugstr_sid(sid1), debugstr_sid(sid2));
    ok(GetLastError() == ERROR_SUCCESS,
       "EqualSid should have set last error to ERROR_SUCCESS instead of %ld\n",
       GetLastError());

    ((SID *)sid2)->Revision = 2;
    SetLastError(0xdeadbeef);
    ret = EqualSid(sid1, sid2);
    ok(!ret, "EqualSid with invalid sid should have returned FALSE\n");
    ok(GetLastError() == ERROR_SUCCESS,
       "EqualSid should have set last error to ERROR_SUCCESS instead of %ld\n",
       GetLastError());
    ((SID *)sid2)->Revision = SID_REVISION;

    FreeSid(sid1);
    FreeSid(sid2);
}

static void test_GetUserNameA(void)
{
    char buffer[UNLEN + 1], filler[UNLEN + 1];
    DWORD required_len, buffer_len;
    BOOL ret;

    /* Test crashes on Windows. */
    if (0)
    {
        SetLastError(0xdeadbeef);
        GetUserNameA(NULL, NULL);
    }

    SetLastError(0xdeadbeef);
    required_len = 0;
    ret = GetUserNameA(NULL, &required_len);
    ok(ret == FALSE, "GetUserNameA returned %d\n", ret);
    ok(required_len != 0, "Outputted buffer length was %lu\n", required_len);
    ok(GetLastError() == ERROR_INSUFFICIENT_BUFFER, "Last error was %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    required_len = 1;
    ret = GetUserNameA(NULL, &required_len);
    ok(ret == FALSE, "GetUserNameA returned %d\n", ret);
    ok(required_len != 0 && required_len != 1, "Outputted buffer length was %lu\n", required_len);
    ok(GetLastError() == ERROR_INSUFFICIENT_BUFFER, "Last error was %lu\n", GetLastError());

    /* Tests crashes on Windows. */
    if (0)
    {
        SetLastError(0xdeadbeef);
        required_len = UNLEN + 1;
        GetUserNameA(NULL, &required_len);

        SetLastError(0xdeadbeef);
        GetUserNameA(buffer, NULL);
    }

    memset(filler, 'x', sizeof(filler));

    /* Note that GetUserNameA on XP and newer outputs the number of bytes
     * required for a Unicode string, which affects a test in the next block. */
    SetLastError(0xdeadbeef);
    memcpy(buffer, filler, sizeof(filler));
    required_len = 0;
    ret = GetUserNameA(buffer, &required_len);
    ok(ret == FALSE, "GetUserNameA returned %d\n", ret);
    ok(!memcmp(buffer, filler, sizeof(filler)), "Output buffer was altered\n");
    ok(required_len != 0, "Outputted buffer length was %lu\n", required_len);
    ok(GetLastError() == ERROR_INSUFFICIENT_BUFFER, "Last error was %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    memcpy(buffer, filler, sizeof(filler));
    buffer_len = required_len;
    ret = GetUserNameA(buffer, &buffer_len);
    ok(ret == TRUE, "GetUserNameA returned %d, last error %lu\n", ret, GetLastError());
    ok(memcmp(buffer, filler, sizeof(filler)) != 0, "Output buffer was untouched\n");
    ok(buffer_len == required_len ||
       broken(buffer_len == required_len / sizeof(WCHAR)), /* XP+ */
       "Outputted buffer length was %lu\n", buffer_len);

    /* Use the reported buffer size from the last GetUserNameA call and pass
     * a length that is one less than the required value. */
    SetLastError(0xdeadbeef);
    memcpy(buffer, filler, sizeof(filler));
    buffer_len--;
    ret = GetUserNameA(buffer, &buffer_len);
    ok(ret == FALSE, "GetUserNameA returned %d\n", ret);
    ok(!memcmp(buffer, filler, sizeof(filler)), "Output buffer was untouched\n");
    ok(buffer_len == required_len, "Outputted buffer length was %lu\n", buffer_len);
    ok(GetLastError() == ERROR_INSUFFICIENT_BUFFER, "Last error was %lu\n", GetLastError());
}

static void test_GetUserNameW(void)
{
    WCHAR buffer[UNLEN + 1], filler[UNLEN + 1];
    DWORD required_len, buffer_len;
    BOOL ret;

    /* Test crashes on Windows. */
    if (0)
    {
        SetLastError(0xdeadbeef);
        GetUserNameW(NULL, NULL);
    }

    SetLastError(0xdeadbeef);
    required_len = 0;
    ret = GetUserNameW(NULL, &required_len);
    ok(ret == FALSE, "GetUserNameW returned %d\n", ret);
    ok(required_len != 0, "Outputted buffer length was %lu\n", required_len);
    ok(GetLastError() == ERROR_INSUFFICIENT_BUFFER, "Last error was %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    required_len = 1;
    ret = GetUserNameW(NULL, &required_len);
    ok(ret == FALSE, "GetUserNameW returned %d\n", ret);
    ok(required_len != 0 && required_len != 1, "Outputted buffer length was %lu\n", required_len);
    ok(GetLastError() == ERROR_INSUFFICIENT_BUFFER, "Last error was %lu\n", GetLastError());

    /* Tests crash on Windows. */
    if (0)
    {
        SetLastError(0xdeadbeef);
        required_len = UNLEN + 1;
        GetUserNameW(NULL, &required_len);

        SetLastError(0xdeadbeef);
        GetUserNameW(buffer, NULL);
    }

    memset(filler, 'x', sizeof(filler));

    SetLastError(0xdeadbeef);
    memcpy(buffer, filler, sizeof(filler));
    required_len = 0;
    ret = GetUserNameW(buffer, &required_len);
    ok(ret == FALSE, "GetUserNameW returned %d\n", ret);
    ok(!memcmp(buffer, filler, sizeof(filler)), "Output buffer was altered\n");
    ok(required_len != 0, "Outputted buffer length was %lu\n", required_len);
    ok(GetLastError() == ERROR_INSUFFICIENT_BUFFER, "Last error was %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    memcpy(buffer, filler, sizeof(filler));
    buffer_len = required_len;
    ret = GetUserNameW(buffer, &buffer_len);
    ok(ret == TRUE, "GetUserNameW returned %d, last error %lu\n", ret, GetLastError());
    ok(memcmp(buffer, filler, sizeof(filler)) != 0, "Output buffer was untouched\n");
    ok(buffer_len == required_len, "Outputted buffer length was %lu\n", buffer_len);

    /* GetUserNameW on XP and newer writes a truncated portion of the username string to the buffer. */
    SetLastError(0xdeadbeef);
    memcpy(buffer, filler, sizeof(filler));
    buffer_len--;
    ret = GetUserNameW(buffer, &buffer_len);
    ok(ret == FALSE, "GetUserNameW returned %d\n", ret);
    ok(!memcmp(buffer, filler, sizeof(filler)) ||
       broken(memcmp(buffer, filler, sizeof(filler)) != 0), /* XP+ */
       "Output buffer was altered\n");
    ok(buffer_len == required_len, "Outputted buffer length was %lu\n", buffer_len);
    ok(GetLastError() == ERROR_INSUFFICIENT_BUFFER, "Last error was %lu\n", GetLastError());
}

static void test_CreateRestrictedToken(void)
{
    HANDLE process_token, token, r_token;
    PTOKEN_GROUPS token_groups, groups2;
    LUID_AND_ATTRIBUTES lattr;
    SID_AND_ATTRIBUTES sattr;
    SECURITY_IMPERSONATION_LEVEL level;
    SID *removed_sid = NULL;
    char privs_buffer[1000];
    TOKEN_PRIVILEGES *privs = (TOKEN_PRIVILEGES *)privs_buffer;
    PRIVILEGE_SET priv_set;
    TOKEN_TYPE type;
    BOOL is_member;
    DWORD size;
    LUID luid = { 0, 0 };
    BOOL ret;
    DWORD i;

    ret = OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE|TOKEN_QUERY, &process_token);
    ok(ret, "got error %ld\n", GetLastError());

    ret = DuplicateTokenEx(process_token, TOKEN_DUPLICATE|TOKEN_ADJUST_GROUPS|TOKEN_QUERY,
        NULL, SecurityImpersonation, TokenImpersonation, &token);
    ok(ret, "got error %ld\n", GetLastError());

    ret = GetTokenInformation(token, TokenGroups, NULL, 0, &size);
    ok(!ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER,
        "got %d with error %ld\n", ret, GetLastError());
    token_groups = malloc(size);
    ret = GetTokenInformation(token, TokenGroups, token_groups, size, &size);
    ok(ret, "got error %ld\n", GetLastError());

    for (i = 0; i < token_groups->GroupCount; i++)
    {
        if (token_groups->Groups[i].Attributes & SE_GROUP_ENABLED)
        {
            removed_sid = token_groups->Groups[i].Sid;
            break;
        }
    }
    ok(!!removed_sid, "user is not a member of any group\n");

    is_member = FALSE;
    ret = CheckTokenMembership(token, removed_sid, &is_member);
    ok(ret, "got error %ld\n", GetLastError());
    ok(is_member, "not a member\n");

    sattr.Sid = removed_sid;
    sattr.Attributes = 0;
    r_token = NULL;
    ret = CreateRestrictedToken(token, 0, 1, &sattr, 0, NULL, 0, NULL, &r_token);
    ok(ret, "got error %ld\n", GetLastError());

    is_member = TRUE;
    ret = CheckTokenMembership(r_token, removed_sid, &is_member);
    ok(ret, "got error %ld\n", GetLastError());
    ok(!is_member, "not a member\n");

    ret = GetTokenInformation(r_token, TokenGroups, NULL, 0, &size);
    ok(!ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER, "got %d with error %ld\n",
        ret, GetLastError());
    groups2 = malloc(size);
    ret = GetTokenInformation(r_token, TokenGroups, groups2, size, &size);
    ok(ret, "got error %ld\n", GetLastError());

    for (i = 0; i < groups2->GroupCount; i++)
    {
        if (EqualSid(groups2->Groups[i].Sid, removed_sid))
        {
            DWORD attr = groups2->Groups[i].Attributes;
            ok(attr & SE_GROUP_USE_FOR_DENY_ONLY, "got wrong attributes %#lx\n", attr);
            ok(!(attr & SE_GROUP_ENABLED), "got wrong attributes %#lx\n", attr);
            break;
        }
    }

    free(groups2);

    size = sizeof(type);
    ret = GetTokenInformation(r_token, TokenType, &type, size, &size);
    ok(ret, "got error %ld\n", GetLastError());
    ok(type == TokenImpersonation, "got type %u\n", type);

    size = sizeof(level);
    ret = GetTokenInformation(r_token, TokenImpersonationLevel, &level, size, &size);
    ok(ret, "got error %ld\n", GetLastError());
    ok(level == SecurityImpersonation, "got level %u\n", type);

    CloseHandle(r_token);

    r_token = NULL;
    ret = CreateRestrictedToken(process_token, 0, 1, &sattr, 0, NULL, 0, NULL, &r_token);
    ok(ret, "got error %lu\n", GetLastError());

    size = sizeof(type);
    ret = GetTokenInformation(r_token, TokenType, &type, size, &size);
    ok(ret, "got error %lu\n", GetLastError());
    ok(type == TokenPrimary, "got type %u\n", type);

    CloseHandle(r_token);

    ret = GetTokenInformation(token, TokenPrivileges, privs, sizeof(privs_buffer), &size);
    ok(ret, "got error %lu\n", GetLastError());

    for (i = 0; i < privs->PrivilegeCount; i++)
    {
        if (privs->Privileges[i].Attributes & SE_PRIVILEGE_ENABLED)
        {
            luid = privs->Privileges[i].Luid;
            break;
        }
    }
    ok(i < privs->PrivilegeCount, "user has no privileges\n");

    lattr.Luid = luid;
    lattr.Attributes = 0;
    r_token = NULL;
    ret = CreateRestrictedToken(token, 0, 0, NULL, 1, &lattr, 0, NULL, &r_token);
    ok(ret, "got error %lu\n", GetLastError());

    priv_set.PrivilegeCount = 1;
    priv_set.Control = 0;
    priv_set.Privilege[0].Luid = luid;
    priv_set.Privilege[0].Attributes = 0;
    ret = PrivilegeCheck(r_token, &priv_set, &is_member);
    ok(ret, "got error %lu\n", GetLastError());
    ok(!is_member, "privilege should not be enabled\n");

    ret = GetTokenInformation(r_token, TokenPrivileges, privs, sizeof(privs_buffer), &size);
    ok(ret, "got error %lu\n", GetLastError());

    is_member = FALSE;
    for (i = 0; i < privs->PrivilegeCount; i++)
    {
        if (!memcmp(&privs->Privileges[i].Luid, &luid, sizeof(luid)))
            is_member = TRUE;
    }
    ok(!is_member, "disabled privilege should not be present\n");

    CloseHandle(r_token);

    removed_sid->SubAuthority[0] = 0xdeadbeef;
    lattr.Luid.LowPart = 0xdeadbeef;
    r_token = NULL;
    ret = CreateRestrictedToken(token, 0, 1, &sattr, 1, &lattr, 0, NULL, &r_token);
    ok(ret, "got error %lu\n", GetLastError());
    CloseHandle(r_token);

    free(token_groups);
    CloseHandle(token);
    CloseHandle(process_token);
}

/* a default descriptor Wine does not give yet: mutexes, events, semaphores; a named pipe has Windows' (B165) */
static BOOL default_sd_todo = TRUE;

static void validate_default_security_descriptor(SECURITY_DESCRIPTOR *sd)
{
    BOOL ret, present, defaulted;
    ACL *acl;
    void *sid;

    ret = IsValidSecurityDescriptor(sd);
    ok(ret, "security descriptor is not valid\n");

    present = -1;
    defaulted = -1;
    acl = (void *)0xdeadbeef;
    SetLastError(0xdeadbeef);
    ret = GetSecurityDescriptorDacl(sd, &present, &acl, &defaulted);
    ok(ret, "GetSecurityDescriptorDacl error %ld\n", GetLastError());
    todo_wine_if(default_sd_todo)
    ok(present == 1, "acl is not present\n");
    todo_wine_if(default_sd_todo)
    ok(acl != (void *)0xdeadbeef && acl != NULL, "acl pointer is not set\n");
    ok(defaulted == 0, "defaulted is set to TRUE\n");

    defaulted = -1;
    sid = (void *)0xdeadbeef;
    SetLastError(0xdeadbeef);
    ret = GetSecurityDescriptorOwner(sd, &sid, &defaulted);
    ok(ret, "GetSecurityDescriptorOwner error %ld\n", GetLastError());
    todo_wine_if(default_sd_todo)
    ok(sid != (void *)0xdeadbeef && sid != NULL, "sid pointer is not set\n");
    ok(defaulted == 0, "defaulted is set to TRUE\n");

    defaulted = -1;
    sid = (void *)0xdeadbeef;
    SetLastError(0xdeadbeef);
    ret = GetSecurityDescriptorGroup(sd, &sid, &defaulted);
    ok(ret, "GetSecurityDescriptorGroup error %ld\n", GetLastError());
    todo_wine_if(default_sd_todo)
    ok(sid != (void *)0xdeadbeef && sid != NULL, "sid pointer is not set\n");
    ok(defaulted == 0, "defaulted is set to TRUE\n");
}

static void test_default_handle_security(HANDLE token, HANDLE handle, GENERIC_MAPPING *mapping)
{
    DWORD ret, granted, priv_set_len;
    BOOL status;
    PRIVILEGE_SET priv_set;
    SECURITY_DESCRIPTOR *sd;

    sd = test_get_security_descriptor(handle, __LINE__);
    validate_default_security_descriptor(sd);

    priv_set_len = sizeof(priv_set);
    granted = 0xdeadbeef;
    status = 0xdeadbeef;
    SetLastError(0xdeadbeef);
    ret = AccessCheck(sd, token, MAXIMUM_ALLOWED, mapping, &priv_set, &priv_set_len, &granted, &status);
todo_wine_if(default_sd_todo) {
    ok(ret, "AccessCheck error %ld\n", GetLastError());
    ok(status == 1, "expected 1, got %d\n", status);
    ok(granted == mapping->GenericAll, "expected all access %#lx, got %#lx\n", mapping->GenericAll, granted);
}
    priv_set_len = sizeof(priv_set);
    granted = 0xdeadbeef;
    status = 0xdeadbeef;
    SetLastError(0xdeadbeef);
    ret = AccessCheck(sd, token, 0, mapping, &priv_set, &priv_set_len, &granted, &status);
todo_wine_if(default_sd_todo) {
    ok(ret, "AccessCheck error %ld\n", GetLastError());
    ok(status == 0, "expected 0, got %d\n", status);
    ok(granted == 0, "expected 0, got %#lx\n", granted);
}
    priv_set_len = sizeof(priv_set);
    granted = 0xdeadbeef;
    status = 0xdeadbeef;
    SetLastError(0xdeadbeef);
    ret = AccessCheck(sd, token, ACCESS_SYSTEM_SECURITY, mapping, &priv_set, &priv_set_len, &granted, &status);
todo_wine_if(default_sd_todo) {
    ok(ret, "AccessCheck error %ld\n", GetLastError());
    ok(status == 0, "expected 0, got %d\n", status);
    ok(granted == 0, "expected 0, got %#lx\n", granted);
}
    priv_set_len = sizeof(priv_set);
    granted = 0xdeadbeef;
    status = 0xdeadbeef;
    SetLastError(0xdeadbeef);
    ret = AccessCheck(sd, token, mapping->GenericRead, mapping, &priv_set, &priv_set_len, &granted, &status);
todo_wine_if(default_sd_todo) {
    ok(ret, "AccessCheck error %ld\n", GetLastError());
    ok(status == 1, "expected 1, got %d\n", status);
    ok(granted == mapping->GenericRead, "expected read access %#lx, got %#lx\n", mapping->GenericRead, granted);
}
    priv_set_len = sizeof(priv_set);
    granted = 0xdeadbeef;
    status = 0xdeadbeef;
    SetLastError(0xdeadbeef);
    ret = AccessCheck(sd, token, mapping->GenericWrite, mapping, &priv_set, &priv_set_len, &granted, &status);
todo_wine_if(default_sd_todo) {
    ok(ret, "AccessCheck error %ld\n", GetLastError());
    ok(status == 1, "expected 1, got %d\n", status);
    ok(granted == mapping->GenericWrite, "expected write access %#lx, got %#lx\n", mapping->GenericWrite, granted);
}
    priv_set_len = sizeof(priv_set);
    granted = 0xdeadbeef;
    status = 0xdeadbeef;
    SetLastError(0xdeadbeef);
    ret = AccessCheck(sd, token, mapping->GenericExecute, mapping, &priv_set, &priv_set_len, &granted, &status);
todo_wine_if(default_sd_todo) {
    ok(ret, "AccessCheck error %ld\n", GetLastError());
    ok(status == 1, "expected 1, got %d\n", status);
    ok(granted == mapping->GenericExecute, "expected execute access %#lx, got %#lx\n", mapping->GenericExecute, granted);
}
    free(sd);
}

static ACCESS_MASK get_obj_access(HANDLE obj)
{
    OBJECT_BASIC_INFORMATION info;
    NTSTATUS status;

    status = NtQueryObject(obj, ObjectBasicInformation, &info, sizeof(info), NULL);
    ok(!status, "NtQueryObject error %#lx\n", status);

    return info.GrantedAccess;
}

static void test_mutex_security(HANDLE token)
{
    DWORD ret, i, access;
    HANDLE mutex, dup;
    GENERIC_MAPPING mapping = { STANDARD_RIGHTS_READ | MUTANT_QUERY_STATE | SYNCHRONIZE,
                                STANDARD_RIGHTS_WRITE | MUTEX_MODIFY_STATE | SYNCHRONIZE,
                                STANDARD_RIGHTS_EXECUTE | SYNCHRONIZE,
                                STANDARD_RIGHTS_ALL | MUTEX_ALL_ACCESS };
    static const struct
    {
        int generic, mapped;
    } map[] =
    {
        { 0, 0 },
        { GENERIC_READ, STANDARD_RIGHTS_READ | MUTANT_QUERY_STATE },
        { GENERIC_WRITE, STANDARD_RIGHTS_WRITE },
        { GENERIC_EXECUTE, STANDARD_RIGHTS_EXECUTE | SYNCHRONIZE },
        { GENERIC_ALL, STANDARD_RIGHTS_ALL | MUTANT_QUERY_STATE }
    };

    SetLastError(0xdeadbeef);
    mutex = OpenMutexA(0, FALSE, "WineTestMutex");
    ok(!mutex, "mutex should not exist\n");
    ok(GetLastError() == ERROR_FILE_NOT_FOUND, "wrong error %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    mutex = CreateMutexA(NULL, FALSE, "WineTestMutex");
    ok(mutex != 0, "CreateMutex error %ld\n", GetLastError());

    access = get_obj_access(mutex);
    ok(access == MUTANT_ALL_ACCESS, "expected MUTANT_ALL_ACCESS, got %#lx\n", access);

    for (i = 0; i < ARRAY_SIZE(map); i++)
    {
        SetLastError( 0xdeadbeef );
        ret = DuplicateHandle(GetCurrentProcess(), mutex, GetCurrentProcess(), &dup,
                              map[i].generic, FALSE, 0);
        ok(ret, "DuplicateHandle error %ld\n", GetLastError());

        access = get_obj_access(dup);
        ok(access == map[i].mapped, "%ld: expected %#x, got %#lx\n", i, map[i].mapped, access);

        CloseHandle(dup);

        SetLastError(0xdeadbeef);
        dup = OpenMutexA(0, FALSE, "WineTestMutex");
        ok(!dup, "OpenMutex should fail\n");
        ok(GetLastError() == ERROR_ACCESS_DENIED, "wrong error %lu\n", GetLastError());
    }

    test_default_handle_security(token, mutex, &mapping);

    CloseHandle (mutex);
}

static void test_event_security(HANDLE token)
{
    DWORD ret, i, access;
    HANDLE event, dup;
    GENERIC_MAPPING mapping = { STANDARD_RIGHTS_READ | EVENT_QUERY_STATE | SYNCHRONIZE,
                                STANDARD_RIGHTS_WRITE | EVENT_MODIFY_STATE | SYNCHRONIZE,
                                STANDARD_RIGHTS_EXECUTE | SYNCHRONIZE,
                                STANDARD_RIGHTS_ALL | EVENT_ALL_ACCESS };
    static const struct
    {
        int generic, mapped;
    } map[] =
    {
        { 0, 0 },
        { GENERIC_READ, STANDARD_RIGHTS_READ | EVENT_QUERY_STATE },
        { GENERIC_WRITE, STANDARD_RIGHTS_WRITE | EVENT_MODIFY_STATE },
        { GENERIC_EXECUTE, STANDARD_RIGHTS_EXECUTE | SYNCHRONIZE },
        { GENERIC_ALL, STANDARD_RIGHTS_ALL | EVENT_QUERY_STATE | EVENT_MODIFY_STATE }
    };

    SetLastError(0xdeadbeef);
    event = OpenEventA(0, FALSE, "WineTestEvent");
    ok(!event, "event should not exist\n");
    ok(GetLastError() == ERROR_FILE_NOT_FOUND, "wrong error %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    event = CreateEventA(NULL, FALSE, FALSE, "WineTestEvent");
    ok(event != 0, "CreateEvent error %ld\n", GetLastError());

    access = get_obj_access(event);
    ok(access == EVENT_ALL_ACCESS, "expected EVENT_ALL_ACCESS, got %#lx\n", access);

    for (i = 0; i < ARRAY_SIZE(map); i++)
    {
        SetLastError( 0xdeadbeef );
        ret = DuplicateHandle(GetCurrentProcess(), event, GetCurrentProcess(), &dup,
                              map[i].generic, FALSE, 0);
        ok(ret, "DuplicateHandle error %ld\n", GetLastError());

        access = get_obj_access(dup);
        ok(access == map[i].mapped, "%ld: expected %#x, got %#lx\n", i, map[i].mapped, access);

        CloseHandle(dup);

        SetLastError(0xdeadbeef);
        dup = OpenEventA(0, FALSE, "WineTestEvent");
        ok(!dup, "OpenEvent should fail\n");
        ok(GetLastError() == ERROR_ACCESS_DENIED, "wrong error %lu\n", GetLastError());
    }

    test_default_handle_security(token, event, &mapping);

    CloseHandle(event);
}

static void test_semaphore_security(HANDLE token)
{
    DWORD ret, i, access;
    HANDLE sem, dup;
    GENERIC_MAPPING mapping = { STANDARD_RIGHTS_READ | SEMAPHORE_QUERY_STATE,
                                STANDARD_RIGHTS_WRITE | SEMAPHORE_MODIFY_STATE,
                                STANDARD_RIGHTS_EXECUTE | SYNCHRONIZE,
                                STANDARD_RIGHTS_ALL | SEMAPHORE_ALL_ACCESS };
    static const struct
    {
        int generic, mapped;
    } map[] =
    {
        { 0, 0 },
        { GENERIC_READ, STANDARD_RIGHTS_READ | SEMAPHORE_QUERY_STATE },
        { GENERIC_WRITE, STANDARD_RIGHTS_WRITE | SEMAPHORE_MODIFY_STATE },
        { GENERIC_EXECUTE, STANDARD_RIGHTS_EXECUTE | SYNCHRONIZE },
        { GENERIC_ALL, STANDARD_RIGHTS_ALL | SEMAPHORE_QUERY_STATE | SEMAPHORE_MODIFY_STATE }
    };

    SetLastError(0xdeadbeef);
    sem = OpenSemaphoreA(0, FALSE, "WineTestSemaphore");
    ok(!sem, "semaphore should not exist\n");
    ok(GetLastError() == ERROR_FILE_NOT_FOUND, "wrong error %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    sem = CreateSemaphoreA(NULL, 0, 10, "WineTestSemaphore");
    ok(sem != 0, "CreateSemaphore error %ld\n", GetLastError());

    access = get_obj_access(sem);
    ok(access == SEMAPHORE_ALL_ACCESS, "expected SEMAPHORE_ALL_ACCESS, got %#lx\n", access);

    for (i = 0; i < ARRAY_SIZE(map); i++)
    {
        SetLastError( 0xdeadbeef );
        ret = DuplicateHandle(GetCurrentProcess(), sem, GetCurrentProcess(), &dup,
                              map[i].generic, FALSE, 0);
        ok(ret, "DuplicateHandle error %ld\n", GetLastError());

        access = get_obj_access(dup);
        ok(access == map[i].mapped, "%ld: expected %#x, got %#lx\n", i, map[i].mapped, access);

        CloseHandle(dup);
    }

    test_default_handle_security(token, sem, &mapping);

    CloseHandle(sem);
}

#define WINE_TEST_PIPE "\\\\.\\pipe\\WineTestPipe"
static void test_named_pipe_security(HANDLE token)
{
    DWORD ret, i, access;
    HANDLE pipe, file, dup;
    GENERIC_MAPPING mapping = { FILE_GENERIC_READ,
                                FILE_GENERIC_WRITE,
                                FILE_GENERIC_EXECUTE,
                                STANDARD_RIGHTS_ALL | FILE_ALL_ACCESS };
    static const struct
    {
        int generic, mapped;
    } map[] =
    {
        { 0, 0 },
        { GENERIC_READ, FILE_GENERIC_READ },
        { GENERIC_WRITE, FILE_GENERIC_WRITE },
        { GENERIC_EXECUTE, FILE_GENERIC_EXECUTE },
        { GENERIC_ALL, STANDARD_RIGHTS_ALL | FILE_ALL_ACCESS }
    };
    static const struct
    {
        DWORD open_mode;
        DWORD access;
    } creation_access[] =
    {
        { PIPE_ACCESS_INBOUND, FILE_GENERIC_READ },
        { PIPE_ACCESS_OUTBOUND, FILE_GENERIC_WRITE },
        { PIPE_ACCESS_DUPLEX, FILE_GENERIC_READ|FILE_GENERIC_WRITE },
        { PIPE_ACCESS_INBOUND|WRITE_DAC, FILE_GENERIC_READ|WRITE_DAC },
        { PIPE_ACCESS_INBOUND|WRITE_OWNER, FILE_GENERIC_READ|WRITE_OWNER }
        /* ACCESS_SYSTEM_SECURITY is also valid, but will fail with ERROR_PRIVILEGE_NOT_HELD */
    };

    /* Test the different security access options for pipes */
    for (i = 0; i < ARRAY_SIZE(creation_access); i++)
    {
        SetLastError(0xdeadbeef);
        pipe = CreateNamedPipeA(WINE_TEST_PIPE, creation_access[i].open_mode,
                                PIPE_TYPE_BYTE | PIPE_NOWAIT, PIPE_UNLIMITED_INSTANCES, 0, 0,
                                NMPWAIT_USE_DEFAULT_WAIT, NULL);
        ok(pipe != INVALID_HANDLE_VALUE, "CreateNamedPipe(0x%lx) error %ld\n",
                                         creation_access[i].open_mode, GetLastError());
        access = get_obj_access(pipe);
        ok(access == creation_access[i].access,
           "CreateNamedPipeA(0x%lx) pipe expected access 0x%lx (got 0x%lx)\n",
           creation_access[i].open_mode, creation_access[i].access, access);
        CloseHandle(pipe);
    }

    SetLastError(0xdeadbeef);
    pipe = CreateNamedPipeA(WINE_TEST_PIPE, PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE,
                            PIPE_TYPE_BYTE | PIPE_NOWAIT, PIPE_UNLIMITED_INSTANCES,
                            0, 0, NMPWAIT_USE_DEFAULT_WAIT, NULL);
    ok(pipe != INVALID_HANDLE_VALUE, "CreateNamedPipe error %ld\n", GetLastError());

    default_sd_todo = FALSE;
    test_default_handle_security(token, pipe, &mapping);
    default_sd_todo = TRUE;

    SetLastError(0xdeadbeef);
    file = CreateFileA(WINE_TEST_PIPE, FILE_ALL_ACCESS, 0, NULL, OPEN_EXISTING, 0, 0);
    ok(file != INVALID_HANDLE_VALUE, "CreateFile error %ld\n", GetLastError());

    access = get_obj_access(file);
    ok(access == FILE_ALL_ACCESS, "expected FILE_ALL_ACCESS, got %#lx\n", access);

    for (i = 0; i < ARRAY_SIZE(map); i++)
    {
        SetLastError( 0xdeadbeef );
        ret = DuplicateHandle(GetCurrentProcess(), file, GetCurrentProcess(), &dup,
                              map[i].generic, FALSE, 0);
        ok(ret, "DuplicateHandle error %ld\n", GetLastError());

        access = get_obj_access(dup);
        ok(access == map[i].mapped, "%ld: expected %#x, got %#lx\n", i, map[i].mapped, access);

        CloseHandle(dup);
    }

    CloseHandle(file);
    CloseHandle(pipe);

    SetLastError(0xdeadbeef);
    file = CreateFileA("\\\\.\\pipe\\", FILE_ALL_ACCESS, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, 0);
    ok(file != INVALID_HANDLE_VALUE || broken(file == INVALID_HANDLE_VALUE) /* before Vista */, "CreateFile error %ld\n", GetLastError());

    if (file != INVALID_HANDLE_VALUE)
    {
        access = get_obj_access(file);
        ok(access == FILE_ALL_ACCESS, "expected FILE_ALL_ACCESS, got %#lx\n", access);

        for (i = 0; i < ARRAY_SIZE(map); i++)
        {
            SetLastError( 0xdeadbeef );
            ret = DuplicateHandle(GetCurrentProcess(), file, GetCurrentProcess(), &dup,
                                  map[i].generic, FALSE, 0);
            ok(ret, "DuplicateHandle error %ld\n", GetLastError());

            access = get_obj_access(dup);
            ok(access == map[i].mapped, "%ld: expected %#x, got %#lx\n", i, map[i].mapped, access);
            CloseHandle(dup);
        }
    }

    CloseHandle(file);
}

static void test_file_security(HANDLE token)
{
    DWORD ret, i, access, bytes;
    HANDLE file, dup;
    static const struct
    {
        int generic, mapped;
    } map[] =
    {
        { 0, 0 },
        { GENERIC_READ, FILE_GENERIC_READ },
        { GENERIC_WRITE, FILE_GENERIC_WRITE },
        { GENERIC_EXECUTE, FILE_GENERIC_EXECUTE },
        { GENERIC_ALL, STANDARD_RIGHTS_ALL | FILE_ALL_ACCESS }
    };
    char temp_path[MAX_PATH];
    char file_name[MAX_PATH];
    char buf[16];

    GetTempPathA(MAX_PATH, temp_path);
    GetTempFileNameA(temp_path, "tmp", 0, file_name);

    /* file */
    SetLastError(0xdeadbeef);
    file = CreateFileA(file_name, GENERIC_ALL, 0, NULL, CREATE_ALWAYS, 0, NULL);
    ok(file != INVALID_HANDLE_VALUE, "CreateFile error %ld\n", GetLastError());

    access = get_obj_access(file);
    ok(access == FILE_ALL_ACCESS, "expected FILE_ALL_ACCESS, got %#lx\n", access);

    for (i = 0; i < ARRAY_SIZE(map); i++)
    {
        SetLastError( 0xdeadbeef );
        ret = DuplicateHandle(GetCurrentProcess(), file, GetCurrentProcess(), &dup,
                              map[i].generic, FALSE, 0);
        ok(ret, "DuplicateHandle error %ld\n", GetLastError());

        access = get_obj_access(dup);
        ok(access == map[i].mapped, "%ld: expected %#x, got %#lx\n", i, map[i].mapped, access);

        CloseHandle(dup);
    }

    CloseHandle(file);

    SetLastError(0xdeadbeef);
    file = CreateFileA(file_name, 0, 0, NULL, OPEN_EXISTING, 0, NULL);
    ok(file != INVALID_HANDLE_VALUE, "CreateFile error %ld\n", GetLastError());

    access = get_obj_access(file);
    ok(access == (FILE_READ_ATTRIBUTES | SYNCHRONIZE), "expected FILE_READ_ATTRIBUTES | SYNCHRONIZE, got %#lx\n", access);

    bytes = 0xdeadbeef;
    SetLastError(0xdeadbeef);
    ret = ReadFile(file, buf, sizeof(buf), &bytes, NULL);
    ok(!ret, "ReadFile should fail\n");
    ok(GetLastError() == ERROR_ACCESS_DENIED, "expected ERROR_ACCESS_DENIED, got %ld\n", GetLastError());
    ok(bytes == 0, "expected 0, got %lu\n", bytes);

    CloseHandle(file);

    SetLastError(0xdeadbeef);
    file = CreateFileA(file_name, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, 0);
    ok(file != INVALID_HANDLE_VALUE, "CreateFile error %ld\n", GetLastError());

    access = get_obj_access(file);
    ok(access == (FILE_GENERIC_WRITE | FILE_READ_ATTRIBUTES), "expected FILE_GENERIC_WRITE | FILE_READ_ATTRIBUTES, got %#lx\n", access);

    bytes = 0xdeadbeef;
    SetLastError(0xdeadbeef);
    ret = ReadFile(file, buf, sizeof(buf), &bytes, NULL);
    ok(!ret, "ReadFile should fail\n");
    ok(GetLastError() == ERROR_ACCESS_DENIED, "expected ERROR_ACCESS_DENIED, got %ld\n", GetLastError());
    ok(bytes == 0, "expected 0, got %lu\n", bytes);

    CloseHandle(file);
    DeleteFileA(file_name);

    /* directory */
    SetLastError(0xdeadbeef);
    file = CreateFileA(temp_path, GENERIC_ALL, 0, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, 0);
    ok(file != INVALID_HANDLE_VALUE, "CreateFile error %ld\n", GetLastError());

    access = get_obj_access(file);
    ok(access == FILE_ALL_ACCESS, "expected FILE_ALL_ACCESS, got %#lx\n", access);

    for (i = 0; i < ARRAY_SIZE(map); i++)
    {
        SetLastError( 0xdeadbeef );
        ret = DuplicateHandle(GetCurrentProcess(), file, GetCurrentProcess(), &dup,
                              map[i].generic, FALSE, 0);
        ok(ret, "DuplicateHandle error %ld\n", GetLastError());

        access = get_obj_access(dup);
        ok(access == map[i].mapped, "%ld: expected %#x, got %#lx\n", i, map[i].mapped, access);

        CloseHandle(dup);
    }

    CloseHandle(file);

    SetLastError(0xdeadbeef);
    file = CreateFileA(temp_path, 0, 0, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, 0);
    ok(file != INVALID_HANDLE_VALUE, "CreateFile error %ld\n", GetLastError());

    access = get_obj_access(file);
    ok(access == (FILE_READ_ATTRIBUTES | SYNCHRONIZE), "expected FILE_READ_ATTRIBUTES | SYNCHRONIZE, got %#lx\n", access);

    CloseHandle(file);

    SetLastError(0xdeadbeef);
    file = CreateFileA(temp_path, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, 0);
    ok(file != INVALID_HANDLE_VALUE, "CreateFile error %ld\n", GetLastError());

    access = get_obj_access(file);
    ok(access == (FILE_GENERIC_WRITE | FILE_READ_ATTRIBUTES), "expected FILE_GENERIC_WRITE | FILE_READ_ATTRIBUTES, got %#lx\n", access);

    CloseHandle(file);
}

static void test_filemap_security(void)
{
    char temp_path[MAX_PATH];
    char file_name[MAX_PATH];
    DWORD ret, i, access;
    HANDLE file, mapping, dup, created_mapping;
    static const struct
    {
        int generic, mapped;
        BOOL open_only;
    } map[] =
    {
        { 0, 0 },
        { GENERIC_READ, STANDARD_RIGHTS_READ | SECTION_QUERY | SECTION_MAP_READ },
        { GENERIC_WRITE, STANDARD_RIGHTS_WRITE | SECTION_MAP_WRITE },
        { GENERIC_EXECUTE, STANDARD_RIGHTS_EXECUTE | SECTION_MAP_EXECUTE },
        { GENERIC_ALL, STANDARD_RIGHTS_REQUIRED | SECTION_ALL_ACCESS },
        { SECTION_MAP_READ | SECTION_MAP_WRITE, SECTION_MAP_READ | SECTION_MAP_WRITE },
        { SECTION_MAP_WRITE, SECTION_MAP_WRITE },
        { SECTION_MAP_READ | SECTION_QUERY, SECTION_MAP_READ | SECTION_QUERY },
        { SECTION_QUERY, SECTION_MAP_READ, TRUE },
        { SECTION_QUERY | SECTION_MAP_READ, SECTION_QUERY | SECTION_MAP_READ }
    };
    static const struct
    {
        int prot, mapped;
    } prot_map[] =
    {
        { 0, 0 },
        { PAGE_NOACCESS, 0 },
        { PAGE_READONLY, STANDARD_RIGHTS_REQUIRED | SECTION_QUERY | SECTION_MAP_READ },
        { PAGE_READWRITE, STANDARD_RIGHTS_REQUIRED | SECTION_QUERY | SECTION_MAP_READ | SECTION_MAP_WRITE },
        { PAGE_WRITECOPY, STANDARD_RIGHTS_REQUIRED | SECTION_QUERY | SECTION_MAP_READ },
        { PAGE_EXECUTE, 0 },
        { PAGE_EXECUTE_READ, STANDARD_RIGHTS_REQUIRED | SECTION_QUERY | SECTION_MAP_READ | SECTION_MAP_EXECUTE },
        { PAGE_EXECUTE_READWRITE, STANDARD_RIGHTS_REQUIRED | SECTION_QUERY | SECTION_MAP_READ | SECTION_MAP_WRITE | SECTION_MAP_EXECUTE },
        { PAGE_EXECUTE_WRITECOPY, STANDARD_RIGHTS_REQUIRED | SECTION_QUERY | SECTION_MAP_READ | SECTION_MAP_EXECUTE }
    };

    GetTempPathA(MAX_PATH, temp_path);
    GetTempFileNameA(temp_path, "tmp", 0, file_name);

    SetLastError(0xdeadbeef);
    file = CreateFileA(file_name, GENERIC_READ|GENERIC_WRITE|GENERIC_EXECUTE, 0, NULL, CREATE_ALWAYS, 0, 0);
    ok(file != INVALID_HANDLE_VALUE, "CreateFile error %ld\n", GetLastError());
    SetFilePointer(file, 4096, NULL, FILE_BEGIN);
    SetEndOfFile(file);

    for (i = 0; i < ARRAY_SIZE(prot_map); i++)
    {
        if (map[i].open_only) continue;

        SetLastError(0xdeadbeef);
        mapping = CreateFileMappingW(file, NULL, prot_map[i].prot, 0, 4096, NULL);
        if (prot_map[i].mapped)
        {
            ok(mapping != 0, "CreateFileMapping(%04x) error %ld\n", prot_map[i].prot, GetLastError());
        }
        else
        {
            ok(!mapping, "CreateFileMapping(%04x) should fail\n", prot_map[i].prot);
            ok(GetLastError() == ERROR_INVALID_PARAMETER, "expected ERROR_INVALID_PARAMETER, got %ld\n", GetLastError());
            continue;
        }

        access = get_obj_access(mapping);
        ok(access == prot_map[i].mapped, "%ld: expected %#x, got %#lx\n", i, prot_map[i].mapped, access);

        CloseHandle(mapping);
    }

    SetLastError(0xdeadbeef);
    mapping = CreateFileMappingW(file, NULL, PAGE_EXECUTE_READWRITE, 0, 4096, NULL);
    ok(mapping != 0, "CreateFileMapping error %ld\n", GetLastError());

    access = get_obj_access(mapping);
    ok(access == (STANDARD_RIGHTS_REQUIRED | SECTION_QUERY | SECTION_MAP_READ | SECTION_MAP_WRITE | SECTION_MAP_EXECUTE),
       "expected STANDARD_RIGHTS_REQUIRED | SECTION_QUERY | SECTION_MAP_READ | SECTION_MAP_WRITE | SECTION_MAP_EXECUTE, got %#lx\n", access);

    for (i = 0; i < ARRAY_SIZE(map); i++)
    {
        if (map[i].open_only) continue;

        SetLastError( 0xdeadbeef );
        ret = DuplicateHandle(GetCurrentProcess(), mapping, GetCurrentProcess(), &dup,
                              map[i].generic, FALSE, 0);
        ok(ret, "DuplicateHandle error %ld\n", GetLastError());

        access = get_obj_access(dup);
        ok(access == map[i].mapped, "%ld: expected %#x, got %#lx\n", i, map[i].mapped, access);

        CloseHandle(dup);
    }

    CloseHandle(mapping);
    CloseHandle(file);
    DeleteFileA(file_name);

    created_mapping = CreateFileMappingA(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, 0x1000,
                                         "Wine Test Open Mapping");
    ok(created_mapping != NULL, "CreateFileMapping failed with error %lu\n", GetLastError());

    for (i = 0; i < ARRAY_SIZE(map); i++)
    {
        if (!map[i].generic) continue;

        mapping = OpenFileMappingA(map[i].generic, FALSE, "Wine Test Open Mapping");
        ok(mapping != NULL, "OpenFileMapping failed with error %ld\n", GetLastError());
        access = get_obj_access(mapping);
        ok(access == map[i].mapped, "%ld: unexpected access flags %#lx, expected %#x\n",
           i, access, map[i].mapped);
        CloseHandle(mapping);
    }

    CloseHandle(created_mapping);
}

static void test_thread_security(void)
{
    DWORD ret, i, access;
    HANDLE thread, dup;
    static const struct
    {
        int generic, mapped;
    } map[] =
    {
        { 0, 0 },
        { GENERIC_READ, STANDARD_RIGHTS_READ | THREAD_QUERY_INFORMATION | THREAD_GET_CONTEXT },
        { GENERIC_WRITE, STANDARD_RIGHTS_WRITE | THREAD_SET_INFORMATION | THREAD_SET_CONTEXT | THREAD_TERMINATE | THREAD_SUSPEND_RESUME | 0x4 },
        { GENERIC_EXECUTE, STANDARD_RIGHTS_EXECUTE | SYNCHRONIZE },
        { GENERIC_ALL, THREAD_ALL_ACCESS_NT4 }
    };

    SetLastError(0xdeadbeef);
    thread = CreateThread(NULL, 0, (void *)0xdeadbeef, NULL, CREATE_SUSPENDED, &ret);
    ok(thread != 0, "CreateThread error %ld\n", GetLastError());

    access = get_obj_access(thread);
    ok(access == THREAD_ALL_ACCESS_NT4 || access == THREAD_ALL_ACCESS_VISTA, "expected THREAD_ALL_ACCESS, got %#lx\n", access);

    for (i = 0; i < ARRAY_SIZE(map); i++)
    {
        SetLastError( 0xdeadbeef );
        ret = DuplicateHandle(GetCurrentProcess(), thread, GetCurrentProcess(), &dup,
                              map[i].generic, FALSE, 0);
        ok(ret, "DuplicateHandle error %ld\n", GetLastError());

        access = get_obj_access(dup);
        switch (map[i].generic)
        {
        case GENERIC_READ:
        case GENERIC_EXECUTE:
            ok(access == map[i].mapped ||
               access == (map[i].mapped | THREAD_QUERY_LIMITED_INFORMATION) /* Vista+ */ ||
               access == (map[i].mapped | THREAD_QUERY_LIMITED_INFORMATION | THREAD_RESUME) /* win8 */,
               "%ld: expected %#x, got %#lx\n", i, map[i].mapped, access);
            break;
        case GENERIC_WRITE:
            ok(access == map[i].mapped ||
               access == (map[i].mapped | THREAD_SET_LIMITED_INFORMATION) /* Vista+ */ ||
               access == (map[i].mapped | THREAD_SET_LIMITED_INFORMATION | THREAD_RESUME) /* win8 */,
               "%ld: expected %#x, got %#lx\n", i, map[i].mapped, access);
            break;
        case GENERIC_ALL:
            ok(access == map[i].mapped || access == THREAD_ALL_ACCESS_VISTA,
               "%ld: expected %#x, got %#lx\n", i, map[i].mapped, access);
            break;
        default:
            ok(access == map[i].mapped, "%ld: expected %#x, got %#lx\n", i, map[i].mapped, access);
            break;
        }

        CloseHandle(dup);
    }

    SetLastError( 0xdeadbeef );
    ret = DuplicateHandle(GetCurrentProcess(), thread, GetCurrentProcess(), &dup,
                          THREAD_QUERY_INFORMATION, FALSE, 0);
    ok(ret, "DuplicateHandle error %ld\n", GetLastError());
    access = get_obj_access(dup);
    ok(access == (THREAD_QUERY_INFORMATION | THREAD_QUERY_LIMITED_INFORMATION) /* Vista+ */ ||
       access == THREAD_QUERY_INFORMATION /* before Vista */,
       "expected THREAD_QUERY_INFORMATION|THREAD_QUERY_LIMITED_INFORMATION, got %#lx\n", access);
    CloseHandle(dup);

    TerminateThread(thread, 0);
    CloseHandle(thread);
}

static void test_process_access(void)
{
    DWORD ret, i, access;
    HANDLE process, dup;
    STARTUPINFOA sti;
    PROCESS_INFORMATION pi;
    char cmdline[] = "winver.exe";
    static const struct
    {
        int generic, mapped;
    } map[] =
    {
        { 0, 0 },
        { GENERIC_READ, STANDARD_RIGHTS_READ | PROCESS_QUERY_INFORMATION | PROCESS_VM_READ },
        { GENERIC_WRITE, STANDARD_RIGHTS_WRITE | PROCESS_SET_QUOTA | PROCESS_SET_INFORMATION | PROCESS_SUSPEND_RESUME |
                         PROCESS_VM_WRITE | PROCESS_DUP_HANDLE | PROCESS_CREATE_PROCESS | PROCESS_CREATE_THREAD | PROCESS_VM_OPERATION },
        { GENERIC_EXECUTE, STANDARD_RIGHTS_EXECUTE | SYNCHRONIZE },
        { GENERIC_ALL, PROCESS_ALL_ACCESS_NT4 }
    };

    memset(&sti, 0, sizeof(sti));
    sti.cb = sizeof(sti);
    SetLastError(0xdeadbeef);
    ret = CreateProcessA(NULL, cmdline, NULL, NULL, FALSE, CREATE_SUSPENDED, NULL, NULL, &sti, &pi);
    ok(ret, "CreateProcess() error %ld\n", GetLastError());

    CloseHandle(pi.hThread);
    process = pi.hProcess;

    access = get_obj_access(process);
    ok(access == PROCESS_ALL_ACCESS_NT4 || access == PROCESS_ALL_ACCESS_VISTA, "expected PROCESS_ALL_ACCESS, got %#lx\n", access);

    for (i = 0; i < ARRAY_SIZE(map); i++)
    {
        SetLastError( 0xdeadbeef );
        ret = DuplicateHandle(GetCurrentProcess(), process, GetCurrentProcess(), &dup,
                              map[i].generic, FALSE, 0);
        ok(ret, "DuplicateHandle error %ld\n", GetLastError());

        access = get_obj_access(dup);
        switch (map[i].generic)
        {
        case GENERIC_READ:
            ok(access == map[i].mapped || access == (map[i].mapped | PROCESS_QUERY_LIMITED_INFORMATION) /* Vista+ */,
               "%ld: expected %#x, got %#lx\n", i, map[i].mapped, access);
            break;
        case GENERIC_WRITE:
            ok(access == map[i].mapped ||
               access == (map[i].mapped | PROCESS_TERMINATE) /* before Vista */ ||
               access == (map[i].mapped | PROCESS_SET_LIMITED_INFORMATION) /* win8 */ ||
               access == (map[i].mapped | PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_SET_LIMITED_INFORMATION) /* Win10 Anniversary Update */,
               "%ld: expected %#x, got %#lx\n", i, map[i].mapped, access);
            break;
        case GENERIC_EXECUTE:
            ok(access == map[i].mapped || access == (map[i].mapped | PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE) /* Vista+ */,
               "%ld: expected %#x, got %#lx\n", i, map[i].mapped, access);
            break;
        case GENERIC_ALL:
            ok(access == map[i].mapped || access == PROCESS_ALL_ACCESS_VISTA,
               "%ld: expected %#x, got %#lx\n", i, map[i].mapped, access);
            break;
        default:
            ok(access == map[i].mapped, "%ld: expected %#x, got %#lx\n", i, map[i].mapped, access);
            break;
        }

        CloseHandle(dup);
    }

    SetLastError( 0xdeadbeef );
    ret = DuplicateHandle(GetCurrentProcess(), process, GetCurrentProcess(), &dup,
                          PROCESS_QUERY_INFORMATION, FALSE, 0);
    ok(ret, "DuplicateHandle error %ld\n", GetLastError());
    access = get_obj_access(dup);
    ok(access == (PROCESS_QUERY_INFORMATION | PROCESS_QUERY_LIMITED_INFORMATION) /* Vista+ */ ||
       access == PROCESS_QUERY_INFORMATION /* before Vista */,
       "expected PROCESS_QUERY_INFORMATION|PROCESS_QUERY_LIMITED_INFORMATION, got %#lx\n", access);
    CloseHandle(dup);

    SetLastError( 0xdeadbeef );
    ret = DuplicateHandle(GetCurrentProcess(), process, GetCurrentProcess(), &dup,
                          PROCESS_VM_OPERATION, FALSE, 0);
    ok(ret, "DuplicateHandle error %ld\n", GetLastError());
    access = get_obj_access(dup);
    ok(access == PROCESS_VM_OPERATION, "unexpected access right %lx\n", access);
    CloseHandle(dup);

    SetLastError( 0xdeadbeef );
    ret = DuplicateHandle(GetCurrentProcess(), process, GetCurrentProcess(), &dup,
                          PROCESS_VM_WRITE, FALSE, 0);
    ok(ret, "DuplicateHandle error %ld\n", GetLastError());
    access = get_obj_access(dup);
    ok(access == PROCESS_VM_WRITE, "unexpected access right %lx\n", access);
    CloseHandle(dup);

    SetLastError( 0xdeadbeef );
    ret = DuplicateHandle(GetCurrentProcess(), process, GetCurrentProcess(), &dup,
                          PROCESS_VM_OPERATION | PROCESS_VM_WRITE, FALSE, 0);
    ok(ret, "DuplicateHandle error %ld\n", GetLastError());
    access = get_obj_access(dup);
    ok(access == (PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_QUERY_LIMITED_INFORMATION) ||
       broken(access == (PROCESS_VM_OPERATION | PROCESS_VM_WRITE)) /* Win8 and before */,
       "expected PROCESS_VM_OPERATION|PROCESS_VM_WRITE|PROCESS_QUERY_LIMITED_INFORMATION, got %#lx\n", access);
    CloseHandle(dup);

    SetLastError( 0xdeadbeef );
    ret = DuplicateHandle(GetCurrentProcess(), process, GetCurrentProcess(), &dup,
                          PROCESS_VM_OPERATION | PROCESS_VM_READ, FALSE, 0);
    ok(ret, "DuplicateHandle error %ld\n", GetLastError());
    access = get_obj_access(dup);
    ok(access == (PROCESS_VM_OPERATION | PROCESS_VM_READ), "unexpected access right %lx\n", access);
    CloseHandle(dup);

    TerminateProcess(process, 0);
    CloseHandle(process);
}

/* Some rights of a process or a thread imply others. The access check compares what was asked for, and the implied
 * rights are added to what it granted, whatever the descriptor says about them. */
static void test_implied_rights(void)
{
    static const struct
    {
        BOOL  thread;
        DWORD denied, allowed;  /* generic rights in the DACL are mapped plainly */
        DWORD asked, granted;   /* 0: access denied */
    }
    tests[] =
    {
        { FALSE, 0, PROCESS_QUERY_INFORMATION, PROCESS_QUERY_INFORMATION,
          PROCESS_QUERY_INFORMATION | PROCESS_QUERY_LIMITED_INFORMATION },
        { FALSE, 0, PROCESS_QUERY_INFORMATION, PROCESS_QUERY_LIMITED_INFORMATION, 0 },
        { FALSE, 0, PROCESS_QUERY_INFORMATION, PROCESS_QUERY_INFORMATION | PROCESS_QUERY_LIMITED_INFORMATION, 0 },
        { FALSE, 0, PROCESS_QUERY_INFORMATION, MAXIMUM_ALLOWED,
          READ_CONTROL | WRITE_DAC | PROCESS_QUERY_INFORMATION | PROCESS_QUERY_LIMITED_INFORMATION },
        { FALSE, 0, GENERIC_READ, PROCESS_QUERY_LIMITED_INFORMATION, 0 },
        { FALSE, 0, GENERIC_READ, GENERIC_READ, READ_CONTROL | PROCESS_VM_READ | PROCESS_QUERY_INFORMATION |
                                                PROCESS_QUERY_LIMITED_INFORMATION },
        { FALSE, PROCESS_QUERY_LIMITED_INFORMATION, GENERIC_ALL, PROCESS_QUERY_INFORMATION,
          PROCESS_QUERY_INFORMATION | PROCESS_QUERY_LIMITED_INFORMATION },
        { FALSE, PROCESS_QUERY_LIMITED_INFORMATION, GENERIC_ALL, PROCESS_QUERY_LIMITED_INFORMATION, 0 },
        { FALSE, PROCESS_QUERY_INFORMATION, GENERIC_ALL, PROCESS_QUERY_LIMITED_INFORMATION,
          PROCESS_QUERY_LIMITED_INFORMATION },
        { TRUE, 0, THREAD_QUERY_INFORMATION, THREAD_QUERY_INFORMATION,
          THREAD_QUERY_INFORMATION | THREAD_QUERY_LIMITED_INFORMATION },
        { TRUE, 0, THREAD_QUERY_INFORMATION, THREAD_QUERY_LIMITED_INFORMATION, 0 },
        { TRUE, 0, THREAD_SET_INFORMATION, THREAD_SET_INFORMATION,
          THREAD_SET_INFORMATION | THREAD_SET_LIMITED_INFORMATION },
        { TRUE, 0, GENERIC_READ, THREAD_QUERY_LIMITED_INFORMATION, 0 },
        { TRUE, THREAD_QUERY_LIMITED_INFORMATION, GENERIC_ALL, THREAD_QUERY_INFORMATION,
          THREAD_QUERY_INFORMATION | THREAD_QUERY_LIMITED_INFORMATION },
    };
    char cmdline[] = "winver.exe", acl_buffer[256], sd_buffer[SECURITY_DESCRIPTOR_MIN_LENGTH];
    SECURITY_DESCRIPTOR *sd = (SECURITY_DESCRIPTOR *)sd_buffer;
    STARTUPINFOA si = { sizeof(si) };
    ACL *acl = (ACL *)acl_buffer;
    PROCESS_INFORMATION pi;
    HANDLE handle, source, token;
    TOKEN_USER *user;
    DWORD access;
    unsigned int i;
    BOOL ret;

    ret = OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &token );
    ok( ret, "got error %lu\n", GetLastError() );
    user = get_alloc_token_user( token );
    CloseHandle( token );
    ret = CreateProcessA( NULL, cmdline, NULL, NULL, FALSE, CREATE_SUSPENDED, NULL, NULL, &si, &pi );
    ok( ret, "got error %lu\n", GetLastError() );
    InitializeSecurityDescriptor( sd, SECURITY_DESCRIPTOR_REVISION );

    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        winetest_push_context( "%u", i );
        InitializeAcl( acl, sizeof(acl_buffer), ACL_REVISION );
        if (tests[i].denied) AddAccessDeniedAce( acl, ACL_REVISION, tests[i].denied, user->User.Sid );
        AddAccessAllowedAce( acl, ACL_REVISION, tests[i].allowed, user->User.Sid );
        SetSecurityDescriptorDacl( sd, TRUE, acl, FALSE );
        ret = SetKernelObjectSecurity( tests[i].thread ? pi.hThread : pi.hProcess, DACL_SECURITY_INFORMATION, sd );
        ok( ret, "got error %lu\n", GetLastError() );
        SetLastError( 0xdeadbeef );
        if (tests[i].thread) handle = OpenThread( tests[i].asked, FALSE, pi.dwThreadId );
        else handle = OpenProcess( tests[i].asked, FALSE, pi.dwProcessId );
        if (tests[i].granted)
        {
            ok( !!handle, "got error %lu\n", GetLastError() );
            access = handle ? get_obj_access( handle ) : 0;
            ok( access == tests[i].granted, "got access %#lx, expected %#lx\n", access, tests[i].granted );
        }
        else ok( !handle && GetLastError() == ERROR_ACCESS_DENIED, "got %p, error %lu\n", handle, GetLastError() );
        if (handle) CloseHandle( handle );
        winetest_pop_context();
    }

    /* a duplicate that asks for more than its source has is checked in the same way */
    ret = DuplicateHandle( GetCurrentProcess(), pi.hProcess, GetCurrentProcess(), &source,
                           PROCESS_QUERY_LIMITED_INFORMATION, FALSE, 0 );
    ok( ret, "got error %lu\n", GetLastError() );
    InitializeAcl( acl, sizeof(acl_buffer), ACL_REVISION );
    AddAccessAllowedAce( acl, ACL_REVISION, PROCESS_QUERY_INFORMATION, user->User.Sid );
    SetSecurityDescriptorDacl( sd, TRUE, acl, FALSE );
    ret = SetKernelObjectSecurity( pi.hProcess, DACL_SECURITY_INFORMATION, sd );
    ok( ret, "got error %lu\n", GetLastError() );
    handle = NULL;
    ret = DuplicateHandle( GetCurrentProcess(), source, GetCurrentProcess(), &handle, PROCESS_QUERY_INFORMATION, FALSE, 0 );
    ok( ret, "got error %lu\n", GetLastError() );
    access = ret ? get_obj_access( handle ) : 0;
    ok( access == (PROCESS_QUERY_INFORMATION | PROCESS_QUERY_LIMITED_INFORMATION), "got access %#lx\n", access );
    if (ret) CloseHandle( handle );
    CloseHandle( source );

    TerminateProcess( pi.hProcess, 0 );
    CloseHandle( pi.hThread );
    CloseHandle( pi.hProcess );
    free( user );
}

/* The generic rights of a DACL given to an object are stored as the ones they stand for, and the masks are cut to the
 * rights of GENERIC_ALL. Inherit-only entries stay as given. */
static void test_stored_dacl_masks(void)
{
    static const struct { DWORD flags, mask; } aces[] =
    {
        { 0, GENERIC_READ },
        { 0, GENERIC_WRITE },
        { 0, GENERIC_EXECUTE },
        { 0, 0x80000002 },
        { 0, 0x1fffff },
        { CONTAINER_INHERIT_ACE, GENERIC_READ },
        { OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE | INHERIT_ONLY_ACE, GENERIC_ALL },
        { 0, GENERIC_ALL },
    };
    static const struct { const char *name; DWORD masks[ARRAY_SIZE(aces)]; } tests[] =
    {
        { "event", { 0x20001, 0x20002, 0x120000, 0x20003, 0x1f0003, 0x20001, GENERIC_ALL, 0x1f0003 } },
        { "mutex", { 0x20001, 0x20000, 0x120000, 0x20001, 0x1f0001, 0x20001, GENERIC_ALL, 0x1f0001 } },
        { "section", { 0x20005, 0x20002, 0x20008, 0x20007, 0xf001f, 0x20005, GENERIC_ALL, 0xf001f } },
        { "token", { 0x2001a, 0x201e0, 0x20005, 0x2001a, 0xf01ff, 0x2001a, GENERIC_ALL, 0xf01ff } },
        { "process", { 0x20410, 0x20bea, 0x121001, 0x20412, 0x1fffff, 0x20410, GENERIC_ALL, 0x1fffff } },
        { "thread", { 0x20048, 0x20437, 0x121800, 0x2004a, 0x1fffff, 0x20048, GENERIC_ALL, 0x1fffff } },
    };
    char cmdline[] = "winver.exe", acl_buffer[512], buffer[2048], sd_buffer[SECURITY_DESCRIPTOR_MIN_LENGTH];
    SECURITY_ATTRIBUTES sa = { sizeof(sa), sd_buffer };
    STARTUPINFOA si = { sizeof(si) };
    ACL *acl = (ACL *)acl_buffer, *dacl;
    HANDLE objects[ARRAY_SIZE(tests)], token;
    BOOL ret, present, defaulted;
    ACCESS_ALLOWED_ACE *ace;
    PROCESS_INFORMATION pi;
    TOKEN_USER *user;
    unsigned int i, j, set;
    DWORD size;

    ret = OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE, &token );
    ok( ret, "got error %lu\n", GetLastError() );
    user = get_alloc_token_user( token );
    InitializeAcl( acl, sizeof(acl_buffer), ACL_REVISION );
    for (i = 0; i < ARRAY_SIZE(aces); i++)
    {
        ret = AddAccessAllowedAceEx( acl, ACL_REVISION, aces[i].flags, aces[i].mask, user->User.Sid );
        ok( ret, "got error %lu\n", GetLastError() );
    }
    InitializeSecurityDescriptor( sd_buffer, SECURITY_DESCRIPTOR_REVISION );
    SetSecurityDescriptorDacl( sd_buffer, TRUE, acl, FALSE );

    objects[0] = CreateEventA( &sa, TRUE, FALSE, NULL );
    objects[1] = CreateMutexA( &sa, FALSE, NULL );
    objects[2] = CreateFileMappingA( INVALID_HANDLE_VALUE, &sa, PAGE_READWRITE, 0, 4096, NULL );
    ret = DuplicateTokenEx( token, MAXIMUM_ALLOWED, &sa, SecurityImpersonation, TokenImpersonation, &objects[3] );
    ok( ret, "got error %lu\n", GetLastError() );
    ret = CreateProcessA( NULL, cmdline, &sa, &sa, FALSE, CREATE_SUSPENDED, NULL, NULL, &si, &pi );
    ok( ret, "got error %lu\n", GetLastError() );
    objects[4] = pi.hProcess;
    objects[5] = pi.hThread;

    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        for (set = 0; set < 2; set++)
        {
            winetest_push_context( "%s, %s", tests[i].name, set ? "set" : "created" );
            if (set)
            {
                ret = SetKernelObjectSecurity( objects[i], DACL_SECURITY_INFORMATION, sd_buffer );
                ok( ret, "got error %lu\n", GetLastError() );
            }
            dacl = NULL;
            ret = GetKernelObjectSecurity( objects[i], DACL_SECURITY_INFORMATION, buffer, sizeof(buffer), &size );
            ok( ret, "got error %lu\n", GetLastError() );
            if (ret) GetSecurityDescriptorDacl( buffer, &present, &dacl, &defaulted );
            ok( dacl && dacl->AceCount == ARRAY_SIZE(aces), "got %d entries\n", dacl ? dacl->AceCount : -1 );
            for (j = 0; dacl && j < min( dacl->AceCount, ARRAY_SIZE(aces) ); j++)
            {
                GetAce( dacl, j, (void **)&ace );
                ok( ace->Header.AceFlags == aces[j].flags, "%u: got flags %#x\n", j, ace->Header.AceFlags );
                ok( ace->Mask == tests[i].masks[j], "%u: got mask %#lx, expected %#lx\n", j, ace->Mask, tests[i].masks[j] );
            }
            winetest_pop_context();
        }
    }

    TerminateProcess( pi.hProcess, 0 );
    for (i = 0; i < ARRAY_SIZE(objects); i++) CloseHandle( objects[i] );
    CloseHandle( token );
    free( user );
}

static BOOL validate_impersonation_token(HANDLE token, DWORD *token_type)
{
    DWORD ret, needed;
    TOKEN_TYPE type;
    SECURITY_IMPERSONATION_LEVEL sil;

    type = 0xdeadbeef;
    needed = 0;
    SetLastError(0xdeadbeef);
    ret = GetTokenInformation(token, TokenType, &type, sizeof(type), &needed);
    ok(ret, "GetTokenInformation error %ld\n", GetLastError());
    ok(needed == sizeof(type), "GetTokenInformation should return required buffer length\n");
    ok(type == TokenPrimary || type == TokenImpersonation, "expected TokenPrimary or TokenImpersonation, got %d\n", type);

    *token_type = type;
    if (type != TokenImpersonation) return FALSE;

    needed = 0;
    SetLastError(0xdeadbeef);
    ret = GetTokenInformation(token, TokenImpersonationLevel, &sil, sizeof(sil), &needed);
    ok(ret, "GetTokenInformation error %ld\n", GetLastError());
    ok(needed == sizeof(sil), "GetTokenInformation should return required buffer length\n");
    ok(sil == SecurityImpersonation, "expected SecurityImpersonation, got %d\n", sil);

    needed = 0xdeadbeef;
    SetLastError(0xdeadbeef);
    ret = GetTokenInformation(token, TokenDefaultDacl, NULL, 0, &needed);
    ok(!ret, "GetTokenInformation should fail\n");
    ok(GetLastError() == ERROR_INSUFFICIENT_BUFFER, "expected ERROR_INSUFFICIENT_BUFFER, got %ld\n", GetLastError());
    ok(needed != 0xdeadbeef, "GetTokenInformation should return required buffer length\n");
    ok(needed > sizeof(TOKEN_DEFAULT_DACL), "GetTokenInformation returned empty default DACL\n");

    needed = 0xdeadbeef;
    SetLastError(0xdeadbeef);
    ret = GetTokenInformation(token, TokenOwner, NULL, 0, &needed);
    ok(!ret, "GetTokenInformation should fail\n");
    ok(GetLastError() == ERROR_INSUFFICIENT_BUFFER, "expected ERROR_INSUFFICIENT_BUFFER, got %ld\n", GetLastError());
    ok(needed != 0xdeadbeef, "GetTokenInformation should return required buffer length\n");
    ok(needed > sizeof(TOKEN_OWNER), "GetTokenInformation returned empty token owner\n");

    needed = 0xdeadbeef;
    SetLastError(0xdeadbeef);
    ret = GetTokenInformation(token, TokenPrimaryGroup, NULL, 0, &needed);
    ok(!ret, "GetTokenInformation should fail\n");
    ok(GetLastError() == ERROR_INSUFFICIENT_BUFFER, "expected ERROR_INSUFFICIENT_BUFFER, got %ld\n", GetLastError());
    ok(needed != 0xdeadbeef, "GetTokenInformation should return required buffer length\n");
    ok(needed > sizeof(TOKEN_PRIMARY_GROUP), "GetTokenInformation returned empty token primary group\n");

    return TRUE;
}

static void test_kernel_objects_security(void)
{
    HANDLE token, process_token;
    DWORD ret, token_type;

    ret = OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &process_token);
    ok(ret, "OpenProcessToken error %ld\n", GetLastError());

    ret = validate_impersonation_token(process_token, &token_type);
    ok(token_type == TokenPrimary, "expected TokenPrimary, got %ld\n", token_type);
    ok(!ret, "access token should not be an impersonation token\n");

    ret = DuplicateToken(process_token, SecurityImpersonation, &token);
    ok(ret, "DuplicateToken error %ld\n", GetLastError());

    ret = validate_impersonation_token(token, &token_type);
    ok(ret, "access token should be a valid impersonation token\n");
    ok(token_type == TokenImpersonation, "expected TokenImpersonation, got %ld\n", token_type);

    test_mutex_security(token);
    test_event_security(token);
    test_named_pipe_security(token);
    test_semaphore_security(token);
    test_file_security(token);
    test_filemap_security();
    test_thread_security();
    test_process_access();
    test_implied_rights();
    test_stored_dacl_masks();
    /* FIXME: test other kernel object types */

    CloseHandle(process_token);
    CloseHandle(token);
}

static void test_TokenIntegrityLevel(void)
{
    TOKEN_MANDATORY_LABEL *tml;
    BYTE buffer[64];        /* using max. 28 byte in win7 x64 */
    HANDLE token;
    DWORD size;
    DWORD res;
    static SID medium_level = {SID_REVISION, 1, {SECURITY_MANDATORY_LABEL_AUTHORITY},
                                                    {SECURITY_MANDATORY_HIGH_RID}};
    static SID high_level = {SID_REVISION, 1, {SECURITY_MANDATORY_LABEL_AUTHORITY},
                                                    {SECURITY_MANDATORY_MEDIUM_RID}};

    SetLastError(0xdeadbeef);
    res = OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token);
    ok(res, "got %ld with %ld (expected TRUE)\n", res, GetLastError());

    SetLastError(0xdeadbeef);
    res = GetTokenInformation(token, TokenIntegrityLevel, buffer, sizeof(buffer), &size);

    /* not supported before Vista */
    if (!res && ((GetLastError() == ERROR_INVALID_PARAMETER) || GetLastError() == ERROR_INVALID_FUNCTION))
    {
        win_skip("TokenIntegrityLevel not supported\n");
        CloseHandle(token);
        return;
    }

    ok(res, "got %lu with %lu (expected TRUE)\n", res, GetLastError());
    if (!res)
    {
        CloseHandle(token);
        return;
    }

    tml = (TOKEN_MANDATORY_LABEL*) buffer;
    ok(tml->Label.Attributes == (SE_GROUP_INTEGRITY | SE_GROUP_INTEGRITY_ENABLED),
        "got 0x%lx (expected 0x%x)\n", tml->Label.Attributes, (SE_GROUP_INTEGRITY | SE_GROUP_INTEGRITY_ENABLED));

    ok(EqualSid(tml->Label.Sid, &medium_level) || EqualSid(tml->Label.Sid, &high_level),
       "got %s (expected %s or %s)\n", debugstr_sid(tml->Label.Sid),
       debugstr_sid(&medium_level), debugstr_sid(&high_level));

    CloseHandle(token);
}

static void test_default_dacl_owner_group_sid(void)
{
    TOKEN_USER *token_user;
    TOKEN_OWNER *token_owner;
    TOKEN_PRIMARY_GROUP *token_primary_group;
    HANDLE handle, token;
    BOOL ret, defaulted, present, found;
    DWORD size, index;
    SECURITY_DESCRIPTOR *sd;
    SECURITY_ATTRIBUTES sa;
    PSID owner, group;
    ACL *dacl;
    ACCESS_ALLOWED_ACE *ace;

    ret = OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &token );
    ok(ret, "OpenProcessToken failed with error %ld\n", GetLastError());

    token_user = get_alloc_token_user( token );
    token_owner = get_alloc_token_owner( token );
    token_primary_group = get_alloc_token_primary_group( token );

    CloseHandle( token );

    sd = malloc( SECURITY_DESCRIPTOR_MIN_LENGTH );
    ret = InitializeSecurityDescriptor( sd, SECURITY_DESCRIPTOR_REVISION );
    ok( ret, "error %lu\n", GetLastError() );

    sa.nLength              = sizeof(SECURITY_ATTRIBUTES);
    sa.lpSecurityDescriptor = sd;
    sa.bInheritHandle       = FALSE;
    handle = CreateEventA( &sa, TRUE, TRUE, "test_event" );
    ok( handle != NULL, "error %lu\n", GetLastError() );

    size = 0;
    ret = GetKernelObjectSecurity( handle, OWNER_SECURITY_INFORMATION|GROUP_SECURITY_INFORMATION|DACL_SECURITY_INFORMATION, NULL, 0, &size );
    ok( !ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER, "error %lu\n", GetLastError() );

    sd = malloc( size );
    ret = GetKernelObjectSecurity( handle, OWNER_SECURITY_INFORMATION|GROUP_SECURITY_INFORMATION|DACL_SECURITY_INFORMATION, sd, size, &size );
    ok( ret, "error %lu\n", GetLastError() );

    owner = (void *)0xdeadbeef;
    defaulted = TRUE;
    ret = GetSecurityDescriptorOwner( sd, &owner, &defaulted );
    ok( ret, "error %lu\n", GetLastError() );
    ok( owner != (void *)0xdeadbeef, "owner not set\n" );
    ok( !defaulted, "owner defaulted\n" );
    ok( EqualSid( owner, token_owner->Owner ), "owner shall equal token owner\n" );

    group = (void *)0xdeadbeef;
    defaulted = TRUE;
    ret = GetSecurityDescriptorGroup( sd, &group, &defaulted );
    ok( ret, "error %lu\n", GetLastError() );
    ok( group != (void *)0xdeadbeef, "group not set\n" );
    ok( !defaulted, "group defaulted\n" );
    ok( EqualSid( group, token_primary_group->PrimaryGroup ), "group shall equal token primary group\n" );

    dacl = (void *)0xdeadbeef;
    present = FALSE;
    defaulted = TRUE;
    ret = GetSecurityDescriptorDacl( sd, &present, &dacl, &defaulted );
    ok( ret, "error %lu\n", GetLastError() );
    ok( present, "dacl not present\n" );
    ok( dacl != (void *)0xdeadbeef, "dacl not set\n" );
    ok( !defaulted, "dacl defaulted\n" );

    index = 0;
    found = FALSE;
    while (GetAce( dacl, index++, (void **)&ace ))
    {
        ok( ace->Header.AceType == ACCESS_ALLOWED_ACE_TYPE,
            "expected ACCESS_ALLOWED_ACE_TYPE, got %d\n", ace->Header.AceType );
        if (EqualSid( &ace->SidStart, owner )) found = TRUE;
    }
    ok( found, "owner sid not found in dacl\n" );

    if (!EqualSid( token_user->User.Sid, token_owner->Owner ))
    {
        index = 0;
        found = FALSE;
        while (GetAce( dacl, index++, (void **)&ace ))
        {
            ok( ace->Header.AceType == ACCESS_ALLOWED_ACE_TYPE,
                "expected ACCESS_ALLOWED_ACE_TYPE, got %d\n", ace->Header.AceType );
            if (EqualSid( &ace->SidStart, token_user->User.Sid )) found = TRUE;
        }
        ok( !found, "DACL shall not reference token user if it is different from token owner\n" );
    }

    free( sa.lpSecurityDescriptor );
    free( sd );
    CloseHandle( handle );

    free( token_primary_group );
    free( token_owner );
    free( token_user );
}

static void test_AdjustTokenPrivileges(void)
{
    TOKEN_PRIVILEGES tp;
    HANDLE token;
    DWORD len;
    LUID luid;
    BOOL ret;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &token))
        return;

    if (!LookupPrivilegeValueA(NULL, SE_BACKUP_NAME, &luid))
    {
        CloseHandle(token);
        return;
    }

    tp.PrivilegeCount = 1;
    tp.Privileges[0].Luid = luid;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;

    len = 0xdeadbeef;
    ret = AdjustTokenPrivileges(token, FALSE, &tp, sizeof(TOKEN_PRIVILEGES), NULL, &len);
    ok(ret, "got %d\n", ret);
    ok(len == 0xdeadbeef, "got length %ld\n", len);

    /* revert */
    tp.PrivilegeCount = 1;
    tp.Privileges[0].Luid = luid;
    tp.Privileges[0].Attributes = 0;
    ret = AdjustTokenPrivileges(token, FALSE, &tp, sizeof(TOKEN_PRIVILEGES), NULL, NULL);
    ok(ret, "got %d\n", ret);

    CloseHandle(token);
}

static void test_AddAce(void)
{
    static SID const sidWorld = { SID_REVISION, 1, { SECURITY_WORLD_SID_AUTHORITY} , { SECURITY_WORLD_RID } };

    char acl_buf[1024], ace_buf[256];
    ACCESS_ALLOWED_ACE *ace = (ACCESS_ALLOWED_ACE*)ace_buf;
    PACL acl = (PACL)acl_buf;
    BOOL ret;

    memset(ace, 0, sizeof(ace_buf));
    ace->Header.AceType = ACCESS_ALLOWED_ACE_TYPE;
    ace->Header.AceSize = sizeof(ACCESS_ALLOWED_ACE)-sizeof(DWORD)+sizeof(SID);
    memcpy(&ace->SidStart, &sidWorld, sizeof(sidWorld));

    ret = InitializeAcl(acl, sizeof(acl_buf), ACL_REVISION2);
    ok(ret, "InitializeAcl failed: %ld\n", GetLastError());

    ret = AddAce(acl, ACL_REVISION1, MAXDWORD, ace, ace->Header.AceSize);
    ok(ret, "AddAce failed: %ld\n", GetLastError());
    ret = AddAce(acl, ACL_REVISION2, MAXDWORD, ace, ace->Header.AceSize);
    ok(ret, "AddAce failed: %ld\n", GetLastError());
    ret = AddAce(acl, ACL_REVISION3, MAXDWORD, ace, ace->Header.AceSize);
    ok(ret, "AddAce failed: %ld\n", GetLastError());
    ok(acl->AclRevision == ACL_REVISION3, "acl->AclRevision = %d\n", acl->AclRevision);
    ret = AddAce(acl, ACL_REVISION4, MAXDWORD, ace, ace->Header.AceSize);
    ok(ret, "AddAce failed: %ld\n", GetLastError());
    ok(acl->AclRevision == ACL_REVISION4, "acl->AclRevision = %d\n", acl->AclRevision);
    ret = AddAce(acl, ACL_REVISION1, MAXDWORD, ace, ace->Header.AceSize);
    ok(ret, "AddAce failed: %ld\n", GetLastError());
    ok(acl->AclRevision == ACL_REVISION4, "acl->AclRevision = %d\n", acl->AclRevision);
    ret = AddAce(acl, ACL_REVISION2, MAXDWORD, ace, ace->Header.AceSize);
    ok(ret, "AddAce failed: %ld\n", GetLastError());

    ret = AddAce(acl, MIN_ACL_REVISION-1, MAXDWORD, ace, ace->Header.AceSize);
    ok(ret, "AddAce failed: %ld\n", GetLastError());
    /* next test succeededs but corrupts ACL */
    ret = AddAce(acl, MAX_ACL_REVISION+1, MAXDWORD, ace, ace->Header.AceSize);
    ok(ret, "AddAce failed: %ld\n", GetLastError());
    ok(acl->AclRevision == MAX_ACL_REVISION+1, "acl->AclRevision = %d\n", acl->AclRevision);
    SetLastError(0xdeadbeef);
    ret = AddAce(acl, ACL_REVISION1, MAXDWORD, ace, ace->Header.AceSize);
    ok(!ret, "AddAce succeeded\n");
    ok(GetLastError() == ERROR_INVALID_PARAMETER, "GetLastError() = %ld\n", GetLastError());
}

static void test_AddMandatoryAce(void)
{
    static SID low_level = {SID_REVISION, 1, {SECURITY_MANDATORY_LABEL_AUTHORITY},
                            {SECURITY_MANDATORY_LOW_RID}};
    static SID medium_level = {SID_REVISION, 1, {SECURITY_MANDATORY_LABEL_AUTHORITY},
                               {SECURITY_MANDATORY_MEDIUM_RID}};
    static SID_IDENTIFIER_AUTHORITY sia_world = {SECURITY_WORLD_SID_AUTHORITY};
    char buffer_sd[SECURITY_DESCRIPTOR_MIN_LENGTH];
    SECURITY_DESCRIPTOR *sd2, *sd = (SECURITY_DESCRIPTOR *)&buffer_sd;
    BOOL defaulted, present, ret;
    ACL_SIZE_INFORMATION acl_size_info;
    SYSTEM_MANDATORY_LABEL_ACE *ace;
    char buffer_acl[256];
    ACL *acl = (ACL *)&buffer_acl;
    SECURITY_ATTRIBUTES sa;
    DWORD size;
    HANDLE handle;
    SID *everyone;
    ACL *sacl;

    if (!pAddMandatoryAce)
    {
        win_skip("AddMandatoryAce not supported, skipping test\n");
        return;
    }

    ret = InitializeSecurityDescriptor(sd, SECURITY_DESCRIPTOR_REVISION);
    ok(ret, "InitializeSecurityDescriptor failed with error %lu\n", GetLastError());

    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = sd;
    sa.bInheritHandle = FALSE;

    handle = CreateEventA(&sa, TRUE, TRUE, "test_event");
    ok(handle != NULL, "CreateEventA failed with error %lu\n", GetLastError());

    ret = GetKernelObjectSecurity(handle, LABEL_SECURITY_INFORMATION, NULL, 0, &size);
    ok(!ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER,
       "Unexpected GetKernelObjectSecurity return value %u, error %lu\n", ret, GetLastError());

    sd2 = malloc(size);
    ret = GetKernelObjectSecurity(handle, LABEL_SECURITY_INFORMATION, sd2, size, &size);
    ok(ret, "GetKernelObjectSecurity failed with error %lu\n", GetLastError());

    sacl = (void *)0xdeadbeef;
    present = TRUE;
    ret = GetSecurityDescriptorSacl(sd2, &present, &sacl, &defaulted);
    ok(ret, "GetSecurityDescriptorSacl failed with error %lu\n", GetLastError());
    ok(!present, "SACL is present\n");
    ok(sacl == (void *)0xdeadbeef, "SACL is set\n");

    free(sd2);
    CloseHandle(handle);

    memset(buffer_acl, 0, sizeof(buffer_acl));
    ret = InitializeAcl(acl, 256, ACL_REVISION);
    ok(ret, "InitializeAcl failed with %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    ret = pAddMandatoryAce(acl, ACL_REVISION, 0, 0x1234, &low_level);
    ok(!ret, "AddMandatoryAce succeeded\n");
    ok(GetLastError() == ERROR_INVALID_PARAMETER,
       "Expected ERROR_INVALID_PARAMETER got %lu\n", GetLastError());

    ret = pAddMandatoryAce(acl, ACL_REVISION, 0, SYSTEM_MANDATORY_LABEL_NO_WRITE_UP, &low_level);
    ok(ret, "AddMandatoryAce failed with %lu\n", GetLastError());

    ret = GetAce(acl, 0, (void **)&ace);
    ok(ret, "got error %lu\n", GetLastError());
    ok(ace->Header.AceType == SYSTEM_MANDATORY_LABEL_ACE_TYPE, "got type %#x\n", ace->Header.AceType);
    ok(!ace->Header.AceFlags, "got flags %#x\n", ace->Header.AceFlags);
    ok(ace->Mask == SYSTEM_MANDATORY_LABEL_NO_WRITE_UP, "got mask %#lx\n", ace->Mask);
    ok(EqualSid(&ace->SidStart, &low_level), "wrong sid\n");

    SetLastError(0xdeadbeef);
    ret = GetAce(acl, 1, (void **)&ace);
    ok(!ret, "expected failure\n");
    ok(GetLastError() == ERROR_INVALID_PARAMETER, "got error %lu\n", GetLastError());

    ret = SetSecurityDescriptorSacl(sd, TRUE, acl, FALSE);
    ok(ret, "SetSecurityDescriptorSacl failed with error %lu\n", GetLastError());

    handle = CreateEventA(&sa, TRUE, TRUE, "test_event");
    ok(handle != NULL, "CreateEventA failed with error %lu\n", GetLastError());

    ret = GetKernelObjectSecurity(handle, LABEL_SECURITY_INFORMATION, NULL, 0, &size);
    ok(!ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER,
       "Unexpected GetKernelObjectSecurity return value %u, error %lu\n", ret, GetLastError());

    sd2 = malloc(size);
    ret = GetKernelObjectSecurity(handle, LABEL_SECURITY_INFORMATION, sd2, size, &size);
    ok(ret, "GetKernelObjectSecurity failed with error %lu\n", GetLastError());

    sacl = (void *)0xdeadbeef;
    present = FALSE;
    defaulted = TRUE;
    ret = GetSecurityDescriptorSacl(sd2, &present, &sacl, &defaulted);
    ok(ret, "GetSecurityDescriptorSacl failed with error %lu\n", GetLastError());
    ok(present, "SACL not present\n");
    ok(sacl != (void *)0xdeadbeef, "SACL not set\n");
    ok(!defaulted, "SACL defaulted\n");
    ret = GetAclInformation(sacl, &acl_size_info, sizeof(acl_size_info), AclSizeInformation);
    ok(ret, "GetAclInformation failed with error %lu\n", GetLastError());
    ok(acl_size_info.AceCount == 1, "SACL contains an unexpected ACE count %lu\n", acl_size_info.AceCount);

    ret = GetAce(sacl, 0, (void **)&ace);
    ok(ret, "GetAce failed with error %lu\n", GetLastError());
    ok (ace->Header.AceType == SYSTEM_MANDATORY_LABEL_ACE_TYPE, "Unexpected ACE type %#x\n", ace->Header.AceType);
    ok(!ace->Header.AceFlags, "Unexpected ACE flags %#x\n", ace->Header.AceFlags);
    ok(ace->Mask == SYSTEM_MANDATORY_LABEL_NO_WRITE_UP, "Unexpected ACE mask %#lx\n", ace->Mask);
    ok(EqualSid(&ace->SidStart, &low_level), "Expected low integrity level\n");

    free(sd2);

    ret = pAddMandatoryAce(acl, ACL_REVISION, 0, SYSTEM_MANDATORY_LABEL_NO_EXECUTE_UP, &medium_level);
    ok(ret, "AddMandatoryAce failed with error %lu\n", GetLastError());

    ret = SetKernelObjectSecurity(handle, LABEL_SECURITY_INFORMATION, sd);
    ok(ret, "SetKernelObjectSecurity failed with error %lu\n", GetLastError());

    ret = GetKernelObjectSecurity(handle, LABEL_SECURITY_INFORMATION, NULL, 0, &size);
    ok(!ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER,
       "Unexpected GetKernelObjectSecurity return value %u, error %lu\n", ret, GetLastError());

    sd2 = malloc(size);
    ret = GetKernelObjectSecurity(handle, LABEL_SECURITY_INFORMATION, sd2, size, &size);
    ok(ret, "GetKernelObjectSecurity failed with error %lu\n", GetLastError());

    sacl = (void *)0xdeadbeef;
    present = FALSE;
    defaulted = TRUE;
    ret = GetSecurityDescriptorSacl(sd2, &present, &sacl, &defaulted);
    ok(ret, "GetSecurityDescriptorSacl failed with error %lu\n", GetLastError());
    ok(present, "SACL not present\n");
    ok(sacl != (void *)0xdeadbeef, "SACL not set\n");
    ok(sacl->AceCount == 2, "Expected 2 ACEs, got %d\n", sacl->AceCount);
    ok(!defaulted, "SACL defaulted\n");

    ret = GetAce(acl, 0, (void **)&ace);
    ok(ret, "got error %lu\n", GetLastError());
    ok(ace->Header.AceType == SYSTEM_MANDATORY_LABEL_ACE_TYPE, "got type %#x\n", ace->Header.AceType);
    ok(!ace->Header.AceFlags, "got flags %#x\n", ace->Header.AceFlags);
    ok(ace->Mask == SYSTEM_MANDATORY_LABEL_NO_WRITE_UP, "got mask %#lx\n", ace->Mask);
    ok(EqualSid(&ace->SidStart, &low_level), "wrong sid\n");

    ret = GetAce(acl, 1, (void **)&ace);
    ok(ret, "got error %lu\n", GetLastError());
    ok(ace->Header.AceType == SYSTEM_MANDATORY_LABEL_ACE_TYPE, "got type %#x\n", ace->Header.AceType);
    ok(!ace->Header.AceFlags, "got flags %#x\n", ace->Header.AceFlags);
    ok(ace->Mask == SYSTEM_MANDATORY_LABEL_NO_EXECUTE_UP, "got mask %#lx\n", ace->Mask);
    ok(EqualSid(&ace->SidStart, &medium_level), "wrong sid\n");

    SetLastError(0xdeadbeef);
    ret = GetAce(acl, 2, (void **)&ace);
    ok(!ret, "expected failure\n");
    ok(GetLastError() == ERROR_INVALID_PARAMETER, "got error %lu\n", GetLastError());

    free(sd2);

    ret = SetSecurityDescriptorSacl(sd, FALSE, NULL, FALSE);
    ok(ret, "SetSecurityDescriptorSacl failed with error %lu\n", GetLastError());

    ret = SetKernelObjectSecurity(handle, LABEL_SECURITY_INFORMATION, sd);
    ok(ret, "SetKernelObjectSecurity failed with error %lu\n", GetLastError());

    ret = GetKernelObjectSecurity(handle, LABEL_SECURITY_INFORMATION, NULL, 0, &size);
    ok(!ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER,
       "Unexpected GetKernelObjectSecurity return value %d, error %lu\n", ret, GetLastError());

    sd2 = malloc(size);
    ret = GetKernelObjectSecurity(handle, LABEL_SECURITY_INFORMATION, sd2, size, &size);
    ok(ret, "GetKernelObjectSecurity failed with error %lu\n", GetLastError());

    sacl = (void *)0xdeadbeef;
    present = FALSE;
    defaulted = TRUE;
    ret = GetSecurityDescriptorSacl(sd2, &present, &sacl, &defaulted);
    ok(ret, "GetSecurityDescriptorSacl failed with error %lu\n", GetLastError());
    ok(present, "SACL not present\n");
    ok(sacl && sacl != (void *)0xdeadbeef, "SACL not set\n");
    ok(!defaulted, "SACL defaulted\n");
    ok(!sacl->AceCount, "SACL contains an unexpected ACE count %u\n", sacl->AceCount);

    free(sd2);

    ret = InitializeAcl(acl, 256, ACL_REVISION);
    ok(ret, "InitializeAcl failed with error %lu\n", GetLastError());

    ret = pAddMandatoryAce(acl, ACL_REVISION3, 0, SYSTEM_MANDATORY_LABEL_NO_EXECUTE_UP, &medium_level);
    ok(ret, "AddMandatoryAce failed with error %lu\n", GetLastError());

    ret = SetSecurityDescriptorSacl(sd, TRUE, acl, FALSE);
    ok(ret, "SetSecurityDescriptorSacl failed with error %lu\n", GetLastError());

    ret = SetKernelObjectSecurity(handle, LABEL_SECURITY_INFORMATION, sd);
    ok(ret, "SetKernelObjectSecurity failed with error %lu\n", GetLastError());

    ret = GetKernelObjectSecurity(handle, LABEL_SECURITY_INFORMATION, NULL, 0, &size);
    ok(!ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER,
       "Unexpected GetKernelObjectSecurity return value %d, error %lu\n", ret, GetLastError());

    sd2 = malloc(size);
    ret = GetKernelObjectSecurity(handle, LABEL_SECURITY_INFORMATION, sd2, size, &size);
    ok(ret, "GetKernelObjectSecurity failed with error %lu\n", GetLastError());

    sacl = (void *)0xdeadbeef;
    present = FALSE;
    defaulted = TRUE;
    ret = GetSecurityDescriptorSacl(sd2, &present, &sacl, &defaulted);
    ok(ret, "GetSecurityDescriptorSacl failed with error %lu\n", GetLastError());
    ok(present, "SACL not present\n");
    ok(sacl != (void *)0xdeadbeef, "SACL not set\n");
    ok(sacl->AclRevision == ACL_REVISION3, "Expected revision 3, got %d\n", sacl->AclRevision);
    ok(!defaulted, "SACL defaulted\n");

    free(sd2);

    ret = InitializeAcl(acl, 256, ACL_REVISION);
    ok(ret, "InitializeAcl failed with error %lu\n", GetLastError());

    ret = AllocateAndInitializeSid(&sia_world, 1, SECURITY_WORLD_RID, 0, 0, 0, 0, 0, 0, 0, (void **)&everyone);
    ok(ret, "AllocateAndInitializeSid failed with error %lu\n", GetLastError());

    ret = AddAccessAllowedAce(acl, ACL_REVISION, KEY_READ, everyone);
    ok(ret, "AddAccessAllowedAce failed with error %lu\n", GetLastError());

    ret = SetSecurityDescriptorSacl(sd, TRUE, acl, FALSE);
    ok(ret, "SetSecurityDescriptorSacl failed with error %lu\n", GetLastError());

    ret = SetKernelObjectSecurity(handle, LABEL_SECURITY_INFORMATION, sd);
    ok(ret, "SetKernelObjectSecurity failed with error %lu\n", GetLastError());

    ret = GetKernelObjectSecurity(handle, LABEL_SECURITY_INFORMATION, NULL, 0, &size);
    ok(!ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER,
       "Unexpected GetKernelObjectSecurity return value %d, error %lu\n", ret, GetLastError());

    sd2 = malloc(size);
    ret = GetKernelObjectSecurity(handle, LABEL_SECURITY_INFORMATION, sd2, size, &size);
    ok(ret, "GetKernelObjectSecurity failed with error %lu\n", GetLastError());

    sacl = (void *)0xdeadbeef;
    present = FALSE;
    defaulted = TRUE;
    ret = GetSecurityDescriptorSacl(sd2, &present, &sacl, &defaulted);
    ok(ret, "GetSecurityDescriptorSacl failed with error %lu\n", GetLastError());
    ok(present, "SACL not present\n");
    ok(sacl && sacl != (void *)0xdeadbeef, "SACL not set\n");
    ok(!defaulted, "SACL defaulted\n");
    ok(!sacl->AceCount, "SACL contains an unexpected ACE count %u\n", sacl->AceCount);

    FreeSid(everyone);
    free(sd2);
    CloseHandle(handle);
}

static void test_system_security_access(void)
{
    static const WCHAR testkeyW[] = L"SOFTWARE\\Wine\\SACLtest";
    LONG res;
    HKEY hkey;
    PSECURITY_DESCRIPTOR sd;
    ACL *sacl;
    DWORD err, len = 128;
    TOKEN_PRIVILEGES priv, *priv_prev;
    HANDLE token;
    LUID luid;
    BOOL ret;

    if (!OpenProcessToken( GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES|TOKEN_QUERY, &token )) return;
    if (!LookupPrivilegeValueA( NULL, SE_SECURITY_NAME, &luid ))
    {
        CloseHandle( token );
        return;
    }

    /* ACCESS_SYSTEM_SECURITY requires special privilege */
    res = RegCreateKeyExW( HKEY_LOCAL_MACHINE, testkeyW, 0, NULL, 0, KEY_READ|ACCESS_SYSTEM_SECURITY, NULL, &hkey, NULL );
    if (res == ERROR_ACCESS_DENIED)
    {
        skip( "unprivileged user\n" );
        CloseHandle( token );
        return;
    }
    todo_wine ok( res == ERROR_PRIVILEGE_NOT_HELD, "got %ld\n", res );

    priv.PrivilegeCount = 1;
    priv.Privileges[0].Luid = luid;
    priv.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;

    priv_prev = malloc( len );
    ret = AdjustTokenPrivileges( token, FALSE, &priv, len, priv_prev, &len );
    ok( ret, "got %lu\n", GetLastError());

    res = RegCreateKeyExW( HKEY_LOCAL_MACHINE, testkeyW, 0, NULL, 0, KEY_READ|ACCESS_SYSTEM_SECURITY, NULL, &hkey, NULL );
    if (res == ERROR_PRIVILEGE_NOT_HELD)
    {
        win_skip( "privilege not held\n" );
        free( priv_prev );
        CloseHandle( token );
        return;
    }
    ok( !res, "got %ld\n", res );

    /* restore privileges */
    ret = AdjustTokenPrivileges( token, FALSE, priv_prev, 0, NULL, NULL );
    ok( ret, "got %lu\n", GetLastError() );
    free( priv_prev );

    /* privilege is checked on access */
    err = GetSecurityInfo( hkey, SE_REGISTRY_KEY, SACL_SECURITY_INFORMATION, NULL, NULL, NULL, &sacl, &sd );
    ok( err == ERROR_PRIVILEGE_NOT_HELD || err == ERROR_ACCESS_DENIED, "got %lu\n", err );
    if (err == ERROR_SUCCESS)
        LocalFree( sd );

    priv.PrivilegeCount = 1;
    priv.Privileges[0].Luid = luid;
    priv.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;

    priv_prev = malloc( len );
    ret = AdjustTokenPrivileges( token, FALSE, &priv, len, priv_prev, &len );
    ok( ret, "got %lu\n", GetLastError());

    err = GetSecurityInfo( hkey, SE_REGISTRY_KEY, SACL_SECURITY_INFORMATION, NULL, NULL, NULL, &sacl, &sd );
    ok( err == ERROR_SUCCESS, "got %lu\n", err );
    RegCloseKey( hkey );
    LocalFree( sd );

    /* handle created without ACCESS_SYSTEM_SECURITY, privilege held */
    res = RegCreateKeyExW( HKEY_LOCAL_MACHINE, testkeyW, 0, NULL, 0, KEY_READ, NULL, &hkey, NULL );
    ok( res == ERROR_SUCCESS, "got %ld\n", res );

    sd = NULL;
    err = GetSecurityInfo( hkey, SE_REGISTRY_KEY, SACL_SECURITY_INFORMATION, NULL, NULL, NULL, &sacl, &sd );
    ok( err == ERROR_SUCCESS, "got %lu\n", err );
    RegCloseKey( hkey );
    LocalFree( sd );

    /* restore privileges */
    ret = AdjustTokenPrivileges( token, FALSE, priv_prev, 0, NULL, NULL );
    ok( ret, "got %lu\n", GetLastError() );
    free( priv_prev );

    /* handle created without ACCESS_SYSTEM_SECURITY, privilege not held */
    res = RegCreateKeyExW( HKEY_LOCAL_MACHINE, testkeyW, 0, NULL, 0, KEY_READ, NULL, &hkey, NULL );
    ok( res == ERROR_SUCCESS, "got %ld\n", res );

    err = GetSecurityInfo( hkey, SE_REGISTRY_KEY, SACL_SECURITY_INFORMATION, NULL, NULL, NULL, &sacl, &sd );
    ok( err == ERROR_PRIVILEGE_NOT_HELD || err == ERROR_ACCESS_DENIED, "got %lu\n", err );
    RegCloseKey( hkey );

    res = RegDeleteKeyW( HKEY_LOCAL_MACHINE, testkeyW );
    ok( !res, "got %ld\n", res );
    CloseHandle( token );
}

static void test_GetWindowsAccountDomainSid(void)
{
    static const struct
    {
        const char *sid, *domain;
    }
    tests[] =
    {
        { "S-1-5-18" },
        { "S-1-1-0" },
        { "S-1-5-32-544" },
        { "S-1-5-21-1-2" },
        { "S-1-5-80-1-2-3-4-5" },
        { "S-1-5-22-1-2-3-4" },
        { "S-1-1-21-1-2-3-4" },
        { "S-1-5-21-1-2-3", "S-1-5-21-1-2-3" },
        { "S-1-5-21-1-2-3-500", "S-1-5-21-1-2-3" },
        { "S-1-5-21-1-2-3-4-5", "S-1-5-21-1-2-3" },
    };
    PSID test_sid;
    char *str;
    char *user, buffer1[SECURITY_MAX_SID_SIZE], buffer2[SECURITY_MAX_SID_SIZE];
    SID_IDENTIFIER_AUTHORITY domain_ident = { SECURITY_NT_AUTHORITY };
    PSID domain_sid = (PSID *)&buffer1;
    PSID domain_sid2 = (PSID *)&buffer2;
    DWORD sid_size;
    PSID user_sid;
    HANDLE token;
    BOOL bret;
    int i;

    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        winetest_push_context("%s", tests[i].sid);
        bret = ConvertStringSidToSidA(tests[i].sid, &test_sid);
        ok(bret, "got error %lu\n", GetLastError());

        SetLastError(0xdeadbeef);
        bret = GetWindowsAccountDomainSid(test_sid, domain_sid, NULL);
        ok(!bret && GetLastError() == ERROR_INVALID_PARAMETER, "got %d, error %lu\n", bret, GetLastError());

        sid_size = 1;
        SetLastError(0xdeadbeef);
        bret = GetWindowsAccountDomainSid(test_sid, domain_sid, &sid_size);
        ok(!bret, "succeeded\n");
        ok(GetLastError() == (tests[i].domain ? ERROR_INSUFFICIENT_BUFFER : ERROR_NON_ACCOUNT_SID),
           "got error %lu\n", GetLastError());
        ok(sid_size == (tests[i].domain ? GetSidLengthRequired(4) : 1), "got size %lu\n", sid_size);

        sid_size = SECURITY_MAX_SID_SIZE;
        SetLastError(0xdeadbeef);
        bret = GetWindowsAccountDomainSid(test_sid, domain_sid, &sid_size);
        if (tests[i].domain)
        {
            ok(bret, "got error %lu\n", GetLastError());
            ok(sid_size == GetSidLengthRequired(4), "got size %lu\n", sid_size);
            ConvertSidToStringSidA(domain_sid, &str);
            ok(!strcmp(str, tests[i].domain), "got %s\n", str);
            LocalFree(str);
        }
        else
        {
            ok(!bret && GetLastError() == ERROR_NON_ACCOUNT_SID, "got %d, error %lu\n", bret, GetLastError());
            ok(sid_size == SECURITY_MAX_SID_SIZE, "got size %lu\n", sid_size);
        }
        LocalFree(test_sid);
        winetest_pop_context();
    }

    bret = TRUE;
    if (!OpenThreadToken(GetCurrentThread(), TOKEN_READ, TRUE, &token))
    {
        if (GetLastError() != ERROR_NO_TOKEN) bret = FALSE;
        else if (!OpenProcessToken(GetCurrentProcess(), TOKEN_READ, &token)) bret = FALSE;
    }
    if (!bret)
    {
        win_skip("Failed to get current user token\n");
        return;
    }

    bret = GetTokenInformation(token, TokenUser, NULL, 0, &sid_size);
    ok(!bret && GetLastError() == ERROR_INSUFFICIENT_BUFFER,
       "GetTokenInformation(TokenUser) failed with error %ld\n", GetLastError());
    user = malloc(sid_size);
    bret = GetTokenInformation(token, TokenUser, user, sid_size, &sid_size);
    ok(bret, "GetTokenInformation(TokenUser) failed with error %ld\n", GetLastError());
    CloseHandle(token);
    user_sid = ((TOKEN_USER *)user)->User.Sid;

    SetLastError(0xdeadbeef);
    bret = GetWindowsAccountDomainSid(0, 0, 0);
    ok(!bret, "GetWindowsAccountDomainSid succeeded\n");
    ok(GetLastError() == ERROR_INVALID_SID, "expected ERROR_INVALID_SID, got %ld\n", GetLastError());

    SetLastError(0xdeadbeef);
    bret = GetWindowsAccountDomainSid(user_sid, 0, 0);
    ok(!bret, "GetWindowsAccountDomainSid succeeded\n");
    ok(GetLastError() == ERROR_INVALID_PARAMETER, "expected ERROR_INVALID_PARAMETER, got %ld\n", GetLastError());

    if (*GetSidSubAuthority(user_sid, 0) != SECURITY_NT_NON_UNIQUE)
    {
        skip("the user (%s) has no account domain\n", debugstr_sid(user_sid));
        free(user);
        return;
    }

    sid_size = SECURITY_MAX_SID_SIZE;
    SetLastError(0xdeadbeef);
    bret = GetWindowsAccountDomainSid(user_sid, 0, &sid_size);
    ok(!bret, "GetWindowsAccountDomainSid succeeded\n");
    ok(GetLastError() == ERROR_INVALID_PARAMETER, "expected ERROR_INVALID_PARAMETER, got %ld\n", GetLastError());
    ok(sid_size == GetSidLengthRequired(4), "expected size %ld, got %ld\n", GetSidLengthRequired(4), sid_size);

    SetLastError(0xdeadbeef);
    bret = GetWindowsAccountDomainSid(user_sid, domain_sid, 0);
    ok(!bret, "GetWindowsAccountDomainSid succeeded\n");
    ok(GetLastError() == ERROR_INVALID_PARAMETER, "expected ERROR_INVALID_PARAMETER, got %ld\n", GetLastError());

    sid_size = 1;
    SetLastError(0xdeadbeef);
    bret = GetWindowsAccountDomainSid(user_sid, domain_sid, &sid_size);
    ok(!bret, "GetWindowsAccountDomainSid succeeded\n");
    ok(GetLastError() == ERROR_INSUFFICIENT_BUFFER, "expected ERROR_INSUFFICIENT_BUFFER, got %ld\n", GetLastError());
    ok(sid_size == GetSidLengthRequired(4), "expected size %ld, got %ld\n", GetSidLengthRequired(4), sid_size);

    sid_size = SECURITY_MAX_SID_SIZE;
    bret = GetWindowsAccountDomainSid(user_sid, domain_sid, &sid_size);
    ok(bret, "GetWindowsAccountDomainSid failed with error %ld\n", GetLastError());
    ok(sid_size == GetSidLengthRequired(4), "expected size %ld, got %ld\n", GetSidLengthRequired(4), sid_size);
    InitializeSid(domain_sid2, &domain_ident, 4);
    for (i = 0; i < 4; i++)
        *GetSidSubAuthority(domain_sid2, i) = *GetSidSubAuthority(user_sid, i);
    ok(EqualSid(domain_sid, domain_sid2), "unexpected domain sid %s != %s\n",
       debugstr_sid(domain_sid), debugstr_sid(domain_sid2));

    free(user);
}

/* the primary group of a local account is the computer's "None", of the same domain as the account */
static void test_primary_group_name(void)
{
    char user_buf[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE], group_buf[sizeof(TOKEN_PRIMARY_GROUP) + SECURITY_MAX_SID_SIZE];
    char name[256], domain[256], computer[MAX_COMPUTERNAME_LENGTH + 1];
    DWORD size, name_len = sizeof(name), domain_len = sizeof(domain);
    SID_NAME_USE use = 0;
    HANDLE token;
    PSID user, group;
    BOOL ret;

    ret = OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token);
    ok(ret, "got error %lu\n", GetLastError());
    ret = GetTokenInformation(token, TokenUser, user_buf, sizeof(user_buf), &size);
    ok(ret, "got error %lu\n", GetLastError());
    ret = GetTokenInformation(token, TokenPrimaryGroup, group_buf, sizeof(group_buf), &size);
    ok(ret, "got error %lu\n", GetLastError());
    CloseHandle(token);
    user = ((TOKEN_USER *)user_buf)->User.Sid;
    group = ((TOKEN_PRIMARY_GROUP *)group_buf)->PrimaryGroup;

    if (*GetSidSubAuthority(user, 0) != SECURITY_NT_NON_UNIQUE)
    {
        skip("the user (%s) is not an account of a domain\n", debugstr_sid(user));
        return;
    }
    ok(EqualPrefixSid(user, group), "got user %s, group %s\n", debugstr_sid(user), debugstr_sid(group));

    ret = LookupAccountSidA(NULL, group, name, &name_len, domain, &domain_len, &use);
    ok(ret, "%s: got error %lu\n", debugstr_sid(group), GetLastError());
    size = sizeof(computer);
    GetComputerNameA(computer, &size);
    if (!ret || lstrcmpiA(domain, computer))
    {
        skip("%s is not a group of this computer\n", debugstr_sid(group));
        return;
    }
    ok(use == SidTypeGroup, "got use %d\n", use);
    if (PRIMARYLANGID(GetSystemDefaultLangID()) == LANG_ENGLISH)
        ok(!strcmp(name, "None"), "got name %s\n", name);
}

/* an object whose descriptor has no DACL, made with a token that has no default DACL */
static void test_null_default_dacl(void)
{
    TOKEN_DEFAULT_DACL none = { NULL };
    SECURITY_ATTRIBUTES sa = { sizeof(sa) };
    BOOL ret, present, defaulted;
    SECURITY_DESCRIPTOR sd;
    PSECURITY_DESCRIPTOR psd;
    HANDLE token, event;
    char buffer[1024];
    DWORD size, err;
    ACL *dacl;

    ret = OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | TOKEN_ADJUST_DEFAULT, &token);
    ok(ret, "got error %lu\n", GetLastError());
    ret = GetTokenInformation(token, TokenDefaultDacl, buffer, sizeof(buffer), &size);
    ok(ret, "got error %lu\n", GetLastError());
    ret = SetTokenInformation(token, TokenDefaultDacl, &none, sizeof(none));
    ok(ret, "got error %lu\n", GetLastError());

    InitializeSecurityDescriptor(&sd, SECURITY_DESCRIPTOR_REVISION);
    sa.lpSecurityDescriptor = &sd;
    event = CreateEventA(&sa, TRUE, FALSE, NULL);
    ok(!!event, "got error %lu\n", GetLastError());

    ret = SetTokenInformation(token, TokenDefaultDacl, buffer, sizeof(TOKEN_DEFAULT_DACL));
    ok(ret, "got error %lu\n", GetLastError());

    err = GetSecurityInfo(event, SE_KERNEL_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, &dacl, NULL, &psd);
    ok(!err, "got error %lu\n", err);
    if (!err)
    {
        ret = GetSecurityDescriptorDacl(psd, &present, &dacl, &defaulted);
        ok(ret, "got error %lu\n", GetLastError());
        ok(!present || !dacl, "got a DACL\n");
        LocalFree(psd);
    }
    CloseHandle(event);
    CloseHandle(token);
}

/* a default DACL with a single generic right also gives the rights implied by the ones it stands for */
static void test_default_dacl_generic_rights(void)
{
    static const struct
    {
        DWORD generic, process, thread;
    }
    tests[] =
    {
        { GENERIC_READ, PROCESS_QUERY_INFORMATION, THREAD_QUERY_INFORMATION },
        { GENERIC_WRITE, PROCESS_SET_INFORMATION, THREAD_SET_INFORMATION },
        { GENERIC_WRITE, PROCESS_VM_OPERATION | PROCESS_VM_WRITE, THREAD_SUSPEND_RESUME },
    };
    char user_buffer[256], prev_buffer[1024], acl_buffer[256], priv_buffer[256], cmdline[MAX_PATH];
    TOKEN_USER *user = (TOKEN_USER *)user_buffer;
    TOKEN_DEFAULT_DACL *prev = (TOKEN_DEFAULT_DACL *)prev_buffer, new_dacl;
    TOKEN_PRIVILEGES debug, *prev_debug = (TOKEN_PRIVILEGES *)priv_buffer;
    PROCESS_INFORMATION pi;
    STARTUPINFOA si = { sizeof(si) };
    PSECURITY_DESCRIPTOR sd;
    ACCESS_ALLOWED_ACE *ace;
    HANDLE token, handle;
    ACL *acl = (ACL *)acl_buffer, *dacl;
    DWORD size, err;
    unsigned int i, j;
    BOOL ret;

    ret = OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | TOKEN_ADJUST_DEFAULT | TOKEN_ADJUST_PRIVILEGES, &token);
    ok(ret, "got error %lu\n", GetLastError());
    ret = GetTokenInformation(token, TokenUser, user, sizeof(user_buffer), &size);
    ok(ret, "got error %lu\n", GetLastError());
    ret = GetTokenInformation(token, TokenDefaultDacl, prev, sizeof(prev_buffer), &size);
    ok(ret, "got error %lu\n", GetLastError());

    /* the DACL is not looked at with this privilege */
    debug.PrivilegeCount = 1;
    debug.Privileges[0].Attributes = 0;
    ret = LookupPrivilegeValueA(NULL, SE_DEBUG_NAME, &debug.Privileges[0].Luid);
    ok(ret, "got error %lu\n", GetLastError());
    prev_debug->PrivilegeCount = 0;
    ret = AdjustTokenPrivileges(token, FALSE, &debug, sizeof(priv_buffer), prev_debug, &size);
    ok(ret, "got error %lu\n", GetLastError());

    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        winetest_push_context("%u", i);
        InitializeAcl(acl, sizeof(acl_buffer), ACL_REVISION);
        ret = AddAccessAllowedAce(acl, ACL_REVISION, tests[i].generic, user->User.Sid);
        ok(ret, "got error %lu\n", GetLastError());
        new_dacl.DefaultDacl = acl;
        ret = SetTokenInformation(token, TokenDefaultDacl, &new_dacl, sizeof(new_dacl));
        ok(ret, "got error %lu\n", GetLastError());
        sprintf(cmdline, "%s security", myARGV[0]);
        ret = CreateProcessA(NULL, cmdline, NULL, NULL, FALSE, CREATE_SUSPENDED, NULL, NULL, &si, &pi);
        ok(ret, "got error %lu\n", GetLastError());
        SetTokenInformation(token, TokenDefaultDacl, prev, sizeof(*prev));
        if (!ret)
        {
            winetest_pop_context();
            continue;
        }

        handle = OpenProcess(tests[i].process, FALSE, pi.dwProcessId);
        ok(!!handle, "process: got error %lu\n", GetLastError());
        CloseHandle(handle);
        handle = OpenThread(tests[i].thread, FALSE, pi.dwThreadId);
        ok(!!handle, "thread: got error %lu\n", GetLastError());
        CloseHandle(handle);

        err = GetSecurityInfo(pi.hProcess, SE_KERNEL_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, &dacl, NULL, &sd);
        ok(!err, "got error %lu\n", err);
        if (!err)
        {
            /* without enforced elevation Wine has no DACL for a thread, and its own one for a process */
            for (j = 0; dacl && j < dacl->AceCount; j++)
            {
                ret = GetAce(dacl, j, (void **)&ace);
                ok(ret, "got error %lu\n", GetLastError());
                if (ace->Header.AceFlags & INHERIT_ONLY_ACE) continue;
                ok(!(ace->Mask & 0xf0000000), "process: got mask %#lx\n", ace->Mask);
            }
            LocalFree(sd);
        }
        err = GetSecurityInfo(pi.hThread, SE_KERNEL_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, &dacl, NULL, &sd);
        ok(!err, "got error %lu\n", err);
        if (!err)
        {
            /* without enforced elevation Wine has no DACL for a thread, and its own one for a process */
            for (j = 0; dacl && j < dacl->AceCount; j++)
            {
                ret = GetAce(dacl, j, (void **)&ace);
                ok(ret, "got error %lu\n", GetLastError());
                if (ace->Header.AceFlags & INHERIT_ONLY_ACE) continue;
                ok(!(ace->Mask & 0xf0000000), "thread: got mask %#lx\n", ace->Mask);
            }
            LocalFree(sd);
        }

        TerminateProcess(pi.hProcess, 0);
        WaitForSingleObject(pi.hProcess, 5000);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
        winetest_pop_context();
    }

    if (prev_debug->PrivilegeCount) AdjustTokenPrivileges(token, FALSE, prev_debug, 0, NULL, NULL);
    CloseHandle(token);
}

/* LocalSystem's token, measured on Windows 10 in a service, 64- and 32-bit */
static void test_system_token(void)
{
    char buffer[1024];
    TOKEN_LINKED_TOKEN linked;
    PSECURITY_DESCRIPTOR sd;
    ACCESS_ALLOWED_ACE *ace;
    HANDLE token;
    DWORD size, err;
    ACL *dacl;
    BOOL ret;
    int i;

    /* the generic rights of a process' DACL are the process' own, for every token */
    err = GetSecurityInfo(GetCurrentProcess(), SE_KERNEL_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, &dacl, NULL, &sd);
    ok(!err, "got error %lu\n", err);
    if (!err)
    {
        for (i = 0; dacl && i < dacl->AceCount; i++)
        {
            ret = GetAce(dacl, i, (void **)&ace);
            ok(ret, "got error %lu\n", GetLastError());
            if (ace->Header.AceFlags & INHERIT_ONLY_ACE) continue;
            ok(!(ace->Mask & 0xf0000000), "%d: got mask %#lx for %s\n", i, ace->Mask, debugstr_sid(&ace->SidStart));
        }
        LocalFree(sd);
    }

    ret = OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token);
    ok(ret, "got error %lu\n", GetLastError());
    ret = GetTokenInformation(token, TokenUser, buffer, sizeof(buffer), &size);
    ok(ret, "got error %lu\n", GetLastError());
    if (!IsWellKnownSid(((TOKEN_USER *)buffer)->User.Sid, WinLocalSystemSid))
    {
        skip("the user is not SYSTEM\n");
        CloseHandle(token);
        return;
    }

    ret = GetTokenInformation(token, TokenPrimaryGroup, buffer, sizeof(buffer), &size);
    ok(ret, "got error %lu\n", GetLastError());
    ok(IsWellKnownSid(((TOKEN_PRIMARY_GROUP *)buffer)->PrimaryGroup, WinLocalSystemSid), "got group %s\n",
       debugstr_sid(((TOKEN_PRIMARY_GROUP *)buffer)->PrimaryGroup));

    ret = GetTokenInformation(token, TokenOwner, buffer, sizeof(buffer), &size);
    ok(ret, "got error %lu\n", GetLastError());
    ok(IsWellKnownSid(((TOKEN_OWNER *)buffer)->Owner, WinBuiltinAdministratorsSid) ||
       broken(IsWellKnownSid(((TOKEN_OWNER *)buffer)->Owner, WinLocalSystemSid)), /* Task Scheduler */
       "got owner %s\n", debugstr_sid(((TOKEN_OWNER *)buffer)->Owner));

    SetLastError(0xdeadbeef);
    ret = GetTokenInformation(token, TokenLinkedToken, &linked, sizeof(linked), &size);
    ok(!ret && GetLastError() == ERROR_NO_SUCH_LOGON_SESSION, "got %d, error %lu\n", ret, GetLastError());

    size = 0xdeadbeef;
    SetLastError(0xdeadbeef);
    ret = GetTokenInformation(token, TokenLogonSid, buffer, sizeof(buffer), &size);
    ok((!ret && GetLastError() == ERROR_NOT_FOUND && !size) || broken(ret), /* Task Scheduler */
       "got %d, error %lu, size %lu\n", ret, GetLastError(), size);

    size = 0xdeadbeef;
    SetLastError(0xdeadbeef);
    ret = GetTokenInformation(token, TokenLogonSid, NULL, 0, &size);
    ok(!ret && ((GetLastError() == ERROR_NOT_FOUND && !size) || broken(GetLastError() == ERROR_INSUFFICIENT_BUFFER)),
       "got %d, error %lu, size %lu\n", ret, GetLastError(), size);
    CloseHandle(token);
}

static void test_GetSidIdentifierAuthority(void)
{
    char buffer[SECURITY_MAX_SID_SIZE];
    PSID authority_sid = (PSID *)buffer;
    PSID_IDENTIFIER_AUTHORITY id;
    BOOL ret;

    memset(buffer, 0xcc, sizeof(buffer));
    ret = IsValidSid(authority_sid);
    ok(!ret, "expected FALSE, got %u\n", ret);

    SetLastError(0xdeadbeef);
    id = GetSidIdentifierAuthority(authority_sid);
    ok(id != NULL, "got NULL pointer as identifier authority\n");
    ok(GetLastError() == ERROR_SUCCESS, "expected ERROR_SUCCESS, got %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    id = GetSidIdentifierAuthority(NULL);
    ok(id != NULL, "got NULL pointer as identifier authority\n");
    ok(GetLastError() == ERROR_SUCCESS, "expected ERROR_SUCCESS, got %lu\n", GetLastError());
}

static void test_pseudo_tokens(void)
{
    TOKEN_STATISTICS statistics1, statistics2;
    HANDLE token;
    DWORD retlen;
    BOOL ret;

    ret = OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token);
    ok(ret, "OpenProcessToken failed with error %lu\n", GetLastError());
    memset(&statistics1, 0x11, sizeof(statistics1));
    ret = GetTokenInformation(token, TokenStatistics, &statistics1, sizeof(statistics1), &retlen);
    ok(ret, "GetTokenInformation failed with %lu\n", GetLastError());
    CloseHandle(token);

    /* test GetCurrentProcessToken() */
    SetLastError(0xdeadbeef);
    memset(&statistics2, 0x22, sizeof(statistics2));
    ret = GetTokenInformation(GetCurrentProcessToken(), TokenStatistics,
                              &statistics2, sizeof(statistics2), &retlen);
    ok(ret || broken(GetLastError() == ERROR_INVALID_HANDLE),
       "GetTokenInformation failed with %lu\n", GetLastError());
    if (ret)
        ok(!memcmp(&statistics1, &statistics2, sizeof(statistics1)), "Token statistics do not match\n");
    else
        win_skip("CurrentProcessToken not supported, skipping test\n");

    /* test GetCurrentThreadEffectiveToken() */
    SetLastError(0xdeadbeef);
    memset(&statistics2, 0x22, sizeof(statistics2));
    ret = GetTokenInformation(GetCurrentThreadEffectiveToken(), TokenStatistics,
                              &statistics2, sizeof(statistics2), &retlen);
    ok(ret || broken(GetLastError() == ERROR_INVALID_HANDLE),
       "GetTokenInformation failed with %lu\n", GetLastError());
    if (ret)
        ok(!memcmp(&statistics1, &statistics2, sizeof(statistics1)), "Token statistics do not match\n");
    else
        win_skip("CurrentThreadEffectiveToken not supported, skipping test\n");

    SetLastError(0xdeadbeef);
    ret = OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &token);
    ok(!ret, "OpenThreadToken should have failed\n");
    ok(GetLastError() == ERROR_NO_TOKEN, "Expected ERROR_NO_TOKEN, got %lu\n", GetLastError());

    /* test GetCurrentThreadToken() */
    SetLastError(0xdeadbeef);
    ret = GetTokenInformation(GetCurrentThreadToken(), TokenStatistics,
                              &statistics2, sizeof(statistics2), &retlen);
    todo_wine ok(GetLastError() == ERROR_NO_TOKEN || broken(GetLastError() == ERROR_INVALID_HANDLE),
                 "Expected ERROR_NO_TOKEN, got %lu\n", GetLastError());
}

static void test_maximum_allowed(void)
{
    HANDLE (WINAPI *pCreateEventExA)(SECURITY_ATTRIBUTES *, LPCSTR, DWORD, DWORD);
    char buffer_sd[SECURITY_DESCRIPTOR_MIN_LENGTH], buffer_acl[256];
    SECURITY_DESCRIPTOR *sd = (SECURITY_DESCRIPTOR *)&buffer_sd;
    SECURITY_ATTRIBUTES sa;
    ACL *acl = (ACL *)&buffer_acl;
    HMODULE hkernel32 = GetModuleHandleA("kernel32.dll");
    ACCESS_MASK mask;
    HANDLE handle;
    BOOL ret;

    pCreateEventExA = (void *)GetProcAddress(hkernel32, "CreateEventExA");
    if (!pCreateEventExA)
    {
        win_skip("CreateEventExA is not available\n");
        return;
    }

    ret = InitializeSecurityDescriptor(sd, SECURITY_DESCRIPTOR_REVISION);
    ok(ret, "InitializeSecurityDescriptor failed with %lu\n", GetLastError());
    memset(buffer_acl, 0, sizeof(buffer_acl));
    ret = InitializeAcl(acl, 256, ACL_REVISION);
    ok(ret, "InitializeAcl failed with %lu\n", GetLastError());
    ret = SetSecurityDescriptorDacl(sd, TRUE, acl, FALSE);
    ok(ret, "SetSecurityDescriptorDacl failed with %lu\n", GetLastError());

    sa.nLength              = sizeof(SECURITY_ATTRIBUTES);
    sa.lpSecurityDescriptor = sd;
    sa.bInheritHandle       = FALSE;

    handle = pCreateEventExA(&sa, NULL, 0, MAXIMUM_ALLOWED | 0x4);
    ok(handle != NULL, "CreateEventExA failed with error %lu\n", GetLastError());
    mask = get_obj_access(handle);
    ok(mask == EVENT_ALL_ACCESS, "Expected %x, got %lx\n", EVENT_ALL_ACCESS, mask);
    CloseHandle(handle);
}

static void check_token_label(HANDLE token, DWORD *level, BOOL sacl_inherited)
{
    static SID medium_sid = {SID_REVISION, 1, {SECURITY_MANDATORY_LABEL_AUTHORITY},
                             {SECURITY_MANDATORY_MEDIUM_RID}};
    static SID high_sid = {SID_REVISION, 1, {SECURITY_MANDATORY_LABEL_AUTHORITY},
                           {SECURITY_MANDATORY_HIGH_RID}};
    SECURITY_DESCRIPTOR_CONTROL control;
    SYSTEM_MANDATORY_LABEL_ACE *ace;
    BOOL ret, present, defaulted;
    SECURITY_DESCRIPTOR *sd;
    ACL *sacl = NULL, *dacl;
    DWORD size, revision;
    char *str;
    SID *sid;

    ret = GetKernelObjectSecurity(token, LABEL_SECURITY_INFORMATION, NULL, 0, &size);
    ok(!ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER,
       "Unexpected GetKernelObjectSecurity return value %d, error %lu\n", ret, GetLastError());

    sd = malloc(size);
    ret = GetKernelObjectSecurity(token, LABEL_SECURITY_INFORMATION, sd, size, &size);
    ok(ret, "GetKernelObjectSecurity failed with error %lu\n", GetLastError());

    ret = GetSecurityDescriptorControl(sd, &control, &revision);
    ok(ret, "GetSecurityDescriptorControl failed with error %lu\n", GetLastError());
    if (sacl_inherited)
        todo_wine ok(control == (SE_SELF_RELATIVE | SE_SACL_AUTO_INHERITED | SE_SACL_PRESENT),
                     "Unexpected security descriptor control %#x\n", control);
    else
        todo_wine ok(control == (SE_SELF_RELATIVE | SE_SACL_PRESENT),
                     "Unexpected security descriptor control %#x\n", control);
    ok(revision == 1, "Unexpected security descriptor revision %lu\n", revision);

    sid = (void *)0xdeadbeef;
    defaulted = TRUE;
    ret = GetSecurityDescriptorOwner(sd, (void **)&sid, &defaulted);
    ok(ret, "GetSecurityDescriptorOwner failed with error %lu\n", GetLastError());
    ok(!sid, "Owner present\n");
    ok(!defaulted, "Owner defaulted\n");

    sid = (void *)0xdeadbeef;
    defaulted = TRUE;
    ret = GetSecurityDescriptorGroup(sd, (void **)&sid, &defaulted);
    ok(ret, "GetSecurityDescriptorGroup failed with error %lu\n", GetLastError());
    ok(!sid, "Group present\n");
    ok(!defaulted, "Group defaulted\n");

    ret = GetSecurityDescriptorSacl(sd, &present, &sacl, &defaulted);
    ok(ret, "GetSecurityDescriptorSacl failed with error %lu\n", GetLastError());
    ok(present, "No SACL in the security descriptor\n");
    ok(!!sacl, "NULL SACL in the security descriptor\n");
    ok(!defaulted, "SACL defaulted\n");
    ok(sacl->AceCount == 1, "SACL contains an unexpected ACE count %u\n", sacl->AceCount);

    ret = GetAce(sacl, 0, (void **)&ace);
    ok(ret, "GetAce failed with error %lu\n", GetLastError());

    ok(ace->Header.AceType == SYSTEM_MANDATORY_LABEL_ACE_TYPE,
       "Unexpected ACE type %#x\n", ace->Header.AceType);
    ok(!ace->Header.AceFlags, "Unexpected ACE flags %#x\n", ace->Header.AceFlags);
    ok(ace->Header.AceSize, "Unexpected ACE size %u\n", ace->Header.AceSize);
    ok(ace->Mask == SYSTEM_MANDATORY_LABEL_NO_WRITE_UP, "Unexpected ACE mask %#lx\n", ace->Mask);

    sid = (SID *)&ace->SidStart;
    ConvertSidToStringSidA(sid, &str);
    ok(EqualSid(sid, &medium_sid) || EqualSid(sid, &high_sid), "Got unexpected SID %s\n", str);
    *level = sid->SubAuthority[0];
    LocalFree(str);

    ret = GetSecurityDescriptorDacl(sd, &present, &dacl, &defaulted);
    ok(ret, "GetSecurityDescriptorDacl failed with error %lu\n", GetLastError());
    todo_wine ok(!present, "DACL present\n");

    free(sd);
}

static void test_token_label(void)
{
    SID low_sid = {SID_REVISION, 1, {SECURITY_MANDATORY_LABEL_AUTHORITY},
                   {SECURITY_MANDATORY_LOW_RID}};
    char sacl_buffer[50];
    SECURITY_ATTRIBUTES attr = {.nLength = sizeof(SECURITY_ATTRIBUTES)};
    ACL *sacl = (ACL *)sacl_buffer;
    TOKEN_LINKED_TOKEN linked;
    DWORD level, level2, size;
    PSECURITY_DESCRIPTOR sd;
    HANDLE token, token2;
    BOOL ret;

    if (!pAddMandatoryAce)
    {
        win_skip("Mandatory integrity control is not supported.\n");
        return;
    }

    ret = OpenProcessToken(GetCurrentProcess(), READ_CONTROL | TOKEN_QUERY | TOKEN_DUPLICATE, &token);
    ok(ret, "OpenProcessToken failed with error %lu\n", GetLastError());

    check_token_label(token, &level, TRUE);

    ret = DuplicateTokenEx(token, READ_CONTROL, NULL, SecurityAnonymous, TokenPrimary, &token2);
    ok(ret, "Failed to duplicate token, error %lu\n", GetLastError());

    check_token_label(token2, &level2, TRUE);
    ok(level2 == level, "Expected level %#lx, got %#lx.\n", level, level2);

    CloseHandle(token2);

    ret = DuplicateTokenEx(token, READ_CONTROL, NULL, SecurityImpersonation, TokenImpersonation, &token2);
    ok(ret, "Failed to duplicate token, error %lu\n", GetLastError());

    check_token_label(token2, &level2, TRUE);
    ok(level2 == level, "Expected level %#lx, got %#lx.\n", level, level2);

    CloseHandle(token2);

    /* Any label set in the SD when calling DuplicateTokenEx() is ignored. */

    ret = GetKernelObjectSecurity(token, LABEL_SECURITY_INFORMATION, NULL, 0, &size);
    ok(!ret, "expected failure\n");
    ok(GetLastError() == ERROR_INSUFFICIENT_BUFFER, "got error %lu\n", GetLastError());

    sd = malloc(size);
    ret = GetKernelObjectSecurity(token, LABEL_SECURITY_INFORMATION, sd, size, &size);
    ok(ret, "GetKernelObjectSecurity failed with error %lu\n", GetLastError());

    InitializeAcl(sacl, sizeof(sacl_buffer), ACL_REVISION);
    AddMandatoryAce(sacl, ACL_REVISION, 0, SYSTEM_MANDATORY_LABEL_NO_WRITE_UP, &low_sid);
    SetSecurityDescriptorSacl(sd, TRUE, sacl, FALSE);

    attr.lpSecurityDescriptor = sd;
    ret = DuplicateTokenEx(token, TOKEN_ALL_ACCESS, &attr, SecurityImpersonation, TokenImpersonation, &token2);
    ok(ret, "Failed to duplicate token, error %lu\n", GetLastError());

    check_token_label(token2, &level2, TRUE);
    ok(level2 == level, "Expected level %#lx, got %#lx.\n", level, level2);

    /* Trying to set a SD on the token also claims success but has no effect. */

    ret = SetKernelObjectSecurity(token2, LABEL_SECURITY_INFORMATION, sd);
    ok(ret, "Failed to set SD, error %lu\n", GetLastError());

    check_token_label(token2, &level2, FALSE);
    ok(level2 == level, "Expected level %#lx, got %#lx.\n", level, level2);

    free(sd);

    /* Test the linked token. Standard users and services have none. */

    linked.LinkedToken = NULL;
    ret = GetTokenInformation(token, TokenLinkedToken, &linked, sizeof(linked), &size);
    ok(ret || GetLastError() == ERROR_NO_SUCH_LOGON_SESSION, "Failed to get linked token, error %lu\n", GetLastError());

    if (ret && linked.LinkedToken)
    {
        check_token_label(linked.LinkedToken, &level2, TRUE);
        ok(level2 == level, "Expected level %#lx, got %#lx.\n", level, level2);
        CloseHandle(linked.LinkedToken);
    }
    else skip("The token has no linked token.\n");

    CloseHandle(token);
}

static void test_token_security_descriptor(void)
{
    static SID low_level = {SID_REVISION, 1, {SECURITY_MANDATORY_LABEL_AUTHORITY},
                            {SECURITY_MANDATORY_LOW_RID}};
    char buffer_sd[SECURITY_DESCRIPTOR_MIN_LENGTH];
    SECURITY_DESCRIPTOR *sd = (SECURITY_DESCRIPTOR *)&buffer_sd, *sd2;
    char buffer_acl[256], buffer[MAX_PATH];
    ACL *acl = (ACL *)&buffer_acl, *acl2, *acl_child;
    BOOL defaulted, present, ret, found;
    HANDLE token, token2, token3;
    EXPLICIT_ACCESSW exp_access;
    PROCESS_INFORMATION info;
    DWORD size, index, retd;
    ACCESS_ALLOWED_ACE *ace;
    SECURITY_ATTRIBUTES sa;
    STARTUPINFOA startup;
    PSID psid;

    /* Test whether we can create tokens with security descriptors */
    ret = OpenProcessToken(GetCurrentProcess(), MAXIMUM_ALLOWED, &token);
    ok(ret, "OpenProcessToken failed with error %lu\n", GetLastError());

    ret = InitializeSecurityDescriptor(sd, SECURITY_DESCRIPTOR_REVISION);
    ok(ret, "InitializeSecurityDescriptor failed with error %lu\n", GetLastError());

    memset(buffer_acl, 0, sizeof(buffer_acl));
    ret = InitializeAcl(acl, 256, ACL_REVISION);
    ok(ret, "InitializeAcl failed with error %lu\n", GetLastError());

    ret = ConvertStringSidToSidA("S-1-5-6", &psid);
    ok(ret, "ConvertStringSidToSidA failed with error %lu\n", GetLastError());

    ret = AddAccessAllowedAceEx(acl, ACL_REVISION, NO_PROPAGATE_INHERIT_ACE, GENERIC_ALL, psid);
    ok(ret, "AddAccessAllowedAceEx failed with error %lu\n", GetLastError());

    ret = SetSecurityDescriptorDacl(sd, TRUE, acl, FALSE);
    ok(ret, "SetSecurityDescriptorDacl failed with error %lu\n", GetLastError());

    sa.nLength = sizeof(SECURITY_ATTRIBUTES);
    sa.lpSecurityDescriptor = sd;
    sa.bInheritHandle = FALSE;

    ret = DuplicateTokenEx(token, MAXIMUM_ALLOWED, &sa, SecurityImpersonation, TokenImpersonation, &token2);
    ok(ret, "DuplicateTokenEx failed with error %lu\n", GetLastError());

    ret = GetKernelObjectSecurity(token2, DACL_SECURITY_INFORMATION, NULL, 0, &size);
    ok(!ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER,
       "Unexpected GetKernelObjectSecurity return value %d, error %lu\n", ret, GetLastError());

    sd2 = malloc(size);
    ret = GetKernelObjectSecurity(token2, DACL_SECURITY_INFORMATION, sd2, size, &size);
    ok(ret, "GetKernelObjectSecurity failed with error %lu\n", GetLastError());

    acl2 = (void *)0xdeadbeef;
    present = FALSE;
    defaulted = TRUE;
    ret = GetSecurityDescriptorDacl(sd2, &present, &acl2, &defaulted);
    ok(ret, "GetSecurityDescriptorDacl failed with error %lu\n", GetLastError());
    ok(present, "acl2 not present\n");
    ok(acl2 != (void *)0xdeadbeef, "acl2 not set\n");
    ok(acl2->AceCount == 1, "Expected 1 ACE, got %d\n", acl2->AceCount);
    ok(!defaulted, "acl2 defaulted\n");

    ret = GetAce(acl2, 0, (void **)&ace);
    ok(ret, "GetAce failed with error %lu\n", GetLastError());
    ok(ace->Header.AceType == ACCESS_ALLOWED_ACE_TYPE, "Unexpected ACE type %#x\n", ace->Header.AceType);
    ok(EqualSid(&ace->SidStart, psid), "Expected access allowed ACE\n");
    ok(ace->Header.AceFlags == NO_PROPAGATE_INHERIT_ACE,
       "Expected NO_PROPAGATE_INHERIT_ACE as flags, got %x\n", ace->Header.AceFlags);

    free(sd2);

    /* Duplicate token without security attributes.
     * Tokens do not inherit the security descriptor in DuplicateToken. */
    ret = DuplicateTokenEx(token2, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenImpersonation, &token3);
    ok(ret, "DuplicateTokenEx failed with error %lu\n", GetLastError());

    ret = GetKernelObjectSecurity(token3, DACL_SECURITY_INFORMATION, NULL, 0, &size);
    ok(!ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER,
       "Unexpected GetKernelObjectSecurity return value %d, error %lu\n", ret, GetLastError());

    sd2 = malloc(size);
    ret = GetKernelObjectSecurity(token3, DACL_SECURITY_INFORMATION, sd2, size, &size);
    ok(ret, "GetKernelObjectSecurity failed with error %lu\n", GetLastError());

    acl2 = (void *)0xdeadbeef;
    present = FALSE;
    defaulted = TRUE;
    ret = GetSecurityDescriptorDacl(sd2, &present, &acl2, &defaulted);
    ok(ret, "GetSecurityDescriptorDacl failed with error %lu\n", GetLastError());
    ok(present, "DACL not present\n");

    ok(acl2 != (void *)0xdeadbeef, "DACL not set\n");
    ok(!defaulted, "DACL defaulted\n");

    index = 0;
    found = FALSE;
    while (GetAce(acl2, index++, (void **)&ace))
    {
        if (ace->Header.AceType == ACCESS_ALLOWED_ACE_TYPE && EqualSid(&ace->SidStart, psid))
            found = TRUE;
    }
    ok(!found, "Access allowed ACE was inherited\n");

    free(sd2);

    /* When creating a child process, the process does inherit the token of
     * the parent but not the DACL of the token */
    ret = GetKernelObjectSecurity(token, DACL_SECURITY_INFORMATION, NULL, 0, &size);
    ok(!ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER,
       "Unexpected GetKernelObjectSecurity return value %d, error %lu\n", ret, GetLastError());

    sd2 = malloc(size);
    ret = GetKernelObjectSecurity(token, DACL_SECURITY_INFORMATION, sd2, size, &size);
    ok(ret, "GetKernelObjectSecurity failed with error %lu\n", GetLastError());

    acl2 = (void *)0xdeadbeef;
    present = FALSE;
    defaulted = TRUE;
    ret = GetSecurityDescriptorDacl(sd2, &present, &acl2, &defaulted);
    ok(ret, "GetSecurityDescriptorDacl failed with error %lu\n", GetLastError());
    ok(present, "DACL not present\n");
    ok(acl2 != (void *)0xdeadbeef, "DACL not set\n");
    ok(!defaulted, "DACL defaulted\n");

    exp_access.grfAccessPermissions = GENERIC_ALL;
    exp_access.grfAccessMode = GRANT_ACCESS;
    exp_access.grfInheritance = NO_PROPAGATE_INHERIT_ACE;
    exp_access.Trustee.pMultipleTrustee = NULL;
    exp_access.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    exp_access.Trustee.MultipleTrusteeOperation = NO_MULTIPLE_TRUSTEE;
    exp_access.Trustee.TrusteeType = TRUSTEE_IS_WELL_KNOWN_GROUP;
    exp_access.Trustee.ptstrName = (void*)psid;

    retd = SetEntriesInAclW(1, &exp_access, acl2, &acl_child);
    ok(retd == ERROR_SUCCESS, "Expected ERROR_SUCCESS, got %lu\n", retd);

    memset(sd, 0, sizeof(buffer_sd));
    ret = InitializeSecurityDescriptor(sd, SECURITY_DESCRIPTOR_REVISION);
    ok(ret, "InitializeSecurityDescriptor failed with error %lu\n", GetLastError());

    ret = SetSecurityDescriptorDacl(sd, TRUE, acl_child, FALSE);
    ok(ret, "SetSecurityDescriptorDacl failed with error %lu\n", GetLastError());

    ret = SetKernelObjectSecurity(token, DACL_SECURITY_INFORMATION, sd);
    ok(ret, "SetKernelObjectSecurity failed with error %lu\n", GetLastError());

    /* The security label is also not inherited */
    if (pAddMandatoryAce)
    {
        ret = InitializeAcl(acl, 256, ACL_REVISION);
        ok(ret, "InitializeAcl failed with error %lu\n", GetLastError());

        ret = pAddMandatoryAce(acl, ACL_REVISION, 0, SYSTEM_MANDATORY_LABEL_NO_WRITE_UP, &low_level);
        ok(ret, "AddMandatoryAce failed with error %lu\n", GetLastError());

        memset(sd, 0, sizeof(buffer_sd));
        ret = InitializeSecurityDescriptor(sd, SECURITY_DESCRIPTOR_REVISION);
        ok(ret, "InitializeSecurityDescriptor failed with error %lu\n", GetLastError());

        ret = SetSecurityDescriptorSacl(sd, TRUE, acl, FALSE);
        ok(ret, "SetSecurityDescriptorSacl failed with error %lu\n", GetLastError());

        ret = SetKernelObjectSecurity(token, LABEL_SECURITY_INFORMATION, sd);
        ok(ret, "SetKernelObjectSecurity failed with error %lu\n", GetLastError());
    }
    else
        win_skip("SYSTEM_MANDATORY_LABEL not supported\n");

    /* Start child process with our modified token */
    memset(&startup, 0, sizeof(startup));
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESHOWWINDOW;
    startup.wShowWindow = SW_SHOWNORMAL;

    sprintf(buffer, "%s security test_token_sd", myARGV[0]);
    ret = CreateProcessA(NULL, buffer, NULL, NULL, FALSE, 0, NULL, NULL, &startup, &info);
    ok(ret, "CreateProcess failed with error %lu\n", GetLastError());
    wait_child_process(&info);

    LocalFree(acl_child);
    free(sd2);
    LocalFree(psid);

    CloseHandle(token3);
    CloseHandle(token2);
    CloseHandle(token);
}

static void test_child_token_sd(void)
{
    static SID low_level = {SID_REVISION, 1, {SECURITY_MANDATORY_LABEL_AUTHORITY},
                            {SECURITY_MANDATORY_LOW_RID}};
    SYSTEM_MANDATORY_LABEL_ACE *ace_label;
    BOOL ret, present, defaulted;
    ACCESS_ALLOWED_ACE *acc_ace;
    SECURITY_DESCRIPTOR *sd;
    DWORD size, i;
    HANDLE token;
    PSID psid;
    ACL *acl;

    ret = ConvertStringSidToSidA("S-1-5-6", &psid);
    ok(ret, "ConvertStringSidToSidA failed with error %lu\n", GetLastError());

    ret = OpenProcessToken(GetCurrentProcess(), MAXIMUM_ALLOWED, &token);
    ok(ret, "OpenProcessToken failed with error %lu\n", GetLastError());

    ret = GetKernelObjectSecurity(token, DACL_SECURITY_INFORMATION, NULL, 0, &size);
    ok(!ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER,
       "Unexpected GetKernelObjectSecurity return value %d, error %lu\n", ret, GetLastError());

    sd = malloc(size);
    ret = GetKernelObjectSecurity(token, DACL_SECURITY_INFORMATION, sd, size, &size);
    ok(ret, "GetKernelObjectSecurity failed with error %lu\n", GetLastError());

    acl = NULL;
    present = FALSE;
    defaulted = TRUE;
    ret = GetSecurityDescriptorDacl(sd, &present, &acl, &defaulted);
    ok(ret, "GetSecurityDescriptorDacl failed with error %lu\n", GetLastError());
    ok(present, "DACL not present\n");
    ok(acl && acl != (void *)0xdeadbeef, "Got invalid DACL\n");
    ok(!defaulted, "DACL defaulted\n");

    ok(acl->AceCount, "Expected at least one ACE\n");
    for (i = 0; i < acl->AceCount; i++)
    {
        ret = GetAce(acl, i, (void **)&acc_ace);
        ok(ret, "GetAce failed with error %lu\n", GetLastError());
        ok(acc_ace->Header.AceType != ACCESS_ALLOWED_ACE_TYPE || !EqualSid(&acc_ace->SidStart, psid),
           "ACE inherited from the parent\n");
    }

    LocalFree(psid);
    free(sd);

    if (!pAddMandatoryAce)
    {
        win_skip("SYSTEM_MANDATORY_LABEL not supported\n");
        return;
    }

    ret = GetKernelObjectSecurity(token, LABEL_SECURITY_INFORMATION, NULL, 0, &size);
    ok(!ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER,
       "Unexpected GetKernelObjectSecurity return value %d, error %lu\n", ret, GetLastError());

    sd = malloc(size);
    ret = GetKernelObjectSecurity(token, LABEL_SECURITY_INFORMATION, sd, size, &size);
    ok(ret, "GetKernelObjectSecurity failed with error %lu\n", GetLastError());

    acl = NULL;
    present = FALSE;
    defaulted = TRUE;
    ret = GetSecurityDescriptorSacl(sd, &present, &acl, &defaulted);
    ok(ret, "GetSecurityDescriptorSacl failed with error %lu\n", GetLastError());
    ok(present, "SACL not present\n");
    ok(acl && acl != (void *)0xdeadbeef, "Got invalid SACL\n");
    ok(!defaulted, "SACL defaulted\n");
    ok(acl->AceCount == 1, "Expected exactly one ACE\n");
    ret = GetAce(acl, 0, (void **)&ace_label);
    ok(ret, "GetAce failed with error %lu\n", GetLastError());
    ok(ace_label->Header.AceType == SYSTEM_MANDATORY_LABEL_ACE_TYPE,
       "Unexpected ACE type %#x\n", ace_label->Header.AceType);
    ok(!EqualSid(&ace_label->SidStart, &low_level),
       "Low integrity level should not have been inherited\n");

    free(sd);
}

static void test_GetExplicitEntriesFromAclW(void)
{
    SID_IDENTIFIER_AUTHORITY SIDAuthWorld = { SECURITY_WORLD_SID_AUTHORITY };
    SID_IDENTIFIER_AUTHORITY SIDAuthNT = { SECURITY_NT_AUTHORITY };
    PSID everyone_sid = NULL, users_sid = NULL;
    EXPLICIT_ACCESSW access;
    EXPLICIT_ACCESSW *access2;
    PACL new_acl, old_acl = NULL;
    ULONG count;
    DWORD res;

    old_acl = malloc(256);
    res = InitializeAcl(old_acl, 256, ACL_REVISION);
    ok(res, "InitializeAcl failed with error %ld\n", GetLastError());

    res = AllocateAndInitializeSid(&SIDAuthWorld, 1, SECURITY_WORLD_RID, 0, 0, 0, 0, 0, 0, 0, &everyone_sid);
    ok(res, "AllocateAndInitializeSid failed with error %ld\n", GetLastError());

    res = AllocateAndInitializeSid(&SIDAuthNT, 2, SECURITY_BUILTIN_DOMAIN_RID,
                                   DOMAIN_ALIAS_RID_USERS, 0, 0, 0, 0, 0, 0, &users_sid);
    ok(res, "AllocateAndInitializeSid failed with error %ld\n", GetLastError());

    res = AddAccessAllowedAce(old_acl, ACL_REVISION, KEY_READ, users_sid);
    ok(res, "AddAccessAllowedAce failed with error %ld\n", GetLastError());

    access2 = NULL;
    res = GetExplicitEntriesFromAclW(old_acl, &count, &access2);
    ok(res == ERROR_SUCCESS, "GetExplicitEntriesFromAclW failed with error %ld\n", GetLastError());
    ok(count == 1, "Expected count == 1, got %ld\n", count);
    ok(access2[0].grfAccessMode == GRANT_ACCESS, "Expected GRANT_ACCESS, got %d\n", access2[0].grfAccessMode);
    ok(access2[0].grfAccessPermissions == KEY_READ, "Expected KEY_READ, got %ld\n", access2[0].grfAccessPermissions);
    ok(access2[0].Trustee.TrusteeForm == TRUSTEE_IS_SID, "Expected SID trustee, got %d\n", access2[0].Trustee.TrusteeForm);
    ok(access2[0].grfInheritance == NO_INHERITANCE, "Expected NO_INHERITANCE, got %lx\n", access2[0].grfInheritance);
    ok(EqualSid(access2[0].Trustee.ptstrName, users_sid), "Expected equal SIDs\n");
    LocalFree(access2);

    access.Trustee.MultipleTrusteeOperation = NO_MULTIPLE_TRUSTEE;
    access.Trustee.pMultipleTrustee = NULL;

    access.grfAccessPermissions = KEY_WRITE;
    access.grfAccessMode = GRANT_ACCESS;
    access.grfInheritance = NO_INHERITANCE;
    access.Trustee.TrusteeType = TRUSTEE_IS_WELL_KNOWN_GROUP;
    access.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    access.Trustee.ptstrName = everyone_sid;
    res = SetEntriesInAclW(1, &access, old_acl, &new_acl);
    ok(res == ERROR_SUCCESS, "SetEntriesInAclW failed: %lu\n", res);
    ok(new_acl != NULL, "returned acl was NULL\n");

    access2 = NULL;
    res = GetExplicitEntriesFromAclW(new_acl, &count, &access2);
    ok(res == ERROR_SUCCESS, "GetExplicitEntriesFromAclW failed with error %ld\n", GetLastError());
    ok(count == 2, "Expected count == 2, got %ld\n", count);
    ok(access2[0].grfAccessMode == GRANT_ACCESS, "Expected GRANT_ACCESS, got %d\n", access2[0].grfAccessMode);
    ok(access2[0].grfAccessPermissions == KEY_WRITE, "Expected KEY_WRITE, got %ld\n", access2[0].grfAccessPermissions);
    ok(access2[0].Trustee.TrusteeType == TRUSTEE_IS_UNKNOWN,
       "Expected TRUSTEE_IS_UNKNOWN trustee type, got %d\n", access2[0].Trustee.TrusteeType);
    ok(access2[0].Trustee.TrusteeForm == TRUSTEE_IS_SID, "Expected SID trustee, got %d\n", access2[0].Trustee.TrusteeForm);
    ok(access2[0].grfInheritance == NO_INHERITANCE, "Expected NO_INHERITANCE, got %lx\n", access2[0].grfInheritance);
    ok(EqualSid(access2[0].Trustee.ptstrName, everyone_sid), "Expected equal SIDs\n");
    LocalFree(access2);
    LocalFree(new_acl);

    access.Trustee.TrusteeType = TRUSTEE_IS_UNKNOWN;
    res = SetEntriesInAclW(1, &access, old_acl, &new_acl);
    ok(res == ERROR_SUCCESS, "SetEntriesInAclW failed: %lu\n", res);
    ok(new_acl != NULL, "returned acl was NULL\n");

    access2 = NULL;
    res = GetExplicitEntriesFromAclW(new_acl, &count, &access2);
    ok(res == ERROR_SUCCESS, "GetExplicitEntriesFromAclW failed with error %ld\n", GetLastError());
    ok(count == 2, "Expected count == 2, got %ld\n", count);
    ok(access2[0].grfAccessMode == GRANT_ACCESS, "Expected GRANT_ACCESS, got %d\n", access2[0].grfAccessMode);
    ok(access2[0].grfAccessPermissions == KEY_WRITE, "Expected KEY_WRITE, got %ld\n", access2[0].grfAccessPermissions);
    ok(access2[0].Trustee.TrusteeType == TRUSTEE_IS_UNKNOWN,
       "Expected TRUSTEE_IS_UNKNOWN trustee type, got %d\n", access2[0].Trustee.TrusteeType);
    ok(access2[0].Trustee.TrusteeForm == TRUSTEE_IS_SID, "Expected SID trustee, got %d\n", access2[0].Trustee.TrusteeForm);
    ok(access2[0].grfInheritance == NO_INHERITANCE, "Expected NO_INHERITANCE, got %lx\n", access2[0].grfInheritance);
    ok(EqualSid(access2[0].Trustee.ptstrName, everyone_sid), "Expected equal SIDs\n");
    LocalFree(access2);
    LocalFree(new_acl);

    access.Trustee.TrusteeForm = TRUSTEE_IS_NAME;
    access.Trustee.ptstrName = (WCHAR *)L"CURRENT_USER";
    res = SetEntriesInAclW(1, &access, old_acl, &new_acl);
    ok(res == ERROR_SUCCESS, "SetEntriesInAclW failed: %lu\n", res);
    ok(new_acl != NULL, "returned acl was NULL\n");

    access2 = NULL;
    res = GetExplicitEntriesFromAclW(new_acl, &count, &access2);
    ok(res == ERROR_SUCCESS, "GetExplicitEntriesFromAclW failed with error %ld\n", GetLastError());
    ok(count == 2, "Expected count == 2, got %ld\n", count);
    ok(access2[0].grfAccessMode == GRANT_ACCESS, "Expected GRANT_ACCESS, got %d\n", access2[0].grfAccessMode);
    ok(access2[0].grfAccessPermissions == KEY_WRITE, "Expected KEY_WRITE, got %ld\n", access2[0].grfAccessPermissions);
    ok(access2[0].Trustee.TrusteeType == TRUSTEE_IS_UNKNOWN,
       "Expected TRUSTEE_IS_UNKNOWN trustee type, got %d\n", access2[0].Trustee.TrusteeType);
    ok(access2[0].Trustee.TrusteeForm == TRUSTEE_IS_SID, "Expected SID trustee, got %d\n", access2[0].Trustee.TrusteeForm);
    ok(access2[0].grfInheritance == NO_INHERITANCE, "Expected NO_INHERITANCE, got %lx\n", access2[0].grfInheritance);
    LocalFree(access2);
    LocalFree(new_acl);

    access.grfAccessMode = REVOKE_ACCESS;
    access.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    access.Trustee.ptstrName = users_sid;
    res = SetEntriesInAclW(1, &access, old_acl, &new_acl);
    ok(res == ERROR_SUCCESS, "SetEntriesInAclW failed: %lu\n", res);
    ok(new_acl != NULL, "returned acl was NULL\n");

    access2 = (void *)0xdeadbeef;
    res = GetExplicitEntriesFromAclW(new_acl, &count, &access2);
    ok(res == ERROR_SUCCESS, "GetExplicitEntriesFromAclW failed with error %ld\n", GetLastError());
    ok(count == 0, "Expected count == 0, got %ld\n", count);
    ok(access2 == NULL, "access2 was not NULL\n");
    LocalFree(new_acl);

    /* Make the ACL both Allow and Deny Everyone. */
    res = AddAccessAllowedAce(old_acl, ACL_REVISION, KEY_READ, everyone_sid);
    ok(res, "AddAccessAllowedAce failed with error %ld\n", GetLastError());
    res = AddAccessDeniedAce(old_acl, ACL_REVISION, KEY_WRITE, everyone_sid);
    ok(res, "AddAccessDeniedAce failed with error %ld\n", GetLastError());
    /* Revoke Everyone. */
    access.Trustee.ptstrName = everyone_sid;
    access.Trustee.TrusteeType = TRUSTEE_IS_WELL_KNOWN_GROUP;
    access.grfAccessPermissions = 0;
    new_acl = NULL;
    res = SetEntriesInAclW(1, &access, old_acl, &new_acl);
    ok(res == ERROR_SUCCESS, "SetEntriesInAclW failed: %lu\n", res);
    ok(new_acl != NULL, "returned acl was NULL\n");
    /* Deny Everyone should remain (along with Grant Users from earlier). */
    access2 = NULL;
    res = GetExplicitEntriesFromAclW(new_acl, &count, &access2);
    ok(res == ERROR_SUCCESS, "GetExplicitEntriesFromAclW failed with error %ld\n", GetLastError());
    ok(count == 2, "Expected count == 2, got %ld\n", count);
    ok(access2[0].grfAccessMode == GRANT_ACCESS, "Expected GRANT_ACCESS, got %d\n", access2[0].grfAccessMode);
    ok(access2[0].grfAccessPermissions == KEY_READ , "Expected KEY_READ, got %ld\n", access2[0].grfAccessPermissions);
    ok(EqualSid(access2[0].Trustee.ptstrName, users_sid), "Expected equal SIDs\n");
    ok(access2[1].grfAccessMode == DENY_ACCESS, "Expected DENY_ACCESS, got %d\n", access2[1].grfAccessMode);
    ok(access2[1].grfAccessPermissions == KEY_WRITE, "Expected KEY_WRITE, got %ld\n", access2[1].grfAccessPermissions);
    ok(EqualSid(access2[1].Trustee.ptstrName, everyone_sid), "Expected equal SIDs\n");
    LocalFree(access2);

    FreeSid(users_sid);
    FreeSid(everyone_sid);
    free(old_acl);
}

static void test_BuildSecurityDescriptorW(void)
{
    SECURITY_DESCRIPTOR old_sd, *new_sd, *rel_sd;
    ULONG new_sd_size;
    DWORD buf_size;
    char buf[1024];
    BOOL success;
    DWORD ret;

    InitializeSecurityDescriptor(&old_sd, SECURITY_DESCRIPTOR_REVISION);

    buf_size = sizeof(buf);
    rel_sd = (SECURITY_DESCRIPTOR *)buf;
    success = MakeSelfRelativeSD(&old_sd, rel_sd, &buf_size);
    ok(success, "MakeSelfRelativeSD failed with %lu\n", GetLastError());

    new_sd = NULL;
    new_sd_size = 0;
    ret = BuildSecurityDescriptorW(NULL, NULL, 0, NULL, 0, NULL, NULL, &new_sd_size, (void **)&new_sd);
    ok(ret == ERROR_SUCCESS, "BuildSecurityDescriptor failed with %lu\n", ret);
    ok(new_sd != NULL, "expected new_sd != NULL\n");
    LocalFree(new_sd);

    new_sd = (void *)0xdeadbeef;
    ret = BuildSecurityDescriptorW(NULL, NULL, 0, NULL, 0, NULL, &old_sd, &new_sd_size, (void **)&new_sd);
    ok(ret == ERROR_INVALID_SECURITY_DESCR, "expected ERROR_INVALID_SECURITY_DESCR, got %lu\n", ret);
    ok(new_sd == (void *)0xdeadbeef, "expected new_sd == 0xdeadbeef, got %p\n", new_sd);

    new_sd = NULL;
    new_sd_size = 0;
    ret = BuildSecurityDescriptorW(NULL, NULL, 0, NULL, 0, NULL, rel_sd, &new_sd_size, (void **)&new_sd);
    ok(ret == ERROR_SUCCESS, "BuildSecurityDescriptor failed with %lu\n", ret);
    ok(new_sd != NULL, "expected new_sd != NULL\n");
    LocalFree(new_sd);
}

static void test_EqualDomainSid(void)
{
    SID_IDENTIFIER_AUTHORITY ident = { SECURITY_NT_AUTHORITY };
    char sid_buffer[SECURITY_MAX_SID_SIZE], sid_buffer2[SECURITY_MAX_SID_SIZE];
    PSID domainsid, sid = sid_buffer, sid2 = sid_buffer2;
    DWORD size;
    BOOL ret, equal;
    unsigned int i;

    ret = AllocateAndInitializeSid(&ident, 6, SECURITY_NT_NON_UNIQUE, 12, 23, 34, 45, 56, 0, 0, &domainsid);
    ok(ret, "AllocateAndInitializeSid error %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    ret = EqualDomainSid(NULL, NULL, NULL);
    ok(!ret, "got %d\n", ret);
    ok(GetLastError() == ERROR_INVALID_SID, "got %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    ret = EqualDomainSid(domainsid, domainsid, NULL);
    ok(!ret, "got %d\n", ret);
    ok(GetLastError() == ERROR_INVALID_PARAMETER, "got %lu\n", GetLastError());

    for (i = 0; i < ARRAY_SIZE(well_known_sid_values); i++)
    {
        SID *pisid = sid;

        size = sizeof(sid_buffer);
        if (!CreateWellKnownSid(i, NULL, sid, &size))
        {
            trace("Well known SID %u not supported\n", i);
            continue;
        }

        equal = 0xdeadbeef;
        SetLastError(0xdeadbeef);
        ret = EqualDomainSid(sid, domainsid, &equal);
        if (pisid->SubAuthority[0] != SECURITY_BUILTIN_DOMAIN_RID)
        {
            ok(!ret, "%u: got %d\n", i, ret);
            ok(GetLastError() == ERROR_NON_DOMAIN_SID, "%u: got %lu\n", i, GetLastError());
            ok(equal == 0xdeadbeef, "%u: got %d\n", i, equal);
            continue;
        }

        ok(ret, "%u: got %d\n", i, ret);
        ok(GetLastError() == 0, "%u: got %lu\n", i, GetLastError());
        ok(equal == 0, "%u: got %d\n", i, equal);

        size = sizeof(sid_buffer2);
        ret = CreateWellKnownSid(i, well_known_sid_values[i].without_domain ? NULL : domainsid, sid2, &size);
        ok(ret, "%u: CreateWellKnownSid error %lu\n", i, GetLastError());

        equal = 0xdeadbeef;
        SetLastError(0xdeadbeef);
        ret = EqualDomainSid(sid, sid2, &equal);
        ok(ret, "%u: got %d\n", i, ret);
        ok(GetLastError() == 0, "%u: got %lu\n", i, GetLastError());
        ok(equal == 1, "%u: got %d\n", i, equal);
    }

    FreeSid(domainsid);
}

static DWORD WINAPI duplicate_handle_access_thread(void *arg)
{
    HANDLE event = arg, event2;
    BOOL ret;

    event2 = OpenEventA(SYNCHRONIZE, FALSE, "test_dup");
    ok(!!event2, "got error %lu\n", GetLastError());
    CloseHandle(event2);

    event2 = OpenEventA(EVENT_MODIFY_STATE, FALSE, "test_dup");
    ok(!!event2, "got error %lu\n", GetLastError());
    CloseHandle(event2);

    ret = DuplicateHandle(GetCurrentProcess(), event, GetCurrentProcess(),
            &event2, EVENT_MODIFY_STATE, FALSE, 0);
    ok(ret, "got error %lu\n", GetLastError());
    CloseHandle(event2);

    return 0;
}

static void test_duplicate_handle_access(void)
{
    char acl_buffer[200], everyone_sid_buffer[100], local_sid_buffer[100], cmdline[300];
    HANDLE token, restricted, impersonation, all_event, sync_event, event2, thread;
    SECURITY_ATTRIBUTES sa = {.nLength = sizeof(sa)};
    SID *everyone_sid = (SID *)everyone_sid_buffer;
    SID *local_sid = (SID *)local_sid_buffer;
    ACL *acl = (ACL *)acl_buffer;
    SID_AND_ATTRIBUTES sid_attr;
    SECURITY_DESCRIPTOR sd;
    PROCESS_INFORMATION pi;
    STARTUPINFOA si = {0};
    DWORD size;
    BOOL ret;

    /* DuplicateHandle() validates access against the calling thread's token and
     * the target process's token. It does *not* validate access against the
     * calling process's token, even if the calling thread is not impersonating.
     */

    ret = OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY, &token);
    ok(ret, "got error %lu\n", GetLastError());

    size = sizeof(everyone_sid_buffer);
    ret = CreateWellKnownSid(WinWorldSid, NULL, everyone_sid, &size);
    ok(ret, "got error %lu\n", GetLastError());
    size = sizeof(local_sid_buffer);
    ret = CreateWellKnownSid(WinLocalSid, NULL, local_sid, &size);
    ok(ret, "got error %lu\n", GetLastError());

    InitializeAcl(acl, sizeof(acl_buffer), ACL_REVISION);
    ret = AddAccessAllowedAce(acl, ACL_REVISION, SYNCHRONIZE, everyone_sid);
    ok(ret, "got error %lu\n", GetLastError());
    InitializeSecurityDescriptor(&sd, SECURITY_DESCRIPTOR_REVISION);
    ret = AddAccessAllowedAce(acl, ACL_REVISION, EVENT_MODIFY_STATE, local_sid);
    ok(ret, "got error %lu\n", GetLastError());
    InitializeSecurityDescriptor(&sd, SECURITY_DESCRIPTOR_REVISION);
    ret = SetSecurityDescriptorDacl(&sd, TRUE, acl, FALSE);
    ok(ret, "got error %lu\n", GetLastError());
    sa.lpSecurityDescriptor = &sd;

    sid_attr.Sid = local_sid;
    sid_attr.Attributes = 0;
    ret = CreateRestrictedToken(token, 0, 1, &sid_attr, 0, NULL, 0, NULL, &restricted);
    ok(ret, "got error %lu\n", GetLastError());
    ret = DuplicateTokenEx(restricted, TOKEN_IMPERSONATE, NULL,
            SecurityImpersonation, TokenImpersonation, &impersonation);
    ok(ret, "got error %lu\n", GetLastError());

    all_event = CreateEventA(&sa, TRUE, TRUE, "test_dup");
    ok(!!all_event, "got error %lu\n", GetLastError());
    sync_event = OpenEventA(SYNCHRONIZE, FALSE, "test_dup");
    ok(!!sync_event, "got error %lu\n", GetLastError());

    event2 = OpenEventA(SYNCHRONIZE, FALSE, "test_dup");
    ok(!!event2, "got error %lu\n", GetLastError());
    CloseHandle(event2);

    event2 = OpenEventA(EVENT_MODIFY_STATE, FALSE, "test_dup");
    ok(!!event2, "got error %lu\n", GetLastError());
    CloseHandle(event2);

    ret = DuplicateHandle(GetCurrentProcess(), all_event, GetCurrentProcess(), &event2, EVENT_MODIFY_STATE, FALSE, 0);
    ok(ret, "got error %lu\n", GetLastError());
    CloseHandle(event2);

    ret = DuplicateHandle(GetCurrentProcess(), sync_event, GetCurrentProcess(), &event2, EVENT_MODIFY_STATE, FALSE, 0);
    ok(ret, "got error %lu\n", GetLastError());
    CloseHandle(event2);

    ret = SetThreadToken(NULL, impersonation);
    ok(ret, "got error %lu\n", GetLastError());

    thread = CreateThread(NULL, 0, duplicate_handle_access_thread, sync_event, 0, NULL);
    ret = WaitForSingleObject(thread, 1000);
    ok(!ret, "wait failed\n");

    event2 = OpenEventA(SYNCHRONIZE, FALSE, "test_dup");
    ok(!!event2, "got error %lu\n", GetLastError());
    CloseHandle(event2);

    SetLastError(0xdeadbeef);
    event2 = OpenEventA(EVENT_MODIFY_STATE, FALSE, "test_dup");
    ok(!event2, "expected failure\n");
    ok(GetLastError() == ERROR_ACCESS_DENIED, "got error %lu\n", GetLastError());

    ret = DuplicateHandle(GetCurrentProcess(), all_event, GetCurrentProcess(), &event2, EVENT_MODIFY_STATE, FALSE, 0);
    ok(ret, "got error %lu\n", GetLastError());
    CloseHandle(event2);

    SetLastError(0xdeadbeef);
    ret = DuplicateHandle(GetCurrentProcess(), sync_event, GetCurrentProcess(), &event2, EVENT_MODIFY_STATE, FALSE, 0);
    ok(!ret, "expected failure\n");
    ok(GetLastError() == ERROR_ACCESS_DENIED, "got error %lu\n", GetLastError());

    ret = RevertToSelf();
    ok(ret, "got error %lu\n", GetLastError());

    sprintf(cmdline, "%s security duplicate %Iu %lu %Iu", myARGV[0],
            (ULONG_PTR)sync_event, GetCurrentProcessId(), (ULONG_PTR)impersonation );
    ret = CreateProcessAsUserA(restricted, NULL, cmdline, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi);
    ok(ret, "got error %lu\n", GetLastError());

    ret = DuplicateHandle(GetCurrentProcess(), all_event, pi.hProcess, &event2, EVENT_MODIFY_STATE, FALSE, 0);
    ok(ret, "got error %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    ret = DuplicateHandle(GetCurrentProcess(), sync_event, pi.hProcess, &event2, EVENT_MODIFY_STATE, FALSE, 0);
    ok(!ret, "expected failure\n");
    ok(GetLastError() == ERROR_ACCESS_DENIED, "got error %lu\n", GetLastError());

    ret = WaitForSingleObject(pi.hProcess, 1000);
    ok(!ret, "wait failed\n");

    CloseHandle(impersonation);
    CloseHandle(restricted);
    CloseHandle(token);
    CloseHandle(sync_event);
    CloseHandle(all_event);
}

static void test_duplicate_handle_access_child(void)
{
    HANDLE event, event2, process, token;
    BOOL ret;

    event = (HANDLE)(ULONG_PTR)_atoi64(myARGV[3]);
    process = OpenProcess(PROCESS_DUP_HANDLE, FALSE, atoi(myARGV[4]));
    ok(!!process, "failed to open process, error %lu\n", GetLastError());

    event2 = OpenEventA(SYNCHRONIZE, FALSE, "test_dup");
    ok(!!event2, "got error %lu\n", GetLastError());
    CloseHandle(event2);

    SetLastError(0xdeadbeef);
    event2 = OpenEventA(EVENT_MODIFY_STATE, FALSE, "test_dup");
    ok(!event2, "expected failure\n");
    ok(GetLastError() == ERROR_ACCESS_DENIED, "got error %lu\n", GetLastError());

    ret = DuplicateHandle(process, event, process, &event2, EVENT_MODIFY_STATE, FALSE, 0);
    ok(ret, "got error %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    ret = DuplicateHandle(process, event, GetCurrentProcess(), &event2, EVENT_MODIFY_STATE, FALSE, 0);
    ok(!ret, "expected failure\n");
    ok(GetLastError() == ERROR_ACCESS_DENIED, "got error %lu\n", GetLastError());

    ret = DuplicateHandle(process, (HANDLE)(ULONG_PTR)_atoi64(myARGV[5]),
            GetCurrentProcess(), &token, 0, FALSE, DUPLICATE_SAME_ACCESS);
    ok(ret, "failed to retrieve token, error %lu\n", GetLastError());
    ret = SetThreadToken(NULL, token);
    ok(ret, "failed to set thread token, error %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    ret = DuplicateHandle(process, event, process, &event2, EVENT_MODIFY_STATE, FALSE, 0);
    ok(!ret, "expected failure\n");
    ok(GetLastError() == ERROR_ACCESS_DENIED, "got error %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    ret = DuplicateHandle(process, event, GetCurrentProcess(), &event2, EVENT_MODIFY_STATE, FALSE, 0);
    ok(!ret, "expected failure\n");
    ok(GetLastError() == ERROR_ACCESS_DENIED, "got error %lu\n", GetLastError());

    ret = RevertToSelf();
    ok(ret, "failed to revert, error %lu\n", GetLastError());
    CloseHandle(token);
    CloseHandle(process);
}

#define join_process(a) join_process_(__LINE__, a)
static void join_process_(int line, const PROCESS_INFORMATION *pi)
{
    DWORD ret = WaitForSingleObject(pi->hProcess, 1000);
    ok_(__FILE__, line)(!ret, "wait failed\n");
    CloseHandle(pi->hProcess);
    CloseHandle(pi->hThread);
}

static void test_create_process_token(void)
{
    char cmdline[300], acl_buffer[200], sid_buffer[100];
    SECURITY_ATTRIBUTES sa = {.nLength = sizeof(sa)};
    ACL *acl = (ACL *)acl_buffer;
    SID *sid = (SID *)sid_buffer;
    SID_AND_ATTRIBUTES sid_attr;
    HANDLE event, token, token2;
    PROCESS_INFORMATION pi;
    SECURITY_DESCRIPTOR sd;
    STARTUPINFOA si = {0};
    DWORD size;
    BOOL ret;

    size = sizeof(sid_buffer);
    ret = CreateWellKnownSid(WinLocalSid, NULL, sid, &size);
    ok(ret, "got error %lu\n", GetLastError());
    ret = InitializeAcl(acl, sizeof(acl_buffer), ACL_REVISION);
    ok(ret, "got error %lu\n", GetLastError());
    ret = AddAccessAllowedAce(acl, ACL_REVISION, EVENT_MODIFY_STATE, sid);
    ok(ret, "got error %lu\n", GetLastError());
    InitializeSecurityDescriptor(&sd, SECURITY_DESCRIPTOR_REVISION);
    ret = SetSecurityDescriptorDacl(&sd, TRUE, acl, FALSE);
    ok(ret, "got error %lu\n", GetLastError());
    sa.lpSecurityDescriptor = &sd;
    event = CreateEventA(&sa, TRUE, TRUE, "test_event");
    ok(!!event, "got error %lu\n", GetLastError());

    sprintf(cmdline, "%s security restricted 0", myARGV[0]);

    ret = CreateProcessAsUserA(NULL, NULL, cmdline, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi);
    ok(ret, "got error %lu\n", GetLastError());
    join_process(&pi);

    ret = CreateProcessAsUserA(GetCurrentProcessToken(), NULL, cmdline, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi);
    todo_wine ok(!ret, "expected failure\n");
    todo_wine ok(GetLastError() == ERROR_INVALID_HANDLE, "got error %lu\n", GetLastError());
    if (ret) join_process(&pi);

    ret = OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY, &token);
    ok(ret, "got error %lu\n", GetLastError());
    ret = CreateProcessAsUserA(token, NULL, cmdline, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi);
    ok(ret || broken(GetLastError() == ERROR_ACCESS_DENIED) /* < 7 */, "got error %lu\n", GetLastError());
    if (ret) join_process(&pi);
    CloseHandle(token);

    ret = OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token);
    ok(ret, "got error %lu\n", GetLastError());
    ret = CreateProcessAsUserA(token, NULL, cmdline, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi);
    ok(!ret, "expected failure\n");
    ok(GetLastError() == ERROR_ACCESS_DENIED, "got error %lu\n", GetLastError());
    CloseHandle(token);

    ret = OpenProcessToken(GetCurrentProcess(), TOKEN_ASSIGN_PRIMARY, &token);
    ok(ret, "got error %lu\n", GetLastError());
    ret = CreateProcessAsUserA(token, NULL, cmdline, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi);
    ok(!ret, "expected failure\n");
    ok(GetLastError() == ERROR_ACCESS_DENIED, "got error %lu\n", GetLastError());
    CloseHandle(token);

    ret = OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY | TOKEN_DUPLICATE, &token);
    ok(ret, "got error %lu\n", GetLastError());

    ret = DuplicateTokenEx(token, TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY, NULL,
            SecurityImpersonation, TokenImpersonation, &token2);
    ok(ret, "got error %lu\n", GetLastError());
    ret = CreateProcessAsUserA(token2, NULL, cmdline, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi);
    ok(ret || broken(GetLastError() == ERROR_BAD_TOKEN_TYPE) /* < 7 */, "got error %lu\n", GetLastError());
    if (ret) join_process(&pi);
    CloseHandle(token2);

    sprintf(cmdline, "%s security restricted 1", myARGV[0]);
    sid_attr.Sid = sid;
    sid_attr.Attributes = 0;
    ret = CreateRestrictedToken(token, 0, 1, &sid_attr, 0, NULL, 0, NULL, &token2);
    ok(ret, "got error %lu\n", GetLastError());
    ret = CreateProcessAsUserA(token2, NULL, cmdline, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi);
    ok(ret, "got error %lu\n", GetLastError());
    join_process(&pi);
    CloseHandle(token2);

    CloseHandle(token);

    CloseHandle(event);
}

static void test_create_process_token_child(void)
{
    HANDLE event;

    SetLastError(0xdeadbeef);
    event = OpenEventA(EVENT_MODIFY_STATE, FALSE, "test_event");
    if (!atoi(myARGV[3]))
    {
        ok(!!event, "got error %lu\n", GetLastError());
        CloseHandle(event);
    }
    else
    {
        ok(!event, "expected failure\n");
        ok(GetLastError() == ERROR_ACCESS_DENIED, "got error %lu\n", GetLastError());
    }
}

static void test_pseudo_handle_security(void)
{
    char buffer[200];
    PSECURITY_DESCRIPTOR sd = buffer, sd_ptr;
    unsigned int i;
    DWORD size;
    BOOL ret;

    static const HKEY keys[] =
    {
        HKEY_CLASSES_ROOT,
        HKEY_CURRENT_USER,
        HKEY_LOCAL_MACHINE,
        HKEY_USERS,
        HKEY_PERFORMANCE_DATA,
        HKEY_CURRENT_CONFIG,
        HKEY_DYN_DATA,
    };

    ret = GetKernelObjectSecurity(GetCurrentProcess(), OWNER_SECURITY_INFORMATION, &sd, sizeof(buffer), &size);
    ok(ret, "got error %lu\n", GetLastError());

    ret = GetKernelObjectSecurity(GetCurrentThread(), OWNER_SECURITY_INFORMATION, &sd, sizeof(buffer), &size);
    ok(ret, "got error %lu\n", GetLastError());

    for (i = 0; i < ARRAY_SIZE(keys); ++i)
    {
        SetLastError(0xdeadbeef);
        ret = GetKernelObjectSecurity(keys[i], OWNER_SECURITY_INFORMATION, &sd, sizeof(buffer), &size);
        ok(!ret, "key %p: expected failure\n", keys[i]);
        ok(GetLastError() == ERROR_INVALID_HANDLE, "key %p: got error %lu\n", keys[i], GetLastError());

        ret = GetSecurityInfo(keys[i], SE_REGISTRY_KEY,
                DACL_SECURITY_INFORMATION, NULL, NULL, NULL, NULL, &sd_ptr);
        if (keys[i] == HKEY_PERFORMANCE_DATA)
            ok(ret == ERROR_INVALID_HANDLE, "key %p: got error %u\n", keys[i], ret);
        else if (keys[i] == HKEY_DYN_DATA)
            todo_wine ok(ret == ERROR_CALL_NOT_IMPLEMENTED || broken(ret == ERROR_INVALID_HANDLE) /* <7 */,
                    "key %p: got error %u\n", keys[i], ret);
        else
            ok(!ret, "key %p: got error %u\n", keys[i], ret);
        if (!ret) LocalFree(sd_ptr);

        ret = GetSecurityInfo(keys[i], SE_KERNEL_OBJECT,
                DACL_SECURITY_INFORMATION, NULL, NULL, NULL, NULL, &sd_ptr);
        ok(ret == ERROR_INVALID_HANDLE, "key %p: got error %u\n", keys[i], ret);
    }
}

static const LUID_AND_ATTRIBUTES *find_privilege(const TOKEN_PRIVILEGES *privs, const LUID *luid)
{
    DWORD i;

    for (i = 0; i < privs->PrivilegeCount; ++i)
    {
        if (!memcmp(luid, &privs->Privileges[i].Luid, sizeof(LUID)))
            return &privs->Privileges[i];
    }

    return NULL;
}

static void test_duplicate_token(void)
{
    const DWORD orig_access = TOKEN_QUERY | TOKEN_DUPLICATE | TOKEN_ADJUST_DEFAULT | TOKEN_ADJUST_PRIVILEGES;
    char prev_privs_buffer[128], ret_privs_buffer[1024];
    TOKEN_PRIVILEGES *prev_privs = (void *)prev_privs_buffer;
    TOKEN_PRIVILEGES *ret_privs = (void *)ret_privs_buffer;
    const LUID_AND_ATTRIBUTES *priv;
    TOKEN_PRIVILEGES privs;
    SECURITY_QUALITY_OF_SERVICE qos = {.Length = sizeof(qos)};
    OBJECT_ATTRIBUTES attr = {.Length = sizeof(attr)};
    SECURITY_IMPERSONATION_LEVEL level;
    HANDLE token, token2;
    DWORD size;
    BOOL ret;

    ret = OpenProcessToken(GetCurrentProcess(), orig_access, &token);
    ok(ret, "got error %lu\n", GetLastError());

    /* Disable a privilege, to see if that privilege modification is preserved
     * in the duplicated tokens. */
    privs.PrivilegeCount = 1;
    ret = LookupPrivilegeValueA(NULL, "SeChangeNotifyPrivilege", &privs.Privileges[0].Luid);
    ok(ret, "got error %lu\n", GetLastError());
    privs.Privileges[0].Attributes = 0;
    ret = AdjustTokenPrivileges(token, FALSE, &privs, sizeof(prev_privs_buffer), prev_privs, &size);
    ok(ret, "got error %lu\n", GetLastError());

    ret = DuplicateToken(token, SecurityAnonymous, &token2);
    ok(ret, "got error %lu\n", GetLastError());
    TEST_GRANTED_ACCESS(token2, TOKEN_QUERY | TOKEN_IMPERSONATE);
    ret = GetTokenInformation(token2, TokenImpersonationLevel, &level, sizeof(level), &size);
    ok(ret, "got error %lu\n", GetLastError());
    ok(level == SecurityAnonymous, "got impersonation level %#x\n", level);
    ret = GetTokenInformation(token2, TokenPrivileges, ret_privs, sizeof(ret_privs_buffer), &size);
    ok(ret, "got error %lu\n", GetLastError());
    priv = find_privilege(ret_privs, &privs.Privileges[0].Luid);
    ok(!!priv, "Privilege should exist\n");
    todo_wine ok(priv->Attributes == SE_GROUP_MANDATORY, "Got attributes %#lx\n", priv->Attributes);
    CloseHandle(token2);

    ret = DuplicateTokenEx(token, 0, NULL, SecurityAnonymous, TokenPrimary, &token2);
    ok(ret, "got error %lu\n", GetLastError());
    TEST_GRANTED_ACCESS(token2, orig_access);
    ret = GetTokenInformation(token2, TokenImpersonationLevel, &level, sizeof(level), &size);
    ok(!ret, "expected failure\n");
    ok(GetLastError() == ERROR_INVALID_PARAMETER, "Got error %lu.\n", GetLastError());
    ret = GetTokenInformation(token2, TokenPrivileges, ret_privs, sizeof(ret_privs_buffer), &size);
    ok(ret, "got error %lu\n", GetLastError());
    priv = find_privilege(ret_privs, &privs.Privileges[0].Luid);
    ok(!!priv, "Privilege should exist\n");
    todo_wine ok(priv->Attributes == SE_GROUP_MANDATORY, "Got attributes %#lx\n", priv->Attributes);
    CloseHandle(token2);

    ret = DuplicateTokenEx(token, MAXIMUM_ALLOWED, NULL, SecurityAnonymous, TokenPrimary, &token2);
    ok(ret, "got error %lu\n", GetLastError());
    TEST_GRANTED_ACCESS(token2, TOKEN_ALL_ACCESS);
    CloseHandle(token2);

    ret = DuplicateTokenEx(token, TOKEN_QUERY_SOURCE, NULL, SecurityAnonymous, TokenPrimary, &token2);
    ok(ret, "got error %lu\n", GetLastError());
    TEST_GRANTED_ACCESS(token2, TOKEN_QUERY_SOURCE);
    CloseHandle(token2);

    ret = DuplicateTokenEx(token, 0, NULL, SecurityIdentification, TokenImpersonation, &token2);
    ok(ret, "got error %lu\n", GetLastError());
    TEST_GRANTED_ACCESS(token2, orig_access);
    ret = GetTokenInformation(token2, TokenImpersonationLevel, &level, sizeof(level), &size);
    ok(ret, "got error %lu\n", GetLastError());
    ok(level == SecurityIdentification, "got impersonation level %#x\n", level);
    ret = GetTokenInformation(token2, TokenPrivileges, ret_privs, sizeof(ret_privs_buffer), &size);
    ok(ret, "got error %lu\n", GetLastError());
    priv = find_privilege(ret_privs, &privs.Privileges[0].Luid);
    ok(!!priv, "Privilege should exist\n");
    todo_wine ok(priv->Attributes == SE_GROUP_MANDATORY, "Got attributes %#lx\n", priv->Attributes);
    CloseHandle(token2);

    ret = NtDuplicateToken(token, 0, &attr, FALSE, TokenImpersonation, &token2);
    ok(ret == STATUS_SUCCESS, "Got status %#x.\n", ret);
    TEST_GRANTED_ACCESS(token2, orig_access);
    ret = GetTokenInformation(token2, TokenImpersonationLevel, &level, sizeof(level), &size);
    ok(ret, "got error %lu\n", GetLastError());
    ok(level == SecurityAnonymous, "got impersonation level %#x\n", level);
    ret = GetTokenInformation(token2, TokenPrivileges, ret_privs, sizeof(ret_privs_buffer), &size);
    ok(ret, "got error %lu\n", GetLastError());
    priv = find_privilege(ret_privs, &privs.Privileges[0].Luid);
    ok(!!priv, "Privilege should exist\n");
    todo_wine ok(priv->Attributes == SE_GROUP_MANDATORY, "Got attributes %#lx\n", priv->Attributes);
    CloseHandle(token2);

    ret = NtDuplicateToken(token, 0, &attr, TRUE, TokenImpersonation, &token2);
    ok(ret == STATUS_SUCCESS, "Got status %#x.\n", ret);
    TEST_GRANTED_ACCESS(token2, orig_access);
    ret = GetTokenInformation(token2, TokenPrivileges, ret_privs, sizeof(ret_privs_buffer), &size);
    ok(ret, "got error %lu\n", GetLastError());
    priv = find_privilege(ret_privs, &privs.Privileges[0].Luid);
    todo_wine ok(!priv, "Privilege shouldn't exist\n");
    CloseHandle(token2);

    qos.ImpersonationLevel = SecurityIdentification;
    qos.ContextTrackingMode = SECURITY_STATIC_TRACKING;
    qos.EffectiveOnly = FALSE;
    attr.SecurityQualityOfService = &qos;
    ret = NtDuplicateToken(token, 0, &attr, FALSE, TokenImpersonation, &token2);
    ok(ret == STATUS_SUCCESS, "Got status %#x.\n", ret);
    TEST_GRANTED_ACCESS(token2, orig_access);
    ret = GetTokenInformation(token2, TokenImpersonationLevel, &level, sizeof(level), &size);
    ok(ret, "got error %lu\n", GetLastError());
    ok(level == SecurityIdentification, "got impersonation level %#x\n", level);
    CloseHandle(token2);

    privs.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    ret = AdjustTokenPrivileges(token, FALSE, &privs, sizeof(prev_privs_buffer), prev_privs, &size);
    ok(ret, "got error %lu\n", GetLastError());

    CloseHandle(token);
}

static void test_GetKernelObjectSecurity(void)
{
    /* Basic tests for parameter validation. */

    SECURITY_DESCRIPTOR_CONTROL control;
    DWORD size, ret_size, revision;
    BOOL ret, present, defaulted;
    PSECURITY_DESCRIPTOR sd;
    PSID sid;
    ACL *acl;

    SetLastError(0xdeadbeef);
    size = 0xdeadbeef;
    ret = GetKernelObjectSecurity(NULL, OWNER_SECURITY_INFORMATION, NULL, 0, &size);
    ok(!ret, "expected failure\n");
    ok(GetLastError() == ERROR_INVALID_HANDLE, "got error %lu\n", GetLastError());
    ok(size == 0xdeadbeef, "got size %lu\n", size);

    SetLastError(0xdeadbeef);
    ret = GetKernelObjectSecurity(GetCurrentProcess(), OWNER_SECURITY_INFORMATION, NULL, 0, NULL);
    ok(!ret, "expected failure\n");
    ok(GetLastError() == ERROR_NOACCESS, "got error %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    size = 0xdeadbeef;
    ret = GetKernelObjectSecurity(GetCurrentProcess(), OWNER_SECURITY_INFORMATION, NULL, 0, &size);
    ok(!ret, "expected failure\n");
    ok(GetLastError() == ERROR_INSUFFICIENT_BUFFER, "got error %lu\n", GetLastError());
    ok(size > 0 && size != 0xdeadbeef, "got size 0\n");

    sd = malloc(size + 1);

    SetLastError(0xdeadbeef);
    ret = GetKernelObjectSecurity(GetCurrentProcess(), OWNER_SECURITY_INFORMATION, sd, size - 1, &ret_size);
    ok(!ret, "expected failure\n");
    ok(GetLastError() == ERROR_INSUFFICIENT_BUFFER, "got error %lu\n", GetLastError());
    ok(ret_size == size, "expected size %lu, got %lu\n", size, ret_size);

    SetLastError(0xdeadbeef);
    ret = GetKernelObjectSecurity(GetCurrentProcess(), OWNER_SECURITY_INFORMATION, sd, size + 1, &ret_size);
    ok(ret, "expected success\n");
    ok(GetLastError() == 0xdeadbeef, "got error %lu\n", GetLastError());
    ok(ret_size == size, "expected size %lu, got %lu\n", size, ret_size);

    free(sd);

    /* Calling the function with flags not defined succeeds and yields an empty
     * descriptor. */

    SetLastError(0xdeadbeef);
    ret = GetKernelObjectSecurity(GetCurrentProcess(), 0x100000, NULL, 0, &size);
    ok(!ret, "expected failure\n");
    ok(GetLastError() == ERROR_INSUFFICIENT_BUFFER, "got error %lu\n", GetLastError());

    sd = malloc(size);
    SetLastError(0xdeadbeef);
    ret = GetKernelObjectSecurity(GetCurrentProcess(), 0x100000, sd, size, &ret_size);
    ok(ret, "expected success\n");
    ok(GetLastError() == 0xdeadbeef, "got error %lu\n", GetLastError());
    ok(ret_size == size, "expected size %lu, got %lu\n", size, ret_size);

    ret = GetSecurityDescriptorControl(sd, &control, &revision);
    ok(ret, "got error %lu\n", GetLastError());
    todo_wine ok(control == SE_SELF_RELATIVE, "got control %#x\n", control);
    ok(revision == SECURITY_DESCRIPTOR_REVISION1, "got revision %lu\n", revision);

    ret = GetSecurityDescriptorOwner(sd, &sid, &defaulted);
    ok(ret, "got error %lu\n", GetLastError());
    ok(!sid, "expected no owner SID\n");
    ok(!defaulted, "expected owner not defaulted\n");

    ret = GetSecurityDescriptorGroup(sd, &sid, &defaulted);
    ok(ret, "got error %lu\n", GetLastError());
    ok(!sid, "expected no group SID\n");
    ok(!defaulted, "expected group not defaulted\n");

    ret = GetSecurityDescriptorDacl(sd, &present, &acl, &defaulted);
    ok(ret, "got error %lu\n", GetLastError());
    todo_wine ok(!present, "expected no DACL present\n");
    /* the descriptor is defaulted only on Windows >= 7 */

    ret = GetSecurityDescriptorSacl(sd, &present, &acl, &defaulted);
    ok(ret, "got error %lu\n", GetLastError());
    ok(!present, "expected no SACL present\n");
    /* the descriptor is defaulted only on Windows >= 7 */

    free(sd);
}

static void check_different_token(HANDLE token1, HANDLE token2)
{
    TOKEN_STATISTICS stats1, stats2;
    DWORD size;
    BOOL ret;

    ret = GetTokenInformation(token1, TokenStatistics, &stats1, sizeof(stats1), &size);
    ok(ret, "got error %lu\n", GetLastError());
    ret = GetTokenInformation(token2, TokenStatistics, &stats2, sizeof(stats2), &size);
    ok(ret, "got error %lu\n", GetLastError());

    ok(memcmp(&stats1.TokenId, &stats2.TokenId, sizeof(LUID)), "expected different IDs\n");
}

static void test_elevation(void)
{
    TOKEN_LINKED_TOKEN linked, linked2;
    DWORD orig_type, type, size;
    TOKEN_ELEVATION elevation;
    HANDLE token, token2;
    BOOL ret;

    ret = OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | READ_CONTROL | TOKEN_DUPLICATE
            | TOKEN_ASSIGN_PRIMARY | TOKEN_ADJUST_PRIVILEGES | TOKEN_ADJUST_DEFAULT, &token);
    ok(ret, "got error %lu\n", GetLastError());

    ret = GetTokenInformation(token, TokenElevationType, &type, sizeof(type), &size);
    ok(ret, "got error %lu\n", GetLastError());
    orig_type = type;
    ret = GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &size);
    ok(ret, "got error %lu\n", GetLastError());
    ret = GetTokenInformation(token, TokenLinkedToken, &linked, sizeof(linked), &size);
    if (!ret && GetLastError() == ERROR_NO_SUCH_LOGON_SESSION) /* fails on w2008s64 */
    {
        win_skip("Failed to get linked token.\n");
        CloseHandle(token);
        return;
    }
    ok(ret, "got error %lu\n", GetLastError());

    /* The authentication (logon) id must be non-zero and shared by duplicates */
    {
        TOKEN_STATISTICS stats, dup_stats;
        HANDLE dup_token = NULL;

        ret = GetTokenInformation(token, TokenStatistics, &stats, sizeof(stats), &size);
        ok(ret, "got error %lu\n", GetLastError());
        ok(stats.AuthenticationId.LowPart || stats.AuthenticationId.HighPart,
           "expected a non-zero authentication id\n");

        ret = DuplicateTokenEx(token, TOKEN_QUERY, NULL, SecurityImpersonation,
                               TokenImpersonation, &dup_token);
        ok(ret, "got error %lu\n", GetLastError());
        if (ret)
        {
            ret = GetTokenInformation(dup_token, TokenStatistics, &dup_stats, sizeof(dup_stats), &size);
            ok(ret, "got error %lu\n", GetLastError());
            ok(!memcmp(&stats.AuthenticationId, &dup_stats.AuthenticationId, sizeof(LUID)),
               "duplicate has a different authentication id\n");
            CloseHandle(dup_token);
        }

        /* the linked token is deliberately not compared: on native Windows it has its own logon session */
    }

    if (type == TokenElevationTypeDefault)
    {
        ok(elevation.TokenIsElevated == FALSE, "got elevation %#lx\n", elevation.TokenIsElevated);
        ok(!linked.LinkedToken, "expected no linked token\n");
    }
    else if (type == TokenElevationTypeLimited)
    {
        ok(elevation.TokenIsElevated == FALSE, "got elevation %#lx\n", elevation.TokenIsElevated);
        ok(!!linked.LinkedToken, "expected a linked token\n");

        TEST_GRANTED_ACCESS(linked.LinkedToken, TOKEN_ALL_ACCESS);
        ret = GetTokenInformation(linked.LinkedToken, TokenElevationType, &type, sizeof(type), &size);
        ok(ret, "got error %lu\n", GetLastError());
        ok(type == TokenElevationTypeFull, "got type %#lx\n", type);
        ret = GetTokenInformation(linked.LinkedToken, TokenElevation, &elevation, sizeof(elevation), &size);
        ok(ret, "got error %lu\n", GetLastError());
        ok(elevation.TokenIsElevated == TRUE, "got elevation %#lx\n", elevation.TokenIsElevated);
        ret = GetTokenInformation(linked.LinkedToken, TokenType, &type, sizeof(type), &size);
        ok(ret, "got error %lu\n", GetLastError());
        ok(type == TokenImpersonation, "got type %#lx\n", type);
        ret = GetTokenInformation(linked.LinkedToken, TokenImpersonationLevel, &type, sizeof(type), &size);
        ok(ret, "got error %lu\n", GetLastError());
        ok(type == SecurityIdentification, "got impersonation level %#lx\n", type);

        /* Asking for the linked token again gives us a different token. */
        ret = GetTokenInformation(token, TokenLinkedToken, &linked2, sizeof(linked2), &size);
        ok(ret, "got error %lu\n", GetLastError());

        ret = GetTokenInformation(linked2.LinkedToken, TokenElevationType, &type, sizeof(type), &size);
        ok(ret, "got error %lu\n", GetLastError());
        ok(type == TokenElevationTypeFull, "got type %#lx\n", type);
        ret = GetTokenInformation(linked2.LinkedToken, TokenElevation, &elevation, sizeof(elevation), &size);
        ok(ret, "got error %lu\n", GetLastError());
        ok(elevation.TokenIsElevated == TRUE, "got elevation %#lx\n", elevation.TokenIsElevated);

        check_different_token(linked.LinkedToken, linked2.LinkedToken);

        CloseHandle(linked2.LinkedToken);

        /* Asking for the linked token's linked token gives us a new limited token. */
        ret = GetTokenInformation(linked.LinkedToken, TokenLinkedToken, &linked2, sizeof(linked2), &size);
        ok(ret, "got error %lu\n", GetLastError());

        ret = GetTokenInformation(linked2.LinkedToken, TokenElevationType, &type, sizeof(type), &size);
        ok(ret, "got error %lu\n", GetLastError());
        ok(type == TokenElevationTypeLimited, "got type %#lx\n", type);
        ret = GetTokenInformation(linked2.LinkedToken, TokenElevation, &elevation, sizeof(elevation), &size);
        ok(ret, "got error %lu\n", GetLastError());
        ok(elevation.TokenIsElevated == FALSE, "got elevation %#lx\n", elevation.TokenIsElevated);

        check_different_token(token, linked2.LinkedToken);

        CloseHandle(linked2.LinkedToken);

        CloseHandle(linked.LinkedToken);

        type = TokenElevationTypeLimited;
        ret = SetTokenInformation(token, TokenElevationType, &type, sizeof(type));
        ok(!ret, "expected failure\n");
        todo_wine ok(GetLastError() == ERROR_INVALID_PARAMETER, "got error %lu\n", GetLastError());

        elevation.TokenIsElevated = FALSE;
        ret = SetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation));
        ok(!ret, "expected failure\n");
        todo_wine ok(GetLastError() == ERROR_INVALID_PARAMETER, "got error %lu\n", GetLastError());
    }
    else
    {
        ok(elevation.TokenIsElevated == TRUE, "got elevation %#lx\n", elevation.TokenIsElevated);
        ok(!!linked.LinkedToken, "expected a linked token\n");

        TEST_GRANTED_ACCESS(linked.LinkedToken, TOKEN_ALL_ACCESS);
        ret = GetTokenInformation(linked.LinkedToken, TokenElevationType, &type, sizeof(type), &size);
        ok(ret, "got error %lu\n", GetLastError());
        ok(type == TokenElevationTypeLimited, "got type %#lx\n", type);
        ret = GetTokenInformation(linked.LinkedToken, TokenElevation, &elevation, sizeof(elevation), &size);
        ok(ret, "got error %lu\n", GetLastError());
        ok(elevation.TokenIsElevated == FALSE, "got elevation %#lx\n", elevation.TokenIsElevated);
        ret = GetTokenInformation(linked.LinkedToken, TokenType, &type, sizeof(type), &size);
        ok(ret, "got error %lu\n", GetLastError());
        ok(type == TokenImpersonation, "got type %#lx\n", type);
        ret = GetTokenInformation(linked.LinkedToken, TokenImpersonationLevel, &type, sizeof(type), &size);
        ok(ret, "got error %lu\n", GetLastError());
        ok(type == SecurityIdentification, "got impersonation level %#lx\n", type);

        /* Asking for the linked token again gives us a different token. */
        ret = GetTokenInformation(token, TokenLinkedToken, &linked2, sizeof(linked2), &size);
        ok(ret, "got error %lu\n", GetLastError());

        ret = GetTokenInformation(linked2.LinkedToken, TokenElevationType, &type, sizeof(type), &size);
        ok(ret, "got error %lu\n", GetLastError());
        ok(type == TokenElevationTypeLimited, "got type %#lx\n", type);
        ret = GetTokenInformation(linked2.LinkedToken, TokenElevation, &elevation, sizeof(elevation), &size);
        ok(ret, "got error %lu\n", GetLastError());
        ok(elevation.TokenIsElevated == FALSE, "got elevation %#lx\n", elevation.TokenIsElevated);

        check_different_token(linked.LinkedToken, linked2.LinkedToken);

        CloseHandle(linked2.LinkedToken);

        /* Asking for the linked token's linked token gives us a new elevated token. */
        ret = GetTokenInformation(linked.LinkedToken, TokenLinkedToken, &linked2, sizeof(linked2), &size);
        ok(ret, "got error %lu\n", GetLastError());

        ret = GetTokenInformation(linked2.LinkedToken, TokenElevationType, &type, sizeof(type), &size);
        ok(ret, "got error %lu\n", GetLastError());
        ok(type == TokenElevationTypeFull, "got type %#lx\n", type);
        ret = GetTokenInformation(linked2.LinkedToken, TokenElevation, &elevation, sizeof(elevation), &size);
        ok(ret, "got error %lu\n", GetLastError());
        ok(elevation.TokenIsElevated == TRUE, "got elevation %#lx\n", elevation.TokenIsElevated);

        check_different_token(token, linked2.LinkedToken);

        CloseHandle(linked2.LinkedToken);

        CloseHandle(linked.LinkedToken);

        type = TokenElevationTypeLimited;
        ret = SetTokenInformation(token, TokenElevationType, &type, sizeof(type));
        ok(!ret, "expected failure\n");
        todo_wine ok(GetLastError() == ERROR_INVALID_PARAMETER, "got error %lu\n", GetLastError());

        elevation.TokenIsElevated = FALSE;
        ret = SetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation));
        ok(!ret, "expected failure\n");
        todo_wine ok(GetLastError() == ERROR_INVALID_PARAMETER, "got error %lu\n", GetLastError());
    }

    ret = DuplicateTokenEx(token, TOKEN_ALL_ACCESS, NULL, SecurityAnonymous, TokenPrimary, &token2);
    ok(ret, "got error %lu\n", GetLastError());
    ret = GetTokenInformation(token2, TokenElevationType, &type, sizeof(type), &size);
    ok(ret, "got error %lu\n", GetLastError());
    ok(type == orig_type, "expected same type\n");
    ret = GetTokenInformation(token2, TokenElevation, &elevation, sizeof(elevation), &size);
    ok(ret, "got error %lu\n", GetLastError());
    ok(elevation.TokenIsElevated == (type == TokenElevationTypeFull), "got elevation %#lx\n", elevation.TokenIsElevated);
    ret = GetTokenInformation(token2, TokenLinkedToken, &linked, sizeof(linked), &size);
    ok(ret, "got error %lu\n", GetLastError());
    if (type == TokenElevationTypeDefault)
    {
        ok(!linked.LinkedToken, "expected no linked token\n");
        ret = GetTokenInformation(linked.LinkedToken, TokenType, &type, sizeof(type), &size);
        ok(ret, "got error %lu\n", GetLastError());
        ok(type == TokenImpersonation, "got type %#lx\n", type);
        ret = GetTokenInformation(linked.LinkedToken, TokenImpersonationLevel, &type, sizeof(type), &size);
        ok(ret, "got error %lu\n", GetLastError());
        ok(type == SecurityIdentification, "got impersonation level %#lx\n", type);
        CloseHandle(linked.LinkedToken);
    }
    else
        ok(!!linked.LinkedToken, "expected a linked token\n");
    CloseHandle(token2);

    ret = CreateRestrictedToken(token, 0, 0, NULL, 0, NULL, 0, NULL, &token2);
    ok(ret, "got error %lu\n", GetLastError());
    ret = GetTokenInformation(token2, TokenElevationType, &type, sizeof(type), &size);
    ok(ret, "got error %lu\n", GetLastError());
    ok(type == orig_type, "expected same type\n");
    ret = GetTokenInformation(token2, TokenElevation, &elevation, sizeof(elevation), &size);
    ok(ret, "got error %lu\n", GetLastError());
    ok(elevation.TokenIsElevated == (type == TokenElevationTypeFull), "got elevation %#lx\n", elevation.TokenIsElevated);
    ret = GetTokenInformation(token2, TokenLinkedToken, &linked, sizeof(linked), &size);
    ok(ret, "got error %lu\n", GetLastError());
    if (type == TokenElevationTypeDefault)
        ok(!linked.LinkedToken, "expected no linked token\n");
    else
        ok(!!linked.LinkedToken, "expected a linked token\n");
    CloseHandle(linked.LinkedToken);
    CloseHandle(token2);

    if (type != TokenElevationTypeDefault)
    {
        char prev_privs_buffer[128], acl_buffer[256], prev_acl_buffer[256];
        TOKEN_PRIVILEGES privs, *prev_privs = (TOKEN_PRIVILEGES *)prev_privs_buffer;
        TOKEN_DEFAULT_DACL *prev_acl = (TOKEN_DEFAULT_DACL *)prev_acl_buffer;
        TOKEN_DEFAULT_DACL *ret_acl = (TOKEN_DEFAULT_DACL *)acl_buffer;
        TOKEN_DEFAULT_DACL default_acl;
        PRIVILEGE_SET priv_set;
        BOOL ret, is_member;
        DWORD size;
        ACL acl;

        /* Linked tokens do not preserve privilege modifications. */

        privs.PrivilegeCount = 1;
        ret = LookupPrivilegeValueA(NULL, "SeChangeNotifyPrivilege", &privs.Privileges[0].Luid);
        ok(ret, "got error %lu\n", GetLastError());
        privs.Privileges[0].Attributes = SE_PRIVILEGE_REMOVED;
        ret = AdjustTokenPrivileges(token, FALSE, &privs, sizeof(prev_privs_buffer), prev_privs, &size);
        ok(ret, "got error %lu\n", GetLastError());

        priv_set.PrivilegeCount = 1;
        priv_set.Control = 0;
        priv_set.Privilege[0] = privs.Privileges[0];
        ret = PrivilegeCheck(token, &priv_set, &is_member);
        ok(ret, "got error %lu\n", GetLastError());
        ok(!is_member, "not a member\n");

        ret = GetTokenInformation(token, TokenLinkedToken, &linked, sizeof(linked), &size);
        ok(ret, "got error %lu\n", GetLastError());

        ret = PrivilegeCheck(linked.LinkedToken, &priv_set, &is_member);
        ok(ret, "got error %lu\n", GetLastError());
        ok(is_member, "not a member\n");

        CloseHandle(linked.LinkedToken);

        ret = AdjustTokenPrivileges(token, FALSE, prev_privs, 0, NULL, NULL);
        ok(ret, "got error %lu\n", GetLastError());

        /* Linked tokens do not preserve default DACL modifications. */

        ret = GetTokenInformation(token, TokenDefaultDacl, prev_acl, sizeof(prev_acl_buffer), &size);
        ok(ret, "got error %lu\n", GetLastError());
        ok(prev_acl->DefaultDacl->AceCount, "expected non-empty default DACL\n");

        InitializeAcl(&acl, sizeof(acl), ACL_REVISION);
        default_acl.DefaultDacl = &acl;
        ret = SetTokenInformation(token, TokenDefaultDacl, &default_acl, sizeof(default_acl));
        ok(ret, "got error %lu\n", GetLastError());

        ret = GetTokenInformation(token, TokenDefaultDacl, ret_acl, sizeof(acl_buffer), &size);
        ok(ret, "got error %lu\n", GetLastError());
        ok(!ret_acl->DefaultDacl->AceCount, "expected empty default DACL\n");

        ret = GetTokenInformation(token, TokenLinkedToken, &linked, sizeof(linked), &size);
        ok(ret, "got error %lu\n", GetLastError());

        ret = GetTokenInformation(linked.LinkedToken, TokenDefaultDacl, ret_acl, sizeof(acl_buffer), &size);
        ok(ret, "got error %lu\n", GetLastError());
        ok(ret_acl->DefaultDacl->AceCount, "expected non-empty default DACL\n");

        CloseHandle(linked.LinkedToken);

        ret = SetTokenInformation(token, TokenDefaultDacl, prev_acl, sizeof(*prev_acl));
        ok(ret, "got error %lu\n", GetLastError());
    }

    CloseHandle(token);
}

static void test_admin_elevation(void)
{
    /* Tokens with elevation type TokenElevationTypeDefault should still come
       back as elevated from a TokenElevation query if they belong to the admin
       group. The owner of the desktop window should have such a token. */
    DWORD tid, pid;
    HANDLE hproc, htok;
    TOKEN_ELEVATION_TYPE elevation_type;
    TOKEN_ELEVATION elevation;
    DWORD size;
    BOOL ret;

    tid = GetWindowThreadProcessId(GetDesktopWindow(), &pid);
    ok(tid, "got error %lu\n", GetLastError());

    hproc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hproc)
    {
        skip("could not open process, error %lu\n", GetLastError());
        return;
    }

    ret = OpenProcessToken(hproc, TOKEN_READ, &htok);
    ok(ret, "got error %lu\n", GetLastError());

    CloseHandle(hproc);

    size = sizeof(elevation_type);
    ret = GetTokenInformation(htok, TokenElevationType, &elevation_type, size, &size);
    ok(ret, "got error %lu\n", GetLastError());
    ok(elevation_type == TokenElevationTypeDefault, "unexpected elevation type %d\n", elevation_type);

    size = sizeof(elevation);
    ret = GetTokenInformation(htok, TokenElevation, &elevation, size, &size);
    ok(ret, "got error %lu\n", GetLastError());
    ok(elevation.TokenIsElevated, "expected token to be elevated\n");

    CloseHandle(htok);
}

static void test_group_as_file_owner(void)
{
    char sd_buffer[200], sid_buffer[100];
    SECURITY_DESCRIPTOR *sd = (SECURITY_DESCRIPTOR *)sd_buffer;
    char temp_path[MAX_PATH], path[MAX_PATH];
    SID *admin_sid = (SID *)sid_buffer;
    BOOL ret, present, defaulted;
    SECURITY_DESCRIPTOR new_sd;
    HANDLE file;
    DWORD size;
    ACL *dacl;

    /* The EA Origin client sets the SD owner of a directory to Administrators,
     * while using the default DACL, and subsequently tries to create
     * subdirectories. */

    size = sizeof(sid_buffer);
    CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, admin_sid, &size);

    ret = CheckTokenMembership(NULL, admin_sid, &present);
    ok(ret, "got error %lu\n", GetLastError());
    if (!present)
    {
        skip("user is not an administrator\n");
        return;
    }

    GetTempPathA(ARRAY_SIZE(temp_path), temp_path);
    sprintf(path, "%s\\testdir", temp_path);

    ret = CreateDirectoryA(path, NULL);
    ok(ret, "got error %lu\n", GetLastError());

    file = CreateFileA(path, FILE_ALL_ACCESS, 0, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, 0);
    ok(file != INVALID_HANDLE_VALUE, "got error %lu\n", GetLastError());

    ret = GetKernelObjectSecurity(file, DACL_SECURITY_INFORMATION, sd_buffer, sizeof(sd_buffer), &size);
    ok(ret, "got error %lu\n", GetLastError());
    ret = GetSecurityDescriptorDacl(sd, &present, &dacl, &defaulted);
    ok(ret, "got error %lu\n", GetLastError());

    InitializeSecurityDescriptor(&new_sd, SECURITY_DESCRIPTOR_REVISION);

    ret = SetSecurityDescriptorOwner(&new_sd, admin_sid, FALSE);
    ok(ret, "got error %lu\n", GetLastError());

    ret = GetSecurityDescriptorDacl(sd, &present, &dacl, &defaulted);
    ok(ret, "got error %lu\n", GetLastError());

    ret = SetSecurityDescriptorDacl(&new_sd, present, dacl, defaulted);
    ok(ret, "got error %lu\n", GetLastError());

    ret = SetKernelObjectSecurity(file, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, &new_sd);
    ok(ret, "got error %lu\n", GetLastError());

    CloseHandle(file);

    sprintf(path, "%s\\testdir\\subdir", temp_path);
    ret = CreateDirectoryA(path, NULL);
    ok(ret, "got error %lu\n", GetLastError());

    ret = RemoveDirectoryA(path);
    ok(ret, "got error %lu\n", GetLastError());
    sprintf(path, "%s\\testdir", temp_path);
    ret = RemoveDirectoryA(path);
    ok(ret, "got error %lu\n", GetLastError());
}

static void test_IsValidSecurityDescriptor(void)
{
    SECURITY_DESCRIPTOR *sd;
    BOOL ret;

    SetLastError(0xdeadbeef);
    ret = IsValidSecurityDescriptor(NULL);
    ok(!ret, "Unexpected return value %d.\n", ret);
    ok(GetLastError() == ERROR_INVALID_SECURITY_DESCR, "Unexpected error %ld.\n", GetLastError());

    sd = calloc(1, SECURITY_DESCRIPTOR_MIN_LENGTH);

    SetLastError(0xdeadbeef);
    ret = IsValidSecurityDescriptor(sd);
    ok(!ret, "Unexpected return value %d.\n", ret);
    ok(GetLastError() == ERROR_INVALID_SECURITY_DESCR, "Unexpected error %ld.\n", GetLastError());

    ret = InitializeSecurityDescriptor(sd, SECURITY_DESCRIPTOR_REVISION);
    ok(ret, "Unexpected return value %d, error %ld.\n", ret, GetLastError());

    SetLastError(0xdeadbeef);
    ret = IsValidSecurityDescriptor(sd);
    ok(ret, "Unexpected return value %d.\n", ret);
    ok(GetLastError() == 0xdeadbeef, "Unexpected error %ld.\n", GetLastError());

    free(sd);
}

static void test_window_security(void)
{
    PSECURITY_DESCRIPTOR sd;
    BOOL present, defaulted;
    HDESK desktop;
    DWORD ret;
    ACL *dacl;

    desktop = GetThreadDesktop(GetCurrentThreadId());

    ret = GetSecurityInfo(desktop, SE_WINDOW_OBJECT,
            DACL_SECURITY_INFORMATION, NULL, NULL, NULL, NULL, &sd);
    ok(!ret, "got error %lu\n", ret);

    ret = GetSecurityDescriptorDacl(sd, &present, &dacl, &defaulted);
    ok(ret == TRUE, "got error %lu\n", GetLastError());
    todo_wine ok(present == TRUE, "got present %d\n", present);
    ok(defaulted == FALSE, "got defaulted %d\n", defaulted);

    LocalFree(sd);
}

static void test_NtCreateToken(void)
{
    TOKEN_PRIVILEGES privileges, *previous_privileges;
    unsigned char previous_privileges_buffer[512];
    TOKEN_PRIMARY_GROUP primary_group;
    HANDLE token, process_token;
    TOKEN_STATISTICS statistics;
    LARGE_INTEGER expire = {0};
    TOKEN_SOURCE source = {0};
    unsigned char buffer[256];
    MAX_SID system, guests;
    OBJECT_ATTRIBUTES attr;
    TOKEN_USER user = {0};
    LUID privilege_luid;
    TOKEN_GROUPS groups;
    TOKEN_OWNER owner;
    NTSTATUS status;
    DWORD size;
    BOOL ret;

    /* SeCreateTokenPrivilege needs to be added to the current user account via Local Security
     * Policy (secpol.msc) for this test to run (Security Settings -> Local Policies -> User Rights
     * Assignment -> Create a token object). A re-logon is necessary for it to take effect */
    ret = OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &process_token);
    ok(ret, "OpenProcessToken failed, error %lu.\n", GetLastError());
    ret = LookupPrivilegeValueW(NULL, L"SeCreateTokenPrivilege", &privilege_luid);
    ok(ret, "LookupPrivilegeValueW SeCreateTokenPrivilege failed, error %lu.\n", GetLastError());
    privileges.PrivilegeCount = 1;
    privileges.Privileges[0].Luid = privilege_luid;
    privileges.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    previous_privileges = (TOKEN_PRIVILEGES *)previous_privileges_buffer;
    ret = AdjustTokenPrivileges(process_token, FALSE, &privileges, sizeof(previous_privileges_buffer),
                                previous_privileges, &size);
    ok(ret, "AdjustTokenPrivileges SeCreateTokenPrivilege failed, error %lu.\n", GetLastError());
    if (!winetest_platform_is_wine && GetLastError() == ERROR_NOT_ALL_ASSIGNED)
    {
        win_skip("AdjustTokenPrivileges failed, missing SeCreateTokenPrivilege assignment?\n");
        CloseHandle(process_token);
        return;
    }

    ret = GetTokenInformation(process_token, TokenStatistics, &statistics, sizeof(statistics), &size);
    ok(ret, "GetTokenInformation failed, error %lu.\n", GetLastError());

    /* Test that owner doesn't have to be in the user group */
    size = sizeof(system);
    ret = CreateWellKnownSid(WinLocalSystemSid, NULL, &system, &size);
    ok(ret, "CreateWellKnownSid failed, error %lu.\n", GetLastError());
    user.User.Sid = (PSID)&system;
    owner.Owner = (PSID)&system;

    size = sizeof(guests);
    ret = CreateWellKnownSid(WinBuiltinGuestsSid, NULL, &guests, &size);
    ok(ret, "CreateWellKnownSid failed, error %lu.\n", GetLastError());
    groups.GroupCount = 1;
    groups.Groups[0].Sid = (PSID)&guests;
    groups.Groups[0].Attributes = SE_GROUP_ENABLED | SE_GROUP_ENABLED_BY_DEFAULT | SE_GROUP_OWNER;
    primary_group.PrimaryGroup = (PSID)&guests;

    privileges.PrivilegeCount = 1;
    privileges.Privileges[0].Luid = privilege_luid;
    privileges.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED_BY_DEFAULT | SE_PRIVILEGE_ENABLED;

    InitializeObjectAttributes(&attr, NULL, 0, 0, NULL);
    status = NtCreateToken(&token, TOKEN_ALL_ACCESS, &attr, TokenPrimary, &statistics.AuthenticationId,
                           &expire, &user, &groups, &privileges, &owner, &primary_group, NULL, &source);
    ok(!status, "NtCreateToken failed, status %#lx.\n", status);

    ret = GetTokenInformation(token, TokenOwner, buffer, sizeof(buffer), &size);
    ok(ret, "GetTokenInformation failed, error %lu.\n", GetLastError());
    ok(EqualSid(((TOKEN_OWNER *)buffer)->Owner, (PSID)&system), "Got unexpected owner.\n");

    /* Test default TokenElevationType */
    ret = GetTokenInformation(token, TokenElevationType, buffer, sizeof(buffer), &size);
    ok(ret, "GetTokenInformation failed, error %lu.\n", GetLastError());
    ok(*(TOKEN_ELEVATION_TYPE *)buffer == TokenElevationTypeFull,
       "Got unexpected elevation type %d.\n", *(TOKEN_ELEVATION_TYPE *)buffer);

    CloseHandle(token);

    /* Test that the primary group doesn't have to be in the user group */
    primary_group.PrimaryGroup = (PSID)&system;
    status = NtCreateToken(&token, TOKEN_ALL_ACCESS, &attr, TokenPrimary, &statistics.AuthenticationId,
                           &expire, &user, &groups, &privileges, &owner, &primary_group, NULL, &source);
    ok(!status, "NtCreateToken failed, status %#lx.\n", status);

    ret = GetTokenInformation(token, TokenPrimaryGroup, buffer, sizeof(buffer), &size);
    ok(ret, "GetTokenInformation failed, error %lu.\n", GetLastError());
    ok(EqualSid(((TOKEN_PRIMARY_GROUP *)buffer)->PrimaryGroup, (PSID)&system),
       "Got unexpected primary group.\n");

    CloseHandle(token);

    ret = AdjustTokenPrivileges(process_token, FALSE, previous_privileges, 0, NULL, NULL);
    ok(ret, "AdjustTokenPrivileges failed, error %lu.\n", GetLastError());
    CloseHandle(process_token);
}

static void test_token_integrity_level_roundtrip(void)
{
    HANDLE process_token, token;
    TOKEN_MANDATORY_LABEL *tml;
    BYTE buffer[sizeof(TOKEN_MANDATORY_LABEL) + sizeof(SID) + sizeof(ULONG) * 2];
    BYTE qbuf[sizeof(TOKEN_MANDATORY_LABEL) + sizeof(SID) + sizeof(ULONG) * 2];
    DWORD size, len;
    BOOL ret;
    SID *sid;
    static SID_IDENTIFIER_AUTHORITY sia_ml = {SECURITY_MANDATORY_LABEL_AUTHORITY};

    ret = OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &process_token);
    ok(ret, "OpenProcessToken failed with error %lu\n", GetLastError());

    ret = DuplicateTokenEx(process_token, TOKEN_QUERY | TOKEN_ADJUST_DEFAULT | TOKEN_IMPERSONATE,
                           NULL, SecurityImpersonation, TokenImpersonation, &token);
    CloseHandle(process_token);
    ok(ret, "DuplicateTokenEx failed with error %lu\n", GetLastError());

    /* Query initial integrity */
    ret = GetTokenInformation(token, TokenIntegrityLevel, qbuf, sizeof(qbuf), &size);
    if (!ret && (GetLastError() == ERROR_INVALID_PARAMETER || GetLastError() == ERROR_INVALID_FUNCTION))
    {
        win_skip("TokenIntegrityLevel not supported\n");
        CloseHandle(token);
        return;
    }
    ok(ret, "GetTokenInformation(TokenIntegrityLevel) failed with error %lu\n", GetLastError());
    tml = (TOKEN_MANDATORY_LABEL *)qbuf;
    ok(tml->Label.Attributes == (SE_GROUP_INTEGRITY | SE_GROUP_INTEGRITY_ENABLED),
       "got attributes %#lx\n", tml->Label.Attributes);
    sid = (SID *)tml->Label.Sid;
    ok(sid->SubAuthority[0] == SECURITY_MANDATORY_MEDIUM_RID || sid->SubAuthority[0] == SECURITY_MANDATORY_HIGH_RID,
       "got initial RID %#lx\n", sid->SubAuthority[0]);

    /* Set integrity to Low (0x1000) */
    memset(buffer, 0, sizeof(buffer));
    tml = (TOKEN_MANDATORY_LABEL *)buffer;
    tml->Label.Attributes = SE_GROUP_INTEGRITY;
    tml->Label.Sid = (PSID)(tml + 1);
    sid = (SID *)tml->Label.Sid;
    sid->Revision = SID_REVISION;
    sid->SubAuthorityCount = 1;
    sid->IdentifierAuthority = sia_ml;
    sid->SubAuthority[0] = SECURITY_MANDATORY_LOW_RID;
    len = sizeof(TOKEN_MANDATORY_LABEL) + GetLengthSid(sid);

    ret = SetTokenInformation(token, TokenIntegrityLevel, buffer, len);
    ok(ret, "SetTokenInformation(TokenIntegrityLevel, Low) failed with error %lu\n", GetLastError());

    /* Query back and verify */
    ret = GetTokenInformation(token, TokenIntegrityLevel, qbuf, sizeof(qbuf), &size);
    ok(ret, "GetTokenInformation(TokenIntegrityLevel) failed with error %lu\n", GetLastError());
    tml = (TOKEN_MANDATORY_LABEL *)qbuf;
    sid = (SID *)tml->Label.Sid;
    ok(sid->SubAuthority[0] == SECURITY_MANDATORY_LOW_RID,
       "expected SECURITY_MANDATORY_LOW_RID (0x1000), got %#lx\n", sid->SubAuthority[0]);

    /* Set integrity to Untrusted (0x0000) */
    tml = (TOKEN_MANDATORY_LABEL *)buffer;
    sid = (SID *)tml->Label.Sid;
    sid->SubAuthority[0] = SECURITY_MANDATORY_UNTRUSTED_RID;
    ret = SetTokenInformation(token, TokenIntegrityLevel, buffer, len);
    ok(ret, "SetTokenInformation(TokenIntegrityLevel, Untrusted) failed with error %lu\n", GetLastError());

    ret = GetTokenInformation(token, TokenIntegrityLevel, qbuf, sizeof(qbuf), &size);
    ok(ret, "GetTokenInformation(TokenIntegrityLevel) failed with error %lu\n", GetLastError());
    tml = (TOKEN_MANDATORY_LABEL *)qbuf;
    sid = (SID *)tml->Label.Sid;
    ok(sid->SubAuthority[0] == SECURITY_MANDATORY_UNTRUSTED_RID,
       "expected SECURITY_MANDATORY_UNTRUSTED_RID (0), got %#lx\n", sid->SubAuthority[0]);

    CloseHandle(token);
}

/* Queries TokenIsRestricted. Windows refuses the class to 32-bit processes under WoW64 with
 * STATUS_INVALID_INFO_CLASS; returns FALSE there, after checking the refusal. */
static BOOL get_token_is_restricted(HANDLE token, BOOL *value)
{
    BOOL wow64 = FALSE, ret;
    DWORD size;

    IsWow64Process(GetCurrentProcess(), &wow64);
    SetLastError(0xdeadbeef);
    ret = GetTokenInformation(token, TokenIsRestricted, value, sizeof(*value), &size);
    if (wow64)
    {
        ok(!ret && GetLastError() == ERROR_INVALID_PARAMETER,
           "WoW64: TokenIsRestricted returned %d, error %lu\n", ret, GetLastError());
        return FALSE;
    }
    ok(ret, "GetTokenInformation(TokenIsRestricted) failed with error %lu\n", GetLastError());
    return ret;
}

static void test_restricted_token_sids(void)
{
    HANDLE process_token, r_token;
    BOOL is_restricted, has_restrictions;
    DWORD size;
    BOOL ret;
    SID_AND_ATTRIBUTES restrict_sids[2];
    SID_IDENTIFIER_AUTHORITY sia_world = {SECURITY_WORLD_SID_AUTHORITY};
    SID_IDENTIFIER_AUTHORITY sia_res = {SECURITY_NT_AUTHORITY};
    PSID sid_world = NULL, sid_res = NULL;
    PTOKEN_GROUPS r_groups;

    ret = OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &process_token);
    ok(ret, "OpenProcessToken failed with error %lu\n", GetLastError());

    /* Query process token is_restricted / has_restrictions */
    is_restricted = TRUE;
    if (get_token_is_restricted(process_token, &is_restricted))
        ok(!is_restricted, "process token unexpectedly reported as restricted\n");

    has_restrictions = TRUE;
    ret = GetTokenInformation(process_token, TokenHasRestrictions, &has_restrictions, sizeof(has_restrictions), &size);
    ok(ret, "GetTokenInformation(TokenHasRestrictions) failed with error %lu\n", GetLastError());
    ok(!has_restrictions, "process token unexpectedly reported as having restrictions\n");

    /* Create SIDs for restricting */
    ret = AllocateAndInitializeSid(&sia_world, 1, SECURITY_WORLD_RID, 0, 0, 0, 0, 0, 0, 0, &sid_world);
    ok(ret, "AllocateAndInitializeSid failed\n");
    ret = AllocateAndInitializeSid(&sia_res, 1, SECURITY_RESTRICTED_CODE_RID, 0, 0, 0, 0, 0, 0, 0, &sid_res);
    ok(ret, "AllocateAndInitializeSid failed\n");

    restrict_sids[0].Sid = sid_world;
    restrict_sids[0].Attributes = 0;
    restrict_sids[1].Sid = sid_res;
    restrict_sids[1].Attributes = 0;

    r_token = NULL;
    ret = CreateRestrictedToken(process_token, DISABLE_MAX_PRIVILEGE | LUA_TOKEN, 0, NULL, 0, NULL, 2, restrict_sids, &r_token);
    ok(ret, "CreateRestrictedToken failed with error %lu\n", GetLastError());
    ok(r_token != NULL, "expected valid token handle\n");

    /* Verify restricted queries on r_token */
    is_restricted = FALSE;
    if (get_token_is_restricted(r_token, &is_restricted))
        ok(is_restricted, "expected TokenIsRestricted == TRUE\n");

    has_restrictions = FALSE;
    ret = GetTokenInformation(r_token, TokenHasRestrictions, &has_restrictions, sizeof(has_restrictions), &size);
    ok(ret, "GetTokenInformation(TokenHasRestrictions) failed with error %lu\n", GetLastError());
    ok(has_restrictions, "expected TokenHasRestrictions == TRUE\n");

    /* Query TokenRestrictedSids */
    ret = GetTokenInformation(r_token, TokenRestrictedSids, NULL, 0, &size);
    ok(!ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER,
       "expected ERROR_INSUFFICIENT_BUFFER, got %d with error %lu\n", ret, GetLastError());
    ok(size > 0, "expected size > 0\n");

    r_groups = malloc(size);
    ret = GetTokenInformation(r_token, TokenRestrictedSids, r_groups, size, &size);
    ok(ret, "GetTokenInformation(TokenRestrictedSids) failed with error %lu\n", GetLastError());
    ok(r_groups->GroupCount == 2, "expected 2 restricting SIDs, got %lu\n", r_groups->GroupCount);
    if (r_groups->GroupCount == 2)
    {
        ok(EqualSid(r_groups->Groups[0].Sid, sid_world), "Group 0 SID mismatch\n");
        ok(EqualSid(r_groups->Groups[1].Sid, sid_res), "Group 1 SID mismatch\n");
    }
    free(r_groups);

    CloseHandle(r_token);
    CloseHandle(process_token);
    FreeSid(sid_world);
    FreeSid(sid_res);
}

/* the rights of a request one by one, as AccessCheck sees them: bit by bit, those that TOKEN gets by the descriptor */
static DWORD granted_rights(HANDLE token, const WCHAR *sddl, const GENERIC_MAPPING *mapping, DWORD rights)
{
    DWORD i, granted, ret = 0, size;
    SECURITY_DESCRIPTOR *sd;
    PRIVILEGE_SET privs[4];
    HANDLE imp;
    BOOL res;

    res = ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, (void **)&sd, NULL);
    ok(res, "got error %lu\n", GetLastError());
    res = DuplicateTokenEx(token, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenImpersonation, &imp);
    ok(res, "got error %lu\n", GetLastError());
    for (i = 0; i < 21; i++)
    {
        GENERIC_MAPPING map = *mapping;
        BOOL access = FALSE;

        if (!(rights & (1u << i))) continue;
        size = sizeof(privs);
        res = AccessCheck(sd, imp, 1u << i, &map, privs, &size, &granted, &access);
        ok(res, "right %#x: got error %lu\n", 1u << i, GetLastError());
        if (access) ret |= 1u << i;
    }
    CloseHandle(imp);
    LocalFree(sd);
    return ret;
}

/* B370: a token made with WRITE_RESTRICTED is checked against its restricting SIDs for writing only. All of this was measured on
 * Windows 10 and Windows 11, at both widths */
static void test_write_restricted_token(void)
{
    static const struct
    {
        const char *name;
        GENERIC_MAPPING map;
        DWORD rights, granted;
    }
    tests[] =
    {
        {"file",   {FILE_GENERIC_READ, FILE_GENERIC_WRITE, FILE_GENERIC_EXECUTE, FILE_ALL_ACCESS}, 0x1f01ff, 0x1200e9},
        {"key",    {KEY_READ, KEY_WRITE, KEY_EXECUTE, KEY_ALL_ACCESS}, 0x1f003f, 0x120039},
        {"event",  {0x20001, 0x20002, 0x120000, EVENT_ALL_ACCESS}, 0x1f0003, 0x120001},
        {"mutex",  {0x20001, 0x20000, 0x120000, MUTEX_ALL_ACCESS}, 0x1f0001, 0x120001},
        {"process", {0x20410, 0x20bea, 0x121001, 0x1fffff}, 0x1f3fff, 0x123415},
        /* a right that reading or executing has as well is no writing; the three standard rights always are */
        {"nothing writes",       {1, 0, 0, 0x1f01ff}, 0x1f01ff, 0x1201ff},
        {"write and read",       {1, 3, 4, 0x1f01ff}, 0x1f000f, 0x12000d},
        {"write and execute",    {1, 6, 4, 0x1f01ff}, 0x1f000f, 0x12000d},
        {"standard, write only", {0, 0x120002, 0, 0x1f01ff}, 0x1f0003, 0x000001},
        {"standard, all three",  {0x1f0001, 0x1f0002, 0, 0x1f01ff}, 0x1f0003, 0x120001},
    };
    static const GENERIC_MAPPING *file = &tests[0].map;
    HANDLE process_token, token, full, token2, imp, event, handle;
    SID_AND_ATTRIBUTES sids[2] = {{0}};
    WCHAR sddl[256], *user;
    SECURITY_ATTRIBUTES sa = {sizeof(sa)};
    char buffer[256];
    DWORD size, got, i;
    BOOL ret;

    ret = OpenProcessToken(GetCurrentProcess(), TOKEN_ALL_ACCESS, &process_token);
    ok(ret, "got error %lu\n", GetLastError());
    ret = GetTokenInformation(process_token, TokenUser, buffer, sizeof(buffer), &size);
    ok(ret, "got error %lu\n", GetLastError());
    ConvertSidToStringSidW(((TOKEN_USER *)buffer)->User.Sid, &user);
    ConvertStringSidToSidW(L"S-1-1-0", &sids[0].Sid);
    ConvertStringSidToSidW(L"S-1-5-33", &sids[1].Sid);

    ret = CreateRestrictedToken(process_token, WRITE_RESTRICTED, 0, NULL, 0, NULL, 2, sids, &token);
    ok(ret, "got error %lu\n", GetLastError());
    ok(IsTokenRestricted(token), "the token is not restricted\n");
    ret = CreateRestrictedToken(process_token, 0, 0, NULL, 0, NULL, 2, sids, &full);
    ok(ret, "got error %lu\n", GetLastError());

    /* only the user is in the descriptor, and he is not the owner */
    swprintf(sddl, ARRAY_SIZE(sddl), L"O:SYG:SYD:(A;;0x1fffff;;;%s)", user);
    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        got = granted_rights(token, sddl, &tests[i].map, tests[i].rights);
        ok(got == tests[i].granted, "%s: got %#lx\n", tests[i].name, got);
        got = granted_rights(full, sddl, &tests[i].map, tests[i].rights);
        ok(!got, "%s, fully restricted: got %#lx\n", tests[i].name, got);
    }

    /* what a restricting SID has it may write, too; an entry that denies one counts for writing only */
    swprintf(sddl, ARRAY_SIZE(sddl), L"O:SYG:SYD:(A;;0x1f01ff;;;%s)(A;;0x110002;;;WD)", user);
    got = granted_rights(token, sddl, file, 0x1f01ff);
    ok(got == 0x1300eb, "got %#lx\n", got);
    swprintf(sddl, ARRAY_SIZE(sddl), L"O:SYG:SYD:(D;;0x3;;;S-1-5-33)(A;;0x1f01ff;;;%s)(A;;0x1f01ff;;;WD)", user);
    got = granted_rights(token, sddl, file, 0x1f01ff);
    ok(got == 0x1f01fd, "got %#lx\n", got);

    /* its owner has no rights of an owner, not even to read the descriptor */
    swprintf(sddl, ARRAY_SIZE(sddl), L"O:%sG:SYD:(A;;0x20;;;SY)", user);
    got = granted_rights(process_token, sddl, file, READ_CONTROL | WRITE_DAC);
    ok(got == (READ_CONTROL | WRITE_DAC), "got %#lx\n", got);
    got = granted_rights(token, sddl, file, READ_CONTROL | WRITE_DAC);
    ok(!got, "got %#lx\n", got);

    /* the flag loosens nothing: a restricted token refuses it, also one that has it */
    swprintf(sddl, ARRAY_SIZE(sddl), L"O:SYG:SYD:(A;;0x1f01ff;;;%s)", user);
    for (i = 0; i < 3; i++)
    {
        SetLastError(0xdeadbeef);
        ret = CreateRestrictedToken(full, WRITE_RESTRICTED, 0, NULL, 0, NULL, i, i ? sids : NULL, &token2);
        ok(!ret && GetLastError() == ERROR_INVALID_PARAMETER, "%lu SIDs: got %d, error %lu\n", i, ret, GetLastError());
        if (ret) CloseHandle(token2);
    }
    SetLastError(0xdeadbeef);
    ret = CreateRestrictedToken(token, WRITE_RESTRICTED, 0, NULL, 0, NULL, 2, sids, &token2);
    ok(!ret && GetLastError() == ERROR_INVALID_PARAMETER, "got %d, error %lu\n", ret, GetLastError());
    if (ret) CloseHandle(token2);
    /* restricting it again without the flag takes the reading away */
    ret = CreateRestrictedToken(token, 0, 0, NULL, 0, NULL, 2, sids, &token2);
    ok(ret, "got error %lu\n", GetLastError());
    got = granted_rights(token2, sddl, file, 0x1f01ff);
    ok(!got, "got %#lx\n", got);
    CloseHandle(token2);

    /* a copy keeps it */
    ret = DuplicateTokenEx(token, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenPrimary, &token2);
    ok(ret, "got error %lu\n", GetLastError());
    got = granted_rights(token2, sddl, file, 0x1f01ff);
    ok(got == 0x1200e9, "got %#lx\n", got);
    CloseHandle(token2);

    /* without restricting SIDs nobody grants the writing */
    ret = CreateRestrictedToken(process_token, WRITE_RESTRICTED, 0, NULL, 0, NULL, 0, NULL, &token2);
    ok(ret, "got error %lu\n", GetLastError());
    ok(!IsTokenRestricted(token2), "the token has restricting SIDs\n");
    got = granted_rights(token2, sddl, file, 0x1f01ff);
    ok(got == 0x1200e9, "got %#lx\n", got);
    /* it can be restricted fully then, by any SIDs */
    ret = CreateRestrictedToken(token2, 0, 0, NULL, 0, NULL, 2, sids, &handle);
    ok(ret, "got error %lu\n", GetLastError());
    ok(IsTokenRestricted(handle), "the token is not restricted\n");
    CloseHandle(token2);
    swprintf(sddl, ARRAY_SIZE(sddl), L"O:SYG:SYD:(A;;0x1f01ff;;;%s)(A;;0x110002;;;WD)", user);
    got = granted_rights(handle, sddl, file, 0x1f01ff);
    ok(got == 0x110002, "got %#lx\n", got);
    CloseHandle(handle);

    /* an object of the server: a program that impersonates such a token opens an event */
    swprintf(sddl, ARRAY_SIZE(sddl), L"D:P(A;;GA;;;%s)", user);
    ret = ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &sa.lpSecurityDescriptor, NULL);
    ok(ret, "got error %lu\n", GetLastError());
    event = CreateEventW(&sa, TRUE, FALSE, L"Local\\wine_test_write_restricted");
    ok(!!event, "got error %lu\n", GetLastError());
    ret = DuplicateTokenEx(token, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenImpersonation, &imp);
    ok(ret, "got error %lu\n", GetLastError());
    ret = SetThreadToken(NULL, imp);
    ok(ret, "got error %lu\n", GetLastError());
    for (i = 0, got = 0; i < 21; i++)
    {
        if (!(EVENT_ALL_ACCESS & (1u << i))) continue;
        if (!(handle = OpenEventW(1u << i, FALSE, L"Local\\wine_test_write_restricted"))) continue;
        got |= 1u << i;
        CloseHandle(handle);
    }
    RevertToSelf();
    ok(got == 0x120001, "got %#lx\n", got);

    CloseHandle(event);
    CloseHandle(imp);
    CloseHandle(full);
    CloseHandle(token);
    CloseHandle(process_token);
    LocalFree(sa.lpSecurityDescriptor);
    LocalFree(sids[0].Sid);
    LocalFree(sids[1].Sid);
    LocalFree(user);
}

static DWORD token_integrity(HANDLE token)
{
    DWORD buf[(sizeof(TOKEN_MANDATORY_LABEL) + SECURITY_MAX_SID_SIZE) / sizeof(DWORD)], size;
    TOKEN_MANDATORY_LABEL *tml = (TOKEN_MANDATORY_LABEL *)buf;

    if (!GetTokenInformation(token, TokenIntegrityLevel, buf, sizeof(buf), &size)) return 0;
    return *GetSidSubAuthority(tml->Label.Sid, *GetSidSubAuthorityCount(tml->Label.Sid) - 1);
}

/* LUA_TOKEN keeps the elevation type and the integrity, makes Administrators deny-only, keeps only the filtered
 * privileges and is never elevated (Windows 11, 64 and 32 bit, an elevated and a limited token) */
static void check_lua_token(HANDLE base, const char *name)
{
    static const char *lua_privs[] = { "SeChangeNotifyPrivilege", "SeShutdownPrivilege", "SeUndockPrivilege",
                                       "SeIncreaseWorkingSetPrivilege", "SeTimeZonePrivilege" };
    TOKEN_ELEVATION_TYPE base_type, type;
    TOKEN_ELEVATION elevation;
    BYTE buf[4096];
    TOKEN_PRIVILEGES *privs = (TOKEN_PRIVILEGES *)buf;
    TOKEN_GROUPS *groups = (TOKEN_GROUPS *)buf;
    BYTE admins[SECURITY_MAX_SID_SIZE];
    DWORD size, i, j;
    HANDLE token;
    BOOL ret;
    DWORD base_virt = 0xdeadbeef, virt = 0xdeadbeef, base_integrity, integrity;

    size = sizeof(admins);
    CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, admins, &size);
    ret = GetTokenInformation(base, TokenElevationType, &base_type, sizeof(base_type), &size);
    ok(ret, "%s: GetTokenInformation(TokenElevationType) failed %lu\n", name, GetLastError());
    if (!ret) return;
    ret = CreateRestrictedToken(base, LUA_TOKEN, 0, NULL, 0, NULL, 0, NULL, &token);
    ok(ret, "%s: CreateRestrictedToken failed %lu\n", name, GetLastError());
    if (!ret) return;

    ret = GetTokenInformation(token, TokenElevationType, &type, sizeof(type), &size);
    ok(ret, "%s: GetTokenInformation(TokenElevationType) failed %lu\n", name, GetLastError());
    if (ret) ok(type == base_type, "%s: elevation type %d, expected %d\n", name, type, base_type);
    base_integrity = token_integrity(base);
    integrity = token_integrity(token);
    ok(base_integrity && integrity == base_integrity, "%s: integrity %#lx, expected %#lx\n", name, integrity,
       base_integrity);
    ret = GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &size);
    ok(ret, "%s: GetTokenInformation(TokenElevation) failed %lu\n", name, GetLastError());
    if (ret) ok(!elevation.TokenIsElevated, "%s: filtered token is elevated\n", name);
    {
        /* narrowed any other way it keeps the elevated state: DISABLE_MAX_PRIVILEGE leaves one privilege */
        TOKEN_ELEVATION base_elevation, narrowed_elevation;
        HANDLE narrowed;

        if (GetTokenInformation(base, TokenElevation, &base_elevation, sizeof(base_elevation), &size) &&
            CreateRestrictedToken(base, DISABLE_MAX_PRIVILEGE, 0, NULL, 0, NULL, 0, NULL, &narrowed))
        {
            ret = GetTokenInformation(narrowed, TokenElevation, &narrowed_elevation, sizeof(narrowed_elevation), &size);
            ok(ret, "%s: GetTokenInformation(TokenElevation) failed %lu\n", name, GetLastError());
            if (ret) ok(narrowed_elevation.TokenIsElevated == base_elevation.TokenIsElevated,
                        "%s: DISABLE_MAX_PRIVILEGE changed TokenIsElevated to %lu\n", name,
                        narrowed_elevation.TokenIsElevated);
            CloseHandle(narrowed);
        }
    }
    if (GetTokenInformation(base, TokenVirtualizationAllowed, &base_virt, sizeof(base_virt), &size) &&
        GetTokenInformation(token, TokenVirtualizationAllowed, &virt, sizeof(virt), &size))
        ok(virt == base_virt, "%s: virtualization allowed %lu, expected %lu\n", name, virt, base_virt);

    ret = GetTokenInformation(token, TokenPrivileges, buf, sizeof(buf), &size);
    ok(ret, "%s: GetTokenInformation(TokenPrivileges) failed %lu\n", name, GetLastError());
    for (i = 0; ret && i < privs->PrivilegeCount; i++)
    {
        char priv[64];
        DWORD len = sizeof(priv);

        if (!LookupPrivilegeNameA(NULL, &privs->Privileges[i].Luid, priv, &len)) strcpy(priv, "?");
        for (j = 0; j < ARRAY_SIZE(lua_privs); j++) if (!strcmp(priv, lua_privs[j])) break;
        ok(j < ARRAY_SIZE(lua_privs), "%s: filtered token keeps %s\n", name, priv);
    }

    ret = GetTokenInformation(token, TokenGroups, buf, sizeof(buf), &size);
    ok(ret, "%s: GetTokenInformation(TokenGroups) failed %lu\n", name, GetLastError());
    for (i = 0; ret && i < groups->GroupCount; i++)
        if (EqualSid(groups->Groups[i].Sid, admins))
            ok(groups->Groups[i].Attributes == SE_GROUP_USE_FOR_DENY_ONLY, "%s: Administrators %#lx\n", name,
               groups->Groups[i].Attributes);
    CloseHandle(token);
}

static void test_lua_token(void)
{
    TOKEN_LINKED_TOKEN linked;
    HANDLE token;
    DWORD size;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE, &token))
    {
        skip("OpenProcessToken failed %lu\n", GetLastError());
        return;
    }
    check_lua_token(token, "process");
    linked.LinkedToken = NULL;
    if (GetTokenInformation(token, TokenLinkedToken, &linked, sizeof(linked), &size) && linked.LinkedToken)
    {
        check_lua_token(linked.LinkedToken, "linked");
        CloseHandle(linked.LinkedToken);
    }
    CloseHandle(token);
}

/* only a package SID is a package and only a capability SID a capability: any other would match the entries of a group */
static void test_lowbox_sids(void)
{
    static const struct { const char *package, *capability; NTSTATUS status; } tests[] =
    {
        { "S-1-15-2-1-2-3-4-5-6-7", "S-1-15-3-2",   STATUS_SUCCESS },
        { "S-1-15-2-1-2-3-4-5-6-7", "S-1-5-32-544", STATUS_INVALID_PARAMETER },
        { "S-1-15-2-1-2-3-4-5-6-7", "S-1-5-18",     STATUS_INVALID_PARAMETER },
        { "S-1-15-2-1-2-3-4-5-6-7", "S-1-1-0",      STATUS_INVALID_PARAMETER },
        { "S-1-15-2-1-2-3-4-5-6-7", "S-1-15-2-1",   STATUS_INVALID_PARAMETER },
        { "S-1-5-32-544",           NULL,           STATUS_INVALID_PARAMETER },
        { "S-1-5-18",               NULL,           STATUS_INVALID_PARAMETER },
        { "S-1-1-0",                "S-1-5-32-544", STATUS_INVALID_PARAMETER },
        { "S-1-15-3-1",             NULL,           STATUS_INVALID_PARAMETER },
    };
    SID_AND_ATTRIBUTES caps[2] = { { 0 } };
    HANDLE token, lowbox;
    PSID package;
    NTSTATUS status;
    unsigned int i;
    BOOL ret;

    if (!pNtCreateLowBoxToken)
    {
        win_skip( "NtCreateLowBoxToken not available\n" );
        return;
    }
    ret = OpenProcessToken( GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &token );
    ok( ret, "OpenProcessToken failed with error %lu\n", GetLastError() );
    ConvertStringSidToSidA( "S-1-15-3-1", &caps[0].Sid );
    caps[0].Attributes = caps[1].Attributes = SE_GROUP_ENABLED;
    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        winetest_push_context( "%s, %s", tests[i].package, tests[i].capability ? tests[i].capability : "no capability" );
        ConvertStringSidToSidA( tests[i].package, &package );
        caps[1].Sid = NULL;
        if (tests[i].capability) ConvertStringSidToSidA( tests[i].capability, &caps[1].Sid );
        lowbox = NULL;
        /* the one in question after one that is good */
        status = pNtCreateLowBoxToken( &lowbox, token, TOKEN_ALL_ACCESS, NULL, package,
                                       tests[i].capability ? 2 : 0, tests[i].capability ? caps : NULL, 0, NULL );
        ok( status == tests[i].status, "got %#lx\n", status );
        if (!status) CloseHandle( lowbox );
        LocalFree( caps[1].Sid );
        LocalFree( package );
        winetest_pop_context();
    }
    LocalFree( caps[0].Sid );
    CloseHandle( token );
}

/* what an AppContainer token opens: the user has to be let in, and the package (or a capability, or all packages) as well */
static void test_lowbox_access(void)
{
#define PACKAGE "S-1-15-2-1-2-3-4-5-6-7"
#define CAPABILITY "S-1-15-3-1"
    static const struct { const char *dacl; LSTATUS err; BOOL todo; } tests[] =
    {
        { "(A;;KA;;;" PACKAGE ")",                 ERROR_ACCESS_DENIED },
        { "(A;;KA;;;" CAPABILITY ")",              ERROR_ACCESS_DENIED },
        { "(A;;KA;;;AC)",                          ERROR_ACCESS_DENIED },
        { "(A;;KA;;;WD)",                          ERROR_ACCESS_DENIED, TRUE },
        { "(A;;KA;;;WD)(A;;KA;;;" PACKAGE ")",     ERROR_SUCCESS },
        { "(A;;KA;;;WD)(A;;KA;;;" CAPABILITY ")",  ERROR_SUCCESS },
        { "(A;;KA;;;WD)(A;;KA;;;AC)",              ERROR_SUCCESS },
        { "(A;;KA;;;WD)(A;;KR;;;AC)",              ERROR_ACCESS_DENIED, TRUE },
        { "(A;;KR;;;WD)(A;;KA;;;AC)",              ERROR_ACCESS_DENIED },
    };
    SECURITY_ATTRIBUTES sa = { sizeof(sa) };
    SID_AND_ATTRIBUTES cap = { 0 };
    PSECURITY_DESCRIPTOR everybody;
    HANDLE token, lowbox = NULL, imp = NULL;
    PSID package;
    HKEY root, key, key2;
    NTSTATUS status;
    LSTATUS err;
    unsigned int i;
    char sddl[300];
    BOOL ret;

    if (!pNtCreateLowBoxToken)
    {
        win_skip( "NtCreateLowBoxToken not available\n" );
        return;
    }
    ret = OpenProcessToken( GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &token );
    ok( ret, "OpenProcessToken failed with error %lu\n", GetLastError() );
    ConvertStringSidToSidA( PACKAGE, &package );
    ConvertStringSidToSidA( CAPABILITY, &cap.Sid );
    cap.Attributes = SE_GROUP_ENABLED;
    status = pNtCreateLowBoxToken( &lowbox, token, TOKEN_ALL_ACCESS, NULL, package, 1, &cap, 0, NULL );
    ok( !status, "NtCreateLowBoxToken failed with status %#lx\n", status );
    ret = DuplicateTokenEx( lowbox, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenImpersonation, &imp );
    ok( ret, "DuplicateTokenEx failed with error %lu\n", GetLastError() );
    ConvertStringSecurityDescriptorToSecurityDescriptorA( "D:P(A;;KA;;;WD)", SDDL_REVISION_1, &everybody, NULL );
    err = RegCreateKeyExA( HKEY_CURRENT_USER, "Software\\WineLowboxTest", 0, NULL, REG_OPTION_VOLATILE, KEY_ALL_ACCESS, NULL, &root, NULL );
    ok( !err, "got %ld\n", err );

    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        winetest_push_context( "%s", tests[i].dacl );
        snprintf( sddl, sizeof(sddl), "D:P%sS:(ML;;NW;;;LW)", tests[i].dacl );
        ret = ConvertStringSecurityDescriptorToSecurityDescriptorA( sddl, SDDL_REVISION_1, &sa.lpSecurityDescriptor, NULL );
        ok( ret, "got error %lu\n", GetLastError() );
        err = RegCreateKeyExA( root, "key", 0, NULL, REG_OPTION_VOLATILE, WRITE_DAC, &sa, &key, NULL );
        ok( !err, "got %ld\n", err );
        LocalFree( sa.lpSecurityDescriptor );
        ret = SetThreadToken( NULL, imp );
        ok( ret, "SetThreadToken failed with error %lu\n", GetLastError() );
        err = RegOpenKeyExA( root, "key", 0, KEY_SET_VALUE, &key2 );
        RevertToSelf();
        if (!err) RegCloseKey( key2 );
        todo_wine_if( tests[i].todo ) ok( err == tests[i].err, "got %ld\n", err );
        err = RegSetKeySecurity( key, DACL_SECURITY_INFORMATION, everybody );
        ok( !err, "got %ld\n", err );
        RegCloseKey( key );
        RegDeleteKeyA( root, "key" );
        winetest_pop_context();
    }

    RegCloseKey( root );
    RegDeleteKeyA( HKEY_CURRENT_USER, "Software\\WineLowboxTest" );
    LocalFree( everybody );
    LocalFree( cap.Sid );
    LocalFree( package );
    CloseHandle( imp );
    CloseHandle( lowbox );
    CloseHandle( token );
#undef PACKAGE
#undef CAPABILITY
}

static void test_lowbox_token(void)
{
    HANDLE process_token, lowbox;
    DWORD is_app_container, size;
    NTSTATUS status;
    BOOL ret;
    SID_IDENTIFIER_AUTHORITY sia_app = {SECURITY_APP_PACKAGE_AUTHORITY};
    PSID package_sid = NULL, cap_sid = NULL;
    SID_AND_ATTRIBUTES caps[1];
    TOKEN_APPCONTAINER_INFORMATION *aci;
    BYTE aci_buffer[sizeof(TOKEN_APPCONTAINER_INFORMATION) + 64];
    TOKEN_MANDATORY_LABEL *tml;
    BYTE tml_buffer[sizeof(TOKEN_MANDATORY_LABEL) + 64];

    if (!pNtCreateLowBoxToken)
    {
        win_skip("NtCreateLowBoxToken not available\n");
        return;
    }

    ret = OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &process_token);
    ok(ret, "OpenProcessToken failed with error %lu\n", GetLastError());

    /* Check normal token is NOT app container */
    is_app_container = 0xdeadbeef;
    ret = GetTokenInformation(process_token, TokenIsAppContainer, &is_app_container, sizeof(is_app_container), &size);
    if (!ret && (GetLastError() == ERROR_INVALID_PARAMETER || GetLastError() == ERROR_INVALID_FUNCTION))
    {
        win_skip("TokenIsAppContainer not supported\n");
        CloseHandle(process_token);
        return;
    }
    ok(ret, "GetTokenInformation(TokenIsAppContainer) failed with error %lu\n", GetLastError());
    ok(is_app_container == 0, "process token unexpectedly reported as app container\n");

    /* Package SID: S-1-15-2-1-2-3-4-5-6-7 */
    ret = AllocateAndInitializeSid(&sia_app, 8, 2, 1, 2, 3, 4, 5, 6, 7, &package_sid);
    ok(ret, "AllocateAndInitializeSid package_sid failed\n");

    /* Capability SID: S-1-15-3-1 */
    ret = AllocateAndInitializeSid(&sia_app, 2, 3, 1, 0, 0, 0, 0, 0, 0, &cap_sid);
    ok(ret, "AllocateAndInitializeSid cap_sid failed\n");

    caps[0].Sid = cap_sid;
    caps[0].Attributes = SE_GROUP_ENABLED;

    lowbox = NULL;
    status = pNtCreateLowBoxToken(&lowbox, process_token, TOKEN_ALL_ACCESS, NULL, package_sid, 1, caps, 0, NULL);
    ok(status == STATUS_SUCCESS, "NtCreateLowBoxToken failed with status %#lx\n", status);
    ok(lowbox != NULL, "expected valid lowbox handle\n");

    /* Verify lowbox is app container */
    is_app_container = 0;
    ret = GetTokenInformation(lowbox, TokenIsAppContainer, &is_app_container, sizeof(is_app_container), &size);
    ok(ret, "GetTokenInformation(TokenIsAppContainer) failed with error %lu\n", GetLastError());
    ok(is_app_container != 0, "expected TokenIsAppContainer != 0\n");

    /* Verify AppContainer SID */
    memset(aci_buffer, 0, sizeof(aci_buffer));
    ret = GetTokenInformation(lowbox, TokenAppContainerSid, aci_buffer, sizeof(aci_buffer), &size);
    ok(ret, "GetTokenInformation(TokenAppContainerSid) failed with error %lu\n", GetLastError());
    aci = (TOKEN_APPCONTAINER_INFORMATION *)aci_buffer;
    ok(aci->TokenAppContainer != NULL, "expected non-NULL TokenAppContainer\n");
    if (aci->TokenAppContainer)
        ok(EqualSid(aci->TokenAppContainer, package_sid), "TokenAppContainer mismatch: got %s, expected %s\n",
           debugstr_sid(aci->TokenAppContainer), debugstr_sid(package_sid));

    /* Verify integrity level is Low (0x1000) */
    memset(tml_buffer, 0, sizeof(tml_buffer));
    ret = GetTokenInformation(lowbox, TokenIntegrityLevel, tml_buffer, sizeof(tml_buffer), &size);
    ok(ret, "GetTokenInformation(TokenIntegrityLevel) failed with error %lu\n", GetLastError());
    tml = (TOKEN_MANDATORY_LABEL *)tml_buffer;
    ok(*GetSidSubAuthority(tml->Label.Sid, 0) == SECURITY_MANDATORY_LOW_RID,
       "expected SECURITY_MANDATORY_LOW_RID, got %#lx\n", *GetSidSubAuthority(tml->Label.Sid, 0));

    CloseHandle(lowbox);
    CloseHandle(process_token);
    FreeSid(package_sid);
    FreeSid(cap_sid);
}

static void test_mandatory_integrity_access_check(void)
{
    HANDLE process_token, token;
    BOOL ret, access_status;
    DWORD access, priv_set_len;
    BYTE priv_set_buf[FIELD_OFFSET(PRIVILEGE_SET, Privilege[16])];
    PRIVILEGE_SET *priv_set = (PRIVILEGE_SET *)priv_set_buf;
    SECURITY_DESCRIPTOR sd;
    char dacl_buf[128], sacl_buf[128];
    static SID_IDENTIFIER_AUTHORITY sia_world = {SECURITY_WORLD_SID_AUTHORITY};
    static SID_IDENTIFIER_AUTHORITY sia_ml = {SECURITY_MANDATORY_LABEL_AUTHORITY};
    PSID sid_world = NULL;
    static SID medium_level = {SID_REVISION, 1, {SECURITY_MANDATORY_LABEL_AUTHORITY}, {SECURITY_MANDATORY_MEDIUM_RID}};
    BYTE tml_buf[sizeof(TOKEN_MANDATORY_LABEL) + sizeof(SID) + sizeof(ULONG) * 2];
    TOKEN_MANDATORY_LABEL *tml;
    SID *sid;
    GENERIC_MAPPING mapping = {KEY_READ, KEY_WRITE, KEY_EXECUTE, KEY_ALL_ACCESS};

    if (!pAddMandatoryAce)
    {
        win_skip("AddMandatoryAce not supported, skipping\n");
        return;
    }

    ret = OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &process_token);
    ok(ret, "OpenProcessToken failed\n");

    ret = DuplicateTokenEx(process_token, TOKEN_QUERY | TOKEN_ADJUST_DEFAULT | TOKEN_IMPERSONATE,
                           NULL, SecurityImpersonation, TokenImpersonation, &token);
    CloseHandle(process_token);
    ok(ret, "DuplicateTokenEx failed\n");

    /* Create World SID */
    ret = AllocateAndInitializeSid(&sia_world, 1, SECURITY_WORLD_RID, 0, 0, 0, 0, 0, 0, 0, &sid_world);
    ok(ret, "AllocateAndInitializeSid failed\n");

    /* Set up DACL granting KEY_READ | KEY_WRITE to World */
    ret = InitializeAcl((ACL *)dacl_buf, sizeof(dacl_buf), ACL_REVISION);
    ok(ret, "InitializeAcl dacl failed\n");
    ret = AddAccessAllowedAce((ACL *)dacl_buf, ACL_REVISION, KEY_READ | KEY_WRITE, sid_world);
    ok(ret, "AddAccessAllowedAce failed\n");

    /* Set up SACL with Medium mandatory label and SYSTEM_MANDATORY_LABEL_NO_WRITE_UP */
    ret = InitializeAcl((ACL *)sacl_buf, sizeof(sacl_buf), ACL_REVISION);
    ok(ret, "InitializeAcl sacl failed\n");
    ret = pAddMandatoryAce((ACL *)sacl_buf, ACL_REVISION, 0, SYSTEM_MANDATORY_LABEL_NO_WRITE_UP, &medium_level);
    ok(ret, "AddMandatoryAce failed\n");

    /* Build SD */
    ret = InitializeSecurityDescriptor(&sd, SECURITY_DESCRIPTOR_REVISION);
    ok(ret, "InitializeSecurityDescriptor failed\n");
    ret = SetSecurityDescriptorOwner(&sd, sid_world, FALSE);
    ok(ret, "SetSecurityDescriptorOwner failed\n");
    ret = SetSecurityDescriptorGroup(&sd, sid_world, FALSE);
    ok(ret, "SetSecurityDescriptorGroup failed\n");
    ret = SetSecurityDescriptorDacl(&sd, TRUE, (ACL *)dacl_buf, FALSE);
    ok(ret, "SetSecurityDescriptorDacl failed\n");
    ret = SetSecurityDescriptorSacl(&sd, TRUE, (ACL *)sacl_buf, FALSE);
    ok(ret, "SetSecurityDescriptorSacl failed\n");

    /* 1. Medium (normal) token: should have KEY_WRITE access */
    memset(priv_set_buf, 0, sizeof(priv_set_buf));
    priv_set->PrivilegeCount = 16;
    priv_set_len = sizeof(priv_set_buf);
    access = access_status = 0;
    ret = AccessCheck(&sd, token, KEY_WRITE, &mapping, priv_set, &priv_set_len, &access, &access_status);
    ok(ret, "AccessCheck failed with %lu\n", GetLastError());
    ok(access_status && access == KEY_WRITE, "expected KEY_WRITE granted for Medium token, got status %d, access %#lx\n",
       access_status, access);

    /* Lower token integrity level to Low (0x1000) */
    memset(tml_buf, 0, sizeof(tml_buf));
    tml = (TOKEN_MANDATORY_LABEL *)tml_buf;
    tml->Label.Attributes = SE_GROUP_INTEGRITY;
    tml->Label.Sid = (PSID)(tml + 1);
    sid = (SID *)tml->Label.Sid;
    sid->Revision = SID_REVISION;
    sid->SubAuthorityCount = 1;
    sid->IdentifierAuthority = sia_ml;
    sid->SubAuthority[0] = SECURITY_MANDATORY_LOW_RID;

    ret = SetTokenInformation(token, TokenIntegrityLevel, tml_buf, sizeof(TOKEN_MANDATORY_LABEL) + GetLengthSid(sid));
    ok(ret, "SetTokenInformation(Low) failed with error %lu\n", GetLastError());

    /* 2. Low token on Medium object: KEY_READ should SUCCEED */
    memset(priv_set_buf, 0, sizeof(priv_set_buf));
    priv_set->PrivilegeCount = 16;
    priv_set_len = sizeof(priv_set_buf);
    access = access_status = 0;
    ret = AccessCheck(&sd, token, KEY_READ, &mapping, priv_set, &priv_set_len, &access, &access_status);
    ok(ret, "AccessCheck failed with %lu\n", GetLastError());
    ok(access_status && access == KEY_READ, "expected KEY_READ granted for Low token, got status %d, access %#lx\n",
       access_status, access);

    /* 3. Low token on Medium object: KEY_WRITE MUST BE DENIED by NO_WRITE_UP */
    memset(priv_set_buf, 0, sizeof(priv_set_buf));
    priv_set->PrivilegeCount = 16;
    priv_set_len = sizeof(priv_set_buf);
    access = access_status = 0;
    ret = AccessCheck(&sd, token, KEY_WRITE, &mapping, priv_set, &priv_set_len, &access, &access_status);
    ok(ret, "AccessCheck call returned %d with error %lu\n", ret, GetLastError());
    ok(!access_status, "expected KEY_WRITE DENIED for Low token by NO_WRITE_UP, but access was granted!\n");

    CloseHandle(token);
    FreeSid(sid_world);
}

static void test_restricted_token_access_check(void)
{
    HANDLE process_token, r_token, imp_token;
    BOOL ret, access_status;
    DWORD access, priv_set_len;
    BYTE priv_set_buf[FIELD_OFFSET(PRIVILEGE_SET, Privilege[16])];
    PRIVILEGE_SET *priv_set = (PRIVILEGE_SET *)priv_set_buf;
    SECURITY_DESCRIPTOR sd;
    char dacl_buf[256];
    static SID_IDENTIFIER_AUTHORITY sia_world = {SECURITY_WORLD_SID_AUTHORITY};
    static SID_IDENTIFIER_AUTHORITY sia_nt = {SECURITY_NT_AUTHORITY};
    PSID sid_world = NULL, sid_res = NULL;
    SID_AND_ATTRIBUTES restrict_sids[1];
    GENERIC_MAPPING mapping = {KEY_READ, KEY_WRITE, KEY_EXECUTE, KEY_ALL_ACCESS};

    ret = OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &process_token);
    ok(ret, "OpenProcessToken failed\n");

    ret = AllocateAndInitializeSid(&sia_world, 1, SECURITY_WORLD_RID, 0, 0, 0, 0, 0, 0, 0, &sid_world);
    ok(ret, "AllocateAndInitializeSid world failed\n");
    ret = AllocateAndInitializeSid(&sia_nt, 1, SECURITY_RESTRICTED_CODE_RID, 0, 0, 0, 0, 0, 0, 0, &sid_res);
    ok(ret, "AllocateAndInitializeSid res failed\n");

    /* Create restricted token restricting to RESTRICTED_CODE SID */
    restrict_sids[0].Sid = sid_res;
    restrict_sids[0].Attributes = 0;

    r_token = NULL;
    ret = CreateRestrictedToken(process_token, 0, 0, NULL, 0, NULL, 1, restrict_sids, &r_token);
    CloseHandle(process_token);
    ok(ret, "CreateRestrictedToken failed\n");

    ret = DuplicateToken(r_token, SecurityImpersonation, &imp_token);
    CloseHandle(r_token);
    ok(ret, "DuplicateToken failed\n");

    /* Case A: DACL only grants KEY_READ to World (not to RESTRICTED_CODE) */
    ret = InitializeAcl((ACL *)dacl_buf, sizeof(dacl_buf), ACL_REVISION);
    ok(ret, "InitializeAcl failed\n");
    ret = AddAccessAllowedAce((ACL *)dacl_buf, ACL_REVISION, KEY_READ, sid_world);
    ok(ret, "AddAccessAllowedAce failed\n");

    ret = InitializeSecurityDescriptor(&sd, SECURITY_DESCRIPTOR_REVISION);
    ok(ret, "InitializeSecurityDescriptor failed\n");
    ret = SetSecurityDescriptorOwner(&sd, sid_world, FALSE);
    ok(ret, "SetSecurityDescriptorOwner failed\n");
    ret = SetSecurityDescriptorGroup(&sd, sid_world, FALSE);
    ok(ret, "SetSecurityDescriptorGroup failed\n");
    ret = SetSecurityDescriptorDacl(&sd, TRUE, (ACL *)dacl_buf, FALSE);
    ok(ret, "SetSecurityDescriptorDacl failed\n");

    /* Both normal groups AND restricting SIDs must grant access.
     * World is in normal groups, but restricting SIDs contains only RESTRICTED_CODE.
     * So restricting check will find NO match in DACL and access MUST be denied! */
    memset(priv_set_buf, 0, sizeof(priv_set_buf));
    priv_set->PrivilegeCount = 16;
    priv_set_len = sizeof(priv_set_buf);
    access = access_status = 0;
    ret = AccessCheck(&sd, imp_token, KEY_READ, &mapping, priv_set, &priv_set_len, &access, &access_status);
    ok(ret, "AccessCheck call returned %d with %lu\n", ret, GetLastError());
    ok(!access_status, "expected AccessCheck DENIED because restricting SID is not in DACL\n");

    /* Case B: Add RESTRICTED_CODE to DACL with KEY_READ */
    ret = AddAccessAllowedAce((ACL *)dacl_buf, ACL_REVISION, KEY_READ, sid_res);
    ok(ret, "AddAccessAllowedAce for sid_res failed\n");
    ret = SetSecurityDescriptorDacl(&sd, TRUE, (ACL *)dacl_buf, FALSE);
    ok(ret, "SetSecurityDescriptorDacl failed\n");

    /* Now both World (in normal groups) and RESTRICTED_CODE (in restricting SIDs) are granted KEY_READ */
    memset(priv_set_buf, 0, sizeof(priv_set_buf));
    priv_set->PrivilegeCount = 16;
    priv_set_len = sizeof(priv_set_buf);
    access = access_status = 0;
    ret = AccessCheck(&sd, imp_token, KEY_READ, &mapping, priv_set, &priv_set_len, &access, &access_status);
    ok(ret, "AccessCheck call returned %d with %lu\n", ret, GetLastError());
    ok(access_status && access == KEY_READ,
       "expected KEY_READ granted when both normal and restricting SIDs match, got status %d, access %#lx\n",
       access_status, access);

    /* Case C: DACL contains ACCESS_DENIED_ACE for restricting SID preceding an ALLOW ACE.
     * Deny ACE on restricting SID must deny access! */
    ret = InitializeAcl((ACL *)dacl_buf, sizeof(dacl_buf), ACL_REVISION);
    ok(ret, "InitializeAcl failed\n");
    ret = AddAccessDeniedAce((ACL *)dacl_buf, ACL_REVISION, KEY_READ, sid_res);
    ok(ret, "AddAccessDeniedAce for sid_res failed\n");
    ret = AddAccessAllowedAce((ACL *)dacl_buf, ACL_REVISION, KEY_READ, sid_res);
    ok(ret, "AddAccessAllowedAce for sid_res failed\n");
    ret = AddAccessAllowedAce((ACL *)dacl_buf, ACL_REVISION, KEY_READ, sid_world);
    ok(ret, "AddAccessAllowedAce for sid_world failed\n");
    ret = SetSecurityDescriptorDacl(&sd, TRUE, (ACL *)dacl_buf, FALSE);
    ok(ret, "SetSecurityDescriptorDacl failed\n");

    memset(priv_set_buf, 0, sizeof(priv_set_buf));
    priv_set->PrivilegeCount = 16;
    priv_set_len = sizeof(priv_set_buf);
    access = access_status = 0;
    ret = AccessCheck(&sd, imp_token, KEY_READ, &mapping, priv_set, &priv_set_len, &access, &access_status);
    ok(ret, "AccessCheck call returned %d with %lu\n", ret, GetLastError());
    ok(!access_status, "expected AccessCheck DENIED due to ACCESS_DENIED_ACE on restricting SID\n");

    CloseHandle(imp_token);
    FreeSid(sid_world);
    FreeSid(sid_res);
}

static void test_restricted_sid_intersection(void)
{
    HANDLE process_token, token1, token2, token3;
    BOOL ret, is_restricted;
    DWORD size;
    static SID_IDENTIFIER_AUTHORITY sia_nt = {SECURITY_NT_AUTHORITY};
    PSID sid1 = NULL, sid2 = NULL, sid3 = NULL;
    SID_AND_ATTRIBUTES sids_initial[2];
    SID_AND_ATTRIBUTES sids_second[2];
    SID_AND_ATTRIBUTES sids_third[1];
    TOKEN_GROUPS *r_groups;

    ret = OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &process_token);
    ok(ret, "OpenProcessToken failed\n");

    ret = AllocateAndInitializeSid(&sia_nt, 1, SECURITY_RESTRICTED_CODE_RID, 0, 0, 0, 0, 0, 0, 0, &sid1);
    ok(ret, "AllocateAndInitializeSid sid1 failed\n");
    ret = AllocateAndInitializeSid(&sia_nt, 1, SECURITY_LOCAL_RID, 0, 0, 0, 0, 0, 0, 0, &sid2);
    ok(ret, "AllocateAndInitializeSid sid2 failed\n");
    ret = AllocateAndInitializeSid(&sia_nt, 1, SECURITY_ANONYMOUS_LOGON_RID, 0, 0, 0, 0, 0, 0, 0, &sid3);
    ok(ret, "AllocateAndInitializeSid sid3 failed\n");

    /* Create token1 with {sid1, sid2} */
    sids_initial[0].Sid = sid1;
    sids_initial[0].Attributes = 0;
    sids_initial[1].Sid = sid2;
    sids_initial[1].Attributes = 0;

    ret = CreateRestrictedToken(process_token, 0, 0, NULL, 0, NULL, 2, sids_initial, &token1);
    ok(ret, "CreateRestrictedToken token1 failed with error %lu\n", GetLastError());
    CloseHandle(process_token);

    /* Verify token1 has 2 restricting SIDs */
    ret = GetTokenInformation(token1, TokenRestrictedSids, NULL, 0, &size);
    ok(!ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER, "expected ERROR_INSUFFICIENT_BUFFER\n");
    r_groups = malloc(size);
    ret = GetTokenInformation(token1, TokenRestrictedSids, r_groups, size, &size);
    ok(ret, "GetTokenInformation token1 failed\n");
    ok(r_groups->GroupCount == 2, "expected 2 restricting SIDs in token1, got %lu\n", r_groups->GroupCount);
    free(r_groups);

    /* Filter token1 with {sid2, sid3}. The intersection must be {sid2}. Never union to {sid1, sid2, sid3} */
    sids_second[0].Sid = sid2;
    sids_second[0].Attributes = 0;
    sids_second[1].Sid = sid3;
    sids_second[1].Attributes = 0;

    ret = CreateRestrictedToken(token1, 0, 0, NULL, 0, NULL, 2, sids_second, &token2);
    ok(ret, "CreateRestrictedToken token2 failed with error %lu\n", GetLastError());

    ret = GetTokenInformation(token2, TokenRestrictedSids, NULL, 0, &size);
    ok(!ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER, "expected ERROR_INSUFFICIENT_BUFFER\n");
    r_groups = malloc(size);
    ret = GetTokenInformation(token2, TokenRestrictedSids, r_groups, size, &size);
    ok(ret, "GetTokenInformation token2 failed\n");
    ok(r_groups->GroupCount == 1, "expected 1 restricting SID (intersection), got %lu\n", r_groups->GroupCount);
    if (r_groups->GroupCount == 1)
    {
        ok(EqualSid(r_groups->Groups[0].Sid, sid2), "expected restricting SID to be sid2\n");
    }
    free(r_groups);
    CloseHandle(token2);

    /* Filter token1 with {sid3} (completely disjoint from {sid1, sid2}).
     * Must remain restricted with an unmatchable restricting SID (S-1-0-0 / null SID), NOT revert to unrestricted! */
    sids_third[0].Sid = sid3;
    sids_third[0].Attributes = 0;

    ret = CreateRestrictedToken(token1, 0, 0, NULL, 0, NULL, 1, sids_third, &token3);
    ok(ret, "CreateRestrictedToken token3 failed with error %lu\n", GetLastError());

    is_restricted = FALSE;
    if (get_token_is_restricted(token3, &is_restricted))
        ok(is_restricted, "token3 must remain restricted when filtering sets are disjoint\n");

    ret = GetTokenInformation(token3, TokenRestrictedSids, NULL, 0, &size);
    ok(!ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER, "expected ERROR_INSUFFICIENT_BUFFER\n");
    r_groups = malloc(size);
    ret = GetTokenInformation(token3, TokenRestrictedSids, r_groups, size, &size);
    ok(ret, "GetTokenInformation token3 failed\n");
    ok(r_groups->GroupCount == 1, "expected 1 restricting SID (null_sid), got %lu\n", r_groups->GroupCount);
    if (r_groups->GroupCount == 1)
    {
        static SID_IDENTIFIER_AUTHORITY sia_null = {SECURITY_NULL_SID_AUTHORITY};
        PSID sid_null = NULL;
        AllocateAndInitializeSid(&sia_null, 1, SECURITY_NULL_RID, 0, 0, 0, 0, 0, 0, 0, &sid_null);
        ok(EqualSid(r_groups->Groups[0].Sid, sid_null), "expected null SID (S-1-0-0)\n");
        FreeSid(sid_null);
    }
    free(r_groups);

    CloseHandle(token1);
    CloseHandle(token3);
    FreeSid(sid1);
    FreeSid(sid2);
    FreeSid(sid3);
}

static void test_restricted_token_empty_intersection_access_check(void)
{
    HANDLE process_token, base_token, r_token, imp_token;
    BOOL ret, is_restricted, access_status;
    DWORD size, access, priv_set_len;
    BYTE priv_set_buf[FIELD_OFFSET(PRIVILEGE_SET, Privilege[16])];
    PRIVILEGE_SET *priv_set = (PRIVILEGE_SET *)priv_set_buf;
    SECURITY_DESCRIPTOR sd;
    char dacl_buf[256];
    static SID_IDENTIFIER_AUTHORITY sia_world = {SECURITY_WORLD_SID_AUTHORITY};
    static SID_IDENTIFIER_AUTHORITY sia_nt = {SECURITY_NT_AUTHORITY};
    PSID sid_world = NULL, sid_a = NULL, sid_b = NULL;
    SID_AND_ATTRIBUTES sids_a[1], sids_b[1];
    GENERIC_MAPPING mapping = {KEY_READ, KEY_WRITE, KEY_EXECUTE, KEY_ALL_ACCESS};

    ret = OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &process_token);
    ok(ret, "OpenProcessToken failed\n");

    ret = AllocateAndInitializeSid(&sia_world, 1, SECURITY_WORLD_RID, 0, 0, 0, 0, 0, 0, 0, &sid_world);
    ok(ret, "AllocateAndInitializeSid world failed\n");
    ret = AllocateAndInitializeSid(&sia_nt, 1, SECURITY_RESTRICTED_CODE_RID, 0, 0, 0, 0, 0, 0, 0, &sid_a);
    ok(ret, "AllocateAndInitializeSid sid_a failed\n");
    ret = AllocateAndInitializeSid(&sia_nt, 1, SECURITY_ANONYMOUS_LOGON_RID, 0, 0, 0, 0, 0, 0, 0, &sid_b);
    ok(ret, "AllocateAndInitializeSid sid_b failed\n");

    /* Base restricted token restricting to {sid_a}. */
    sids_a[0].Sid = sid_a;
    sids_a[0].Attributes = 0;
    base_token = NULL;
    ret = CreateRestrictedToken(process_token, 0, 0, NULL, 0, NULL, 1, sids_a, &base_token);
    CloseHandle(process_token);
    ok(ret, "CreateRestrictedToken base failed with error %lu\n", GetLastError());

    /* Filter the base token with a completely disjoint set {sid_b}. The intersection is empty, so
     * the result must stay restricted with an unmatchable (null) restricting SID -- i.e. an
     * effectively empty restricting set that can match no granting ACE. */
    sids_b[0].Sid = sid_b;
    sids_b[0].Attributes = 0;
    r_token = NULL;
    ret = CreateRestrictedToken(base_token, 0, 0, NULL, 0, NULL, 1, sids_b, &r_token);
    CloseHandle(base_token);
    ok(ret, "CreateRestrictedToken filter failed with error %lu\n", GetLastError());

    is_restricted = FALSE;
    if (get_token_is_restricted(r_token, &is_restricted))
        ok(is_restricted, "expected token to remain restricted after disjoint filter\n");

    ret = DuplicateToken(r_token, SecurityImpersonation, &imp_token);
    CloseHandle(r_token);
    ok(ret, "DuplicateToken failed\n");

    /* DACL grants KEY_READ to World only. The unmatchable restricting SID intersects no granting ACE,
     * so the restricted pass must fail closed and deny access even if a normal group could match. */
    ret = InitializeAcl((ACL *)dacl_buf, sizeof(dacl_buf), ACL_REVISION);
    ok(ret, "InitializeAcl failed\n");
    ret = AddAccessAllowedAce((ACL *)dacl_buf, ACL_REVISION, KEY_READ, sid_world);
    ok(ret, "AddAccessAllowedAce failed\n");

    ret = InitializeSecurityDescriptor(&sd, SECURITY_DESCRIPTOR_REVISION);
    ok(ret, "InitializeSecurityDescriptor failed\n");
    ret = SetSecurityDescriptorOwner(&sd, sid_world, FALSE);
    ok(ret, "SetSecurityDescriptorOwner failed\n");
    ret = SetSecurityDescriptorGroup(&sd, sid_world, FALSE);
    ok(ret, "SetSecurityDescriptorGroup failed\n");
    ret = SetSecurityDescriptorDacl(&sd, TRUE, (ACL *)dacl_buf, FALSE);
    ok(ret, "SetSecurityDescriptorDacl failed\n");

    memset(priv_set_buf, 0, sizeof(priv_set_buf));
    priv_set->PrivilegeCount = 16;
    priv_set_len = sizeof(priv_set_buf);
    access = access_status = 0;
    ret = AccessCheck(&sd, imp_token, KEY_READ, &mapping, priv_set, &priv_set_len, &access, &access_status);
    ok(ret, "AccessCheck call returned %d with error %lu\n", ret, GetLastError());
    ok(!access_status,
       "expected AccessCheck DENIED: restricted token whose restricting SIDs match no granting ACE must fail closed\n");

    CloseHandle(imp_token);
    FreeSid(sid_world);
    FreeSid(sid_a);
    FreeSid(sid_b);
}


static void test_claim_security_attributes(void)
{
    HANDLE token;
    BOOL ret;
    DWORD ret_len = 0;
    CLAIM_SECURITY_ATTRIBUTES_INFORMATION claims;

    ret = OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token);
    ok(ret, "OpenProcessToken failed with %lu\n", GetLastError());

    /* Test TokenUserClaimAttributes (33) */
    SetLastError(0xdeadbeef);
    ret = GetTokenInformation(token, (TOKEN_INFORMATION_CLASS)33, NULL, 0, &ret_len);
    ok(!ret, "expected GetTokenInformation to fail with empty buffer\n");
    ok(GetLastError() == ERROR_INSUFFICIENT_BUFFER, "expected ERROR_INSUFFICIENT_BUFFER, got %lu\n", GetLastError());
    ok(ret_len >= sizeof(DWORD) * 3, "expected ret_len >= 12, got %lu\n", ret_len);

    memset(&claims, 0xcc, sizeof(claims));
    ret = GetTokenInformation(token, (TOKEN_INFORMATION_CLASS)33, &claims, sizeof(claims), &ret_len);
    ok(ret, "GetTokenInformation(TokenUserClaimAttributes) failed with %lu\n", GetLastError());
    ok(claims.Version == 1, "expected Version 1, got %u\n", claims.Version);
    ok(claims.AttributeCount == 0, "expected AttributeCount 0, got %lu\n", claims.AttributeCount);
    ok(claims.Attribute.pAttributeV1 == NULL, "expected NULL pAttributeV1\n");

    /* Test TokenSecurityAttributes (39) */
    ret_len = 0;
    SetLastError(0xdeadbeef);
    ret = GetTokenInformation(token, (TOKEN_INFORMATION_CLASS)39, NULL, 0, &ret_len);
    ok(!ret, "expected GetTokenInformation to fail with empty buffer\n");
    ok(GetLastError() == ERROR_INSUFFICIENT_BUFFER, "expected ERROR_INSUFFICIENT_BUFFER, got %lu\n", GetLastError());
    ok(ret_len >= sizeof(DWORD) * 3, "expected ret_len >= 12, got %lu\n", ret_len);

    memset(&claims, 0xcc, sizeof(claims));
    ret = GetTokenInformation(token, (TOKEN_INFORMATION_CLASS)39, &claims, sizeof(claims), &ret_len);
    ok(ret, "GetTokenInformation(TokenSecurityAttributes) failed with %lu\n", GetLastError());
    ok(claims.Version == 1, "expected Version 1, got %u\n", claims.Version);
    ok(claims.AttributeCount == 0, "expected AttributeCount 0, got %lu\n", claims.AttributeCount);
    ok(claims.Attribute.pAttributeV1 == NULL, "expected NULL pAttributeV1\n");

    CloseHandle(token);
}

static void test_revoke_access_acl(void)
{
    BYTE acl_buf[256];
    PACL acl = (PACL)acl_buf;
    PACL new_acl = NULL;
    PSID sid_world = NULL;
    SID_IDENTIFIER_AUTHORITY world_auth = { SECURITY_WORLD_SID_AUTHORITY };
    EXPLICIT_ACCESS_W ea;
    DWORD res;
    BOOL ret;

    ret = AllocateAndInitializeSid(&world_auth, 1, SECURITY_WORLD_RID, 0, 0, 0, 0, 0, 0, 0, &sid_world);
    ok(ret, "AllocateAndInitializeSid failed\n");

    ret = InitializeAcl(acl, sizeof(acl_buf), ACL_REVISION);
    ok(ret, "InitializeAcl failed\n");
    ret = AddAccessAllowedAce(acl, ACL_REVISION, GENERIC_ALL, sid_world);
    ok(ret, "AddAccessAllowedAce failed\n");
    ok(acl->AceCount == 1, "expected AceCount 1\n");

    memset(&ea, 0, sizeof(ea));
    ea.grfAccessPermissions = GENERIC_ALL;
    ea.grfAccessMode = REVOKE_ACCESS;
    ea.grfInheritance = NO_INHERITANCE;
    ea.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    ea.Trustee.TrusteeType = TRUSTEE_IS_WELL_KNOWN_GROUP;
    ea.Trustee.ptstrName = (LPWSTR)sid_world;

    res = SetEntriesInAclW(1, &ea, acl, &new_acl);
    ok(res == ERROR_SUCCESS, "SetEntriesInAclW failed with %lu\n", res);
    ok(new_acl != NULL, "expected valid new_acl\n");
    if (new_acl)
    {
        ok(new_acl->AceCount == 0, "expected AceCount 0 after REVOKE_ACCESS, got %u\n", new_acl->AceCount);
        LocalFree(new_acl);
    }

    FreeSid(sid_world);
}

/* The linked token of a limited (filtered) token must not be usable as an identity by a non-elevated caller.
 * Expected values were measured on Windows 10.0.26300 (docs/ELEVATION_BOUNDARY_PLAN.md). Wine enforces this only
 * while an elevation helper is configured (HKLM\Software\Wine\Elevation\Helper, 64-bit view); without one it keeps
 * the stock behaviour that shell32, msi and the loader rely on. */
static void check_linked_token_routes( BOOL enforced )
{
    PROCESS_INFORMATION pi = {0};
    STARTUPINFOA si = {0};
    TOKEN_LINKED_TOKEN linked = {0};
    SECURITY_IMPERSONATION_LEVEL level;
    HANDLE token, copy;
    TOKEN_TYPE type;
    DWORD size, error;
    char cmd[MAX_PATH + 16];
    HANDLE file, process_token;
    BOOL ret;

    ret = OpenProcessToken( GetCurrentProcess(), TOKEN_ALL_ACCESS, &token );
    ok( ret, "OpenProcessToken failed, error %lu\n", GetLastError() );
    ret = GetTokenInformation( token, TokenLinkedToken, &linked, sizeof(linked), &size );
    ok( ret, "got error %lu\n", GetLastError() );
    if (!ret) goto done;

    ret = GetTokenInformation( linked.LinkedToken, TokenType, &type, sizeof(type), &size );
    ok( ret && type == TokenImpersonation, "got type %d, error %lu\n", type, GetLastError() );
    ret = GetTokenInformation( linked.LinkedToken, TokenImpersonationLevel, &level, sizeof(level), &size );
    ok( ret && level == SecurityIdentification, "got level %d, error %lu\n", level, GetLastError() );

    /* raising it to impersonation is refused everywhere */
    SetLastError( 0xdeadbeef );
    ret = DuplicateTokenEx( linked.LinkedToken, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenImpersonation, &copy );
    error = GetLastError();
    ok( !ret, "DuplicateTokenEx succeeded\n" );
    ok( error == ERROR_BAD_IMPERSONATION_LEVEL, "got error %lu\n", error );

    /* it cannot be turned into a primary token */
    SetLastError( 0xdeadbeef );
    ret = DuplicateTokenEx( linked.LinkedToken, MAXIMUM_ALLOWED, NULL, SecurityIdentification, TokenPrimary, &copy );
    error = GetLastError();
    todo_wine_if(!enforced) ok( !ret, "DuplicateTokenEx succeeded\n" );
    todo_wine_if(!enforced) ok( error == ERROR_BAD_IMPERSONATION_LEVEL || broken(ret), "got error %lu\n", error );
    if (ret) CloseHandle( copy );

    /* nor used to start a process */
    GetSystemDirectoryA( cmd, sizeof(cmd) );
    strcat( cmd, "\\cmd.exe /c exit 0" );
    si.cb = sizeof(si);
    SetLastError( 0xdeadbeef );
    ret = CreateProcessAsUserA( linked.LinkedToken, NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi );
    error = GetLastError();
    todo_wine_if(!enforced) ok( !ret, "CreateProcessAsUserA succeeded\n" );
    todo_wine_if(!enforced) ok( error == ERROR_BAD_IMPERSONATION_LEVEL || broken(ret), "got error %lu\n", error );
    if (ret)
    {
        WaitForSingleObject( pi.hProcess, 10000 );
        CloseHandle( pi.hProcess );
        CloseHandle( pi.hThread );
    }

    /* and impersonating it opens no objects */
    ret = SetThreadToken( NULL, linked.LinkedToken );
    ok( ret, "SetThreadToken failed, error %lu\n", GetLastError() );
    if (ret)
    {
        GetSystemDirectoryA( cmd, sizeof(cmd) );
        strcat( cmd, "\\kernel32.dll" );
        SetLastError( 0xdeadbeef );
        file = CreateFileA( cmd, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL );
        error = GetLastError();
        todo_wine_if(!enforced) ok( file == INVALID_HANDLE_VALUE, "CreateFileA succeeded\n" );
        todo_wine_if(!enforced) ok( error == ERROR_BAD_IMPERSONATION_LEVEL || broken(file != INVALID_HANDLE_VALUE),
                                    "got error %lu\n", error );
        if (file != INVALID_HANDLE_VALUE) CloseHandle( file );

        SetLastError( 0xdeadbeef );
        ret = OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &process_token );
        error = GetLastError();
        todo_wine_if(!enforced) ok( !ret, "OpenProcessToken succeeded\n" );
        todo_wine_if(!enforced) ok( error == ERROR_BAD_IMPERSONATION_LEVEL || broken(ret), "got error %lu\n", error );
        if (ret) CloseHandle( process_token );
        RevertToSelf();
    }

    /* the caller's own token is always usable */
    ret = DuplicateTokenEx( token, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenImpersonation, &copy );
    ok( ret, "DuplicateTokenEx failed, error %lu\n", GetLastError() );
    if (ret)
    {
        GetSystemDirectoryA( cmd, sizeof(cmd) );
        strcat( cmd, "\\cmd.exe /c exit 0" );
        ret = CreateProcessAsUserA( copy, NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi );
        ok( ret || broken(GetLastError() == ERROR_PRIVILEGE_NOT_HELD), "CreateProcessAsUserA failed, error %lu\n",
            GetLastError() );
        if (ret)
        {
            WaitForSingleObject( pi.hProcess, 10000 );
            CloseHandle( pi.hProcess );
            CloseHandle( pi.hThread );
        }
        CloseHandle( copy );
    }

    CloseHandle( linked.LinkedToken );
done:
    CloseHandle( token );
}

static void test_linked_token_routes(void)
{
    static const char helper[] = "C:\\windows\\system32\\wine-test-helper-never-run.exe";
    TOKEN_ELEVATION_TYPE elevation;
    HKEY key;
    DWORD size, old_type = 0, old_size = 0, res;
    BYTE old_value[MAX_PATH];
    BOOL ret, had_value;
    HANDLE token;

    if (!OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &token )) return;
    ret = GetTokenInformation( token, TokenElevationType, &elevation, sizeof(elevation), &size );
    CloseHandle( token );
    if (!ret || elevation != TokenElevationTypeLimited)
    {
        skip( "needs a limited token\n" );
        return;
    }

    /* native Windows and a stock Wine prefix: no helper, so no enforcement */
    check_linked_token_routes( !strcmp( winetest_platform, "windows" ) );

    if (!strcmp( winetest_platform, "windows" )) return;

    res = RegCreateKeyExA( HKEY_LOCAL_MACHINE, "Software\\Wine\\Elevation", 0, NULL, 0,
                           KEY_QUERY_VALUE | KEY_SET_VALUE | KEY_WOW64_64KEY, NULL, &key, NULL );
    if (res)
    {
        skip( "cannot configure an elevation helper: %lu\n", res );
        return;
    }
    old_size = sizeof(old_value);
    had_value = !RegQueryValueExA( key, "Helper", NULL, &old_type, old_value, &old_size );
    res = RegSetValueExA( key, "Helper", 0, REG_SZ, (const BYTE *)helper, sizeof(helper) );
    ok( !res, "RegSetValueExA failed: %lu\n", res );

    check_linked_token_routes( TRUE );

    if (had_value) RegSetValueExA( key, "Helper", 0, old_type, old_value, old_size );
    else RegDeleteValueA( key, "Helper" );
    RegCloseKey( key );
}

static void test_regkey_descriptor_handle_access(void)
{
    static const WCHAR pathW[] = L"Software\\WineTestKeyWriteDacl";
    static const REGSAM sams[] = { KEY_WRITE, KEY_READ, KEY_SET_VALUE, KEY_READ | KEY_WRITE, WRITE_DAC };
    PSECURITY_DESCRIPTOR sd;
    PACL dacl;
    HKEY key, key2;
    DWORD disp;
    unsigned int i;
    LONG res;

    /* Chromium's updater creates a key with KEY_WRITE and then changes its DACL through the handle. */
    res = RegCreateKeyExW( HKEY_CURRENT_USER, pathW, 0, NULL, 0, KEY_WRITE, NULL, &key, &disp );
    ok( !res, "got %ld\n", res );
    if (res) return;

    res = GetSecurityInfo( key, SE_REGISTRY_KEY, DACL_SECURITY_INFORMATION, NULL, NULL, &dacl, NULL, &sd );
    ok( !res, "got %ld\n", res );
    if (!res)
    {
        res = SetSecurityInfo( key, SE_REGISTRY_KEY, DACL_SECURITY_INFORMATION, NULL, NULL, dacl, NULL );
        ok( !res, "got %ld\n", res );
        LocalFree( sd );
    }
    RegCloseKey( key );

    /* the access of the handle does not matter for the descriptor of a registry key */
    for (i = 0; i < ARRAY_SIZE(sams); i++)
    {
        res = RegOpenKeyExW( HKEY_CURRENT_USER, pathW, 0, sams[i], &key2 );
        ok( !res, "access %#lx: got %ld\n", sams[i], res );
        if (res) continue;
        res = GetSecurityInfo( key2, SE_REGISTRY_KEY, DACL_SECURITY_INFORMATION, NULL, NULL, &dacl, NULL, &sd );
        ok( !res, "access %#lx: got %ld\n", sams[i], res );
        if (!res)
        {
            res = SetSecurityInfo( key2, SE_REGISTRY_KEY, DACL_SECURITY_INFORMATION, NULL, NULL, dacl, NULL );
            ok( !res, "access %#lx: got %ld\n", sams[i], res );
            LocalFree( sd );
        }
        RegCloseKey( key2 );
    }

    RegDeleteKeyW( HKEY_CURRENT_USER, pathW );
}

static SECURITY_IMPERSONATION_LEVEL thread_token_level(void)
{
    SECURITY_IMPERSONATION_LEVEL level = -1;
    HANDLE token;
    DWORD size;

    if (!OpenThreadToken( GetCurrentThread(), TOKEN_QUERY, TRUE, &token )) return -1;
    GetTokenInformation( token, TokenImpersonationLevel, &level, sizeof(level), &size );
    CloseHandle( token );
    return level;
}

/* run at Low integrity: the token of the Medium parent may be opened and duplicated, but impersonating it gives an
 * identification token only (measured on Windows 11) */
static void test_impersonation_cap_child( DWORD pid )
{
    HANDLE process, token, copy;
    BOOL ret;

    process = OpenProcess( PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid );
    ok( process != NULL, "OpenProcess failed with error %lu\n", GetLastError() );
    if (!process) return;
    /* a TOKEN_QUERY handle, upgraded with DuplicateHandle (Windows grants the same rights directly) */
    ret = OpenProcessToken( process, TOKEN_QUERY, &copy );
    ok( ret, "OpenProcessToken failed with error %lu\n", GetLastError() );
    CloseHandle( process );
    if (!ret) return;
    ret = DuplicateHandle( GetCurrentProcess(), copy, GetCurrentProcess(), &token, TOKEN_QUERY | TOKEN_DUPLICATE,
                           FALSE, 0 );
    ok( ret, "DuplicateHandle failed with error %lu\n", GetLastError() );
    CloseHandle( copy );
    if (!ret) return;

    ret = DuplicateTokenEx( token, TOKEN_QUERY | TOKEN_IMPERSONATE, NULL, SecurityImpersonation, TokenImpersonation,
                            &copy );
    ok( ret, "DuplicateTokenEx failed with error %lu\n", GetLastError() );
    if (ret)
    {
        ret = SetThreadToken( NULL, copy );
        ok( ret, "SetThreadToken failed with error %lu\n", GetLastError() );
        ok( thread_token_level() == SecurityIdentification, "got level %d\n", thread_token_level() );
        RevertToSelf();
        CloseHandle( copy );
    }

    ret = ImpersonateLoggedOnUser( token );
    ok( ret, "ImpersonateLoggedOnUser failed with error %lu\n", GetLastError() );
    ok( thread_token_level() == SecurityIdentification, "got level %d\n", thread_token_level() );
    RevertToSelf();
    CloseHandle( token );
}

/* a Low integrity process must not impersonate a token of higher integrity (Windows' SeTokenCanImpersonate) */
static void test_impersonation_cap(void)
{
    static SID low_level = {SID_REVISION, 1, {SECURITY_MANDATORY_LABEL_AUTHORITY}, {SECURITY_MANDATORY_LOW_RID}};
    TOKEN_MANDATORY_LABEL label = {{0}};
    PROCESS_INFORMATION info;
    STARTUPINFOA startup;
    HANDLE token, low;
    char cmd[MAX_PATH + 64];
    BOOL ret;

    ret = OpenProcessToken( GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ADJUST_DEFAULT |
                            TOKEN_ASSIGN_PRIMARY, &token );
    ok( ret, "OpenProcessToken failed with error %lu\n", GetLastError() );
    ret = DuplicateTokenEx( token, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenPrimary, &low );
    ok( ret, "DuplicateTokenEx failed with error %lu\n", GetLastError() );
    CloseHandle( token );
    if (!ret) return;
    label.Label.Attributes = SE_GROUP_INTEGRITY;
    label.Label.Sid = &low_level;
    ret = SetTokenInformation( low, TokenIntegrityLevel, &label, sizeof(label) + GetLengthSid( &low_level ) );
    ok( ret, "SetTokenInformation failed with error %lu\n", GetLastError() );

    memset( &startup, 0, sizeof(startup) );
    startup.cb = sizeof(startup);
    sprintf( cmd, "%s security impersonation_cap %lu", myARGV[0], GetCurrentProcessId() );
    ret = CreateProcessAsUserA( low, NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &startup, &info );
    ok( ret, "CreateProcessAsUser failed with error %lu\n", GetLastError() );
    if (ret) wait_child_process( &info );
    CloseHandle( low );
}

static int token_privilege_state( HANDLE token, const char *name )  /* 0 absent, 1 disabled, 2 enabled */
{
    TOKEN_PRIVILEGES *privs;
    DWORD size = 0, i;
    LUID luid;
    int state = 0;

    if (!LookupPrivilegeValueA( NULL, name, &luid )) return -1;
    GetTokenInformation( token, TokenPrivileges, NULL, 0, &size );
    if (!(privs = malloc( size ))) return -1;
    if (GetTokenInformation( token, TokenPrivileges, privs, size, &size ))
        for (i = 0; i < privs->PrivilegeCount; i++)
            if (!memcmp( &privs->Privileges[i].Luid, &luid, sizeof(luid) ))
                state = (privs->Privileges[i].Attributes & SE_PRIVILEGE_ENABLED) ? 2 : 1;
    free( privs );
    return state;
}

/* run with a restricted token: what the program may do with the token of its unrestricted parent, and with its own */
static void test_restricted_token_use_child( DWORD pid, const char *pipe_name )
{
    SECURITY_IMPERSONATION_LEVEL level, expect;
    HANDLE process, parent, own, copy, pipe;
    PROCESS_INFORMATION info;
    STARTUPINFOA startup = {sizeof(startup)};
    char cmd[MAX_PATH + 32], c;
    BOOL ret, enforced = TRUE;
    DWORD size, i;
    HKEY key;

    if (!strcmp( winetest_platform, "wine" ))  /* which program may be started is only looked at with an elevation helper */
    {
        enforced = FALSE;
        if (!RegOpenKeyExA( HKEY_LOCAL_MACHINE, "Software\\Wine\\Elevation", 0, KEY_QUERY_VALUE | KEY_WOW64_64KEY, &key ))
        {
            enforced = !RegQueryValueExA( key, "Helper", NULL, NULL, NULL, &size ) && size > 1;
            RegCloseKey( key );
        }
    }
    GetSystemDirectoryA( cmd, MAX_PATH );
    strcat( cmd, "\\cmd.exe /c exit 0" );

    ret = OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE, &own );
    ok( ret, "got error %lu\n", GetLastError() );
    ok( IsTokenRestricted( own ), "the program is not restricted\n" );
    expect = token_privilege_state( own, "SeImpersonatePrivilege" ) == 2 ? SecurityImpersonation : SecurityIdentification;
    process = OpenProcess( PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid );
    ok( process != NULL, "got error %lu\n", GetLastError() );
    ret = OpenProcessToken( process, TOKEN_QUERY | TOKEN_DUPLICATE, &parent );
    ok( ret, "got error %lu\n", GetLastError() );
    CloseHandle( process );

    for (i = 0; ret && i < 2; i++)
    {
        ret = DuplicateTokenEx( i ? own : parent, TOKEN_QUERY | TOKEN_IMPERSONATE, NULL, SecurityImpersonation, TokenImpersonation, &copy );
        ok( ret, "%lu: got error %lu\n", i, GetLastError() );
        ret = SetThreadToken( NULL, copy );
        ok( ret, "%lu: got error %lu\n", i, GetLastError() );
        level = thread_token_level();
        RevertToSelf();
        ok( level == (i ? SecurityImpersonation : expect), "%lu: got level %d\n", i, level );
        CloseHandle( copy );

        ret = DuplicateTokenEx( i ? own : parent, TOKEN_QUERY | TOKEN_DUPLICATE | TOKEN_ASSIGN_PRIMARY, NULL, SecurityImpersonation, TokenPrimary, &copy );
        ok( ret, "%lu: got error %lu\n", i, GetLastError() );
        SetLastError( 0xdeadbeef );
        ret = CreateProcessAsUserA( copy, NULL, cmd, NULL, NULL, FALSE, DETACHED_PROCESS, NULL, NULL, &startup, &info );
        if (i) ok( ret, "got error %lu\n", GetLastError() );
        else todo_wine_if(!enforced) ok( !ret && GetLastError() == ERROR_PRIVILEGE_NOT_HELD, "got %d, error %lu\n", ret, GetLastError() );
        if (ret)
        {
            WaitForSingleObject( info.hProcess, 10000 );
            CloseHandle( info.hProcess );
            CloseHandle( info.hThread );
        }
        CloseHandle( copy );
        ret = TRUE;
    }

    /* the parent is a client of this pipe */
    pipe = CreateFileA( pipe_name, GENERIC_READ, 0, NULL, OPEN_EXISTING, 0, NULL );
    ok( pipe == INVALID_HANDLE_VALUE, "the pipe exists\n" );
    pipe = CreateNamedPipeA( pipe_name, PIPE_ACCESS_DUPLEX, 0, 1, 64, 64, 0, NULL );
    ok( pipe != INVALID_HANDLE_VALUE, "got error %lu\n", GetLastError() );
    ret = ConnectNamedPipe( pipe, NULL ) || GetLastError() == ERROR_PIPE_CONNECTED;
    ok( ret, "got error %lu\n", GetLastError() );
    ret = ReadFile( pipe, &c, 1, &size, NULL );
    ok( ret, "got error %lu\n", GetLastError() );
    ret = ImpersonateNamedPipeClient( pipe );
    ok( ret, "got error %lu\n", GetLastError() );
    level = thread_token_level();
    RevertToSelf();
    ok( level == expect, "pipe: got level %d\n", level );
    WriteFile( pipe, &c, 1, &size, NULL );
    CloseHandle( pipe );
    CloseHandle( parent );
    CloseHandle( own );

    if (enforced && !strcmp( winetest_platform, "wine" ))
    {
        /* Wine's own request for an administrator token; a restricted administrator may enable the privilege that it asks for */
        NTSTATUS (WINAPI *pNtSetInformationProcess)( HANDLE, ULONG, void *, ULONG );
        TOKEN_PRIVILEGES tp = {1};
        NTSTATUS status;

        ret = OpenProcessToken( GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &own );
        ok( ret, "got error %lu\n", GetLastError() );
        LookupPrivilegeValueA( NULL, "SeTcbPrivilege", &tp.Privileges[0].Luid );
        tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        ret = AdjustTokenPrivileges( own, FALSE, &tp, 0, NULL, NULL );
        ok( ret, "got error %lu\n", GetLastError() );
        CloseHandle( own );
        pNtSetInformationProcess = (void *)GetProcAddress( GetModuleHandleA( "ntdll.dll" ), "NtSetInformationProcess" );
        status = pNtSetInformationProcess( GetCurrentProcess(), 1002 /* ProcessWineGrantAdminToken */, NULL, 0 );
        ok( status == STATUS_PRIVILEGE_NOT_HELD, "got %#lx\n", status );
        ret = OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &own );
        ok( ret, "got error %lu\n", GetLastError() );
        ok( IsTokenRestricted( own ), "the program is no longer restricted\n" );
        CloseHandle( own );
    }
}

static DWORD WINAPI restricted_token_use_client( void *arg )
{
    HANDLE pipe;
    DWORD size, i;
    char c = 'x';

    for (i = 0; i < 100; i++)
    {
        pipe = CreateFileA( arg, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, SECURITY_SQOS_PRESENT | SECURITY_IMPERSONATION, NULL );
        if (pipe != INVALID_HANDLE_VALUE)
        {
            WriteFile( pipe, &c, 1, &size, NULL );
            ReadFile( pipe, &c, 1, &size, NULL );
            CloseHandle( pipe );
            return 1;
        }
        Sleep( 100 );
    }
    return 0;
}

/* A restricted program must not use a token without restrictions unless a privilege lets it: a thread or a pipe server gets
 * identification of it, and it starts no program (measured on Windows 10 and 11, limited and elevated, at both widths) */
static void test_restricted_token_use(void)
{
    SID_AND_ATTRIBUTES sids[4] = {{0}};
    char buffer[256], cmd[MAX_PATH + 128], pipe_name[64];
    STARTUPINFOA startup = {sizeof(startup)};
    PROCESS_INFORMATION info;
    HANDLE token, restricted, thread;
    DWORD size, i;
    BOOL ret;

    ret = OpenProcessToken( GetCurrentProcess(), TOKEN_ALL_ACCESS, &token );
    ok( ret, "got error %lu\n", GetLastError() );
    ret = GetTokenInformation( token, TokenUser, buffer, sizeof(buffer), &size );
    ok( ret, "got error %lu\n", GetLastError() );
    ConvertStringSidToSidW( L"S-1-1-0", &sids[0].Sid );
    ConvertStringSidToSidW( L"S-1-5-32-545", &sids[1].Sid );
    /* the fully restricted program needs these to open its parent's token: an elevated one is the administrators' */
    ConvertStringSidToSidW( L"S-1-5-32-544", &sids[2].Sid );
    sids[3].Sid = ((TOKEN_USER *)buffer)->User.Sid;

    for (i = 0; i < 2; i++)
    {
        winetest_push_context( "%s", i ? "restricted" : "write-restricted" );
        ret = CreateRestrictedToken( token, i ? 0 : WRITE_RESTRICTED, 0, NULL, 0, NULL, ARRAY_SIZE(sids), sids, &restricted );
        ok( ret, "got error %lu\n", GetLastError() );
        sprintf( pipe_name, "\\\\.\\pipe\\wine_restricted_use_%lu_%lu", GetCurrentProcessId(), i );
        thread = CreateThread( NULL, 0, restricted_token_use_client, pipe_name, 0, NULL );
        sprintf( cmd, "%s security restricted_token_use %lu %s", myARGV[0], GetCurrentProcessId(), pipe_name );
        ret = CreateProcessAsUserA( restricted, NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &startup, &info );
        ok( ret, "got error %lu\n", GetLastError() );
        if (ret) wait_child_process( &info );
        WaitForSingleObject( thread, 20000 );
        GetExitCodeThread( thread, &size );
        ok( size == 1, "the client got %lu\n", size );
        CloseHandle( thread );
        CloseHandle( restricted );
        winetest_pop_context();
    }
    LocalFree( sids[0].Sid );
    LocalFree( sids[1].Sid );
    LocalFree( sids[2].Sid );
    CloseHandle( token );
}

/* below High, enabling SeImpersonatePrivilege succeeds with ERROR_NOT_ALL_ASSIGNED and leaves it disabled (measured
 * on Windows 10 with Low and Medium copies of an elevated administrator's token, on the token and on a duplicate) */
static void check_cannot_enable_impersonate( const char *what, HANDLE token )
{
    TOKEN_PRIVILEGES tp;
    int before = token_privilege_state( token, "SeImpersonatePrivilege" );
    BOOL ret;

    ok( before != 2, "%s: SeImpersonatePrivilege is enabled below High\n", what );
    tp.PrivilegeCount = 1;
    LookupPrivilegeValueA( NULL, "SeImpersonatePrivilege", &tp.Privileges[0].Luid );
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    SetLastError( 0xdeadbeef );
    ret = AdjustTokenPrivileges( token, FALSE, &tp, 0, NULL, NULL );
    ok( ret, "%s: AdjustTokenPrivileges failed with error %lu\n", what, GetLastError() );
    ok( GetLastError() == ERROR_NOT_ALL_ASSIGNED, "%s: got error %lu\n", what, GetLastError() );
    ok( token_privilege_state( token, "SeImpersonatePrivilege" ) == before, "%s: SeImpersonatePrivilege is %d\n", what,
        token_privilege_state( token, "SeImpersonatePrivilege" ) );
}

/* runs with an AppContainer (Low) token made from the elevated parent's: it cannot enable SeImpersonatePrivilege
 * and gets identification of its parent's token */
static void test_lowbox_privileges_child( const char *parent_handle )
{
    HANDLE own, parent = (HANDLE)(ULONG_PTR)strtoull( parent_handle, NULL, 0 );
    BOOL ret;

    ret = OpenProcessToken( GetCurrentProcess(), TOKEN_ALL_ACCESS, &own );
    ok( ret, "OpenProcessToken failed with error %lu\n", GetLastError() );
    if (ret)
    {
        check_cannot_enable_impersonate( "AppContainer token", own );
        CloseHandle( own );
    }
    ret = SetThreadToken( NULL, parent );
    ok( ret, "SetThreadToken failed with error %lu\n", GetLastError() );
    if (ret)
    {
        ok( thread_token_level() == SecurityIdentification, "got level %d\n", thread_token_level() );
        RevertToSelf();
    }
    CloseHandle( parent );
}

/* an AppContainer token is Low: made from an elevated token it has SeImpersonatePrivilege disabled, as every
 * lowering does, and cannot enable it again */
static void test_lowbox_privileges(void)
{
    SID_IDENTIFIER_AUTHORITY sia_app = {SECURITY_APP_PACKAGE_AUTHORITY};
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    PROCESS_INFORMATION info;
    STARTUPINFOA startup;
    HANDLE token, lowbox = NULL, inherited;
    PSID package_sid;
    char cmd[MAX_PATH + 96];
    NTSTATUS status;
    BOOL ret;

    if (!pNtCreateLowBoxToken)
    {
        win_skip( "NtCreateLowBoxToken not available\n" );
        return;
    }
    ret = OpenProcessToken( GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &token );
    ok( ret, "OpenProcessToken failed with error %lu\n", GetLastError() );
    if (!ret) return;
    if (token_privilege_state( token, "SeImpersonatePrivilege" ) != 2 ||
        token_integrity( token ) < SECURITY_MANDATORY_HIGH_RID)
    {
        skip( "not elevated\n" );
        CloseHandle( token );
        return;
    }
    AllocateAndInitializeSid( &sia_app, 8, 2, 1, 2, 3, 4, 5, 6, 8, &package_sid );
    status = pNtCreateLowBoxToken( &lowbox, token, TOKEN_ALL_ACCESS, NULL, package_sid, 0, NULL, 0, NULL );
    ok( !status, "NtCreateLowBoxToken failed with status %#lx\n", status );
    FreeSid( package_sid );
    if (status)
    {
        CloseHandle( token );
        return;
    }
    ok( token_integrity( lowbox ) == SECURITY_MANDATORY_LOW_RID, "integrity %#lx\n", token_integrity( lowbox ) );
    /* measured on Windows 10: of the elevated token's privileges only these two remain */
    ok( token_privilege_state( lowbox, "SeImpersonatePrivilege" ) == 0, "SeImpersonatePrivilege is %d\n",
        token_privilege_state( lowbox, "SeImpersonatePrivilege" ) );
    ok( token_privilege_state( lowbox, "SeShutdownPrivilege" ) == 0, "SeShutdownPrivilege is %d\n",
        token_privilege_state( lowbox, "SeShutdownPrivilege" ) );
    ok( token_privilege_state( lowbox, "SeChangeNotifyPrivilege" ) == 2, "SeChangeNotifyPrivilege is %d\n",
        token_privilege_state( lowbox, "SeChangeNotifyPrivilege" ) );
    if (token_privilege_state( token, "SeIncreaseWorkingSetPrivilege" ))
        ok( token_privilege_state( lowbox, "SeIncreaseWorkingSetPrivilege" ) >= 1,
            "SeIncreaseWorkingSetPrivilege is %d\n", token_privilege_state( lowbox, "SeIncreaseWorkingSetPrivilege" ) );
    check_cannot_enable_impersonate( "AppContainer token (parent)", lowbox );

    ret = DuplicateTokenEx( token, TOKEN_QUERY | TOKEN_IMPERSONATE, &sa, SecurityImpersonation, TokenImpersonation,
                            &inherited );
    ok( ret, "DuplicateTokenEx failed with error %lu\n", GetLastError() );
    CloseHandle( token );
    if (!ret)
    {
        CloseHandle( lowbox );
        return;
    }
    memset( &startup, 0, sizeof(startup) );
    startup.cb = sizeof(startup);
    sprintf( cmd, "%s security lowbox_privileges %#Ix", myARGV[0], (ULONG_PTR)inherited );
    ret = CreateProcessAsUserA( lowbox, NULL, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &startup, &info );
    ok( ret, "CreateProcessAsUser failed with error %lu\n", GetLastError() );
    if (ret) wait_child_process( &info );
    CloseHandle( inherited );
    CloseHandle( lowbox );
}

/* which privileges a lowered copy can enable, by level (measured on Windows 10, every privilege of an elevated
 * administrator's token): Medium refuses seven of them, Low allows three; refused is success with
 * ERROR_NOT_ALL_ASSIGNED and the privilege left as it was */
static void test_privilege_levels(void)
{
    static const struct
    {
        const char *name;
        BOOL medium, low;
    }
    tests[] =
    {
        { "SeTcbPrivilege", FALSE, FALSE },
        { "SeAssignPrimaryTokenPrivilege", TRUE, FALSE },
        { "SeAuditPrivilege", TRUE, FALSE },
        { "SeTakeOwnershipPrivilege", FALSE, FALSE },
        { "SeLoadDriverPrivilege", FALSE, FALSE },
        { "SeBackupPrivilege", FALSE, FALSE },
        { "SeRestorePrivilege", FALSE, FALSE },
        { "SeDebugPrivilege", FALSE, FALSE },
        { "SeImpersonatePrivilege", FALSE, FALSE },
        { "SeShutdownPrivilege", TRUE, FALSE },
        { "SeSecurityPrivilege", TRUE, FALSE },
        { "SeSystemtimePrivilege", TRUE, FALSE },
        { "SeIncreaseQuotaPrivilege", TRUE, FALSE },
        { "SeCreateGlobalPrivilege", TRUE, FALSE },
        { "SeUndockPrivilege", TRUE, TRUE },
        { "SeIncreaseWorkingSetPrivilege", TRUE, TRUE },
        { "SeChangeNotifyPrivilege", TRUE, TRUE },
    };
    static SID level_sid = {SID_REVISION, 1, {SECURITY_MANDATORY_LABEL_AUTHORITY}, {0}};
    static const DWORD levels[] = { SECURITY_MANDATORY_MEDIUM_RID, SECURITY_MANDATORY_LOW_RID };
    TOKEN_MANDATORY_LABEL label = {{0}};
    TOKEN_PRIVILEGES tp;
    HANDLE token, copy;
    DWORD own, i, j;
    int before;
    BOOL ret, allowed;

    ret = OpenProcessToken( GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &token );
    ok( ret, "OpenProcessToken failed with error %lu\n", GetLastError() );
    if (!ret) return;
    own = token_integrity( token );
    for (j = 0; j < ARRAY_SIZE(levels); j++)
    {
        if (levels[j] >= own) continue;
        for (i = 0; i < ARRAY_SIZE(tests); i++)
        {
            if (!DuplicateTokenEx( token, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenPrimary, &copy ))
                continue;
            level_sid.SubAuthority[0] = levels[j];
            label.Label.Attributes = SE_GROUP_INTEGRITY;
            label.Label.Sid = &level_sid;
            ret = SetTokenInformation( copy, TokenIntegrityLevel, &label, sizeof(label) + GetLengthSid( &level_sid ) );
            ok( ret, "SetTokenInformation failed with error %lu\n", GetLastError() );
            before = token_privilege_state( copy, tests[i].name );
            allowed = levels[j] == SECURITY_MANDATORY_LOW_RID ? tests[i].low : tests[i].medium;
            if (before == 2)
                ok( allowed, "%#lx %s: enabled after the lowering\n", levels[j], tests[i].name );
            if (before == 1)
            {
                tp.PrivilegeCount = 1;
                LookupPrivilegeValueA( NULL, tests[i].name, &tp.Privileges[0].Luid );
                tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
                SetLastError( 0xdeadbeef );
                ret = AdjustTokenPrivileges( copy, FALSE, &tp, 0, NULL, NULL );
                ok( ret, "%#lx %s: AdjustTokenPrivileges failed with error %lu\n", levels[j], tests[i].name,
                    GetLastError() );
                ok( GetLastError() == (allowed ? ERROR_SUCCESS : ERROR_NOT_ALL_ASSIGNED), "%#lx %s: got error %lu\n",
                    levels[j], tests[i].name, GetLastError() );
                ok( token_privilege_state( copy, tests[i].name ) == (allowed ? 2 : 1), "%#lx %s: state %d\n",
                    levels[j], tests[i].name, token_privilege_state( copy, tests[i].name ) );
            }
            CloseHandle( copy );
        }
    }
    CloseHandle( token );
}

/* run one integrity level below the parent (which connects as the client): a pipe server whose
 * SeImpersonatePrivilege the lowering disabled, and which cannot enable it again on its own token or a duplicate,
 * gets identification of its higher-integrity parent, through a pipe and by SetThreadToken of the parent's token */
static void test_impersonation_cap_pipe_child( const char *name, const char *parent_handle )
{
    char path[MAX_PATH], byte;
    HANDLE pipe, own, dup;
    DWORD n;
    BOOL ret;

    ret = OpenProcessToken( GetCurrentProcess(), TOKEN_ALL_ACCESS, &own );
    ok( ret, "OpenProcessToken failed with error %lu\n", GetLastError() );
    if (ret)
    {
        ret = DuplicateTokenEx( own, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenImpersonation, &dup );
        ok( ret, "DuplicateTokenEx failed with error %lu\n", GetLastError() );
        if (ret)
        {
            check_cannot_enable_impersonate( "duplicate", dup );
            CloseHandle( dup );
        }
        check_cannot_enable_impersonate( "own token", own );
        CloseHandle( own );
    }
    if (parent_handle)
    {
        HANDLE parent = (HANDLE)(ULONG_PTR)strtoull( parent_handle, NULL, 0 );
        ret = SetThreadToken( NULL, parent );
        ok( ret, "SetThreadToken failed with error %lu\n", GetLastError() );
        if (ret)
        {
            ok( thread_token_level() == SecurityIdentification, "SetThreadToken: got level %d\n",
                thread_token_level() );
            RevertToSelf();
        }
        CloseHandle( parent );
    }

    sprintf( path, "\\\\.\\pipe\\%s", name );
    pipe = CreateNamedPipeA( path, PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE | PIPE_WAIT, 1, 64, 64, 0, NULL );
    ok( pipe != INVALID_HANDLE_VALUE, "CreateNamedPipe failed with error %lu\n", GetLastError() );
    if (pipe == INVALID_HANDLE_VALUE) return;
    ret = ConnectNamedPipe( pipe, NULL ) || GetLastError() == ERROR_PIPE_CONNECTED;
    ok( ret, "ConnectNamedPipe failed with error %lu\n", GetLastError() );
    ret = ReadFile( pipe, &byte, 1, &n, NULL );
    ok( ret, "ReadFile failed with error %lu\n", GetLastError() );
    ret = ImpersonateNamedPipeClient( pipe );
    ok( ret, "ImpersonateNamedPipeClient failed with error %lu\n", GetLastError() );
    if (ret)
    {
        ok( thread_token_level() == SecurityIdentification, "got level %d\n", thread_token_level() );
        RevertToSelf();
    }
    WriteFile( pipe, &byte, 1, &n, NULL );
    CloseHandle( pipe );
}

/* lowering a token's integrity level disables SeImpersonatePrivilege (measured on Windows 10: an elevated
 * administrator's token copied and set to Medium or Low; SeChangeNotifyPrivilege stays enabled), so a server run
 * with such a copy gets identification of its higher-integrity parent through a pipe, as by SetThreadToken */
static void test_impersonation_cap_pipe(void)
{
    static SID level_sid = {SID_REVISION, 1, {SECURITY_MANDATORY_LABEL_AUTHORITY}, {0}};
    TOKEN_MANDATORY_LABEL label = {{0}};
    PROCESS_INFORMATION info;
    STARTUPINFOA startup;
    HANDLE token, copy, inherited = NULL, pipe = INVALID_HANDLE_VALUE;
    char cmd[MAX_PATH + 96], name[64], path[MAX_PATH], byte = 1;
    DWORD own, n, i;
    int before;
    BOOL ret;

    ret = OpenProcessToken( GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ADJUST_DEFAULT |
                            TOKEN_ASSIGN_PRIMARY, &token );
    ok( ret, "OpenProcessToken failed with error %lu\n", GetLastError() );
    if (!ret) return;
    own = token_integrity( token );
    if (own < SECURITY_MANDATORY_MEDIUM_RID)
    {
        skip( "the test runs below Medium integrity\n" );
        CloseHandle( token );
        return;
    }
    ret = DuplicateTokenEx( token, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenPrimary, &copy );
    ok( ret, "DuplicateTokenEx failed with error %lu\n", GetLastError() );
    CloseHandle( token );
    if (!ret) return;
    before = token_privilege_state( copy, "SeImpersonatePrivilege" );
    level_sid.SubAuthority[0] = own >= SECURITY_MANDATORY_HIGH_RID ? SECURITY_MANDATORY_MEDIUM_RID
                                                                    : SECURITY_MANDATORY_LOW_RID;
    label.Label.Attributes = SE_GROUP_INTEGRITY;
    label.Label.Sid = &level_sid;
    ret = SetTokenInformation( copy, TokenIntegrityLevel, &label, sizeof(label) + GetLengthSid( &level_sid ) );
    ok( ret, "SetTokenInformation failed with error %lu\n", GetLastError() );
    if (before == 2)
        ok( token_privilege_state( copy, "SeImpersonatePrivilege" ) == 1, "SeImpersonatePrivilege is %d\n",
            token_privilege_state( copy, "SeImpersonatePrivilege" ) );
    ok( token_privilege_state( copy, "SeChangeNotifyPrivilege" ) == 2, "SeChangeNotifyPrivilege is %d\n",
        token_privilege_state( copy, "SeChangeNotifyPrivilege" ) );
    /* nor can the higher-integrity parent enable it on the lowered copy */
    {
        HANDLE c;
        if (DuplicateTokenEx( copy, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenPrimary, &c ))
        {
            check_cannot_enable_impersonate( "lowered copy", c );
            CloseHandle( c );
        }
    }
    /* the parent's own token, handed down for SetThreadToken */
    {
        SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
        ret = OpenProcessToken( GetCurrentProcess(), TOKEN_DUPLICATE, &token );
        ok( ret, "OpenProcessToken failed with error %lu\n", GetLastError() );
        ret = DuplicateTokenEx( token, TOKEN_QUERY | TOKEN_IMPERSONATE, &sa, SecurityImpersonation,
                                TokenImpersonation, &inherited );
        ok( ret, "DuplicateTokenEx failed with error %lu\n", GetLastError() );
        CloseHandle( token );
    }

    sprintf( name, "wine_impersonation_cap_%lu", GetCurrentProcessId() );
    sprintf( path, "\\\\.\\pipe\\%s", name );
    memset( &startup, 0, sizeof(startup) );
    startup.cb = sizeof(startup);
    sprintf( cmd, "%s security impersonation_cap_pipe %s %#Ix", myARGV[0], name, (ULONG_PTR)inherited );
    ret = CreateProcessAsUserA( copy, NULL, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &startup, &info );
    ok( ret, "CreateProcessAsUser failed with error %lu\n", GetLastError() );
    CloseHandle( copy );
    CloseHandle( inherited );
    if (ret)
    {
        /* the child makes the pipe once it runs */
        for (i = 0; i < 100 && pipe == INVALID_HANDLE_VALUE; i++)
        {
            pipe = CreateFileA( path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING,
                                SECURITY_SQOS_PRESENT | SECURITY_IMPERSONATION, NULL );
            if (pipe == INVALID_HANDLE_VALUE && GetLastError() != ERROR_FILE_NOT_FOUND) break;
            if (pipe == INVALID_HANDLE_VALUE) Sleep( 100 );
        }
        ok( pipe != INVALID_HANDLE_VALUE, "CreateFile failed with error %lu\n", GetLastError() );
        if (pipe != INVALID_HANDLE_VALUE)
        {
            WriteFile( pipe, &byte, 1, &n, NULL );
            ReadFile( pipe, &byte, 1, &n, NULL );
            CloseHandle( pipe );
        }
        wait_child_process( &info );
    }
}

/* B201: a restricted token whose user SID is disabled (deny-only), as measured on Windows 11: TokenUser says so,
 * the owner stays as it was, but an allow ACE for the user grants nothing and the owner's implicit rights do not
 * apply; a deny ACE for the user still denies, and Everyone still grants */
static void test_restricted_token_user(void)
{
    static const struct
    {
        const char *sddl;  /* each %s: the user's SID */
        DWORD desired;
        BOOL granted;
    }
    tests[] =
    {
        { "O:SYG:SYD:(A;;FA;;;%s)", FILE_READ_DATA, FALSE },
        { "O:%sG:SYD:(A;;FA;;;%s)", READ_CONTROL, FALSE },
        { "O:%sG:SYD:", READ_CONTROL, FALSE },
        { "O:SYG:SYD:(D;;FW;;;%s)(A;;FA;;;WD)", FILE_WRITE_DATA, FALSE },
        { "O:SYG:SYD:(D;;FW;;;%s)(A;;FA;;;WD)", FILE_READ_DATA, TRUE },
        { "O:SYG:SYD:(A;;FR;;;WD)", FILE_READ_DATA, TRUE },
    };
    GENERIC_MAPPING mapping = { FILE_GENERIC_READ, FILE_GENERIC_WRITE, FILE_GENERIC_EXECUTE, FILE_ALL_ACCESS };
    BYTE user_buf[256], owner_buf[256];
    TOKEN_USER *user = (TOKEN_USER *)user_buf;
    TOKEN_OWNER *owner = (TOKEN_OWNER *)owner_buf;
    HANDLE process_token, restricted, imp;
    SID_AND_ATTRIBUTES disable;
    char *user_sid = NULL, sddl[512];
    DWORD len, granted, priv_len, i;
    PRIVILEGE_SET privs;
    BOOL ret, status;

    ret = OpenProcessToken( GetCurrentProcess(), TOKEN_ALL_ACCESS, &process_token );
    ok( ret, "OpenProcessToken error %lu\n", GetLastError() );
    ret = GetTokenInformation( process_token, TokenUser, user_buf, sizeof(user_buf), &len );
    ok( ret, "GetTokenInformation error %lu\n", GetLastError() );
    ConvertSidToStringSidA( user->User.Sid, &user_sid );
    disable.Sid = user->User.Sid;
    disable.Attributes = 0;
    ret = CreateRestrictedToken( process_token, 0, 1, &disable, 0, NULL, 0, NULL, &restricted );
    ok( ret, "CreateRestrictedToken error %lu\n", GetLastError() );
    ret = DuplicateTokenEx( restricted, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenImpersonation, &imp );
    ok( ret, "DuplicateTokenEx error %lu\n", GetLastError() );

    ret = GetTokenInformation( restricted, TokenUser, user_buf, sizeof(user_buf), &len );
    ok( ret, "GetTokenInformation error %lu\n", GetLastError() );
    ok( user->User.Attributes == SE_GROUP_USE_FOR_DENY_ONLY, "user attributes %#lx\n", user->User.Attributes );
    /* the owner is not changed by the restriction (on Windows, a limited user's token: the user) */
    {
        BYTE process_owner_buf[256];
        TOKEN_OWNER *process_owner = (TOKEN_OWNER *)process_owner_buf;

        ret = GetTokenInformation( process_token, TokenOwner, process_owner_buf, sizeof(process_owner_buf), &len ) &&
              GetTokenInformation( restricted, TokenOwner, owner_buf, sizeof(owner_buf), &len );
        ok( ret && EqualSid( owner->Owner, process_owner->Owner ), "the restriction changed the owner\n" );
    }

    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        PSECURITY_DESCRIPTOR sd = NULL;

        winetest_push_context( "%lu", i );
        sprintf( sddl, tests[i].sddl, user_sid, user_sid );
        ret = ConvertStringSecurityDescriptorToSecurityDescriptorA( sddl, SDDL_REVISION_1, &sd, NULL );
        ok( ret, "sddl %s error %lu\n", sddl, GetLastError() );
        priv_len = sizeof(privs);
        granted = 0xdeadbeef;
        status = 0xdeadbeef;
        ret = AccessCheck( sd, imp, tests[i].desired, &mapping, &privs, &priv_len, &granted, &status );
        ok( ret, "AccessCheck error %lu\n", GetLastError() );
        ok( status == tests[i].granted, "access %s (granted %#lx)\n", status ? "granted" : "denied", granted );
        LocalFree( sd );
        winetest_pop_context();
    }
    LocalFree( user_sid );
    CloseHandle( imp );
    CloseHandle( restricted );
    CloseHandle( process_token );
}

static DWORD file_size_of( const WCHAR *path )
{
    WIN32_FILE_ATTRIBUTE_DATA data;

    if (!GetFileAttributesExW( path, GetFileExInfoStandard, &data )) return ~0u;
    return data.nFileSizeLow;
}

static void put_file( const WCHAR *path, const char *data )
{
    HANDLE file = CreateFileW( path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL );
    DWORD done;

    ok( file != INVALID_HANDLE_VALUE, "CreateFile %s error %lu\n", wine_dbgstr_w(path), GetLastError() );
    WriteFile( file, data, strlen( data ), &done, NULL );
    CloseHandle( file );
}

/* B369: a thread impersonating a token restricted to the null SID (as Chromium's renderer) may open, create, change,
 * rename and delete none of the user's files, and each refused call changes nothing; a handle it had before keeps its
 * rights, but cannot give the file a new name in a folder the token may not add to. A token restricted to the user
 * (the browser's token for a child's first thread) may do all of it. */
static void test_restricted_token_files(void)
{
    static const char data[] = "data";
    WCHAR dir[MAX_PATH], keep[MAX_PATH], victim[MAX_PATH], mixed[MAX_PATH], mixed_other[MAX_PATH], fresh[MAX_PATH];
    WCHAR moved[MAX_PATH], link[MAX_PATH], sub[MAX_PATH];
    BYTE user_buf[256], rename_buf[sizeof(FILE_RENAME_INFO) + MAX_PATH * sizeof(WCHAR)];
    TOKEN_USER *user = (TOKEN_USER *)user_buf;
    FILE_RENAME_INFO *rename_info = (FILE_RENAME_INFO *)rename_buf;
    SID_IDENTIFIER_AUTHORITY null_auth = { SECURITY_NULL_SID_AUTHORITY };
    HANDLE process_token, restricted, null_imp, user_imp, file, before;
    SID_AND_ATTRIBUTES disable, restricting;
    PSID null_sid;
    char buf[8];
    DWORD len;
    BOOL ret;

    ret = OpenProcessToken( GetCurrentProcess(), TOKEN_ALL_ACCESS, &process_token );
    ok( ret, "OpenProcessToken error %lu\n", GetLastError() );
    ret = GetTokenInformation( process_token, TokenUser, user_buf, sizeof(user_buf), &len );
    ok( ret, "GetTokenInformation error %lu\n", GetLastError() );
    AllocateAndInitializeSid( &null_auth, 1, SECURITY_NULL_RID, 0, 0, 0, 0, 0, 0, 0, &null_sid );

    /* as Chromium's renderer: the user for deny only, no privileges, restricted to the null SID */
    disable.Sid = user->User.Sid;
    disable.Attributes = 0;
    restricting.Sid = null_sid;
    restricting.Attributes = 0;
    ret = CreateRestrictedToken( process_token, DISABLE_MAX_PRIVILEGE, 1, &disable, 0, NULL, 1, &restricting, &restricted );
    ok( ret, "CreateRestrictedToken error %lu\n", GetLastError() );
    ret = DuplicateTokenEx( restricted, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenImpersonation, &null_imp );
    ok( ret, "DuplicateTokenEx error %lu\n", GetLastError() );
    CloseHandle( restricted );

    /* the browser's token for a child's first thread: restricted to the user */
    restricting.Sid = user->User.Sid;
    ret = CreateRestrictedToken( process_token, 0, 0, NULL, 0, NULL, 1, &restricting, &restricted );
    ok( ret, "CreateRestrictedToken error %lu\n", GetLastError() );
    ret = DuplicateTokenEx( restricted, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenImpersonation, &user_imp );
    ok( ret, "DuplicateTokenEx error %lu\n", GetLastError() );
    CloseHandle( restricted );

    GetTempPathW( MAX_PATH, dir );
    swprintf( dir + wcslen( dir ), MAX_PATH - wcslen( dir ), L"wexsbx%lu", GetCurrentProcessId() );
    ret = CreateDirectoryW( dir, NULL );
    ok( ret, "CreateDirectory error %lu\n", GetLastError() );
    swprintf( keep, MAX_PATH, L"%ls\\keep.txt", dir );
    swprintf( victim, MAX_PATH, L"%ls\\victim.txt", dir );
    swprintf( mixed, MAX_PATH, L"%ls\\Mixed.TXT", dir );
    swprintf( mixed_other, MAX_PATH, L"%ls\\mIXED.txt", dir );
    swprintf( fresh, MAX_PATH, L"%ls\\fresh.txt", dir );
    swprintf( moved, MAX_PATH, L"%ls\\moved.txt", dir );
    swprintf( link, MAX_PATH, L"%ls\\link.txt", dir );
    swprintf( sub, MAX_PATH, L"%ls\\sub", dir );
    put_file( keep, data );
    put_file( victim, data );
    put_file( mixed, data );
    before = CreateFileW( victim, GENERIC_READ | DELETE, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL );
    ok( before != INVALID_HANDLE_VALUE, "CreateFile error %lu\n", GetLastError() );

    ret = SetThreadToken( NULL, null_imp );
    ok( ret, "SetThreadToken error %lu\n", GetLastError() );

    SetLastError( 0xdeadbeef );
    file = CreateFileW( keep, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL );
    ok( file == INVALID_HANDLE_VALUE && GetLastError() == ERROR_ACCESS_DENIED, "read: got %p error %lu\n", file, GetLastError() );
    if (file != INVALID_HANDLE_VALUE) CloseHandle( file );
    SetLastError( 0xdeadbeef );
    file = CreateFileW( keep, MAXIMUM_ALLOWED, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL );
    ok( file == INVALID_HANDLE_VALUE && GetLastError() == ERROR_ACCESS_DENIED, "maximum: got %p error %lu\n", file, GetLastError() );
    if (file != INVALID_HANDLE_VALUE) CloseHandle( file );
    SetLastError( 0xdeadbeef );
    file = CreateFileW( mixed_other, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL );
    ok( file == INVALID_HANDLE_VALUE && GetLastError() == ERROR_ACCESS_DENIED, "other case: got %p error %lu\n", file, GetLastError() );
    if (file != INVALID_HANDLE_VALUE) CloseHandle( file );
    SetLastError( 0xdeadbeef );
    file = CreateFileW( keep, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL );
    ok( file == INVALID_HANDLE_VALUE && GetLastError() == ERROR_ACCESS_DENIED, "overwrite: got %p error %lu\n", file, GetLastError() );
    if (file != INVALID_HANDLE_VALUE) CloseHandle( file );
    SetLastError( 0xdeadbeef );
    file = CreateFileW( keep, GENERIC_WRITE, 0, NULL, TRUNCATE_EXISTING, 0, NULL );
    ok( file == INVALID_HANDLE_VALUE && GetLastError() == ERROR_ACCESS_DENIED, "truncate: got %p error %lu\n", file, GetLastError() );
    if (file != INVALID_HANDLE_VALUE) CloseHandle( file );
    SetLastError( 0xdeadbeef );
    file = CreateFileW( fresh, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL );
    ok( file == INVALID_HANDLE_VALUE && GetLastError() == ERROR_ACCESS_DENIED, "create: got %p error %lu\n", file, GetLastError() );
    if (file != INVALID_HANDLE_VALUE) CloseHandle( file );
    SetLastError( 0xdeadbeef );
    file = CreateFileW( fresh, GENERIC_READ, 0, NULL, OPEN_ALWAYS, 0, NULL );
    ok( file == INVALID_HANDLE_VALUE && GetLastError() == ERROR_ACCESS_DENIED, "open always: got %p error %lu\n", file, GetLastError() );
    if (file != INVALID_HANDLE_VALUE) CloseHandle( file );
    SetLastError( 0xdeadbeef );
    file = CreateFileW( victim, DELETE, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_FLAG_DELETE_ON_CLOSE, NULL );
    ok( file == INVALID_HANDLE_VALUE && GetLastError() == ERROR_ACCESS_DENIED, "delete on close: got %p error %lu\n", file, GetLastError() );
    if (file != INVALID_HANDLE_VALUE) CloseHandle( file );
    SetLastError( 0xdeadbeef );
    ret = DeleteFileW( victim );
    ok( !ret && GetLastError() == ERROR_ACCESS_DENIED, "delete: got %d error %lu\n", ret, GetLastError() );
    SetLastError( 0xdeadbeef );
    ret = MoveFileW( victim, moved );
    ok( !ret && GetLastError() == ERROR_ACCESS_DENIED, "move: got %d error %lu\n", ret, GetLastError() );
    SetLastError( 0xdeadbeef );
    ret = CreateHardLinkW( link, keep, NULL );
    ok( !ret && GetLastError() == ERROR_ACCESS_DENIED, "hard link: got %d error %lu\n", ret, GetLastError() );
    SetLastError( 0xdeadbeef );
    ret = CreateDirectoryW( sub, NULL );
    ok( !ret && GetLastError() == ERROR_ACCESS_DENIED, "directory: got %d error %lu\n", ret, GetLastError() );

    /* a handle opened before keeps its rights, but the new name needs the folder's */
    ret = ReadFile( before, buf, sizeof(buf), &len, NULL );
    ok( ret && len == strlen( data ), "read through the handle: got %d, %lu bytes, error %lu\n", ret, len, GetLastError() );
    memset( rename_buf, 0, sizeof(rename_buf) );
    swprintf( rename_info->FileName, MAX_PATH, L"\\??\\%ls", moved );
    rename_info->FileNameLength = wcslen( rename_info->FileName ) * sizeof(WCHAR);
    SetLastError( 0xdeadbeef );
    ret = SetFileInformationByHandle( before, FileRenameInfo, rename_info, sizeof(rename_buf) );
    ok( !ret && GetLastError() == ERROR_ACCESS_DENIED, "rename_info through the handle: got %d error %lu\n", ret, GetLastError() );

    ret = SetThreadToken( NULL, NULL );
    ok( ret, "SetThreadToken error %lu\n", GetLastError() );

    /* nothing changed */
    ok( file_size_of( keep ) == strlen( data ), "keep.txt has %lu bytes\n", file_size_of( keep ) );
    ok( file_size_of( victim ) == strlen( data ), "victim.txt has %lu bytes\n", file_size_of( victim ) );
    ok( GetFileAttributesW( fresh ) == INVALID_FILE_ATTRIBUTES, "fresh.txt was made\n" );
    ok( GetFileAttributesW( moved ) == INVALID_FILE_ATTRIBUTES, "moved.txt was made\n" );
    ok( GetFileAttributesW( link ) == INVALID_FILE_ATTRIBUTES, "link.txt was made\n" );
    ok( GetFileAttributesW( sub ) == INVALID_FILE_ATTRIBUTES, "sub was made\n" );
    CloseHandle( before );

    /* restricted to the user: allowed */
    ret = SetThreadToken( NULL, user_imp );
    ok( ret, "SetThreadToken error %lu\n", GetLastError() );
    file = CreateFileW( mixed_other, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL );
    ok( file != INVALID_HANDLE_VALUE, "user: read error %lu\n", GetLastError() );
    CloseHandle( file );
    file = CreateFileW( fresh, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL );
    ok( file != INVALID_HANDLE_VALUE, "user: create error %lu\n", GetLastError() );
    CloseHandle( file );
    file = CreateFileW( keep, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL );
    ok( file != INVALID_HANDLE_VALUE, "user: overwrite error %lu\n", GetLastError() );
    CloseHandle( file );
    ret = MoveFileW( victim, moved );
    ok( ret, "user: move error %lu\n", GetLastError() );
    ret = CreateHardLinkW( link, moved, NULL );
    ok( ret, "user: hard link error %lu\n", GetLastError() );
    ret = DeleteFileW( fresh );
    ok( ret, "user: delete error %lu\n", GetLastError() );
    ret = CreateDirectoryW( sub, NULL );
    ok( ret, "user: directory error %lu\n", GetLastError() );
    ret = RemoveDirectoryW( sub );
    ok( ret, "user: remove directory error %lu\n", GetLastError() );
    ret = CreateDirectoryW( sub, NULL );
    ok( ret, "user: directory again error %lu\n", GetLastError() );
    ret = SetThreadToken( NULL, NULL );
    ok( ret, "SetThreadToken error %lu\n", GetLastError() );

    ok( file_size_of( keep ) == 0, "keep.txt has %lu bytes\n", file_size_of( keep ) );
    ok( file_size_of( moved ) == strlen( data ), "moved.txt has %lu bytes\n", file_size_of( moved ) );
    ok( GetFileAttributesW( victim ) == INVALID_FILE_ATTRIBUTES, "victim.txt is still there\n" );
    ok( GetFileAttributesW( fresh ) == INVALID_FILE_ATTRIBUTES, "fresh.txt is still there\n" );

    DeleteFileW( keep );
    DeleteFileW( victim );
    DeleteFileW( mixed );
    DeleteFileW( fresh );
    DeleteFileW( moved );
    DeleteFileW( link );
    RemoveDirectoryW( sub );
    RemoveDirectoryW( dir );
    FreeSid( null_sid );
    CloseHandle( user_imp );
    CloseHandle( null_imp );
    CloseHandle( process_token );
}

/* B369: a create_file request with a Unix name of the client's choice, as native code can send it to the server; the
 * status, *handle the new handle. Wine only */
static NTSTATUS direct_create_file( const char *unix_name, ACCESS_MASK access, HANDLE *handle )
{
    static const WCHAR nt_name[] = L"\\??\\C:\\wexreq";  /* any: the server opens the Unix name */
    static unsigned int (CDECL *pwine_server_call)( void * );
    struct { struct object_attributes attr; WCHAR name[ARRAY_SIZE(nt_name) - 1]; } objattr;
    struct __server_request_info info;
    NTSTATUS status;

    memset( &objattr, 0, sizeof(objattr) );
    objattr.attr.name_len = sizeof(objattr.name);
    memcpy( objattr.name, nt_name, sizeof(objattr.name) );

    if (!pwine_server_call)
        pwine_server_call = (void *)GetProcAddress( GetModuleHandleA( "ntdll.dll" ), "wine_server_call" );
    memset( &info, 0, sizeof(info) );
    info.u.req.request_header.req = REQ_create_file;
    info.u.req.create_file_request.access = access;
    info.u.req.create_file_request.sharing = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
    info.u.req.create_file_request.create = FILE_OPEN;
    info.u.req.create_file_request.options = FILE_OPEN_FOR_BACKUP_INTENT;
    info.data[0].ptr = &objattr;
    info.data[0].size = sizeof(objattr);
    info.data[1].ptr = unix_name;
    info.data[1].size = strlen( unix_name );
    info.data_count = 2;
    info.u.req.request_header.request_size = info.data[0].size + info.data[1].size;  /* as wine_server_add_data counts */
    status = pwine_server_call( &info );
    *handle = status ? NULL : wine_server_ptr_handle( info.u.reply.create_file_reply.handle );
    return status;
}

/* the Unix name of a DOS path, NULL outside Wine; HeapFree it */
static char *unix_name_of( const WCHAR *path )
{
    static char * (CDECL *pwine_get_unix_file_name)( const WCHAR * );

    if (!pwine_get_unix_file_name)
        pwine_get_unix_file_name = (void *)GetProcAddress( GetModuleHandleA( "kernel32.dll" ), "wine_get_unix_file_name" );
    return pwine_get_unix_file_name ? pwine_get_unix_file_name( path ) : NULL;
}

/* give Everyone all rights on a folder (its mode becomes 0777 in Wine) */
static void everyone_all( const WCHAR *path )
{
    SID_IDENTIFIER_AUTHORITY world = { SECURITY_WORLD_SID_AUTHORITY };
    EXPLICIT_ACCESSW ea = { 0 };
    PACL acl = NULL;
    PSID everyone;
    DWORD err;

    AllocateAndInitializeSid( &world, 1, SECURITY_WORLD_RID, 0, 0, 0, 0, 0, 0, 0, &everyone );
    ea.grfAccessPermissions = GENERIC_ALL;
    ea.grfAccessMode = SET_ACCESS;
    ea.grfInheritance = NO_INHERITANCE;
    ea.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    ea.Trustee.ptstrName = everyone;
    SetEntriesInAclW( 1, &ea, NULL, &acl );
    err = SetNamedSecurityInfoW( (WCHAR *)path, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, acl, NULL );
    ok( !err, "SetNamedSecurityInfo error %lu\n", err );
    LocalFree( acl );
    FreeSid( everyone );
}

/* B369 (review C1 to C3): what a folder adds comes only from the folder that holds the entry by its last component; a
 * reparse point is set or removed only with a right to change the file; ACCESS_SYSTEM_SECURITY on a new file needs the
 * privilege; WRITE_DAC alone changes the descriptor. Under a token restricted to Everyone (as Chromium's GPU process) */
static void test_restricted_token_requests(void)
{
    static const char data[] = "data";
    WCHAR dir[MAX_PATH], parent[MAX_PATH], writable[MAX_PATH], file_path[MAX_PATH], fresh[MAX_PATH];
    SID_IDENTIFIER_AUTHORITY world = { SECURITY_WORLD_SID_AUTHORITY };
    struct { DWORD tag; WORD length, reserved; BYTE data[8]; } *reparse;  /* a reparse buffer's header */
    BYTE user_buf[256], buf[256];
    TOKEN_USER *user = (TOKEN_USER *)user_buf;
    HANDLE process_token, restricted, everyone_imp, user_imp, file, handle;
    SID_AND_ATTRIBUTES restricting;
    char *unix_parent, name[MAX_PATH * 3];
    PSID everyone;
    NTSTATUS status;
    DWORD len;
    PACL acl;
    BOOL ret;

    ret = OpenProcessToken( GetCurrentProcess(), TOKEN_ALL_ACCESS, &process_token );
    ok( ret, "OpenProcessToken error %lu\n", GetLastError() );
    GetTokenInformation( process_token, TokenUser, user_buf, sizeof(user_buf), &len );
    AllocateAndInitializeSid( &world, 1, SECURITY_WORLD_RID, 0, 0, 0, 0, 0, 0, 0, &everyone );
    restricting.Sid = everyone;
    restricting.Attributes = 0;
    ret = CreateRestrictedToken( process_token, DISABLE_MAX_PRIVILEGE, 0, NULL, 0, NULL, 1, &restricting, &restricted );
    ok( ret, "CreateRestrictedToken error %lu\n", GetLastError() );
    DuplicateTokenEx( restricted, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenImpersonation, &everyone_imp );
    CloseHandle( restricted );
    restricting.Sid = user->User.Sid;
    ret = CreateRestrictedToken( process_token, DISABLE_MAX_PRIVILEGE, 0, NULL, 0, NULL, 1, &restricting, &restricted );
    ok( ret, "CreateRestrictedToken error %lu\n", GetLastError() );
    DuplicateTokenEx( restricted, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenImpersonation, &user_imp );
    CloseHandle( restricted );

    /* P, a folder Everyone may only read; W in it, which Everyone may change; P\f.txt, which Everyone may read */
    GetTempPathW( MAX_PATH, dir );
    swprintf( dir + wcslen( dir ), MAX_PATH - wcslen( dir ), L"wexreq%lu", GetCurrentProcessId() );
    CreateDirectoryW( dir, NULL );
    swprintf( parent, MAX_PATH, L"%ls\\P", dir );
    swprintf( writable, MAX_PATH, L"%ls\\W", parent );
    swprintf( file_path, MAX_PATH, L"%ls\\f.txt", parent );
    swprintf( fresh, MAX_PATH, L"%ls\\fresh.txt", writable );
    CreateDirectoryW( parent, NULL );
    CreateDirectoryW( writable, NULL );
    put_file( file_path, data );
    everyone_all( writable );

    /* C1: names a client may send that lead elsewhere than their last folder */
    if ((unix_parent = unix_name_of( parent )))
    {
        ret = SetThreadToken( NULL, everyone_imp );
        ok( ret, "SetThreadToken error %lu\n", GetLastError() );
        snprintf( name, sizeof(name), "%s/W/..", unix_parent );
        status = direct_create_file( name, DELETE, &handle );
        ok( status == STATUS_ACCESS_DENIED, "W/..: status %#lx\n", status );
        if (!status) CloseHandle( handle );
        snprintf( name, sizeof(name), "%s/.", unix_parent );
        status = direct_create_file( name, DELETE, &handle );
        ok( status == STATUS_ACCESS_DENIED, "P/.: status %#lx\n", status );
        if (!status) CloseHandle( handle );
        status = direct_create_file( "/", DELETE, &handle );
        ok( status == STATUS_ACCESS_DENIED, "/: status %#lx\n", status );
        if (!status) CloseHandle( handle );
        /* the entry itself, by its own folder: W may be deleted, as P grants nothing to Everyone but W does itself */
        snprintf( name, sizeof(name), "%s/W", unix_parent );
        status = direct_create_file( name, DELETE, &handle );
        ok( !status, "W: status %#lx\n", status );
        if (!status) CloseHandle( handle );
        ret = SetThreadToken( NULL, NULL );
        ok( ret, "SetThreadToken error %lu\n", GetLastError() );
        HeapFree( GetProcessHeap(), 0, unix_parent );
    }
    else win_skip( "no direct server requests\n" );

    /* C2: a handle that may only read sets and removes no reparse point */
    memset( buf, 0, sizeof(buf) );
    reparse = (void *)buf;
    reparse->tag = IO_REPARSE_TAG_APPEXECLINK;  /* any tag that needs no target checks */
    reparse->length = 8;
    ret = SetThreadToken( NULL, user_imp );
    ok( ret, "SetThreadToken error %lu\n", GetLastError() );
    file = CreateFileW( file_path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                        OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL );
    ok( file != INVALID_HANDLE_VALUE, "read: error %lu\n", GetLastError() );
    SetLastError( 0xdeadbeef );
    ret = DeviceIoControl( file, FSCTL_SET_REPARSE_POINT, buf, 16, NULL, 0, &len, NULL );
    ok( !ret && GetLastError() == ERROR_ACCESS_DENIED, "set reparse point: got %d error %lu\n", ret, GetLastError() );
    reparse->length = 0;
    SetLastError( 0xdeadbeef );
    ret = DeviceIoControl( file, FSCTL_DELETE_REPARSE_POINT, buf, 8, NULL, 0, &len, NULL );
    ok( !ret && (GetLastError() == ERROR_ACCESS_DENIED || GetLastError() == ERROR_NOT_A_REPARSE_POINT),
        "delete reparse point: got %d error %lu\n", ret, GetLastError() );
    CloseHandle( file );
    ret = SetThreadToken( NULL, NULL );
    ok( ret, "SetThreadToken error %lu\n", GetLastError() );
    ok( file_size_of( file_path ) == strlen( data ), "f.txt has %lu bytes\n", file_size_of( file_path ) );

    /* C3: the SACL of a new file needs SeSecurityPrivilege, which the token lacks */
    ret = SetThreadToken( NULL, user_imp );
    ok( ret, "SetThreadToken error %lu\n", GetLastError() );
    SetLastError( 0xdeadbeef );
    file = CreateFileW( fresh, GENERIC_WRITE | ACCESS_SYSTEM_SECURITY, 0, NULL, CREATE_NEW, 0, NULL );
    ok( file == INVALID_HANDLE_VALUE && GetLastError() == ERROR_PRIVILEGE_NOT_HELD,
        "SACL on a new file: got %p error %lu\n", file, GetLastError() );
    if (file != INVALID_HANDLE_VALUE) CloseHandle( file );
    ok( GetFileAttributesW( fresh ) == INVALID_FILE_ATTRIBUTES, "fresh.txt was made\n" );

    /* WRITE_DAC alone: the descriptor changes */
    file = CreateFileW( file_path, WRITE_DAC, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL );
    ok( file != INVALID_HANDLE_VALUE, "WRITE_DAC: error %lu\n", GetLastError() );
    acl = (PACL)buf;
    InitializeAcl( acl, sizeof(buf), ACL_REVISION );
    AddAccessAllowedAce( acl, ACL_REVISION, FILE_GENERIC_READ | DELETE | WRITE_DAC | WRITE_OWNER | READ_CONTROL, user->User.Sid );
    {
        SECURITY_DESCRIPTOR sd;

        InitializeSecurityDescriptor( &sd, SECURITY_DESCRIPTOR_REVISION );
        SetSecurityDescriptorDacl( &sd, TRUE, acl, FALSE );
        ret = SetKernelObjectSecurity( file, DACL_SECURITY_INFORMATION, &sd );
        ok( ret, "SetKernelObjectSecurity error %lu\n", GetLastError() );
    }
    CloseHandle( file );
    SetLastError( 0xdeadbeef );
    file = CreateFileW( file_path, GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL );
    ok( file == INVALID_HANDLE_VALUE && GetLastError() == ERROR_ACCESS_DENIED, "write after the change: got %p error %lu\n",
        file, GetLastError() );
    if (file != INVALID_HANDLE_VALUE) CloseHandle( file );
    ret = SetThreadToken( NULL, NULL );
    ok( ret, "SetThreadToken error %lu\n", GetLastError() );

    SetFileAttributesW( file_path, FILE_ATTRIBUTE_NORMAL );
    ret = DeleteFileW( file_path );
    ok( ret, "DeleteFile error %lu\n", GetLastError() );
    RemoveDirectoryW( writable );
    RemoveDirectoryW( parent );
    ret = RemoveDirectoryW( dir );
    ok( ret, "RemoveDirectory error %lu\n", GetLastError() );
    FreeSid( everyone );
    CloseHandle( user_imp );
    CloseHandle( everyone_imp );
    CloseHandle( process_token );
}

/* B369: start a copy of this program that only its user may read, under a token whose restricting SIDs do not include the
 * user. Windows maps the image for the creator, so the child starts; Wine's loader opens it as the creator's while it
 * starts. A creator that opens the starting child again (a launcher, a broker) or debugs it (a debugger) must not end
 * that. Returns the child's exit code, or -1 */
static DWORD run_startup_child( HANDLE token, const WCHAR *image, DWORD flags, BOOL reopen )
{
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    WCHAR cmdline[MAX_PATH + 64], windir[MAX_PATH];
    HANDLE again, dup;
    DWORD code = (DWORD)-1;
    BOOL ret;

    GetWindowsDirectoryW( windir, ARRAY_SIZE(windir) );
    swprintf( cmdline, ARRAY_SIZE(cmdline), L"\"%s\" security startup_child", image );
    ret = CreateProcessAsUserW( token, image, cmdline, NULL, NULL, FALSE, flags, NULL, windir, &si, &pi );
    ok( ret, "CreateProcessAsUser error %lu\n", GetLastError() );
    if (!ret) return code;

    if (flags & DEBUG_PROCESS)
    {
        DEBUG_EVENT ev;

        for (;;)
        {
            if (!WaitForDebugEvent( &ev, 10000 ))
            {
                ok( 0, "no debug event, error %lu\n", GetLastError() );
                TerminateProcess( pi.hProcess, 1 );
                break;
            }
            if (ev.dwDebugEventCode == CREATE_PROCESS_DEBUG_EVENT)
            {
                if (ev.u.CreateProcessInfo.hFile) CloseHandle( ev.u.CreateProcessInfo.hFile );
                /* as a debugger does: open the process by its id, with all rights */
                again = OpenProcess( PROCESS_ALL_ACCESS, FALSE, ev.dwProcessId );
                ok( again != NULL, "OpenProcess error %lu\n", GetLastError() );
                CloseHandle( again );
            }
            else if (ev.dwDebugEventCode == LOAD_DLL_DEBUG_EVENT && ev.u.LoadDll.hFile)
                CloseHandle( ev.u.LoadDll.hFile );
            ContinueDebugEvent( ev.dwProcessId, ev.dwThreadId,
                                ev.dwDebugEventCode == EXCEPTION_DEBUG_EVENT ? DBG_EXCEPTION_NOT_HANDLED : DBG_CONTINUE );
            if (ev.dwDebugEventCode == EXIT_PROCESS_DEBUG_EVENT) break;
        }
    }
    else if (reopen)
    {
        /* as a launcher or broker does before the child runs: more handles of its own, with all rights */
        again = OpenProcess( PROCESS_ALL_ACCESS, FALSE, pi.dwProcessId );
        ok( again != NULL, "OpenProcess error %lu\n", GetLastError() );
        ret = DuplicateHandle( GetCurrentProcess(), pi.hProcess, GetCurrentProcess(), &dup, PROCESS_ALL_ACCESS, FALSE, 0 );
        ok( ret, "DuplicateHandle error %lu\n", GetLastError() );
        CloseHandle( again );
        CloseHandle( dup );
    }
    if (flags & CREATE_SUSPENDED) ResumeThread( pi.hThread );

    ok( !WaitForSingleObject( pi.hProcess, 30000 ), "the child did not end\n" );
    GetExitCodeProcess( pi.hProcess, &code );
    CloseHandle( pi.hThread );
    CloseHandle( pi.hProcess );
    return code;
}

static void test_restricted_token_startup(void)
{
    SID_IDENTIFIER_AUTHORITY world = { SECURITY_WORLD_SID_AUTHORITY }, nt = { SECURITY_NT_AUTHORITY };
    WCHAR dir[MAX_PATH], image[MAX_PATH], self[MAX_PATH];
    BYTE user_buf[256], groups_buf[1024];
    TOKEN_USER *user = (TOKEN_USER *)user_buf;
    TOKEN_GROUPS *groups = (TOKEN_GROUPS *)groups_buf;
    SID_AND_ATTRIBUTES restricting[4];
    PSID everyone, users, restricted_sid;
    HANDLE process_token, restricted;
    DWORD len, count = 0, i, code;
    PACL acl;
    BOOL ret;

    ret = OpenProcessToken( GetCurrentProcess(), TOKEN_ALL_ACCESS, &process_token );
    ok( ret, "OpenProcessToken error %lu\n", GetLastError() );
    GetTokenInformation( process_token, TokenUser, user_buf, sizeof(user_buf), &len );
    AllocateAndInitializeSid( &world, 1, SECURITY_WORLD_RID, 0, 0, 0, 0, 0, 0, 0, &everyone );
    AllocateAndInitializeSid( &nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_USERS, 0, 0, 0, 0, 0, 0, &users );
    AllocateAndInitializeSid( &nt, 1, SECURITY_RESTRICTED_CODE_RID, 0, 0, 0, 0, 0, 0, 0, &restricted_sid );
    /* Chromium's limited token: Everyone, Users, RESTRICTED and the logon SID, but not the user */
    restricting[count++].Sid = everyone;
    restricting[count++].Sid = users;
    restricting[count++].Sid = restricted_sid;
    if (GetTokenInformation( process_token, TokenGroups, groups_buf, sizeof(groups_buf), &len ))
        for (i = 0; i < groups->GroupCount; i++)
            if (groups->Groups[i].Attributes & SE_GROUP_LOGON_ID) { restricting[count++].Sid = groups->Groups[i].Sid; break; }
    for (i = 0; i < count; i++) restricting[i].Attributes = 0;
    ret = CreateRestrictedToken( process_token, DISABLE_MAX_PRIVILEGE, 0, NULL, 0, NULL, count, restricting, &restricted );
    ok( ret, "CreateRestrictedToken error %lu\n", GetLastError() );

    /* a copy of this program that only the user may read and run */
    GetTempPathW( ARRAY_SIZE(dir), dir );
    wcscat( dir, L"wexstart" );
    ret = CreateDirectoryW( dir, NULL );
    ok( ret, "CreateDirectory error %lu\n", GetLastError() );
    swprintf( image, ARRAY_SIZE(image), L"%s\\child.exe", dir );
    GetModuleFileNameW( NULL, self, ARRAY_SIZE(self) );
    ret = CopyFileW( self, image, FALSE );
    ok( ret, "CopyFile error %lu\n", GetLastError() );
    acl = malloc( 256 );
    InitializeAcl( acl, 256, ACL_REVISION );
    AddAccessAllowedAce( acl, ACL_REVISION, FILE_ALL_ACCESS, user->User.Sid );
    len = SetNamedSecurityInfoW( image, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                                 NULL, NULL, acl, NULL );
    ok( !len, "SetNamedSecurityInfo error %lu\n", len );

    /* the child's own token may not read it: only the rule for a starting process lets it start */
    {
        HANDLE imp, file;

        DuplicateTokenEx( restricted, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenImpersonation, &imp );
        ret = SetThreadToken( NULL, imp );
        ok( ret, "SetThreadToken error %lu\n", GetLastError() );
        file = CreateFileW( image, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL );
        ok( file == INVALID_HANDLE_VALUE && GetLastError() == ERROR_ACCESS_DENIED,
            "the restricted token read the image: %p error %lu\n", file, GetLastError() );
        if (file != INVALID_HANDLE_VALUE) CloseHandle( file );
        RevertToSelf();
        CloseHandle( imp );
    }

    code = run_startup_child( restricted, image, 0, FALSE );
    ok( !code, "plain start: exit code %#lx\n", code );
    code = run_startup_child( restricted, image, CREATE_SUSPENDED, TRUE );
    ok( !code, "start with the creator's own handles: exit code %#lx\n", code );
    code = run_startup_child( restricted, image, DEBUG_PROCESS, FALSE );
    ok( !code, "start under the creator as debugger: exit code %#lx\n", code );

    ret = DeleteFileW( image );
    ok( ret, "DeleteFile error %lu\n", GetLastError() );
    RemoveDirectoryW( dir );
    free( acl );
    FreeSid( everyone );
    FreeSid( users );
    FreeSid( restricted_sid );
    CloseHandle( restricted );
    CloseHandle( process_token );
}

/* step 3 of WineExplorer's stored descriptors: an ordinary program reads back the DACL it set; a folder that grants a
 * sandbox (here Everyone, as a restricting SID) more than its user's other bits say lets that sandbox in, and so does a
 * file made there later; a file in it that names the user only stays closed to the sandbox */
static void test_stored_sd_confined(void)
{
    SID_IDENTIFIER_AUTHORITY world = { SECURITY_WORLD_SID_AUTHORITY }, nt = { SECURITY_NT_AUTHORITY };
    WCHAR dir[MAX_PATH], inner[MAX_PATH], closed[MAX_PATH], later[MAX_PATH];
    BYTE user_buf[256], acl_buf[256], acl2_buf[256];
    TOKEN_USER *user = (TOKEN_USER *)user_buf;
    ACL *acl = (ACL *)acl_buf, *acl2 = (ACL *)acl2_buf, *read_acl;
    SECURITY_DESCRIPTOR sd, *read_sd;
    SECURITY_ATTRIBUTES sa = { sizeof(sa), &sd, FALSE };
    ACL_SIZE_INFORMATION info;
    SECURITY_DESCRIPTOR_CONTROL control;
    SID_AND_ATTRIBUTES restricting;
    HANDLE process_token, restricted, everyone_imp, file;
    PSID everyone, users;
    DWORD len, revision, err;
    BOOL ret;

    ret = OpenProcessToken( GetCurrentProcess(), TOKEN_ALL_ACCESS, &process_token );
    ok( ret, "OpenProcessToken error %lu\n", GetLastError() );
    GetTokenInformation( process_token, TokenUser, user_buf, sizeof(user_buf), &len );
    AllocateAndInitializeSid( &world, 1, SECURITY_WORLD_RID, 0, 0, 0, 0, 0, 0, 0, &everyone );
    AllocateAndInitializeSid( &nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_USERS, 0, 0, 0, 0, 0, 0, &users );
    restricting.Sid = everyone;
    restricting.Attributes = 0;
    ret = CreateRestrictedToken( process_token, DISABLE_MAX_PRIVILEGE, 0, NULL, 0, NULL, 1, &restricting, &restricted );
    ok( ret, "CreateRestrictedToken error %lu\n", GetLastError() );
    DuplicateTokenEx( restricted, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenImpersonation, &everyone_imp );

    /* a folder whose DACL grants the user all and Everyone modify, inherited by files and folders */
    InitializeAcl( acl, sizeof(acl_buf), ACL_REVISION );
    AddAccessAllowedAceEx( acl, ACL_REVISION, OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE, FILE_ALL_ACCESS, user->User.Sid );
    AddAccessAllowedAceEx( acl, ACL_REVISION, OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE,
                           FILE_GENERIC_READ | FILE_GENERIC_WRITE | FILE_GENERIC_EXECUTE | DELETE, everyone );
    InitializeSecurityDescriptor( &sd, SECURITY_DESCRIPTOR_REVISION );
    SetSecurityDescriptorDacl( &sd, TRUE, acl, FALSE );
    GetTempPathW( ARRAY_SIZE(dir), dir );
    wcscat( dir, L"wexsd3" );
    ret = CreateDirectoryW( dir, &sa );
    ok( ret, "CreateDirectory error %lu\n", GetLastError() );

    /* read back as set: the two ACEs, protected */
    err = GetNamedSecurityInfoW( dir, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, &read_acl, NULL,
                                 (PSECURITY_DESCRIPTOR *)&read_sd );
    ok( !err, "GetNamedSecurityInfo error %lu\n", err );
    if (!err)
    {
        GetAclInformation( read_acl, &info, sizeof(info), AclSizeInformation );
        ok( info.AceCount == 2, "the folder reads back %lu ACEs\n", info.AceCount );
        GetSecurityDescriptorControl( read_sd, &control, &revision );
        ok( control & SE_DACL_PROTECTED, "control %#x\n", control );
        LocalFree( read_sd );
    }

    /* SetSecurityInfo on a file of an ordinary program reads back too: the user and Users, protected */
    swprintf( closed, ARRAY_SIZE(closed), L"%s\\closed.txt", dir );
    file = CreateFileW( closed, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL );
    ok( file != INVALID_HANDLE_VALUE, "CreateFile error %lu\n", GetLastError() );
    CloseHandle( file );
    InitializeAcl( acl2, sizeof(acl2_buf), ACL_REVISION );
    AddAccessAllowedAce( acl2, ACL_REVISION, FILE_ALL_ACCESS, user->User.Sid );
    AddAccessAllowedAce( acl2, ACL_REVISION, FILE_GENERIC_READ, users );
    err = SetNamedSecurityInfoW( closed, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                                 NULL, NULL, acl2, NULL );
    ok( !err, "SetNamedSecurityInfo error %lu\n", err );
    err = GetNamedSecurityInfoW( closed, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, &read_acl, NULL,
                                 (PSECURITY_DESCRIPTOR *)&read_sd );
    ok( !err, "GetNamedSecurityInfo error %lu\n", err );
    if (!err)
    {
        ACCESS_ALLOWED_ACE *ace;

        GetAclInformation( read_acl, &info, sizeof(info), AclSizeInformation );
        ok( info.AceCount == 2, "the file reads back %lu ACEs\n", info.AceCount );
        if (info.AceCount == 2 && GetAce( read_acl, 1, (void **)&ace ))
            ok( EqualSid( &ace->SidStart, users ), "second ACE %s\n", debugstr_sid( &ace->SidStart ) );
        LocalFree( read_sd );
    }
    /* the ordinary program still opens it as before */
    file = CreateFileW( closed, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL );
    ok( file != INVALID_HANDLE_VALUE, "reopen error %lu\n", GetLastError() );
    CloseHandle( file );

    /* the sandbox: may add to the folder, may write what is made there later, may not write the closed file */
    swprintf( inner, ARRAY_SIZE(inner), L"%s\\fromsandbox.txt", dir );
    swprintf( later, ARRAY_SIZE(later), L"%s\\later.txt", dir );
    file = CreateFileW( later, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL );
    ok( file != INVALID_HANDLE_VALUE, "CreateFile error %lu\n", GetLastError() );
    CloseHandle( file );

    ret = SetThreadToken( NULL, everyone_imp );
    ok( ret, "SetThreadToken error %lu\n", GetLastError() );
    file = CreateFileW( inner, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL );
    ok( file != INVALID_HANDLE_VALUE, "the sandbox cannot add to the folder: error %lu\n", GetLastError() );
    CloseHandle( file );
    file = CreateFileW( later, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL );
    ok( file != INVALID_HANDLE_VALUE, "the sandbox cannot write the inherited file: error %lu\n", GetLastError() );
    CloseHandle( file );
    file = CreateFileW( closed, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL );
    ok( file == INVALID_HANDLE_VALUE && GetLastError() == ERROR_ACCESS_DENIED,
        "the sandbox wrote the closed file: %p error %lu\n", file, GetLastError() );
    if (file != INVALID_HANDLE_VALUE) CloseHandle( file );
    RevertToSelf();

    /* the read-only attribute leaves the DACL as it is, as on Windows: set and cleared, the file reads back its two ACEs,
     * and the sandbox still may not write it (it is not judged by what the folder would give) */
    ret = SetFileAttributesW( closed, FILE_ATTRIBUTE_READONLY );
    ok( ret, "SetFileAttributes error %lu\n", GetLastError() );
    err = GetNamedSecurityInfoW( closed, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, &read_acl, NULL,
                                 (PSECURITY_DESCRIPTOR *)&read_sd );
    ok( !err, "GetNamedSecurityInfo error %lu\n", err );
    if (!err)
    {
        GetAclInformation( read_acl, &info, sizeof(info), AclSizeInformation );
        ok( info.AceCount == 2, "read-only: the file reads back %lu ACEs\n", info.AceCount );
        LocalFree( read_sd );
    }
    ret = SetFileAttributesW( closed, FILE_ATTRIBUTE_NORMAL );
    ok( ret, "SetFileAttributes error %lu\n", GetLastError() );
    err = GetNamedSecurityInfoW( closed, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, &read_acl, NULL,
                                 (PSECURITY_DESCRIPTOR *)&read_sd );
    ok( !err, "GetNamedSecurityInfo error %lu\n", err );
    if (!err)
    {
        GetAclInformation( read_acl, &info, sizeof(info), AclSizeInformation );
        ok( info.AceCount == 2, "read-only cleared: the file reads back %lu ACEs\n", info.AceCount );
        LocalFree( read_sd );
    }
    ret = SetThreadToken( NULL, everyone_imp );
    ok( ret, "SetThreadToken error %lu\n", GetLastError() );
    file = CreateFileW( closed, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL );
    ok( file == INVALID_HANDLE_VALUE && GetLastError() == ERROR_ACCESS_DENIED,
        "after read-only the sandbox wrote the closed file: %p error %lu\n", file, GetLastError() );
    if (file != INVALID_HANDLE_VALUE) CloseHandle( file );
    RevertToSelf();

    DeleteFileW( inner );
    DeleteFileW( later );
    ret = DeleteFileW( closed );
    ok( ret, "DeleteFile error %lu\n", GetLastError() );
    ret = RemoveDirectoryW( dir );
    ok( ret, "RemoveDirectory error %lu\n", GetLastError() );
    FreeSid( everyone );
    FreeSid( users );
    CloseHandle( everyone_imp );
    CloseHandle( restricted );
    CloseHandle( process_token );
}

/* Wine (step 3 of docs/STORED_FILE_DESCRIPTORS.md): the key of the stored descriptors, wexsd.key in the prefix, is never
 * a confined token's, whatever its mode says: not to read, delete, or replace by a rename onto its name. A token restricted
 * to the user, whom the mode grants all */
static void test_stored_sd_key(void)
{
    WCHAR *(CDECL *pwine_get_dos_file_name)( const char * ) =
        (void *)GetProcAddress( GetModuleHandleA( "kernel32.dll" ), "wine_get_dos_file_name" );
    static const char data[] = "data";
    char prefix[MAX_PATH], unix_key[MAX_PATH + 16];
    BYTE user_buf[256];
    TOKEN_USER *user = (TOKEN_USER *)user_buf;
    SID_AND_ATTRIBUTES restricting;
    HANDLE process_token, restricted, user_imp, file;
    WCHAR *key, other[MAX_PATH];
    DWORD len;
    BOOL ret;

    if (!pwine_get_dos_file_name || !GetEnvironmentVariableA( "WINEPREFIX", prefix, sizeof(prefix) ))
    {
        skip( "not Wine, or no WINEPREFIX\n" );
        return;
    }
    sprintf( unix_key, "%s/wexsd.key", prefix );
    if (!(key = pwine_get_dos_file_name( unix_key )) || GetFileAttributesW( key ) == INVALID_FILE_ATTRIBUTES)
    {
        skip( "no key of stored descriptors\n" );
        HeapFree( GetProcessHeap(), 0, key );
        return;
    }
    ret = OpenProcessToken( GetCurrentProcess(), TOKEN_ALL_ACCESS, &process_token );
    ok( ret, "OpenProcessToken error %lu\n", GetLastError() );
    GetTokenInformation( process_token, TokenUser, user_buf, sizeof(user_buf), &len );
    restricting.Sid = user->User.Sid;
    restricting.Attributes = 0;
    ret = CreateRestrictedToken( process_token, DISABLE_MAX_PRIVILEGE, 0, NULL, 0, NULL, 1, &restricting, &restricted );
    ok( ret, "CreateRestrictedToken error %lu\n", GetLastError() );
    DuplicateTokenEx( restricted, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenImpersonation, &user_imp );
    GetTempPathW( MAX_PATH, other );
    wcscat( other, L"wexkey.txt" );
    put_file( other, data );

    ret = SetThreadToken( NULL, user_imp );
    ok( ret, "SetThreadToken error %lu\n", GetLastError() );
    SetLastError( 0xdeadbeef );
    file = CreateFileW( key, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL );
    ok( file == INVALID_HANDLE_VALUE && GetLastError() == ERROR_ACCESS_DENIED, "key read: got %p error %lu\n", file, GetLastError() );
    if (file != INVALID_HANDLE_VALUE) CloseHandle( file );
    SetLastError( 0xdeadbeef );
    ret = DeleteFileW( key );
    ok( !ret && GetLastError() == ERROR_ACCESS_DENIED, "key delete: got %d error %lu\n", ret, GetLastError() );
    SetLastError( 0xdeadbeef );
    ret = MoveFileExW( other, key, MOVEFILE_REPLACE_EXISTING );
    ok( !ret && GetLastError() == ERROR_ACCESS_DENIED, "key replace: got %d error %lu\n", ret, GetLastError() );
    ret = SetThreadToken( NULL, NULL );
    ok( ret, "SetThreadToken error %lu\n", GetLastError() );

    ok( GetFileAttributesW( key ) != INVALID_FILE_ATTRIBUTES, "the key is gone\n" );
    DeleteFileW( other );
    HeapFree( GetProcessHeap(), 0, key );
    CloseHandle( user_imp );
    CloseHandle( restricted );
    CloseHandle( process_token );
}

/* the integrity RID of a file's or folder's mandatory label (its own or inherited) and its ACE flags; 0 for none */
static DWORD label_of( const WCHAR *path, BYTE *flags )
{
    union { SECURITY_DESCRIPTOR_RELATIVE sd; char buf[512]; } u;
    SYSTEM_MANDATORY_LABEL_ACE *ace;
    BOOL present, defaulted;
    HANDLE file;
    DWORD size;
    PACL sacl;

    *flags = 0;
    file = CreateFileW( path, READ_CONTROL, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                        FILE_FLAG_BACKUP_SEMANTICS, NULL );
    if (file == INVALID_HANDLE_VALUE) return 0;
    if (!GetKernelObjectSecurity( file, LABEL_SECURITY_INFORMATION, &u, sizeof(u), &size ) ||
        !GetSecurityDescriptorSacl( &u, &present, &sacl, &defaulted ) || !present || !sacl || !sacl->AceCount ||
        !GetAce( sacl, 0, (void **)&ace ) || ace->Header.AceType != SYSTEM_MANDATORY_LABEL_ACE_TYPE)
    {
        CloseHandle( file );
        return 0;
    }
    CloseHandle( file );
    *flags = ace->Header.AceFlags;
    return *GetSidSubAuthority( &ace->SidStart, *GetSidSubAuthorityCount( &ace->SidStart ) - 1 );
}

/* the folders that Windows labels Low (measured on Windows 11): LocalLow, and Local\Temp\Low where it exists, carry a Low
 * label that what is in them inherits; Documents has none. In Wine the server sets them at each logon (wineboot), with the
 * stored descriptors' key: root's server never has one (stored_sd.c, load_key), so these rows and the others on labelled
 * folders fail when the test runs as root, with or without enforcement; run it as an ordinary user (the harness's "user") */
static void test_low_known_folders(void)
{
    WCHAR profile[MAX_PATH], local[MAX_PATH], path[MAX_PATH];
    DWORD rid;
    BYTE flags;

    if (!GetEnvironmentVariableW( L"USERPROFILE", profile, MAX_PATH ) ||
        !GetEnvironmentVariableW( L"LOCALAPPDATA", local, MAX_PATH ))
    {
        skip( "no profile\n" );
        return;
    }
    swprintf( path, MAX_PATH, L"%ls\\AppData\\LocalLow", profile );
    rid = label_of( path, &flags );
    ok( rid == SECURITY_MANDATORY_LOW_RID && (flags & (OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE)) ==
        (OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE) && !(flags & INHERITED_ACE),
        "LocalLow: label %#lx flags %#x\n", rid, flags );
    swprintf( path, MAX_PATH, L"%ls\\Temp\\Low", local );
    if (GetFileAttributesW( path ) != INVALID_FILE_ATTRIBUTES)
    {
        rid = label_of( path, &flags );
        ok( rid == SECURITY_MANDATORY_LOW_RID, "Temp\\Low: label %#lx flags %#x\n", rid, flags );
    }
    swprintf( path, MAX_PATH, L"%ls\\Documents", profile );
    if (GetFileAttributesW( path ) != INVALID_FILE_ATTRIBUTES)
    {
        rid = label_of( path, &flags );
        ok( !rid, "Documents: label %#lx flags %#x\n", rid, flags );
    }
}

/* give a file or folder a mandatory label; the Win32 error, 0 when done */
static DWORD set_label( const WCHAR *path, DWORD rid, BYTE flags )
{
    SID_IDENTIFIER_AUTHORITY auth = { SECURITY_MANDATORY_LABEL_AUTHORITY };
    SECURITY_DESCRIPTOR sd;
    char acl_buf[64];
    PACL acl = (PACL)acl_buf;
    DWORD err = 0;
    HANDLE file;
    PSID sid;

    file = CreateFileW( path, WRITE_OWNER, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                        FILE_FLAG_BACKUP_SEMANTICS, NULL );
    if (file == INVALID_HANDLE_VALUE) return GetLastError();
    AllocateAndInitializeSid( &auth, 1, rid, 0, 0, 0, 0, 0, 0, 0, &sid );
    InitializeAcl( acl, sizeof(acl_buf), ACL_REVISION );
    AddMandatoryAce( acl, ACL_REVISION, flags, SYSTEM_MANDATORY_LABEL_NO_WRITE_UP, sid );
    InitializeSecurityDescriptor( &sd, SECURITY_DESCRIPTOR_REVISION );
    SetSecurityDescriptorSacl( &sd, TRUE, acl, FALSE );
    if (!SetKernelObjectSecurity( file, LABEL_SECURITY_INFORMATION, &sd )) err = GetLastError();
    FreeSid( sid );
    CloseHandle( file );
    return err;
}

/* B369: a thread of low integrity may read what has no label, but not write, change or delete it, nor add to such a folder
 * (no write up: Windows treats an object without a label as Medium). A folder labelled Low, and what it holds, it may
 * change; what it makes gets its label. MAXIMUM_ALLOWED gives the smaller mask. As measured on Windows 11 */
static void test_low_integrity_files(void)
{
    static const char data[] = "data";
    static const DWORD write_rights = FILE_WRITE_DATA | FILE_APPEND_DATA | FILE_WRITE_EA | FILE_WRITE_ATTRIBUTES |
                                      FILE_DELETE_CHILD | DELETE | WRITE_DAC | WRITE_OWNER;
    SID_IDENTIFIER_AUTHORITY label_auth = { SECURITY_MANDATORY_LABEL_AUTHORITY };
    WCHAR dir[MAX_PATH], med[MAX_PATH], low[MAX_PATH], lowni[MAX_PATH], path[MAX_PATH], sub[MAX_PATH], plain[MAX_PATH];
    TOKEN_MANDATORY_LABEL label;
    HANDLE process_token, low_token, file;
    DWORD rid, len, err;
    PSID low_sid;
    BYTE flags;
    BOOL ret;

    ret = OpenProcessToken( GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &process_token );
    ok( ret, "OpenProcessToken error %lu\n", GetLastError() );
    ret = DuplicateTokenEx( process_token, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenImpersonation, &low_token );
    ok( ret, "DuplicateTokenEx error %lu\n", GetLastError() );
    AllocateAndInitializeSid( &label_auth, 1, SECURITY_MANDATORY_LOW_RID, 0, 0, 0, 0, 0, 0, 0, &low_sid );
    label.Label.Sid = low_sid;
    label.Label.Attributes = SE_GROUP_INTEGRITY;
    ret = SetTokenInformation( low_token, TokenIntegrityLevel, &label, sizeof(label) + GetLengthSid( low_sid ) );
    ok( ret, "TokenIntegrityLevel error %lu\n", GetLastError() );

    GetTempPathW( MAX_PATH, dir );
    swprintf( dir + wcslen( dir ), MAX_PATH - wcslen( dir ), L"wexlow%lu", GetCurrentProcessId() );
    ret = CreateDirectoryW( dir, NULL );
    ok( ret, "CreateDirectory error %lu\n", GetLastError() );
    swprintf( med, MAX_PATH, L"%ls\\med", dir );
    swprintf( low, MAX_PATH, L"%ls\\low", dir );
    swprintf( lowni, MAX_PATH, L"%ls\\lowni", dir );
    CreateDirectoryW( med, NULL );
    CreateDirectoryW( low, NULL );
    CreateDirectoryW( lowni, NULL );
    /* a folder made before low got its label: no descriptor of its own (as the folders made in LocalLow before step 3, or
     * by a Linux program), so what it holds is judged by low's */
    swprintf( plain, MAX_PATH, L"%ls\\plain", low );
    ret = CreateDirectoryW( plain, NULL );
    ok( ret, "CreateDirectory plain error %lu\n", GetLastError() );
    err = set_label( low, SECURITY_MANDATORY_LOW_RID, OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE );
    ok( !err, "label low: error %lu\n", err );
    err = set_label( lowni, SECURITY_MANDATORY_LOW_RID, 0 );
    ok( !err, "label lowni: error %lu\n", err );
    swprintf( path, MAX_PATH, L"%ls\\f.txt", med );
    put_file( path, data );
    swprintf( path, MAX_PATH, L"%ls\\f.txt", low );
    put_file( path, data );

    /* read back: none on what has no label, an inherited one on what a Low folder holds */
    rid = label_of( med, &flags );
    ok( !rid, "med: label %#lx\n", rid );
    rid = label_of( low, &flags );
    ok( rid == SECURITY_MANDATORY_LOW_RID && (flags & (OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE)) ==
        (OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE), "low: label %#lx flags %#x\n", rid, flags );
    rid = label_of( path, &flags );
    ok( rid == SECURITY_MANDATORY_LOW_RID && !(flags & (OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE)),
        "low\\f.txt: label %#lx flags %#x\n", rid, flags );

    /* a label above the caller's own integrity (High for an elevated process, which may set High) */
    {
        BYTE il_buf[64];
        TOKEN_MANDATORY_LABEL *il = (TOKEN_MANDATORY_LABEL *)il_buf;
        DWORD own = 0;

        if (GetTokenInformation( process_token, TokenIntegrityLevel, il_buf, sizeof(il_buf), &len ))
            own = *GetSidSubAuthority( il->Label.Sid, *GetSidSubAuthorityCount( il->Label.Sid ) - 1 );
        rid = own < SECURITY_MANDATORY_HIGH_RID ? SECURITY_MANDATORY_HIGH_RID : SECURITY_MANDATORY_SYSTEM_RID;
        err = set_label( med, rid, 0 );
        ok( err == ERROR_INVALID_LABEL, "label %#lx above %#lx: error %lu\n", rid, own, err );
    }

    /* a file moved or hard-linked into a Low folder keeps what it had (Medium): Windows keeps the descriptor */
    swprintf( path, MAX_PATH, L"%ls\\m.txt", med );
    put_file( path, data );
    swprintf( sub, MAX_PATH, L"%ls\\m.txt", low );
    ret = MoveFileW( path, sub );
    ok( ret, "MoveFile error %lu\n", GetLastError() );
    swprintf( path, MAX_PATH, L"%ls\\h.txt", med );
    put_file( path, data );
    swprintf( sub, MAX_PATH, L"%ls\\hl.txt", low );
    ret = CreateHardLinkW( sub, path, NULL );
    ok( ret, "CreateHardLink error %lu\n", GetLastError() );
    ret = DeleteFileW( path );
    ok( ret, "DeleteFile error %lu\n", GetLastError() );
    /* the same into a folder below the Low one that has no descriptor of its own */
    swprintf( path, MAX_PATH, L"%ls\\pm.txt", med );
    put_file( path, data );
    swprintf( sub, MAX_PATH, L"%ls\\pm.txt", plain );
    ret = MoveFileW( path, sub );
    ok( ret, "MoveFile plain error %lu\n", GetLastError() );
    swprintf( path, MAX_PATH, L"%ls\\ph.txt", med );
    put_file( path, data );
    swprintf( sub, MAX_PATH, L"%ls\\ph.txt", plain );
    ret = CreateHardLinkW( sub, path, NULL );
    ok( ret, "CreateHardLink plain error %lu\n", GetLastError() );
    ret = DeleteFileW( path );
    ok( ret, "DeleteFile error %lu\n", GetLastError() );

    ret = SetThreadToken( NULL, low_token );
    ok( ret, "SetThreadToken error %lu\n", GetLastError() );

    /* a file without a label: read, never write */
    swprintf( path, MAX_PATH, L"%ls\\f.txt", med );
    file = CreateFileW( path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL );
    ok( file != INVALID_HANDLE_VALUE, "med read: error %lu\n", GetLastError() );
    CloseHandle( file );
    SetLastError( 0xdeadbeef );
    file = CreateFileW( path, GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL );
    ok( file == INVALID_HANDLE_VALUE && GetLastError() == ERROR_ACCESS_DENIED, "med write: got %p error %lu\n", file, GetLastError() );
    if (file != INVALID_HANDLE_VALUE) CloseHandle( file );
    SetLastError( 0xdeadbeef );
    file = CreateFileW( path, FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL );
    ok( file == INVALID_HANDLE_VALUE && GetLastError() == ERROR_ACCESS_DENIED, "med attributes: got %p error %lu\n", file, GetLastError() );
    if (file != INVALID_HANDLE_VALUE) CloseHandle( file );
    SetLastError( 0xdeadbeef );
    file = CreateFileW( path, DELETE, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL );
    ok( file == INVALID_HANDLE_VALUE && GetLastError() == ERROR_ACCESS_DENIED, "med delete: got %p error %lu\n", file, GetLastError() );
    if (file != INVALID_HANDLE_VALUE) CloseHandle( file );
    SetLastError( 0xdeadbeef );
    file = CreateFileW( path, WRITE_DAC, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL );
    ok( file == INVALID_HANDLE_VALUE && GetLastError() == ERROR_ACCESS_DENIED, "med WRITE_DAC: got %p error %lu\n", file, GetLastError() );
    if (file != INVALID_HANDLE_VALUE) CloseHandle( file );
    SetLastError( 0xdeadbeef );
    ret = DeleteFileW( path );
    ok( !ret && GetLastError() == ERROR_ACCESS_DENIED, "med DeleteFile: got %d error %lu\n", ret, GetLastError() );
    file = CreateFileW( path, MAXIMUM_ALLOWED, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL );
    ok( file != INVALID_HANDLE_VALUE, "med maximum: error %lu\n", GetLastError() );
    if (file != INVALID_HANDLE_VALUE)
    {
        ACCESS_MASK access = granted_access( file );
        ok( (access & FILE_READ_DATA) && !(access & write_rights), "med maximum: granted %#lx\n", access );
        CloseHandle( file );
    }
    err = set_label( path, SECURITY_MANDATORY_LOW_RID, 0 );
    ok( err == ERROR_ACCESS_DENIED, "med label: error %lu\n", err );
    /* a hard link to it in a Low folder would make it writable by its new name */
    swprintf( sub, MAX_PATH, L"%ls\\link.txt", low );
    SetLastError( 0xdeadbeef );
    ret = CreateHardLinkW( sub, path, NULL );
    ok( !ret && GetLastError() == ERROR_ACCESS_DENIED, "med hard link: got %d error %lu\n", ret, GetLastError() );
    if (ret) DeleteFileW( sub );
    swprintf( path, MAX_PATH, L"%ls\\g.txt", med );
    SetLastError( 0xdeadbeef );
    file = CreateFileW( path, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL );
    ok( file == INVALID_HANDLE_VALUE && GetLastError() == ERROR_ACCESS_DENIED, "med create: got %p error %lu\n", file, GetLastError() );
    if (file != INVALID_HANDLE_VALUE) CloseHandle( file );
    swprintf( sub, MAX_PATH, L"%ls\\sub", med );
    SetLastError( 0xdeadbeef );
    ret = CreateDirectoryW( sub, NULL );
    ok( !ret && GetLastError() == ERROR_ACCESS_DENIED, "med directory: got %d error %lu\n", ret, GetLastError() );

    /* a folder labelled Low: all of it, and what is made there is Low */
    swprintf( path, MAX_PATH, L"%ls\\f.txt", low );
    file = CreateFileW( path, GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL );
    ok( file != INVALID_HANDLE_VALUE, "low write: error %lu\n", GetLastError() );
    CloseHandle( file );
    err = set_label( path, SECURITY_MANDATORY_LOW_RID, 0 );
    ok( !err, "low label: error %lu\n", err );
    err = set_label( path, SECURITY_MANDATORY_MEDIUM_RID, 0 );
    ok( err == ERROR_INVALID_LABEL, "low Medium label: error %lu\n", err );
    swprintf( path, MAX_PATH, L"%ls\\g.txt", low );
    file = CreateFileW( path, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL );
    ok( file != INVALID_HANDLE_VALUE, "low create: error %lu\n", GetLastError() );
    ret = WriteFile( file, data, 4, &len, NULL );
    ok( ret, "low WriteFile error %lu\n", GetLastError() );
    CloseHandle( file );
    file = CreateFileW( path, MAXIMUM_ALLOWED, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL );
    ok( file != INVALID_HANDLE_VALUE, "low maximum: error %lu\n", GetLastError() );
    if (file != INVALID_HANDLE_VALUE)
    {
        ACCESS_MASK access = granted_access( file );
        ok( (access & (FILE_WRITE_DATA | DELETE)) == (FILE_WRITE_DATA | DELETE), "low maximum: granted %#lx\n", access );
        CloseHandle( file );
    }
    rid = label_of( path, &flags );
    ok( rid == SECURITY_MANDATORY_LOW_RID, "low\\g.txt: label %#lx\n", rid );
    swprintf( sub, MAX_PATH, L"%ls\\link.txt", low );
    ret = CreateHardLinkW( sub, path, NULL );
    ok( ret, "low hard link: error %lu\n", GetLastError() );
    ret = DeleteFileW( sub );
    ok( ret, "low hard link delete: error %lu\n", GetLastError() );
    ret = DeleteFileW( path );
    ok( ret, "low delete: error %lu\n", GetLastError() );
    swprintf( sub, MAX_PATH, L"%ls\\sub", low );
    ret = CreateDirectoryW( sub, NULL );
    ok( ret, "low directory: error %lu\n", GetLastError() );
    rid = label_of( sub, &flags );
    ok( rid == SECURITY_MANDATORY_LOW_RID && (flags & (OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE)) ==
        (OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE), "low\\sub: label %#lx flags %#x\n", rid, flags );
    swprintf( path, MAX_PATH, L"%ls\\h.txt", sub );
    file = CreateFileW( path, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL );
    ok( file != INVALID_HANDLE_VALUE, "low\\sub create: error %lu\n", GetLastError() );
    CloseHandle( file );
    ret = DeleteFileW( path );
    ok( ret, "low\\sub delete: error %lu\n", GetLastError() );
    ret = RemoveDirectoryW( sub );
    ok( ret, "low\\sub remove: error %lu\n", GetLastError() );

    /* a Low folder whose label is not inherited: what a Low thread makes there still gets its label */
    swprintf( path, MAX_PATH, L"%ls\\n.txt", lowni );
    file = CreateFileW( path, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL );
    ok( file != INVALID_HANDLE_VALUE, "lowni create: error %lu\n", GetLastError() );
    CloseHandle( file );
    rid = label_of( path, &flags );
    ok( rid == SECURITY_MANDATORY_LOW_RID, "lowni\\n.txt: label %#lx\n", rid );
    ret = DeleteFileW( path );
    ok( ret, "lowni delete: error %lu\n", GetLastError() );

    swprintf( path, MAX_PATH, L"%ls\\m.txt", low );
    SetLastError( 0xdeadbeef );
    file = CreateFileW( path, GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL );
    ok( file == INVALID_HANDLE_VALUE && GetLastError() == ERROR_ACCESS_DENIED, "moved write: got %p error %lu\n", file, GetLastError() );
    if (file != INVALID_HANDLE_VALUE) CloseHandle( file );
    swprintf( path, MAX_PATH, L"%ls\\hl.txt", low );
    SetLastError( 0xdeadbeef );
    file = CreateFileW( path, GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL );
    ok( file == INVALID_HANDLE_VALUE && GetLastError() == ERROR_ACCESS_DENIED, "linked write: got %p error %lu\n", file, GetLastError() );
    if (file != INVALID_HANDLE_VALUE) CloseHandle( file );
    swprintf( path, MAX_PATH, L"%ls\\pm.txt", plain );
    SetLastError( 0xdeadbeef );
    file = CreateFileW( path, GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL );
    ok( file == INVALID_HANDLE_VALUE && GetLastError() == ERROR_ACCESS_DENIED, "moved below write: got %p error %lu\n", file, GetLastError() );
    if (file != INVALID_HANDLE_VALUE) CloseHandle( file );
    swprintf( path, MAX_PATH, L"%ls\\ph.txt", plain );
    SetLastError( 0xdeadbeef );
    file = CreateFileW( path, GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL );
    ok( file == INVALID_HANDLE_VALUE && GetLastError() == ERROR_ACCESS_DENIED, "linked below write: got %p error %lu\n", file, GetLastError() );
    if (file != INVALID_HANDLE_VALUE) CloseHandle( file );

    ret = SetThreadToken( NULL, NULL );
    ok( ret, "SetThreadToken error %lu\n", GetLastError() );

    swprintf( path, MAX_PATH, L"%ls\\f.txt", med );
    ok( file_size_of( path ) == strlen( data ), "med\\f.txt has %lu bytes\n", file_size_of( path ) );
    DeleteFileW( path );
    swprintf( path, MAX_PATH, L"%ls\\f.txt", low );
    DeleteFileW( path );
    swprintf( path, MAX_PATH, L"%ls\\m.txt", low );
    ret = DeleteFileW( path );
    ok( ret, "moved delete: error %lu\n", GetLastError() );
    swprintf( path, MAX_PATH, L"%ls\\hl.txt", low );
    ret = DeleteFileW( path );
    ok( ret, "linked delete: error %lu\n", GetLastError() );
    swprintf( path, MAX_PATH, L"%ls\\pm.txt", plain );
    ret = DeleteFileW( path );
    ok( ret, "moved below delete: error %lu\n", GetLastError() );
    swprintf( path, MAX_PATH, L"%ls\\ph.txt", plain );
    ret = DeleteFileW( path );
    ok( ret, "linked below delete: error %lu\n", GetLastError() );
    RemoveDirectoryW( plain );
    RemoveDirectoryW( med );
    RemoveDirectoryW( low );
    RemoveDirectoryW( lowni );
    ret = RemoveDirectoryW( dir );
    ok( ret, "RemoveDirectory error %lu\n", GetLastError() );
    FreeSid( low_sid );
    CloseHandle( low_token );
    CloseHandle( process_token );
}

/* B369: the child of test_restricted_token_dup. Its primary token is restricted to the null SID; its first thread runs
 * with a token restricted to the user and the groups (as Chromium starts a renderer), opens its own handle, then drops
 * that token. Neither its own handle nor an inherited one may be duplicated with more rights than it has: there is no
 * descriptor in the handle to grant them. The result is the exit code (a detached child has no output) */
static void restricted_dup_child( HANDLE inherited, const char *path )
{
    HANDLE own, dup, self = GetCurrentProcess();
    DWORD result = 0, len;
    char buf[4];

    own = CreateFileA( path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL );
    if (own == INVALID_HANDLE_VALUE) result |= 0x1;
    if (!RevertToSelf()) result |= 0x2;
    if (!ReadFile( inherited, buf, sizeof(buf), &len, NULL )) result |= 0x4;

    SetLastError( 0xdeadbeef );
    if (DuplicateHandle( self, inherited, self, &dup, DELETE, FALSE, 0 ))
    {
        result |= 0x10;
        CloseHandle( dup );
    }
    else if (GetLastError() != ERROR_ACCESS_DENIED) result |= 0x20;
    if (own != INVALID_HANDLE_VALUE)
    {
        SetLastError( 0xdeadbeef );
        if (DuplicateHandle( self, own, self, &dup, DELETE | GENERIC_READ, FALSE, 0 ))
        {
            result |= 0x40;
            CloseHandle( dup );
        }
        else if (GetLastError() != ERROR_ACCESS_DENIED) result |= 0x80;
        if (DuplicateHandle( self, own, self, &dup, 0, FALSE, DUPLICATE_SAME_ACCESS )) CloseHandle( dup );
        else result |= 0x100;
        CloseHandle( own );
    }
    if (DuplicateHandle( self, inherited, self, &dup, GENERIC_READ, FALSE, 0 )) CloseHandle( dup );
    else result |= 0x200;
    ExitProcess( result );
}

/* B369: handles and MAXIMUM_ALLOWED for restricted tokens */
static void test_restricted_token_dup(void)
{
    static const char data[] = "data";
    SID_IDENTIFIER_AUTHORITY null_auth = { SECURITY_NULL_SID_AUTHORITY };
    BYTE user_buf[256], acl_buf[256];
    TOKEN_USER *user = (TOKEN_USER *)user_buf;
    TOKEN_GROUPS *groups;
    SID_AND_ATTRIBUTES disable, *restricting;
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    OBJECT_BASIC_INFORMATION info;
    PROCESS_INFORMATION pi;
    STARTUPINFOA si = { sizeof(si) };
    char path[MAX_PATH], ro[MAX_PATH], cmdline[MAX_PATH * 2 + 64];
    HANDLE process_token, primary, restricted, first_thread, user_imp, inherited, file;
    ACL *acl = (ACL *)acl_buf;
    NTSTATUS status;
    PSID null_sid;
    DWORD len, code, i;
    BOOL ret;

    ret = OpenProcessToken( GetCurrentProcess(), TOKEN_ALL_ACCESS, &process_token );
    ok( ret, "OpenProcessToken error %lu\n", GetLastError() );
    ret = GetTokenInformation( process_token, TokenUser, user_buf, sizeof(user_buf), &len );
    ok( ret, "GetTokenInformation error %lu\n", GetLastError() );
    GetTokenInformation( process_token, TokenGroups, NULL, 0, &len );
    groups = malloc( len );
    ret = GetTokenInformation( process_token, TokenGroups, groups, len, &len );
    ok( ret, "GetTokenInformation error %lu\n", GetLastError() );
    AllocateAndInitializeSid( &null_auth, 1, SECURITY_NULL_RID, 0, 0, 0, 0, 0, 0, 0, &null_sid );

    GetTempPathA( MAX_PATH, path );
    sprintf( ro, "%swexsbxro%lu.txt", path, GetCurrentProcessId() );
    sprintf( path + strlen( path ), "wexsbxdup%lu.txt", GetCurrentProcessId() );
    file = CreateFileA( path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL );
    ok( file != INVALID_HANDLE_VALUE, "CreateFile error %lu\n", GetLastError() );
    WriteFile( file, data, strlen( data ), &len, NULL );
    CloseHandle( file );

    /* MAXIMUM_ALLOWED on a file whose descriptor grants the user only reading, for a token restricted to the user */
    file = CreateFileA( ro, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL );
    ok( file != INVALID_HANDLE_VALUE, "CreateFile error %lu\n", GetLastError() );
    CloseHandle( file );
    InitializeAcl( acl, sizeof(acl_buf), ACL_REVISION );
    AddAccessAllowedAce( acl, ACL_REVISION, FILE_GENERIC_READ, user->User.Sid );
    code = SetNamedSecurityInfoA( ro, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                                  NULL, NULL, acl, NULL );
    ok( !code, "SetNamedSecurityInfo error %lu\n", code );
    restricting = malloc( sizeof(*restricting) );
    restricting[0].Sid = user->User.Sid;
    restricting[0].Attributes = 0;
    ret = CreateRestrictedToken( process_token, 0, 0, NULL, 0, NULL, 1, restricting, &restricted );
    ok( ret, "CreateRestrictedToken error %lu\n", GetLastError() );
    ret = DuplicateTokenEx( restricted, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenImpersonation, &user_imp );
    ok( ret, "DuplicateTokenEx error %lu\n", GetLastError() );
    CloseHandle( restricted );
    free( restricting );
    ret = SetThreadToken( NULL, user_imp );
    ok( ret, "SetThreadToken error %lu\n", GetLastError() );
    file = CreateFileA( ro, MAXIMUM_ALLOWED, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL );
    ok( file != INVALID_HANDLE_VALUE, "maximum on a read-only file: error %lu\n", GetLastError() );
    if (file != INVALID_HANDLE_VALUE)
    {
        status = NtQueryObject( file, ObjectBasicInformation, &info, sizeof(info), NULL );
        ok( !status, "NtQueryObject %#lx\n", status );
        ok( info.GrantedAccess & FILE_READ_DATA, "granted %#lx\n", info.GrantedAccess );
        ok( !(info.GrantedAccess & (FILE_WRITE_DATA | FILE_APPEND_DATA)), "granted %#lx\n", info.GrantedAccess );
        CloseHandle( file );
    }
    SetThreadToken( NULL, NULL );
    CloseHandle( user_imp );
    InitializeAcl( acl, sizeof(acl_buf), ACL_REVISION );
    AddAccessAllowedAce( acl, ACL_REVISION, FILE_ALL_ACCESS, user->User.Sid );
    SetNamedSecurityInfoA( ro, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                           NULL, NULL, acl, NULL );
    ok( DeleteFileA( ro ), "DeleteFile error %lu\n", GetLastError() );

    /* the child: primary token as Chromium's renderer, the first thread restricted to the user and the groups */
    disable.Sid = user->User.Sid;
    disable.Attributes = 0;
    restricting = malloc( sizeof(*restricting) );
    restricting[0].Sid = null_sid;
    restricting[0].Attributes = 0;
    ret = CreateRestrictedToken( process_token, DISABLE_MAX_PRIVILEGE, 1, &disable, 0, NULL, 1, restricting, &primary );
    ok( ret, "CreateRestrictedToken error %lu\n", GetLastError() );
    free( restricting );
    restricting = malloc( (groups->GroupCount + 1) * sizeof(*restricting) );
    restricting[0].Sid = user->User.Sid;
    restricting[0].Attributes = 0;
    for (i = 0, len = 1; i < groups->GroupCount; i++)
    {
        if (groups->Groups[i].Attributes & SE_GROUP_INTEGRITY) continue;
        restricting[len].Sid = groups->Groups[i].Sid;
        restricting[len++].Attributes = 0;
    }
    ret = CreateRestrictedToken( process_token, DISABLE_MAX_PRIVILEGE, 0, NULL, 0, NULL, len, restricting, &restricted );
    ok( ret, "CreateRestrictedToken error %lu\n", GetLastError() );
    ret = DuplicateTokenEx( restricted, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenImpersonation, &first_thread );
    ok( ret, "DuplicateTokenEx error %lu\n", GetLastError() );
    CloseHandle( restricted );
    free( restricting );

    inherited = CreateFileA( path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, &sa, OPEN_EXISTING, 0, NULL );
    ok( inherited != INVALID_HANDLE_VALUE, "CreateFile error %lu\n", GetLastError() );
    sprintf( cmdline, "\"%s\" security restricted_dup %Iu \"%s\"", myARGV[0], (ULONG_PTR)inherited, path );
    ret = CreateProcessAsUserA( primary, NULL, cmdline, NULL, NULL, TRUE, CREATE_SUSPENDED | DETACHED_PROCESS, NULL, NULL,
                                &si, &pi );
    ok( ret, "CreateProcessAsUser error %lu\n", GetLastError() );
    if (ret)
    {
        ret = SetThreadToken( &pi.hThread, first_thread );
        ok( ret, "SetThreadToken error %lu\n", GetLastError() );
        ResumeThread( pi.hThread );
        ok( !WaitForSingleObject( pi.hProcess, 30000 ), "the child did not end\n" );
        GetExitCodeProcess( pi.hProcess, &code );
        ok( !code, "child result %#lx\n", code );
        CloseHandle( pi.hProcess );
        CloseHandle( pi.hThread );
    }
    CloseHandle( inherited );
    ok( GetFileAttributesA( path ) != INVALID_FILE_ATTRIBUTES, "the file is gone\n" );
    DeleteFileA( path );

    FreeSid( null_sid );
    free( groups );
    CloseHandle( first_thread );
    CloseHandle( primary );
    CloseHandle( process_token );
}

/* B200: the anonymous logon token, as measured on Windows 11 */
static void test_anonymous_token(void)
{
    GENERIC_MAPPING mapping = { FILE_GENERIC_READ, FILE_GENERIC_WRITE, FILE_GENERIC_EXECUTE, FILE_ALL_ACCESS };
    BYTE buf[2048], anon_buf[SECURITY_MAX_SID_SIZE], world_buf[SECURITY_MAX_SID_SIZE];
    PSID anon = anon_buf, world = world_buf;
    PSECURITY_DESCRIPTOR sd;
    TOKEN_GROUPS *groups;
    TOKEN_DEFAULT_DACL *def;
    ACCESS_ALLOWED_ACE *ace;
    DWORD len, i, granted, priv_len;
    PRIVILEGE_SET privs;
    BOOL ret, status;
    HANDLE token;

    len = sizeof(anon_buf);
    CreateWellKnownSid( WinAnonymousSid, NULL, anon, &len );
    len = sizeof(world_buf);
    CreateWellKnownSid( WinWorldSid, NULL, world, &len );

    ret = ImpersonateAnonymousToken( GetCurrentThread() );
    ok( ret, "ImpersonateAnonymousToken error %lu\n", GetLastError() );
    if (!ret) return;
    ret = OpenThreadToken( GetCurrentThread(), TOKEN_QUERY, TRUE, &token );
    RevertToSelf();
    ok( ret, "OpenThreadToken error %lu\n", GetLastError() );
    if (!ret) return;

    ret = GetTokenInformation( token, TokenUser, buf, sizeof(buf), &len );
    ok( ret && EqualSid( ((TOKEN_USER *)buf)->User.Sid, anon ), "the user is not ANONYMOUS LOGON\n" );
    ret = GetTokenInformation( token, TokenOwner, buf, sizeof(buf), &len );
    ok( ret && EqualSid( ((TOKEN_OWNER *)buf)->Owner, anon ), "the owner is not ANONYMOUS LOGON\n" );
    ret = GetTokenInformation( token, TokenPrimaryGroup, buf, sizeof(buf), &len );
    ok( ret && EqualSid( ((TOKEN_PRIMARY_GROUP *)buf)->PrimaryGroup, anon ), "the primary group is not ANONYMOUS\n" );
    ret = GetTokenInformation( token, TokenGroups, buf, sizeof(buf), &len );
    ok( ret, "TokenGroups error %lu\n", GetLastError() );
    groups = (TOKEN_GROUPS *)buf;
    for (i = 0; ret && i < groups->GroupCount; i++)
        ok( !EqualSid( groups->Groups[i].Sid, world ), "Everyone is a group of the anonymous token\n" );
    ret = GetTokenInformation( token, TokenPrivileges, buf, sizeof(buf), &len );
    ok( ret && !((TOKEN_PRIVILEGES *)buf)->PrivilegeCount, "the anonymous token has privileges\n" );
    ret = GetTokenInformation( token, TokenIntegrityLevel, buf, sizeof(buf), &len );
    ok( ret && *GetSidSubAuthority( ((TOKEN_MANDATORY_LABEL *)buf)->Label.Sid, 0 ) == SECURITY_MANDATORY_UNTRUSTED_RID,
        "the anonymous token is not Untrusted\n" );
    ret = GetTokenInformation( token, TokenImpersonationLevel, buf, sizeof(buf), &len );
    ok( ret && *(SECURITY_IMPERSONATION_LEVEL *)buf == SecurityImpersonation, "impersonation level %u\n",
        *(SECURITY_IMPERSONATION_LEVEL *)buf );
    ret = GetTokenInformation( token, TokenDefaultDacl, buf, sizeof(buf), &len );
    def = (TOKEN_DEFAULT_DACL *)buf;
    ok( ret && def->DefaultDacl && def->DefaultDacl->AceCount == 2, "default DACL\n" );
    if (ret && def->DefaultDacl && def->DefaultDacl->AceCount == 2)
    {
        GetAce( def->DefaultDacl, 0, (void **)&ace );
        ok( EqualSid( &ace->SidStart, world ) && ace->Mask == 0xf01ff, "first ACE %#lx\n", ace->Mask );
        GetAce( def->DefaultDacl, 1, (void **)&ace );
        ok( EqualSid( &ace->SidStart, anon ) && ace->Mask == 0xf01ff, "second ACE %#lx\n", ace->Mask );
    }
    CloseHandle( token );

    /* what anonymous may do: an Everyone entry does not match it, an ANONYMOUS LOGON one does */
    ret = ImpersonateAnonymousToken( GetCurrentThread() ) &&
          OpenThreadToken( GetCurrentThread(), TOKEN_QUERY | TOKEN_DUPLICATE, TRUE, &token );
    RevertToSelf();
    if (!ret) return;
    {
        HANDLE imp;

        ret = DuplicateTokenEx( token, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenImpersonation, &imp );
        ok( ret, "DuplicateTokenEx error %lu\n", GetLastError() );
        ConvertStringSecurityDescriptorToSecurityDescriptorA( "O:SYG:SYD:(A;;FR;;;WD)", SDDL_REVISION_1, &sd, NULL );
        priv_len = sizeof(privs);
        status = TRUE;
        ret = AccessCheck( sd, imp, FILE_READ_DATA, &mapping, &privs, &priv_len, &granted, &status );
        ok( ret && !status, "Everyone's entry granted anonymous access\n" );
        LocalFree( sd );
        ConvertStringSecurityDescriptorToSecurityDescriptorA( "O:SYG:SYD:(A;;FR;;;AN)", SDDL_REVISION_1, &sd, NULL );
        priv_len = sizeof(privs);
        status = FALSE;
        ret = AccessCheck( sd, imp, FILE_READ_DATA, &mapping, &privs, &priv_len, &granted, &status );
        ok( ret && status, "ANONYMOUS LOGON's entry did not grant access\n" );
        LocalFree( sd );
        CloseHandle( imp );
    }
    CloseHandle( token );
}

/* A primary token is refused as a thread's impersonation token (ERROR_BAD_TOKEN_TYPE, STATUS_BAD_TOKEN_TYPE), the
 * process token too; ImpersonateLoggedOnUser takes it and gives the thread an impersonation copy. */
static void test_primary_thread_token(void)
{
    NTSTATUS (WINAPI *pNtSetInformationThread)(HANDLE, THREADINFOCLASS, void *, ULONG);
    SECURITY_IMPERSONATION_LEVEL level = 0;
    TOKEN_TYPE type;
    HANDLE process, primary, identification, thread_token;
    NTSTATUS status;
    DWORD size;
    BOOL ret;

    pNtSetInformationThread = (void *)GetProcAddress( GetModuleHandleA( "ntdll.dll" ), "NtSetInformationThread" );
    ret = OpenProcessToken( GetCurrentProcess(), TOKEN_ALL_ACCESS, &process );
    ok( ret, "OpenProcessToken failed, error %lu\n", GetLastError() );
    if (!ret) return;
    ret = DuplicateTokenEx( process, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenPrimary, &primary );
    ok( ret, "DuplicateTokenEx failed, error %lu\n", GetLastError() );
    if (!ret)
    {
        CloseHandle( process );
        return;
    }

    SetLastError( 0xdeadbeef );
    ret = SetThreadToken( NULL, primary );
    ok( !ret && GetLastError() == ERROR_BAD_TOKEN_TYPE, "SetThreadToken returned %d, error %lu\n", ret, GetLastError() );
    ret = OpenThreadToken( GetCurrentThread(), TOKEN_QUERY, TRUE, &thread_token );
    ok( !ret && GetLastError() == ERROR_NO_TOKEN, "OpenThreadToken returned %d, error %lu\n", ret, GetLastError() );
    if (ret) CloseHandle( thread_token );
    RevertToSelf();

    SetLastError( 0xdeadbeef );
    ret = SetThreadToken( NULL, process );
    ok( !ret && GetLastError() == ERROR_BAD_TOKEN_TYPE, "SetThreadToken returned %d, error %lu\n", ret, GetLastError() );
    RevertToSelf();

    status = pNtSetInformationThread( GetCurrentThread(), ThreadImpersonationToken, &primary, sizeof(primary) );
    ok( status == STATUS_BAD_TOKEN_TYPE, "NtSetInformationThread returned %#lx\n", status );
    RevertToSelf();

    /* a thread that already impersonates keeps its token */
    ret = DuplicateTokenEx( process, TOKEN_ALL_ACCESS, NULL, SecurityIdentification, TokenImpersonation, &identification );
    ok( ret, "DuplicateTokenEx failed, error %lu\n", GetLastError() );
    ret = SetThreadToken( NULL, identification );
    ok( ret, "SetThreadToken failed, error %lu\n", GetLastError() );
    SetLastError( 0xdeadbeef );
    ret = SetThreadToken( NULL, primary );
    ok( !ret && GetLastError() == ERROR_BAD_TOKEN_TYPE, "SetThreadToken returned %d, error %lu\n", ret, GetLastError() );
    ret = OpenThreadToken( GetCurrentThread(), TOKEN_QUERY, TRUE, &thread_token );
    ok( ret, "OpenThreadToken failed, error %lu\n", GetLastError() );
    if (ret)
    {
        ret = GetTokenInformation( thread_token, TokenImpersonationLevel, &level, sizeof(level), &size );
        ok( ret && level == SecurityIdentification, "got level %d, error %lu\n", level, GetLastError() );
        CloseHandle( thread_token );
    }
    RevertToSelf();
    CloseHandle( identification );

    ret = ImpersonateLoggedOnUser( primary );
    ok( ret, "ImpersonateLoggedOnUser failed, error %lu\n", GetLastError() );
    ret = OpenThreadToken( GetCurrentThread(), TOKEN_QUERY, TRUE, &thread_token );
    ok( ret, "OpenThreadToken failed, error %lu\n", GetLastError() );
    if (ret)
    {
        ret = GetTokenInformation( thread_token, TokenType, &type, sizeof(type), &size );
        ok( ret && type == TokenImpersonation, "got type %d, error %lu\n", type, GetLastError() );
        CloseHandle( thread_token );
    }
    RevertToSelf();

    CloseHandle( primary );
    CloseHandle( process );
}

static void test_GetEffectiveRightsFromAcl(void)
{
    /* Rows measured on Windows 11 at both widths (scripts/probe-effective-rights.c in WineExplorer). */
    static const struct
    {
        const char *dacl;
        const char *trustee;
        DWORD err;
        ACCESS_MASK mask;
    }
    tests[] =
    {
        { "(A;;0x1301bf;;;S-1-5-80-1-2-3-4-5)", "S-1-5-80-1-2-3-4-5", ERROR_SUCCESS, 0x1301bf },
        { "(A;;FA;;;SY)(A;;FA;;;BA)", "S-1-5-80-1-2-3-4-5", ERROR_SUCCESS, 0 },
        { "(A;;FR;;;S-1-5-80-1-2-3-4-5)(A;;0x2;;;S-1-5-80-1-2-3-4-5)", "S-1-5-80-1-2-3-4-5", ERROR_SUCCESS, 0x12008b },
        { "(D;;0x2;;;S-1-5-80-1-2-3-4-5)(A;;FA;;;S-1-5-80-1-2-3-4-5)", "S-1-5-80-1-2-3-4-5", ERROR_SUCCESS, 0x1f01fd },
        { "(A;;FA;;;S-1-5-80-1-2-3-4-5)(D;;0x2;;;S-1-5-80-1-2-3-4-5)", "S-1-5-80-1-2-3-4-5", ERROR_INVALID_ACL, 0 },
        { "(A;;FR;;;WD)", "S-1-5-80-1-2-3-4-5", ERROR_SUCCESS, 0x120089 },
        { "(A;;FR;;;AU)", "S-1-5-80-1-2-3-4-5", ERROR_SUCCESS, 0 },
        { "(A;;FR;;;BU)", "S-1-5-80-1-2-3-4-5", ERROR_SUCCESS, 0 },
        { "(D;;0x2;;;WD)(A;;FA;;;S-1-5-80-1-2-3-4-5)", "S-1-5-80-1-2-3-4-5", ERROR_SUCCESS, 0x1f01fd },
        { "(A;;GA;;;S-1-5-80-1-2-3-4-5)", "S-1-5-80-1-2-3-4-5", ERROR_SUCCESS, 0 },
        { "(A;;GR;;;S-1-5-80-1-2-3-4-5)", "S-1-5-80-1-2-3-4-5", ERROR_SUCCESS, 0 },
        { "(A;CIIO;FA;;;S-1-5-80-1-2-3-4-5)", "S-1-5-80-1-2-3-4-5", ERROR_SUCCESS, 0 },
        { "(A;ID;FR;;;S-1-5-80-1-2-3-4-5)", "S-1-5-80-1-2-3-4-5", ERROR_SUCCESS, 0x120089 },
        { "(A;CI;FR;;;S-1-5-80-1-2-3-4-5)", "S-1-5-80-1-2-3-4-5", ERROR_SUCCESS, 0x120089 },
        { "(A;;FA;;;CO)", "S-1-5-80-1-2-3-4-5", ERROR_SUCCESS, 0 },
        { "(A;;FA;;;BA)(A;;FR;;;BU)", "S-1-5-32-544", ERROR_SUCCESS, 0x1f01ff },
        { "(A;;FR;;;WD)(A;;FA;;;BA)", "S-1-1-0", ERROR_SUCCESS, 0x120089 },
        { "(A;;0x1;;;SY)(A;;0x2;;;BU)(A;;0x4;;;BA)(A;;0x8;;;AU)(A;;0x20;;;WD)", "S-1-5-18", ERROR_SUCCESS, 0x21 },
        { "(A;;0x2;;;BU)(A;;0x4;;;BA)(A;;0x8;;;AU)(A;;0x20;;;WD)", "S-1-5-32-544", ERROR_SUCCESS, 0x24 },
        { "", "S-1-5-80-1-2-3-4-5", ERROR_SUCCESS, 0 },
    };
    static const GUID object_type = {0xbf967aba, 0x0de6, 0x11d0, {0xa2, 0x85, 0x00, 0xaa, 0x00, 0x30, 0x49, 0xe2}};
    DWORD acl_buf[64], ace_buf[16];
    ACE_HEADER *ace = (ACE_HEADER *)ace_buf;
    PSECURITY_DESCRIPTOR sd;
    BOOL present, defaulted;
    WCHAR everyone[] = L"Everyone", bogus[] = L"NoSuchAccount-wex";
    char sddl[512];
    TRUSTEEW trustee;
    ACCESS_MASK mask;
    PACL acl;
    PSID sid;
    DWORD err, i;
    BOOL ret;

    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        winetest_push_context( "%lu", i );
        sprintf( sddl, "D:%s", tests[i].dacl );
        ret = ConvertStringSecurityDescriptorToSecurityDescriptorA( sddl, SDDL_REVISION_1, &sd, NULL );
        ok( ret, "got error %lu\n", GetLastError() );
        acl = NULL;
        ret = GetSecurityDescriptorDacl( sd, &present, &acl, &defaulted );
        ok( ret && present, "no DACL\n" );
        ret = ConvertStringSidToSidA( tests[i].trustee, &sid );
        ok( ret, "got error %lu\n", GetLastError() );
        BuildTrusteeWithSidW( &trustee, sid );
        mask = 0xdeadbeef;
        err = GetEffectiveRightsFromAclW( acl, &trustee, &mask );
        ok( err == tests[i].err, "got error %lu\n", err );
        if (!err) ok( mask == tests[i].mask, "got mask %#lx\n", mask );
        LocalFree( sid );
        LocalFree( sd );
        winetest_pop_context();
    }

    /* by name */
    ret = ConvertStringSecurityDescriptorToSecurityDescriptorA( "D:(A;;FR;;;WD)(A;;FA;;;BA)", SDDL_REVISION_1,
                                                                &sd, NULL );
    ok( ret, "got error %lu\n", GetLastError() );
    GetSecurityDescriptorDacl( sd, &present, &acl, &defaulted );
    BuildTrusteeWithNameW( &trustee, everyone );
    mask = 0xdeadbeef;
    err = GetEffectiveRightsFromAclW( acl, &trustee, &mask );
    ok( !err, "got error %lu\n", err );
    ok( mask == 0x120089, "got mask %#lx\n", mask );
    BuildTrusteeWithNameW( &trustee, bogus );
    mask = 0xdeadbeef;
    err = GetEffectiveRightsFromAclW( acl, &trustee, &mask );
    ok( err == ERROR_NONE_MAPPED, "got error %lu\n", err );
    LocalFree( sd );

    ConvertStringSidToSidA( "S-1-5-80-1-2-3-4-5", &sid );
    BuildTrusteeWithSidW( &trustee, sid );

    /* an object ACE */
    acl = (PACL)acl_buf;
    /* built by hand: RtlAddAccessAllowedObjectAce is a stub */
    memset( ace_buf, 0, sizeof(ace_buf) );
    ace->AceType = ACCESS_ALLOWED_OBJECT_ACE_TYPE;
    ace_buf[1] = 0x1; /* Mask */
    ace_buf[2] = ACE_OBJECT_TYPE_PRESENT; /* Flags */
    memcpy( &ace_buf[3], &object_type, sizeof(object_type) );
    memcpy( &ace_buf[7], sid, GetLengthSid( sid ) );
    ace->AceSize = 7 * sizeof(DWORD) + GetLengthSid( sid );
    ret = InitializeAcl( acl, sizeof(acl_buf), ACL_REVISION4 );
    ok( ret, "got error %lu\n", GetLastError() );
    ret = AddAce( acl, ACL_REVISION4, MAXDWORD, ace, ace->AceSize );
    ok( ret, "got error %lu\n", GetLastError() );
    mask = 0xdeadbeef;
    err = GetEffectiveRightsFromAclW( acl, &trustee, &mask );
    ok( err == ERROR_UNKNOWN_PROPERTY, "got error %lu\n", err );

    /* a NULL ACL grants everything */
    mask = 0xdeadbeef;
    err = GetEffectiveRightsFromAclW( NULL, &trustee, &mask );
    ok( !err, "got error %lu\n", err );
    ok( mask == 0x3ffffff, "got mask %#lx\n", mask );
    LocalFree( sid );
}

/* an ACE that gives a size smaller than its own header is refused, when a key is created and when its DACL is set */
static void test_malformed_aces(void)
{
    static const WORD sizes[] = { 0, 4, 0xffff /* the right one */ };
    NTSTATUS (WINAPI *pNtCreateKey)(HANDLE *, ACCESS_MASK, const OBJECT_ATTRIBUTES *, ULONG, const UNICODE_STRING *, ULONG, ULONG *);
    NTSTATUS (WINAPI *pNtSetSecurityObject)(HANDLE, SECURITY_INFORMATION, PSECURITY_DESCRIPTOR);
    static WCHAR nameW[] = L"sub";
    UNICODE_STRING name = { sizeof(nameW) - sizeof(WCHAR), sizeof(nameW), nameW };
    SID world = { SID_REVISION, 1, { SECURITY_WORLD_SID_AUTHORITY }, { SECURITY_WORLD_RID } };
    char sd_buffer[SECURITY_DESCRIPTOR_MIN_LENGTH];
    OBJECT_ATTRIBUTES attr;
    DWORD acl_buffer[64];
    ACL *acl = (ACL *)acl_buffer;
    ACE_HEADER *ace;
    NTSTATUS status, expect;
    HKEY parent, key;
    HANDLE sub;
    unsigned int i;
    LONG err;
    BOOL ret;

    pNtCreateKey = (void *)GetProcAddress( GetModuleHandleA( "ntdll.dll" ), "NtCreateKey" );
    pNtSetSecurityObject = (void *)GetProcAddress( GetModuleHandleA( "ntdll.dll" ), "NtSetSecurityObject" );

    err = RegCreateKeyExA( HKEY_CURRENT_USER, "Software\\WineTestMalformedAces", 0, NULL, 0, KEY_ALL_ACCESS, NULL, &parent, NULL );
    ok( !err, "got error %ld\n", err );
    if (err) return;
    err = RegCreateKeyExA( parent, "set", 0, NULL, 0, KEY_ALL_ACCESS, NULL, &key, NULL );
    ok( !err, "got error %ld\n", err );

    for (i = 0; i < ARRAY_SIZE(sizes); i++)
    {
        winetest_push_context( "size %#x", sizes[i] );
        memset( acl_buffer, 0, sizeof(acl_buffer) );
        InitializeAcl( acl, sizeof(acl_buffer), ACL_REVISION );
        ret = AddAccessAllowedAce( acl, ACL_REVISION, KEY_ALL_ACCESS, &world );
        ok( ret, "got error %lu\n", GetLastError() );
        ret = AddAccessAllowedAce( acl, ACL_REVISION, KEY_READ, &world );
        ok( ret, "got error %lu\n", GetLastError() );
        ret = GetAce( acl, 0, (void **)&ace );
        ok( ret, "got error %lu\n", GetLastError() );
        if (sizes[i] != 0xffff) ace->AceSize = sizes[i];
        expect = sizes[i] == 0xffff ? STATUS_SUCCESS : STATUS_INVALID_ACL;
        InitializeSecurityDescriptor( sd_buffer, SECURITY_DESCRIPTOR_REVISION );
        ret = SetSecurityDescriptorDacl( sd_buffer, TRUE, acl, FALSE );
        ok( ret, "got error %lu\n", GetLastError() );

        InitializeObjectAttributes( &attr, &name, 0, parent, sd_buffer );
        sub = NULL;
        status = pNtCreateKey( &sub, KEY_ALL_ACCESS, &attr, 0, NULL, REG_OPTION_VOLATILE, NULL );
        ok( !status == !expect, "NtCreateKey returned %#lx\n", status );
        todo_wine_if( expect ) ok( status == expect, "NtCreateKey returned %#lx\n", status );
        if (!status)
        {
            CloseHandle( sub );
            RegDeleteKeyA( parent, "sub" );
        }
        status = pNtSetSecurityObject( key, DACL_SECURITY_INFORMATION, sd_buffer );
        ok( !status == !expect, "NtSetSecurityObject returned %#lx\n", status );
        todo_wine_if( expect ) ok( status == expect, "NtSetSecurityObject returned %#lx\n", status );
        winetest_pop_context();
    }

    RegCloseKey( key );
    RegDeleteKeyA( parent, "set" );
    RegCloseKey( parent );
    err = RegDeleteKeyA( HKEY_CURRENT_USER, "Software\\WineTestMalformedAces" );
    ok( !err, "got error %ld\n", err );
}

/* a new key whose DACL, with what it inherits, does not fit into an ACL is not created */
static void test_large_key_dacl(void)
{
    static const struct
    {
        const char *name;
        unsigned int parent;    /* inherit-only entries with a generic right in the parent: each gives the new key two */
        unsigned int given;     /* plain entries given at creation */
        unsigned int given_gen; /* inheritable entries with a generic right given at creation */
        LONG err;
        BOOL todo;
    }
    tests[] =
    {
        { "fits",                       909,    0,    0, ERROR_SUCCESS },
        { "one too many",               910,    0,    0, ERROR_BAD_INHERITANCE_ACL },
        { "far too many",              1800,    0,    0, ERROR_BAD_INHERITANCE_ACL },
        { "given and inherited fit",    500,  818,    0, ERROR_SUCCESS },
        /* Windows adds nothing inherited to a DACL that is given */
        { "given and inherited",        500,  819,    0, ERROR_SUCCESS, TRUE },
        { "given fits",                   0,    0,  900, ERROR_SUCCESS },
        /* Windows gives the key one entry for each of these, Wine two */
        { "given",                        0,    0, 1800, ERROR_SUCCESS, TRUE },
    };
    SID_IDENTIFIER_AUTHORITY nt = { SECURITY_NT_AUTHORITY };
    char sd_buffer[SECURITY_DESCRIPTOR_MIN_LENGTH], user_buffer[256];
    SECURITY_ATTRIBUTES sa = { sizeof(sa), sd_buffer };
    TOKEN_USER *user = (TOKEN_USER *)user_buffer;
    HKEY parent, key;
    DWORD size, count;
    HANDLE token;
    unsigned int i, j;
    LONG err;
    BOOL ret;
    ACL *acl;
    PSID sid;

    ret = OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &token );
    ok( ret, "got error %lu\n", GetLastError() );
    ret = GetTokenInformation( token, TokenUser, user, sizeof(user_buffer), &size );
    ok( ret, "got error %lu\n", GetLastError() );
    CloseHandle( token );
    if (GetLengthSid( user->User.Sid ) != 28)
    {
        skip( "the user's SID has %lu bytes\n", GetLengthSid( user->User.Sid ) );
        return;
    }
    ret = AllocateAndInitializeSid( &nt, 5, 21, 1, 1, 1, 0, 0, 0, 0, &sid );
    ok( ret, "got error %lu\n", GetLastError() );
    acl = malloc( 0xfffc );

    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        winetest_push_context( "%s", tests[i].name );

        /* every entry has 36 bytes; a DACL has 8 more, and here an entry for the user */
        InitializeAcl( acl, 0xfffc, ACL_REVISION );
        ret = AddAccessAllowedAceEx( acl, ACL_REVISION, CONTAINER_INHERIT_ACE, KEY_ALL_ACCESS, user->User.Sid );
        for (j = 0; ret && j < tests[i].parent; j++)
        {
            *GetSidSubAuthority( sid, 4 ) = 1000 + j;
            ret = AddAccessAllowedAceEx( acl, ACL_REVISION, CONTAINER_INHERIT_ACE | INHERIT_ONLY_ACE, GENERIC_READ, sid );
        }
        ok( ret, "got error %lu\n", GetLastError() );
        InitializeSecurityDescriptor( sd_buffer, SECURITY_DESCRIPTOR_REVISION );
        SetSecurityDescriptorDacl( sd_buffer, TRUE, acl, FALSE );
        SetSecurityDescriptorControl( sd_buffer, SE_DACL_PROTECTED, SE_DACL_PROTECTED );
        err = RegCreateKeyExA( HKEY_CURRENT_USER, "Software\\WineTestLargeDacl", 0, NULL, REG_OPTION_VOLATILE, KEY_ALL_ACCESS,
                               &sa, &parent, NULL );
        ok( !err, "got error %ld\n", err );
        if (err)
        {
            winetest_pop_context();
            continue;
        }

        InitializeAcl( acl, 0xfffc, ACL_REVISION );
        ret = AddAccessAllowedAceEx( acl, ACL_REVISION, 0, KEY_ALL_ACCESS, user->User.Sid );
        for (j = 0; ret && j < tests[i].given + tests[i].given_gen; j++)
        {
            *GetSidSubAuthority( sid, 4 ) = 5000 + j;
            if (j < tests[i].given) ret = AddAccessAllowedAceEx( acl, ACL_REVISION, 0, KEY_QUERY_VALUE, sid );
            else ret = AddAccessAllowedAceEx( acl, ACL_REVISION, CONTAINER_INHERIT_ACE, GENERIC_READ, sid );
        }
        ok( ret, "got error %lu\n", GetLastError() );
        InitializeSecurityDescriptor( sd_buffer, SECURITY_DESCRIPTOR_REVISION );
        SetSecurityDescriptorDacl( sd_buffer, TRUE, acl, FALSE );
        key = NULL;
        err = RegCreateKeyExA( parent, "sub", 0, NULL, REG_OPTION_VOLATILE, KEY_ALL_ACCESS, j ? &sa : NULL, &key, NULL );
        todo_wine_if( tests[i].todo ) ok( err == tests[i].err, "got error %ld\n", err );
        if (!err)
        {
            size = 0;
            err = RegGetKeySecurity( key, DACL_SECURITY_INFORMATION, NULL, &size );
            ok( err == ERROR_INSUFFICIENT_BUFFER, "got error %ld\n", err );
            count = 1 + (j ? j : 2 * tests[i].parent);
            ok( size >= sizeof(SECURITY_DESCRIPTOR_RELATIVE) + sizeof(ACL) + count * 36, "got size %lu\n", size );
            RegCloseKey( key );
            err = RegDeleteKeyA( parent, "sub" );
            ok( !err, "got error %ld\n", err );
        }
        else
        {
            count = ~0u;
            err = RegQueryInfoKeyA( parent, NULL, NULL, NULL, &count, NULL, NULL, NULL, NULL, NULL, NULL, NULL );
            ok( !err && !count, "got error %ld, %lu keys\n", err, count );
            err = RegOpenKeyExA( parent, "sub", 0, MAXIMUM_ALLOWED, &key );
            ok( err == ERROR_FILE_NOT_FOUND, "got error %ld\n", err );
        }
        RegCloseKey( parent );
        err = RegDeleteKeyA( HKEY_CURRENT_USER, "Software\\WineTestLargeDacl" );
        ok( !err, "got error %ld\n", err );
        winetest_pop_context();
    }
    free( acl );
    FreeSid( sid );
}

/* WineExplorer (docs/SID_TO_NAME.md): a machine SID of no account is not named, and the private lookup of session 0's
 * accounts map never succeeds for it (STATUS_NOT_SUPPORTED on a server that is not session 0). The positive case needs
 * session 0's map and is in the WineExplorer suite (s0_token). */
static void test_LookupAccountSid_unmapped(void)
{
    static const SID_IDENTIFIER_AUTHORITY nt_auth = {SECURITY_NT_AUTHORITY};
    NTSTATUS (WINAPI *pNtLookupWexAccountSid)( PSID, WCHAR *, ULONG *, ULONG * );
    WCHAR name[256], domain[256];
    DWORD nsize = ARRAY_SIZE(name), dsize = ARRAY_SIZE(domain);
    SID_NAME_USE use;
    NTSTATUS status;
    ULONG size, is_domain;
    PSID sid;
    BOOL ret;

    ret = AllocateAndInitializeSid( &nt_auth, 5, 21, 111, 222, 333, 4242, 0, 0, 0, &sid );
    ok( ret, "AllocateAndInitializeSid failed %lu\n", GetLastError() );
    SetLastError( 0xdeadbeef );
    ret = LookupAccountSidW( NULL, sid, name, &nsize, domain, &dsize, &use );
    ok( !ret, "LookupAccountSid succeeded\n" );
    ok( GetLastError() == ERROR_NONE_MAPPED, "got %lu\n", GetLastError() );

    pNtLookupWexAccountSid = (void *)GetProcAddress( GetModuleHandleA( "ntdll.dll" ), "NtLookupWexAccountSid" );
    if (pNtLookupWexAccountSid)
    {
        size = sizeof(name);
        status = pNtLookupWexAccountSid( sid, name, &size, &is_domain );
        ok( status == STATUS_NOT_SUPPORTED || status == STATUS_NONE_MAPPED, "got %#lx\n", status );
    }
    else win_skip( "NtLookupWexAccountSid not available\n" );
    FreeSid( sid );
}

START_TEST(security)
{
    init();
    if (!hmod) return;

    if (myARGC >= 3)
    {
        if (!strcmp(myARGV[2], "test_token_sd"))
            test_child_token_sd();
        else if (!strcmp(myARGV[2], "test"))
            test_process_security_child();
        else if (!strcmp(myARGV[2], "duplicate"))
            test_duplicate_handle_access_child();
        else if (!strcmp(myARGV[2], "restricted"))
            test_create_process_token_child();
        else if (!strcmp(myARGV[2], "restricted_dup") && myARGC >= 5)
            restricted_dup_child( (HANDLE)(ULONG_PTR)_atoi64( myARGV[3] ), myARGV[4] );
        else if (!strcmp(myARGV[2], "impersonation_cap") && myARGC >= 4)
            test_impersonation_cap_child( strtoul( myARGV[3], NULL, 10 ) );
        else if (!strcmp(myARGV[2], "restricted_token_use") && myARGC >= 5)
            test_restricted_token_use_child( strtoul( myARGV[3], NULL, 10 ), myARGV[4] );
        else if (!strcmp(myARGV[2], "impersonation_cap_pipe") && myARGC >= 4)
            test_impersonation_cap_pipe_child( myARGV[3], myARGC >= 5 ? myARGV[4] : NULL );
        else if (!strcmp(myARGV[2], "lowbox_privileges") && myARGC >= 4)
            test_lowbox_privileges_child( myARGV[3] );
        else if (!strcmp(myARGV[2], "startup_child"))
            ;  /* test_restricted_token_startup: it started */
        else if (!strcmp(myARGV[2], "label_child") && myARGC >= 6)
            test_label_process_child( strtoul( myARGV[3], NULL, 10 ), strtoul( myARGV[4], NULL, 10 ),
                                      strtoul( myARGV[5], NULL, 10 ) );
        return;
    }
    test_kernel_objects_security();
    test_regkey_descriptor_handle_access();
    test_ConvertStringSidToSid();
    test_trustee();
    test_allocateLuid();
    test_lookupPrivilegeName();
    test_lookupPrivilegeValue();
    test_CreateWellKnownSid();
    test_FileSecurity();
    test_file_owner_rights();
    test_AccessCheck();
    test_accesscheck_owner_rights();
    test_accesscheck_inherit_only_label();
    test_label_policy();
    test_label_process();
    test_token_attr();
    test_GetTokenInformation();
    test_LookupAccountSid();
    test_LookupAccountSid_unmapped();
    test_LookupAccountName();
    test_security_descriptor();
    test_process_security();
    test_impersonation_level();
    test_impersonation_cap();
    test_impersonation_cap_pipe();
    test_restricted_token_use();
    test_privilege_levels();
    test_lowbox_privileges();
    test_SetEntriesInAclW();
    test_SetEntriesInAclA();
    test_CreateDirectoryA();
    test_GetNamedSecurityInfoA();
    test_named_security_info_label();
    test_ConvertStringSecurityDescriptor();
    test_ConvertSecurityDescriptorToString();
    test_PrivateObjectSecurity();
    test_InitializeAcl();
    test_malformed_aces();
    test_large_key_dacl();
    test_GetWindowsAccountDomainSid();
    test_primary_group_name();
    test_null_default_dacl();
    test_system_token();
    test_default_dacl_generic_rights();
    test_EqualDomainSid();
    test_GetSecurityInfo();
    test_GetSidSubAuthority();
    test_CheckTokenMembership();
    test_EqualSid();
    test_GetUserNameA();
    test_GetUserNameW();
    test_CreateRestrictedToken();
    test_restricted_token_user();
    test_restricted_token_files();
    test_low_integrity_files();
    test_stored_sd_key();
    test_low_known_folders();
    test_restricted_token_requests();
    test_restricted_token_startup();
    test_stored_sd_confined();
    test_restricted_token_dup();
    test_anonymous_token();
    test_TokenIntegrityLevel();
    test_default_dacl_owner_group_sid();
    test_AdjustTokenPrivileges();
    test_AddAce();
    test_AddMandatoryAce();
    test_system_security_access();
    test_GetSidIdentifierAuthority();
    test_pseudo_tokens();
    test_maximum_allowed();
    test_token_label();
    test_GetExplicitEntriesFromAclW();
    test_BuildSecurityDescriptorW();
    test_duplicate_handle_access();
    test_create_process_token();
    test_pseudo_handle_security();
    test_duplicate_token();
    test_GetKernelObjectSecurity();
    test_elevation();
    test_linked_token_routes();
    test_admin_elevation();
    test_group_as_file_owner();
    test_IsValidSecurityDescriptor();
    test_window_security();
    test_NtCreateToken();
    test_token_integrity_level_roundtrip();
    test_restricted_token_sids();
    test_write_restricted_token();
    test_lua_token();
    test_lowbox_token();
    test_lowbox_sids();
    test_lowbox_access();
    test_mandatory_integrity_access_check();
    test_restricted_token_access_check();
    test_restricted_sid_intersection();
    test_restricted_token_empty_intersection_access_check();
    test_claim_security_attributes();
    test_revoke_access_acl();
    test_GetEffectiveRightsFromAcl();
    test_primary_thread_token();

    /* Must be the last test, modifies process token */
    test_token_security_descriptor();
}

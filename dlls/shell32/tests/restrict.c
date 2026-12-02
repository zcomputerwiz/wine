/*
 * Unit tests for SHRestricted shell policy resolution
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

#include <stdio.h>
#include <stdlib.h>

#include <windows.h>
#include <shlobj.h>
#include <shlwapi.h>

#include "wine/test.h"

#define TEST_ROOT L"Software\\Wine\\ShPolTest"
#define POL_PATH  L"Software\\Microsoft\\Windows\\CurrentVersion\\Policies\\Explorer"

enum val_kind
{
    VAL_NONE,
    VAL_DWORD,
    VAL_BIN4,
    VAL_BIN2,
    VAL_BIN8,
    VAL_SZ,
};

struct policy_case
{
    const char *desc;
    BOOL lm_key;
    enum val_kind lm_kind;
    DWORD lm_val;
    enum val_kind cu_kind;
    DWORD cu_val;
    const WCHAR *value_name;
    RESTRICTIONS policy;
    DWORD expected;
};

static const struct policy_case cases[] =
{
    { "no LM key, CU NoRun=1",           FALSE, VAL_NONE,  0, VAL_DWORD, 1, L"NoRun",     REST_NORUN,     1 },
    { "LM key no value, CU NoRun=1",     TRUE,  VAL_NONE,  0, VAL_DWORD, 1, L"NoRun",     REST_NORUN,     1 },
    { "LM NoRun=0, CU NoRun=1",          TRUE,  VAL_DWORD, 0, VAL_DWORD, 1, L"NoRun",     REST_NORUN,     0 },
    { "LM NoRun=1, CU NoRun=0",          TRUE,  VAL_DWORD, 1, VAL_DWORD, 0, L"NoRun",     REST_NORUN,     1 },
    { "LM NoDrives=1, CU NoDrives=4",    TRUE,  VAL_DWORD, 1, VAL_DWORD, 4, L"NoDrives",  REST_NODRIVES,  1 },
    { "LM NoRun=1, CU none",             TRUE,  VAL_DWORD, 1, VAL_NONE,  0, L"NoRun",     REST_NORUN,     1 },
    { "LM none, CU none",                TRUE,  VAL_NONE,  0, VAL_NONE,  0, L"NoRun",     REST_NORUN,     0 },
    { "LM NoDesktop=0, CU NoDesktop=1",  TRUE,  VAL_DWORD, 0, VAL_DWORD, 1, L"NoDesktop", REST_NODESKTOP, 0 },
    { "LM 4-byte REG_BINARY NoDrives=3", TRUE,  VAL_BIN4,  3, VAL_NONE,  0, L"NoDrives",  REST_NODRIVES,  3 },
    /* any type is read raw into four bytes: a REG_SZ "1" is 0x31, a shorter value counts (padded with zeros), a
     * longer one is absent (Windows 11) */
    { "LM REG_SZ \"1\" read raw, CU=1",  TRUE,  VAL_SZ,    1, VAL_DWORD, 1, L"NoRun",     REST_NORUN,     0x31 },
    { "LM 2-byte BIN 0 counts, CU=1",    TRUE,  VAL_BIN2,  0, VAL_DWORD, 1, L"NoRun",     REST_NORUN,     0 },
    { "LM 8-byte BIN absent, CU=1",      TRUE,  VAL_BIN8,  0, VAL_DWORD, 1, L"NoRun",     REST_NORUN,     1 },
};

static void set_test_value(HKEY hkey, const WCHAR *name, enum val_kind kind, DWORD val)
{
    LSTATUS ret = ERROR_SUCCESS;

    switch (kind)
    {
    case VAL_NONE:
        return;
    case VAL_DWORD:
        ret = RegSetValueExW(hkey, name, 0, REG_DWORD, (const BYTE *)&val, sizeof(val));
        break;
    case VAL_BIN4:
        ret = RegSetValueExW(hkey, name, 0, REG_BINARY, (const BYTE *)&val, sizeof(val));
        break;
    case VAL_BIN2:
    {
        WORD w = (WORD)val;
        ret = RegSetValueExW(hkey, name, 0, REG_BINARY, (const BYTE *)&w, sizeof(w));
        break;
    }
    case VAL_BIN8:
    {
        DWORD pair[2] = { val, 0 };
        ret = RegSetValueExW(hkey, name, 0, REG_BINARY, (const BYTE *)pair, sizeof(pair));
        break;
    }
    case VAL_SZ:
    {
        WCHAR buf[16];
        swprintf(buf, ARRAY_SIZE(buf), L"%lu", val);
        ret = RegSetValueExW(hkey, name, 0, REG_SZ, (const BYTE *)buf, (wcslen(buf) + 1) * sizeof(WCHAR));
        break;
    }
    }
    ok(!ret, "RegSetValueExW(%s) failed: %ld\n", wine_dbgstr_w(name), ret);
}

static HKEY create_hive_root(const WCHAR *sub, BOOL with_pol, HKEY *pol)
{
    WCHAR path[128];
    HKEY root = NULL;
    LSTATUS ret;

    *pol = NULL;
    swprintf(path, ARRAY_SIZE(path), L"%s\\%s", TEST_ROOT, sub);
    ret = RegCreateKeyExW(HKEY_CURRENT_USER, path, 0, NULL, REG_OPTION_VOLATILE,
                          KEY_ALL_ACCESS, NULL, &root, NULL);
    ok(!ret, "RegCreateKeyExW(%s) failed: %ld\n", wine_dbgstr_w(path), ret);
    if (ret) return NULL;

    if (with_pol)
    {
        ret = RegCreateKeyExW(root, POL_PATH, 0, NULL, REG_OPTION_VOLATILE,
                              KEY_ALL_ACCESS, NULL, pol, NULL);
        ok(!ret, "RegCreateKeyExW(POL_PATH) failed: %ld\n", ret);
    }
    return root;
}

static void run_case(unsigned int idx)
{
    const struct policy_case *c;
    HKEY lm = NULL, cu = NULL, lmp = NULL, cup = NULL;
    LSTATUS ret;
    DWORD got;

    if (idx >= ARRAY_SIZE(cases))
    {
        ok(0, "invalid case index %u\n", idx);
        return;
    }
    c = &cases[idx];

    SHDeleteKeyW(HKEY_CURRENT_USER, TEST_ROOT);

    lm = create_hive_root(L"LM", c->lm_key, &lmp);
    cu = create_hive_root(L"CU", TRUE, &cup);
    if (!lm || !cu || (c->lm_key && !lmp) || !cup)
        goto cleanup;

    if (lmp) set_test_value(lmp, c->value_name, c->lm_kind, c->lm_val);
    set_test_value(cup, c->value_name, c->cu_kind, c->cu_val);

    ret = RegOverridePredefKey(HKEY_LOCAL_MACHINE, lm);
    ok(!ret, "case %u (%s): RegOverridePredefKey(HKLM) failed: %ld\n", idx, c->desc, ret);
    ret = RegOverridePredefKey(HKEY_CURRENT_USER, cu);
    ok(!ret, "case %u (%s): RegOverridePredefKey(HKCU) failed: %ld\n", idx, c->desc, ret);

    got = SHRestricted(c->policy);
    ok(got == c->expected, "case %u (%s): got %lu, expected %lu\n", idx, c->desc, got, c->expected);

    RegOverridePredefKey(HKEY_LOCAL_MACHINE, NULL);
    RegOverridePredefKey(HKEY_CURRENT_USER, NULL);

cleanup:
    if (lmp) RegCloseKey(lmp);
    if (cup) RegCloseKey(cup);
    if (lm) RegCloseKey(lm);
    if (cu) RegCloseKey(cu);
    SHDeleteKeyW(HKEY_CURRENT_USER, TEST_ROOT);
}

static void run_child(const char *exe, unsigned int idx)
{
    char cmd[MAX_PATH + 64];
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi = { 0 };
    BOOL ret;

    snprintf(cmd, sizeof(cmd), "\"%s\" restrict %u", exe, idx);
    ret = CreateProcessA(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi);
    ok(ret, "case %u: CreateProcessA failed, error %lu\n", idx, GetLastError());
    if (ret) wait_child_process(&pi);
}

START_TEST(restrict)
{
    char **argv;
    int argc;
    unsigned int i;

    argc = winetest_get_mainargs(&argv);
    if (argc >= 3)
    {
        run_case(strtoul(argv[2], NULL, 10));
        return;
    }

    for (i = 0; i < ARRAY_SIZE(cases); i++)
        run_child(argv[0], i);

    SHDeleteKeyW(HKEY_CURRENT_USER, TEST_ROOT);
}

/*
 * Unit tests for SHGetSetSettings and SHGetSettings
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

#include <stdarg.h>
#include <string.h>

#include "windef.h"
#include "winbase.h"
#include "winreg.h"
#include "shellapi.h"
#include "shlobj.h"
#include "wine/test.h"

static const WCHAR explorer_keyW[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer";
static const WCHAR adv_keyW[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced";

static const WCHAR *const adv_names[] =
{
    L"Hidden",
    L"HideFileExt",
    L"ShowSuperHidden",
    L"ShowCompColor",
    L"DontPrettyPath",
    L"ShowAttribCol",
    L"MapNetDrvBtn",
    L"ShowInfoTip",
    L"HideIcons",
    L"WebView",
    L"Filter",
    L"NoNetCrawling",
    L"SeparateProcess",
};

struct reg_backup
{
    BOOL has_shellstate;
    BYTE shellstate[64];
    DWORD shellstate_size;
    DWORD shellstate_type;
    BOOL has_adv[ARRAY_SIZE(adv_names)];
    DWORD adv_val[ARRAY_SIZE(adv_names)];
};

static void backup_settings(struct reg_backup *b)
{
    unsigned int i;
    DWORD size;

    memset(b, 0, sizeof(*b));
    size = sizeof(b->shellstate);
    if (RegGetValueW(HKEY_CURRENT_USER, explorer_keyW, L"ShellState", RRF_RT_ANY,
                     &b->shellstate_type, b->shellstate, &size) == ERROR_SUCCESS)
    {
        b->has_shellstate = TRUE;
        b->shellstate_size = size;
    }
    for (i = 0; i < ARRAY_SIZE(adv_names); i++)
    {
        size = sizeof(b->adv_val[i]);
        if (RegGetValueW(HKEY_CURRENT_USER, adv_keyW, adv_names[i], RRF_RT_REG_DWORD,
                         NULL, &b->adv_val[i], &size) == ERROR_SUCCESS)
            b->has_adv[i] = TRUE;
    }
}

static void restore_settings(const struct reg_backup *b)
{
    HKEY hkey;
    unsigned int i;

    if (RegOpenKeyExW(HKEY_CURRENT_USER, explorer_keyW, 0, KEY_SET_VALUE, &hkey) == ERROR_SUCCESS)
    {
        if (b->has_shellstate)
            RegSetValueExW(hkey, L"ShellState", 0, b->shellstate_type, b->shellstate, b->shellstate_size);
        else
            RegDeleteValueW(hkey, L"ShellState");
        RegCloseKey(hkey);
    }
    if (RegOpenKeyExW(HKEY_CURRENT_USER, adv_keyW, 0, KEY_SET_VALUE, &hkey) == ERROR_SUCCESS)
    {
        for (i = 0; i < ARRAY_SIZE(adv_names); i++)
        {
            if (b->has_adv[i])
                RegSetValueExW(hkey, adv_names[i], 0, REG_DWORD, (const BYTE *)&b->adv_val[i], sizeof(DWORD));
            else
                RegDeleteValueW(hkey, adv_names[i]);
        }
        RegCloseKey(hkey);
    }
}

static BOOL get_adv_dword(const WCHAR *name, DWORD *out)
{
    DWORD size = sizeof(*out);
    return RegGetValueW(HKEY_CURRENT_USER, adv_keyW, name, RRF_RT_REG_DWORD, NULL, out, &size) == ERROR_SUCCESS;
}

static void test_shell_settings(void)
{
    struct reg_backup backup;
    SHELLSTATE set, got;
    SHELLFLAGSTATE sfs;
    BYTE bin[64];
    DWORD val, size, type, dw_size;

    ok(sizeof(SHELLSTATE) == 32, "unexpected SHELLSTATE size %Iu\n", sizeof(SHELLSTATE));

    backup_settings(&backup);

    /* NULL pointer must be ignored safely */
    SHGetSetSettings(NULL, SSF_SHOWALLOBJECTS, FALSE);
    SHGetSetSettings(NULL, SSF_SHOWALLOBJECTS, TRUE);

    /* Write a complete known state */
    memset(&set, 0, sizeof(set));
    set.fShowAllObjects = 1;
    set.fShowExtensions = 1;
    set.fNoConfirmRecycle = 1;
    set.fShowSysFiles = 0;
    set.fShowCompColor = 0;
    set.fDoubleClickInWebView = 0;
    set.fDontPrettyPath = 1;
    set.fShowAttribCol = 1;
    set.fMapNetDrvBtn = 1;
    set.fShowInfoTip = 0;
    set.fHideIcons = 1;
    set.fWebView = 0;
    set.fFilter = 1;
    set.fShowSuperHidden = 1;
    set.fNoNetCrawling = 1;
    set.fSepProcess = 1;
    set.fStartPanelOn = 0;
    set.fShowStartPage = 1;
    set.lParamSort = 3;
    set.iSortDirection = -1;

    SHGetSetSettings(&set,
                     SSF_SHOWALLOBJECTS | SSF_SHOWEXTENSIONS | SSF_NOCONFIRMRECYCLE |
                     SSF_SHOWSYSFILES | SSF_SHOWCOMPCOLOR | SSF_DOUBLECLICKINWEBVIEW |
                     SSF_DONTPRETTYPATH | SSF_SHOWATTRIBCOL | SSF_MAPNETDRVBUTTON |
                     SSF_SHOWINFOTIP | SSF_HIDEICONS | SSF_WEBVIEW | SSF_FILTER |
                     SSF_SHOWSUPERHIDDEN | SSF_NONETCRAWLING | SSF_SEPPROCESS |
                     SSF_STARTPANELON | SSF_SHOWSTARTPAGE | SSF_SORTCOLUMNS,
                     TRUE);

    /* Verify registry values */
    ok(get_adv_dword(L"Hidden", &val) && val == 1, "Hidden expected 1, got %lu\n", val);
    ok(get_adv_dword(L"HideFileExt", &val) && val == 0, "HideFileExt expected 0, got %lu\n", val);
    ok(get_adv_dword(L"ShowSuperHidden", &val) && val == 1, "ShowSuperHidden expected 1, got %lu\n", val);
    ok(get_adv_dword(L"WebView", &val) && val == 0, "WebView expected 0, got %lu\n", val);
    ok(get_adv_dword(L"ShowCompColor", &val) && val == 0, "ShowCompColor expected 0, got %lu\n", val);
    ok(get_adv_dword(L"DontPrettyPath", &val) && val == 1, "DontPrettyPath expected 1, got %lu\n", val);
    ok(get_adv_dword(L"ShowAttribCol", &val) && val == 1, "ShowAttribCol expected 1, got %lu\n", val);
    ok(get_adv_dword(L"MapNetDrvBtn", &val) && val == 1, "MapNetDrvBtn expected 1, got %lu\n", val);
    ok(get_adv_dword(L"ShowInfoTip", &val) && val == 0, "ShowInfoTip expected 0, got %lu\n", val);
    ok(get_adv_dword(L"HideIcons", &val) && val == 1, "HideIcons expected 1, got %lu\n", val);
    ok(get_adv_dword(L"Filter", &val) && val == 1, "Filter expected 1, got %lu\n", val);
    ok(get_adv_dword(L"NoNetCrawling", &val) && val == 1, "NoNetCrawling expected 1, got %lu\n", val);
    ok(get_adv_dword(L"SeparateProcess", &val) && val == 1, "SeparateProcess expected 1, got %lu\n", val);

    size = sizeof(bin);
    type = 0;
    ok(RegGetValueW(HKEY_CURRENT_USER, explorer_keyW, L"ShellState", RRF_RT_REG_BINARY,
                    &type, bin, &size) == ERROR_SUCCESS, "ShellState missing\n");
    ok(size == 36, "ShellState size expected 36, got %lu\n", size);
    memcpy(&dw_size, bin, sizeof(dw_size));
    ok(dw_size == 36, "ShellState.dwSize expected 36, got %lu\n", dw_size);

    /* Read back via SHGetSetSettings */
    memset(&got, 0, sizeof(got));
    SHGetSetSettings(&got,
                     SSF_SHOWALLOBJECTS | SSF_SHOWEXTENSIONS | SSF_NOCONFIRMRECYCLE |
                     SSF_SHOWSYSFILES | SSF_SHOWCOMPCOLOR | SSF_DOUBLECLICKINWEBVIEW |
                     SSF_DONTPRETTYPATH | SSF_SHOWATTRIBCOL | SSF_MAPNETDRVBUTTON |
                     SSF_SHOWINFOTIP | SSF_HIDEICONS | SSF_WEBVIEW | SSF_FILTER |
                     SSF_SHOWSUPERHIDDEN | SSF_NONETCRAWLING | SSF_SEPPROCESS |
                     SSF_STARTPANELON | SSF_SHOWSTARTPAGE | SSF_SORTCOLUMNS,
                     FALSE);

    ok(got.fShowAllObjects != 0, "fShowAllObjects mismatch\n");
    ok(got.fShowExtensions != 0, "fShowExtensions mismatch\n");
    ok(got.fNoConfirmRecycle != 0, "fNoConfirmRecycle mismatch\n");
    ok(got.fShowSysFiles == 0, "fShowSysFiles mismatch\n");
    ok(got.fShowCompColor == 0, "fShowCompColor mismatch\n");
    ok(got.fDoubleClickInWebView == 0, "fDoubleClickInWebView mismatch\n");
    ok(got.fDontPrettyPath != 0, "fDontPrettyPath mismatch\n");
    ok(got.fShowAttribCol != 0, "fShowAttribCol mismatch\n");
    ok(got.fMapNetDrvBtn != 0, "fMapNetDrvBtn mismatch\n");
    ok(got.fShowInfoTip == 0, "fShowInfoTip mismatch\n");
    ok(got.fHideIcons != 0, "fHideIcons mismatch\n");
    ok(got.fWebView == 0, "fWebView mismatch\n");
    ok(got.fFilter != 0, "fFilter mismatch\n");
    ok(got.fShowSuperHidden != 0, "fShowSuperHidden mismatch\n");
    ok(got.fNoNetCrawling != 0, "fNoNetCrawling mismatch\n");
    ok(got.fSepProcess != 0, "fSepProcess mismatch\n");
    ok(got.fStartPanelOn == 0, "fStartPanelOn mismatch\n");
    ok(got.fShowStartPage != 0, "fShowStartPage mismatch\n");
    ok(got.lParamSort == 3, "lParamSort expected 3, got %ld\n", got.lParamSort);
    ok(got.iSortDirection == -1, "iSortDirection expected -1, got %d\n", got.iSortDirection);

    /* Read back via SHGetSettings (check HideFileExt inversion too) */
    memset(&sfs, 0, sizeof(sfs));
    SHGetSettings(&sfs, SSF_SHOWALLOBJECTS | SSF_SHOWEXTENSIONS | SSF_NOCONFIRMRECYCLE | SSF_DOUBLECLICKINWEBVIEW);
    ok(sfs.fShowAllObjects != 0, "SHGetSettings fShowAllObjects mismatch\n");
    ok(sfs.fShowExtensions != 0, "SHGetSettings fShowExtensions mismatch\n");
    ok(sfs.fNoConfirmRecycle != 0, "SHGetSettings fNoConfirmRecycle mismatch\n");
    ok(sfs.fDoubleClickInWebView == 0, "SHGetSettings fDoubleClickInWebView mismatch\n");

    /* Flip only Hidden and HideFileExt; verify unrelated fields are preserved */
    memset(&set, 0, sizeof(set));
    set.fShowAllObjects = 0;
    set.fShowExtensions = 0;
    SHGetSetSettings(&set, SSF_SHOWALLOBJECTS | SSF_SHOWEXTENSIONS, TRUE);
    ok(get_adv_dword(L"Hidden", &val) && val == 2, "Hidden expected 2, got %lu\n", val);
    ok(get_adv_dword(L"HideFileExt", &val) && val == 1, "HideFileExt expected 1, got %lu\n", val);

    memset(&got, 0, sizeof(got));
    SHGetSetSettings(&got, SSF_SHOWALLOBJECTS | SSF_SHOWEXTENSIONS | SSF_NOCONFIRMRECYCLE | SSF_SHOWSUPERHIDDEN, FALSE);
    ok(got.fShowAllObjects == 0, "fShowAllObjects expected 0 after flip\n");
    ok(got.fShowExtensions == 0, "fShowExtensions expected 0 after flip\n");
    ok(got.fNoConfirmRecycle != 0, "fNoConfirmRecycle should be preserved\n");
    ok(got.fShowSuperHidden != 0, "fShowSuperHidden should be preserved\n");

    restore_settings(&backup);
}

/* "Do not move files to the Recycle Bin": a deleted file does not go there, although the program allows undo */
static void test_nuke_on_delete(void)
{
    static const WCHAR keyW[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\BitBucket";
    DWORD value = 1, old, size = sizeof(old);
    WCHAR dir[MAX_PATH], path[MAX_PATH + 1];
    SHQUERYRBINFO before, after;
    SHFILEOPSTRUCTW op;
    BOOL had_value;
    LSTATUS err;
    HRESULT hr;
    int ret;

    if (strcmp(winetest_platform, "wine"))
    {
        skip("Windows keeps this setting per volume\n");
        return;
    }
    had_value = !RegGetValueW(HKEY_CURRENT_USER, keyW, L"NukeOnDelete", RRF_RT_REG_DWORD, NULL, &old, &size);
    err = RegSetKeyValueW(HKEY_CURRENT_USER, keyW, L"NukeOnDelete", REG_DWORD, &value, sizeof(value));
    ok(!err, "RegSetKeyValueW failed: %ld\n", err);

    GetTempPathW(ARRAY_SIZE(dir), dir);
    memset(path, 0, sizeof(path));
    ok(GetTempFileNameW(dir, L"fop", 0, path), "GetTempFileNameW failed: %lu\n", GetLastError());

    before.cbSize = after.cbSize = sizeof(before);
    hr = SHQueryRecycleBinW(NULL, &before);
    ok(hr == S_OK, "SHQueryRecycleBinW returned %#lx\n", hr);
    memset(&op, 0, sizeof(op));
    op.wFunc = FO_DELETE;
    op.pFrom = path;
    op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI;
    ret = SHFileOperationW(&op);
    ok(!ret, "SHFileOperationW returned %d\n", ret);
    ok(GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES, "the file is still there\n");
    hr = SHQueryRecycleBinW(NULL, &after);
    ok(hr == S_OK, "SHQueryRecycleBinW returned %#lx\n", hr);
    ok(after.i64NumItems == before.i64NumItems, "the Recycle Bin has %d items, had %d\n",
       (int)after.i64NumItems, (int)before.i64NumItems);

    if (had_value) RegSetKeyValueW(HKEY_CURRENT_USER, keyW, L"NukeOnDelete", REG_DWORD, &old, sizeof(old));
    else RegDeleteKeyValueW(HKEY_CURRENT_USER, keyW, L"NukeOnDelete");
}

/* a longer ShellState, as a later version writes it: our part is read and changed, the rest stays */
static void test_long_shell_state(void)
{
    static const WCHAR keyW[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer";
    BYTE old[256], state[256];
    DWORD old_size = sizeof(old), size = sizeof(state);
    BOOL had_value, panel;
    SHELLSTATE ss;
    LSTATUS err;

    if (strcmp(winetest_platform, "wine"))
    {
        skip("not on a user's own shell\n");
        return;
    }
    memset(&ss, 0, sizeof(ss));
    SHGetSetSettings(&ss, SSF_STARTPANELON, FALSE);
    panel = ss.fStartPanelOn;
    had_value = !RegGetValueW(HKEY_CURRENT_USER, keyW, L"ShellState", RRF_RT_REG_BINARY, NULL, old, &old_size);
    if (!had_value)
    {
        /* a new user has none: two changes write it */
        ss.fStartPanelOn = !panel;
        SHGetSetSettings(&ss, SSF_STARTPANELON, TRUE);
        ss.fStartPanelOn = panel;
        SHGetSetSettings(&ss, SSF_STARTPANELON, TRUE);
        old_size = sizeof(old);
        err = RegGetValueW(HKEY_CURRENT_USER, keyW, L"ShellState", RRF_RT_REG_BINARY, NULL, old, &old_size);
        ok(!err, "RegGetValueW failed: %ld\n", err);
    }
    ok(old_size >= 36, "ShellState has %lu bytes\n", old_size);
    memset(state, 0xa5, sizeof(state));
    memcpy(state, old, 36);
    *(DWORD *)state = 48;
    err = RegSetKeyValueW(HKEY_CURRENT_USER, keyW, L"ShellState", REG_BINARY, state, 48);
    ok(!err, "RegSetKeyValueW failed: %ld\n", err);

    memset(&ss, 0, sizeof(ss));
    SHGetSetSettings(&ss, SSF_STARTPANELON, FALSE);
    ok(!!ss.fStartPanelOn == !!panel, "a longer value is not read\n");
    ss.fStartPanelOn = !panel;
    SHGetSetSettings(&ss, SSF_STARTPANELON, TRUE);
    memset(state, 0, sizeof(state));
    err = RegGetValueW(HKEY_CURRENT_USER, keyW, L"ShellState", RRF_RT_REG_BINARY, NULL, state, &size);
    ok(!err && size == 48 && *(DWORD *)state == 48, "error %ld, %lu bytes, says %lu\n", err, size, *(DWORD *)state);
    ok(state[36] == 0xa5 && state[47] == 0xa5, "the end of the value was changed: %02x %02x\n", state[36], state[47]);

    if (had_value) RegSetKeyValueW(HKEY_CURRENT_USER, keyW, L"ShellState", REG_BINARY, old, old_size);
    else RegDeleteKeyValueW(HKEY_CURRENT_USER, keyW, L"ShellState");
}

START_TEST(settings)
{
    test_shell_settings();
    test_long_shell_state();
    test_nuke_on_delete();
}

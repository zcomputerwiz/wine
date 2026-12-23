/*
 * Folder Options and Recycle Bin Properties dialogs
 *
 * Ported in part from ReactOS dll/win32/shell32/dialogs/
 *   (folder_options.cpp, general.cpp, view.cpp, filetypes.cpp, recycler_prop.cpp)
 *
 * Copyright 2007 Johannes Anderwald <johannes.anderwald@reactos.org>
 * Copyright 2009 Andrew Hill
 * Copyright 2016-2018 Katayama Hirofumi MZ <katayama.hirofumi.mz@gmail.com>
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
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <wchar.h>

#define COBJMACROS

#include "windef.h"
#include "winbase.h"
#include "wingdi.h"
#include "winuser.h"
#include "winreg.h"
#include "commctrl.h"
#include "prsht.h"
#include "shellapi.h"
#include "shlobj.h"
#include "shlwapi.h"

#include "shresdef.h"
#include "shell32_main.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(shell);

#define GLOBAL_FOLDER_OPTIONS_CLASS L"MSGlobalFolderOptionsStub"

static const WCHAR explorer_keyW[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer";
/* its subkeys with a type are the top level of the tree: Folder, "Files and Folders" */
static const WCHAR advanced_folder_keyW[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced";
static const WCHAR folder_views_keyW[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\WineExplorer\\FolderViews";
static const WCHAR bitbucket_keyW[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\BitBucket";
static const WCHAR policies_explorer_keyW[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Policies\\Explorer";
static const WCHAR view_mode_propW[] = L"WineExplorerViewMode";
static const WCHAR caller_propW[] = L"WexFolderOptionsCaller";

/* IconUnderline values under HKCU\Software\Microsoft\Windows\CurrentVersion\Explorer */
enum { UNDERLINE_ON = 0, UNDERLINE_OFF = 1, UNDERLINE_HOVER = 2, UNDERLINE_IE = 3 };

/* Property sheet page indices (Options_RunDLL maps 0->General, 2->View, 7->File Types) */
enum { PAGE_GENERAL = 0, PAGE_VIEW = 1, PAGE_FILETYPES = 2 };

static void broadcast_shell_change(const WCHAR *section)
{
    SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, (LPARAM)section,
                        SMTO_ABORTIFHUNG, 1000, NULL);
}

static void show_restricted_msg(HWND hwnd)
{
    WCHAR msg[256], title[64];

    if (!LoadStringW(shell32_hInstance, IDS_FOLDER_OPTIONS_RESTRICTED, msg, ARRAY_SIZE(msg)))
        lstrcpyW(msg, L"This operation has been cancelled due to restrictions in effect on this computer.");
    if (!LoadStringW(shell32_hInstance, IDS_FOLDER_OPTIONS_RESTRICTED_TITLE, title, ARRAY_SIZE(title)))
        lstrcpyW(title, L"Restrictions");
    MessageBoxW(hwnd, msg, title, MB_OK | MB_ICONERROR);
}

static BOOL read_reg_dword(HKEY root, const WCHAR *subkey, const WCHAR *name, DWORD *out)
{
    DWORD size = sizeof(*out), type = 0;

    if (RegGetValueW(root, subkey, name, RRF_RT_REG_DWORD, &type, out, &size) != ERROR_SUCCESS)
        return FALSE;
    return size == sizeof(*out);
}

static BOOL write_reg_dword(HKEY root, const WCHAR *subkey, const WCHAR *name, DWORD value)
{
    HKEY hkey;
    LSTATUS err;

    err = RegCreateKeyExW(root, subkey, 0, NULL, 0, KEY_SET_VALUE, NULL, &hkey, NULL);
    if (err != ERROR_SUCCESS) return FALSE;
    err = RegSetValueExW(hkey, name, 0, REG_DWORD, (const BYTE *)&value, sizeof(value));
    RegCloseKey(hkey);
    return err == ERROR_SUCCESS;
}

static BOOL read_reg_sz(HKEY hkey, const WCHAR *name, WCHAR *buf, DWORD cch)
{
    DWORD size = cch * sizeof(WCHAR), type = 0;

    if (RegQueryValueExW(hkey, name, NULL, &type, (BYTE *)buf, &size) != ERROR_SUCCESS)
        return FALSE;
    if (type != REG_SZ && type != REG_EXPAND_SZ)
        return FALSE;
    buf[cch - 1] = 0;
    return TRUE;
}

/* ----------------------------------------------------------------------
 * General tab
 * ---------------------------------------------------------------------- */

struct general_state
{
    HICON task_icon;
    HICON folder_icon;
    HICON click_icon;
};

static BOOL get_underline_hover(void)
{
    DWORD val = UNDERLINE_IE;

    read_reg_dword(HKEY_CURRENT_USER, explorer_keyW, L"IconUnderline", &val);
    return val == UNDERLINE_HOVER;
}

static void set_underline_hover(BOOL hover)
{
    DWORD val = hover ? UNDERLINE_HOVER : UNDERLINE_IE;

    if (hover == get_underline_hover()) return;
    if (write_reg_dword(HKEY_CURRENT_USER, explorer_keyW, L"IconUnderline", val))
        broadcast_shell_change(L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\IconUnderline");
}

static BOOL get_new_window_mode(void)
{
    CABINETSTATE cs;

    memset(&cs, 0, sizeof(cs));
    if (!ReadCabinetState(&cs, sizeof(cs))) return FALSE;
    return cs.fNewWindowMode != 0;
}

static BOOL set_new_window_mode(BOOL own_window)
{
    CABINETSTATE cs;
    BOOL changed;

    memset(&cs, 0, sizeof(cs));
    if (!ReadCabinetState(&cs, sizeof(cs))) return FALSE;
    changed = (cs.fNewWindowMode != 0) != (own_window != 0);
    cs.fNewWindowMode = own_window ? 1 : 0;
    if (!WriteCabinetState(&cs)) return FALSE;
    return changed;
}

static void general_update_icons(HWND dlg, struct general_state *state)
{
    BOOL common_tasks = IsDlgButtonChecked(dlg, IDC_FOPT_COMMONTASKS) == BST_CHECKED;
    BOOL same_window = IsDlgButtonChecked(dlg, IDC_FOPT_SAMEWINDOW) == BST_CHECKED;
    BOOL single_click = IsDlgButtonChecked(dlg, IDC_FOPT_SINGLECLICK) == BST_CHECKED;
    HICON icon;

    icon = LoadImageW(shell32_hInstance,
                      MAKEINTRESOURCEW(common_tasks ? IDI_SHELL_WINDOW_WITH_SIDEBAR : IDI_SHELL_WINDOW_WITHOUT_SIDEBAR),
                      IMAGE_ICON, 32, 32, LR_DEFAULTCOLOR);
    if (icon)
    {
        SendDlgItemMessageW(dlg, IDC_FOPT_TASKICON, STM_SETIMAGE, IMAGE_ICON, (LPARAM)icon);
        if (state->task_icon) DestroyIcon(state->task_icon);
        state->task_icon = icon;
    }

    icon = LoadImageW(shell32_hInstance,
                      MAKEINTRESOURCEW(same_window ? IDI_SHELL_FOLDER : IDI_SHELL_FOLDER_OPEN),
                      IMAGE_ICON, 32, 32, LR_DEFAULTCOLOR);
    if (icon)
    {
        SendDlgItemMessageW(dlg, IDC_FOPT_FOLDERICON, STM_SETIMAGE, IMAGE_ICON, (LPARAM)icon);
        if (state->folder_icon) DestroyIcon(state->folder_icon);
        state->folder_icon = icon;
    }

    icon = LoadImageW(shell32_hInstance,
                      MAKEINTRESOURCEW(single_click ? IDI_SHELL_WINDOW : IDI_SHELL_DOCUMENT),
                      IMAGE_ICON, 32, 32, LR_DEFAULTCOLOR);
    if (icon)
    {
        SendDlgItemMessageW(dlg, IDC_FOPT_CLICKICON, STM_SETIMAGE, IMAGE_ICON, (LPARAM)icon);
        if (state->click_icon) DestroyIcon(state->click_icon);
        state->click_icon = icon;
    }

    EnableWindow(GetDlgItem(dlg, IDC_FOPT_ULBROWSER), single_click);
    EnableWindow(GetDlgItem(dlg, IDC_FOPT_ULPOINT), single_click);
}

static void general_set_ui(HWND dlg, BOOL common_tasks, BOOL own_window, BOOL double_click, BOOL underline_hover,
                           struct general_state *state)
{
    if (SHRestricted(REST_CLASSICSHELL))
    {
        common_tasks = FALSE;
        double_click = TRUE;
        EnableWindow(GetDlgItem(dlg, IDC_FOPT_COMMONTASKS), FALSE);
        EnableWindow(GetDlgItem(dlg, IDC_FOPT_SINGLECLICK), FALSE);
    }

    CheckRadioButton(dlg, IDC_FOPT_COMMONTASKS, IDC_FOPT_CLASSICFOLDERS,
                     common_tasks ? IDC_FOPT_COMMONTASKS : IDC_FOPT_CLASSICFOLDERS);
    CheckRadioButton(dlg, IDC_FOPT_SAMEWINDOW, IDC_FOPT_OWNWINDOW,
                     own_window ? IDC_FOPT_OWNWINDOW : IDC_FOPT_SAMEWINDOW);
    CheckRadioButton(dlg, IDC_FOPT_SINGLECLICK, IDC_FOPT_DOUBLECLICK,
                     double_click ? IDC_FOPT_DOUBLECLICK : IDC_FOPT_SINGLECLICK);
    CheckRadioButton(dlg, IDC_FOPT_ULBROWSER, IDC_FOPT_ULPOINT,
                     underline_hover ? IDC_FOPT_ULPOINT : IDC_FOPT_ULBROWSER);
    general_update_icons(dlg, state);
}

static INT_PTR CALLBACK folder_options_general_proc(HWND dlg, UINT msg, WPARAM wparam, LPARAM lparam)
{
    struct general_state *state = (struct general_state *)GetWindowLongPtrW(dlg, DWLP_USER);

    switch (msg)
    {
    case WM_INITDIALOG:
    {
        SHELLSTATE ss;

        state = calloc(1, sizeof(*state));
        SetWindowLongPtrW(dlg, DWLP_USER, (LONG_PTR)state);
        memset(&ss, 0, sizeof(ss));
        SHGetSetSettings(&ss, SSF_DOUBLECLICKINWEBVIEW | SSF_WEBVIEW, FALSE);
        general_set_ui(dlg, ss.fWebView != 0, get_new_window_mode(),
                       ss.fDoubleClickInWebView != 0, get_underline_hover(), state);
        return TRUE;
    }
    case WM_COMMAND:
        if (HIWORD(wparam) != BN_CLICKED) break;
        switch (LOWORD(wparam))
        {
        case IDC_FOPT_COMMONTASKS:
        case IDC_FOPT_CLASSICFOLDERS:
        case IDC_FOPT_SAMEWINDOW:
        case IDC_FOPT_OWNWINDOW:
        case IDC_FOPT_SINGLECLICK:
        case IDC_FOPT_DOUBLECLICK:
        case IDC_FOPT_ULBROWSER:
        case IDC_FOPT_ULPOINT:
            general_update_icons(dlg, state);
            SendMessageW(GetParent(dlg), PSM_CHANGED, (WPARAM)dlg, 0);
            break;
        case IDC_FOPT_RESTORE:
            general_set_ui(dlg, TRUE, FALSE, TRUE, FALSE, state);
            SendMessageW(GetParent(dlg), PSM_CHANGED, (WPARAM)dlg, 0);
            break;
        }
        break;
    case WM_NOTIFY:
        if (((NMHDR *)lparam)->code == PSN_APPLY)
        {
            SHELLSTATE ss;
            BOOL common_tasks = IsDlgButtonChecked(dlg, IDC_FOPT_COMMONTASKS) == BST_CHECKED;
            BOOL own_window = IsDlgButtonChecked(dlg, IDC_FOPT_OWNWINDOW) == BST_CHECKED;
            BOOL double_click = IsDlgButtonChecked(dlg, IDC_FOPT_DOUBLECLICK) == BST_CHECKED;
            BOOL underline_hover = IsDlgButtonChecked(dlg, IDC_FOPT_ULPOINT) == BST_CHECKED;

            set_underline_hover(underline_hover);
            set_new_window_mode(own_window);
            memset(&ss, 0, sizeof(ss));
            ss.fWebView = common_tasks ? 1 : 0;
            ss.fDoubleClickInWebView = double_click ? 1 : 0;
            /* under the policy the page shows its values, not the user's, which stay as they are */
            if (!SHRestricted(REST_CLASSICSHELL)) SHGetSetSettings(&ss, SSF_WEBVIEW | SSF_DOUBLECLICKINWEBVIEW, TRUE);
            SetWindowLongPtrW(dlg, DWLP_MSGRESULT, PSNRET_NOERROR);
            return TRUE;
        }
        break;
    case WM_DESTROY:
        if (state)
        {
            if (state->task_icon) DestroyIcon(state->task_icon);
            if (state->folder_icon) DestroyIcon(state->folder_icon);
            if (state->click_icon) DestroyIcon(state->click_icon);
            free(state);
            SetWindowLongPtrW(dlg, DWLP_USER, 0);
        }
        break;
    }
    return FALSE;
}

/* ----------------------------------------------------------------------
 * View tab (reads HKLM\...\Explorer\Advanced\Folder)
 * ---------------------------------------------------------------------- */

enum adv_kind { ADV_GROUP, ADV_CHECK, ADV_RADIO };

#define IMG_CHECK_OFF 1
#define IMG_CHECK_ON  2
#define IMG_RADIO_OFF 3
#define IMG_RADIO_ON  4

struct adv_item
{
    enum adv_kind kind;
    WCHAR text[128];
    WCHAR warning[256];   /* asked when the user leaves the default */
    HKEY root;
    WCHAR reg_path[128];
    WCHAR value_name[64];
    DWORD checked_val;
    DWORD unchecked_val;
    DWORD default_val;
    DWORD current_val;
    BOOL has_unchecked;
    BOOL grayed;
    HTREEITEM hitem;
    HTREEITEM parent;
    int group_index;
};

struct view_state
{
    HWND tree;
    HIMAGELIST images;
    struct adv_item *items;
    unsigned int count;
    unsigned int cap;
};

/* the view of the folder window the dialog was opened from, 0 when there is none */
static DWORD get_caller_view_mode(void)
{
    HWND stub = FindWindowW(GLOBAL_FOLDER_OPTIONS_CLASS, NULL), caller = stub ? GetPropW(stub, caller_propW) : NULL;
    WCHAR cls[32];
    DWORD_PTR mode;

    if (!caller || !GetClassNameW(caller, cls, ARRAY_SIZE(cls)) || wcscmp(cls, L"CabinetWClass")) return 0;
    mode = (DWORD_PTR)GetPropW(caller, view_mode_propW);
    return mode >= FVM_ICON && mode <= FVM_THUMBSTRIP ? mode : 0;
}

static BOOL has_saved_folder_views(void)
{
    HKEY hkey;
    DWORD values = 0;

    if (RegOpenKeyExW(HKEY_CURRENT_USER, folder_views_keyW, 0, KEY_READ, &hkey) != ERROR_SUCCESS)
        return FALSE;
    RegQueryInfoKeyW(hkey, NULL, NULL, NULL, NULL, NULL, NULL, &values, NULL, NULL, NULL, NULL);
    RegCloseKey(hkey);
    return values > 0;
}

static BOOL check_policy_restricted(HKEY hkey_item)
{
    HKEY hpolicy;
    WCHAR name[64];
    DWORD idx = 0, name_len, val;

    if (RegOpenKeyExW(hkey_item, L"Policy", 0, KEY_READ, &hpolicy) != ERROR_SUCCESS)
        return FALSE;
    for (;;)
    {
        name_len = ARRAY_SIZE(name);
        if (RegEnumKeyExW(hpolicy, idx++, name, &name_len, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
            break;
        /* Match SHRestricted resolution: machine policy takes precedence over user policy */
        if (read_reg_dword(HKEY_LOCAL_MACHINE, policies_explorer_keyW, name, &val))
        {
            if (val) { RegCloseKey(hpolicy); return TRUE; }
        }
        else if (read_reg_dword(HKEY_CURRENT_USER, policies_explorer_keyW, name, &val) && val)
        {
            RegCloseKey(hpolicy);
            return TRUE;
        }
    }
    RegCloseKey(hpolicy);
    return FALSE;
}

static void resolve_reg_text(const WCHAR *raw, WCHAR *out, DWORD cch)
{
    /* Support "@dll,-id" resource references or literal strings */
    if (raw[0] == '@')
    {
        WCHAR copy[MAX_PATH], *comma;
        HMODULE mod;
        int id;

        lstrcpynW(copy, raw + 1, ARRAY_SIZE(copy));
        comma = wcsrchr(copy, ',');
        if (comma)
        {
            *comma++ = 0;
            id = _wtoi(comma);
            if (id < 0) id = -id;
            mod = LoadLibraryExW(copy, NULL, LOAD_LIBRARY_AS_DATAFILE);
            if (mod)
            {
                if (LoadStringW(mod, (UINT)id, out, cch) > 0)
                {
                    FreeLibrary(mod);
                    return;
                }
                FreeLibrary(mod);
            }
        }
    }
    lstrcpynW(out, raw, cch);
}

static struct adv_item *view_add_item(struct view_state *vs)
{
    struct adv_item *p;

    if (vs->count >= vs->cap)
    {
        unsigned int new_cap = vs->cap ? vs->cap * 2 : 32;
        if (!(p = realloc(vs->items, new_cap * sizeof(*p)))) return NULL;
        vs->items = p;
        vs->cap = new_cap;
    }
    p = &vs->items[vs->count++];
    memset(p, 0, sizeof(*p));
    p->group_index = -1;
    return p;
}

static void view_load_registry_key(struct view_state *vs, HKEY hkey, HTREEITEM parent, int group_index)
{
    WCHAR subname[64];
    DWORD idx = 0, sub_len;

    for (;;)
    {
        HKEY hsub;
        WCHAR type_str[32] = {0}, text_raw[160] = {0};
        struct adv_item *item;
        TVINSERTSTRUCTW ins;
        DWORD val, root_dw = 0x80000001;
        int this_index;

        sub_len = ARRAY_SIZE(subname);
        if (RegEnumKeyExW(hkey, idx++, subname, &sub_len, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
            break;
        if (RegOpenKeyExW(hkey, subname, 0, KEY_READ, &hsub) != ERROR_SUCCESS)
            continue;

        if (!read_reg_sz(hsub, L"Type", type_str, ARRAY_SIZE(type_str)))
        {
            RegCloseKey(hsub);
            continue;
        }
        if (!read_reg_sz(hsub, L"Text", text_raw, ARRAY_SIZE(text_raw)))
        {
            RegCloseKey(hsub);
            continue;
        }

        this_index = (int)vs->count;
        item = view_add_item(vs);
        if (!item)
        {
            RegCloseKey(hsub);
            break;
        }
        resolve_reg_text(text_raw, item->text, ARRAY_SIZE(item->text));
        item->parent = parent;
        item->group_index = group_index;

        if (!wcsicmp(type_str, L"group"))
            item->kind = ADV_GROUP;
        else if (!wcsicmp(type_str, L"radio"))
            item->kind = ADV_RADIO;
        else
            item->kind = ADV_CHECK;

        if (item->kind != ADV_GROUP)
        {
            DWORD size = sizeof(DWORD), rtype = 0;

            if (RegQueryValueExW(hsub, L"HKeyRoot", NULL, &rtype, (BYTE *)&root_dw, &size) == ERROR_SUCCESS)
                item->root = (HKEY)(LONG_PTR)(LONG)root_dw;
            else
                item->root = HKEY_CURRENT_USER;
            read_reg_sz(hsub, L"RegPath", item->reg_path, ARRAY_SIZE(item->reg_path));
            read_reg_sz(hsub, L"ValueName", item->value_name, ARRAY_SIZE(item->value_name));
            read_reg_sz(hsub, L"WarningIfNotDefault", item->warning, ARRAY_SIZE(item->warning));

            size = sizeof(DWORD);
            if (RegQueryValueExW(hsub, L"CheckedValue", NULL, &rtype, (BYTE *)&item->checked_val, &size) != ERROR_SUCCESS)
                item->checked_val = 1;
            size = sizeof(DWORD);
            if (RegQueryValueExW(hsub, L"UncheckedValue", NULL, &rtype, (BYTE *)&item->unchecked_val, &size) == ERROR_SUCCESS)
                item->has_unchecked = TRUE;
            else
                item->unchecked_val = 0;
            size = sizeof(DWORD);
            if (RegQueryValueExW(hsub, L"DefaultValue", NULL, &rtype, (BYTE *)&item->default_val, &size) != ERROR_SUCCESS)
                item->default_val = item->unchecked_val;

            size = sizeof(DWORD);
            if (RegQueryValueExW(hsub, L"Grayed", NULL, &rtype, (BYTE *)&val, &size) == ERROR_SUCCESS && val)
                item->grayed = TRUE;
            if (check_policy_restricted(hsub))
                item->grayed = TRUE;

            if (item->reg_path[0] && item->value_name[0] &&
                read_reg_dword(item->root, item->reg_path, item->value_name, &val))
                item->current_val = val;
            else
                item->current_val = item->default_val;
        }

        memset(&ins, 0, sizeof(ins));
        ins.hParent = parent;
        ins.hInsertAfter = TVI_SORT;   /* by the text, as Windows XP */
        ins.item.mask = TVIF_TEXT | TVIF_PARAM | TVIF_STATE;
        ins.item.pszText = item->text;
        ins.item.lParam = this_index;
        ins.item.stateMask = TVIS_EXPANDED;
        ins.item.state = (item->kind == ADV_GROUP) ? TVIS_EXPANDED : 0;
        item->hitem = (HTREEITEM)SendMessageW(vs->tree, TVM_INSERTITEMW, 0, (LPARAM)&ins);

        if (item->kind == ADV_GROUP)
            view_load_registry_key(vs, hsub, item->hitem, this_index);

        RegCloseKey(hsub);
    }
}

static HIMAGELIST make_state_images(void)
{
    static const UINT states[4] = {
        DFCS_BUTTONCHECK,
        DFCS_BUTTONCHECK | DFCS_CHECKED,
        DFCS_BUTTONRADIO,
        DFCS_BUTTONRADIO | DFCS_CHECKED
    };
    HIMAGELIST list = ImageList_Create(16, 16, ILC_COLOR24 | ILC_MASK, 5, 1);
    HDC screen = GetDC(NULL), dc = CreateCompatibleDC(screen);
    int i;

    for (i = -1; i < 4; i++)
    {
        HBITMAP bmp = CreateCompatibleBitmap(screen, 16, 16), old = SelectObject(dc, bmp);
        RECT rc = { 0, 0, 16, 16 };

        FillRect(dc, &rc, GetSysColorBrush(COLOR_WINDOW));
        if (i >= 0)
        {
            SetRect(&rc, 1, 1, 14, 14);
            DrawFrameControl(dc, &rc, DFC_BUTTON, states[i]);
        }
        SelectObject(dc, old);
        ImageList_AddMasked(list, bmp, GetSysColor(COLOR_WINDOW));
        DeleteObject(bmp);
    }
    DeleteDC(dc);
    ReleaseDC(NULL, screen);
    return list;
}

static void view_update_item_image(struct view_state *vs, unsigned int idx)
{
    struct adv_item *item = &vs->items[idx];
    TVITEMW tvi;
    int img = 0;

    if (item->kind == ADV_CHECK)
        img = (item->current_val == item->checked_val) ? IMG_CHECK_ON : IMG_CHECK_OFF;
    else if (item->kind == ADV_RADIO)
        img = (item->current_val == item->checked_val) ? IMG_RADIO_ON : IMG_RADIO_OFF;

    memset(&tvi, 0, sizeof(tvi));
    tvi.mask = TVIF_STATE | TVIF_HANDLE;
    tvi.hItem = item->hitem;
    tvi.stateMask = TVIS_STATEIMAGEMASK;
    tvi.state = INDEXTOSTATEIMAGEMASK(img);
    SendMessageW(vs->tree, TVM_SETITEMW, 0, (LPARAM)&tvi);
}

static void view_refresh_images(struct view_state *vs)
{
    unsigned int i;

    for (i = 0; i < vs->count; i++)
        view_update_item_image(vs, i);
}

static BOOL view_toggle_item(struct view_state *vs, HTREEITEM hitem)
{
    TVITEMW tvi;
    struct adv_item *item;
    unsigned int i;

    if (!hitem) return FALSE;
    memset(&tvi, 0, sizeof(tvi));
    tvi.mask = TVIF_PARAM | TVIF_HANDLE;
    tvi.hItem = hitem;
    if (!SendMessageW(vs->tree, TVM_GETITEMW, 0, (LPARAM)&tvi)) return FALSE;
    if (tvi.lParam < 0 || (unsigned int)tvi.lParam >= vs->count) return FALSE;

    item = &vs->items[tvi.lParam];
    if (item->grayed || item->kind == ADV_GROUP || !item->value_name[0])
        return FALSE;

    if (item->kind == ADV_CHECK)
    {
        if (item->warning[0] && item->current_val == item->default_val)
        {
            WCHAR title[64];

            LoadStringW(shell32_hInstance, IDS_FOLDER_OPTIONS_WARNING, title, ARRAY_SIZE(title));
            if (MessageBoxW(GetParent(vs->tree), item->warning, title, MB_YESNO | MB_ICONWARNING) != IDYES) return FALSE;
        }
        item->current_val = (item->current_val == item->checked_val) ? item->unchecked_val : item->checked_val;
        view_update_item_image(vs, (unsigned int)tvi.lParam);
    }
    else if (item->kind == ADV_RADIO)
    {
        DWORD val = item->checked_val;
        for (i = 0; i < vs->count; i++)
        {
            if (vs->items[i].kind == ADV_RADIO &&
                vs->items[i].group_index == item->group_index &&
                !wcsicmp(vs->items[i].value_name, item->value_name))
            {
                vs->items[i].current_val = val;
                view_update_item_image(vs, i);
            }
        }
    }
    return TRUE;
}

static void view_apply_settings(struct view_state *vs)
{
    unsigned int i;
    SHELLSTATE ss;
    BOOL changed = FALSE;
    DWORD old;

    for (i = 0; i < vs->count; i++)
    {
        struct adv_item *item = &vs->items[i];

        if (item->grayed || item->kind == ADV_GROUP || !item->reg_path[0] || !item->value_name[0])
            continue;
        if (item->kind == ADV_RADIO && item->current_val != item->checked_val)
            continue;
        if (!read_reg_dword(item->root, item->reg_path, item->value_name, &old)) old = item->default_val;
        if (write_reg_dword(item->root, item->reg_path, item->value_name, item->current_val) && old != item->current_val) changed = TRUE;
    }

    /* Keep ShellState binary synchronized with the Advanced registry values */
    memset(&ss, 0, sizeof(ss));
    SHGetSetSettings(&ss, SSF_SHOWALLOBJECTS | SSF_SHOWSYSFILES | SSF_SHOWEXTENSIONS | SSF_SHOWSUPERHIDDEN, FALSE);
    SHGetSetSettings(&ss, SSF_SHOWALLOBJECTS | SSF_SHOWSYSFILES | SSF_SHOWEXTENSIONS | SSF_SHOWSUPERHIDDEN, TRUE);
    if (changed) broadcast_shell_change(L"ShellState");
}

static INT_PTR CALLBACK folder_options_view_proc(HWND dlg, UINT msg, WPARAM wparam, LPARAM lparam)
{
    struct view_state *vs = (struct view_state *)GetWindowLongPtrW(dlg, DWLP_USER);

    switch (msg)
    {
    case WM_INITDIALOG:
    {
        HKEY hkey;

        vs = calloc(1, sizeof(*vs));
        SetWindowLongPtrW(dlg, DWLP_USER, (LONG_PTR)vs);
        vs->tree = GetDlgItem(dlg, IDC_FOPT_VIEW_TREE);
        vs->images = make_state_images();
        SendMessageW(vs->tree, TVM_SETIMAGELIST, TVSIL_STATE, (LPARAM)vs->images);

        EnableWindow(GetDlgItem(dlg, IDC_FOPT_APPLY_ALL), get_caller_view_mode() != 0);
        EnableWindow(GetDlgItem(dlg, IDC_FOPT_RESET_ALL), has_saved_folder_views());

        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, advanced_folder_keyW, 0, KEY_READ, &hkey) == ERROR_SUCCESS)
        {
            view_load_registry_key(vs, hkey, TVI_ROOT, -1);
            RegCloseKey(hkey);
        }
        view_refresh_images(vs);
        return TRUE;
    }
    case WM_COMMAND:
        if (HIWORD(wparam) != BN_CLICKED) break;
        switch (LOWORD(wparam))
        {
        case IDC_FOPT_APPLY_ALL:
        {
            DWORD mode = get_caller_view_mode();   /* the view it has now */

            if (mode)
            {
                WCHAR title[64], prompt[256];

                LoadStringW(shell32_hInstance, IDS_FOLDER_OPTIONS_RESET_TITLE, title, ARRAY_SIZE(title));
                LoadStringW(shell32_hInstance, IDS_FOLDER_OPTIONS_APPLY_PROMPT, prompt, ARRAY_SIZE(prompt));
                if (MessageBoxW(dlg, prompt, title, MB_YESNO | MB_ICONQUESTION) == IDYES)
                {
                    SHDeleteKeyW(HKEY_CURRENT_USER, folder_views_keyW);
                    write_reg_dword(HKEY_CURRENT_USER, folder_views_keyW, L"DefaultViewMode", mode);
                    EnableWindow(GetDlgItem(dlg, IDC_FOPT_RESET_ALL), has_saved_folder_views());
                    broadcast_shell_change(L"ShellState");
                }
            }
            break;
        }
        case IDC_FOPT_RESET_ALL:
        {
            WCHAR title[64], prompt[256];

            LoadStringW(shell32_hInstance, IDS_FOLDER_OPTIONS_RESET_TITLE, title, ARRAY_SIZE(title));
            LoadStringW(shell32_hInstance, IDS_FOLDER_OPTIONS_RESET_PROMPT, prompt, ARRAY_SIZE(prompt));
            if (MessageBoxW(dlg, prompt, title, MB_YESNO | MB_ICONQUESTION) == IDYES)
            {
                SHDeleteKeyW(HKEY_CURRENT_USER, folder_views_keyW);
                EnableWindow(GetDlgItem(dlg, IDC_FOPT_RESET_ALL), FALSE);
                broadcast_shell_change(L"ShellState");
            }
            break;
        }
        case IDC_FOPT_VIEW_RESTORE:
            if (vs)
            {
                unsigned int i;
                for (i = 0; i < vs->count; i++)
                    if (!vs->items[i].grayed && vs->items[i].kind != ADV_GROUP)
                        vs->items[i].current_val = vs->items[i].default_val;
                view_refresh_images(vs);
                SendMessageW(GetParent(dlg), PSM_CHANGED, (WPARAM)dlg, 0);
            }
            break;
        }
        break;
    case WM_NOTIFY:
    {
        NMHDR *nm = (NMHDR *)lparam;

        if (!vs) break;
        if (nm->code == PSN_APPLY)
        {
            view_apply_settings(vs);
            SetWindowLongPtrW(dlg, DWLP_MSGRESULT, PSNRET_NOERROR);
            return TRUE;
        }
        if (nm->code == PSN_SETACTIVE)   /* opened again from another folder window, or that one is closed */
            EnableWindow(GetDlgItem(dlg, IDC_FOPT_APPLY_ALL), get_caller_view_mode() != 0);
        if (nm->hwndFrom != vs->tree) break;
        if (nm->code == NM_CUSTOMDRAW)
        {
            NMTVCUSTOMDRAW *cd = (NMTVCUSTOMDRAW *)nm;

            if (cd->nmcd.dwDrawStage == CDDS_PREPAINT)
            {
                SetWindowLongPtrW(dlg, DWLP_MSGRESULT, CDRF_NOTIFYITEMDRAW);
                return TRUE;
            }
            if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT)
            {
                int idx = (int)cd->nmcd.lItemlParam;
                if (idx >= 0 && (unsigned int)idx < vs->count &&
                    vs->items[idx].grayed && !(cd->nmcd.uItemState & CDIS_SELECTED))
                {
                    cd->clrText = GetSysColor(COLOR_GRAYTEXT);
                }
                SetWindowLongPtrW(dlg, DWLP_MSGRESULT, CDRF_DODEFAULT);
                return TRUE;
            }
        }
        else if (nm->code == NM_CLICK)
        {
            TVHITTESTINFO hit;
            DWORD pos = GetMessagePos();

            memset(&hit, 0, sizeof(hit));
            hit.pt.x = (short)LOWORD(pos);
            hit.pt.y = (short)HIWORD(pos);
            ScreenToClient(vs->tree, &hit.pt);
            SendMessageW(vs->tree, TVM_HITTEST, 0, (LPARAM)&hit);
            if (hit.hItem && (hit.flags & (TVHT_ONITEMSTATEICON | TVHT_ONITEMLABEL | TVHT_ONITEMICON)))
            {
                SendMessageW(vs->tree, TVM_SELECTITEM, TVGN_CARET, (LPARAM)hit.hItem);
                if (view_toggle_item(vs, hit.hItem))
                    SendMessageW(GetParent(dlg), PSM_CHANGED, (WPARAM)dlg, 0);
            }
        }
        else if (nm->code == TVN_KEYDOWN && ((NMTVKEYDOWN *)nm)->wVKey == VK_SPACE)
        {
            HTREEITEM sel = (HTREEITEM)SendMessageW(vs->tree, TVM_GETNEXTITEM, TVGN_CARET, 0);
            if (view_toggle_item(vs, sel))
                SendMessageW(GetParent(dlg), PSM_CHANGED, (WPARAM)dlg, 0);
            SetWindowLongPtrW(dlg, DWLP_MSGRESULT, 1);
            return TRUE;
        }
        break;
    }
    case WM_DESTROY:
        if (vs)
        {
            if (vs->images) ImageList_Destroy(vs->images);
            free(vs->items);
            free(vs);
            SetWindowLongPtrW(dlg, DWLP_USER, 0);
        }
        break;
    }
    return FALSE;
}

/* ----------------------------------------------------------------------
 * File Types tab
 * ---------------------------------------------------------------------- */

struct filetype_entry
{
    WCHAR ext[64];
    WCHAR type_name[128];
    WCHAR app_name[128];
    int icon_index;
};

struct filetypes_state
{
    HWND list;
    HIMAGELIST images;
    int sort_column;
    struct filetype_entry *entries;
    unsigned int count;
    unsigned int cap;
    WCHAR none_text[32];
    WCHAR details_fmt[64];
    BOOL restricted;
};

static void query_filetype_info(struct filetypes_state *ft, struct filetype_entry *e)
{
    DWORD size;
    SHFILEINFOW sfi;
    WCHAR dummy[96];

    size = ARRAY_SIZE(e->type_name);
    if (FAILED(AssocQueryStringW(ASSOCF_NOTRUNCATE, ASSOCSTR_FRIENDLYDOCNAME, e->ext, NULL, e->type_name, &size)) ||
        !e->type_name[0])
    {
        WCHAR upper[ARRAY_SIZE(e->ext)];

        lstrcpyW(upper, e->ext[0] == '.' ? e->ext + 1 : e->ext);
        swprintf(e->type_name, ARRAY_SIZE(e->type_name), L"%s File", CharUpperW(upper));
    }

    size = ARRAY_SIZE(e->app_name);
    if (FAILED(AssocQueryStringW(ASSOCF_NOTRUNCATE, ASSOCSTR_FRIENDLYAPPNAME, e->ext, NULL, e->app_name, &size)) ||
        !e->app_name[0])
    {
        size = ARRAY_SIZE(e->app_name);
        if (FAILED(AssocQueryStringW(ASSOCF_NOTRUNCATE, ASSOCSTR_EXECUTABLE, e->ext, NULL, e->app_name, &size)) ||
            !e->app_name[0])
            lstrcpynW(e->app_name, ft->none_text, ARRAY_SIZE(e->app_name));
        else
            lstrcpynW(e->app_name, PathFindFileNameW(e->app_name), ARRAY_SIZE(e->app_name));
    }

    swprintf(dummy, ARRAY_SIZE(dummy), L"file%s", e->ext);
    memset(&sfi, 0, sizeof(sfi));
    e->icon_index = -1;
    if (SHGetFileInfoW(dummy, FILE_ATTRIBUTE_NORMAL, &sfi, sizeof(sfi),
                       SHGFI_USEFILEATTRIBUTES | SHGFI_ICON | SHGFI_SMALLICON) && sfi.hIcon)
    {
        e->icon_index = ImageList_AddIcon(ft->images, sfi.hIcon);
        DestroyIcon(sfi.hIcon);
    }
}

static int CALLBACK compare_filetype_items(LPARAM l1, LPARAM l2, LPARAM param)
{
    const struct filetypes_state *ft = (const struct filetypes_state *)param;

    int ret = 0;

    if (l1 < 0 || l2 < 0 || (unsigned int)l1 >= ft->count || (unsigned int)l2 >= ft->count) return 0;
    if (ft->sort_column == 1) ret = lstrcmpiW(ft->entries[l1].type_name, ft->entries[l2].type_name);
    return ret ? ret : wcsicmp(ft->entries[l1].ext, ft->entries[l2].ext);
}

/* EditFlags of the type: FTA_Exclude, not for this list */
static BOOL is_excluded_type(const WCHAR *ext)
{
    WCHAR class[256];
    DWORD flags = 0, size = sizeof(class);

    if (RegGetValueW(HKEY_CLASSES_ROOT, ext, NULL, RRF_RT_REG_SZ, NULL, class, &size) || !class[0]) lstrcpynW(class, ext, ARRAY_SIZE(class));
    size = sizeof(flags);
    if (RegGetValueW(HKEY_CLASSES_ROOT, class, L"EditFlags", RRF_RT_REG_DWORD | RRF_RT_REG_BINARY, NULL, &flags, &size)) return FALSE;
    return flags & 1;
}

static void filetypes_populate(struct filetypes_state *ft)
{
    WCHAR key_name[64];
    DWORD idx = 0, name_len;
    LSTATUS err;

    SendMessageW(ft->list, LVM_DELETEALLITEMS, 0, 0);
    ImageList_RemoveAll(ft->images);
    ft->count = 0;

    for (;;)
    {
        struct filetype_entry *e, *tmp;
        WCHAR upper[ARRAY_SIZE(key_name)];
        LVITEMW lvi;
        int row;

        name_len = ARRAY_SIZE(key_name);
        err = RegEnumKeyExW(HKEY_CLASSES_ROOT, idx++, key_name, &name_len, NULL, NULL, NULL, NULL);
        if (err == ERROR_MORE_DATA) continue;  /* a long name is a class, not an extension */
        if (err) break;
        if (key_name[0] != '.' || !key_name[1] || is_excluded_type(key_name))
            continue;

        if (ft->count >= ft->cap)
        {
            unsigned int new_cap = ft->cap ? ft->cap * 2 : 64;
            if (!(tmp = realloc(ft->entries, new_cap * sizeof(*tmp)))) break;
            ft->entries = tmp;
            ft->cap = new_cap;
        }
        e = &ft->entries[ft->count];
        memset(e, 0, sizeof(*e));
        lstrcpynW(e->ext, key_name, ARRAY_SIZE(e->ext));
        query_filetype_info(ft, e);

        memset(&lvi, 0, sizeof(lvi));
        lvi.mask = LVIF_TEXT | LVIF_PARAM | (e->icon_index >= 0 ? LVIF_IMAGE : 0);
        lvi.iItem = (int)ft->count;
        lvi.iImage = e->icon_index;
        lstrcpyW(upper, e->ext + 1);
        lvi.pszText = CharUpperW(upper);
        lvi.lParam = (LPARAM)ft->count;
        row = (int)SendMessageW(ft->list, LVM_INSERTITEMW, 0, (LPARAM)&lvi);
        if (row >= 0)
        {
            memset(&lvi, 0, sizeof(lvi));
            lvi.iSubItem = 1;
            lvi.pszText = e->type_name;
            SendMessageW(ft->list, LVM_SETITEMTEXTW, row, (LPARAM)&lvi);
        }
        ft->count++;
    }

    SendMessageW(ft->list, LVM_SORTITEMS, (WPARAM)ft, (LPARAM)compare_filetype_items);
}

static struct filetype_entry *filetypes_selected(struct filetypes_state *ft)
{
    int sel = (int)SendMessageW(ft->list, LVM_GETNEXTITEM, -1, LVNI_SELECTED);
    LVITEMW lvi;

    if (sel < 0) return NULL;
    memset(&lvi, 0, sizeof(lvi));
    lvi.mask = LVIF_PARAM;
    lvi.iItem = sel;
    if (!SendMessageW(ft->list, LVM_GETITEMW, 0, (LPARAM)&lvi)) return NULL;
    if (lvi.lParam < 0 || (unsigned int)lvi.lParam >= ft->count) return NULL;
    return &ft->entries[lvi.lParam];
}

static void filetypes_update_details(HWND dlg, struct filetypes_state *ft)
{
    struct filetype_entry *e = filetypes_selected(ft);
    WCHAR title[128], upper[64];
    HICON icon = NULL;

    if (!e)
    {
        SetDlgItemTextW(dlg, IDC_FOPT_FT_GROUP, L"Details");
        SetDlgItemTextW(dlg, IDC_FOPT_FT_APPNAME, L"");
        icon = (HICON)SendDlgItemMessageW(dlg, IDC_FOPT_FT_ICON, STM_SETIMAGE, IMAGE_ICON, 0);
        if (icon) DestroyIcon(icon);
        EnableWindow(GetDlgItem(dlg, IDC_FOPT_FT_CHANGE), FALSE);
        return;
    }

    lstrcpynW(upper, e->ext[0] == '.' ? e->ext + 1 : e->ext, ARRAY_SIZE(upper));
    CharUpperW(upper);
    swprintf(title, ARRAY_SIZE(title), ft->details_fmt, upper);
    SetDlgItemTextW(dlg, IDC_FOPT_FT_GROUP, title);
    SetDlgItemTextW(dlg, IDC_FOPT_FT_APPNAME, e->app_name);
    if (e->icon_index >= 0)
        icon = ImageList_GetIcon(ft->images, e->icon_index, ILD_NORMAL);
    icon = (HICON)SendDlgItemMessageW(dlg, IDC_FOPT_FT_ICON, STM_SETIMAGE, IMAGE_ICON, (LPARAM)icon);
    if (icon) DestroyIcon(icon);
    EnableWindow(GetDlgItem(dlg, IDC_FOPT_FT_CHANGE), !ft->restricted);
}

static INT_PTR CALLBACK folder_options_filetypes_proc(HWND dlg, UINT msg, WPARAM wparam, LPARAM lparam)
{
    struct filetypes_state *ft = (struct filetypes_state *)GetWindowLongPtrW(dlg, DWLP_USER);

    switch (msg)
    {
    case WM_INITDIALOG:
    {
        LVCOLUMNW col;
        WCHAR col_text[64];

        ft = calloc(1, sizeof(*ft));
        SetWindowLongPtrW(dlg, DWLP_USER, (LONG_PTR)ft);
        ft->list = GetDlgItem(dlg, IDC_FOPT_FT_LIST);
        ft->images = ImageList_Create(GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON),
                                      ILC_COLOR32 | ILC_MASK, 32, 32);
        ft->restricted = SHRestricted(REST_NOFILEASSOCIATE) != 0;
        if (!LoadStringW(shell32_hInstance, IDS_FOLDER_OPTIONS_NONE, ft->none_text, ARRAY_SIZE(ft->none_text)))
            lstrcpyW(ft->none_text, L"(NONE)");
        if (!LoadStringW(shell32_hInstance, IDS_FILETYPES_DETAILS_FMT, ft->details_fmt, ARRAY_SIZE(ft->details_fmt)))
            lstrcpyW(ft->details_fmt, L"Details for '%s' extension");

        SendMessageW(ft->list, LVM_SETEXTENDEDLISTVIEWSTYLE, LVS_EX_FULLROWSELECT, LVS_EX_FULLROWSELECT);
        SendMessageW(ft->list, LVM_SETIMAGELIST, LVSIL_SMALL, (LPARAM)ft->images);

        memset(&col, 0, sizeof(col));
        col.mask = LVCF_TEXT | LVCF_WIDTH;
        col.cx = 80;
        if (!LoadStringW(shell32_hInstance, IDS_FILETYPES_EXTENSIONS, col_text, ARRAY_SIZE(col_text)))
            lstrcpyW(col_text, L"Extensions");
        col.pszText = col_text;
        SendMessageW(ft->list, LVM_INSERTCOLUMNW, 0, (LPARAM)&col);

        col.cx = 260;
        if (!LoadStringW(shell32_hInstance, IDS_FILETYPES_TYPES, col_text, ARRAY_SIZE(col_text)))
            lstrcpyW(col_text, L"File Types");
        col.pszText = col_text;
        SendMessageW(ft->list, LVM_INSERTCOLUMNW, 1, (LPARAM)&col);

        /* New, Delete and Advanced file-type editing dialogs are not implemented yet */
        EnableWindow(GetDlgItem(dlg, IDC_FOPT_FT_NEW), FALSE);
        EnableWindow(GetDlgItem(dlg, IDC_FOPT_FT_DELETE), FALSE);
        EnableWindow(GetDlgItem(dlg, IDC_FOPT_FT_ADVANCED), FALSE);

        filetypes_populate(ft);
        filetypes_update_details(dlg, ft);
        return TRUE;
    }
    case WM_COMMAND:
        if (ft && LOWORD(wparam) == IDC_FOPT_FT_CHANGE && HIWORD(wparam) == BN_CLICKED && !ft->restricted)
        {
            struct filetype_entry *e = filetypes_selected(ft);
            if (e)
            {
                WCHAR dummy[96];
                OPENASINFO info;

                swprintf(dummy, ARRAY_SIZE(dummy), L"file%s", e->ext);
                info.pcszFile = dummy;
                info.pcszClass = NULL;
                info.oaifInFlags = OAIF_ALLOW_REGISTRATION | OAIF_FORCE_REGISTRATION | OAIF_REGISTER_EXT;
                if (SUCCEEDED(SHOpenWithDialog(dlg, &info)))
                {
                    query_filetype_info(ft, e);
                    filetypes_update_details(dlg, ft);
                    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_FLUSHNOWAIT, NULL, NULL);
                }
            }
        }
        break;
    case WM_NOTIFY:
        if (ft && ((NMHDR *)lparam)->hwndFrom == ft->list && ((NMHDR *)lparam)->code == LVN_ITEMCHANGED)
            filetypes_update_details(dlg, ft);
        if (ft && ((NMHDR *)lparam)->hwndFrom == ft->list && ((NMHDR *)lparam)->code == LVN_COLUMNCLICK)
        {
            ft->sort_column = ((NMLISTVIEW *)lparam)->iSubItem;
            SendMessageW(ft->list, LVM_SORTITEMS, (WPARAM)ft, (LPARAM)compare_filetype_items);
        }
        break;
    case WM_DESTROY:
        if (ft)
        {
            HICON old = (HICON)SendDlgItemMessageW(dlg, IDC_FOPT_FT_ICON, STM_SETIMAGE, IMAGE_ICON, 0);
            if (old) DestroyIcon(old);
            if (ft->images) ImageList_Destroy(ft->images);
            free(ft->entries);
            free(ft);
            SetWindowLongPtrW(dlg, DWLP_USER, 0);
        }
        break;
    }
    return FALSE;
}

/* ----------------------------------------------------------------------
 * Folder Options property sheet entry points
 * ---------------------------------------------------------------------- */

static HWND options_caller;   /* the folder window the dialog was opened from, for our stub window */

static int CALLBACK folder_options_sheet_cb(HWND dlg, UINT msg, LPARAM lparam)
{
    if (msg == PSCB_INITIALIZED)
    {
        HICON icon = LoadIconW(shell32_hInstance, MAKEINTRESOURCEW(IDI_SHELL_DEFAULT_FOLDER));
        if (icon) SendMessageW(dlg, WM_SETICON, ICON_BIG, (LPARAM)icon);
    }
    return 0;
}

static DWORD CALLBACK folder_options_thread(LPVOID param)
{
    WNDCLASSEXW wc;
    HWND stub;
    PROPSHEETPAGEW psp[3];
    HPROPSHEETPAGE pages[3];
    PROPSHEETHEADERW psh;
    UINT n = 0;

    if (SHRestricted(REST_NOFOLDEROPTIONS))
    {
        show_restricted_msg(NULL);
        return 0;
    }

    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = shell32_hInstance;
    wc.lpszClassName = GLOBAL_FOLDER_OPTIONS_CLASS;
    RegisterClassExW(&wc);

    stub = CreateWindowExW(WS_EX_WINDOWEDGE | WS_EX_TOOLWINDOW, GLOBAL_FOLDER_OPTIONS_CLASS, NULL,
                           WS_DISABLED | WS_CLIPSIBLINGS | WS_CAPTION,
                           0, 0, 0, 0, NULL, NULL, shell32_hInstance, NULL);
    if (!stub) return 0;
    SetPropW(stub, caller_propW, options_caller);

    memset(psp, 0, sizeof(psp));
    psp[0].dwSize = sizeof(psp[0]);
    psp[0].hInstance = shell32_hInstance;
    psp[0].pszTemplate = MAKEINTRESOURCEW(IDD_FOLDER_OPTIONS_GENERAL);
    psp[0].pfnDlgProc = folder_options_general_proc;
    if ((pages[n] = CreatePropertySheetPageW(&psp[0]))) n++;

    psp[1].dwSize = sizeof(psp[1]);
    psp[1].hInstance = shell32_hInstance;
    psp[1].pszTemplate = MAKEINTRESOURCEW(IDD_FOLDER_OPTIONS_VIEW);
    psp[1].pfnDlgProc = folder_options_view_proc;
    if ((pages[n] = CreatePropertySheetPageW(&psp[1]))) n++;

    psp[2].dwSize = sizeof(psp[2]);
    psp[2].hInstance = shell32_hInstance;
    psp[2].pszTemplate = MAKEINTRESOURCEW(IDD_FOLDER_OPTIONS_FILETYPES);
    psp[2].pfnDlgProc = folder_options_filetypes_proc;
    if ((pages[n] = CreatePropertySheetPageW(&psp[2]))) n++;

    memset(&psh, 0, sizeof(psh));
    psh.dwSize = sizeof(psh);
    psh.dwFlags = PSH_NOCONTEXTHELP | PSH_USEICONID | PSH_USECALLBACK;
    psh.hwndParent = stub;
    psh.hInstance = shell32_hInstance;
    psh.pszIcon = MAKEINTRESOURCEW(IDI_SHELL_DEFAULT_FOLDER);
    psh.pszCaption = MAKEINTRESOURCEW(IDS_FOLDER_OPTIONS);
    psh.nPages = n;
    psh.phpage = pages;
    psh.nStartPage = PtrToUlong(param);
    if (psh.nStartPage >= n) psh.nStartPage = 0;
    psh.pfnCallback = folder_options_sheet_cb;

    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    PropertySheetW(&psh);
    CoUninitialize();
    DestroyWindow(stub);
    return 0;
}

void show_folder_options_dialog(UINT page, BOOL async)
{
    HWND existing;

    if (SHRestricted(REST_NOFOLDEROPTIONS))
    {
        show_restricted_msg(NULL);
        return;
    }

    existing = FindWindowW(GLOBAL_FOLDER_OPTIONS_CLASS, NULL);
    if (existing)
    {
        HWND popup = GetLastActivePopup(existing);

        SetPropW(existing, caller_propW, options_caller);
        if (existing == GetParent(popup))
            PostMessageW(popup, PSM_SETCURSEL, page, 0);
        SetForegroundWindow(popup);
        return;
    }

    if (async)
    {
        HANDLE thread = CreateThread(NULL, 0, folder_options_thread, UlongToPtr(page), 0, NULL);
        if (thread) CloseHandle(thread);
    }
    else
    {
        folder_options_thread(UlongToPtr(page));
    }
}

static void recycle_bin_sheet(void);

/* our own number, for show_recycle_bin_properties */
#define OPTIONS_RECYCLE_BIN 1000

/* CMD: the number of the page, and from a folder window its handle */
static void options_rundll_common(const WCHAR *cmd)
{
    int option = cmd ? StrToIntW(cmd) : 0;

    while (cmd && *cmd == ' ') cmd++;
    if (cmd && (cmd = wcschr(cmd, ' '))) options_caller = UlongToHandle(wcstoul(cmd, NULL, 10));
    switch (option)
    {
    case 0:
        show_folder_options_dialog(PAGE_GENERAL, FALSE);
        break;
    case 2:
        show_folder_options_dialog(PAGE_VIEW, FALSE);
        break;
    case 7:
        show_folder_options_dialog(PAGE_FILETYPES, FALSE);
        break;
    case OPTIONS_RECYCLE_BIN:
        recycle_bin_sheet();
        break;
    default:
        FIXME("unrecognized Options_RunDLL id %d\n", option);
        break;
    }
}

/*************************************************************************
 * Options_RunDLL  [SHELL32.@]
 */
void WINAPI Options_RunDLL(HWND hwnd, HINSTANCE hinst, LPCSTR cmd, DWORD cmdshow)
{
    WCHAR buffer[64] = {0};

    if (cmd) MultiByteToWideChar(CP_ACP, 0, cmd, -1, buffer, ARRAY_SIZE(buffer) - 1);
    options_rundll_common(buffer);
}

/*************************************************************************
 * Options_RunDLLA  [SHELL32.@]
 */
void WINAPI Options_RunDLLA(HWND hwnd, HINSTANCE hinst, LPCSTR cmd, DWORD cmdshow)
{
    WCHAR buffer[64] = {0};

    if (cmd) MultiByteToWideChar(CP_ACP, 0, cmd, -1, buffer, ARRAY_SIZE(buffer) - 1);
    options_rundll_common(buffer);
}

/*************************************************************************
 * Options_RunDLLW  [SHELL32.@]
 */
void WINAPI Options_RunDLLW(HWND hwnd, HINSTANCE hinst, LPCWSTR cmd, DWORD cmdshow)
{
    options_rundll_common(cmd);
}

/* ----------------------------------------------------------------------
 * Recycle Bin Properties (global page)
 * ---------------------------------------------------------------------- */

static INT_PTR CALLBACK recycle_bin_props_proc(HWND dlg, UINT msg, WPARAM wparam, LPARAM lparam)
{
    switch (msg)
    {
    case WM_INITDIALOG:
    {
        SHELLSTATE ss;
        SHQUERYRBINFO info;
        DWORD nuke = 0;
        WCHAR size_buf[64], fmt[128], text[192];

        read_reg_dword(HKEY_CURRENT_USER, bitbucket_keyW, L"NukeOnDelete", &nuke);
        memset(&ss, 0, sizeof(ss));
        SHGetSetSettings(&ss, SSF_NOCONFIRMRECYCLE, FALSE);

        /* The freedesktop trash engine (recyclebin.c) has no size limit enforcement */
        CheckRadioButton(dlg, IDC_RBPROP_CUSTOM, IDC_RBPROP_NUKE,
                         nuke ? IDC_RBPROP_NUKE : IDC_RBPROP_CUSTOM);
        EnableWindow(GetDlgItem(dlg, IDC_RBPROP_CUSTOM), TRUE);
        EnableWindow(GetDlgItem(dlg, IDC_RBPROP_MAXSIZE), FALSE);
        EnableWindow(GetDlgItem(dlg, IDC_RBPROP_MAXSIZE_LABEL), FALSE);
        CheckDlgButton(dlg, IDC_RBPROP_CONFIRM, ss.fNoConfirmRecycle ? BST_UNCHECKED : BST_CHECKED);

        memset(&info, 0, sizeof(info));
        info.cbSize = sizeof(info);
        if (SUCCEEDED(SHQueryRecycleBinW(NULL, &info)) &&
            StrFormatByteSizeW(info.i64Size, size_buf, ARRAY_SIZE(size_buf)))
        {
            if (!LoadStringW(shell32_hInstance, IDS_RECYCLE_BIN_USAGE_FMT, fmt, ARRAY_SIZE(fmt)))
                lstrcpyW(fmt, L"Currently using %s in %u item(s).");
            swprintf(text, ARRAY_SIZE(text), fmt, size_buf, (unsigned int)info.i64NumItems);
            SetDlgItemTextW(dlg, IDC_RBPROP_USAGE, text);
        }
        return TRUE;
    }
    case WM_COMMAND:
        if (HIWORD(wparam) == BN_CLICKED &&
            (LOWORD(wparam) == IDC_RBPROP_CUSTOM ||
             LOWORD(wparam) == IDC_RBPROP_NUKE ||
             LOWORD(wparam) == IDC_RBPROP_CONFIRM))
        {
            SendMessageW(GetParent(dlg), PSM_CHANGED, (WPARAM)dlg, 0);
        }
        break;
    case WM_NOTIFY:
        if (((NMHDR *)lparam)->code == PSN_APPLY)
        {
            SHELLSTATE ss;
            DWORD nuke = IsDlgButtonChecked(dlg, IDC_RBPROP_NUKE) == BST_CHECKED ? 1 : 0;

            write_reg_dword(HKEY_CURRENT_USER, bitbucket_keyW, L"NukeOnDelete", nuke);
            memset(&ss, 0, sizeof(ss));
            ss.fNoConfirmRecycle = IsDlgButtonChecked(dlg, IDC_RBPROP_CONFIRM) == BST_UNCHECKED ? 1 : 0;
            SHGetSetSettings(&ss, SSF_NOCONFIRMRECYCLE, TRUE);
            SetWindowLongPtrW(dlg, DWLP_MSGRESULT, PSNRET_NOERROR);
            return TRUE;
        }
        break;
    }
    return FALSE;
}

static void recycle_bin_sheet(void)
{
    static const WCHAR stub_class[] = L"WexRecycleBinProperties";
    WNDCLASSW wc = { .lpfnWndProc = DefWindowProcW, .hInstance = shell32_hInstance, .lpszClassName = stub_class };
    PROPSHEETPAGEW psp = { sizeof(psp) };
    PROPSHEETHEADERW psh = { sizeof(psh) };
    HPROPSHEETPAGE page;
    HWND stub;

    if ((stub = FindWindowW(stub_class, NULL)))
    {
        SetForegroundWindow(GetLastActivePopup(stub));
        return;
    }
    RegisterClassW(&wc);
    if (!(stub = CreateWindowExW(WS_EX_TOOLWINDOW, stub_class, NULL, WS_DISABLED | WS_CLIPSIBLINGS | WS_CAPTION,
                                 0, 0, 0, 0, NULL, NULL, shell32_hInstance, NULL))) return;

    psp.hInstance = shell32_hInstance;
    psp.pszTemplate = MAKEINTRESOURCEW(IDD_RECYCLE_BIN_PROPERTIES);
    psp.pfnDlgProc = recycle_bin_props_proc;
    if ((page = CreatePropertySheetPageW(&psp)))
    {
        psh.dwFlags = PSH_NOCONTEXTHELP | PSH_USEICONID;
        psh.hwndParent = stub;
        psh.hInstance = shell32_hInstance;
        psh.pszIcon = MAKEINTRESOURCEW(IDI_SHELL_EMPTY_RECYCLE_BIN);
        psh.pszCaption = MAKEINTRESOURCEW(IDS_RECYCLE_BIN_PROPERTIES);
        psh.nPages = 1;
        psh.phpage = &page;
        CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
        PropertySheetW(&psh);
        CoUninitialize();
    }
    DestroyWindow(stub);
}

/* in a process of its own: the caller is the desktop, which stays usable, or a folder window, whose process ends when it is closed */
void show_recycle_bin_properties(HWND hwnd)
{
    WCHAR param[64];

    swprintf(param, ARRAY_SIZE(param), L"shell32.dll,Options_RunDLL %u", OPTIONS_RECYCLE_BIN);
    ShellExecuteW(hwnd, L"open", L"rundll32.exe", param, NULL, SW_SHOWNORMAL);
}

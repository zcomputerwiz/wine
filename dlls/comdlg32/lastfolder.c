/*
 * What the file dialogs remember: the folder in which they were left, their size and place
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
#include <stdio.h>
#include <wchar.h>

#define COBJMACROS
#include "windef.h"
#include "winbase.h"
#include "winuser.h"
#include "wingdi.h"
#include "winreg.h"
#include "shlwapi.h"

#include "commdlg.h"
#include "cdlg.h"

/*
 * One folder, and one size and place, for each program, by the name of its file, whatever kind of dialog it was; or one for a
 * client GUID, which all programs share (measured on Windows 10 19045). GetOpenFileName belongs to them, except for a dialog
 * with a hook or a template, which has a memory of its own (filedlg.c). Both keys have a list like the one of the file history:
 * a value has the name with its end and then the data, the most recent is the first in MRUListEx.
 *
 * The data of a folder is its item id list and, for one of the file system, the path with its end behind it. The path is what
 * counts then: every program of the user can write here, and an id list can name any class, which an elevated program must not
 * make an object of.
 */
#define DIALOG_MRU_MAX 50
#define DIALOG_KEY L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\ComDlg32\\"

static const WCHAR last_folder_key[] = DIALOG_KEY L"LastVisitedPidlMRU";
static const WCHAR last_rect_key[] = DIALOG_KEY L"CIDSizeMRU";

static BOOL get_client_name(const GUID *client, WCHAR *name)
{
    WCHAR path[MAX_PATH];
    DWORD len;

    if (!IsEqualGUID(client, &GUID_NULL)) return !!StringFromGUID2(client, name, MAX_PATH);
    len = GetModuleFileNameW(NULL, path, ARRAY_SIZE(path));
    if (!len || len == ARRAY_SIZE(path)) return FALSE;
    lstrcpyW(name, PathFindFileNameW(path));
    return TRUE;
}

/* the data of a value if it is the one of this name; to be freed */
static BYTE *read_value(HKEY key, DWORD index, const WCHAR *name, DWORD *data_size)
{
    DWORD type, size, name_size = (lstrlenW(name) + 1) * sizeof(WCHAR);
    BYTE *data, *ret = NULL;
    WCHAR value[11];

    swprintf(value, ARRAY_SIZE(value), L"%lu", index);
    if (RegQueryValueExW(key, value, NULL, &type, NULL, &size) || type != REG_BINARY || size <= name_size) return NULL;
    if (!(data = malloc(size))) return NULL;
    if (!RegQueryValueExW(key, value, NULL, &type, data, &size) && size > name_size &&
        !((WCHAR *)data)[name_size / sizeof(WCHAR) - 1] && !wcsicmp((WCHAR *)data, name) &&
        (ret = malloc(size - name_size)))
    {
        *data_size = size - name_size;
        memcpy(ret, data + name_size, *data_size);
    }
    free(data);
    return ret;
}

static BYTE *load_data(const WCHAR *path, const GUID *client, DWORD *size)
{
    DWORD list[DIALOG_MRU_MAX], count, i;
    WCHAR name[MAX_PATH];
    BYTE *data = NULL;
    HKEY key;

    if (!get_client_name(client, name)) return NULL;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, path, 0, KEY_READ, &key)) return NULL;
    count = mru_get_list(key, list, ARRAY_SIZE(list));
    for (i = 0; i < count && !data; i++) data = read_value(key, list[i], name, size);
    RegCloseKey(key);
    return data;
}

static void save_data(const WCHAR *path, const GUID *client, const void *data, DWORD data_size)
{
    DWORD list[DIALOG_MRU_MAX + 1], count, pos, name_size, size;
    WCHAR name[MAX_PATH];
    BYTE *value, *known;
    HKEY key;

    if (!get_client_name(client, name)) return;
    name_size = (lstrlenW(name) + 1) * sizeof(WCHAR);
    if (!(value = malloc(name_size + data_size))) return;
    memcpy(value, name, name_size);
    memcpy(value + name_size, data, data_size);
    if (!RegCreateKeyExW(HKEY_CURRENT_USER, path, 0, NULL, 0, KEY_READ | KEY_WRITE, NULL, &key, NULL))
    {
        count = mru_get_list(key, list, DIALOG_MRU_MAX);
        for (pos = 0; pos < count; pos++)
        {
            if (!(known = read_value(key, list[pos], name, &size))) continue;
            free(known);
            break;
        }
        mru_set_first(key, list, count, pos, DIALOG_MRU_MAX, value, name_size + data_size);
        RegCloseKey(key);
    }
    free(value);
}

/* the size of the item id list at the start of the data, 0 when there is none */
static DWORD get_id_list_size(const BYTE *data, DWORD size)
{
    DWORD pos = 0;
    USHORT len;

    while (size - pos >= sizeof(len))
    {
        memcpy(&len, data + pos, sizeof(len));
        if (!len) return pos + sizeof(len);
        if (len < sizeof(len) || len > size - pos) return 0;
        pos += len;
    }
    return 0;
}

static BOOL is_elevated(void)
{
    TOKEN_ELEVATION elevation;
    DWORD size;
    HANDLE token;
    BOOL ret;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return TRUE;
    ret = !GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &size) || elevation.TokenIsElevated;
    CloseHandle(token);
    return ret;
}

/* C:\folder or \\server\share, no ::{class} and no shell:name */
static BOOL is_file_system_path(const WCHAR *path)
{
    if (path[0] == '\\' && path[1] == '\\') return TRUE;
    return ((path[0] >= 'A' && path[0] <= 'Z') || (path[0] >= 'a' && path[0] <= 'z')) && path[1] == ':' && path[2] == '\\';
}

/* the folder for the next dialog, or NULL: one that is not there any more does not count */
IShellItem *last_folder_load(const GUID *client)
{
    IShellItem *item = NULL;
    WCHAR path[MAX_PATH];
    DWORD size, id_size;
    BYTE *data;

    if (!(data = load_data(last_folder_key, client, &size))) return NULL;
    if ((id_size = get_id_list_size(data, size)))
    {
        size -= id_size;
        if (size)
        {
            if (size <= sizeof(path) && !(size % sizeof(WCHAR)))
            {
                memcpy(path, data + id_size, size);
                if (!path[size / sizeof(WCHAR) - 1] && is_file_system_path(path) && PathIsDirectoryW(path) &&
                    FAILED(SHCreateItemFromParsingName(path, NULL, &IID_IShellItem, (void **)&item)))
                    item = NULL;
            }
        }
        /* a folder without a path, like My Computer */
        else if (!is_elevated() && FAILED(SHCreateItemFromIDList((const ITEMIDLIST *)data, &IID_IShellItem, (void **)&item)))
            item = NULL;
    }
    free(data);
    return item;
}

static BOOL is_temporary(const WCHAR *path)
{
    WCHAR temp[MAX_PATH], folder[MAX_PATH];
    DWORD len = GetTempPathW(ARRAY_SIZE(temp), temp);

    if (!len || len >= ARRAY_SIZE(temp)) return FALSE;
    /* either can have short names */
    len = GetLongPathNameW(temp, temp, ARRAY_SIZE(temp));
    if (!len || len >= ARRAY_SIZE(temp)) return FALSE;
    len = GetLongPathNameW(path, folder, ARRAY_SIZE(folder));
    if (!len || len >= ARRAY_SIZE(folder)) return FALSE;
    PathRemoveBackslashW(temp);
    return PathIsPrefixW(temp, folder);
}

/* a folder in the one for temporary files is not remembered, the last one stays (Windows 10 19045) */
void last_folder_save(const GUID *client, IShellItem *folder)
{
    DWORD id_size, path_size = 0;
    ITEMIDLIST *pidl = NULL;
    WCHAR *path;
    BYTE *data;

    /* by the path when there is one: the result of a dialog can be a simple item, which says that it is a file */
    if (SUCCEEDED(IShellItem_GetDisplayName(folder, SIGDN_FILESYSPATH, &path)))
    {
        if (is_temporary(path) || FAILED(SHParseDisplayName(path, NULL, &pidl, 0, NULL)))
        {
            CoTaskMemFree(path);
            return;
        }
        path_size = (lstrlenW(path) + 1) * sizeof(WCHAR);
    }
    else
    {
        path = NULL;
        if (FAILED(SHGetIDListFromObject((IUnknown *)folder, &pidl))) return;
    }
    id_size = ILGetSize(pidl);
    if ((data = malloc(id_size + path_size)))
    {
        memcpy(data, pidl, id_size);
        if (path_size) memcpy(data + id_size, path, path_size);
        save_data(last_folder_key, client, data, id_size + path_size);
        free(data);
    }
    CoTaskMemFree(path);
    ILFree(pidl);
}

void last_folder_clear(const GUID *client)
{
    DWORD list[DIALOG_MRU_MAX + 1], count, i, size, left = 0;
    WCHAR name[MAX_PATH], value[11];
    BYTE *data;
    HKEY key;

    if (!get_client_name(client, name)) return;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, last_folder_key, 0, KEY_READ | KEY_WRITE, &key)) return;
    count = mru_get_list(key, list, DIALOG_MRU_MAX);
    for (i = 0; i < count; i++)
    {
        if ((data = read_value(key, list[i], name, &size)))
        {
            free(data);
            swprintf(value, ARRAY_SIZE(value), L"%lu", list[i]);
            RegDeleteValueW(key, value);
        }
        else list[left++] = list[i];
    }
    list[left] = ~0u;
    if (left < count) RegSetValueExW(key, L"MRUListEx", 0, REG_BINARY, (const BYTE *)list, (left + 1) * sizeof(DWORD));
    RegCloseKey(key);
}

/* for GetOpenFileName, which works with paths */
BOOL last_folder_load_path(WCHAR path[MAX_PATH])
{
    IShellItem *item = last_folder_load(&GUID_NULL);
    WCHAR *str;
    BOOL ret = FALSE;

    if (!item) return FALSE;
    if (SUCCEEDED(IShellItem_GetDisplayName(item, SIGDN_FILESYSPATH, &str)))
    {
        if ((ret = lstrlenW(str) < MAX_PATH)) lstrcpyW(path, str);
        CoTaskMemFree(str);
    }
    IShellItem_Release(item);
    return ret;
}

void last_folder_save_path(const WCHAR *filename)
{
    WCHAR path[MAX_PATH];
    IShellItem *item;

    lstrcpynW(path, filename, ARRAY_SIZE(path));
    if (!PathRemoveFileSpecW(path)) return;
    if (FAILED(SHCreateItemFromParsingName(path, NULL, &IID_IShellItem, (void **)&item))) return;
    last_folder_save(&GUID_NULL, item);
    IShellItem_Release(item);
}

static BOOL in_window_range(LONG value)
{
    return value >= -32768 && value <= 32767;
}

/* Gives a new dialog the size of the last one, and without an owner also its place; one with an owner stays where the owner is.
 * It is moved to where a monitor is now. */
void last_rect_apply(const GUID *client, HWND hwnd)
{
    MONITORINFO info = { sizeof(info) };
    RECT last, place, *rect = &last;
    DWORD size;
    BYTE *data;
    int cx, cy;

    if (!(data = load_data(last_rect_key, client, &size))) return;
    if (size == sizeof(*rect)) memcpy(rect, data, sizeof(*rect));
    free(data);
    if (size != sizeof(*rect) || !in_window_range(rect->left) || !in_window_range(rect->top) || !in_window_range(rect->right) ||
        !in_window_range(rect->bottom) || rect->right <= rect->left || rect->bottom <= rect->top) return;
    if (GetWindow(hwnd, GW_OWNER) && GetWindowRect(hwnd, &place))
        OffsetRect(rect, place.left - rect->left, place.top - rect->top);
    if (!GetMonitorInfoW(MonitorFromRect(rect, MONITOR_DEFAULTTONEAREST), &info)) return;
    cx = min(rect->right - rect->left, info.rcWork.right - info.rcWork.left);
    cy = min(rect->bottom - rect->top, info.rcWork.bottom - info.rcWork.top);
    SetWindowPos(hwnd, NULL, max(info.rcWork.left, min(rect->left, info.rcWork.right - cx)),
                 max(info.rcWork.top, min(rect->top, info.rcWork.bottom - cy)), cx, cy, SWP_NOZORDER | SWP_NOACTIVATE);
}

void last_rect_save(const GUID *client, HWND hwnd)
{
    RECT rect;

    if (IsIconic(hwnd) || IsZoomed(hwnd) || !GetWindowRect(hwnd, &rect)) return;
    save_data(last_rect_key, client, &rect, sizeof(rect));
}

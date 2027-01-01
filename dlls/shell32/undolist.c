/*
 * The operations that Edit > Undo can take back, for all windows of the shell
 *
 * Every folder window is a process of its own here, and the desktop another one. On Windows they are one process, which keeps
 * the last operations: a file dropped in one window can be taken back in the next one, or after the window was closed. So the
 * list is a key in the registry, in memory only (volatile); the desktop removes it when it starts. A value is one operation: its
 * name is a counter and the kind, its data the names, a null after each.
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
#include <stdio.h>
#include <stdlib.h>

#include "windef.h"
#include "winbase.h"
#include "winreg.h"
#include "winuser.h"
#include "shlobj.h"

#include "shell32_main.h"

#define MAX_UNDO 10
#define MAX_DATA (32 * 1024 * 1024)
#define NAME_LEN 20

/* An elevated program must not do what other programs of the user have written there: those have a list of their own. */
static HKEY open_list(HANDLE *mutex)
{
    BOOL admin = IsUserAnAdmin();
    HKEY key;

    if (mutex && (*mutex = CreateMutexW(NULL, FALSE, admin ? L"Local\\WineShellUndoAdmin" : L"Local\\WineShellUndo")))
        WaitForSingleObject(*mutex, INFINITE);
    if (RegCreateKeyExW(admin ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER, L"Software\\Wine\\ShellUndo", 0, NULL, REG_OPTION_VOLATILE,
                        KEY_ALL_ACCESS | KEY_WOW64_64KEY, NULL, &key, NULL)) return NULL;
    return key;
}

static void close_list(HKEY key, HANDLE mutex)
{
    if (key) RegCloseKey(key);
    if (mutex)
    {
        ReleaseMutex(mutex);
        CloseHandle(mutex);
    }
}

/* the name of the newest or the oldest value; returns how many there are */
static UINT find_value(HKEY key, BOOL oldest, WCHAR *name)
{
    WCHAR value[NAME_LEN];
    DWORD i, len;

    for (i = 0; len = NAME_LEN, !RegEnumValueW(key, i, value, &len, NULL, NULL, NULL, NULL); i++)
        if (!i || (wcscmp(value, name) < 0) == oldest) wcscpy(name, value);
    return i;
}

static enum undo_kind get_kind(const WCHAR *name)
{
    UINT kind = wcslen(name) == 10 ? name[9] - '0' : UNDO_NONE;

    return kind <= UNDO_DELETE ? kind : UNDO_NONE;
}

/* A new operation: the items as (where it was, where it is now) pairs, the second NULL for a deleted one */
void undo_list_push(enum undo_kind kind, WCHAR **from, WCHAR **to, UINT count)
{
    WCHAR name[NAME_LEN], *data, *p;
    UINT i, max = MAX_UNDO - 1, seq = 1;
    size_t size = 0;
    HANDLE mutex;
    HKEY key;

    if (!count) return;
    for (i = 0; i < count; i++) size += (wcslen(from[i]) + 1 + (to[i] ? wcslen(to[i]) : 0) + 1) * sizeof(WCHAR);
    if (size > MAX_DATA || !(data = malloc(size))) max = 0, data = NULL;   /* then no older one may seem to be the last */
    for (i = 0, p = data; data && i < count; i++)
    {
        wcscpy(p, from[i]);
        p += wcslen(p) + 1;
        wcscpy(p, to[i] ? to[i] : L"");
        p += wcslen(p) + 1;
    }
    if ((key = open_list(&mutex)))
    {
        if (find_value(key, FALSE, name)) seq = wcstoul(name, NULL, 16) + 1;
        while (find_value(key, TRUE, name) > max && !RegDeleteValueW(key, name)) ;
        swprintf(name, NAME_LEN, L"%08x-%u", seq, kind);
        if (data) RegSetValueExW(key, name, 0, REG_BINARY, (const BYTE *)data, size);
    }
    close_list(key, mutex);
    free(data);
}

/* the kind of the operation an undo would revert, UNDO_NONE when there is none */
enum undo_kind undo_top(void)
{
    WCHAR name[NAME_LEN] = {0};
    HKEY key = open_list(NULL);

    if (key) find_value(key, FALSE, name);
    close_list(key, NULL);
    return get_kind(name);
}

/* Takes the newest operation off the list. The caller frees the names and both arrays. */
UINT undo_list_pop(enum undo_kind *kind, WCHAR ***from, WCHAR ***to)
{
    WCHAR name[NAME_LEN], *data = NULL, *p, *end;
    DWORD size = 0, type;
    UINT count = 0, strings = 0;
    HANDLE mutex;
    HKEY key = open_list(&mutex);

    *from = *to = NULL;
    *kind = UNDO_NONE;
    if (key && find_value(key, FALSE, name))
    {
        if (!RegQueryValueExW(key, name, NULL, &type, NULL, &size) && (data = calloc(1, size + 2 * sizeof(WCHAR))) &&
            RegQueryValueExW(key, name, NULL, &type, (BYTE *)data, &size)) size = 0;
        RegDeleteValueW(key, name);
        *kind = get_kind(name);
    }
    close_list(key, mutex);
    if (!data) return 0;

    end = data + size / sizeof(WCHAR);
    for (p = data; p < end; p++) if (!*p) strings++;
    *from = calloc(strings / 2 + 1, sizeof(WCHAR *));
    *to = calloc(strings / 2 + 1, sizeof(WCHAR *));
    for (p = data; *from && *to && count < strings / 2; count++)
    {
        WCHAR *second = p + wcslen(p) + 1;

        (*from)[count] = wcsdup(p);
        (*to)[count] = *second ? wcsdup(second) : NULL;
        if (!(*from)[count] || (*second && !(*to)[count]) || (!*second && *kind != UNDO_DELETE)) break;
        p = second + wcslen(second) + 1;
    }
    free(data);
    return count;
}

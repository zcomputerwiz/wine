/*
 * What becomes of files that are dropped on a folder or on the Recycle Bin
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

#define COBJMACROS

#include <stdarg.h>

#include "windef.h"
#include "winbase.h"
#include "wingdi.h"
#include "winuser.h"
#include "ole2.h"
#include "shlobj.h"
#include "shldisp.h"
#include "shellapi.h"
#include "shlwapi.h"

#include "wine/debug.h"
#include "shell32_main.h"
#include "shresdef.h"

WINE_DEFAULT_DEBUG_CHANNEL(shell);

extern HRESULT WINAPI _SHGetInstanceExplorer(IUnknown **process);   /* shlwapi's; that of this module is a forward */

struct file_drop
{
    WCHAR *paths;             /* a list with two nulls at its end, as the folder */
    WCHAR *folder;            /* NULL for the Recycle Bin */
    DWORD effect;
    FILEOP_FLAGS flags;
    IStream *source;          /* the IAsyncOperation of a source that does not wait for the end */
    HANDLE done;              /* set at the end when the target waits; the drop is freed there */
    BOOL ok;
};

/* The files of a drag as a double-null-terminated list: its CF_HDROP, from the shell or another program */
WCHAR *file_drop_paths(IDataObject *data)
{
    FORMATETC format;
    STGMEDIUM medium;
    WCHAR *list = NULL;
    UINT count, i, len, size = 1;

    InitFormatEtc(format, CF_HDROP, TYMED_HGLOBAL);
    if (FAILED(IDataObject_GetData(data, &format, &medium))) return NULL;
    count = DragQueryFileW(medium.hGlobal, ~0u, NULL, 0);
    for (i = 0; i < count; i++) size += DragQueryFileW(medium.hGlobal, i, NULL, 0) + 1;
    if (count && (list = calloc(size, sizeof(WCHAR))))
        for (i = 0, len = 0; i < count; i++) len += DragQueryFileW(medium.hGlobal, i, list + len, size - len) + 1;
    ReleaseStgMedium(&medium);
    return list;
}

/* Is a whole drive among them, or the root of the Linux file system? It is not copied, moved or thrown away by a drop. */
BOOL file_drop_has_drive(const WCHAR *paths)
{
    for (; *paths; paths += wcslen(paths) + 1)
        if (PathIsRootW(paths) || (paths[1] == ':' && !paths[2]) || !wcsicmp(paths, L"\\\\?\\unix") || !wcsicmp(paths, L"\\\\?\\unix\\"))
            return TRUE;
    return FALSE;
}

/* The menu after a drag with the right button. Returns the chosen effect, or DROPEFFECT_NONE. */
DWORD file_drop_menu(POINTL pt, DWORD allowed, DWORD preferred)
{
    static const struct { UINT text; DWORD effect; } entries[] =
    {
        { IDS_DROP_COPY, DROPEFFECT_COPY },
        { IDS_DROP_MOVE, DROPEFFECT_MOVE },
        { IDS_DROP_LINK, DROPEFFECT_LINK },
    };
    HMENU menu = CreatePopupMenu();
    POINT point = { pt.x, pt.y };
    HWND owner = WindowFromPoint(point), created = NULL, front = GetForegroundWindow();
    DWORD thread = GetCurrentThreadId(), source = GetWindowThreadProcessId(front, NULL);
    WCHAR text[64];
    DWORD ret;
    UINT i;

    for (i = 0; i < ARRAY_SIZE(entries); i++)
    {
        if (!(allowed & entries[i].effect)) continue;
        LoadStringW(shell32_hInstance, entries[i].text, text, ARRAY_SIZE(text));
        AppendMenuW(menu, MF_STRING, entries[i].effect, text);
    }
    SetMenuDefaultItem(menu, preferred, FALSE);
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    LoadStringW(shell32_hInstance, IDS_DROP_CANCEL, text, ARRAY_SIZE(text));
    AppendMenuW(menu, MF_STRING, DROPEFFECT_SCROLL, text);

    /* the window that took the files gets the keyboard, or the menu could not be closed with it */
    if (GetWindowThreadProcessId(owner, NULL) != thread)
        owner = created = CreateWindowExW(WS_EX_TOOLWINDOW, L"Static", NULL, WS_POPUP, pt.x, pt.y, 0, 0, NULL, NULL, NULL, NULL);
    /* the program that the files come from had the mouse until now, so that nobody else may take the foreground from it */
    if (source == thread || IsHungAppWindow(front) || !AttachThreadInput(thread, source, TRUE)) source = 0;
    SetForegroundWindow(GetAncestor(owner, GA_ROOT));
    ret = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, pt.x, pt.y, 0, owner, NULL);
    if (source) AttachThreadInput(thread, source, FALSE);
    if (created) DestroyWindow(created);
    DestroyMenu(menu);
    return ret & allowed;
}

static void show_drop_error(const struct file_drop *drop, DWORD error)
{
    WCHAR name[MAX_PATH], text[128], title[64], *reason = NULL;

    lstrcpynW(name, drop->paths, MAX_PATH);
    PathStripPathW(name);
    if (!FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL,
                        error, 0, (WCHAR *)&reason, 0, NULL))
        reason = NULL;
    LoadStringW(shell32_hInstance, !drop->folder ? IDS_DROP_DELETE_FAILED : drop->effect == DROPEFFECT_MOVE ?
                IDS_DROP_MOVE_FAILED : IDS_DROP_COPY_FAILED, text, ARRAY_SIZE(text));
    LoadStringW(shell32_hInstance, IDS_DROP_ERROR_TITLE, title, ARRAY_SIZE(title));
    ShellMessageBoxW(shell32_hInstance, NULL, text, title, MB_OK | MB_ICONERROR | MB_SETFOREGROUND, name, reason ? reason : L"");
    LocalFree(reason);
}

static void do_file_drop(struct file_drop *drop)
{
    SHFILEOPSTRUCTW op = { NULL };
    const WCHAR *p;
    int error;

    drop->ok = TRUE;
    if (drop->effect == DROPEFFECT_LINK)
    {
        for (p = drop->paths; *p && drop->ok; p += wcslen(p) + 1) drop->ok = SUCCEEDED(create_shortcut(p, drop->folder));
        if (!drop->ok) show_drop_error(drop, ERROR_ACCESS_DENIED);
        return;
    }
    op.wFunc = !drop->folder ? FO_DELETE : drop->effect == DROPEFFECT_MOVE ? FO_MOVE : FO_COPY;
    op.pFrom = drop->paths;
    op.pTo = drop->folder;
    op.fFlags = drop->flags;
    error = file_operation_on_items(&op);
    drop->ok = !error && !op.fAnyOperationsAborted;
    /* it asks its questions itself, but shows no errors */
    if (error && !op.fAnyOperationsAborted) show_drop_error(drop, error);
}

static void free_file_drop(struct file_drop *drop)
{
    if (drop->source) IStream_Release(drop->source);
    if (drop->done) CloseHandle(drop->done);
    free(drop->paths);
    free(drop->folder);
    free(drop);
}

/* The files are where they belong: a source that is told of a move would delete them itself */
static DWORD effect_for_source(const struct file_drop *drop)
{
    return drop->effect == DROPEFFECT_MOVE ? DROPEFFECT_NONE : drop->effect;
}

static void tell_source(struct file_drop *drop)
{
    IAsyncOperation *source;

    if (SUCCEEDED(CoGetInterfaceAndReleaseStream(drop->source, &IID_IAsyncOperation, (void **)&source)))
    {
        IAsyncOperation_EndOperation(source, drop->ok ? S_OK : E_ABORT, NULL, drop->ok ? effect_for_source(drop) : DROPEFFECT_NONE);
        IAsyncOperation_Release(source);
    }
    drop->source = NULL;
}

/* The source waits for the end, but not the windows of this thread: on the desktop's there is the taskbar, too */
static void wait_for_drop(HANDLE done)
{
    BOOL quit = FALSE;
    MSG msg;

    while (MsgWaitForMultipleObjects(1, &done, FALSE, INFINITE, quit ? QS_SENDMESSAGE : QS_ALLINPUT) == WAIT_OBJECT_0 + 1)
    {
        if (quit) PeekMessageW(&msg, NULL, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
        while (!quit && PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        {
            if (msg.message == WM_QUIT)
            {
                PostQuitMessage(msg.wParam);
                quit = TRUE;
                break;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    WaitForSingleObject(done, INFINITE);   /* in case the wait above failed: the thread uses the drop */
}

static DWORD WINAPI file_drop_thread(void *arg)
{
    struct file_drop *drop = arg;

    do_file_drop(drop);
    if (drop->done)
    {
        SetEvent(drop->done);
        return 0;
    }
    tell_source(drop);
    free_file_drop(drop);
    return 0;
}

/* The source goes on at once when it can do without the result (IAsyncOperation) and this process stays until the end: only
 * then does somebody hold the process, see SHSetInstanceExplorer. */
static IStream *get_async_source(IDataObject *data)
{
    IAsyncOperation *source;
    IUnknown *process;
    IStream *stream = NULL;
    BOOL async = FALSE;

    if (FAILED(_SHGetInstanceExplorer(&process))) return NULL;
    IUnknown_Release(process);
    if (FAILED(IDataObject_QueryInterface(data, &IID_IAsyncOperation, (void **)&source))) return NULL;
    if (SUCCEEDED(IAsyncOperation_GetAsyncMode(source, &async)) && async &&
        SUCCEEDED(CoMarshalInterThreadInterfaceInStream(&IID_IAsyncOperation, (IUnknown *)source, &stream)) &&
        FAILED(IAsyncOperation_StartOperation(source, NULL)))
    {
        CoReleaseMarshalData(stream);
        IStream_Release(stream);
        stream = NULL;
    }
    IAsyncOperation_Release(source);
    return stream;
}

/* Copies, moves or links the paths into the folder, or throws them away, on a thread of its own: the window that took them goes on.
 * Takes the paths. Returns the effect to tell the source. */
DWORD file_drop_start(IDataObject *data, WCHAR *paths, const WCHAR *folder, DWORD effect, FILEOP_FLAGS flags)
{
    struct file_drop *drop;
    DWORD ret;

    if (!(drop = calloc(1, sizeof(*drop))))
    {
        free(paths);
        return DROPEFFECT_NONE;
    }
    drop->paths = paths;
    drop->effect = effect;
    drop->flags = flags;
    if (folder)
    {
        if (!(drop->folder = calloc(wcslen(folder) + 2, sizeof(WCHAR))))
        {
            free_file_drop(drop);
            return DROPEFFECT_NONE;
        }
        wcscpy(drop->folder, folder);
    }

    ret = effect_for_source(drop);
    if ((drop->source = get_async_source(data)))
    {
        if (SHCreateThread(file_drop_thread, drop, CTF_COINIT | CTF_PROCESS_REF, NULL)) return ret;
        do_file_drop(drop);
        tell_source(drop);
    }
    else if ((drop->done = CreateEventW(NULL, TRUE, FALSE, NULL)) && SHCreateThread(file_drop_thread, drop, CTF_COINIT, NULL))
        wait_for_drop(drop->done);
    else do_file_drop(drop);
    if (!drop->ok) ret = DROPEFFECT_NONE;
    free_file_drop(drop);
    return ret;
}

/* Does a drop on this file go to the folder it is in? Not on a program, a shortcut or a .zip file: on Windows they do something else
 * with it, which is not built, and nobody expects the file to be moved. */
BOOL drop_passes_file(const WCHAR *path)
{
    return !PathMatchSpecW(path, L"*.exe;*.com;*.bat;*.cmd;*.pif;*.scr;*.lnk;*.zip");
}

/* Tells a source of the shell that the files are to be moved within the folder they are in, which its view does. The effect of the drop
 * is none: another program would take a move for its own to finish, and delete them. */
void set_moved_in_place(IDataObject *data)
{
    FORMATETC format;
    STGMEDIUM medium;
    DWORD *effect;

    InitFormatEtc(format, RegisterClipboardFormatW(CFSTR_LOGICALPERFORMEDDROPEFFECTW), TYMED_HGLOBAL);
    medium.tymed = TYMED_HGLOBAL;
    medium.pUnkForRelease = NULL;
    if (!(medium.hGlobal = GlobalAlloc(GMEM_MOVEABLE, sizeof(*effect)))) return;
    effect = GlobalLock(medium.hGlobal);
    *effect = DROPEFFECT_MOVE;
    GlobalUnlock(medium.hGlobal);
    if (FAILED(IDataObject_SetData(data, &format, &medium, TRUE))) GlobalFree(medium.hGlobal);
}

/* The drop target of an item: that of its folder. Files take no drops. */
HRESULT get_item_drop_target(IShellFolder2 *parent, HWND hwnd, LPCITEMIDLIST item, void **out)
{
    IShellFolder *folder;
    HRESULT hr;

    if (FAILED(hr = IShellFolder2_BindToObject(parent, item, NULL, &IID_IShellFolder, (void **)&folder))) return hr;
    hr = IShellFolder_CreateViewObject(folder, hwnd, &IID_IDropTarget, out);
    IShellFolder_Release(folder);
    return hr;
}

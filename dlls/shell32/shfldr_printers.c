/*
 *    Virtual Printers folder
 *
 *    Copyright 2010 Nikolay Sivov for CodeWeavers
 *    Copyright 2026 WineExplorer contributors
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

#define COBJMACROS

#include "winerror.h"
#include "windef.h"
#include "winbase.h"
#include "wingdi.h"
#include "winspool.h"
#include "shlwapi.h"

#include "pidl.h"
#include "shell32_main.h"
#include "wine/debug.h"
#include "debughlp.h"

#include "shresdef.h"
#include "shfldr.h"

WINE_DEFAULT_DEBUG_CHANNEL (shell);

#define PRINTER_CMD_OPEN        0
#define PRINTER_CMD_DEFAULT     1
#define PRINTER_CMD_PREFS       2
#define PRINTER_CMD_PAUSE       3
#define PRINTER_CMD_CANCEL_ALL  4
#define PRINTER_CMD_DELETE      5
#define PRINTER_CMD_RENAME      6
#define PRINTER_CMD_PROPS       7

#pragma pack(push,1)
typedef struct
{
    BYTE type;           /* PT_PRINTER */
    BYTE is_add_printer; /* 1 for "Add a printer", 0 for a printer queue */
    WCHAR name[1];       /* null-terminated printer name */
} printer_pidl_t;
#pragma pack(pop)

typedef struct
{
    PRINTER_INFO_2W *info;
    DWORD count;
    WCHAR default_name[256];
    BOOL loaded;
} printer_cache_t;

typedef struct {
    IShellFolder2 IShellFolder2_iface;
    IPersistFolder2 IPersistFolder2_iface;
    LONG ref;

    LPITEMIDLIST pidl;
    CRITICAL_SECTION cache_cs;
    printer_cache_t cache;
} IPrintersFolderImpl;

typedef struct {
    IContextMenu IContextMenu_iface;
    LONG ref;

    IPrintersFolderImpl *folder;
    LPITEMIDLIST pidl;
    BOOL is_add_printer;
    WCHAR name[256];
    BOOL is_paused;
    BOOL is_default;
} PrinterContextMenu;

typedef struct {
    IExtractIconW IExtractIconW_iface;
    IExtractIconA IExtractIconA_iface;
    LONG ref;

    BOOL is_add_printer;
    BOOL is_remote;
    BOOL is_default;
} PrinterExtractIcon;

/* Dynamic winspool.drv entry points to avoid adding a load-time dependency */
struct winspool_api
{
    HMODULE mod;
    BOOL (WINAPI *pEnumPrintersW)(DWORD, LPWSTR, DWORD, LPBYTE, DWORD, LPDWORD, LPDWORD);
    BOOL (WINAPI *pOpenPrinterW)(LPWSTR, LPHANDLE, LPPRINTER_DEFAULTSW);
    BOOL (WINAPI *pClosePrinter)(HANDLE);
    BOOL (WINAPI *pGetPrinterW)(HANDLE, DWORD, LPBYTE, DWORD, LPDWORD);
    BOOL (WINAPI *pSetPrinterW)(HANDLE, DWORD, LPBYTE, DWORD);
    BOOL (WINAPI *pDeletePrinter)(HANDLE);
    BOOL (WINAPI *pGetDefaultPrinterW)(LPWSTR, LPDWORD);
    BOOL (WINAPI *pSetDefaultPrinterW)(LPCWSTR);
    LONG (WINAPI *pDocumentPropertiesW)(HWND, HANDLE, LPWSTR, LPDEVMODEW, LPDEVMODEW, DWORD);
    BOOL (WINAPI *pPrinterProperties)(HWND, HANDLE);
    void (CDECL *pCupsLastError)(int *, WCHAR *, unsigned int);
};

static INIT_ONCE winspool_once = INIT_ONCE_STATIC_INIT;
static struct winspool_api ws_api;

static BOOL CALLBACK load_winspool_cb(INIT_ONCE *once, void *param, void **ctx)
{
    ws_api.mod = LoadLibraryW(L"winspool.drv");
    if (!ws_api.mod) return TRUE;
    ws_api.pEnumPrintersW = (void *)GetProcAddress(ws_api.mod, "EnumPrintersW");
    ws_api.pOpenPrinterW = (void *)GetProcAddress(ws_api.mod, "OpenPrinterW");
    ws_api.pClosePrinter = (void *)GetProcAddress(ws_api.mod, "ClosePrinter");
    ws_api.pGetPrinterW = (void *)GetProcAddress(ws_api.mod, "GetPrinterW");
    ws_api.pSetPrinterW = (void *)GetProcAddress(ws_api.mod, "SetPrinterW");
    ws_api.pDeletePrinter = (void *)GetProcAddress(ws_api.mod, "DeletePrinter");
    ws_api.pGetDefaultPrinterW = (void *)GetProcAddress(ws_api.mod, "GetDefaultPrinterW");
    ws_api.pSetDefaultPrinterW = (void *)GetProcAddress(ws_api.mod, "SetDefaultPrinterW");
    ws_api.pDocumentPropertiesW = (void *)GetProcAddress(ws_api.mod, "DocumentPropertiesW");
    ws_api.pPrinterProperties = (void *)GetProcAddress(ws_api.mod, "PrinterProperties");
    ws_api.pCupsLastError = (void *)GetProcAddress(ws_api.mod, "__wine_cups_last_error");
    return TRUE;
}

static const struct winspool_api *get_winspool(void)
{
    InitOnceExecuteOnce(&winspool_once, load_winspool_cb, NULL, NULL);
    return ws_api.pEnumPrintersW ? &ws_api : NULL;
}

static inline IPrintersFolderImpl *impl_from_IShellFolder2(IShellFolder2 *iface)
{
    return CONTAINING_RECORD(iface, IPrintersFolderImpl, IShellFolder2_iface);
}

static inline IPrintersFolderImpl *impl_from_IPersistFolder2(IPersistFolder2 *iface)
{
    return CONTAINING_RECORD(iface, IPrintersFolderImpl, IPersistFolder2_iface);
}

static inline PrinterContextMenu *impl_from_IContextMenu(IContextMenu *iface)
{
    return CONTAINING_RECORD(iface, PrinterContextMenu, IContextMenu_iface);
}

static inline PrinterExtractIcon *impl_from_IExtractIconW(IExtractIconW *iface)
{
    return CONTAINING_RECORD(iface, PrinterExtractIcon, IExtractIconW_iface);
}

static inline PrinterExtractIcon *impl_from_IExtractIconA(IExtractIconA *iface)
{
    return CONTAINING_RECORD(iface, PrinterExtractIcon, IExtractIconA_iface);
}

static const shvheader printers_header[] = {
    { &FMTID_Storage, PID_STG_NAME, IDS_SHV_COLUMN8, SHCOLSTATE_TYPE_STR | SHCOLSTATE_ONBYDEFAULT, LVCFMT_LEFT, 20 },
    { NULL, 0, IDS_SHV_COL_DOCS, SHCOLSTATE_TYPE_INT | SHCOLSTATE_ONBYDEFAULT, LVCFMT_LEFT, 12 },
    { NULL, 0, IDS_SHV_COL_STATUS, SHCOLSTATE_TYPE_STR | SHCOLSTATE_ONBYDEFAULT, LVCFMT_LEFT, 12 },
    { &FMTID_SummaryInformation, PIDSI_COMMENTS, IDS_SHV_COLUMN9, SHCOLSTATE_TYPE_STR | SHCOLSTATE_ONBYDEFAULT, LVCFMT_LEFT, 30 },
    { NULL, 0, IDS_SHV_COL_LOCATION, SHCOLSTATE_TYPE_STR | SHCOLSTATE_ONBYDEFAULT, LVCFMT_LEFT, 20 },
    { NULL, 0, IDS_SHV_COL_MODEL, SHCOLSTATE_TYPE_STR | SHCOLSTATE_ONBYDEFAULT, LVCFMT_LEFT, 20 }
};

static LPITEMIDLIST create_printer_pidl(BOOL is_add_printer, const WCHAR *name)
{
    const SIZE_T hdr = sizeof(USHORT) + FIELD_OFFSET(printer_pidl_t, name);
    SIZE_T name_bytes;
    USHORT cb;
    LPITEMIDLIST pidl;
    printer_pidl_t *data;

    if (!name) name = L"";
    name_bytes = (wcslen(name) + 1) * sizeof(WCHAR);
    if (name_bytes > 0xffff - hdr - sizeof(USHORT)) return NULL;
    cb = (USHORT)(hdr + name_bytes);
    pidl = SHAlloc(cb + sizeof(USHORT));
    if (!pidl) return NULL;

    pidl->mkid.cb = cb;
    data = (printer_pidl_t *)pidl->mkid.abID;
    data->type = PT_PRINTER;
    data->is_add_printer = is_add_printer ? 1 : 0;
    memcpy(data->name, name, name_bytes);
    *(USHORT *)((BYTE *)pidl + cb) = 0;
    return pidl;
}

static const printer_pidl_t *get_printer_pidl(LPCITEMIDLIST pidl)
{
    const USHORT hdr = sizeof(USHORT) + FIELD_OFFSET(printer_pidl_t, name);
    const printer_pidl_t *data;
    USHORT name_bytes;

    if (!pidl || pidl->mkid.cb < hdr + sizeof(WCHAR))
        return NULL;
    name_bytes = pidl->mkid.cb - hdr;
    if (name_bytes % sizeof(WCHAR))
        return NULL;
    data = (const printer_pidl_t *)pidl->mkid.abID;
    if (data->type != PT_PRINTER) return NULL;
    /* External PIDLs must be NUL-terminated inside mkid.cb. */
    if (data->name[name_bytes / sizeof(WCHAR) - 1] != 0)
        return NULL;
    return data;
}

static void refresh_printer_cache(IPrintersFolderImpl *folder)
{
    const struct winspool_api *api = get_winspool();
    PRINTER_INFO_2W *pi = NULL, *old_pi;
    DWORD needed = 0, returned = 0;
    WCHAR def[256];
    DWORD def_len = ARRAY_SIZE(def);
    BOOL ok = FALSE, def_ok = FALSE;
    unsigned int attempt;

    if (!folder) return;

    if (api && api->pEnumPrintersW)
    {
        for (attempt = 0; attempt < 3; attempt++)
        {
            DWORD err;
            needed = 0;
            returned = 0;
            if (api->pEnumPrintersW(PRINTER_ENUM_LOCAL, NULL, 2, NULL, 0, &needed, &returned))
            {
                ok = TRUE;
                break;
            }
            if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || !needed)
                break;
            pi = malloc(needed);
            if (!pi) break;
            if (api->pEnumPrintersW(PRINTER_ENUM_LOCAL, NULL, 2, (LPBYTE)pi, needed, &needed, &returned))
            {
                ok = TRUE;
                break;
            }
            err = GetLastError();
            free(pi);
            pi = NULL;
            if (err != ERROR_INSUFFICIENT_BUFFER)
                break;
        }
    }

    def[0] = 0;
    if (api && api->pGetDefaultPrinterW)
    {
        if (api->pGetDefaultPrinterW(def, &def_len))
            def_ok = TRUE;
        else
            def[0] = 0;
    }

    EnterCriticalSection(&folder->cache_cs);
    if (ok)
    {
        old_pi = folder->cache.info;
        folder->cache.info = pi;
        folder->cache.count = returned;
        pi = NULL;
    }
    else
    {
        old_pi = NULL;
    }
    if (ok || def_ok)
        lstrcpynW(folder->cache.default_name, def, ARRAY_SIZE(folder->cache.default_name));
    folder->cache.loaded = TRUE;
    LeaveCriticalSection(&folder->cache_cs);

    free(old_pi);
    free(pi);
}

static void ensure_printer_cache_loaded(IPrintersFolderImpl *folder)
{
    BOOL loaded;

    EnterCriticalSection(&folder->cache_cs);
    loaded = folder->cache.loaded;
    LeaveCriticalSection(&folder->cache_cs);

    if (!loaded)
        refresh_printer_cache(folder);
}

/* Caller must hold folder->cache_cs. */
static const PRINTER_INFO_2W *find_cached_printer_locked(const IPrintersFolderImpl *folder, const WCHAR *name)
{
    DWORD i;

    if (!name || !name[0]) return NULL;
    for (i = 0; i < folder->cache.count; i++)
    {
        const PRINTER_INFO_2W *pi = &folder->cache.info[i];
        if (pi->pPrinterName && !wcsicmp(pi->pPrinterName, name))
            return pi;
    }
    return NULL;
}

static void notify_printers_changed(IPrintersFolderImpl *folder)
{
    LPITEMIDLIST pidl = NULL;

    if (folder)
        refresh_printer_cache(folder);

    if (folder && folder->pidl)
    {
        SHChangeNotify(SHCNE_UPDATEDIR, SHCNF_IDLIST, folder->pidl, NULL);
        return;
    }
    if (SUCCEEDED(SHGetSpecialFolderLocation(NULL, CSIDL_PRINTERS, &pidl)) && pidl)
    {
        SHChangeNotify(SHCNE_UPDATEDIR, SHCNF_IDLIST, pidl, NULL);
        SHFree(pidl);
    }
}

static void show_printer_error(HWND hwnd, const WCHAR *caption, DWORD winerr)
{
    const struct winspool_api *api = get_winspool();
    WCHAR base[256], cups_err[512], msg[800];
    int ipp_status = 0;

    cups_err[0] = 0;
    if (api && api->pCupsLastError)
        api->pCupsLastError(&ipp_status, cups_err, ARRAY_SIZE(cups_err));

    if (winerr == ERROR_ACCESS_DENIED || ipp_status == 0x0403 || ipp_status == 0x0401)
        LoadStringW(shell32_hInstance, IDS_PRINTER_ADMIN_NEEDED, base, ARRAY_SIZE(base));
    else
        LoadStringW(shell32_hInstance, IDS_PRINTER_OP_FAILED, base, ARRAY_SIZE(base));

    if (cups_err[0])
    {
        swprintf(msg, ARRAY_SIZE(msg), L"%ls\n\n%ls", base, cups_err);
    }
    else if (winerr && winerr != ERROR_ACCESS_DENIED)
    {
        WCHAR sys_msg[256];
        if (FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                           NULL, winerr, 0, sys_msg, ARRAY_SIZE(sys_msg), NULL))
            swprintf(msg, ARRAY_SIZE(msg), L"%ls\n\n%ls", base, sys_msg);
        else
            lstrcpynW(msg, base, ARRAY_SIZE(msg));
    }
    else
    {
        lstrcpynW(msg, base, ARRAY_SIZE(msg));
    }

    MessageBoxW(hwnd, msg, caption, MB_OK | MB_ICONERROR);
}

static void format_status_text(const WCHAR *name, const WCHAR *default_name,
                               DWORD status, WCHAR *buf, DWORD len)
{
    UINT id = IDS_PRINTER_STATUS_READY;
    WCHAR status_str[64];

    if (status & PRINTER_STATUS_PAUSED) id = IDS_PRINTER_STATUS_PAUSED;
    else if (status & (PRINTER_STATUS_ERROR | PRINTER_STATUS_PAPER_OUT | PRINTER_STATUS_NO_TONER))
        id = IDS_PRINTER_STATUS_ERROR;
    else if (status & PRINTER_STATUS_OFFLINE) id = IDS_PRINTER_STATUS_OFFLINE;
    else if (status & PRINTER_STATUS_PRINTING) id = IDS_PRINTER_STATUS_PRINTING;

    LoadStringW(shell32_hInstance, id, status_str, ARRAY_SIZE(status_str));
    if (default_name && default_name[0] && name && !wcsicmp(default_name, name))
    {
        WCHAR fmt[64];
        LoadStringW(shell32_hInstance, IDS_PRINTER_STATUS_DEFAULT, fmt, ARRAY_SIZE(fmt));
        swprintf(buf, len, fmt, status_str);
    }
    else
    {
        lstrcpynW(buf, status_str, len);
    }
}

static HRESULT set_strret_wstr(STRRET *strret, const WCHAR *text)
{
    if (!text) text = L"";
    strret->uType = STRRET_WSTR;
    return SHStrDupW(text, &strret->pOleStr);
}

struct printui_thread_args
{
    HWND hwnd;
    WCHAR cmd[512];
};

static DWORD WINAPI printui_thread_proc(void *param)
{
    struct printui_thread_args *args = param;
    HMODULE mod;
    void (WINAPI *pPrintUIEntryW)(HWND, HINSTANCE, LPCWSTR, DWORD);

    mod = LoadLibraryW(L"printui.dll");
    if (mod)
    {
        pPrintUIEntryW = (void *)GetProcAddress(mod, "PrintUIEntryW");
        if (pPrintUIEntryW)
            pPrintUIEntryW(args->hwnd, mod, args->cmd, SW_SHOWNORMAL);
        FreeLibrary(mod);
    }
    free(args);
    return 0;
}

static void launch_printui(HWND hwnd, const WCHAR *cmd, BOOL async)
{
    struct printui_thread_args *args;
    HANDLE thread;

    args = calloc(1, sizeof(*args));
    if (!args) return;
    args->hwnd = async ? NULL : hwnd;
    lstrcpynW(args->cmd, cmd, ARRAY_SIZE(args->cmd));

    if (async)
    {
        thread = CreateThread(NULL, 0, printui_thread_proc, args, 0, NULL);
        if (thread) CloseHandle(thread);
        else free(args);
    }
    else
    {
        printui_thread_proc(args);
    }
}

/*** PrinterExtractIcon ***/
static HRESULT WINAPI PrinterExtractIconW_QueryInterface(IExtractIconW *iface, REFIID riid, void **ppv)
{
    PrinterExtractIcon *This = impl_from_IExtractIconW(iface);

    if (!ppv) return E_POINTER;
    *ppv = NULL;
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IExtractIconW))
        *ppv = &This->IExtractIconW_iface;
    else if (IsEqualIID(riid, &IID_IExtractIconA))
        *ppv = &This->IExtractIconA_iface;
    if (*ppv)
    {
        IUnknown_AddRef((IUnknown *)*ppv);
        return S_OK;
    }
    return E_NOINTERFACE;
}

static ULONG WINAPI PrinterExtractIconW_AddRef(IExtractIconW *iface)
{
    PrinterExtractIcon *This = impl_from_IExtractIconW(iface);
    return InterlockedIncrement(&This->ref);
}

static ULONG WINAPI PrinterExtractIconW_Release(IExtractIconW *iface)
{
    PrinterExtractIcon *This = impl_from_IExtractIconW(iface);
    ULONG ref = InterlockedDecrement(&This->ref);

    if (!ref) free(This);
    return ref;
}

static HRESULT WINAPI PrinterExtractIconW_GetIconLocation(IExtractIconW *iface, UINT uFlags,
        LPWSTR szIconFile, UINT cchMax, int *piIndex, UINT *pwFlags)
{
    PrinterExtractIcon *This = impl_from_IExtractIconW(iface);
    int icon_id;

    if (!szIconFile || !piIndex || !pwFlags) return E_INVALIDARG;

    if (This->is_add_printer)
        icon_id = IDI_SHELL_ADD_PRINTER;
    else if (This->is_remote)
        icon_id = IDI_SHELL_REMOTE_PRINTER;
    else
        icon_id = IDI_SHELL_PRINTER;

    lstrcpynW(szIconFile, swShell32Name, cchMax);
    *piIndex = -icon_id;
    *pwFlags = GIL_PERINSTANCE;
    return S_OK;
}

static HRESULT WINAPI PrinterExtractIconW_Extract(IExtractIconW *iface, LPCWSTR pszFile,
        UINT nIconIndex, HICON *phiconLarge, HICON *phiconSmall, UINT nIconSize)
{
    return S_FALSE;
}

static const IExtractIconWVtbl vtbl_PrinterExtractIconW =
{
    PrinterExtractIconW_QueryInterface,
    PrinterExtractIconW_AddRef,
    PrinterExtractIconW_Release,
    PrinterExtractIconW_GetIconLocation,
    PrinterExtractIconW_Extract
};

static HRESULT WINAPI PrinterExtractIconA_QueryInterface(IExtractIconA *iface, REFIID riid, void **ppv)
{
    PrinterExtractIcon *This = impl_from_IExtractIconA(iface);
    return IExtractIconW_QueryInterface(&This->IExtractIconW_iface, riid, ppv);
}

static ULONG WINAPI PrinterExtractIconA_AddRef(IExtractIconA *iface)
{
    PrinterExtractIcon *This = impl_from_IExtractIconA(iface);
    return IExtractIconW_AddRef(&This->IExtractIconW_iface);
}

static ULONG WINAPI PrinterExtractIconA_Release(IExtractIconA *iface)
{
    PrinterExtractIcon *This = impl_from_IExtractIconA(iface);
    return IExtractIconW_Release(&This->IExtractIconW_iface);
}

static HRESULT WINAPI PrinterExtractIconA_GetIconLocation(IExtractIconA *iface, UINT uFlags,
        LPSTR szIconFile, UINT cchMax, int *piIndex, UINT *pwFlags)
{
    PrinterExtractIcon *This = impl_from_IExtractIconA(iface);
    WCHAR fileW[MAX_PATH];
    HRESULT hr;

    hr = IExtractIconW_GetIconLocation(&This->IExtractIconW_iface, uFlags,
                                       fileW, ARRAY_SIZE(fileW), piIndex, pwFlags);
    if (SUCCEEDED(hr) && szIconFile && cchMax)
        WideCharToMultiByte(CP_ACP, 0, fileW, -1, szIconFile, cchMax, NULL, NULL);
    return hr;
}

static HRESULT WINAPI PrinterExtractIconA_Extract(IExtractIconA *iface, LPCSTR pszFile,
        UINT nIconIndex, HICON *phiconLarge, HICON *phiconSmall, UINT nIconSize)
{
    return S_FALSE;
}

static const IExtractIconAVtbl vtbl_PrinterExtractIconA =
{
    PrinterExtractIconA_QueryInterface,
    PrinterExtractIconA_AddRef,
    PrinterExtractIconA_Release,
    PrinterExtractIconA_GetIconLocation,
    PrinterExtractIconA_Extract
};

static HRESULT create_printer_extract_icon(IPrintersFolderImpl *folder,
                                             const printer_pidl_t *data, REFIID riid, void **ppv)
{
    PrinterExtractIcon *ei;
    HRESULT hr;

    ei = calloc(1, sizeof(*ei));
    if (!ei) return E_OUTOFMEMORY;

    ei->IExtractIconW_iface.lpVtbl = &vtbl_PrinterExtractIconW;
    ei->IExtractIconA_iface.lpVtbl = &vtbl_PrinterExtractIconA;
    ei->ref = 1;
    ei->is_add_printer = data->is_add_printer != 0;
    if (!ei->is_add_printer && folder)
    {
        const PRINTER_INFO_2W *pi2;

        ensure_printer_cache_loaded(folder);
        EnterCriticalSection(&folder->cache_cs);
        ei->is_default = (folder->cache.default_name[0] &&
                          !wcsicmp(folder->cache.default_name, data->name));
        pi2 = find_cached_printer_locked(folder, data->name);
        if (pi2)
            ei->is_remote = !!(pi2->Attributes & PRINTER_ATTRIBUTE_NETWORK);
        LeaveCriticalSection(&folder->cache_cs);
    }

    hr = IExtractIconW_QueryInterface(&ei->IExtractIconW_iface, riid, ppv);
    IExtractIconW_Release(&ei->IExtractIconW_iface);
    return hr;
}

/*** PrinterContextMenu ***/
static HRESULT WINAPI PrinterCM_QueryInterface(IContextMenu *iface, REFIID riid, void **ppv)
{
    PrinterContextMenu *This = impl_from_IContextMenu(iface);

    if (!ppv) return E_POINTER;
    *ppv = NULL;
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IContextMenu))
    {
        *ppv = &This->IContextMenu_iface;
        IContextMenu_AddRef(iface);
        return S_OK;
    }
    return E_NOINTERFACE;
}

static ULONG WINAPI PrinterCM_AddRef(IContextMenu *iface)
{
    PrinterContextMenu *This = impl_from_IContextMenu(iface);
    return InterlockedIncrement(&This->ref);
}

static ULONG WINAPI PrinterCM_Release(IContextMenu *iface)
{
    PrinterContextMenu *This = impl_from_IContextMenu(iface);
    ULONG ref = InterlockedDecrement(&This->ref);

    if (!ref)
    {
        if (This->folder) IShellFolder2_Release(&This->folder->IShellFolder2_iface);
        SHFree(This->pidl);
        free(This);
    }
    return ref;
}

static void insert_menu_str(HMENU hmenu, UINT pos, UINT id, UINT str_id, UINT flags)
{
    WCHAR text[128];

    LoadStringW(shell32_hInstance, str_id, text, ARRAY_SIZE(text));
    InsertMenuW(hmenu, pos, MF_BYPOSITION | MF_STRING | flags, id, text);
}

static HRESULT WINAPI PrinterCM_QueryContextMenu(IContextMenu *iface, HMENU hmenu,
        UINT indexMenu, UINT idCmdFirst, UINT idCmdLast, UINT uFlags)
{
    PrinterContextMenu *This = impl_from_IContextMenu(iface);
    UINT pos = indexMenu;
    const PRINTER_INFO_2W *pi2;

    if (uFlags & CMF_DEFAULTONLY)
    {
        insert_menu_str(hmenu, pos++, idCmdFirst + PRINTER_CMD_OPEN, IDS_PRINTER_MENU_OPEN, 0);
        SetMenuDefaultItem(hmenu, idCmdFirst + PRINTER_CMD_OPEN, FALSE);
        return MAKE_HRESULT(SEVERITY_SUCCESS, 0, PRINTER_CMD_OPEN + 1);
    }

    if (This->is_add_printer)
    {
        insert_menu_str(hmenu, pos++, idCmdFirst + PRINTER_CMD_OPEN, IDS_PRINTER_MENU_OPEN, 0);
        SetMenuDefaultItem(hmenu, idCmdFirst + PRINTER_CMD_OPEN, FALSE);
        return MAKE_HRESULT(SEVERITY_SUCCESS, 0, PRINTER_CMD_OPEN + 1);
    }

    This->is_default = FALSE;
    This->is_paused = FALSE;
    if (This->folder)
    {
        ensure_printer_cache_loaded(This->folder);
        EnterCriticalSection(&This->folder->cache_cs);
        This->is_default = (This->folder->cache.default_name[0] &&
                            !wcsicmp(This->folder->cache.default_name, This->name));
        pi2 = find_cached_printer_locked(This->folder, This->name);
        if (pi2)
            This->is_paused = !!(pi2->Status & PRINTER_STATUS_PAUSED);
        LeaveCriticalSection(&This->folder->cache_cs);
    }

    insert_menu_str(hmenu, pos++, idCmdFirst + PRINTER_CMD_OPEN, IDS_PRINTER_MENU_OPEN, 0);
    SetMenuDefaultItem(hmenu, idCmdFirst + PRINTER_CMD_OPEN, FALSE);
    insert_menu_str(hmenu, pos++, idCmdFirst + PRINTER_CMD_DEFAULT, IDS_PRINTER_MENU_DEFAULT,
                    This->is_default ? MF_CHECKED : 0);
    insert_menu_str(hmenu, pos++, idCmdFirst + PRINTER_CMD_PREFS, IDS_PRINTER_MENU_PREFS, 0);
    InsertMenuW(hmenu, pos++, MF_BYPOSITION | MF_SEPARATOR, 0, NULL);
    insert_menu_str(hmenu, pos++, idCmdFirst + PRINTER_CMD_PAUSE,
                    This->is_paused ? IDS_PRINTER_MENU_RESUME : IDS_PRINTER_MENU_PAUSE, 0);
    insert_menu_str(hmenu, pos++, idCmdFirst + PRINTER_CMD_CANCEL_ALL, IDS_PRINTER_MENU_CANCEL_ALL, 0);
    InsertMenuW(hmenu, pos++, MF_BYPOSITION | MF_SEPARATOR, 0, NULL);
    insert_menu_str(hmenu, pos++, idCmdFirst + PRINTER_CMD_DELETE, IDS_PRINTER_MENU_DELETE, 0);
    /* CUPS cannot rename queues in-place */
    insert_menu_str(hmenu, pos++, idCmdFirst + PRINTER_CMD_RENAME, IDS_PRINTER_MENU_RENAME, MF_GRAYED);
    InsertMenuW(hmenu, pos++, MF_BYPOSITION | MF_SEPARATOR, 0, NULL);
    insert_menu_str(hmenu, pos++, idCmdFirst + PRINTER_CMD_PROPS, IDS_PRINTER_MENU_PROPS, 0);

    return MAKE_HRESULT(SEVERITY_SUCCESS, 0, PRINTER_CMD_PROPS + 1);
}

static HRESULT WINAPI PrinterCM_InvokeCommand(IContextMenu *iface, LPCMINVOKECOMMANDINFO lpici)
{
    PrinterContextMenu *This = impl_from_IContextMenu(iface);
    const struct winspool_api *api = get_winspool();
    UINT cmd;

    if (IS_INTRESOURCE(lpici->lpVerb))
    {
        cmd = LOWORD(lpici->lpVerb);
    }
    else if (!lstrcmpiA(lpici->lpVerb, "open"))
    {
        cmd = PRINTER_CMD_OPEN;
    }
    else if (!lstrcmpiA(lpici->lpVerb, "delete"))
    {
        cmd = PRINTER_CMD_DELETE;
    }
    else if (!lstrcmpiA(lpici->lpVerb, "properties"))
    {
        cmd = PRINTER_CMD_PROPS;
    }
    else
    {
        return E_INVALIDARG;
    }

    if (This->is_add_printer)
    {
        if (cmd == PRINTER_CMD_OPEN)
        {
            launch_printui(lpici->hwnd, L"/il", FALSE);
            notify_printers_changed(This->folder);
            return S_OK;
        }
        return E_INVALIDARG;
    }

    switch (cmd)
    {
    case PRINTER_CMD_OPEN:
    {
        WCHAR cmdline[300];
        const WCHAR *p;

        /* Reject quotes, backslashes, and control chars so a crafted PIDL cannot inject arguments. */
        for (p = This->name; *p; p++)
        {
            if (*p == '"' || *p == '\\' || *p < 0x20 || *p == 0x7f)
                return E_INVALIDARG;
        }
        swprintf(cmdline, ARRAY_SIZE(cmdline), L"/o /n \"%ls\"", This->name);
        launch_printui(lpici->hwnd, cmdline, TRUE);
        return S_OK;
    }
    case PRINTER_CMD_DEFAULT:
        if (api && api->pSetDefaultPrinterW)
        {
            if (!api->pSetDefaultPrinterW(This->name))
                show_printer_error(lpici->hwnd, This->name, GetLastError());
            else
                notify_printers_changed(This->folder);
        }
        return S_OK;

    case PRINTER_CMD_PREFS:
        if (api && api->pOpenPrinterW && api->pDocumentPropertiesW && api->pClosePrinter)
        {
            HANDLE hprinter;
            if (api->pOpenPrinterW(This->name, &hprinter, NULL))
            {
                api->pDocumentPropertiesW(lpici->hwnd, hprinter, NULL, NULL, NULL, DM_IN_PROMPT);
                api->pClosePrinter(hprinter);
            }
            else
            {
                show_printer_error(lpici->hwnd, This->name, GetLastError());
            }
        }
        return S_OK;

    case PRINTER_CMD_PAUSE:
        if (api && api->pOpenPrinterW && api->pSetPrinterW && api->pClosePrinter)
        {
            HANDLE hprinter;
            if (api->pOpenPrinterW(This->name, &hprinter, NULL))
            {
                DWORD ctrl = This->is_paused ? PRINTER_CONTROL_RESUME : PRINTER_CONTROL_PAUSE;
                if (!api->pSetPrinterW(hprinter, 0, NULL, ctrl))
                    show_printer_error(lpici->hwnd, This->name, GetLastError());
                else
                    notify_printers_changed(This->folder);
                api->pClosePrinter(hprinter);
            }
            else
            {
                show_printer_error(lpici->hwnd, This->name, GetLastError());
            }
        }
        return S_OK;

    case PRINTER_CMD_CANCEL_ALL:
        if (api && api->pOpenPrinterW && api->pSetPrinterW && api->pClosePrinter)
        {
            WCHAR fmt[256], msg[512];
            LoadStringW(shell32_hInstance, IDS_PRINTER_CONFIRM_CANCEL, fmt, ARRAY_SIZE(fmt));
            swprintf(msg, ARRAY_SIZE(msg), fmt, This->name);
            if (MessageBoxW(lpici->hwnd, msg, This->name, MB_YESNO | MB_ICONQUESTION) == IDYES)
            {
                HANDLE hprinter;
                if (api->pOpenPrinterW(This->name, &hprinter, NULL))
                {
                    if (!api->pSetPrinterW(hprinter, 0, NULL, PRINTER_CONTROL_PURGE))
                        show_printer_error(lpici->hwnd, This->name, GetLastError());
                    else
                        notify_printers_changed(This->folder);
                    api->pClosePrinter(hprinter);
                }
                else
                {
                    show_printer_error(lpici->hwnd, This->name, GetLastError());
                }
            }
        }
        return S_OK;

    case PRINTER_CMD_DELETE:
        if (api && api->pOpenPrinterW && api->pDeletePrinter && api->pClosePrinter)
        {
            WCHAR fmt[256], msg[512];
            LoadStringW(shell32_hInstance, IDS_PRINTER_CONFIRM_DELETE, fmt, ARRAY_SIZE(fmt));
            swprintf(msg, ARRAY_SIZE(msg), fmt, This->name);
            if (MessageBoxW(lpici->hwnd, msg, This->name, MB_YESNO | MB_ICONQUESTION) == IDYES)
            {
                HANDLE hprinter;
                if (api->pOpenPrinterW(This->name, &hprinter, NULL))
                {
                    if (!api->pDeletePrinter(hprinter))
                        show_printer_error(lpici->hwnd, This->name, GetLastError());
                    else
                        notify_printers_changed(This->folder);
                    api->pClosePrinter(hprinter);
                }
                else
                {
                    show_printer_error(lpici->hwnd, This->name, GetLastError());
                }
            }
        }
        return S_OK;

    case PRINTER_CMD_PROPS:
        if (api && api->pOpenPrinterW && api->pPrinterProperties && api->pClosePrinter)
        {
            HANDLE hprinter;
            if (api->pOpenPrinterW(This->name, &hprinter, NULL))
            {
                api->pPrinterProperties(lpici->hwnd, hprinter);
                api->pClosePrinter(hprinter);
                notify_printers_changed(This->folder);
            }
            else
            {
                show_printer_error(lpici->hwnd, This->name, GetLastError());
            }
        }
        return S_OK;

    case PRINTER_CMD_RENAME:
        return E_FAIL;
    }

    return E_INVALIDARG;
}

static HRESULT WINAPI PrinterCM_GetCommandString(IContextMenu *iface, UINT_PTR idCmd,
        UINT uFlags, UINT *pwReserved, LPSTR pszName, UINT cchMax)
{
    const char *verb = NULL;

    if (!pszName || !cchMax) return E_INVALIDARG;

    switch (idCmd)
    {
    case PRINTER_CMD_OPEN:   verb = "open"; break;
    case PRINTER_CMD_DELETE: verb = "delete"; break;
    case PRINTER_CMD_PROPS:  verb = "properties"; break;
    default: return E_NOTIMPL;
    }

    if (uFlags == GCS_VERBA)
    {
        lstrcpynA(pszName, verb, cchMax);
        return S_OK;
    }
    if (uFlags == GCS_VERBW)
    {
        MultiByteToWideChar(CP_ACP, 0, verb, -1, (WCHAR *)pszName, cchMax);
        return S_OK;
    }
    return E_NOTIMPL;
}

static const IContextMenuVtbl vtbl_PrinterCM =
{
    PrinterCM_QueryInterface,
    PrinterCM_AddRef,
    PrinterCM_Release,
    PrinterCM_QueryContextMenu,
    PrinterCM_InvokeCommand,
    PrinterCM_GetCommandString
};

static HRESULT create_printer_context_menu(IPrintersFolderImpl *folder, LPCITEMIDLIST pidl,
                                           const printer_pidl_t *data, REFIID riid, void **ppv)
{
    PrinterContextMenu *cm;
    HRESULT hr;

    cm = calloc(1, sizeof(*cm));
    if (!cm) return E_OUTOFMEMORY;

    cm->IContextMenu_iface.lpVtbl = &vtbl_PrinterCM;
    cm->ref = 1;
    cm->folder = folder;
    IShellFolder2_AddRef(&folder->IShellFolder2_iface);
    cm->pidl = ILClone(pidl);
    cm->is_add_printer = data->is_add_printer != 0;
    lstrcpynW(cm->name, data->name, ARRAY_SIZE(cm->name));

    hr = IContextMenu_QueryInterface(&cm->IContextMenu_iface, riid, ppv);
    IContextMenu_Release(&cm->IContextMenu_iface);
    return hr;
}

/*** IShellFolder2 ***/
static HRESULT WINAPI IShellFolder_Printers_fnQueryInterface(IShellFolder2 *iface,
               REFIID riid, LPVOID *ppvObj)
{
    IPrintersFolderImpl *This = impl_from_IShellFolder2(iface);

    TRACE ("(%p)->(%s,%p)\n", This, shdebugstr_guid (riid), ppvObj);

    *ppvObj = NULL;

    if (IsEqualIID (riid, &IID_IUnknown) ||
        IsEqualIID (riid, &IID_IShellFolder) ||
        IsEqualIID (riid, &IID_IShellFolder2))
    {
        *ppvObj = &This->IShellFolder2_iface;
    }
    else if (IsEqualIID (riid, &IID_IPersist) ||
             IsEqualIID (riid, &IID_IPersistFolder) ||
             IsEqualIID (riid, &IID_IPersistFolder2))
    {
        *ppvObj = &This->IPersistFolder2_iface;
    }

    if (*ppvObj)
    {
        IUnknown_AddRef ((IUnknown *) (*ppvObj));
        TRACE ("-- Interface: (%p)->(%p)\n", ppvObj, *ppvObj);
        return S_OK;
    }

    ERR ("-- interface %s not supported\n", shdebugstr_guid (riid));
    return E_NOINTERFACE;
}

static ULONG WINAPI IShellFolder_Printers_fnAddRef (IShellFolder2 * iface)
{
    IPrintersFolderImpl *This = impl_from_IShellFolder2(iface);
    ULONG refCount = InterlockedIncrement(&This->ref);
    TRACE ("(%p)->(count=%lu)\n", This, refCount - 1);
    return refCount;
}

static ULONG WINAPI IShellFolder_Printers_fnRelease (IShellFolder2 * iface)
{
    IPrintersFolderImpl *This = impl_from_IShellFolder2(iface);
    ULONG refCount = InterlockedDecrement(&This->ref);

    TRACE ("(%p)->(count=%lu)\n", This, refCount + 1);

    if (!refCount)
    {
        TRACE ("-- destroying IShellFolder(%p)\n", This);
        free(This->cache.info);
        DeleteCriticalSection(&This->cache_cs);
        SHFree(This->pidl);
        LocalFree (This);
    }
    return refCount;
}

static HRESULT WINAPI IShellFolder_Printers_fnParseDisplayName (IShellFolder2 *iface,
               HWND hwndOwner, LPBC pbc, LPOLESTR lpszDisplayName,
               DWORD * pchEaten, LPITEMIDLIST * ppidl, DWORD * pdwAttributes)
{
    IPrintersFolderImpl *This = impl_from_IShellFolder2(iface);
    WCHAR add_name[128];
    LPITEMIDLIST pidl = NULL;

    TRACE("(%p)->(HWND=%p,%p,%s,%p,%p,%p)\n", This,
          hwndOwner, pbc, debugstr_w(lpszDisplayName), pchEaten, ppidl, pdwAttributes);

    if (!ppidl || !lpszDisplayName || !lpszDisplayName[0]) return E_INVALIDARG;
    *ppidl = NULL;

    LoadStringW(shell32_hInstance, IDS_PRINTER_ADD_NAME, add_name, ARRAY_SIZE(add_name));
    if (!wcsicmp(lpszDisplayName, add_name))
    {
        pidl = create_printer_pidl(TRUE, add_name);
    }
    else
    {
        BOOL found;
        ensure_printer_cache_loaded(This);
        EnterCriticalSection(&This->cache_cs);
        found = (find_cached_printer_locked(This, lpszDisplayName) != NULL);
        LeaveCriticalSection(&This->cache_cs);
        if (found)
            pidl = create_printer_pidl(FALSE, lpszDisplayName);
    }

    if (!pidl) return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    *ppidl = pidl;
    if (pchEaten) *pchEaten = wcslen(lpszDisplayName);
    if (pdwAttributes && *pdwAttributes)
        IShellFolder2_GetAttributesOf(iface, 1, (LPCITEMIDLIST *)&pidl, pdwAttributes);
    return S_OK;
}

static HRESULT WINAPI IShellFolder_Printers_fnEnumObjects (IShellFolder2 *iface,
               HWND hwndOwner, DWORD dwFlags, LPENUMIDLIST *ppEnumIDList)
{
    IPrintersFolderImpl *This = impl_from_IShellFolder2(iface);
    IEnumIDListImpl *list;

    TRACE("(%p)->(HWND=%p flags=0x%08lx pplist=%p)\n", This,
          hwndOwner, dwFlags, ppEnumIDList);

    if (!ppEnumIDList) return E_INVALIDARG;
    *ppEnumIDList = NULL;

    if (!(list = IEnumIDList_Constructor()))
        return E_OUTOFMEMORY;

    if (dwFlags & SHCONTF_NONFOLDERS)
    {
        WCHAR add_name[128];
        LPITEMIDLIST pidl;
        DWORD i;

        LoadStringW(shell32_hInstance, IDS_PRINTER_ADD_NAME, add_name, ARRAY_SIZE(add_name));
        pidl = create_printer_pidl(TRUE, add_name);
        /* the list keeps the item */
        if (pidl && !AddToEnumList(list, pidl)) SHFree(pidl);

        refresh_printer_cache(This);

        EnterCriticalSection(&This->cache_cs);
        for (i = 0; i < This->cache.count; i++)
        {
            const WCHAR *name = This->cache.info[i].pPrinterName;
            if (!name || !name[0]) continue;
            pidl = create_printer_pidl(FALSE, name);
            if (pidl && !AddToEnumList(list, pidl)) SHFree(pidl);
        }
        LeaveCriticalSection(&This->cache_cs);
    }

    *ppEnumIDList = &list->IEnumIDList_iface;
    return S_OK;
}

static HRESULT WINAPI IShellFolder_Printers_fnBindToObject (IShellFolder2 *iface,
               LPCITEMIDLIST pidl, LPBC pbcReserved, REFIID riid, LPVOID *ppvOut)
{
    IPrintersFolderImpl *This = impl_from_IShellFolder2(iface);
    FIXME("(%p)->(pidl=%p,%p,%s,%p) stub\n", This,
          pidl, pbcReserved, shdebugstr_guid (riid), ppvOut);
    if (ppvOut) *ppvOut = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI IShellFolder_Printers_fnBindToStorage (IShellFolder2 * iface,
               LPCITEMIDLIST pidl, LPBC pbcReserved, REFIID riid, LPVOID *ppvOut)
{
    IPrintersFolderImpl *This = impl_from_IShellFolder2(iface);

    FIXME("(%p)->(pidl=%p,%p,%s,%p) stub\n", This,
          pidl, pbcReserved, shdebugstr_guid (riid), ppvOut);

    if (ppvOut) *ppvOut = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI IShellFolder_Printers_fnCompareIDs(IShellFolder2 *iface,
               LPARAM lParam, LPCITEMIDLIST pidl1, LPCITEMIDLIST pidl2)
{
    IPrintersFolderImpl *This = impl_from_IShellFolder2(iface);
    const printer_pidl_t *p1 = get_printer_pidl(pidl1);
    const printer_pidl_t *p2 = get_printer_pidl(pidl2);
    int col = LOWORD(lParam);
    int cmp = 0;

    if (!p1 && !p2) return MAKE_HRESULT(SEVERITY_SUCCESS, 0, 0);
    if (!p1) return MAKE_HRESULT(SEVERITY_SUCCESS, 0, (USHORT)-1);
    if (!p2) return MAKE_HRESULT(SEVERITY_SUCCESS, 0, 1);

    /* "Add a printer" always sorts first */
    if (p1->is_add_printer != p2->is_add_printer)
        return MAKE_HRESULT(SEVERITY_SUCCESS, 0, p1->is_add_printer ? (USHORT)-1 : 1);

    if (col == 0)
    {
        cmp = wcsicmp(p1->name, p2->name);
    }
    else
    {
        const PRINTER_INFO_2W *pi1, *pi2;
        DWORD jobs1 = 0, jobs2 = 0, status1 = 0, status2 = 0;
        BOOL have1, have2;
        WCHAR def_name[256];

        ensure_printer_cache_loaded(This);

        if (col == 2)
        {
            WCHAR s1[256], s2[256];

            EnterCriticalSection(&This->cache_cs);
            pi1 = find_cached_printer_locked(This, p1->name);
            pi2 = find_cached_printer_locked(This, p2->name);
            have1 = (pi1 != NULL);
            have2 = (pi2 != NULL);
            if (pi1) status1 = pi1->Status;
            if (pi2) status2 = pi2->Status;
            lstrcpynW(def_name, This->cache.default_name, ARRAY_SIZE(def_name));
            LeaveCriticalSection(&This->cache_cs);

            s1[0] = s2[0] = 0;
            if (have1) format_status_text(p1->name, def_name, status1, s1, ARRAY_SIZE(s1));
            if (have2) format_status_text(p2->name, def_name, status2, s2, ARRAY_SIZE(s2));
            cmp = wcsicmp(s1, s2);
        }
        else
        {
            EnterCriticalSection(&This->cache_cs);
            pi1 = find_cached_printer_locked(This, p1->name);
            pi2 = find_cached_printer_locked(This, p2->name);
            switch (col)
            {
            case 1:
                if (pi1) jobs1 = pi1->cJobs;
                if (pi2) jobs2 = pi2->cJobs;
                cmp = (jobs1 < jobs2) ? -1 : (jobs1 > jobs2 ? 1 : 0);
                break;
            case 3:
                cmp = wcsicmp(pi1 && pi1->pComment ? pi1->pComment : L"",
                              pi2 && pi2->pComment ? pi2->pComment : L"");
                break;
            case 4:
                cmp = wcsicmp(pi1 && pi1->pLocation ? pi1->pLocation : L"",
                              pi2 && pi2->pLocation ? pi2->pLocation : L"");
                break;
            case 5:
                cmp = wcsicmp(pi1 && pi1->pDriverName ? pi1->pDriverName : L"",
                              pi2 && pi2->pDriverName ? pi2->pDriverName : L"");
                break;
            default:
                cmp = 0;
                break;
            }
            LeaveCriticalSection(&This->cache_cs);
        }
        if (cmp == 0) cmp = wcsicmp(p1->name, p2->name);
    }

    if (cmp < 0) return MAKE_HRESULT(SEVERITY_SUCCESS, 0, (USHORT)-1);
    if (cmp > 0) return MAKE_HRESULT(SEVERITY_SUCCESS, 0, 1);
    return MAKE_HRESULT(SEVERITY_SUCCESS, 0, 0);
}

static HRESULT WINAPI IShellFolder_Printers_fnCreateViewObject(IShellFolder2 *iface,
               HWND hwndOwner, REFIID riid, LPVOID *ppvOut)
{
    IPrintersFolderImpl *This = impl_from_IShellFolder2(iface);
    HRESULT hr = E_NOTIMPL;

    TRACE("(%p)->(hwnd=%p,%s,%p)\n", This,
          hwndOwner, shdebugstr_guid (riid), ppvOut);

    if (!ppvOut)
        return E_INVALIDARG;

    *ppvOut = NULL;

    if (IsEqualIID (riid, &IID_IShellView))
    {
        IShellView *pShellView = IShellView_Constructor ((IShellFolder *) iface);
        if (pShellView)
        {
            hr = IShellView_QueryInterface (pShellView, riid, ppvOut);
            IShellView_Release (pShellView);
        }
    }
    else
    {
        FIXME("unsupported interface %s\n", shdebugstr_guid (riid));
        hr = E_NOINTERFACE;
    }

    return hr;
}

static HRESULT WINAPI IShellFolder_Printers_fnGetAttributesOf (IShellFolder2 * iface,
                UINT cidl, LPCITEMIDLIST * apidl, DWORD * rgfInOut)
{
    IPrintersFolderImpl *This = impl_from_IShellFolder2(iface);
    UINT i;
    DWORD attrs;

    TRACE("(%p)->(cidl=%d apidl=%p mask=%p (0x%08lx))\n",
           This, cidl, apidl, rgfInOut, rgfInOut ? *rgfInOut : 0);

    if (!rgfInOut) return E_INVALIDARG;
    if (cidl && !apidl) return E_INVALIDARG;

    if (*rgfInOut == 0) *rgfInOut = ~0u;

    if (!cidl)
    {
        *rgfInOut &= SFGAO_FOLDER | SFGAO_CANLINK;
        return S_OK;
    }

    for (i = 0; i < cidl; i++)
    {
        const printer_pidl_t *data = get_printer_pidl(apidl[i]);
        if (!data)
        {
            *rgfInOut = 0;
            return E_INVALIDARG;
        }
        if (data->is_add_printer)
        {
            attrs = SFGAO_CANLINK;
        }
        else
        {
            /* CUPS does not support renaming queues in-place, so omit SFGAO_CANRENAME. */
            attrs = SFGAO_HASPROPSHEET | SFGAO_CANDELETE | SFGAO_CANLINK;
            if (*rgfInOut & SFGAO_VALIDATE)
            {
                BOOL found;
                ensure_printer_cache_loaded(This);
                EnterCriticalSection(&This->cache_cs);
                found = (find_cached_printer_locked(This, data->name) != NULL);
                LeaveCriticalSection(&This->cache_cs);
                if (!found)
                {
                    *rgfInOut = 0;
                    return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
                }
                attrs |= SFGAO_VALIDATE;
            }
        }
        *rgfInOut &= attrs;
    }
    return S_OK;
}

static HRESULT WINAPI IShellFolder_Printers_fnGetUIObjectOf (IShellFolder2 * iface,
                HWND hwndOwner, UINT cidl, LPCITEMIDLIST * apidl, REFIID riid,
                UINT * prgfInOut, LPVOID * ppvOut)
{
    IPrintersFolderImpl *This = impl_from_IShellFolder2(iface);
    const printer_pidl_t *data;

    TRACE("(%p)->(%p,%u,apidl=%p,%s,%p,%p)\n", This,
          hwndOwner, cidl, apidl, shdebugstr_guid (riid), prgfInOut, ppvOut);

    if (!ppvOut) return E_INVALIDARG;
    *ppvOut = NULL;
    if (!cidl || !apidl || !apidl[0]) return E_INVALIDARG;

    data = get_printer_pidl(apidl[0]);
    if (!data) return E_INVALIDARG;

    if (IsEqualIID(riid, &IID_IContextMenu) && cidl == 1)
        return create_printer_context_menu(This, apidl[0], data, riid, ppvOut);

    if ((IsEqualIID(riid, &IID_IExtractIconW) || IsEqualIID(riid, &IID_IExtractIconA)) && cidl == 1)
        return create_printer_extract_icon(This, data, riid, ppvOut);

    if (IsEqualIID(riid, &IID_IDataObject))
    {
        UINT i;
        IDataObject *obj;

        for (i = 0; i < cidl; i++)
        {
            if (!get_printer_pidl(apidl[i])) return E_INVALIDARG;
        }
        obj = IDataObject_Constructor(hwndOwner, This->pidl, apidl, cidl);
        if (!obj) return E_OUTOFMEMORY;
        *ppvOut = obj;
        return S_OK;
    }

    return E_NOINTERFACE;
}

static HRESULT WINAPI IShellFolder_Printers_fnGetDisplayNameOf (IShellFolder2 *iface,
               LPCITEMIDLIST pidl, DWORD dwFlags, LPSTRRET strRet)
{
    IPrintersFolderImpl *This = impl_from_IShellFolder2(iface);
    const printer_pidl_t *data;

    TRACE("(%p)->(pidl=%p,0x%08lx,%p)\n", This, pidl, dwFlags, strRet);

    if (!strRet || !pidl) return E_INVALIDARG;
    data = get_printer_pidl(pidl);
    if (!data) return E_INVALIDARG;

    return set_strret_wstr(strRet, data->name);
}

static HRESULT WINAPI IShellFolder_Printers_fnSetNameOf (
               IShellFolder2 * iface, HWND hwndOwner, LPCITEMIDLIST pidl,
               LPCOLESTR lpName, DWORD dwFlags, LPITEMIDLIST * pPidlOut)
{
    IPrintersFolderImpl *This = impl_from_IShellFolder2(iface);
    TRACE ("(%p)->(%p,pidl=%p,%s,%lu,%p)\n", This,
           hwndOwner, pidl, debugstr_w (lpName), dwFlags, pPidlOut);
    if (pPidlOut) *pPidlOut = NULL;
    return E_FAIL;
}

static HRESULT WINAPI IShellFolder_Printers_fnGetDefaultSearchGUID(IShellFolder2 *iface, GUID *guid)
{
    IPrintersFolderImpl *This = impl_from_IShellFolder2(iface);
    TRACE("(%p)->(%p)\n", This, guid);
    return E_NOTIMPL;
}

static HRESULT WINAPI IShellFolder_Printers_fnEnumSearches (
               IShellFolder2 * iface, IEnumExtraSearch ** ppenum)
{
    IPrintersFolderImpl *This = impl_from_IShellFolder2(iface);
    FIXME ("(%p) stub\n", This);
    return E_NOTIMPL;
}

static HRESULT WINAPI IShellFolder_Printers_fnGetDefaultColumn(IShellFolder2 *iface, DWORD reserved,
        ULONG *sort, ULONG *display)
{
    IPrintersFolderImpl *This = impl_from_IShellFolder2(iface);

    TRACE("(%p)->(%#lx, %p, %p)\n", This, reserved, sort, display);

    return E_NOTIMPL;
}

static HRESULT WINAPI IShellFolder_Printers_fnGetDefaultColumnState (
               IShellFolder2 *iface, UINT iColumn, DWORD *pcsFlags)
{
    IPrintersFolderImpl *This = impl_from_IShellFolder2(iface);

    TRACE("(%p)->(%d %p)\n", This, iColumn, pcsFlags);

    if (iColumn >= ARRAY_SIZE(printers_header))
        return E_INVALIDARG;

    *pcsFlags = printers_header[iColumn].pcsFlags;

    return S_OK;
}

static HRESULT WINAPI IShellFolder_Printers_fnGetDetailsEx (IShellFolder2 * iface,
               LPCITEMIDLIST pidl, const SHCOLUMNID * pscid, VARIANT * pv)
{
    IPrintersFolderImpl *This = impl_from_IShellFolder2(iface);
    FIXME ("(%p) stub\n", This);
    return E_NOTIMPL;
}

static HRESULT WINAPI IShellFolder_Printers_fnGetDetailsOf (IShellFolder2 *iface,
               LPCITEMIDLIST pidl, UINT iColumn, SHELLDETAILS *psd)
{
    IPrintersFolderImpl *This = impl_from_IShellFolder2(iface);
    const printer_pidl_t *data;
    const PRINTER_INFO_2W *pi2;
    WCHAR buf[256];
    HRESULT hr = S_OK;

    TRACE("(%p)->(%p %i %p)\n", This, pidl, iColumn, psd);

    if (iColumn >= ARRAY_SIZE(printers_header))
        return E_NOTIMPL;

    if (!pidl)
        return SHELL32_GetColumnDetails(printers_header, iColumn, psd);

    data = get_printer_pidl(pidl);
    if (!data) return E_INVALIDARG;

    psd->fmt = printers_header[iColumn].fmt;
    psd->cxChar = printers_header[iColumn].cxChar;

    if (data->is_add_printer)
    {
        if (iColumn == 0)
            return set_strret_wstr(&psd->str, data->name);
        if (iColumn == 3)
        {
            LoadStringW(shell32_hInstance, IDS_PRINTER_ADD_DESC, buf, ARRAY_SIZE(buf));
            return set_strret_wstr(&psd->str, buf);
        }
        return set_strret_wstr(&psd->str, L"");
    }

    if (iColumn == 0)
        return set_strret_wstr(&psd->str, data->name);

    ensure_printer_cache_loaded(This);

    if (iColumn == 2)
    {
        DWORD status;
        BOOL found;
        WCHAR def_name[256];

        EnterCriticalSection(&This->cache_cs);
        pi2 = find_cached_printer_locked(This, data->name);
        found = (pi2 != NULL);
        status = pi2 ? pi2->Status : 0;
        lstrcpynW(def_name, This->cache.default_name, ARRAY_SIZE(def_name));
        LeaveCriticalSection(&This->cache_cs);

        if (!found) return set_strret_wstr(&psd->str, L"");
        format_status_text(data->name, def_name, status, buf, ARRAY_SIZE(buf));
        return set_strret_wstr(&psd->str, buf);
    }

    EnterCriticalSection(&This->cache_cs);
    pi2 = find_cached_printer_locked(This, data->name);
    if (!pi2)
    {
        LeaveCriticalSection(&This->cache_cs);
        return set_strret_wstr(&psd->str, L"");
    }

    switch (iColumn)
    {
    case 1:
        swprintf(buf, ARRAY_SIZE(buf), L"%lu", pi2->cJobs);
        hr = set_strret_wstr(&psd->str, buf);
        break;
    case 3:
        hr = set_strret_wstr(&psd->str, pi2->pComment);
        break;
    case 4:
        hr = set_strret_wstr(&psd->str, pi2->pLocation);
        break;
    case 5:
        hr = set_strret_wstr(&psd->str, pi2->pDriverName);
        break;
    }

    LeaveCriticalSection(&This->cache_cs);
    return hr;
}

static HRESULT WINAPI IShellFolder_Printers_fnMapColumnToSCID (IShellFolder2 *iface, UINT column, SHCOLUMNID *scid)
{
    IPrintersFolderImpl *This = impl_from_IShellFolder2(iface);

    TRACE("(%p)->(%u %p)\n", This, column, scid);

    if (column >= ARRAY_SIZE(printers_header))
        return E_INVALIDARG;

    return shellfolder_map_column_to_scid(printers_header, column, scid);
}

static const IShellFolder2Vtbl vtbl_ShellFolder2 =
{
    /* IUnknown */
    IShellFolder_Printers_fnQueryInterface,
    IShellFolder_Printers_fnAddRef,
    IShellFolder_Printers_fnRelease,
    /* IShellFolder */
    IShellFolder_Printers_fnParseDisplayName,
    IShellFolder_Printers_fnEnumObjects,
    IShellFolder_Printers_fnBindToObject,
    IShellFolder_Printers_fnBindToStorage,
    IShellFolder_Printers_fnCompareIDs,
    IShellFolder_Printers_fnCreateViewObject,
    IShellFolder_Printers_fnGetAttributesOf,
    IShellFolder_Printers_fnGetUIObjectOf,
    IShellFolder_Printers_fnGetDisplayNameOf,
    IShellFolder_Printers_fnSetNameOf,
    /* IShellFolder2 */
    IShellFolder_Printers_fnGetDefaultSearchGUID,
    IShellFolder_Printers_fnEnumSearches,
    IShellFolder_Printers_fnGetDefaultColumn,
    IShellFolder_Printers_fnGetDefaultColumnState,
    IShellFolder_Printers_fnGetDetailsEx,
    IShellFolder_Printers_fnGetDetailsOf,
    IShellFolder_Printers_fnMapColumnToSCID
};

/*** IPersistFolder2 ***/
static HRESULT WINAPI IPersistFolder2_Printers_fnQueryInterface(IPersistFolder2 * iface,
               REFIID iid, LPVOID * ppvObj)
{
    IPrintersFolderImpl *This = impl_from_IPersistFolder2(iface);
    return IShellFolder2_QueryInterface(&This->IShellFolder2_iface, iid, ppvObj);
}

static ULONG WINAPI IPersistFolder2_Printers_fnAddRef(IPersistFolder2 *iface)
{
    IPrintersFolderImpl *This = impl_from_IPersistFolder2(iface);
    return IShellFolder2_AddRef(&This->IShellFolder2_iface);
}

static ULONG WINAPI IPersistFolder2_Printers_fnRelease(IPersistFolder2 *iface)
{
    IPrintersFolderImpl *This = impl_from_IPersistFolder2(iface);
    return IShellFolder2_Release(&This->IShellFolder2_iface);
}

static HRESULT WINAPI IPersistFolder2_Printers_fnGetClassID(IPersistFolder2 *iface, CLSID *classId)
{
    IPrintersFolderImpl *This = impl_from_IPersistFolder2(iface);

    TRACE("(%p)->(%p)\n", This, classId);

    if (!classId)
        return E_POINTER;

    *classId = CLSID_Printers;
    return S_OK;
}

static HRESULT WINAPI IPersistFolder2_Printers_fnInitialize(IPersistFolder2 *iface, LPCITEMIDLIST pidl)
{
    IPrintersFolderImpl *This = impl_from_IPersistFolder2(iface);

    TRACE("(%p)->(%p)\n", This, pidl);

    SHFree(This->pidl);
    This->pidl = ILClone(pidl);

    return S_OK;
}

static HRESULT WINAPI IPersistFolder2_Printers_fnGetCurFolder(IPersistFolder2 *iface, LPITEMIDLIST *pidl)
{
    IPrintersFolderImpl *This = impl_from_IPersistFolder2(iface);

    TRACE("(%p)->(%p)\n", This, pidl);

    if (!pidl) return E_POINTER;
    *pidl = ILClone(This->pidl);

    return *pidl ? S_OK : S_FALSE;
}

static const IPersistFolder2Vtbl vtbl_PersistFolder2 =
{
    IPersistFolder2_Printers_fnQueryInterface,
    IPersistFolder2_Printers_fnAddRef,
    IPersistFolder2_Printers_fnRelease,
    IPersistFolder2_Printers_fnGetClassID,
    IPersistFolder2_Printers_fnInitialize,
    IPersistFolder2_Printers_fnGetCurFolder
};

HRESULT WINAPI Printers_Constructor(IUnknown * pUnkOuter, REFIID riid, LPVOID * ppv)
{
    IPrintersFolderImpl *sf;

    TRACE("unkOut=%p %s\n", pUnkOuter, shdebugstr_guid (riid));

    if (!ppv)
        return E_POINTER;
    if (pUnkOuter)
        return CLASS_E_NOAGGREGATION;

    sf = LocalAlloc(LMEM_FIXED | LMEM_ZEROINIT, sizeof(IPrintersFolderImpl));
    if (!sf)
        return E_OUTOFMEMORY;

    sf->ref = 0;
    sf->pidl = NULL;
    InitializeCriticalSection(&sf->cache_cs);
    sf->IShellFolder2_iface.lpVtbl = &vtbl_ShellFolder2;
    sf->IPersistFolder2_iface.lpVtbl = &vtbl_PersistFolder2;

    if (IShellFolder2_QueryInterface(&sf->IShellFolder2_iface, riid, ppv) != S_OK)
    {
        IShellFolder2_Release(&sf->IShellFolder2_iface);
        return E_NOINTERFACE;
    }

    TRACE("--(%p)\n", sf);
    return S_OK;
}

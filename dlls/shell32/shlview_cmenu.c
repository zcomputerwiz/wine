/*
 *	IContextMenu for items in the shellview
 *
 * Copyright 1998-2000 Juergen Schmied <juergen.schmied@debitel.net>,
 *                                     <juergen.schmied@metronet.de>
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

#define COBJMACROS
#include "winerror.h"

#include "windef.h"
#include "winbase.h"
#include "wingdi.h"
#include "winternl.h"
#include "pidl.h"
#include "shlobj.h"
#include "winreg.h"
#include "prsht.h"

#include "shell32_main.h"
#include "shellfolder.h"

#include "shresdef.h"
#include "shlwapi.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(shell);

#define FCIDM_BASE 0x7000

#define VERB_ID_OFFSET 0x200

#define SENDTO_ID_OFFSET 0x300

#define OPENWITH_ID_OFFSET 0x380

/* Open With takes at most 32 programs, Choose Program and its submenu's own item: Open With and Send To are added
 * only when the caller's range reaches here */
#define EXTRA_ID_END (OPENWITH_ID_OFFSET + 0x40)

enum send_to_kind { SEND_TO_SHORTCUT, SEND_TO_COPY, SEND_TO_PROGRAM };

struct send_to
{
    WCHAR *text;
    WCHAR *path;   /* folder to copy to, folder for shortcuts or program to run */
    enum send_to_kind kind;
};

struct verb
{
    WCHAR *desc;
    WCHAR *verb;
};

typedef struct
{
    IContextMenu3 IContextMenu3_iface;
    IShellExtInit IShellExtInit_iface;
    IObjectWithSite IObjectWithSite_iface;
    LONG ref;

    IShellFolder* parent;

    struct verb *verbs;
    size_t verb_count;
    WCHAR filetype[MAX_PATH];

    /* item menu data */
    LPITEMIDLIST  pidl;  /* root pidl */
    LPITEMIDLIST *apidl; /* array of child pidls */
    UINT cidl;

    /* Send To targets of the item menu */
    struct send_to *send_to;
    UINT send_to_count;

    /* Open With of a single file */
    struct open_with_menu *open_with;

    /* background menu data */
    BOOL desktop;
    IContextMenu3 *new_menu;  /* its New submenu */
} ContextMenu;

static inline ContextMenu *impl_from_IContextMenu3(IContextMenu3 *iface)
{
    return CONTAINING_RECORD(iface, ContextMenu, IContextMenu3_iface);
}

static inline ContextMenu *impl_from_IShellExtInit(IShellExtInit *iface)
{
    return CONTAINING_RECORD(iface, ContextMenu, IShellExtInit_iface);
}

static inline ContextMenu *impl_from_IObjectWithSite(IObjectWithSite *iface)
{
    return CONTAINING_RECORD(iface, ContextMenu, IObjectWithSite_iface);
}

static HRESULT WINAPI ContextMenu_QueryInterface(IContextMenu3 *iface, REFIID riid, LPVOID *ppvObj)
{
    ContextMenu *This = impl_from_IContextMenu3(iface);

    TRACE("(%p)->(%s %p)\n", This, debugstr_guid(riid), ppvObj);

    *ppvObj = NULL;

    if (IsEqualIID(riid, &IID_IUnknown)      ||
        IsEqualIID(riid, &IID_IContextMenu)  ||
        IsEqualIID(riid, &IID_IContextMenu2) ||
        IsEqualIID(riid, &IID_IContextMenu3))
    {
        *ppvObj = &This->IContextMenu3_iface;
    }
    else if (IsEqualIID(riid, &IID_IShellExtInit))
    {
        *ppvObj = &This->IShellExtInit_iface;
    }
    else if (IsEqualIID(riid, &IID_IObjectWithSite))
    {
        *ppvObj = &This->IObjectWithSite_iface;
    }

    if(*ppvObj)
    {
        IContextMenu3_AddRef(iface);
        return S_OK;
    }

    TRACE("-- Interface: E_NOINTERFACE\n");
    return E_NOINTERFACE;
}

static ULONG WINAPI ContextMenu_AddRef(IContextMenu3 *iface)
{
    ContextMenu *This = impl_from_IContextMenu3(iface);
    ULONG ref = InterlockedIncrement(&This->ref);
    TRACE("(%p)->(%lu)\n", This, ref);
    return ref;
}

static ULONG WINAPI ContextMenu_Release(IContextMenu3 *iface)
{
    ContextMenu *This = impl_from_IContextMenu3(iface);
    ULONG ref = InterlockedDecrement(&This->ref);

    TRACE("(%p)->(%lu)\n", This, ref);

    if (!ref)
    {
        if(This->parent)
            IShellFolder_Release(This->parent);

        SHFree(This->pidl);
        _ILFreeaPidl(This->apidl, This->cidl);
        if (This->new_menu) IContextMenu3_Release(This->new_menu);
        for (unsigned int i = 0; i < This->send_to_count; ++i)
        {
            free(This->send_to[i].text);
            free(This->send_to[i].path);
        }
        free(This->send_to);
        open_with_menu_free(This->open_with);

        for (unsigned int i = 0; i < This->verb_count; ++i)
        {
            free(This->verbs[i].desc);
            free(This->verbs[i].verb);
        }
        free(This->verbs);
        free(This);
    }

    return ref;
}

/* files on the clipboard, cut or copied by a shell view or dragged out of another program */
static BOOL clipboard_has_files(void)
{
    IDataObject *data;
    FORMATETC format;
    BOOL ret;

    if (FAILED(OleGetClipboard(&data)))
        return FALSE;
    InitFormatEtc(format, RegisterClipboardFormatW(CFSTR_SHELLIDLISTW), TYMED_HGLOBAL);
    ret = SUCCEEDED(IDataObject_QueryGetData(data, &format));
    if (!ret)
    {
        InitFormatEtc(format, CF_HDROP, TYMED_HGLOBAL);
        ret = SUCCEEDED(IDataObject_QueryGetData(data, &format));
    }
    IDataObject_Release(data);
    return ret;
}

static BOOL can_paste(const ITEMIDLIST *dst_pidl)
{
    return (_ILIsFolder(dst_pidl) || _ILIsDrive(dst_pidl)) && clipboard_has_files();
}

static UINT max_menu_id(HMENU hmenu, UINT offset, UINT last)
{
    int i;
    UINT max_id = 0;

    for (i = GetMenuItemCount(hmenu) - 1; i >= 0; i--)
    {
        MENUITEMINFOW item;
        memset(&item, 0, sizeof(MENUITEMINFOW));
        item.cbSize = sizeof(MENUITEMINFOW);
        item.fMask =  MIIM_ID | MIIM_SUBMENU | MIIM_TYPE;
        if (!GetMenuItemInfoW(hmenu, i, TRUE, &item))
            continue;
        if (!(item.fType & MFT_SEPARATOR))
        {
            if (item.hSubMenu)
            {
                UINT submenu_max_id = max_menu_id(item.hSubMenu, offset, last);
                if (max_id < submenu_max_id)
                    max_id = submenu_max_id;
            }
            if (item.wID + offset <= last)
            {
                if (max_id <= item.wID + offset)
                    max_id = item.wID + offset + 1;
            }
        }
    }
    return max_id;
}

static void add_send_to_menu(ContextMenu *This, HMENU hmenu, UINT pos, UINT first);

/* file system path of the first item */
static BOOL get_item_path(ContextMenu *This, WCHAR *path)
{
    ITEMIDLIST *pidl = ILCombine(This->pidl, This->apidl[0]);
    BOOL ret = pidl && SHGetPathFromIDListW(pidl, path);

    ILFree(pidl);
    return ret;
}
static void do_send_to(ContextMenu *This, HWND hwnd, UINT index);

static HRESULT WINAPI ItemMenu_QueryContextMenu(
	IContextMenu3 *iface,
	HMENU hmenu,
	UINT indexMenu,
	UINT idCmdFirst,
	UINT idCmdLast,
	UINT uFlags)
{
    ContextMenu *This = impl_from_IContextMenu3(iface);
    MENUITEMINFOW mi;
    WCHAR path[MAX_PATH];
    INT uIDMax;
    UINT pos;
    BOOL extra;

    TRACE("(%p)->(%p %d 0x%x 0x%x 0x%x )\n", This, hmenu, indexMenu, idCmdFirst, idCmdLast, uFlags);

    if(!(CMF_DEFAULTONLY & uFlags) && This->cidl > 0)
    {
        HMENU hmenures = LoadMenuW(shell32_hInstance, MAKEINTRESOURCEW(MENU_SHV_FILE));

        Shell_MergeMenus(hmenu, GetSubMenu(hmenures, 0), indexMenu, idCmdFirst - FCIDM_BASE, idCmdLast, MM_SUBMENUSHAVEIDS);
        uIDMax = max_menu_id(GetSubMenu(hmenures, 0), idCmdFirst - FCIDM_BASE, idCmdLast);

        DestroyMenu(hmenures);

        for (size_t i = 0; i < This->verb_count; ++i)
        {
            mi.cbSize = sizeof(mi);
            mi.fMask = MIIM_ID | MIIM_FTYPE | MIIM_STATE | MIIM_STRING;
            mi.dwTypeData = This->verbs[i].desc;
            mi.fState = MFS_ENABLED;
            mi.wID = idCmdFirst + VERB_ID_OFFSET + i;
            mi.fType = MFT_STRING;
            InsertMenuItemW(hmenu, i, MF_BYPOSITION, &mi);
            uIDMax = max(uIDMax, mi.wID + 1);
        }
        if (This->verb_count)
        {
            mi.cbSize = sizeof(mi);
            mi.fMask = MIIM_FTYPE;
            mi.fType = MFT_SEPARATOR;
            InsertMenuItemW(hmenu, This->verb_count, MF_BYPOSITION, &mi);
        }

        extra = idCmdLast >= idCmdFirst && idCmdLast - idCmdFirst >= EXTRA_ID_END;

        /* Windows XP: Open With after the verbs of a single file */
        if (extra && This->cidl == 1 && !This->open_with && !_ILIsFolder(This->apidl[0]) && get_item_path(This, path))
        {
            This->open_with = open_with_menu_add(hmenu, This->verb_count, idCmdFirst + OPENWITH_ID_OFFSET, path);
            /* its commands and its submenu's own item (open_with_menu_add) */
            uIDMax = max(uIDMax, idCmdFirst + OPENWITH_ID_OFFSET + open_with_menu_count(This->open_with) + 1);
        }

        /* Windows XP: Send To and a separator after the verbs */
        pos = This->verb_count + (This->open_with ? 1 : 0);
        if (extra) add_send_to_menu(This, hmenu, pos ? pos + 1 : 0, idCmdFirst);
        if (This->send_to_count)  /* its commands and its submenu's own item (add_send_to_menu) */
            uIDMax = max(uIDMax, idCmdFirst + SENDTO_ID_OFFSET + This->send_to_count + 1);

        SetMenuDefaultItem(hmenu, 0, MF_BYPOSITION);

        if(uFlags & ~CMF_CANRENAME)
            RemoveMenu(hmenu, FCIDM_SHVIEW_RENAME - FCIDM_BASE + idCmdFirst, MF_BYCOMMAND);
        else
        {
            UINT enable = MF_BYCOMMAND;

            /* can't rename more than one item at a time*/
            if (!This->apidl || This->cidl > 1)
                enable |= MFS_DISABLED;
            else
            {
                DWORD attr = SFGAO_CANRENAME;

                IShellFolder_GetAttributesOf(This->parent, 1, (LPCITEMIDLIST*)This->apidl, &attr);
                enable |= (attr & SFGAO_CANRENAME) ? MFS_ENABLED : MFS_DISABLED;
            }

            EnableMenuItem(hmenu, FCIDM_SHVIEW_RENAME - FCIDM_BASE + idCmdFirst, enable);
        }

        /* It's legal to paste into more than one pidl at once. In that case
         * the first is used and the rest are ignored. */
        if (!can_paste(This->apidl[0]))
            RemoveMenu(hmenu, FCIDM_SHVIEW_INSERT - FCIDM_BASE + idCmdFirst, MF_BYCOMMAND);

        return MAKE_HRESULT(SEVERITY_SUCCESS, 0, uIDMax-idCmdFirst);
    }
    return MAKE_HRESULT(SEVERITY_SUCCESS, 0, 0);
}

static void execute_verb(ContextMenu *menu, HWND hwnd, const WCHAR *verb)
{
    unsigned int i;

    /* When the default "open" verb is invoked on a folder inside a hosting shell browser
     * (e.g. the common file dialog), navigate the browser into the folder instead of handing
     * the "Folder" class open verb to ShellExecuteEx.
     */
    if (!wcsicmp(verb, L"open") && !wcsicmp(menu->filetype, L"Folder"))
    {
        IShellBrowser *browser = (IShellBrowser *)SendMessageA(hwnd, CWM_GETISHELLBROWSER, 0, 0);
        if (browser)
        {
            for (i = 0; i < menu->cidl; ++i)
            {
                SFGAOF attributes = SFGAO_FOLDER;

                if (SUCCEEDED(IShellFolder_GetAttributesOf(menu->parent, 1, (LPCITEMIDLIST *)&menu->apidl[i],
                              &attributes)) && (attributes & SFGAO_FOLDER))
                {
                    IShellBrowser_BrowseObject(browser, menu->apidl[i], SBSP_DEFBROWSER | SBSP_RELATIVE);
                    return;
                }
            }
        }
    }

    for (i = 0; i < menu->cidl; ++i)
    {
        LPITEMIDLIST abs_pidl = ILCombine(menu->pidl, menu->apidl[i]);
        SHELLEXECUTEINFOW info = {0};

        info.cbSize = sizeof(info);
        info.fMask = SEE_MASK_IDLIST | SEE_MASK_CLASSNAME;
        info.lpIDList = abs_pidl;
        info.lpClass = menu->filetype;
        info.hwnd = hwnd;
        info.nShow = SW_SHOWNORMAL;
        info.lpVerb = verb;
        ShellExecuteExW(&info);
        ILFree(abs_pidl);
    }
}

/**************************************************************************
 * DoDelete
 *
 * deletes the currently selected items
 */
static void DoDelete(ContextMenu *This)
{
    ISFHelper *helper;

    IShellFolder_QueryInterface(This->parent, &IID_ISFHelper, (void**)&helper);
    if (helper)
    {
        ISFHelper_DeleteItems(helper, This->cidl, (LPCITEMIDLIST*)This->apidl);
        ISFHelper_Release(helper);
    }
}

static void do_copy(ContextMenu *This, HWND hwnd, DWORD drop_effect)
{
    IDataObject *dataobject;

    if (SUCCEEDED(IShellFolder_GetUIObjectOf(This->parent, hwnd, This->cidl, (LPCITEMIDLIST*)This->apidl, &IID_IDataObject, 0, (void**)&dataobject)))
    {
        FORMATETC format;
        STGMEDIUM medium;
        DWORD *effect_ptr;
        HRESULT hr;

        InitFormatEtc(format, RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECTW), TYMED_HGLOBAL);
        medium.tymed = TYMED_HGLOBAL;
        medium.pUnkForRelease = NULL;
        if (!(medium.hGlobal = GlobalAlloc(GMEM_MOVEABLE, sizeof(DWORD))))
        {
            IDataObject_Release(dataobject);
            return;
        }
        effect_ptr = GlobalLock(medium.hGlobal);
        *effect_ptr = drop_effect;
        GlobalUnlock(medium.hGlobal);

        if (FAILED(hr = IDataObject_SetData(dataobject, &format, &medium, TRUE)))
            ERR("Failed to set data, hr %#lx.\n", hr);

        OleSetClipboard(dataobject);
        IDataObject_Release(dataobject);
    }
}

static HRESULT get_data_format(IDataObject *data, UINT cf, STGMEDIUM *medium)
{
    FORMATETC format;

    InitFormatEtc(format, cf, TYMED_HGLOBAL);
    return IDataObject_GetData(data, &format, medium);
}

static WCHAR *build_source_paths(ITEMIDLIST *root_pidl, ITEMIDLIST **pidls, unsigned int count)
{
    WCHAR root_path[MAX_PATH], pidl_path[MAX_PATH];
    size_t size = 1, pos = 0, root_len;
    WCHAR *paths;

    if (!SHGetPathFromIDListW(root_pidl, root_path))
    {
        ERR("Failed to get source root path.\n");
        return NULL;
    }
    root_len = wcslen(root_path);

    for (unsigned int i = 0; i < count; ++i)
    {
        if (!_ILIsValue(pidls[i]) && !_ILIsFolder(pidls[i]))
            ERR("Unexpected child pidl type.\n");

        _ILSimpleGetTextW(pidls[i], pidl_path, ARRAY_SIZE(pidl_path));
        size += root_len + 1 + wcslen(pidl_path) + 1;
    }

    paths = malloc(size * sizeof(WCHAR));

    for (unsigned int i = 0; i < count; ++i)
    {
        if (!_ILIsValue(pidls[i]) && !_ILIsFolder(pidls[i]))
            ERR("Unexpected child pidl type.\n");

        memcpy(paths + pos, root_path, root_len * sizeof(WCHAR));
        pos += root_len;
        paths[pos++] = '\\';
        _ILSimpleGetTextW(pidls[i], paths + pos, size - pos);
        pos += wcslen(paths + pos) + 1;
    }
    paths[pos++] = 0;

    return paths;
}

/* Copies pasted where their sources are get a new name ("Copy of ..."), as Windows Explorer does */
static void rename_copies_in_place(SHFILEOPSTRUCTW *op, const WCHAR *first_source)
{
    WCHAR dir[MAX_PATH];

    if (op->wFunc != FO_COPY) return;
    lstrcpynW(dir, first_source, MAX_PATH);
    PathRemoveFileSpecW(dir);
    if (!wcsicmp(dir, op->pTo)) op->fFlags |= FOF_RENAMEONCOLLISION;
}

/* the folder of a background menu */
static HRESULT get_parent_pidl(ContextMenu *This, ITEMIDLIST **pidl)
{
    IPersistFolder2 *persist;
    HRESULT hr;

    if (FAILED(hr = IShellFolder_QueryInterface(This->parent, &IID_IPersistFolder2, (void **)&persist))) return hr;
    hr = IPersistFolder2_GetCurFolder(persist, pidl);
    IPersistFolder2_Release(persist);
    return hr;
}

/* "Shortcut to name.lnk" in dir, then "Shortcut (2) to name.lnk" ..., as Windows Explorer names them */
HRESULT create_shortcut(const WCHAR *target, const WCHAR *dir)
{
    WCHAR base[MAX_PATH], format[64], name[MAX_PATH], path[MAX_PATH];
    IPersistFile *file;
    IShellLinkW *link;
    DWORD_PTR args[2];
    HRESULT hr;
    UINT n;

    {
        /* named as the item is shown: without a known extension that is hidden, "Local Disk (C:)" for a drive */
        SHFILEINFOW info;
        if (SHGetFileInfoW(target, 0, &info, sizeof(info), SHGFI_DISPLAYNAME) && info.szDisplayName[0])
            lstrcpynW(base, info.szDisplayName, MAX_PATH);
        else
        {
            lstrcpynW(base, PathFindFileNameW(target), MAX_PATH);
            PathRemoveBackslashW(base);
        }
    }
    for (n = 1;; n++)
    {
        if (n == 1000) return E_FAIL;
        LoadStringW(shell32_hInstance, n == 1 ? IDS_SHORTCUT_TO : IDS_SHORTCUT_N_TO, format, ARRAY_SIZE(format));
        args[0] = (DWORD_PTR)base;
        args[1] = n;
        if (!FormatMessageW(FORMAT_MESSAGE_FROM_STRING | FORMAT_MESSAGE_ARGUMENT_ARRAY, format, 0, 0,
                            name, ARRAY_SIZE(name) - 4, (va_list *)args))
            return E_FAIL;
        wcscat(name, L".lnk");
        if (!PathCombineW(path, dir, name)) return E_FAIL;
        if (!PathFileExistsW(path)) break;
    }

    if (FAILED(hr = CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, &IID_IShellLinkW, (void **)&link)))
        return hr;
    if (SUCCEEDED(hr = IShellLinkW_SetPath(link, target)) &&
        SUCCEEDED(hr = IShellLinkW_QueryInterface(link, &IID_IPersistFile, (void **)&file)))
    {
        hr = IPersistFile_Save(file, path, TRUE);
        IPersistFile_Release(file);
    }
    IShellLinkW_Release(link);
    if (SUCCEEDED(hr)) SHChangeNotify(SHCNE_CREATE, SHCNF_PATHW, path, NULL);
    return hr;
}

static void add_send_to(ContextMenu *This, const WCHAR *text, const WCHAR *path, enum send_to_kind kind)
{
    struct send_to *entry;

    /* the commands and the submenu's own item end before Open With's ids */
    if (This->send_to_count >= OPENWITH_ID_OFFSET - SENDTO_ID_OFFSET - 1) return;
    if (!(entry = realloc(This->send_to, (This->send_to_count + 1) * sizeof(*entry)))) return;
    This->send_to = entry;
    entry += This->send_to_count++;
    entry->text = wcsdup(text);
    entry->path = wcsdup(path);
    entry->kind = kind;
}

/* Send To, as on Windows XP: Desktop (create shortcut), My Documents, the shortcuts of the user's SendTo folder (to
 * folders or programs) and the removable drives with media.  Mail Recipient and Compressed (zipped) Folder have no
 * handler here. */
static void add_send_to_menu(ContextMenu *This, HMENU hmenu, UINT pos, UINT first)
{
    WCHAR path[MAX_PATH], text[MAX_PATH], pattern[MAX_PATH], target[MAX_PATH], drive[] = L"A:\\";
    MENUITEMINFOW item = { sizeof(item), MIIM_ID | MIIM_SUBMENU | MIIM_STRING };
    WIN32_FIND_DATAW data;
    SHFILEINFOW info;
    HANDLE find;
    HMENU submenu;
    UINT i;

    if (This->send_to_count || !This->cidl || !SHGetPathFromIDListW(This->pidl, path)) return;

    LoadStringW(shell32_hInstance, IDS_SEND_TO_DESKTOP, text, ARRAY_SIZE(text));
    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_DESKTOPDIRECTORY, NULL, SHGFP_TYPE_CURRENT, path)))
        add_send_to(This, text, path, SEND_TO_SHORTCUT);
    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_PERSONAL, NULL, SHGFP_TYPE_CURRENT, path)) &&
        SHGetFileInfoW(path, 0, &info, sizeof(info), SHGFI_DISPLAYNAME))
        add_send_to(This, info.szDisplayName, path, SEND_TO_COPY);

    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_SENDTO, NULL, SHGFP_TYPE_CURRENT, path)))
    {
        swprintf(pattern, ARRAY_SIZE(pattern), L"%s\\*.lnk", path);
        if ((find = FindFirstFileW(pattern, &data)) != INVALID_HANDLE_VALUE)
        {
            do
            {
                IShellLinkW *link;
                IPersistFile *file;

                swprintf(pattern, ARRAY_SIZE(pattern), L"%s\\%s", path, data.cFileName);
                if (FAILED(CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, &IID_IShellLinkW, (void **)&link)))
                    continue;
                target[0] = 0;
                if (SUCCEEDED(IShellLinkW_QueryInterface(link, &IID_IPersistFile, (void **)&file)))
                {
                    if (SUCCEEDED(IPersistFile_Load(file, pattern, STGM_READ)))
                        IShellLinkW_GetPath(link, target, MAX_PATH, NULL, 0);
                    IPersistFile_Release(file);
                }
                IShellLinkW_Release(link);
                if (!target[0]) continue;
                lstrcpynW(text, data.cFileName, MAX_PATH);
                PathRemoveExtensionW(text);
                add_send_to(This, text, target, PathIsDirectoryW(target) ? SEND_TO_COPY : SEND_TO_PROGRAM);
            } while (FindNextFileW(find, &data));
            FindClose(find);
        }
    }

    for (drive[0] = 'A'; drive[0] <= 'Z'; drive[0]++)
    {
        if (GetDriveTypeW(drive) != DRIVE_REMOVABLE || GetFileAttributesW(drive) == INVALID_FILE_ATTRIBUTES) continue;
        if (SHGetFileInfoW(drive, 0, &info, sizeof(info), SHGFI_DISPLAYNAME))
            add_send_to(This, info.szDisplayName, drive, SEND_TO_COPY);
    }

    if (!This->send_to_count) return;
    submenu = CreatePopupMenu();
    for (i = 0; i < This->send_to_count; i++)
        AppendMenuW(submenu, MF_STRING, first + SENDTO_ID_OFFSET + i, This->send_to[i].text);
    LoadStringW(shell32_hInstance, IDS_SEND_TO, text, ARRAY_SIZE(text));
    /* the submenu's own item takes the id after its commands: a context menu's items have ids in the caller's
     * range, as on Windows (shell32:shlfolder), never the submenu's handle */
    item.wID = first + SENDTO_ID_OFFSET + This->send_to_count;
    item.hSubMenu = submenu;
    item.dwTypeData = text;
    InsertMenuItemW(hmenu, pos, TRUE, &item);
    InsertMenuW(hmenu, pos + 1, MF_BYPOSITION | MF_SEPARATOR, 0, NULL);
}

static void do_send_to(ContextMenu *This, HWND hwnd, UINT index)
{
    const struct send_to *target = &This->send_to[index];
    WCHAR *paths, *p, *args;
    SHFILEOPSTRUCTW op = { 0 };
    size_t len = 0;

    if (!(paths = build_source_paths(This->pidl, This->apidl, This->cidl))) return;
    switch (target->kind)
    {
    case SEND_TO_SHORTCUT:
        for (p = paths; *p; p += wcslen(p) + 1) create_shortcut(p, target->path);
        break;
    case SEND_TO_COPY:
        op.hwnd = hwnd;
        op.wFunc = FO_COPY;
        op.pFrom = paths;
        op.pTo = target->path;
        op.fFlags = FOF_ALLOWUNDO;
        file_operation_on_items(&op);
        break;
    case SEND_TO_PROGRAM:
        /* the program gets the items as arguments */
        for (p = paths; *p; p += wcslen(p) + 1) len += wcslen(p) + 3;
        if ((args = calloc(len + 1, sizeof(WCHAR))))
        {
            for (p = paths; *p; p += wcslen(p) + 1)
            {
                if (args[0]) wcscat(args, L" ");
                wcscat(args, L"\"");
                wcscat(args, p);
                wcscat(args, L"\"");
            }
            ShellExecuteW(hwnd, NULL, target->path, args, NULL, SW_SHOWNORMAL);
            free(args);
        }
        break;
    }
    free(paths);
}

/* Create Shortcut: next to each selected item */
static void do_create_shortcuts(ContextMenu *menu)
{
    WCHAR dir[MAX_PATH], path[MAX_PATH];
    ITEMIDLIST *pidl;
    UINT i;

    if (!SHGetPathFromIDListW(menu->pidl, dir)) return;
    for (i = 0; i < menu->cidl; i++)
    {
        if (!(pidl = ILCombine(menu->pidl, menu->apidl[i]))) continue;
        if (SHGetPathFromIDListW(pidl, path)) create_shortcut(path, dir);
        ILFree(pidl);
    }
}

/* Paste Shortcut: shortcuts to the files on the clipboard, in the folder of the background menu */
static HRESULT do_paste_shortcut(ContextMenu *menu)
{
    WCHAR dir[MAX_PATH], *paths = NULL;
    const WCHAR *path;
    ITEMIDLIST *pidl;
    IDataObject *data;
    STGMEDIUM medium;
    HRESULT hr;

    if (FAILED(hr = get_parent_pidl(menu, &pidl))) return hr;
    if (!SHGetPathFromIDListW(pidl, dir)) { ILFree(pidl); return E_FAIL; }
    ILFree(pidl);
    if (FAILED(hr = OleGetClipboard(&data))) return hr;

    if (SUCCEEDED(hr = get_data_format(data, RegisterClipboardFormatW(CFSTR_SHELLIDLISTW), &medium)))
    {
        const CIDA *cida = GlobalLock(medium.hGlobal);
        ITEMIDLIST **pidls, *root_pidl;

        pidls = _ILCopyCidaToaPidl(&root_pidl, cida);
        paths = build_source_paths(root_pidl, pidls, cida->cidl);
        _ILFreeaPidl(pidls, cida->cidl);
        ILFree(root_pidl);
        GlobalUnlock(medium.hGlobal);
        ReleaseStgMedium(&medium);
        for (path = paths; path && *path; path += wcslen(path) + 1) create_shortcut(path, dir);
        free(paths);
    }
    else if (SUCCEEDED(hr = get_data_format(data, CF_HDROP, &medium)))
    {
        const DROPFILES *dropfiles = GlobalLock(medium.hGlobal);

        for (path = (const WCHAR *)((const char *)dropfiles + dropfiles->pFiles); *path; path += wcslen(path) + 1)
            create_shortcut(path, dir);
        GlobalUnlock(medium.hGlobal);
        ReleaseStgMedium(&medium);
    }
    IDataObject_Release(data);
    return hr;
}

static HRESULT do_paste(ContextMenu *menu, HWND hwnd)
{
    IPersistFolder2 *dst_persist;
    const DWORD *drop_effect;
    IShellFolder *dst_folder;
    WCHAR dst_path[MAX_PATH];
    SHFILEOPSTRUCTW op = {0};
    ITEMIDLIST *dst_pidl;
    IDataObject *data;
    HRESULT hr;
    STGMEDIUM medium;
    int ret;

    if (menu->cidl)
    {
        if (FAILED(hr = IShellFolder_BindToObject(menu->parent, menu->apidl[0],
                NULL, &IID_IShellFolder, (void **)&dst_folder)))
        {
            WARN("Failed to get destination folder, hr %#lx.\n", hr);
            return hr;
        }
    }
    else
    {
        dst_folder = menu->parent;
        IShellFolder_AddRef(dst_folder);
    }

    if (FAILED(hr = IShellFolder_QueryInterface(dst_folder, &IID_IPersistFolder2, (void **)&dst_persist)))
    {
        WARN("Failed to get IPersistFolder2, hr %#lx.\n", hr);
        return hr;
    }

    hr = IPersistFolder2_GetCurFolder(dst_persist, &dst_pidl);
    IPersistFolder2_Release(dst_persist);
    if (FAILED(hr))
    {
        ERR("Failed to get dst folder pidl, hr %#lx.\n", hr);
        return hr;
    }

    if (!SHGetPathFromIDListW(dst_pidl, dst_path))
    {
        ERR("Failed to get path, hr %#lx.\n", hr);
        ILFree(dst_pidl);
        return E_FAIL;
    }
    ILFree(dst_pidl);

    op.hwnd = hwnd;
    op.pTo = dst_path;
    op.fFlags = FOF_ALLOWUNDO;

    if (FAILED(hr = OleGetClipboard(&data)))
        return hr;

    if (FAILED(hr = get_data_format(data, RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECTW), &medium)))
    {
        ERR("Failed to get drop effect.\n");
        IDataObject_Release(data);
        return hr;
    }
    drop_effect = GlobalLock(medium.hGlobal);
    if (*drop_effect & DROPEFFECT_COPY)
        op.wFunc = FO_COPY;
    else if (*drop_effect & DROPEFFECT_MOVE)
        op.wFunc = FO_MOVE;
    else
        FIXME("Unhandled drop effect %#lx.\n", *drop_effect);
    GlobalUnlock(medium.hGlobal);

    if (SUCCEEDED(get_data_format(data, RegisterClipboardFormatW(CFSTR_SHELLIDLISTW), &medium)))
    {
        const CIDA *cida = GlobalLock(medium.hGlobal);
        ITEMIDLIST **pidls, *root_pidl;
        WCHAR *src_paths;

        pidls = _ILCopyCidaToaPidl(&root_pidl, cida);

        if ((src_paths = build_source_paths(root_pidl, pidls, cida->cidl)))
        {
            op.pFrom = src_paths;
            rename_copies_in_place(&op, src_paths);
            if ((ret = file_operation_on_items(&op)))
            {
                WARN("Failed to copy, ret %d.\n", ret);
                hr = E_FAIL;
            }
        }

        free(src_paths);
        _ILFreeaPidl(pidls, cida->cidl);
        ILFree(root_pidl);

        GlobalUnlock(medium.hGlobal);
        ReleaseStgMedium(&medium);
    }
    else if (SUCCEEDED(get_data_format(data, CF_HDROP, &medium)))
    {
        const DROPFILES *dropfiles = GlobalLock(medium.hGlobal);

        op.pFrom = (const WCHAR *)((const char *)dropfiles + dropfiles->pFiles);
        rename_copies_in_place(&op, op.pFrom);
        if ((ret = file_operation_on_items(&op)))
        {
            WARN("Failed to copy, ret %d.\n", ret);
            hr = E_FAIL;
        }

        GlobalUnlock(medium.hGlobal);
        ReleaseStgMedium(&medium);
    }
    else
    {
        ERR("Cannot paste any clipboard formats.\n");
        hr = E_FAIL;
    }

    IDataObject_Release(data);
    return hr;
}

/**************************************************************************
 * Properties_AddPropSheetCallback
 *
 * Used by DoOpenProperties through SHCreatePropSheetExtArrayEx to add
 * propertysheet pages from shell extensions.
 */
static BOOL CALLBACK Properties_AddPropSheetCallback(HPROPSHEETPAGE hpage, LPARAM lparam)
{
	LPPROPSHEETHEADERW psh = (LPPROPSHEETHEADERW) lparam;
	psh->phpage[psh->nPages++] = hpage;

	return TRUE;
}

static BOOL format_date(FILETIME *time, WCHAR *buffer, DWORD size)
{
    FILETIME ft;
    SYSTEMTIME st;
    int ret;

    if (!FileTimeToLocalFileTime(time, &ft))
        return FALSE;

    if (!FileTimeToSystemTime(&ft, &st))
        return FALSE;

    /* Windows XP: "Friday, October 09, 2026, 8:52:30 PM" */
    ret = GetDateFormatW(LOCALE_USER_DEFAULT, 0, &st, L"dddd, MMMM dd, yyyy", buffer, size);
    if (ret && ret + 1 < size)
    {
        buffer[ret - 1] = ',';
        buffer[ret] = ' ';
        ret = GetTimeFormatW(LOCALE_USER_DEFAULT, 0, &st, NULL, buffer + ret + 1, size - ret - 1);
    }
    return ret != 0;
}

static BOOL get_program_description(WCHAR *path, WCHAR *buffer, DWORD size)
{
    WCHAR fileDescW[MAX_PATH + 32], *desc;
    DWORD versize, *lang;
    UINT dlen, llen, i;
    BOOL ret = FALSE;
    PVOID data;

    /* the name the program is registered with, as Open With shows it */
    swprintf(fileDescW, ARRAY_SIZE(fileDescW), L"Applications\\%s", PathFindFileNameW(path));
    dlen = size * sizeof(WCHAR);
    if (!RegGetValueW(HKEY_CLASSES_ROOT, fileDescW, L"FriendlyAppName", RRF_RT_REG_SZ, NULL, buffer, (DWORD *)&dlen))
        return TRUE;

    versize = GetFileVersionInfoSizeW(path, NULL);
    if (!versize) return FALSE;

    data = malloc(versize);
    if (!data) return FALSE;

    if (!GetFileVersionInfoW(path, 0, versize, data))
        goto out;

    if (!VerQueryValueW(data, L"\\VarFileInfo\\Translation", (LPVOID *)&lang, &llen))
        goto out;

    for (i = 0; i < llen / sizeof(DWORD); i++)
    {
        swprintf(fileDescW, ARRAY_SIZE(fileDescW), L"\\StringFileInfo\\%04x%04x\\FileDescription",
                 LOWORD(lang[i]), HIWORD(lang[i]));
        if (VerQueryValueW(data, fileDescW, (LPVOID *)&desc, &dlen))
        {
            if (dlen > size - 1) dlen = size - 1;
            memcpy(buffer, desc, dlen * sizeof(WCHAR));
            buffer[dlen] = 0;
            ret = TRUE;
            break;
        }
    }

out:
    free(data);
    return ret;
}

#define WM_APP_FOLDER_SIZE (WM_APP + 100)

/* Format an unsigned 64-bit integer using the user's locale separators and grouping. */
void SHELL32_FormatNumber(ULONGLONG value, WCHAR *buf, UINT len)
{
    WCHAR digits[32], dec[16], sep[16], grp_str[16];
    NUMBERFMTW fmt = {0};
    UINT grouping = 3;

    if (!len) return;
    swprintf(digits, ARRAY_SIZE(digits), L"%I64u", value);
    if (GetLocaleInfoW(LOCALE_USER_DEFAULT, LOCALE_SDECIMAL, dec, ARRAY_SIZE(dec)) &&
        GetLocaleInfoW(LOCALE_USER_DEFAULT, LOCALE_STHOUSAND, sep, ARRAY_SIZE(sep)))
    {
        if (GetLocaleInfoW(LOCALE_USER_DEFAULT, LOCALE_SGROUPING, grp_str, ARRAY_SIZE(grp_str)))
        {
            UINT g = 0;
            const WCHAR *p = grp_str;
            while (*p)
            {
                if (*p >= '0' && *p <= '9')
                {
                    if (*p == '0' && !p[1]) break;
                    g = g * 10 + (*p - '0');
                }
                p++;
            }
            grouping = g;
        }
        fmt.NumDigits = 0;
        fmt.LeadingZero = 1;
        fmt.Grouping = grouping;
        fmt.lpDecimalSep = dec;
        fmt.lpThousandSep = sep;
        fmt.NegativeOrder = 1;
        if (GetNumberFormatW(LOCALE_USER_DEFAULT, 0, digits, &fmt, buf, len))
            return;
    }
    lstrcpynW(buf, digits, len);
}

/* "6 bytes (6 bytes)", "1 byte (1 byte)", "1.37 MB (1,441,792 bytes)" */
void SHELL32_FormatSize(ULONGLONG size, WCHAR *buffer, UINT len)
{
    WCHAR number[64], short_size[64];

    if (!len) return;
    SHELL32_FormatNumber(size, number, ARRAY_SIZE(number));
    StrFormatByteSizeW(size, short_size, ARRAY_SIZE(short_size));
    swprintf(buffer, len, size == 1 ? L"%s (%s byte)" : L"%s (%s bytes)", short_size, number);
}

static void format_contains(ULONGLONG files, ULONGLONG folders, WCHAR *buffer, UINT len)
{
    WCHAR fbuf[64], dbuf[64];

    SHELL32_FormatNumber(files, fbuf, ARRAY_SIZE(fbuf));
    SHELL32_FormatNumber(folders, dbuf, ARRAY_SIZE(dbuf));
    swprintf(buffer, len, L"%s %s, %s %s",
             fbuf, files == 1 ? L"File" : L"Files",
             dbuf, folders == 1 ? L"Folder" : L"Folders");
}

struct file_id_entry
{
    ULONGLONG vol;
    ULONGLONG id;
    BOOL used;
};

struct file_id_set
{
    struct file_id_entry *entries;
    size_t cap;
    size_t count;
};

static ULONG64 file_id_hash(ULONGLONG vol, ULONGLONG id)
{
    ULONGLONG h = id ^ (vol * 0x9e3779b97f4a7c15ULL);
    h ^= h >> 30;
    h *= 0xbf58476d1ce4e5b9ULL;
    h ^= h >> 27;
    h *= 0x94d049bb133111ebULL;
    h ^= h >> 31;
    return h;
}

static BOOL file_id_set_insert(struct file_id_set *set, ULONGLONG vol, ULONGLONG id)
{
    size_t mask, idx;

    if (!set->cap || set->count * 2 >= set->cap)
    {
        size_t new_cap = set->cap ? set->cap * 2 : 256;
        struct file_id_entry *ne = calloc(new_cap, sizeof(*ne));
        if (!ne) return FALSE;
        for (size_t i = 0; i < set->cap; i++)
        {
            if (set->entries[i].used)
            {
                size_t pos = (size_t)file_id_hash(set->entries[i].vol, set->entries[i].id) & (new_cap - 1);
                while (ne[pos].used) pos = (pos + 1) & (new_cap - 1);
                ne[pos] = set->entries[i];
            }
        }
        free(set->entries);
        set->entries = ne;
        set->cap = new_cap;
    }

    mask = set->cap - 1;
    idx = (size_t)file_id_hash(vol, id) & mask;
    while (set->entries[idx].used)
    {
        if (set->entries[idx].vol == vol && set->entries[idx].id == id)
            return FALSE; /* already visited */
        idx = (idx + 1) & mask;
    }
    set->entries[idx].vol = vol;
    set->entries[idx].id = id;
    set->entries[idx].used = TRUE;
    set->count++;
    return TRUE;
}

struct dir_stack_entry
{
    WCHAR *path;
    BOOL follow_reparse;
};

struct dir_stack
{
    struct dir_stack_entry *items;
    size_t count;
    size_t cap;
};

static BOOL dir_stack_push(struct dir_stack *st, WCHAR *path, BOOL follow_reparse)
{
    if (!path) return FALSE;
    if (st->count == st->cap)
    {
        size_t new_cap = st->cap ? st->cap * 2 : 64;
        struct dir_stack_entry *ni = realloc(st->items, new_cap * sizeof(*ni));
        if (!ni) { free(path); return FALSE; }
        st->items = ni;
        st->cap = new_cap;
    }
    st->items[st->count].path = path;
    st->items[st->count].follow_reparse = follow_reparse;
    st->count++;
    return TRUE;
}

static WCHAR *join_child_path(const WCHAR *dir, const WCHAR *name, UINT name_chars)
{
    size_t dlen = wcslen(dir);
    BOOL need_sep = dlen > 0 && dir[dlen - 1] != '\\';
    WCHAR *out = malloc((dlen + (need_sep ? 1 : 0) + name_chars + 1) * sizeof(WCHAR));
    if (!out) return NULL;
    memcpy(out, dir, dlen * sizeof(WCHAR));
    if (need_sep) out[dlen++] = '\\';
    memcpy(out + dlen, name, name_chars * sizeof(WCHAR));
    out[dlen + name_chars] = 0;
    return out;
}

static BOOL query_file_sizes(const WCHAR *path, ULONGLONG *logical, ULONGLONG *on_disk)
{
    UNICODE_STRING nt_name;
    OBJECT_ATTRIBUTES attr;
    IO_STATUS_BLOCK io;
    FILE_STANDARD_INFORMATION std;
    HANDLE h;
    NTSTATUS st;

    if (RtlDosPathNameToNtPathName_U(path, &nt_name, NULL, NULL))
    {
        InitializeObjectAttributes(&attr, &nt_name, OBJ_CASE_INSENSITIVE, NULL, NULL);
        st = NtOpenFile(&h, FILE_READ_ATTRIBUTES | SYNCHRONIZE, &attr, &io,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        FILE_OPEN_REPARSE_POINT | FILE_SYNCHRONOUS_IO_NONALERT);
        RtlFreeUnicodeString(&nt_name);
        if (!st)
        {
            st = NtQueryInformationFile(h, &io, &std, sizeof(std), FileStandardInformation);
            NtClose(h);
            if (!st)
            {
                *logical = std.EndOfFile.QuadPart;
                *on_disk = std.AllocationSize.QuadPart;
                return TRUE;
            }
        }
    }
    return FALSE;
}

struct folder_size_job
{
    LONG ref;
    CRITICAL_SECTION cs;
    HWND hwnd;
    volatile LONG cancel;
    volatile LONG update_pending;
    WCHAR **roots;
    UINT root_count;
    BOOL include_root_items;
    BOOL is_multi;
    BOOL meta_done;
    BOOL done;
    UINT top_files;
    UINT top_folders;
    DWORD all_set;
    DWORD any_set;
    WCHAR type_text[128];
    WCHAR location_text[MAX_PATH + 16];
    HICON icon;
    ULONGLONG size;
    ULONGLONG size_on_disk;
    ULONGLONG files;
    ULONGLONG folders;
};

static void folder_size_job_release(struct folder_size_job *job)
{
    if (!job) return;
    if (InterlockedDecrement(&job->ref) == 0)
    {
        for (UINT i = 0; i < job->root_count; i++) free(job->roots[i]);
        free(job->roots);
        if (job->icon) DestroyIcon(job->icon);
        DeleteCriticalSection(&job->cs);
        free(job);
    }
}

static void folder_size_job_cancel(struct folder_size_job *job)
{
    if (!job) return;
    EnterCriticalSection(&job->cs);
    job->hwnd = NULL;
    InterlockedExchange(&job->cancel, 1);
    LeaveCriticalSection(&job->cs);
    folder_size_job_release(job);
}

static void folder_size_job_publish(struct folder_size_job *job, ULONGLONG size, ULONGLONG on_disk,
                                    ULONGLONG files, ULONGLONG folders, BOOL done)
{
    HWND hwnd;

    EnterCriticalSection(&job->cs);
    job->size = size;
    job->size_on_disk = on_disk;
    job->files = files;
    job->folders = folders;
    if (done) job->done = TRUE;
    hwnd = (!InterlockedCompareExchange(&job->cancel, 0, 0)) ? job->hwnd : NULL;
    if (hwnd && (done || InterlockedExchange(&job->update_pending, 1) == 0))
        PostMessageW(hwnd, WM_APP_FOLDER_SIZE, 0, (LPARAM)job);
    LeaveCriticalSection(&job->cs);
}

static DWORD WINAPI folder_size_worker(LPVOID param)
{
    struct folder_size_job *job = param;
    struct dir_stack stack = {0};
    struct file_id_set visited = {0};
    ULONGLONG size = 0, on_disk = 0, files = 0, folders = 0;
    ULONGLONG last_post = GetTickCount64();
    const ULONG buf_size = 65536;
    BYTE *buf = malloc(buf_size);

    if (!buf) goto out;

    if (job->is_multi)
    {
        HRESULT com_hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
        SHFILEINFOW shinfo;
        UINT top_files = 0, top_folders = 0;
        BOOL same_dir = TRUE, same_type = TRUE;
        WCHAR first_dir[MAX_PATH] = {0}, first_type[80] = {0};
        WCHAR type_text[128] = {0}, location_text[MAX_PATH + 16] = {0};
        DWORD all_set = ~0u, any_set = 0;
        HICON icon = NULL;

        for (UINT i = 0; i < job->root_count && !InterlockedCompareExchange(&job->cancel, 0, 0); i++)
        {
            WCHAR item_dir[MAX_PATH], *p;
            DWORD a = GetFileAttributesW(job->roots[i]);
            if (a != INVALID_FILE_ATTRIBUTES)
            {
                if (a & FILE_ATTRIBUTE_DIRECTORY) top_folders++;
                else top_files++;
                all_set &= a;
                any_set |= a;
            }
            lstrcpynW(item_dir, job->roots[i], ARRAY_SIZE(item_dir));
            if ((p = wcsrchr(item_dir, '\\'))) *p = 0;
            if (i == 0) lstrcpynW(first_dir, item_dir, ARRAY_SIZE(first_dir));
            else if (wcsicmp(first_dir, item_dir)) same_dir = FALSE;

            if (same_type && SHGetFileInfoW(job->roots[i], 0, &shinfo, sizeof(shinfo), SHGFI_TYPENAME))
            {
                if (i == 0) lstrcpynW(first_type, shinfo.szTypeName, ARRAY_SIZE(first_type));
                else if (wcsicmp(first_type, shinfo.szTypeName)) same_type = FALSE;
            }
        }
        if (all_set == ~0u) all_set = 0;

        if (same_type && first_type[0])
            swprintf(type_text, ARRAY_SIZE(type_text), L"All of type %s", first_type);
        else
            lstrcpynW(type_text, L"Multiple Types", ARRAY_SIZE(type_text));

        if (same_dir && first_dir[0])
            swprintf(location_text, ARRAY_SIZE(location_text), L"All in %s", first_dir);

        if (job->root_count && !InterlockedCompareExchange(&job->cancel, 0, 0) &&
            SHGetFileInfoW(job->roots[0], 0, &shinfo, sizeof(shinfo), SHGFI_ICON))
            icon = shinfo.hIcon;

        EnterCriticalSection(&job->cs);
        job->top_files = top_files;
        job->top_folders = top_folders;
        job->all_set = all_set;
        job->any_set = any_set;
        lstrcpynW(job->type_text, type_text, ARRAY_SIZE(job->type_text));
        lstrcpynW(job->location_text, location_text, ARRAY_SIZE(job->location_text));
        if (job->icon) DestroyIcon(job->icon);
        job->icon = icon;
        job->meta_done = TRUE;
        if (!InterlockedCompareExchange(&job->cancel, 0, 0) && job->hwnd)
            PostMessageW(job->hwnd, WM_APP_FOLDER_SIZE, 0, (LPARAM)job);
        LeaveCriticalSection(&job->cs);
        if (SUCCEEDED(com_hr)) CoUninitialize();
    }

    for (UINT i = 0; i < job->root_count && !InterlockedCompareExchange(&job->cancel, 0, 0); i++)
    {
        DWORD attr = GetFileAttributesW(job->roots[i]);
        if (attr == INVALID_FILE_ATTRIBUTES) continue;
        if (attr & FILE_ATTRIBUTE_DIRECTORY)
        {
            if (job->include_root_items) folders++;
            dir_stack_push(&stack, wcsdup(job->roots[i]), TRUE);
        }
        else
        {
            ULONGLONG lsize = 0, dsize = 0;
            if (query_file_sizes(job->roots[i], &lsize, &dsize))
            {
                size += lsize;
                on_disk += dsize;
            }
            else
            {
                WIN32_FILE_ATTRIBUTE_DATA data;
                if (GetFileAttributesExW(job->roots[i], GetFileExInfoStandard, &data))
                {
                    lsize = ((ULONGLONG)data.nFileSizeHigh << 32) | data.nFileSizeLow;
                    size += lsize;
                    on_disk += lsize;
                }
            }
            files++;
        }
    }

    while (stack.count && !InterlockedCompareExchange(&job->cancel, 0, 0))
    {
        struct dir_stack_entry entry = stack.items[--stack.count];
        WCHAR *dir = entry.path;
        UNICODE_STRING nt_name;
        OBJECT_ATTRIBUTES attr;
        IO_STATUS_BLOCK io;
        BY_HANDLE_FILE_INFORMATION bhfi;
        HANDLE hdir;
        NTSTATUS st;
        BOOL restart = TRUE;
        ULONG open_opts = FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT;

        if (!entry.follow_reparse) open_opts |= FILE_OPEN_REPARSE_POINT;
        if (!RtlDosPathNameToNtPathName_U(dir, &nt_name, NULL, NULL))
        {
            free(dir);
            continue;
        }
        InitializeObjectAttributes(&attr, &nt_name, OBJ_CASE_INSENSITIVE, NULL, NULL);
        st = NtOpenFile(&hdir, FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES | SYNCHRONIZE, &attr, &io,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, open_opts);
        RtlFreeUnicodeString(&nt_name);
        if (st)
        {
            /* Access denied, dead drive, or gone directory: skip and continue counting the rest. */
            free(dir);
            continue;
        }

        if (GetFileInformationByHandle(hdir, &bhfi))
        {
            ULONGLONG file_id = ((ULONGLONG)bhfi.nFileIndexHigh << 32) | bhfi.nFileIndexLow;
            if ((!entry.follow_reparse && (bhfi.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) ||
                !file_id_set_insert(&visited, bhfi.dwVolumeSerialNumber, file_id))
            {
                NtClose(hdir);
                free(dir);
                continue;
            }
        }

        while (!InterlockedCompareExchange(&job->cancel, 0, 0))
        {
            FILE_DIRECTORY_INFORMATION *info;

            st = NtQueryDirectoryFile(hdir, NULL, NULL, NULL, &io, buf, buf_size,
                                      FileDirectoryInformation, FALSE, NULL, restart);
            restart = FALSE;
            if (st) break;

            info = (FILE_DIRECTORY_INFORMATION *)buf;
            for (;;)
            {
                UINT name_chars;
                BOOL is_dot;

                if (InterlockedCompareExchange(&job->cancel, 0, 0)) break;
                name_chars = info->FileNameLength / sizeof(WCHAR);
                is_dot = (name_chars == 1 && info->FileName[0] == '.') ||
                         (name_chars == 2 && info->FileName[0] == '.' && info->FileName[1] == '.');
                if (!is_dot)
                {
                    if (info->FileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                    {
                        folders++;
                        if (!(info->FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
                        {
                            WCHAR *child = join_child_path(dir, info->FileName, name_chars);
                            if (child) dir_stack_push(&stack, child, FALSE);
                        }
                    }
                    else
                    {
                        files++;
                        size += info->EndOfFile.QuadPart;
                        on_disk += info->AllocationSize.QuadPart;
                    }
                }
                if (!info->NextEntryOffset) break;
                info = (FILE_DIRECTORY_INFORMATION *)((BYTE *)info + info->NextEntryOffset);
            }

            if (GetTickCount64() - last_post >= 100)
            {
                last_post = GetTickCount64();
                folder_size_job_publish(job, size, on_disk, files, folders, FALSE);
            }
        }

        NtClose(hdir);
        free(dir);
    }

out:
    for (size_t i = 0; i < stack.count; i++) free(stack.items[i].path);
    free(stack.items);
    free(visited.entries);
    free(buf);
    if (!InterlockedCompareExchange(&job->cancel, 0, 0))
        folder_size_job_publish(job, size, on_disk, files, folders, TRUE);
    folder_size_job_release(job);
    return 0;
}

static struct folder_size_job *folder_size_job_start(HWND hwnd, WCHAR *const *paths, UINT count,
                                                     BOOL include_roots, BOOL is_multi)
{
    struct folder_size_job *job = calloc(1, sizeof(*job));
    HANDLE thread;

    if (!job) return NULL;
    job->ref = 2; /* dialog + worker */
    InitializeCriticalSection(&job->cs);
    job->hwnd = hwnd;
    job->include_root_items = include_roots;
    job->is_multi = is_multi;
    job->roots = calloc(count, sizeof(*job->roots));
    if (!job->roots)
    {
        DeleteCriticalSection(&job->cs);
        free(job);
        return NULL;
    }
    for (UINT i = 0; i < count; i++)
    {
        job->roots[i] = wcsdup(paths[i]);
        if (!job->roots[i]) break;
        job->root_count++;
    }
    thread = CreateThread(NULL, 0, folder_size_worker, job, 0, NULL);
    if (!thread)
    {
        job->ref = 1;
        folder_size_job_release(job);
        return NULL;
    }
    CloseHandle(thread);
    return job;
}

struct file_properties_info
{
    WCHAR path[MAX_PATH];
    WCHAR dir[MAX_PATH];
    WCHAR *filename;
    DWORD attrib;
    BOOL is_folder;
    BOOL is_multi;
    BOOL meta_applied;
    BOOL attribs_touched;
    UINT count;
    WCHAR **paths;
    struct folder_size_job *job;
    HICON icon, program_icon;   /* shown by the page, destroyed with it */
};

static void update_folder_size_controls(HWND hwndDlg, struct file_properties_info *props, struct folder_size_job *job)
{
    ULONGLONG size, on_disk, files, folders;
    BOOL meta_done = FALSE;
    UINT top_files = 0, top_folders = 0;
    DWORD all_set = 0, any_set = 0;
    WCHAR type_text[128] = {0}, location_text[MAX_PATH + 16] = {0};
    HICON icon = NULL;
    WCHAR buf[256];

    if (!job) return;
    InterlockedExchange(&job->update_pending, 0);
    EnterCriticalSection(&job->cs);
    size = job->size;
    on_disk = job->size_on_disk;
    files = job->files;
    folders = job->folders;
    if (job->is_multi && job->meta_done && !props->meta_applied)
    {
        meta_done = TRUE;
        top_files = job->top_files;
        top_folders = job->top_folders;
        all_set = job->all_set;
        any_set = job->any_set;
        lstrcpynW(type_text, job->type_text, ARRAY_SIZE(type_text));
        lstrcpynW(location_text, job->location_text, ARRAY_SIZE(location_text));
        icon = job->icon;
        job->icon = NULL;
    }
    LeaveCriticalSection(&job->cs);

    if (meta_done)
    {
        static const struct { int id; DWORD flag; } checks[] = {
            { IDC_FPROP_READONLY, FILE_ATTRIBUTE_READONLY },
            { IDC_FPROP_HIDDEN,   FILE_ATTRIBUTE_HIDDEN },
            { IDC_FPROP_ARCHIVE,  FILE_ATTRIBUTE_ARCHIVE },
        };
        props->meta_applied = TRUE;
        format_contains(top_files, top_folders, buf, ARRAY_SIZE(buf));
        SetDlgItemTextW(hwndDlg, IDC_FPROP_PATH, buf);
        SetDlgItemTextW(hwndDlg, IDC_FPROP_TYPE, type_text);
        SetDlgItemTextW(hwndDlg, IDC_FPROP_LOCATION, location_text);
        if (icon)
        {
            SendDlgItemMessageW(hwndDlg, IDC_FPROP_ICON, STM_SETICON, (WPARAM)icon, 0);
            if (props->icon) DestroyIcon(props->icon);
            props->icon = icon;
        }
        if (!props->attribs_touched)
        {
            for (UINT i = 0; i < ARRAY_SIZE(checks); i++)
            {
                HWND chk = GetDlgItem(hwndDlg, checks[i].id);
                if (all_set & checks[i].flag) SendMessageW(chk, BM_SETCHECK, BST_CHECKED, 0);
                else if (any_set & checks[i].flag) SendMessageW(chk, BM_SETCHECK, BST_INDETERMINATE, 0);
                else SendMessageW(chk, BM_SETCHECK, BST_UNCHECKED, 0);
            }
        }
    }

    SHELL32_FormatSize(size, buf, ARRAY_SIZE(buf));
    SetDlgItemTextW(hwndDlg, IDC_FPROP_SIZE, buf);
    SHELL32_FormatSize(on_disk, buf, ARRAY_SIZE(buf));
    SetDlgItemTextW(hwndDlg, IDC_FPROP_SIZEONDISK, buf);
    format_contains(files, folders, buf, ARRAY_SIZE(buf));
    SetDlgItemTextW(hwndDlg, IDC_FPROP_CONTAINS, buf);
}

static void init_file_properties_dlg(HWND hwndDlg, struct file_properties_info *props)
{
    WCHAR buffer[MAX_PATH], buffer2[MAX_PATH];
    WIN32_FILE_ATTRIBUTE_DATA exinfo;
    SHFILEINFOW shinfo;

    if (props->is_multi)
    {
        static const int check_ids[] = { IDC_FPROP_READONLY, IDC_FPROP_HIDDEN, IDC_FPROP_ARCHIVE };

        SetDlgItemTextW(hwndDlg, IDC_FPROP_PATH, L"");
        SendDlgItemMessageW(hwndDlg, IDC_FPROP_PATH, EM_SETREADONLY, TRUE, 0);
        SetDlgItemTextW(hwndDlg, IDC_FPROP_TYPE, L"");
        SetDlgItemTextW(hwndDlg, IDC_FPROP_LOCATION, L"");

        for (UINT i = 0; i < ARRAY_SIZE(check_ids); i++)
        {
            HWND chk = GetDlgItem(hwndDlg, check_ids[i]);
            LONG_PTR style = GetWindowLongPtrW(chk, GWL_STYLE);
            SetWindowLongPtrW(chk, GWL_STYLE, (style & ~BS_TYPEMASK) | BS_AUTO3STATE);
            SendMessageW(chk, BM_SETCHECK, BST_INDETERMINATE, 0);
        }

        SHELL32_FormatSize(0, buffer, ARRAY_SIZE(buffer));
        SetDlgItemTextW(hwndDlg, IDC_FPROP_SIZE, buffer);
        SetDlgItemTextW(hwndDlg, IDC_FPROP_SIZEONDISK, buffer);
        format_contains(0, 0, buffer, ARRAY_SIZE(buffer));
        SetDlgItemTextW(hwndDlg, IDC_FPROP_CONTAINS, buffer);

        props->job = folder_size_job_start(hwndDlg, props->paths, props->count, TRUE, TRUE);
        return;
    }

    SetDlgItemTextW(hwndDlg, IDC_FPROP_PATH, props->filename);
    SetDlgItemTextW(hwndDlg, IDC_FPROP_LOCATION, props->dir);

    if (SHGetFileInfoW(props->path, 0, &shinfo, sizeof(shinfo), SHGFI_TYPENAME|SHGFI_ICON))
    {
        if (shinfo.hIcon)
        {
            /* the static keeps the handle: it is destroyed with the page */
            SendDlgItemMessageW(hwndDlg, IDC_FPROP_ICON, STM_SETICON, (WPARAM)shinfo.hIcon, 0);
            if (props->icon) DestroyIcon(props->icon);
            props->icon = shinfo.hIcon;
        }
        if (shinfo.szTypeName[0])
            SetDlgItemTextW(hwndDlg, IDC_FPROP_TYPE, shinfo.szTypeName);
    }

    if (!GetFileAttributesExW(props->path, GetFileExInfoStandard, &exinfo))
        return;

    if (format_date(&exinfo.ftCreationTime, buffer, ARRAY_SIZE(buffer)))
        SetDlgItemTextW(hwndDlg, IDC_FPROP_CREATED, buffer);

    if (exinfo.dwFileAttributes & FILE_ATTRIBUTE_READONLY)
        SendDlgItemMessageW(hwndDlg, IDC_FPROP_READONLY, BM_SETCHECK, BST_CHECKED, 0);
    if (exinfo.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN)
        SendDlgItemMessageW(hwndDlg, IDC_FPROP_HIDDEN, BM_SETCHECK, BST_CHECKED, 0);
    if (exinfo.dwFileAttributes & FILE_ATTRIBUTE_ARCHIVE)
        SendDlgItemMessageW(hwndDlg, IDC_FPROP_ARCHIVE, BM_SETCHECK, BST_CHECKED, 0);

    if (exinfo.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
    {
        SHELL32_FormatSize(0, buffer, ARRAY_SIZE(buffer));
        SetDlgItemTextW(hwndDlg, IDC_FPROP_SIZE, buffer);
        SetDlgItemTextW(hwndDlg, IDC_FPROP_SIZEONDISK, buffer);
        format_contains(0, 0, buffer, ARRAY_SIZE(buffer));
        SetDlgItemTextW(hwndDlg, IDC_FPROP_CONTAINS, buffer);
        props->job = folder_size_job_start(hwndDlg, props->paths, 1, FALSE, FALSE);
        return;
    }

    /* Information about files only: "1.37 MB (1,441,792 bytes)" and the clusters it takes */
    {
        ULONGLONG size = ((ULONGLONG)exinfo.nFileSizeHigh << 32) | exinfo.nFileSizeLow, disk = size;

        if (!query_file_sizes(props->path, &size, &disk))
        {
            DWORD sectors, bytes, free_clusters, clusters;
            WCHAR root[MAX_PATH];

            lstrcpynW(root, props->path, ARRAY_SIZE(root));
            PathStripToRootW(root);
            PathAddBackslashW(root);
            if (GetDiskFreeSpaceW(root, &sectors, &bytes, &free_clusters, &clusters) && sectors && bytes)
                disk = (size + sectors * bytes - 1) / (sectors * bytes) * (sectors * bytes);
        }
        SHELL32_FormatSize(size, buffer, ARRAY_SIZE(buffer));
        SetDlgItemTextW(hwndDlg, IDC_FPROP_SIZE, buffer);
        SHELL32_FormatSize(disk, buffer, ARRAY_SIZE(buffer));
        SetDlgItemTextW(hwndDlg, IDC_FPROP_SIZEONDISK, buffer);
    }

    if (format_date(&exinfo.ftLastWriteTime, buffer, ARRAY_SIZE(buffer)))
        SetDlgItemTextW(hwndDlg, IDC_FPROP_MODIFIED, buffer);
    if (format_date(&exinfo.ftLastAccessTime, buffer, ARRAY_SIZE(buffer)))
        SetDlgItemTextW(hwndDlg, IDC_FPROP_ACCESSED, buffer);

    if (FindExecutableW(props->path, NULL, buffer) <= (HINSTANCE)32)
        return;

    /* Information about executables */
    if (SHGetFileInfoW(buffer, 0, &shinfo, sizeof(shinfo), SHGFI_ICON | SHGFI_SMALLICON) && shinfo.hIcon)
    {
        SendDlgItemMessageW(hwndDlg, IDC_FPROP_PROG_ICON, STM_SETICON, (WPARAM)shinfo.hIcon, 0);
        if (props->program_icon) DestroyIcon(props->program_icon);
        props->program_icon = shinfo.hIcon;
    }

    if (get_program_description(buffer, buffer2, ARRAY_SIZE(buffer2)))
        SetDlgItemTextW(hwndDlg, IDC_FPROP_PROG_NAME, buffer2);
    else
    {
        WCHAR *p = wcsrchr(buffer, '\\');
        SetDlgItemTextW(hwndDlg, IDC_FPROP_PROG_NAME, p ? ++p : buffer);
    }
}

static INT_PTR CALLBACK file_properties_proc(HWND hwndDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg)
    {
        case WM_INITDIALOG:
        {
            LPPROPSHEETPAGEW page = (LPPROPSHEETPAGEW)lParam;
            SetWindowLongPtrW(hwndDlg, DWLP_USER, (LONG_PTR)page->lParam);
            init_file_properties_dlg(hwndDlg, (struct file_properties_info *)page->lParam);
            /* Group Policy "Do not allow changing file associations" */
            if (SHELL_FileAssociationsRestricted()) ShowWindow(GetDlgItem(hwndDlg, IDC_FPROP_PROG_CHANGE), SW_HIDE);
            break;
        }

        case WM_APP_FOLDER_SIZE:
        {
            struct file_properties_info *props = (struct file_properties_info *)GetWindowLongPtrW(hwndDlg, DWLP_USER);
            if (props && props->job && lParam == (LPARAM)props->job)
                update_folder_size_controls(hwndDlg, props, props->job);
            return TRUE;
        }

        case WM_DESTROY:
        {
            struct file_properties_info *props = (struct file_properties_info *)GetWindowLongPtrW(hwndDlg, DWLP_USER);
            if (props && props->job)
            {
                folder_size_job_cancel(props->job);
                props->job = NULL;
            }
            break;
        }

        case WM_COMMAND:
            if (LOWORD(wParam) == IDC_FPROP_PROG_CHANGE)
            {
                /* Windows XP's Change...: Open With, always used for this kind of file */
                struct file_properties_info *props = (struct file_properties_info *)GetWindowLongPtrW(hwndDlg, DWLP_USER);
                OPENASINFO info = { props->path, NULL, OAIF_ALLOW_REGISTRATION | OAIF_FORCE_REGISTRATION | OAIF_REGISTER_EXT };

                if (SHOpenWithDialog(hwndDlg, &info) == S_OK)
                    init_file_properties_dlg(hwndDlg, props);
            }
            else if (LOWORD(wParam) == IDC_FPROP_READONLY ||
                     LOWORD(wParam) == IDC_FPROP_HIDDEN ||
                     LOWORD(wParam) == IDC_FPROP_ARCHIVE)
            {
                struct file_properties_info *props = (struct file_properties_info *)GetWindowLongPtrW(hwndDlg, DWLP_USER);
                if (props) props->attribs_touched = TRUE;
                SendMessageW(GetParent(hwndDlg), PSM_CHANGED, (WPARAM)hwndDlg, 0);
            }
            else if (LOWORD(wParam) == IDC_FPROP_PATH && HIWORD(wParam) == EN_CHANGE)
            {
                struct file_properties_info *props = (struct file_properties_info *)GetWindowLongPtrW(hwndDlg, DWLP_USER);
                if (props && !props->is_multi)
                    SendMessageW(GetParent(hwndDlg), PSM_CHANGED, (WPARAM)hwndDlg, 0);
            }
            break;

        case WM_NOTIFY:
            {
                LPPSHNOTIFY notify = (LPPSHNOTIFY)lParam;
                if (notify->hdr.code == PSN_APPLY)
                {
                    struct file_properties_info *props = (struct file_properties_info *)GetWindowLongPtrW(hwndDlg, DWLP_USER);
                    WCHAR newname[MAX_PATH], newpath[MAX_PATH];
                    DWORD ro = SendDlgItemMessageW(hwndDlg, IDC_FPROP_READONLY, BM_GETCHECK, 0, 0);
                    DWORD hid = SendDlgItemMessageW(hwndDlg, IDC_FPROP_HIDDEN, BM_GETCHECK, 0, 0);
                    DWORD arc = SendDlgItemMessageW(hwndDlg, IDC_FPROP_ARCHIVE, BM_GETCHECK, 0, 0);
                    DWORD attributes;

                    if (props->is_multi)
                    {
                        for (UINT i = 0; i < props->count; i++)
                        {
                            DWORD new_attributes;
                            attributes = GetFileAttributesW(props->paths[i]);
                            if (attributes == INVALID_FILE_ATTRIBUTES) continue;
                            new_attributes = attributes;
                            if (ro == BST_CHECKED) new_attributes |= FILE_ATTRIBUTE_READONLY;
                            else if (ro == BST_UNCHECKED) new_attributes &= ~FILE_ATTRIBUTE_READONLY;
                            if (hid == BST_CHECKED) new_attributes |= FILE_ATTRIBUTE_HIDDEN;
                            else if (hid == BST_UNCHECKED) new_attributes &= ~FILE_ATTRIBUTE_HIDDEN;
                            if (arc == BST_CHECKED) new_attributes |= FILE_ATTRIBUTE_ARCHIVE;
                            else if (arc == BST_UNCHECKED) new_attributes &= ~FILE_ATTRIBUTE_ARCHIVE;
                            if (new_attributes != attributes)
                                SetFileAttributesW(props->paths[i], new_attributes);
                        }
                        return TRUE;
                    }

                    attributes = GetFileAttributesW(props->path);
                    if (attributes != INVALID_FILE_ATTRIBUTES)
                    {
                        attributes &= ~(FILE_ATTRIBUTE_READONLY|FILE_ATTRIBUTE_HIDDEN|FILE_ATTRIBUTE_ARCHIVE);

                        if (ro == BST_CHECKED)
                            attributes |= FILE_ATTRIBUTE_READONLY;
                        if (hid == BST_CHECKED)
                            attributes |= FILE_ATTRIBUTE_HIDDEN;
                        if (arc == BST_CHECKED)
                            attributes |= FILE_ATTRIBUTE_ARCHIVE;

                        if (!SetFileAttributesW(props->path, attributes))
                            ERR("failed to update file attributes of %s\n", debugstr_w(props->path));
                    }

                    /* Update filename if it was changed */
                    if (GetDlgItemTextW(hwndDlg, IDC_FPROP_PATH, newname, ARRAY_SIZE(newname)) &&
                        wcscmp(props->filename, newname) &&
                        lstrlenW(props->dir) + lstrlenW(newname) + 2 < ARRAY_SIZE(newpath))
                    {
                        lstrcpyW(newpath, props->dir);
                        lstrcatW(newpath, L"\\");
                        lstrcatW(newpath, newname);

                        if (!MoveFileW(props->path, newpath))
                            ERR("failed to move file %s to %s\n", debugstr_w(props->path), debugstr_w(newpath));
                        else
                        {
                            WCHAR *p;
                            lstrcpyW(props->path, newpath);
                            lstrcpyW(props->dir, newpath);
                            if ((p = wcsrchr(props->dir, '\\')))
                            {
                                *p = 0;
                                props->filename = p + 1;
                            }
                            else
                                props->filename = props->dir;
                            SetDlgItemTextW(hwndDlg, IDC_FPROP_LOCATION, props->dir);
                        }
                    }

                    return TRUE;
                }
            }
            break;

        default:
            break;
    }
    return FALSE;
}

static UINT CALLBACK file_properties_callback(HWND hwnd, UINT uMsg, LPPROPSHEETPAGEW page)
{
    struct file_properties_info *props = (struct file_properties_info *)page->lParam;
    if (uMsg == PSPCB_RELEASE)
    {
        if (props->job)
        {
            folder_size_job_cancel(props->job);
            props->job = NULL;
        }
        if (props->icon) DestroyIcon(props->icon);
        if (props->program_icon) DestroyIcon(props->program_icon);
        for (UINT i = 0; i < props->count; i++) free(props->paths[i]);
        free(props->paths);
        free(props);
    }
    return 1;
}

static void init_file_properties_pages(IDataObject *dataobject, LPFNADDPROPSHEETPAGE lpfnAddPage, LPARAM lParam)
{
    struct file_properties_info *props;
    HPROPSHEETPAGE general_page;
    PROPSHEETPAGEW propsheet;
    FORMATETC format;
    STGMEDIUM stgm;
    HRESULT hr;
    UINT count;
    WCHAR *p;

    props = calloc(1, sizeof(*props));
    if (!props) return;

    format.cfFormat = CF_HDROP;
    format.ptd      = NULL;
    format.dwAspect = DVASPECT_CONTENT;
    format.lindex   = -1;
    format.tymed    = TYMED_HGLOBAL;

    hr = IDataObject_GetData(dataobject, &format, &stgm);
    if (FAILED(hr)) goto error;

    count = DragQueryFileW((HDROP)stgm.hGlobal, 0xffffffff, NULL, 0);
    if (!count)
    {
        ReleaseStgMedium(&stgm);
        goto error;
    }

    props->paths = calloc(count, sizeof(*props->paths));
    if (!props->paths)
    {
        ReleaseStgMedium(&stgm);
        goto error;
    }
    for (UINT i = 0; i < count; i++)
    {
        UINT len = DragQueryFileW((HDROP)stgm.hGlobal, i, NULL, 0);
        WCHAR *buf = malloc((len + 1) * sizeof(WCHAR));
        if (!buf) break;
        DragQueryFileW((HDROP)stgm.hGlobal, i, buf, len + 1);
        props->paths[props->count++] = buf;
    }
    ReleaseStgMedium(&stgm);

    if (!props->count) goto error;
    lstrcpynW(props->path, props->paths[0], ARRAY_SIZE(props->path));
    props->attrib = GetFileAttributesW(props->path);
    if (props->attrib == INVALID_FILE_ATTRIBUTES)
        goto error;

    props->is_multi = props->count > 1;
    props->is_folder = !props->is_multi && (props->attrib & FILE_ATTRIBUTE_DIRECTORY) != 0;

    lstrcpyW(props->dir, props->path);
    if ((p = wcsrchr(props->dir, '\\')))
    {
        *p = 0;
        props->filename = p + 1;
    }
    else
        props->filename = props->dir;

    memset(&propsheet, 0, sizeof(propsheet));
    propsheet.dwSize        = sizeof(propsheet);
    propsheet.dwFlags       = PSP_DEFAULT | PSP_USECALLBACK;
    propsheet.hInstance     = shell32_hInstance;
    if (props->is_folder || props->is_multi)
        propsheet.pszTemplate = (LPWSTR)MAKEINTRESOURCE(IDD_FOLDER_PROPERTIES);
    else
        propsheet.pszTemplate = (LPWSTR)MAKEINTRESOURCE(IDD_FILE_PROPERTIES);
    propsheet.pfnDlgProc    = file_properties_proc;
    propsheet.pfnCallback   = file_properties_callback;
    propsheet.lParam        = (LPARAM)props;

    general_page = CreatePropertySheetPageW(&propsheet);
    if (general_page)
        lpfnAddPage(general_page, lParam);
    return;

error:
    for (UINT i = 0; i < props->count; i++) free(props->paths[i]);
    free(props->paths);
    free(props);
}

static void get_filetype(LPCITEMIDLIST pidl, WCHAR filetype[MAX_PATH])
{
    if (_ILIsValue(pidl))
    {
        char ext[64], filetypeA[64];

        if (_ILGetExtension(pidl, ext, 64))
        {
            HCR_MapTypeToValueA(ext, filetypeA, 64, TRUE);
            MultiByteToWideChar(CP_ACP, 0, filetypeA, -1, filetype, MAX_PATH);
        }
        else
        {
            filetype[0] = 0;
        }
    }
    else if (_ILIsFolder(pidl))
    {
        wcscpy(filetype, L"Folder");
    }
    else if (_ILIsSpecialFolder(pidl))
    {
        GUID *guid = _ILGetGUIDPointer(pidl);

        wcscpy(filetype, L"CLSID\\");
        StringFromGUID2(guid, &filetype[6], MAX_PATH - 6);
    }
    else
    {
        FIXME("Unknown pidl type.\n");
    }
}

#define MAX_PROP_PAGES 99

static void DoOpenProperties(ContextMenu *This, HWND hwnd)
{
	LPSHELLFOLDER lpDesktopSF;
	LPSHELLFOLDER lpSF;
	LPDATAOBJECT lpDo;
	WCHAR wszFiletype[MAX_PATH];
	WCHAR wszFilename[MAX_PATH];
	PROPSHEETHEADERW psh;
	HPROPSHEETPAGE hpages[MAX_PROP_PAGES];
	HPSXA hpsxa;
	UINT ret;

	TRACE("(%p)->(wnd=%p)\n", This, hwnd);

	ZeroMemory(&psh, sizeof(PROPSHEETHEADERW));
	psh.dwSize = sizeof (PROPSHEETHEADERW);
	psh.hwndParent = hwnd;
	psh.dwFlags = PSH_PROPTITLE;
	psh.nPages = 0;
	psh.phpage = hpages;
	psh.nStartPage = 0;

	/* "test Properties": the name the shell shows */
	{
	    STRRET name;

	    if (FAILED(IShellFolder_GetDisplayNameOf(This->parent, This->apidl[0], SHGDN_INFOLDER, &name)) ||
	        FAILED(StrRetToBufW(&name, This->apidl[0], wszFilename, MAX_PATH)))
	        _ILSimpleGetTextW(This->apidl[0], (LPVOID)wszFilename, MAX_PATH);
	}
	psh.pszCaption = (LPCWSTR)wszFilename;

    if (This->cidl == 1 && _ILIsDrive(This->apidl[0]))
    {
        WCHAR root[MAX_PATH];

        _ILSimpleGetTextW(This->apidl[0], root, ARRAY_SIZE(root));
        PathAddBackslashW(root);
        init_drive_properties_pages(root, Properties_AddPropSheetCallback, (LPARAM)&psh);
        if (psh.nPages)
            PropertySheetW(&psh);
        else
            FIXME("No property pages found.\n");
        return;
    }

    get_filetype(This->apidl[0], wszFiletype);

	/* Get a suitable DataObject for accessing the files */
	SHGetDesktopFolder(&lpDesktopSF);
	if (_ILIsPidlSimple(This->pidl))
	{
	    ret = IShellFolder_GetUIObjectOf(lpDesktopSF, hwnd, This->cidl, (LPCITEMIDLIST*)This->apidl,
					     &IID_IDataObject, NULL, (LPVOID *)&lpDo);
	    IShellFolder_Release(lpDesktopSF);
	}
	else
	{
	    IShellFolder_BindToObject(lpDesktopSF, This->pidl, NULL, &IID_IShellFolder, (LPVOID*) &lpSF);
	    ret = IShellFolder_GetUIObjectOf(lpSF, hwnd, This->cidl, (LPCITEMIDLIST*)This->apidl,
					     &IID_IDataObject, NULL, (LPVOID *)&lpDo);
	    IShellFolder_Release(lpSF);
	    IShellFolder_Release(lpDesktopSF);
	}

	if (SUCCEEDED(ret))
	{
            init_file_properties_pages(lpDo, Properties_AddPropSheetCallback, (LPARAM)&psh);

	    hpsxa = SHCreatePropSheetExtArrayEx(HKEY_CLASSES_ROOT, wszFiletype, MAX_PROP_PAGES - psh.nPages, lpDo);
	    if (hpsxa != NULL)
	    {
		SHAddFromPropSheetExtArray(hpsxa, Properties_AddPropSheetCallback, (LPARAM)&psh);
		SHDestroyPropSheetExtArray(hpsxa);
	    }
	    hpsxa = SHCreatePropSheetExtArrayEx(HKEY_CLASSES_ROOT, L"*", MAX_PROP_PAGES - psh.nPages, lpDo);
	    if (hpsxa != NULL)
	    {
		SHAddFromPropSheetExtArray(hpsxa, Properties_AddPropSheetCallback, (LPARAM)&psh);
		SHDestroyPropSheetExtArray(hpsxa);
	    }
	    IDataObject_Release(lpDo);
	}

	if (psh.nPages)
	    PropertySheetW(&psh);
	else
	    FIXME("No property pages found.\n");
}

static HRESULT WINAPI ItemMenu_InvokeCommand(
	IContextMenu3 *iface,
	LPCMINVOKECOMMANDINFO lpcmi)
{
    ContextMenu *This = impl_from_IContextMenu3(iface);

    if (lpcmi->cbSize != sizeof(CMINVOKECOMMANDINFO))
        FIXME("Is an EX structure\n");

    TRACE("(%p)->(invcom=%p verb=%p wnd=%p)\n",This,lpcmi,lpcmi->lpVerb, lpcmi->hwnd);

    if (IS_INTRESOURCE(lpcmi->lpVerb) && LOWORD(lpcmi->lpVerb) > FCIDM_SHVIEWLAST)
    {
        TRACE("Invalid Verb %x\n", LOWORD(lpcmi->lpVerb));
        return E_INVALIDARG;
    }

    if (IS_INTRESOURCE(lpcmi->lpVerb))
    {
        unsigned int id = LOWORD(lpcmi->lpVerb);

        if (id >= OPENWITH_ID_OFFSET && id - OPENWITH_ID_OFFSET < open_with_menu_count(This->open_with))
        {
            WCHAR path[MAX_PATH];

            if (get_item_path(This, path))
                open_with_menu_invoke(This->open_with, lpcmi->hwnd, id - OPENWITH_ID_OFFSET, path);
            return S_OK;
        }
        if (id >= SENDTO_ID_OFFSET && id - SENDTO_ID_OFFSET < This->send_to_count)
        {
            do_send_to(This, lpcmi->hwnd, id - SENDTO_ID_OFFSET);
            return S_OK;
        }

        if (id >= VERB_ID_OFFSET && id - VERB_ID_OFFSET < This->verb_count)
        {
            execute_verb(This, lpcmi->hwnd, This->verbs[id - VERB_ID_OFFSET].verb);
            return S_OK;
        }

        switch (id + FCIDM_BASE)
        {
        case FCIDM_SHVIEW_RENAME:
        {
            IShellBrowser *browser;

            /* get the active IShellView */
            browser = (IShellBrowser*)SendMessageA(lpcmi->hwnd, CWM_GETISHELLBROWSER, 0, 0);
            if (browser)
            {
                IShellView *view;

                if(SUCCEEDED(IShellBrowser_QueryActiveShellView(browser, &view)))
                {
                    TRACE("(shellview=%p)\n", view);
                    IShellView_SelectItem(view, This->apidl[0],
                         SVSI_DESELECTOTHERS|SVSI_EDIT|SVSI_ENSUREVISIBLE|SVSI_FOCUSED|SVSI_SELECT);
                    IShellView_Release(view);
                }
            }
            break;
        }
        case FCIDM_SHVIEW_DELETE:
            TRACE("Verb FCIDM_SHVIEW_DELETE\n");
            DoDelete(This);
            break;
        case FCIDM_SHVIEW_COPY:
            TRACE("Verb FCIDM_SHVIEW_COPY\n");
            do_copy(This, lpcmi->hwnd, DROPEFFECT_COPY | DROPEFFECT_LINK);
            break;
        case FCIDM_SHVIEW_CUT:
            TRACE("Verb FCIDM_SHVIEW_CUT\n");
            do_copy(This, lpcmi->hwnd, DROPEFFECT_MOVE);
            break;
        case FCIDM_SHVIEW_INSERT:
            do_paste(This, lpcmi->hwnd);
            break;
        case FCIDM_SHVIEW_CREATELINK:
            do_create_shortcuts(This);
            break;
        case FCIDM_SHVIEW_PROPERTIES:
            TRACE("Verb FCIDM_SHVIEW_PROPERTIES\n");
            DoOpenProperties(This, lpcmi->hwnd);
            break;
        default:
            FIXME("Unhandled verb %#x.\n", id);
            return E_INVALIDARG;
        }
    }
    else
    {
        TRACE("Verb is %s\n",debugstr_a(lpcmi->lpVerb));
        if (strcmp(lpcmi->lpVerb,"delete")==0)
            DoDelete(This);
        else if (strcmp(lpcmi->lpVerb,"copy")==0)
            do_copy(This, lpcmi->hwnd, DROPEFFECT_COPY | DROPEFFECT_LINK);
        else if (strcmp(lpcmi->lpVerb,"cut")==0)
            do_copy(This, lpcmi->hwnd, DROPEFFECT_MOVE);
        else if (!strcmp(lpcmi->lpVerb, "paste"))
            do_paste(This, lpcmi->hwnd);
        else if (!strcmp(lpcmi->lpVerb, "link"))
            do_create_shortcuts(This);
        else if (strcmp(lpcmi->lpVerb,"properties")==0)
            DoOpenProperties(This, lpcmi->hwnd);
        else {
            FIXME("Unhandled string verb %s\n",debugstr_a(lpcmi->lpVerb));
            return E_FAIL;
        }
    }
    return S_OK;
}

static HRESULT WINAPI ItemMenu_GetCommandString(IContextMenu3 *iface, UINT_PTR cmdid, UINT flags,
    UINT *reserved, LPSTR name, UINT maxlen)
{
    ContextMenu *This = impl_from_IContextMenu3(iface);
    const WCHAR *cmdW = NULL;
    HRESULT hr = S_OK;

    TRACE("(%p)->(%Ix, %#x, %p, %p, %u)\n", This, cmdid, flags, reserved, name, maxlen);

    switch (flags)
    {
    case GCS_HELPTEXTA:
    case GCS_HELPTEXTW:
        hr = E_NOTIMPL;
        break;

    case GCS_VERBA:
    case GCS_VERBW:
        switch (cmdid + FCIDM_BASE)
        {
        case FCIDM_SHVIEW_CUT:
            cmdW = L"cut";
            break;
        case FCIDM_SHVIEW_COPY:
            cmdW = L"copy";
            break;
        case FCIDM_SHVIEW_CREATELINK:
            cmdW = L"link";
            break;
        case FCIDM_SHVIEW_DELETE:
            cmdW = L"delete";
            break;
        case FCIDM_SHVIEW_INSERT:
            cmdW = L"paste";
            break;
        case FCIDM_SHVIEW_PROPERTIES:
            cmdW = L"properties";
            break;
        case FCIDM_SHVIEW_RENAME:
            cmdW = L"rename";
            break;
        }

        if (cmdid >= VERB_ID_OFFSET && cmdid - VERB_ID_OFFSET < This->verb_count)
            cmdW = This->verbs[cmdid - VERB_ID_OFFSET].verb;

        if (!cmdW)
        {
            hr = E_INVALIDARG;
            break;
        }

        if (flags == GCS_VERBA)
            WideCharToMultiByte(CP_ACP, 0, cmdW, -1, name, maxlen, NULL, NULL);
        else
            lstrcpynW((WCHAR *)name, cmdW, maxlen);

        TRACE("name %s\n", flags == GCS_VERBA ? debugstr_a(name) : debugstr_w((WCHAR *)name));
        break;

    case GCS_VALIDATEA:
    case GCS_VALIDATEW:
        break;
    }

    return hr;
}

/**************************************************************************
* NOTES
*  should be only in IContextMenu2 and IContextMenu3
*  is nevertheless called from word95
*/
static HRESULT WINAPI ContextMenu_HandleMenuMsg(IContextMenu3 *iface, UINT msg,
    WPARAM wParam, LPARAM lParam)
{
    ContextMenu *This = impl_from_IContextMenu3(iface);
    FIXME("(%p)->(0x%x 0x%Ix 0x%Ix): stub\n", This, msg, wParam, lParam);
    return E_NOTIMPL;
}

static HRESULT WINAPI ContextMenu_HandleMenuMsg2(IContextMenu3 *iface, UINT msg,
    WPARAM wParam, LPARAM lParam, LRESULT *result)
{
    ContextMenu *This = impl_from_IContextMenu3(iface);
    FIXME("(%p)->(0x%x 0x%Ix 0x%Ix %p): stub\n", This, msg, wParam, lParam, result);
    return E_NOTIMPL;
}

static const IContextMenu3Vtbl ItemContextMenuVtbl =
{
    ContextMenu_QueryInterface,
    ContextMenu_AddRef,
    ContextMenu_Release,
    ItemMenu_QueryContextMenu,
    ItemMenu_InvokeCommand,
    ItemMenu_GetCommandString,
    ContextMenu_HandleMenuMsg,
    ContextMenu_HandleMenuMsg2
};

static HRESULT WINAPI ShellExtInit_QueryInterface(IShellExtInit *iface, REFIID riid, void **obj)
{
    ContextMenu *This = impl_from_IShellExtInit(iface);
    return IContextMenu3_QueryInterface(&This->IContextMenu3_iface, riid, obj);
}

static ULONG WINAPI ShellExtInit_AddRef(IShellExtInit *iface)
{
    ContextMenu *This = impl_from_IShellExtInit(iface);
    return IContextMenu3_AddRef(&This->IContextMenu3_iface);
}

static ULONG WINAPI ShellExtInit_Release(IShellExtInit *iface)
{
    ContextMenu *This = impl_from_IShellExtInit(iface);
    return IContextMenu3_Release(&This->IContextMenu3_iface);
}

static HRESULT WINAPI ShellExtInit_Initialize(IShellExtInit *iface, LPCITEMIDLIST folder,
    IDataObject *dataobj, HKEY progidkey)
{
    ContextMenu *This = impl_from_IShellExtInit(iface);

    FIXME("(%p)->(%p %p %p): stub\n", This, folder, dataobj, progidkey);

    return E_NOTIMPL;
}

static const IShellExtInitVtbl ShellExtInitVtbl =
{
    ShellExtInit_QueryInterface,
    ShellExtInit_AddRef,
    ShellExtInit_Release,
    ShellExtInit_Initialize
};

static HRESULT WINAPI ObjectWithSite_QueryInterface(IObjectWithSite *iface, REFIID riid, void **obj)
{
    ContextMenu *This = impl_from_IObjectWithSite(iface);
    return IContextMenu3_QueryInterface(&This->IContextMenu3_iface, riid, obj);
}

static ULONG WINAPI ObjectWithSite_AddRef(IObjectWithSite *iface)
{
    ContextMenu *This = impl_from_IObjectWithSite(iface);
    return IContextMenu3_AddRef(&This->IContextMenu3_iface);
}

static ULONG WINAPI ObjectWithSite_Release(IObjectWithSite *iface)
{
    ContextMenu *This = impl_from_IObjectWithSite(iface);
    return IContextMenu3_Release(&This->IContextMenu3_iface);
}

static HRESULT WINAPI ObjectWithSite_SetSite(IObjectWithSite *iface, IUnknown *site)
{
    ContextMenu *This = impl_from_IObjectWithSite(iface);

    FIXME("(%p)->(%p): stub\n", This, site);

    return E_NOTIMPL;
}

static HRESULT WINAPI ObjectWithSite_GetSite(IObjectWithSite *iface, REFIID riid, void **site)
{
    ContextMenu *This = impl_from_IObjectWithSite(iface);

    FIXME("(%p)->(%s %p): stub\n", This, debugstr_guid(riid), site);

    return E_NOTIMPL;
}

static const IObjectWithSiteVtbl ObjectWithSiteVtbl =
{
    ObjectWithSite_QueryInterface,
    ObjectWithSite_AddRef,
    ObjectWithSite_Release,
    ObjectWithSite_SetSite,
    ObjectWithSite_GetSite,
};

static WCHAR *get_verb_desc(HKEY key, const WCHAR *verb)
{
    DWORD size = 0;
    WCHAR *desc;
    DWORD ret;

    static const struct
    {
        const WCHAR *verb;
        unsigned int id;
    }
    builtin_verbs[] =
    {
        {L"explore", IDS_VERB_EXPLORE},
        {L"open", IDS_VERB_OPEN},
        {L"print", IDS_VERB_PRINT},
        {L"runas", IDS_VERB_RUNAS},
    };

    if ((ret = RegGetValueW(key, verb, NULL, RRF_RT_REG_SZ, NULL, NULL, &size)) == ERROR_MORE_DATA)
    {
        desc = malloc(size);
        RegGetValueW(key, verb, NULL, RRF_RT_REG_SZ, NULL, desc, &size);
        return desc;
    }

    /* Some verbs appear to have builtin descriptions on Windows, which aren't
     * stored in the registry. */

    for (unsigned int i = 0; i < ARRAY_SIZE(builtin_verbs); ++i)
    {
        if (!wcscmp(verb, builtin_verbs[i].verb))
            return shell_get_resource_string(builtin_verbs[i].id);
    }

    return wcsdup(verb);
}

static void build_verb_list(ContextMenu *menu)
{
    HKEY type_key, shell_key;
    size_t verb_capacity;
    WCHAR *verb_buffer;
    DWORD ret;

    if (!menu->cidl)
        return;

    get_filetype(menu->apidl[0], menu->filetype);

    /* If all of the files are not of the same type, we can't do anything
     * with them. */
    if (menu->cidl > 1)
    {
        WCHAR other_filetype[MAX_PATH];

        for (unsigned int i = 1; i < menu->cidl; ++i)
        {
            get_filetype(menu->apidl[i], other_filetype);
            if (wcscmp(menu->filetype, other_filetype))
                return;
        }
    }

    if ((ret = RegOpenKeyExW(HKEY_CLASSES_ROOT, menu->filetype, 0, KEY_READ, &type_key)))
        return;

    if ((ret = RegOpenKeyExW(type_key, L"shell", 0, KEY_READ, &shell_key)))
    {
        RegCloseKey(type_key);
        return;
    }

    verb_capacity = 256;
    verb_buffer = malloc(verb_capacity * sizeof(WCHAR));
    for (unsigned int i = 0; ; ++i)
    {
        DWORD size = verb_capacity;
        WCHAR *desc;

        ret = RegEnumKeyExW(shell_key, i, verb_buffer, &size, NULL, NULL, NULL, NULL);
        if (ret == ERROR_MORE_DATA)
        {
            verb_capacity = size;
            verb_buffer = realloc(verb_buffer, verb_capacity * sizeof(WCHAR));
            ret = RegEnumKeyExW(shell_key, i, verb_buffer, &size, NULL, NULL, NULL, NULL);
        }
        if (ret)
            break;

        if (!(desc = get_verb_desc(shell_key, verb_buffer)))
            continue;

        menu->verbs = realloc(menu->verbs, (menu->verb_count + 1) * sizeof(*menu->verbs));
        menu->verbs[menu->verb_count].verb = wcsdup(verb_buffer);
        menu->verbs[menu->verb_count].desc = desc;
        ++menu->verb_count;

        TRACE("Found verb %s, description %s.\n", debugstr_w(verb_buffer), debugstr_w(desc));
    }

    RegCloseKey(shell_key);

    /* TODO: Enumerate the shellex key as well. */

    RegCloseKey(type_key);
}

HRESULT ItemMenu_Constructor(IShellFolder *parent, LPCITEMIDLIST pidl, const LPCITEMIDLIST *apidl, UINT cidl,
    REFIID riid, void **pObj)
{
    ContextMenu* This;
    HRESULT hr;

    if (!(This = calloc(1, sizeof(*This))))
        return E_OUTOFMEMORY;

    This->IContextMenu3_iface.lpVtbl = &ItemContextMenuVtbl;
    This->IShellExtInit_iface.lpVtbl = &ShellExtInitVtbl;
    This->IObjectWithSite_iface.lpVtbl = &ObjectWithSiteVtbl;
    This->ref = 1;
    This->parent = parent;
    if (parent) IShellFolder_AddRef(parent);

    This->pidl = ILClone(pidl);
    This->apidl = _ILCopyaPidl(apidl, cidl);
    This->cidl = cidl;

    This->desktop = FALSE;

    build_verb_list(This);

    hr = IContextMenu3_QueryInterface(&This->IContextMenu3_iface, riid, pObj);
    IContextMenu3_Release(&This->IContextMenu3_iface);

    return hr;
}

/* Background menu implementation.  Ids are offsets from the caller's first id: FCIDM_SHVIEW_* - FCIDM_BASE for
 * the view's commands, then: */
#define BG_SORT_FIRST 0x180   /* Arrange Icons By: name, size, type, modified (the view's sort commands 0x30-0x33) */
#define BG_NEW_FIRST  0x200   /* the New menu object's items */

/* copies a menu resource, adding first to every id */
static void copy_menu_items(HMENU dst, UINT pos, HMENU src, UINT first)
{
    int i, count = GetMenuItemCount(src);

    for (i = 0; i < count; i++)
    {
        MENUITEMINFOW info = { sizeof(info) };
        WCHAR text[256];

        info.fMask = MIIM_ID | MIIM_FTYPE | MIIM_STATE | MIIM_STRING | MIIM_SUBMENU;
        info.dwTypeData = text;
        info.cch = ARRAY_SIZE(text);
        if (!GetMenuItemInfoW(src, i, TRUE, &info)) continue;
        if (info.hSubMenu)
        {
            HMENU sub = CreatePopupMenu();
            copy_menu_items(sub, 0, info.hSubMenu, first);
            info.hSubMenu = sub;
        }
        if (!(info.fType & MFT_SEPARATOR)) info.wID += first;
        info.dwTypeData = text;
        InsertMenuItemW(dst, pos + i, TRUE, &info);
    }
}

static HRESULT WINAPI BackgroundMenu_QueryContextMenu(
	IContextMenu3 *iface,
	HMENU hMenu,
	UINT indexMenu,
	UINT idCmdFirst,
	UINT idCmdLast,
	UINT uFlags)
{
    ContextMenu *This = impl_from_IContextMenu3(iface);
    HMENU hMyMenu;
    HRESULT hr;

    TRACE("(%p)->(hmenu=%p indexmenu=%x cmdfirst=%x cmdlast=%x flags=%x )\n",
          This, hMenu, indexMenu, idCmdFirst, idCmdLast, uFlags);

    hMyMenu = LoadMenuA(shell32_hInstance, "MENU_002");
    if (uFlags & CMF_DEFAULTONLY)
    {
        HMENU ourMenu = GetSubMenu(hMyMenu,0);
        UINT oldDef = GetMenuDefaultItem(hMenu,TRUE,GMDI_USEDISABLED);
        UINT newDef = GetMenuDefaultItem(ourMenu,TRUE,GMDI_USEDISABLED);
        if (newDef != oldDef)
            SetMenuDefaultItem(hMenu,newDef,TRUE);
        if (newDef!=0xFFFFFFFF)
            hr =  MAKE_HRESULT(SEVERITY_SUCCESS, FACILITY_NULL, newDef+1);
        else
            hr =  MAKE_HRESULT(SEVERITY_SUCCESS, FACILITY_NULL, 0);
    }
    else
    {
        UINT paste = clipboard_has_files() ? MF_ENABLED : MF_GRAYED, pos;
        IShellExtInit *init;
        ITEMIDLIST *pidl;

        copy_menu_items(hMenu, indexMenu, GetSubMenu(hMyMenu, 0), idCmdFirst);
        EnableMenuItem(hMenu, idCmdFirst + FCIDM_SHVIEW_INSERT - FCIDM_BASE, MF_BYCOMMAND | paste);
        EnableMenuItem(hMenu, idCmdFirst + FCIDM_SHVIEW_INSERTLINK - FCIDM_BASE, MF_BYCOMMAND | paste);

        /* Windows XP: "Undo Rename" and the like after Paste Shortcut while there is something to undo */
        if (undo_top() != UNDO_NONE)
        {
            WCHAR text[64];

            for (pos = 0; pos < GetMenuItemCount(hMenu); pos++)
                if (GetMenuItemID(hMenu, pos) == idCmdFirst + FCIDM_SHVIEW_INSERTLINK - FCIDM_BASE) break;
            undo_menu_text(text, ARRAY_SIZE(text));
            InsertMenuW(hMenu, pos + 1, MF_BYPOSITION | MF_STRING, idCmdFirst + FCIDM_SHVIEW_UNDO - FCIDM_BASE, text);
        }

        /* New, above the separator before Properties */
        if (!This->new_menu && SUCCEEDED(get_parent_pidl(This, &pidl)))
        {
            if (SUCCEEDED(new_menu_create(NULL, &IID_IShellExtInit, (void **)&init)))
            {
                if (SUCCEEDED(IShellExtInit_Initialize(init, pidl, NULL, NULL)))
                    IShellExtInit_QueryInterface(init, &IID_IContextMenu3, (void **)&This->new_menu);
                IShellExtInit_Release(init);
            }
            ILFree(pidl);
        }
        for (pos = 0; pos < GetMenuItemCount(hMenu); pos++)
            if (GetMenuItemID(hMenu, pos) == idCmdFirst + FCIDM_SHVIEW_PROPERTIES - FCIDM_BASE) break;
        if (This->new_menu && pos > 0)
        {
            InsertMenuW(hMenu, pos - 1, MF_BYPOSITION | MF_SEPARATOR, 0, NULL);
            IContextMenu3_QueryContextMenu(This->new_menu, hMenu, pos, idCmdFirst + BG_NEW_FIRST, idCmdLast, uFlags);
        }
        hr = MAKE_HRESULT(SEVERITY_SUCCESS, FACILITY_NULL, BG_NEW_FIRST + 0x40);
    }
    DestroyMenu(hMyMenu);

    TRACE("(%p)->returning 0x%lx\n",This,hr);
    return hr;
}

static void DoNewFolder(ContextMenu *This, IShellView *view)
{
    ISFHelper *helper;

    IShellFolder_QueryInterface(This->parent, &IID_ISFHelper, (void**)&helper);
    if (helper)
    {
        WCHAR nameW[MAX_PATH];
        LPITEMIDLIST pidl = NULL;

        if (SUCCEEDED(ISFHelper_GetUniqueName(helper, nameW, MAX_PATH)) && FAILED(ISFHelper_AddFolder(helper, 0, nameW, &pidl))) pidl = NULL;

        if (view && pidl)
        {
	    /* if we are in a shellview do labeledit */
	    IShellView_SelectItem(view,
                    pidl,(SVSI_DESELECTOTHERS | SVSI_EDIT | SVSI_ENSUREVISIBLE
                    |SVSI_FOCUSED|SVSI_SELECT));
        }

        SHFree(pidl);
        ISFHelper_Release(helper);
    }
}

static HRESULT WINAPI BackgroundMenu_InvokeCommand(
	IContextMenu3 *iface,
	LPCMINVOKECOMMANDINFO lpcmi)
{
    ContextMenu *This = impl_from_IContextMenu3(iface);
    IShellBrowser *browser;
    IShellView *view = NULL;
    HWND hWnd = NULL;

    TRACE("(%p)->(invcom=%p verb=%p wnd=%p)\n", This, lpcmi, lpcmi->lpVerb, lpcmi->hwnd);

    /* get the active IShellView */
    if ((browser = (IShellBrowser*)SendMessageA(lpcmi->hwnd, CWM_GETISHELLBROWSER, 0, 0)))
    {
        if (SUCCEEDED(IShellBrowser_QueryActiveShellView(browser, &view)))
	    IShellView_GetWindow(view, &hWnd);
    }

    if(HIWORD(lpcmi->lpVerb))
    {
        TRACE("%s\n", debugstr_a(lpcmi->lpVerb));

        if (!strcmp(lpcmi->lpVerb, CMDSTR_NEWFOLDERA))
        {
            DoNewFolder(This, view);
        }
        else if (!strcmp(lpcmi->lpVerb, CMDSTR_VIEWLISTA))
        {
            if (hWnd) SendMessageA(hWnd, WM_COMMAND, MAKEWPARAM(FCIDM_SHVIEW_LISTVIEW, 0), 0);
        }
        else if (!strcmp(lpcmi->lpVerb, CMDSTR_VIEWDETAILSA))
        {
	    if (hWnd) SendMessageA(hWnd, WM_COMMAND, MAKEWPARAM(FCIDM_SHVIEW_REPORTVIEW, 0), 0);
        }
        else if (!strcmp(lpcmi->lpVerb, "paste"))
        {
            do_paste(This, lpcmi->hwnd);
            if (view) IShellView_Refresh(view);
        }
        else if (!strcmp(lpcmi->lpVerb, "pastelink"))
        {
            do_paste_shortcut(This);
        }
        else if (!strcmp(lpcmi->lpVerb, "undo"))
        {
            undo_run(lpcmi->hwnd);
        }
        else
        {
            FIXME("please report: unknown verb %s\n", debugstr_a(lpcmi->lpVerb));
        }
    }
    else if (LOWORD(lpcmi->lpVerb) >= BG_NEW_FIRST)
    {
        if (This->new_menu)
        {
            CMINVOKECOMMANDINFO info = *lpcmi;
            IObjectWithSite *site;

            /* the view shows the new item for renaming */
            if (view && SUCCEEDED(IContextMenu3_QueryInterface(This->new_menu, &IID_IObjectWithSite, (void **)&site)))
            {
                IObjectWithSite_SetSite(site, (IUnknown *)view);
                IObjectWithSite_Release(site);
            }
            info.lpVerb = MAKEINTRESOURCEA(LOWORD(lpcmi->lpVerb) - BG_NEW_FIRST);
            IContextMenu3_InvokeCommand(This->new_menu, &info);
        }
    }
    else if (LOWORD(lpcmi->lpVerb) >= BG_SORT_FIRST && LOWORD(lpcmi->lpVerb) < BG_SORT_FIRST + 4)
    {
        if (hWnd) SendMessageA(hWnd, WM_COMMAND, MAKEWPARAM(0x30 + LOWORD(lpcmi->lpVerb) - BG_SORT_FIRST, 0), 0);
    }
    else
    {
        switch (LOWORD(lpcmi->lpVerb) + FCIDM_BASE)
        {
            case FCIDM_SHVIEW_INSERTLINK:
                do_paste_shortcut(This);
                break;

            case FCIDM_SHVIEW_UNDO:
                undo_run(lpcmi->hwnd);
                break;

	    case FCIDM_SHVIEW_REFRESH:
	        if (view) IShellView_Refresh(view);
                break;

            case FCIDM_SHVIEW_NEWFOLDER:
                DoNewFolder(This, view);
                break;

            case FCIDM_SHVIEW_INSERT:
                do_paste(This, lpcmi->hwnd);
                if (view) IShellView_Refresh(view);
                break;

            case FCIDM_SHVIEW_PROPERTIES:
                if (This->desktop) {
		    ShellExecuteA(lpcmi->hwnd, "open", "rundll32.exe shell32.dll,Control_RunDLL desk.cpl", NULL, NULL, SW_SHOWNORMAL);
		} else {
		    IPersistFolder2 *pf2;
		    CLSID clsid;

		    if (This->parent &&
		        SUCCEEDED(IShellFolder_QueryInterface(This->parent, &IID_IPersistFolder2, (void **)&pf2)))
		    {
		        if (SUCCEEDED(IPersistFolder2_GetClassID(pf2, &clsid)) &&
		            IsEqualCLSID(&clsid, &CLSID_RecycleBin))
		        {
		            IPersistFolder2_Release(pf2);
		            show_recycle_bin_properties(lpcmi->hwnd);
		            break;
		        }
		        IPersistFolder2_Release(pf2);
		    }
		    FIXME("launch item properties dialog\n");
		}
		break;

            default:
                /* if it's an id just pass it to the parent shv */
                if (hWnd) SendMessageA(hWnd, WM_COMMAND, MAKEWPARAM(LOWORD(lpcmi->lpVerb) + FCIDM_BASE, 0), 0);
                break;
         }
    }

    if (view)
        IShellView_Release(view);

    return S_OK;
}

static HRESULT WINAPI BackgroundMenu_GetCommandString(
	IContextMenu3 *iface,
	UINT_PTR idCommand,
	UINT uFlags,
	UINT* lpReserved,
	LPSTR lpszName,
	UINT uMaxNameLen)
{
    ContextMenu *This = impl_from_IContextMenu3(iface);
    const WCHAR *cmdW = NULL;
    HRESULT hr = E_FAIL;

    TRACE("(%p)->(idcom=%Ix flags=%x %p name=%p len=%x)\n",This, idCommand, uFlags, lpReserved, lpszName, uMaxNameLen);

    switch (uFlags)
    {
    case GCS_HELPTEXTA:
    case GCS_HELPTEXTW:
        hr = E_NOTIMPL;
        break;

    case GCS_VERBA:
    case GCS_VERBW:
        switch (idCommand + FCIDM_BASE)
        {
        case FCIDM_SHVIEW_INSERT:
            cmdW = L"paste";
            break;
        case FCIDM_SHVIEW_PROPERTIES:
            cmdW = L"properties";
            break;
        }

        if (!cmdW)
        {
            hr = E_INVALIDARG;
            break;
        }

        if (uFlags == GCS_VERBA)
            WideCharToMultiByte(CP_ACP, 0, cmdW, -1, lpszName, uMaxNameLen, NULL, NULL);
        else
            lstrcpynW((WCHAR *)lpszName, cmdW, uMaxNameLen);
        TRACE("name %s\n", uFlags == GCS_VERBA ? debugstr_a(lpszName) : debugstr_w((WCHAR *)lpszName));
        hr = S_OK;
        break;

    case GCS_VALIDATEA:
    case GCS_VALIDATEW:
        /* test the existence of the menu items, the file dialog enables
           the buttons according to this */
        if (HIWORD(idCommand))
        {
            if (!strcmp((LPSTR)idCommand, CMDSTR_VIEWLISTA) ||
                !strcmp((LPSTR)idCommand, CMDSTR_VIEWDETAILSA) ||
                !strcmp((LPSTR)idCommand, CMDSTR_NEWFOLDERA))
                hr = S_OK;
            else
            {
                FIXME("unknown command string %s\n", uFlags == GCS_VALIDATEA ? debugstr_a((LPSTR)idCommand) : debugstr_w((WCHAR*)idCommand));
                hr = E_FAIL;
            }
        }
        break;
    }
    return hr;
}

static const IContextMenu3Vtbl BackgroundContextMenuVtbl =
{
    ContextMenu_QueryInterface,
    ContextMenu_AddRef,
    ContextMenu_Release,
    BackgroundMenu_QueryContextMenu,
    BackgroundMenu_InvokeCommand,
    BackgroundMenu_GetCommandString,
    ContextMenu_HandleMenuMsg,
    ContextMenu_HandleMenuMsg2
};

HRESULT BackgroundMenu_Constructor(IShellFolder *parent, BOOL desktop, REFIID riid, void **pObj)
{
    ContextMenu *This;
    HRESULT hr;

    if (!(This = calloc(1, sizeof(*This))))
        return E_OUTOFMEMORY;

    This->IContextMenu3_iface.lpVtbl = &BackgroundContextMenuVtbl;
    This->IShellExtInit_iface.lpVtbl = &ShellExtInitVtbl;
    This->IObjectWithSite_iface.lpVtbl = &ObjectWithSiteVtbl;
    This->ref = 1;
    This->parent = parent;

    This->desktop = desktop;
    if (parent) IShellFolder_AddRef(parent);

    hr = IContextMenu3_QueryInterface(&This->IContextMenu3_iface, riid, pObj);
    IContextMenu3_Release(&This->IContextMenu3_iface);

    return hr;
}

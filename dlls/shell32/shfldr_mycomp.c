/*
 *    Virtual Workplace folder
 *
 *    Copyright 1997            Marcus Meissner
 *    Copyright 1998, 1999, 2002    Juergen Schmied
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

#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <stdio.h>
#include <math.h>

#define COBJMACROS
#include "winerror.h"
#include "windef.h"
#include "winbase.h"
#include "winreg.h"

#include "wingdi.h"
#include "winuser.h"
#include "prsht.h"
#include "pidl.h"
#include "shlguid.h"
#include "shell32_main.h"
#include "shresdef.h"
#include "shlwapi.h"
#include "wine/debug.h"
#include "debughlp.h"
#include "shfldr.h"
#include "lmcons.h"

WINE_DEFAULT_DEBUG_CHANNEL (shell);

/***********************************************************************
*   IShellFolder implementation
*/

typedef struct {
    IShellFolder2   IShellFolder2_iface;
    IPersistFolder2 IPersistFolder2_iface;
    LONG            ref;

    /* both paths are parsible from the desktop */
    LPITEMIDLIST pidlRoot;    /* absolute pidl */
} IMyComputerFolderImpl;

static const IShellFolder2Vtbl vt_ShellFolder2;
static const IPersistFolder2Vtbl vt_PersistFolder2;

static inline IMyComputerFolderImpl *impl_from_IShellFolder2(IShellFolder2 *iface)
{
    return CONTAINING_RECORD(iface, IMyComputerFolderImpl, IShellFolder2_iface);
}

static inline IMyComputerFolderImpl *impl_from_IPersistFolder2(IPersistFolder2 *iface)
{
    return CONTAINING_RECORD(iface, IMyComputerFolderImpl, IPersistFolder2_iface);
}


/***********************************************************************
*   IShellFolder [MyComputer] implementation
*/

static const shvheader mycomputer_header[] =
{
    { &FMTID_Storage, PID_STG_NAME, IDS_SHV_COLUMN1, SHCOLSTATE_TYPE_STR | SHCOLSTATE_ONBYDEFAULT, LVCFMT_RIGHT, 15 },
    { &FMTID_Storage, PID_STG_STORAGETYPE, IDS_SHV_COLUMN3, SHCOLSTATE_TYPE_STR | SHCOLSTATE_ONBYDEFAULT, LVCFMT_RIGHT, 10 },
    { NULL, 0, IDS_SHV_COLUMN6, SHCOLSTATE_TYPE_STR | SHCOLSTATE_ONBYDEFAULT, LVCFMT_RIGHT, 10 },
    { NULL, 0, IDS_SHV_COLUMN7, SHCOLSTATE_TYPE_STR | SHCOLSTATE_ONBYDEFAULT, LVCFMT_RIGHT, 10 },
};

/* "Local Disk", "CD Drive" and so on, as Windows names a drive without a label and in the Type column */
static void drive_type_name(const WCHAR *root, WCHAR *name, UINT size)
{
    UINT id;

    switch (GetDriveTypeW(root))
    {
    case DRIVE_CDROM:     id = IDS_CD_DRIVE; break;
    case DRIVE_REMOVABLE: id = IDS_REMOVABLE_DISK; break;
    case DRIVE_REMOTE:    id = IDS_NETWORK_DRIVE; break;
    default:              id = IDS_LOCAL_DISK; break;
    }
    LoadStringW(shell32_hInstance, id, name, size);
}

/**************************************************************************
*    ISF_MyComputer_Constructor
*/
HRESULT WINAPI ISF_MyComputer_Constructor (IUnknown * pUnkOuter, REFIID riid, LPVOID * ppv)
{
    IMyComputerFolderImpl *sf;

    TRACE ("unkOut=%p %s\n", pUnkOuter, shdebugstr_guid (riid));

    if (!ppv)
        return E_POINTER;
    if (pUnkOuter)
        return CLASS_E_NOAGGREGATION;

    sf = LocalAlloc (LMEM_ZEROINIT, sizeof (IMyComputerFolderImpl));
    if (!sf)
        return E_OUTOFMEMORY;

    sf->ref = 0;
    sf->IShellFolder2_iface.lpVtbl = &vt_ShellFolder2;
    sf->IPersistFolder2_iface.lpVtbl = &vt_PersistFolder2;
    sf->pidlRoot = _ILCreateMyComputer ();    /* my qualified pidl */

    if (FAILED (IShellFolder2_QueryInterface (&sf->IShellFolder2_iface, riid, ppv)))
    {
        IShellFolder2_Release (&sf->IShellFolder2_iface);
        return E_NOINTERFACE;
    }

    TRACE ("--(%p)\n", sf);
    return S_OK;
}

/**************************************************************************
 *    ISF_MyComputer_fnQueryInterface
 *
 * NOTES supports not IPersist/IPersistFolder
 */
static HRESULT WINAPI ISF_MyComputer_fnQueryInterface (IShellFolder2 *iface,
               REFIID riid, LPVOID *ppvObj)
{
    IMyComputerFolderImpl *This = impl_from_IShellFolder2(iface);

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
    TRACE ("-- Interface: E_NOINTERFACE\n");
    return E_NOINTERFACE;
}

static ULONG WINAPI ISF_MyComputer_fnAddRef (IShellFolder2 * iface)
{
    IMyComputerFolderImpl *This = impl_from_IShellFolder2(iface);
    ULONG refCount = InterlockedIncrement(&This->ref);

    TRACE ("(%p)->(count=%lu)\n", This, refCount - 1);

    return refCount;
}

static ULONG WINAPI ISF_MyComputer_fnRelease (IShellFolder2 * iface)
{
    IMyComputerFolderImpl *This = impl_from_IShellFolder2(iface);
    ULONG refCount = InterlockedDecrement(&This->ref);

    TRACE ("(%p)->(count=%lu)\n", This, refCount + 1);

    if (!refCount)
    {
        TRACE ("-- destroying IShellFolder(%p)\n", This);
        SHFree (This->pidlRoot);
        LocalFree (This);
    }
    return refCount;
}

/**************************************************************************
*    ISF_MyComputer_fnParseDisplayName
*/
static HRESULT WINAPI ISF_MyComputer_fnParseDisplayName (IShellFolder2 *iface,
               HWND hwndOwner, LPBC pbc, LPOLESTR lpszDisplayName,
               DWORD * pchEaten, LPITEMIDLIST * ppidl, DWORD * pdwAttributes)
{
    IMyComputerFolderImpl *This = impl_from_IShellFolder2(iface);
    HRESULT hr = E_INVALIDARG;
    LPCWSTR szNext = NULL;
    WCHAR c, szElement[MAX_PATH];
    LPITEMIDLIST pidlTemp = NULL;
    CLSID clsid;

    TRACE("(%p)->(HWND=%p,%p,%p=%s,%p,pidl=%p,%p)\n", This,
          hwndOwner, pbc, lpszDisplayName, debugstr_w (lpszDisplayName),
          pchEaten, ppidl, pdwAttributes);

    *ppidl = 0;
    if (pchEaten)
        *pchEaten = 0;        /* strange but like the original */

    /* handle CLSID paths */
    if (lpszDisplayName[0] == ':' && lpszDisplayName[1] == ':')
    {
        szNext = GetNextElementW (lpszDisplayName, szElement, MAX_PATH);
        TRACE ("-- element: %s\n", debugstr_w (szElement));
        SHCLSIDFromStringW (szElement + 2, &clsid);
        pidlTemp = _ILCreateGuid (PT_GUID, &clsid);
    }
    /* we can't use PathGetDriveNumberW because we can't have the \\?\ prefix */
    else if ((c = towupper(lpszDisplayName[0])) >= 'A' && c <= 'Z' &&
             lpszDisplayName[1] == ':' &&
             (lpszDisplayName[2] == '\\' || lpszDisplayName[2] == '\0'))
    {
        /* drive letter has to be uppercase to enable PIDL comparison */
        szElement[0] = c;
        szElement[1] = ':';
        szElement[2] = '\\';
        szElement[3] = '\0';
        szNext = &lpszDisplayName[2] + (lpszDisplayName[2] == '\\');
        pidlTemp = _ILCreateDrive (szElement);
    }

    if (szNext && *szNext)
    {
        hr = SHELL32_ParseNextElement (iface, hwndOwner, pbc, &pidlTemp,
                              (LPOLESTR) szNext, pchEaten, pdwAttributes);
    }
    else if (pidlTemp)
    {
        if (pdwAttributes && *pdwAttributes)
            SHELL32_GetItemAttributes (&This->IShellFolder2_iface, pidlTemp, pdwAttributes);
        hr = S_OK;
    }

    *ppidl = pidlTemp;

    TRACE ("(%p)->(-- ret=0x%08lx)\n", This, hr);

    return hr;
}

/* retrieve a map of drives that should be displayed */
static DWORD get_drive_map(void)
{
    return GetLogicalDrives() & ~SHRestricted( REST_NODRIVES );
}

/* Windows XP lists Control Panel in the folder trees but not in the My Computer window, which enumerates
 * non-folders too; HideMyComputerIcons names such items. */
static BOOL hidden_in_view(const WCHAR *clsid, DWORD flags)
{
    DWORD value = 0, size = sizeof(value);

    if (!(flags & SHCONTF_NONFOLDERS)) return FALSE;
    return !RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\HideMyComputerIcons",
                         clsid, RRF_RT_REG_DWORD, NULL, &value, &size) && value;
}

/**************************************************************************
 *  CreateMyCompEnumList()
 */
static BOOL CreateMyCompEnumList(IEnumIDListImpl *list, DWORD dwFlags)
{
    BOOL ret = TRUE;

    TRACE("(%p)->(flags=0x%08lx)\n", list, dwFlags);

    /* enumerate the folders */
    if (dwFlags & SHCONTF_FOLDERS)
    {
        WCHAR wszDriveName[] = L"A:\\";
        DWORD dwDrivemap = get_drive_map();
        HKEY hkey;
        UINT i;

        while (ret && wszDriveName[0]<='Z')
        {
            if(dwDrivemap & 0x00000001L)
                ret = AddToEnumList(list, _ILCreateDrive(wszDriveName));
            wszDriveName[0]++;
            dwDrivemap = dwDrivemap >> 1;
        }

        TRACE("-- (%p)-> enumerate (mycomputer shell extensions)\n",list);
        for (i=0; i<2; i++) {
            if (ret && !RegOpenKeyExW(i == 0 ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER,
                                      L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Explorer\\MyComputer\\Namespace",
                                      0, KEY_READ, &hkey))
            {
                WCHAR iid[50];
                int i=0;

                while (ret)
                {
                    DWORD size;
                    LONG r;

                    size = ARRAY_SIZE(iid);
                    r = RegEnumKeyExW(hkey, i, iid, &size, 0, NULL, NULL, NULL);
                    if (ERROR_SUCCESS == r)
                    {
                        /* FIXME: shell extensions, shouldn't the type be
                         * PT_SHELLEXT? */
                        if (!hidden_in_view(iid, dwFlags))
                            ret = AddToEnumList(list, _ILCreateGuidFromStrW(iid));
                        i++;
                    }
                    else if (ERROR_NO_MORE_ITEMS == r)
                        break;
                    else
                        ret = FALSE;
                }
                RegCloseKey(hkey);
            }
        }
    }
    return ret;
}

/**************************************************************************
*        ISF_MyComputer_fnEnumObjects
*/
static HRESULT WINAPI ISF_MyComputer_fnEnumObjects (IShellFolder2 *iface,
               HWND hwndOwner, DWORD dwFlags, LPENUMIDLIST *ppEnumIDList)
{
    IMyComputerFolderImpl *This = impl_from_IShellFolder2(iface);
    IEnumIDListImpl *list;

    TRACE("(%p)->(HWND=%p flags=0x%08lx pplist=%p)\n", This,
          hwndOwner, dwFlags, ppEnumIDList);

    if (!(list = IEnumIDList_Constructor()))
        return E_OUTOFMEMORY;
    CreateMyCompEnumList(list, dwFlags);
    *ppEnumIDList = &list->IEnumIDList_iface;

    TRACE ("-- (%p)->(new ID List: %p)\n", This, *ppEnumIDList);

    return S_OK;
}

/**************************************************************************
*        ISF_MyComputer_fnBindToObject
*/
static HRESULT WINAPI ISF_MyComputer_fnBindToObject (IShellFolder2 *iface,
               LPCITEMIDLIST pidl, LPBC pbcReserved, REFIID riid, LPVOID *ppvOut)
{
    IMyComputerFolderImpl *This = impl_from_IShellFolder2(iface);

    TRACE("(%p)->(pidl=%p,%p,%s,%p)\n", This,
          pidl, pbcReserved, shdebugstr_guid (riid), ppvOut);

    return SHELL32_BindToChild (This->pidlRoot, &CLSID_ShellFSFolder, NULL, pidl, riid, ppvOut);
}

/**************************************************************************
*    ISF_MyComputer_fnBindToStorage
*/
static HRESULT WINAPI ISF_MyComputer_fnBindToStorage (IShellFolder2 * iface,
               LPCITEMIDLIST pidl, LPBC pbcReserved, REFIID riid, LPVOID *ppvOut)
{
    IMyComputerFolderImpl *This = impl_from_IShellFolder2(iface);

    FIXME("(%p)->(pidl=%p,%p,%s,%p) stub\n", This,
          pidl, pbcReserved, shdebugstr_guid (riid), ppvOut);

    *ppvOut = NULL;
    return E_NOTIMPL;
}

/**************************************************************************
*     ISF_MyComputer_fnCompareIDs
*/

static HRESULT WINAPI ISF_MyComputer_fnCompareIDs (IShellFolder2 *iface,
               LPARAM lParam, LPCITEMIDLIST pidl1, LPCITEMIDLIST pidl2)
{
    IMyComputerFolderImpl *This = impl_from_IShellFolder2(iface);
    HRESULT hr;

    TRACE ("(%p)->(0x%08Ix,pidl1=%p,pidl2=%p)\n", This, lParam, pidl1, pidl2);
    hr = SHELL32_CompareIDs(&This->IShellFolder2_iface, lParam, pidl1, pidl2);
    TRACE ("-- 0x%08lx\n", hr);
    return hr;
}

/**************************************************************************
*    ISF_MyComputer_fnCreateViewObject
*/
static HRESULT WINAPI ISF_MyComputer_fnCreateViewObject (IShellFolder2 *iface,
               HWND hwndOwner, REFIID riid, LPVOID * ppvOut)
{
    IMyComputerFolderImpl *This = impl_from_IShellFolder2(iface);
    LPSHELLVIEW pShellView;
    HRESULT hr = E_INVALIDARG;

    TRACE("(%p)->(hwnd=%p,%s,%p)\n", This,
          hwndOwner, shdebugstr_guid (riid), ppvOut);

    if (!ppvOut)
        return hr;

    *ppvOut = NULL;

    if (IsEqualIID (riid, &IID_IDropTarget))
    {
        WARN ("IDropTarget not implemented\n");
        hr = E_NOTIMPL;
    }
    else if (IsEqualIID (riid, &IID_IContextMenu))
    {
        hr = BackgroundMenu_Constructor((IShellFolder*)iface, FALSE, riid, ppvOut);
    }
    else if (IsEqualIID (riid, &IID_IShellView))
    {
        pShellView = IShellView_Constructor ((IShellFolder *) iface);
        if (pShellView)
        {
            hr = IShellView_QueryInterface (pShellView, riid, ppvOut);
            IShellView_Release (pShellView);
        }
    }
    TRACE ("-- (%p)->(interface=%p)\n", This, ppvOut);
    return hr;
}

/**************************************************************************
*  ISF_MyComputer_fnGetAttributesOf
*/
static HRESULT WINAPI ISF_MyComputer_fnGetAttributesOf (IShellFolder2 * iface,
                UINT cidl, LPCITEMIDLIST * apidl, DWORD * rgfInOut)
{
    IMyComputerFolderImpl *This = impl_from_IShellFolder2(iface);
    HRESULT hr = S_OK;

    TRACE ("(%p)->(cidl=%d apidl=%p mask=%p (0x%08lx))\n",
           This, cidl, apidl, rgfInOut, rgfInOut ? *rgfInOut : 0);

    if (!rgfInOut)
        return E_INVALIDARG;
    if (cidl && !apidl)
        return E_INVALIDARG;

    if (*rgfInOut == 0)
        *rgfInOut = ~0;
    
    if(cidl == 0){
        IShellFolder2 *parent = NULL;
        LPCITEMIDLIST rpidl = NULL;

        hr = SHBindToParent(This->pidlRoot, &IID_IShellFolder2, (void **)&parent, &rpidl);
        if(SUCCEEDED(hr)) {
            SHELL32_GetItemAttributes(parent, rpidl, rgfInOut);
            IShellFolder2_Release(parent);
        }
    } else {
        while (cidl > 0 && *apidl) {
            pdump (*apidl);
            SHELL32_GetItemAttributes(&This->IShellFolder2_iface, *apidl, rgfInOut);
            apidl++;
            cidl--;
        }
    }
    /* make sure SFGAO_VALIDATE is cleared, some apps depend on that */
    *rgfInOut &= ~SFGAO_VALIDATE;

    TRACE ("-- result=0x%08lx\n", *rgfInOut);
    return hr;
}

/**************************************************************************
*    ISF_MyComputer_fnGetUIObjectOf
*
* PARAMETERS
*  hwndOwner [in]  Parent window for any output
*  cidl      [in]  array size
*  apidl     [in]  simple pidl array
*  riid      [in]  Requested Interface
*  prgfInOut [   ] reserved
*  ppvObject [out] Resulting Interface
*
*/
static HRESULT WINAPI ISF_MyComputer_fnGetUIObjectOf (IShellFolder2 * iface,
                HWND hwndOwner, UINT cidl, LPCITEMIDLIST * apidl, REFIID riid,
                UINT * prgfInOut, LPVOID * ppvOut)
{
    IMyComputerFolderImpl *This = impl_from_IShellFolder2(iface);

    LPITEMIDLIST pidl;
    IUnknown *pObj = NULL;
    HRESULT hr = E_INVALIDARG;

    TRACE("(%p)->(%p,%u,apidl=%p,%s,%p,%p)\n", This,
          hwndOwner, cidl, apidl, shdebugstr_guid (riid), prgfInOut, ppvOut);

    if (!ppvOut)
        return hr;

    *ppvOut = NULL;

    if (IsEqualIID (riid, &IID_IContextMenu) && (cidl >= 1))
    {
        return ItemMenu_Constructor((IShellFolder*) iface, This->pidlRoot, apidl, cidl, riid, ppvOut);
    }
    else if (IsEqualIID (riid, &IID_IDataObject) && (cidl >= 1))
    {
        pObj = (LPUNKNOWN) IDataObject_Constructor (hwndOwner,
                                              This->pidlRoot, apidl, cidl);
        hr = S_OK;
    }
    else if (IsEqualIID (riid, &IID_IExtractIconA) && (cidl == 1))
    {
        pidl = ILCombine (This->pidlRoot, apidl[0]);
        pObj = (LPUNKNOWN) IExtractIconA_Constructor (pidl);
        ILFree(pidl);
        hr = S_OK;
    }
    else if (IsEqualIID (riid, &IID_IExtractIconW) && (cidl == 1))
    {
        pidl = ILCombine (This->pidlRoot, apidl[0]);
        pObj = (LPUNKNOWN) IExtractIconW_Constructor (pidl);
        ILFree(pidl);
        hr = S_OK;
    }
    else if (IsEqualIID (riid, &IID_IDropTarget) && (cidl >= 1))
    {
        hr = IShellFolder2_QueryInterface (iface, &IID_IDropTarget,
                                          (LPVOID *) &pObj);
    }
    else if ((IsEqualIID(riid,&IID_IShellLinkW) ||
              IsEqualIID(riid,&IID_IShellLinkA)) && (cidl == 1))
    {
        pidl = ILCombine (This->pidlRoot, apidl[0]);
        hr = IShellLink_ConstructFromFile(NULL, riid, pidl, &pObj);
        ILFree(pidl);
    }
    else 
        hr = E_NOINTERFACE;

    if (SUCCEEDED(hr) && !pObj)
        hr = E_OUTOFMEMORY;

    *ppvOut = pObj;
    TRACE ("(%p)->hr=0x%08lx\n", This, hr);
    return hr;
}

/**************************************************************************
*    ISF_MyComputer_fnGetDisplayNameOf
*/
static HRESULT WINAPI ISF_MyComputer_fnGetDisplayNameOf (IShellFolder2 *iface,
               LPCITEMIDLIST pidl, DWORD dwFlags, LPSTRRET strRet)
{
    IMyComputerFolderImpl *This = impl_from_IShellFolder2(iface);

    LPWSTR pszPath;
    HRESULT hr = S_OK;

    TRACE ("(%p)->(pidl=%p,0x%08lx,%p)\n", This, pidl, dwFlags, strRet);
    pdump (pidl);

    if (!strRet)
        return E_INVALIDARG;

    pszPath = CoTaskMemAlloc((MAX_PATH +1) * sizeof(WCHAR));
    if (!pszPath)
        return E_OUTOFMEMORY;

    pszPath[0] = 0;

    if (!pidl->mkid.cb)
    {
        /* parsing name like ::{...} */
        pszPath[0] = ':';
        pszPath[1] = ':';
        SHELL32_GUIDToStringW(&CLSID_MyComputer, &pszPath[2]);
    }
    else if (_ILIsPidlSimple(pidl))    
    {
        /* take names of special folders only if its only this folder */
        if (_ILIsSpecialFolder(pidl))
        {
            GUID const *clsid;

            clsid = _ILGetGUIDPointer (pidl);
            if (clsid)
            {
                if ((GET_SHGDN_FOR (dwFlags) & (SHGDN_FORPARSING | SHGDN_FORADDRESSBAR)) == SHGDN_FORPARSING)
                {
                    BOOL bWantsForParsing = FALSE;
                    WCHAR szRegPath[100];
                    LONG r;

                    /*
                     * We can only get a filesystem path from a shellfolder
                     * if the value WantsFORPARSING exists in
                     *      CLSID\\{...}\\shellfolder 
                     * exception: the MyComputer folder has this keys not
                     *            but like any filesystem backed
                     *            folder it needs these behaviour
                     *
                     * Get the "WantsFORPARSING" flag from the registry
                     */

                    lstrcpyW (szRegPath, L"CLSID\\");
                    SHELL32_GUIDToStringW (clsid, &szRegPath[6]);
                    lstrcatW (szRegPath, L"\\shellfolder");
                    r = SHGetValueW (HKEY_CLASSES_ROOT, szRegPath, L"WantsForParsing", NULL, NULL, NULL);
                    if (r == ERROR_SUCCESS)
                        bWantsForParsing = TRUE;

                    if ((GET_SHGDN_RELATION (dwFlags) == SHGDN_NORMAL) &&
                        bWantsForParsing)
                    {
                        /*
                         * We need the filesystem path to the destination folder
                         * Only the folder itself can know it
                         */
                        hr = SHELL32_GetDisplayNameOfChild (iface, pidl,
                                                dwFlags, pszPath, MAX_PATH);
                    }
                    else
                    {
                        LPWSTR p = pszPath;

                        /* parsing name like ::{...} */
                        p[0] = ':';
                        p[1] = ':';
                        p += 2;
                        p += SHELL32_GUIDToStringW(&CLSID_MyComputer, p);

                        /* \:: */
                        p[0] = '\\';
                        p[1] = ':';
                        p[2] = ':';
                        p += 3;
                        SHELL32_GUIDToStringW(clsid, p);
                    }
                }
                else
                {
                    /* user friendly name; Windows XP lists My Documents here as "<user>'s Documents" */
                    WCHAR user[UNLEN + 1];
                    DWORD len = ARRAY_SIZE(user);

                    if (IsEqualGUID(clsid, &CLSID_MyDocuments) && GetUserNameW(user, &len))
                        swprintf(pszPath, MAX_PATH, L"%s's Documents", user);
                    else
                        HCR_GetClassNameW (clsid, pszPath, MAX_PATH);
                }
            }
            else
            {
                /* append my own path */
                _ILSimpleGetTextW (pidl, pszPath, MAX_PATH);
            }
        }
        else if (_ILIsDrive(pidl))
        {        
            _ILSimpleGetTextW (pidl, pszPath, MAX_PATH);    /* append my own path */

            /* long view "lw_name (C:)", or "Local Disk (C:)" and the like without a label */
            if (!(dwFlags & SHGDN_FORPARSING))
            {
                WCHAR wszDrive[32 /* label */ + 6 /* ' (C:)'\0 */] = {0};

                GetVolumeInformationW (pszPath, wszDrive, ARRAY_SIZE(wszDrive) - 5, NULL, NULL,
                        NULL, NULL, 0);
                if (!wszDrive[0]) drive_type_name (pszPath, wszDrive, ARRAY_SIZE(wszDrive) - 5);
                lstrcatW (wszDrive, L" (");
                lstrcpynW (wszDrive + lstrlenW(wszDrive), pszPath, 3);
                lstrcatW (wszDrive, L")");
                lstrcpyW (pszPath, wszDrive);
            }
        }
        else 
        {
            /* Neither a shell namespace extension nor a drive letter. */
            ERR("Wrong pidl type\n");
            CoTaskMemFree(pszPath);
            return E_INVALIDARG;
        }
    }
    else
    {
        /* Complex pidl. Let the child folder do the work */
        hr = SHELL32_GetDisplayNameOfChild(iface, pidl, dwFlags, pszPath, MAX_PATH);
    }

    if (SUCCEEDED (hr))
    {
        /* Win9x always returns ANSI strings, NT always returns Unicode strings */
        if (GetVersion() & 0x80000000)
        {
            strRet->uType = STRRET_CSTR;
            if (!WideCharToMultiByte(CP_ACP, 0, pszPath, -1, strRet->cStr, MAX_PATH,
                    NULL, NULL))
                strRet->cStr[0] = '\0';
            CoTaskMemFree(pszPath);
        }
        else
        {
            strRet->uType = STRRET_WSTR;
            strRet->pOleStr = pszPath;
        }
    }
    else
        CoTaskMemFree(pszPath);

    TRACE ("-- (%p)->(%s)\n", This, strRet->uType == STRRET_CSTR ? strRet->cStr : debugstr_w(strRet->pOleStr));
    return hr;
}

/**************************************************************************
*  ISF_MyComputer_fnSetNameOf
*  Changes the name of a file object or subfolder, possibly changing its item
*  identifier in the process.
*
* PARAMETERS
*  hwndOwner  [in]   Owner window for output
*  pidl       [in]   simple pidl of item to change
*  lpszName   [in]   the items new display name
*  dwFlags    [in]   SHGNO formatting flags
*  ppidlOut   [out]  simple pidl returned
*/
static HRESULT WINAPI ISF_MyComputer_fnSetNameOf (
               IShellFolder2 * iface, HWND hwndOwner, LPCITEMIDLIST pidl,
               LPCOLESTR lpName, DWORD dwFlags, LPITEMIDLIST * pPidlOut)
{
    IMyComputerFolderImpl *This = impl_from_IShellFolder2(iface);
    FIXME ("(%p)->(%p,pidl=%p,%s,%lu,%p)\n", This,
           hwndOwner, pidl, debugstr_w (lpName), dwFlags, pPidlOut);
    return E_FAIL;
}

static HRESULT WINAPI ISF_MyComputer_fnGetDefaultSearchGUID(IShellFolder2 *iface, GUID *guid)
{
    IMyComputerFolderImpl *This = impl_from_IShellFolder2(iface);
    TRACE("(%p)->(%p)\n", This, guid);
    return E_NOTIMPL;
}
static HRESULT WINAPI ISF_MyComputer_fnEnumSearches (
               IShellFolder2 * iface, IEnumExtraSearch ** ppenum)
{
    IMyComputerFolderImpl *This = impl_from_IShellFolder2(iface);
    FIXME ("(%p)\n", This);
    return E_NOTIMPL;
}

static HRESULT WINAPI ISF_MyComputer_fnGetDefaultColumn(IShellFolder2 *iface, DWORD reserved,
        ULONG *sort, ULONG *display)
{
    IMyComputerFolderImpl *This = impl_from_IShellFolder2(iface);

    TRACE("(%p)->(%#lx, %p, %p)\n", This, reserved, sort, display);

    return E_NOTIMPL;
}

static HRESULT WINAPI ISF_MyComputer_fnGetDefaultColumnState (
               IShellFolder2 * iface, UINT iColumn, DWORD * pcsFlags)
{
    IMyComputerFolderImpl *This = impl_from_IShellFolder2(iface);

    TRACE ("(%p)->(%d %p)\n", This, iColumn, pcsFlags);

    if (!pcsFlags || iColumn >= ARRAY_SIZE(mycomputer_header))
        return E_INVALIDARG;

    *pcsFlags = mycomputer_header[iColumn].pcsFlags;

    return S_OK;
}

static HRESULT WINAPI ISF_MyComputer_fnGetDetailsEx (IShellFolder2 * iface,
               LPCITEMIDLIST pidl, const SHCOLUMNID * pscid, VARIANT * pv)
{
    IMyComputerFolderImpl *This = impl_from_IShellFolder2(iface);
    FIXME ("(%p)\n", This);
    return E_NOTIMPL;
}

static HRESULT WINAPI ISF_MyComputer_fnGetDetailsOf (IShellFolder2 *iface,
               LPCITEMIDLIST pidl, UINT iColumn, SHELLDETAILS *psd)
{
    IMyComputerFolderImpl *This = impl_from_IShellFolder2(iface);
    WCHAR path[MAX_PATH];
    ULARGE_INTEGER bytes;
    HRESULT hr = S_OK;

    TRACE ("(%p)->(%p %i %p)\n", This, pidl, iColumn, psd);

    if (!psd || iColumn >= ARRAY_SIZE(mycomputer_header))
        return E_INVALIDARG;

    if (!pidl)
        return SHELL32_GetColumnDetails(mycomputer_header, iColumn, psd);

    psd->str.cStr[0] = 0;
    psd->str.uType = STRRET_CSTR;

    switch (iColumn)
    {
        case 1:        /* type */
            if (!_ILIsDrive (pidl))
                return shellfolder_get_file_details( iface, pidl, mycomputer_header, iColumn, psd );

            _ILSimpleGetTextW(pidl, path, MAX_PATH);
            psd->str.uType = STRRET_WSTR;
            psd->str.pOleStr = CoTaskMemAlloc(64 * sizeof(WCHAR));
            drive_type_name(path, psd->str.pOleStr, 64);
            break;
        case 2:        /* total size */
            if (!_ILIsDrive (pidl))
                break;

            _ILSimpleGetTextW(pidl, path, MAX_PATH);
            if (!GetDiskFreeSpaceExW(path, NULL, &bytes, NULL))
                break;

            psd->str.uType = STRRET_WSTR;
            psd->str.pOleStr = CoTaskMemAlloc((MAX_PATH + 1) * sizeof(WCHAR));
            StrFormatByteSizeW(bytes.QuadPart, psd->str.pOleStr, MAX_PATH);
            break;
        case 3:        /* free size */
            if (!_ILIsDrive (pidl))
                break;

            _ILSimpleGetTextW(pidl, path, MAX_PATH);
            if (!GetDiskFreeSpaceExW(path, &bytes, NULL, NULL))
                break;

            psd->str.uType = STRRET_WSTR;
            psd->str.pOleStr = CoTaskMemAlloc((MAX_PATH + 1) * sizeof(WCHAR));
            StrFormatByteSizeW(bytes.QuadPart, psd->str.pOleStr, MAX_PATH);
            break;
        default:
            return shellfolder_get_file_details( iface, pidl, mycomputer_header, iColumn, psd );
    }

    return hr;
}

static HRESULT WINAPI ISF_MyComputer_fnMapColumnToSCID (IShellFolder2 *iface, UINT column, SHCOLUMNID *scid)
{
    IMyComputerFolderImpl *This = impl_from_IShellFolder2(iface);

    TRACE("(%p)->(%u %p)\n", This, column, scid);

    if (column >= ARRAY_SIZE(mycomputer_header))
        return E_INVALIDARG;

    return shellfolder_map_column_to_scid(mycomputer_header, column, scid);
}

static const IShellFolder2Vtbl vt_ShellFolder2 =
{
    ISF_MyComputer_fnQueryInterface,
    ISF_MyComputer_fnAddRef,
    ISF_MyComputer_fnRelease,
    ISF_MyComputer_fnParseDisplayName,
    ISF_MyComputer_fnEnumObjects,
    ISF_MyComputer_fnBindToObject,
    ISF_MyComputer_fnBindToStorage,
    ISF_MyComputer_fnCompareIDs,
    ISF_MyComputer_fnCreateViewObject,
    ISF_MyComputer_fnGetAttributesOf,
    ISF_MyComputer_fnGetUIObjectOf,
    ISF_MyComputer_fnGetDisplayNameOf,
    ISF_MyComputer_fnSetNameOf,
    /* ShellFolder2 */
    ISF_MyComputer_fnGetDefaultSearchGUID,
    ISF_MyComputer_fnEnumSearches,
    ISF_MyComputer_fnGetDefaultColumn,
    ISF_MyComputer_fnGetDefaultColumnState,
    ISF_MyComputer_fnGetDetailsEx,
    ISF_MyComputer_fnGetDetailsOf,
    ISF_MyComputer_fnMapColumnToSCID
};

/************************************************************************
 *    IMCFldr_PersistFolder2_QueryInterface
 */
static HRESULT WINAPI IMCFldr_PersistFolder2_QueryInterface (
               IPersistFolder2 * iface, REFIID iid, LPVOID * ppvObj)
{
    IMyComputerFolderImpl *This = impl_from_IPersistFolder2(iface);
    TRACE ("(%p)\n", This);
    return IShellFolder2_QueryInterface (&This->IShellFolder2_iface, iid, ppvObj);
}

/************************************************************************
 *    IMCFldr_PersistFolder2_AddRef
 */
static ULONG WINAPI IMCFldr_PersistFolder2_AddRef (IPersistFolder2 * iface)
{
    IMyComputerFolderImpl *This = impl_from_IPersistFolder2(iface);
    TRACE ("(%p)->(count=%lu)\n", This, This->ref);
    return IShellFolder2_AddRef (&This->IShellFolder2_iface);
}

/************************************************************************
 *    ISFPersistFolder_Release
 */
static ULONG WINAPI IMCFldr_PersistFolder2_Release (IPersistFolder2 * iface)
{
    IMyComputerFolderImpl *This = impl_from_IPersistFolder2(iface);
    TRACE ("(%p)->(count=%lu)\n", This, This->ref);
    return IShellFolder2_Release (&This->IShellFolder2_iface);
}

/************************************************************************
 *    IMCFldr_PersistFolder2_GetClassID
 */
static HRESULT WINAPI IMCFldr_PersistFolder2_GetClassID (
               IPersistFolder2 * iface, CLSID * lpClassId)
{
    IMyComputerFolderImpl *This = impl_from_IPersistFolder2(iface);

    TRACE ("(%p)\n", This);

    if (!lpClassId)
    return E_POINTER;
    *lpClassId = CLSID_MyComputer;

    return S_OK;
}

/************************************************************************
 *    IMCFldr_PersistFolder2_Initialize
 *
 * NOTES: it makes no sense to change the pidl
 */
static HRESULT WINAPI IMCFldr_PersistFolder2_Initialize (
               IPersistFolder2 * iface, LPCITEMIDLIST pidl)
{
    IMyComputerFolderImpl *This = impl_from_IPersistFolder2(iface);
    TRACE ("(%p)->(%p)\n", This, pidl);
    return E_NOTIMPL;
}

/**************************************************************************
 *    IPersistFolder2_fnGetCurFolder
 */
static HRESULT WINAPI IMCFldr_PersistFolder2_GetCurFolder (
               IPersistFolder2 * iface, LPITEMIDLIST * pidl)
{
    IMyComputerFolderImpl *This = impl_from_IPersistFolder2(iface);

    TRACE ("(%p)->(%p)\n", This, pidl);

    if (!pidl)
        return E_POINTER;
    *pidl = ILClone (This->pidlRoot);
    return S_OK;
}

static const IPersistFolder2Vtbl vt_PersistFolder2 =
{
    IMCFldr_PersistFolder2_QueryInterface,
    IMCFldr_PersistFolder2_AddRef,
    IMCFldr_PersistFolder2_Release,
    IMCFldr_PersistFolder2_GetClassID,
    IMCFldr_PersistFolder2_Initialize,
    IMCFldr_PersistFolder2_GetCurFolder
};

/* ----------------------------------------------------------------------
 * Drive Properties (General page)
 * ---------------------------------------------------------------------- */

#define WM_APP_DRIVE_INFO (WM_APP + 101)

struct drive_info_job
{
    LONG ref;
    CRITICAL_SECTION cs;
    HWND hwnd;
    volatile LONG cancel;
    WCHAR root[MAX_PATH];
    BOOL got_vol;
    BOOL got_space;
    UINT drive_type;
    DWORD fs_flags;
    WCHAR label[MAX_PATH];
    WCHAR fs_name[64];
    WCHAR type_name[64];
    WCHAR caption[MAX_PATH];
    HICON icon;
    ULARGE_INTEGER free_bytes;
    ULARGE_INTEGER total_bytes;
};

struct drive_properties_info
{
    WCHAR root[MAX_PATH];
    WCHAR orig_label[MAX_PATH];
    BOOL has_space;
    BOOL can_rename;
    ULARGE_INTEGER used_bytes;
    ULARGE_INTEGER free_bytes;
    ULARGE_INTEGER total_bytes;
    HICON icon;
    struct drive_info_job *job;
};

static void drive_info_job_release(struct drive_info_job *job)
{
    if (!job) return;
    if (InterlockedDecrement(&job->ref) == 0)
    {
        if (job->icon) DestroyIcon(job->icon);
        DeleteCriticalSection(&job->cs);
        free(job);
    }
}

static void drive_info_job_cancel(struct drive_info_job *job)
{
    if (!job) return;
    EnterCriticalSection(&job->cs);
    job->hwnd = NULL;
    InterlockedExchange(&job->cancel, 1);
    LeaveCriticalSection(&job->cs);
    drive_info_job_release(job);
}

static DWORD WINAPI drive_info_worker(LPVOID param)
{
    struct drive_info_job *job = param;
    WCHAR label[MAX_PATH] = {0}, fs_name[64] = {0};
    WCHAR type_name[64] = {0}, caption[MAX_PATH] = {0};
    SHFILEINFOW shinfo;
    HICON icon = NULL;
    DWORD fs_flags = 0;
    ULARGE_INTEGER avail = {{0}}, total = {{0}}, free_b = {{0}};
    BOOL got_vol = FALSE, got_space = FALSE;
    UINT drive_type;
    HWND hwnd;

    drive_type = GetDriveTypeW(job->root);
    drive_type_name(job->root, type_name, ARRAY_SIZE(type_name));
    if (!InterlockedCompareExchange(&job->cancel, 0, 0))
    {
        HRESULT com_hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
        if (SHGetFileInfoW(job->root, 0, &shinfo, sizeof(shinfo), SHGFI_ICON | SHGFI_LARGEICON))
            icon = shinfo.hIcon;
        if (!InterlockedCompareExchange(&job->cancel, 0, 0) &&
            SHGetFileInfoW(job->root, 0, &shinfo, sizeof(shinfo), SHGFI_DISPLAYNAME) && shinfo.szDisplayName[0])
            lstrcpynW(caption, shinfo.szDisplayName, ARRAY_SIZE(caption));
        if (SUCCEEDED(com_hr)) CoUninitialize();
    }
    if (!InterlockedCompareExchange(&job->cancel, 0, 0))
    {
        got_vol = GetVolumeInformationW(job->root, label, ARRAY_SIZE(label),
                                        NULL, NULL, &fs_flags, fs_name, ARRAY_SIZE(fs_name));
    }
    if (!InterlockedCompareExchange(&job->cancel, 0, 0))
    {
        got_space = GetDiskFreeSpaceExW(job->root, &avail, &total, &free_b);
        if (got_space && free_b.QuadPart == 0 && avail.QuadPart > 0)
            free_b = avail;
    }

    EnterCriticalSection(&job->cs);
    job->drive_type = drive_type;
    job->got_vol = got_vol;
    job->got_space = got_space;
    job->fs_flags = fs_flags;
    lstrcpynW(job->label, label, ARRAY_SIZE(job->label));
    lstrcpynW(job->fs_name, fs_name, ARRAY_SIZE(job->fs_name));
    lstrcpynW(job->type_name, type_name, ARRAY_SIZE(job->type_name));
    lstrcpynW(job->caption, caption, ARRAY_SIZE(job->caption));
    if (job->icon) DestroyIcon(job->icon);
    job->icon = icon;
    job->free_bytes = free_b;
    job->total_bytes = total;
    hwnd = (!InterlockedCompareExchange(&job->cancel, 0, 0)) ? job->hwnd : NULL;
    if (hwnd)
        PostMessageW(hwnd, WM_APP_DRIVE_INFO, 0, (LPARAM)job);
    LeaveCriticalSection(&job->cs);

    drive_info_job_release(job);
    return 0;
}

static void format_drive_bytes(ULONGLONG bytes, WCHAR *out, UINT len)
{
    WCHAR num[64];

    SHELL32_FormatNumber(bytes, num, ARRAY_SIZE(num));
    swprintf(out, len, bytes == 1 ? L"%s byte" : L"%s bytes", num);
}

static void draw_drive_swatch(HDC hdc, const RECT *rc, COLORREF color)
{
    HBRUSH br = CreateSolidBrush(color);
    HPEN pen = CreatePen(PS_SOLID, 1, RGB(64, 64, 64));
    HGDIOBJ old_br = SelectObject(hdc, br);
    HGDIOBJ old_pen = SelectObject(hdc, pen);

    Rectangle(hdc, rc->left, rc->top, rc->right, rc->bottom);
    SelectObject(hdc, old_pen);
    SelectObject(hdc, old_br);
    DeleteObject(pen);
    DeleteObject(br);
}

static void draw_drive_pie(HDC hdc, const RECT *rc, const struct drive_properties_info *props)
{
    const double pi = 3.14159265358979323846;
    const COLORREF used_top = RGB(0, 0, 255);
    const COLORREF used_side = RGB(0, 0, 128);
    const COLORREF free_top = RGB(255, 0, 255);
    const COLORREF free_side = RGB(128, 0, 128);
    const COLORREF none_top = RGB(192, 192, 192);
    const COLORREF none_side = RGB(128, 128, 128);
    int dpi = GetDeviceCaps(hdc, LOGPIXELSX);
    int depth = MulDiv(11, dpi > 0 ? dpi : 96, 96);
    RECT top;
    int cx, cy, rx, ry, x1, y1, x2, y2, y;
    double frac = 0.0, angle;
    BOOL has_data = props->has_space && props->total_bytes.QuadPart > 0;
    HBRUSH bg_br, br_used_top, br_used_side, br_free_top, br_free_side;
    HPEN border_pen, null_pen;
    HGDIOBJ old_br, old_pen;

    bg_br = GetSysColorBrush(COLOR_3DFACE);
    FillRect(hdc, rc, bg_br);

    top.left = rc->left + 2;
    top.top = rc->top + 2;
    top.right = rc->right - 2;
    top.bottom = rc->bottom - 2 - depth;
    if (top.right - top.left < 10 || top.bottom - top.top < 10) return;

    cx = (top.left + top.right) / 2;
    cy = (top.top + top.bottom) / 2;
    rx = (top.right - top.left) / 2;
    ry = (top.bottom - top.top) / 2;

    if (has_data)
        frac = (double)props->used_bytes.QuadPart / (double)props->total_bytes.QuadPart;
    if (frac < 0.0) frac = 0.0;
    if (frac > 1.0) frac = 1.0;

    /* Start at 9 o'clock sweeping counter-clockwise through the front (blue used on left/front). */
    angle = pi + frac * 2.0 * pi;
    x1 = top.left;
    y1 = cy;
    x2 = cx + (int)(rx * cos(angle) + (cos(angle) >= 0 ? 0.5 : -0.5));
    y2 = cy - (int)(ry * sin(angle) + (sin(angle) >= 0 ? 0.5 : -0.5));

    border_pen = CreatePen(PS_SOLID, 1, RGB(64, 64, 64));
    null_pen = GetStockObject(NULL_PEN);
    br_used_top = CreateSolidBrush(has_data ? used_top : none_top);
    br_used_side = CreateSolidBrush(has_data ? used_side : none_side);
    br_free_top = CreateSolidBrush(has_data ? free_top : none_top);
    br_free_side = CreateSolidBrush(has_data ? free_side : none_side);

    old_pen = SelectObject(hdc, null_pen);
    old_br = SelectObject(hdc, br_free_side);

    for (y = depth; y >= 1; y--)
    {
        RECT s = top;
        s.top += y;
        s.bottom += y;
        if (!has_data || frac <= 0.0)
        {
            SelectObject(hdc, br_free_side);
            Ellipse(hdc, s.left, s.top, s.right, s.bottom);
        }
        else if (frac >= 1.0)
        {
            SelectObject(hdc, br_used_side);
            Ellipse(hdc, s.left, s.top, s.right, s.bottom);
        }
        else
        {
            SelectObject(hdc, br_free_side);
            Pie(hdc, s.left, s.top, s.right, s.bottom, x2, y2 + y, x1, y1 + y);
            SelectObject(hdc, br_used_side);
            Pie(hdc, s.left, s.top, s.right, s.bottom, x1, y1 + y, x2, y2 + y);
        }
    }

    /* Outer vertical silhouette lines and bottom rim. */
    SelectObject(hdc, border_pen);
    MoveToEx(hdc, top.left, cy, NULL);
    LineTo(hdc, top.left, cy + depth);
    MoveToEx(hdc, top.right - 1, cy, NULL);
    LineTo(hdc, top.right - 1, cy + depth);
    Arc(hdc, top.left, top.top + depth, top.right, top.bottom + depth,
        top.left, cy + depth, top.right, cy + depth);

    /* Top face. */
    if (!has_data || frac <= 0.0)
    {
        SelectObject(hdc, br_free_top);
        Ellipse(hdc, top.left, top.top, top.right, top.bottom);
    }
    else if (frac >= 1.0)
    {
        SelectObject(hdc, br_used_top);
        Ellipse(hdc, top.left, top.top, top.right, top.bottom);
    }
    else
    {
        SelectObject(hdc, br_free_top);
        Pie(hdc, top.left, top.top, top.right, top.bottom, x2, y2, x1, y1);
        SelectObject(hdc, br_used_top);
        Pie(hdc, top.left, top.top, top.right, top.bottom, x1, y1, x2, y2);
    }

    SelectObject(hdc, old_br);
    SelectObject(hdc, old_pen);
    DeleteObject(br_free_side);
    DeleteObject(br_free_top);
    DeleteObject(br_used_side);
    DeleteObject(br_used_top);
    DeleteObject(border_pen);
}

static void apply_drive_info(HWND dlg, struct drive_properties_info *props, struct drive_info_job *job)
{
    WCHAR type_name[64], caption[MAX_PATH], buf[128], short_buf[64];
    HICON icon = NULL;
    BOOL got_vol, got_space, can_rename = FALSE;
    UINT drive_type;
    DWORD fs_flags;
    WCHAR label[MAX_PATH], fs_name[64];
    ULARGE_INTEGER free_b, total_b, used_b;

    EnterCriticalSection(&job->cs);
    drive_type = job->drive_type;
    got_vol = job->got_vol;
    got_space = job->got_space;
    fs_flags = job->fs_flags;
    lstrcpynW(label, job->label, ARRAY_SIZE(label));
    lstrcpynW(fs_name, job->fs_name, ARRAY_SIZE(fs_name));
    lstrcpynW(type_name, job->type_name, ARRAY_SIZE(type_name));
    lstrcpynW(caption, job->caption, ARRAY_SIZE(caption));
    icon = job->icon;
    job->icon = NULL;
    free_b = job->free_bytes;
    total_b = job->total_bytes;
    LeaveCriticalSection(&job->cs);

    if (icon)
    {
        SendDlgItemMessageW(dlg, IDC_DPROP_ICON, STM_SETICON, (WPARAM)icon, 0);
        if (props->icon) DestroyIcon(props->icon);
        props->icon = icon;
    }
    if (caption[0])
        SendMessageW(GetParent(dlg), PSM_SETTITLEW, PSH_PROPTITLE, (LPARAM)caption);
    SetDlgItemTextW(dlg, IDC_DPROP_TYPE, type_name);

    if (got_vol)
    {
        SetDlgItemTextW(dlg, IDC_DPROP_LABEL, label);
        lstrcpynW(props->orig_label, label, ARRAY_SIZE(props->orig_label));
        SetDlgItemTextW(dlg, IDC_DPROP_FS, fs_name[0] ? fs_name : L"Unknown");
        can_rename = !(fs_flags & FILE_READ_ONLY_VOLUME) &&
                     (drive_type == DRIVE_FIXED || drive_type == DRIVE_REMOVABLE || drive_type == DRIVE_RAMDISK) &&
                     !wcsicmp(fs_name, L"NTFS");
    }
    else
    {
        SetDlgItemTextW(dlg, IDC_DPROP_LABEL, L"");
        props->orig_label[0] = 0;
        SetDlgItemTextW(dlg, IDC_DPROP_FS, L"Unknown");
    }

    props->can_rename = can_rename;
    EnableWindow(GetDlgItem(dlg, IDC_DPROP_LABEL), can_rename);

    if (got_space && total_b.QuadPart > 0)
    {
        if (free_b.QuadPart > total_b.QuadPart) free_b.QuadPart = total_b.QuadPart;
        used_b.QuadPart = total_b.QuadPart - free_b.QuadPart;
        props->has_space = TRUE;
        props->used_bytes = used_b;
        props->free_bytes = free_b;
        props->total_bytes = total_b;

        format_drive_bytes(used_b.QuadPart, buf, ARRAY_SIZE(buf));
        StrFormatByteSizeW(used_b.QuadPart, short_buf, ARRAY_SIZE(short_buf));
        SetDlgItemTextW(dlg, IDC_DPROP_USED_BYTES, buf);
        SetDlgItemTextW(dlg, IDC_DPROP_USED_SHORT, short_buf);

        format_drive_bytes(free_b.QuadPart, buf, ARRAY_SIZE(buf));
        StrFormatByteSizeW(free_b.QuadPart, short_buf, ARRAY_SIZE(short_buf));
        SetDlgItemTextW(dlg, IDC_DPROP_FREE_BYTES, buf);
        SetDlgItemTextW(dlg, IDC_DPROP_FREE_SHORT, short_buf);

        format_drive_bytes(total_b.QuadPart, buf, ARRAY_SIZE(buf));
        StrFormatByteSizeW(total_b.QuadPart, short_buf, ARRAY_SIZE(short_buf));
        SetDlgItemTextW(dlg, IDC_DPROP_TOTAL_BYTES, buf);
        SetDlgItemTextW(dlg, IDC_DPROP_TOTAL_SHORT, short_buf);
    }
    else
    {
        props->has_space = FALSE;
        props->used_bytes.QuadPart = 0;
        props->free_bytes.QuadPart = 0;
        props->total_bytes.QuadPart = 0;

        format_drive_bytes(0, buf, ARRAY_SIZE(buf));
        StrFormatByteSizeW(0, short_buf, ARRAY_SIZE(short_buf));
        SetDlgItemTextW(dlg, IDC_DPROP_USED_BYTES, buf);
        SetDlgItemTextW(dlg, IDC_DPROP_USED_SHORT, short_buf);
        SetDlgItemTextW(dlg, IDC_DPROP_FREE_BYTES, buf);
        SetDlgItemTextW(dlg, IDC_DPROP_FREE_SHORT, short_buf);
        SetDlgItemTextW(dlg, IDC_DPROP_TOTAL_BYTES, buf);
        SetDlgItemTextW(dlg, IDC_DPROP_TOTAL_SHORT, short_buf);
    }

    InvalidateRect(GetDlgItem(dlg, IDC_DPROP_PIE), NULL, TRUE);
}

static INT_PTR CALLBACK drive_properties_proc(HWND dlg, UINT msg, WPARAM wparam, LPARAM lparam)
{
    struct drive_properties_info *props = (struct drive_properties_info *)GetWindowLongPtrW(dlg, DWLP_USER);

    switch (msg)
    {
    case WM_INITDIALOG:
    {
        LPPROPSHEETPAGEW page = (LPPROPSHEETPAGEW)lparam;
        WCHAR letter_buf[32];
        struct drive_info_job *job;
        HANDLE thread;

        props = (struct drive_properties_info *)page->lParam;
        SetWindowLongPtrW(dlg, DWLP_USER, (LONG_PTR)props);

        SetDlgItemTextW(dlg, IDC_DPROP_TYPE, L"");
        SetDlgItemTextW(dlg, IDC_DPROP_FS, L"");
        swprintf(letter_buf, ARRAY_SIZE(letter_buf), L"Drive %c", towupper(props->root[0]));
        SetDlgItemTextW(dlg, IDC_DPROP_LETTER, letter_buf);

        SendDlgItemMessageW(dlg, IDC_DPROP_LABEL, EM_LIMITTEXT, 32, 0);
        EnableWindow(GetDlgItem(dlg, IDC_DPROP_LABEL), FALSE);
        EnableWindow(GetDlgItem(dlg, IDC_DPROP_CLEANUP), FALSE);
        EnableWindow(GetDlgItem(dlg, IDC_DPROP_COMPRESS), FALSE);
        EnableWindow(GetDlgItem(dlg, IDC_DPROP_INDEX), FALSE);

        job = calloc(1, sizeof(*job));
        if (job)
        {
            job->ref = 2;
            InitializeCriticalSection(&job->cs);
            job->hwnd = dlg;
            lstrcpynW(job->root, props->root, ARRAY_SIZE(job->root));
            thread = CreateThread(NULL, 0, drive_info_worker, job, 0, NULL);
            if (thread)
            {
                CloseHandle(thread);
                props->job = job;
            }
            else
            {
                job->ref = 1;
                drive_info_job_release(job);
            }
        }
        return TRUE;
    }

    case WM_APP_DRIVE_INFO:
        if (props && props->job && lparam == (LPARAM)props->job)
            apply_drive_info(dlg, props, props->job);
        return TRUE;

    case WM_DRAWITEM:
    {
        DRAWITEMSTRUCT *dis = (DRAWITEMSTRUCT *)lparam;
        if (!props) return FALSE;
        if (dis->CtlID == IDC_DPROP_USED_SWATCH)
        {
            draw_drive_swatch(dis->hDC, &dis->rcItem, RGB(0, 0, 255));
            return TRUE;
        }
        if (dis->CtlID == IDC_DPROP_FREE_SWATCH)
        {
            draw_drive_swatch(dis->hDC, &dis->rcItem, RGB(255, 0, 255));
            return TRUE;
        }
        if (dis->CtlID == IDC_DPROP_PIE)
        {
            draw_drive_pie(dis->hDC, &dis->rcItem, props);
            return TRUE;
        }
        break;
    }

    case WM_COMMAND:
        if (LOWORD(wparam) == IDC_DPROP_LABEL && HIWORD(wparam) == EN_CHANGE && props && props->can_rename)
            SendMessageW(GetParent(dlg), PSM_CHANGED, (WPARAM)dlg, 0);
        break;

    case WM_NOTIFY:
    {
        LPPSHNOTIFY notify = (LPPSHNOTIFY)lparam;
        if (notify->hdr.code == PSN_APPLY && props && props->can_rename)
        {
            WCHAR new_label[MAX_PATH];
            GetDlgItemTextW(dlg, IDC_DPROP_LABEL, new_label, ARRAY_SIZE(new_label));
            if (wcscmp(new_label, props->orig_label))
            {
                if (SetVolumeLabelW(props->root, new_label))
                {
                    lstrcpynW(props->orig_label, new_label, ARRAY_SIZE(props->orig_label));
                    SHChangeNotify(SHCNE_RENAMEFOLDER, SHCNF_PATHW, props->root, props->root);
                }
                else
                {
                    DWORD err = GetLastError();
                    WCHAR msg[512], title[64];
                    WARN("SetVolumeLabelW(%s, %s) failed: %lu\n",
                         debugstr_w(props->root), debugstr_w(new_label), err);
                    if (!FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                                        NULL, err, 0, msg, ARRAY_SIZE(msg), NULL))
                        swprintf(msg, ARRAY_SIZE(msg), L"Could not rename the drive (error %lu).", err);
                    swprintf(title, ARRAY_SIZE(title), L"Error Renaming Drive");
                    MessageBoxW(dlg, msg, title, MB_OK | MB_ICONERROR);
                    SetWindowLongPtrW(dlg, DWLP_MSGRESULT, PSNRET_INVALID);
                    return TRUE;
                }
            }
            return TRUE;
        }
        break;
    }

    case WM_DESTROY:
        if (props && props->job)
        {
            drive_info_job_cancel(props->job);
            props->job = NULL;
        }
        break;
    }
    return FALSE;
}

static UINT CALLBACK drive_properties_callback(HWND hwnd, UINT msg, LPPROPSHEETPAGEW page)
{
    struct drive_properties_info *props = (struct drive_properties_info *)page->lParam;

    if (msg == PSPCB_RELEASE)
    {
        if (props->job)
        {
            drive_info_job_cancel(props->job);
            props->job = NULL;
        }
        if (props->icon) DestroyIcon(props->icon);
        free(props);
    }
    return 1;
}

void init_drive_properties_pages(const WCHAR *root, LPFNADDPROPSHEETPAGE lpfnAddPage, LPARAM lParam)
{
    struct drive_properties_info *props;
    PROPSHEETPAGEW psp = {0};
    HPROPSHEETPAGE page;

    if (!root || !root[0]) return;
    props = calloc(1, sizeof(*props));
    if (!props) return;
    lstrcpynW(props->root, root, ARRAY_SIZE(props->root));
    PathAddBackslashW(props->root);

    psp.dwSize = sizeof(psp);
    psp.dwFlags = PSP_DEFAULT | PSP_USECALLBACK;
    psp.hInstance = shell32_hInstance;
    psp.pszTemplate = MAKEINTRESOURCEW(IDD_DRIVE_PROPERTIES);
    psp.pfnDlgProc = drive_properties_proc;
    psp.pfnCallback = drive_properties_callback;
    psp.lParam = (LPARAM)props;

    page = CreatePropertySheetPageW(&psp);
    if (page)
        lpfnAddPage(page, lParam);
    else
        free(props);
}

static BOOL CALLBACK add_prop_page_cb(HPROPSHEETPAGE hpage, LPARAM lparam)
{
    LPPROPSHEETHEADERW psh = (LPPROPSHEETHEADERW)lparam;
    psh->phpage[psh->nPages++] = hpage;
    return TRUE;
}

void show_drive_properties(HWND hwnd, const WCHAR *root)
{
    WCHAR caption[MAX_PATH];
    HPROPSHEETPAGE pages[1];
    PROPSHEETHEADERW psh = {0};

    lstrcpynW(caption, root, ARRAY_SIZE(caption));
    psh.dwSize = sizeof(psh);
    psh.dwFlags = PSH_PROPTITLE;
    psh.hwndParent = hwnd;
    psh.pszCaption = caption;
    psh.phpage = pages;
    init_drive_properties_pages(root, add_prop_page_cb, (LPARAM)&psh);
    if (psh.nPages)
        PropertySheetW(&psh);
}

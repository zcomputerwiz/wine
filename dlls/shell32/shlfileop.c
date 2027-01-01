/*
 * SHFileOperation
 *
 * Copyright 2000 Juergen Schmied
 * Copyright 2002 Andriy Palamarchuk
 * Copyright 2004 Dietrich Teickner (from Odin)
 * Copyright 2004 Rolf Kalbermatter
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
#include <stdio.h>
#include <string.h>
#include <ctype.h>
#include <assert.h>

#include "windef.h"
#include "winbase.h"
#include "winreg.h"
#include "shellapi.h"
#include "wingdi.h"
#include "winuser.h"
#include "winternl.h"
#include "commctrl.h"
#include "shlobj.h"
#include "shldisp.h"
#include "shresdef.h"
#define NO_SHLWAPI_STREAM
#include "shlwapi.h"
#include "shell32_main.h"
#include "shfldr.h"
#include "sherrors.h"
#include "wine/debug.h"
#include "wine/list.h"

WINE_DEFAULT_DEBUG_CHANNEL(shell);

#define IsAttrib(x, y)  ((INVALID_FILE_ATTRIBUTES != (x)) && ((x) & (y)))
#define IsAttribFile(x) (!((x) & FILE_ATTRIBUTE_DIRECTORY))
#define IsAttribDir(x)  IsAttrib(x, FILE_ATTRIBUTE_DIRECTORY)
#define IsDotDir(x)     ((x[0] == '.') && ((x[1] == 0) || ((x[1] == '.') && (x[2] == 0))))

#define FO_MASK         0xF

#define DE_SAMEFILE        0x71
#define DE_MANYSRC1DEST    0x72
#define DE_DIFFDIR         0x73
#define DE_ROOTDIR         0x74
#define DE_OPCANCELLED     0x75
#define DE_DESTSUBTREE     0x76
#define DE_ACCESSDENIEDSRC 0x78
#define DE_PATHTOODEEP     0x79
#define DE_MANYDEST        0x7A
#define DE_INVALIDFILES    0x7C
#define DE_DESTSAMETREE    0x7D
#define DE_FLDDESTISFILE   0x7E
#define DE_FILEDESTISFLD   0x80

static DWORD SHNotifyCreateDirectoryA(LPCSTR path, LPSECURITY_ATTRIBUTES sec);
static DWORD SHNotifyCreateDirectoryW(LPCWSTR path, LPSECURITY_ATTRIBUTES sec);
static DWORD SHNotifyRemoveDirectoryA(LPCSTR path);
static DWORD SHNotifyRemoveDirectoryW(LPCWSTR path);
static DWORD SHNotifyDeleteFileA(LPCSTR path);
static DWORD SHFindAttrW(LPCWSTR pName, BOOL fileOnly);

typedef struct
{
    SHFILEOPSTRUCTW *req;
    DWORD dwYesToAllMask;
    BOOL bManyItems;
    int nested;   /* inside a folder that is copied or moved: its items are not recorded for undo */
    struct undo_op undo;
    BOOL bCancelled;
    WCHAR failed[MAX_PATH];      /* the item the operation stopped at */
    WCHAR failed_dir[MAX_PATH];  /* the folder it was to go to */
    DWORD failed_index;          /* in the list of sources */
    /* the progress window (update_progress) */
    const struct file_list *from;
    IProgressDialog *progress;
    BOOL no_progress;            /* there is none to be had */
    BOOL owner_disabled;
    DWORD start, last_update;    /* ticks */
    ULONGLONG total, done;       /* bytes, or files when they are deleted */
    ULONGLONG file_done;         /* of the file that is being copied, not in done yet */
    ULONGLONG shown_from;        /* done when the window came: its time is reckoned from there */
    ULONGLONG flushed;           /* done when the target drive was written out last */
    WCHAR item[MAX_PATH], item_dir[MAX_PATH], target_dir[MAX_PATH];
    UINT notified;               /* files that were announced one by one (notify_file) */
    WCHAR changed[2][MAX_PATH];  /* the folders in work since: of the files, and where they go */
} FILE_OPERATION;

/* A folder with changes that were not announced: it is, when the operation gets to another one or ends (NULL). */
static void notify_folder(FILE_OPERATION *op, int which, const WCHAR *file)
{
    WCHAR dir[MAX_PATH] = L"";

    if (file)
    {
        lstrcpynW(dir, file, ARRAY_SIZE(dir));
        PathRemoveFileSpecW(dir);
        if (!wcsicmp(dir, op->changed[which])) return;
    }
    if (op->changed[which][0]) SHChangeNotify(SHCNE_UPDATEDIR, SHCNF_PATHW, op->changed[which], NULL);
    wcscpy(op->changed[which], dir);
}

/* A file has come, gone or moved. The first ones are announced each, then their folders: a view would do more work for them than
 * the operation. */
static void notify_file(FILE_OPERATION *op, LONG event, const WCHAR *path, const WCHAR *target)
{
    if (!op || op->notified < 10)
    {
        SHChangeNotify(event, SHCNF_PATHW, path, target);
        if (op) op->notified++;
        return;
    }
    notify_folder(op, 0, path);
    if (target) notify_folder(op, 1, target);
}

static BOOL update_progress(FILE_OPERATION *op);
static DWORD SHNotifyDeleteFileW(FILE_OPERATION *op, LPCWSTR path);
static DWORD SHNotifyMoveFileW(FILE_OPERATION *op, LPCWSTR src, LPCWSTR dest);
static DWORD SHNotifyCopyFileW(FILE_OPERATION *op, LPCWSTR src, LPCWSTR dest);

/* the item that is worked on now. FALSE: the user has cancelled */
static BOOL set_progress_item(FILE_OPERATION *op, const WCHAR *path, const WCHAR *target_dir)
{
    lstrcpynW(op->item, PathFindFileNameW(path), ARRAY_SIZE(op->item));
    lstrcpynW(op->item_dir, path, ARRAY_SIZE(op->item_dir));
    PathRemoveFileSpecW(op->item_dir);
    lstrcpynW(op->target_dir, target_dir ? target_dir : L"", ARRAY_SIZE(op->target_dir));
    return update_progress(op);
}

/* Confirm dialogs with an optional "Yes To All" as used in file operations confirmations
 */
struct confirm_msg_info
{
    LPWSTR lpszText;
    LPWSTR lpszCaption;
    HICON hIcon;
    BOOL bYesToAll;
};

/* as some buttons may be hidden and the dialog height may change we may need
 * to move the controls */
static void confirm_msg_move_button(HWND hDlg, INT iId, INT *xPos, INT yOffset, BOOL bShow)
{
    HWND hButton = GetDlgItem(hDlg, iId);
    RECT r;

    if (bShow) {
        int width;

        GetWindowRect(hButton, &r);
        MapWindowPoints( 0, hDlg, (POINT *)&r, 2 );
        width = r.right - r.left;
        SetWindowPos(hButton, 0, *xPos - width, r.top - yOffset, 0, 0,
                     SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW );
        *xPos -= width + 5;
    }
    else
        ShowWindow(hButton, SW_HIDE);
}

/* Note: we paint the text manually and don't use the static control to make
 * sure the text has the same height as the one computed in WM_INITDIALOG
 */
static INT_PTR ConfirmMsgBox_Paint(HWND hDlg)
{
    PAINTSTRUCT ps;
    HFONT hOldFont;
    RECT r;
    HDC hdc;

    BeginPaint(hDlg, &ps);
    hdc = ps.hdc;
    SetBkMode(hdc, TRANSPARENT);

    GetClientRect(GetDlgItem(hDlg, IDD_MESSAGE), &r);
    /* this will remap the rect to dialog coords */
    MapWindowPoints(GetDlgItem(hDlg, IDD_MESSAGE), hDlg, (LPPOINT)&r, 2);
    hOldFont = SelectObject(hdc, (HFONT)SendDlgItemMessageW(hDlg, IDD_MESSAGE, WM_GETFONT, 0, 0));
    DrawTextW(hdc, GetPropW(hDlg, L"WINE_CONFIRM"), -1, &r, DT_NOPREFIX | DT_PATH_ELLIPSIS | DT_WORDBREAK);
    SelectObject(hdc, hOldFont);
    EndPaint(hDlg, &ps);
    return TRUE;
}

static INT_PTR ConfirmMsgBox_Init(HWND hDlg, LPARAM lParam)
{
    struct confirm_msg_info *info = (struct confirm_msg_info *)lParam;
    INT xPos, yOffset;
    int width, height;
    HFONT hOldFont;
    HDC hdc;
    RECT r;

    SetWindowTextW(hDlg, info->lpszCaption);
    ShowWindow(GetDlgItem(hDlg, IDD_MESSAGE), SW_HIDE);
    SetPropW(hDlg, L"WINE_CONFIRM", info->lpszText);
    SendDlgItemMessageW(hDlg, IDD_ICON, STM_SETICON, (WPARAM)info->hIcon, 0);

    /* compute the text height and resize the dialog */
    GetClientRect(GetDlgItem(hDlg, IDD_MESSAGE), &r);
    hdc = GetDC(hDlg);
    yOffset = r.bottom;
    hOldFont = SelectObject(hdc, (HFONT)SendDlgItemMessageW(hDlg, IDD_MESSAGE, WM_GETFONT, 0, 0));
    DrawTextW(hdc, info->lpszText, -1, &r, DT_NOPREFIX | DT_PATH_ELLIPSIS | DT_WORDBREAK | DT_CALCRECT);
    SelectObject(hdc, hOldFont);
    yOffset -= r.bottom;
    yOffset = min(yOffset, 35);  /* don't make the dialog too small */
    ReleaseDC(hDlg, hdc);

    GetClientRect(hDlg, &r);
    xPos = r.right - 7;
    GetWindowRect(hDlg, &r);
    width = r.right - r.left;
    height = r.bottom - r.top - yOffset;
    MoveWindow(hDlg, (GetSystemMetrics(SM_CXSCREEN) - width)/2,
        (GetSystemMetrics(SM_CYSCREEN) - height)/2, width, height, FALSE);

    confirm_msg_move_button(hDlg, IDCANCEL,     &xPos, yOffset, info->bYesToAll);
    confirm_msg_move_button(hDlg, IDNO,         &xPos, yOffset, TRUE);
    confirm_msg_move_button(hDlg, IDD_YESTOALL, &xPos, yOffset, info->bYesToAll);
    confirm_msg_move_button(hDlg, IDYES,        &xPos, yOffset, TRUE);
    return TRUE;
}

static INT_PTR CALLBACK ConfirmMsgBoxProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg)
    {
        case WM_INITDIALOG:
            return ConfirmMsgBox_Init(hDlg, lParam);
        case WM_PAINT:
            return ConfirmMsgBox_Paint(hDlg);
        case WM_COMMAND:
            EndDialog(hDlg, wParam);
            break;
        case WM_CLOSE:
            EndDialog(hDlg, IDCANCEL);
            break;
    }
    return FALSE;
}

/* The window of an operation in the background may be closed before it asks something. */
static HWND dialog_owner(HWND hwnd)
{
    return IsWindow(hwnd) ? hwnd : NULL;
}

static int SHELL_ConfirmMsgBox(HWND hWnd, LPWSTR lpszText, LPWSTR lpszCaption, HICON hIcon, BOOL bYesToAll)
{
    struct confirm_msg_info info;

    info.lpszText = lpszText;
    info.lpszCaption = lpszCaption;
    info.hIcon = hIcon;
    info.bYesToAll = bYesToAll;
    return DialogBoxParamW(shell32_hInstance, L"SHELL_YESTOALL_MSGBOX", dialog_owner(hWnd), ConfirmMsgBoxProc, (LPARAM)&info);
}

/* confirmation dialogs content */
typedef struct
{
        HINSTANCE hIconInstance;
        UINT icon_resource_id;
	UINT caption_resource_id, text_resource_id;
} SHELL_ConfirmIDstruc;

static BOOL SHELL_ConfirmIDs(int nKindOfDialog, SHELL_ConfirmIDstruc *ids)
{
        ids->hIconInstance = shell32_hInstance;
	switch (nKindOfDialog) {
	  case ASK_DELETE_FILE:
            ids->icon_resource_id = IDI_SHELL_CONFIRM_DELETE;
	    ids->caption_resource_id  = IDS_DELETEITEM_CAPTION;
	    ids->text_resource_id  = IDS_DELETEITEM_TEXT;
	    return TRUE;
	  case ASK_DELETE_FOLDER:
            ids->icon_resource_id = IDI_SHELL_CONFIRM_DELETE;
	    ids->caption_resource_id  = IDS_DELETEFOLDER_CAPTION;
	    ids->text_resource_id  = IDS_DELETEITEM_TEXT;
	    return TRUE;
	  case ASK_DELETE_MULTIPLE_ITEM:
            ids->icon_resource_id = IDI_SHELL_CONFIRM_DELETE;
	    ids->caption_resource_id  = IDS_DELETEMULTIPLE_CAPTION;
	    ids->text_resource_id  = IDS_DELETEMULTIPLE_TEXT;
	    return TRUE;
          case ASK_TRASH_FILE:
            ids->icon_resource_id = IDI_SHELL_TRASH_FILE;
            ids->caption_resource_id = IDS_DELETEITEM_CAPTION;
            ids->text_resource_id = IDS_TRASHITEM_TEXT;
            return TRUE;
          case ASK_TRASH_FOLDER:
            ids->icon_resource_id = IDI_SHELL_TRASH_FILE;
            ids->caption_resource_id = IDS_DELETEFOLDER_CAPTION;
            ids->text_resource_id = IDS_TRASHFOLDER_TEXT;
            return TRUE;
          case ASK_TRASH_MULTIPLE_ITEM:
            ids->icon_resource_id = IDI_SHELL_TRASH_FILE;
            ids->caption_resource_id = IDS_DELETEMULTIPLE_CAPTION;
            ids->text_resource_id = IDS_TRASHMULTIPLE_TEXT;
            return TRUE;
          case ASK_CANT_TRASH_ITEM:
            ids->icon_resource_id = IDI_SHELL_CONFIRM_DELETE;
            ids->caption_resource_id  = IDS_DELETEITEM_CAPTION;
            ids->text_resource_id  = IDS_CANTTRASH_TEXT;
            return TRUE;
	  case ASK_DELETE_SELECTED:
            ids->icon_resource_id = IDI_SHELL_CONFIRM_DELETE;
            ids->caption_resource_id  = IDS_DELETEITEM_CAPTION;
            ids->text_resource_id  = IDS_DELETESELECTED_TEXT;
            return TRUE;
	  case ASK_OVERWRITE_FILE:
            ids->hIconInstance = NULL;
            ids->icon_resource_id = IDI_WARNING;
	    ids->caption_resource_id  = IDS_OVERWRITEFILE_CAPTION;
	    ids->text_resource_id  = IDS_OVERWRITEFILE_TEXT;
            return TRUE;
	  case ASK_OVERWRITE_FOLDER:
            ids->hIconInstance = NULL;
            ids->icon_resource_id = IDI_WARNING;
            ids->caption_resource_id  = IDS_OVERWRITEFILE_CAPTION;
            ids->text_resource_id  = IDS_OVERWRITEFOLDER_TEXT;
            return TRUE;
	  default:
	    FIXME(" Unhandled nKindOfDialog %d stub\n", nKindOfDialog);
	}
	return FALSE;
}

static BOOL SHELL_ConfirmDialogW(HWND hWnd, int nKindOfDialog, LPCWSTR szDir, FILE_OPERATION *op)
{
	WCHAR szCaption[255], szText[255], szBuffer[MAX_PATH + 256];
	SHELL_ConfirmIDstruc ids;
	DWORD_PTR args[1];
	HICON hIcon;
	int ret;

        assert(nKindOfDialog >= 0 && nKindOfDialog < 32);
        if (op && (op->dwYesToAllMask & (1 << nKindOfDialog)))
            return TRUE;

        if (!SHELL_ConfirmIDs(nKindOfDialog, &ids)) return FALSE;

        LoadStringW(shell32_hInstance, ids.caption_resource_id, szCaption, ARRAY_SIZE(szCaption));
        LoadStringW(shell32_hInstance, ids.text_resource_id, szText, ARRAY_SIZE(szText));

        args[0] = (DWORD_PTR)szDir;
        /* Windows names the item to delete as the shell shows it, without its folder */
        if (nKindOfDialog == ASK_DELETE_FILE || nKindOfDialog == ASK_DELETE_FOLDER || nKindOfDialog == ASK_TRASH_FILE ||
            nKindOfDialog == ASK_TRASH_FOLDER || nKindOfDialog == ASK_CANT_TRASH_ITEM)
        {
            SHFILEINFOW info;

            if (SHGetFileInfoW(szDir, 0, &info, sizeof(info), SHGFI_DISPLAYNAME))
                args[0] = (DWORD_PTR)info.szDisplayName;
            FormatMessageW(FORMAT_MESSAGE_FROM_STRING|FORMAT_MESSAGE_ARGUMENT_ARRAY,
                szText, 0, 0, szBuffer, ARRAY_SIZE(szBuffer), (va_list*)args);
        }
        else FormatMessageW(FORMAT_MESSAGE_FROM_STRING|FORMAT_MESSAGE_ARGUMENT_ARRAY,
            szText, 0, 0, szBuffer, ARRAY_SIZE(szBuffer), (va_list*)args);

        hIcon = LoadIconW(ids.hIconInstance, (LPWSTR)MAKEINTRESOURCE(ids.icon_resource_id));

        ret = SHELL_ConfirmMsgBox(hWnd, szBuffer, szCaption, hIcon, op && op->bManyItems);
        if (op) op->start = GetTickCount();  /* the time of the question does not bring the progress window */
        if (op) {
            if (ret == IDD_YESTOALL) {
                op->dwYesToAllMask |= (1 << nKindOfDialog);
                ret = IDYES;
            }
            if (ret == IDCANCEL)
                op->bCancelled = TRUE;
            if (ret != IDYES)
                op->req->fAnyOperationsAborted = TRUE;
        }
        return ret == IDYES;
}

BOOL SHELL_ConfirmYesNoW(HWND hWnd, int nKindOfDialog, LPCWSTR szDir)
{
    return SHELL_ConfirmDialogW(hWnd, nKindOfDialog, szDir, NULL);
}

static DWORD SHELL32_AnsiToUnicodeBuf(LPCSTR aPath, LPWSTR *wPath, DWORD minChars)
{
	DWORD len = MultiByteToWideChar(CP_ACP, 0, aPath, -1, NULL, 0);

	if (len < minChars)
	  len = minChars;

	*wPath = malloc(len * sizeof(WCHAR));
	if (*wPath)
	{
	  MultiByteToWideChar(CP_ACP, 0, aPath, -1, *wPath, len);
	  return NO_ERROR;
	}
	return E_OUTOFMEMORY;
}

HRESULT WINAPI SHIsFileAvailableOffline(LPCWSTR path, LPDWORD status)
{
    FIXME("(%s, %p) stub\n", debugstr_w(path), status);
    return E_FAIL;
}

static BOOL is_folder_link(const WCHAR *path)
{
    DWORD attributes = GetFileAttributesW(path);

    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) && (attributes & FILE_ATTRIBUTE_REPARSE_POINT);
}

/* Removes a link to a folder, never anything of the folder. RemoveDirectoryW stands for the folder in Wine, so that a program that tidies
 * up does not take the links of the user's folders away. */
static DWORD remove_folder_link(const WCHAR *path)
{
    ULONG flags = FILE_DISPOSITION_DELETE | FILE_DISPOSITION_POSIX_SEMANTICS;
    HANDLE file = CreateFileW(path, DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                              FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, 0);
    DWORD ret = ERROR_SUCCESS;

    if (file == INVALID_HANDLE_VALUE) return GetLastError();
    if (!SetFileInformationByHandle(file, FileDispositionInfoEx, &flags, sizeof(flags))) ret = GetLastError();
    CloseHandle(file);
    if (!ret) SHChangeNotify(SHCNE_RMDIR, SHCNF_PATHW, path, NULL);
    return ret;
}

/**************************************************************************
 * SHELL_DeleteDirectory()  [internal]
 *
 * Deletes the directory and all its subdirectories and files.
 */
static DWORD SHELL_DeleteDirectoryW(FILE_OPERATION *op, LPCWSTR pszDir)
{
    DWORD    ret = 0;
    HANDLE  hFind;
    WIN32_FIND_DATAW wfd;
    WCHAR   szTemp[MAX_PATH];

    if (!set_progress_item(op, pszDir, NULL)) return ERROR_CANCELLED;
    op->done++;
    if (is_folder_link(pszDir)) return remove_folder_link(pszDir);

    PathCombineW(szTemp, pszDir, L"*");
    hFind = FindFirstFileW(szTemp, &wfd);

    if (hFind != INVALID_HANDLE_VALUE) {
        do {
            if (IsDotDir(wfd.cFileName))
                continue;
            PathCombineW(szTemp, pszDir, wfd.cFileName);
            if (FILE_ATTRIBUTE_DIRECTORY & wfd.dwFileAttributes)
                ret = SHELL_DeleteDirectoryW(op, szTemp);
            else if (!set_progress_item(op, szTemp, NULL))
                ret = ERROR_CANCELLED;
            else
            {
                ret = SHNotifyDeleteFileW(op, szTemp);
                op->done++;
            }
        } while (!ret && FindNextFileW(hFind, &wfd));
        FindClose(hFind);
    }
    if (ret == ERROR_SUCCESS)
        ret = SHNotifyRemoveDirectoryW(pszDir);

    return ret == ERROR_PATH_NOT_FOUND ? DE_INVALIDFILES : ret;
}

/**************************************************************************
 * Win32CreateDirectory      [SHELL32.93]
 *
 * Creates a directory. Also triggers a change notify if one exists.
 *
 * PARAMS
 *  path       [I]   path to directory to create
 *
 * RETURNS
 *  TRUE if successful, FALSE otherwise
 *
 * NOTES
 *  Verified on Win98 / IE 5 (SHELL32 4.72, March 1999 build) to be ANSI.
 *  This is Unicode on NT/2000
 */
static DWORD SHNotifyCreateDirectoryA(LPCSTR path, LPSECURITY_ATTRIBUTES sec)
{
	LPWSTR wPath;
	DWORD retCode;

	TRACE("(%s, %p)\n", debugstr_a(path), sec);

	retCode = SHELL32_AnsiToUnicodeBuf(path, &wPath, 0);
	if (!retCode)
	{
	  retCode = SHNotifyCreateDirectoryW(wPath, sec);
	  free(wPath);
	}
	return retCode;
}

/**********************************************************************/

static DWORD SHNotifyCreateDirectoryW(LPCWSTR path, LPSECURITY_ATTRIBUTES sec)
{
	TRACE("(%s, %p)\n", debugstr_w(path), sec);

	if (CreateDirectoryW(path, sec))
	{
	  SHChangeNotify(SHCNE_MKDIR, SHCNF_PATHW, path, NULL);
	  return ERROR_SUCCESS;
	}
	return GetLastError();
}

/**********************************************************************/

BOOL WINAPI Win32CreateDirectoryAW(LPCVOID path, LPSECURITY_ATTRIBUTES sec)
{
	if (SHELL_OsIsUnicode())
	  return (SHNotifyCreateDirectoryW(path, sec) == ERROR_SUCCESS);
	return (SHNotifyCreateDirectoryA(path, sec) == ERROR_SUCCESS);
}

/************************************************************************
 * Win32RemoveDirectory      [SHELL32.94]
 *
 * Deletes a directory. Also triggers a change notify if one exists.
 *
 * PARAMS
 *  path       [I]   path to directory to delete
 *
 * RETURNS
 *  TRUE if successful, FALSE otherwise
 *
 * NOTES
 *  Verified on Win98 / IE 5 (SHELL32 4.72, March 1999 build) to be ANSI.
 *  This is Unicode on NT/2000
 */
static DWORD SHNotifyRemoveDirectoryA(LPCSTR path)
{
	LPWSTR wPath;
	DWORD retCode;

	TRACE("(%s)\n", debugstr_a(path));

	retCode = SHELL32_AnsiToUnicodeBuf(path, &wPath, 0);
	if (!retCode)
	{
	  retCode = SHNotifyRemoveDirectoryW(wPath);
	  free(wPath);
	}
	return retCode;
}

/***********************************************************************/

static DWORD SHNotifyRemoveDirectoryW(LPCWSTR path)
{
	BOOL ret;
	TRACE("(%s)\n", debugstr_w(path));

	ret = RemoveDirectoryW(path);
	if (!ret)
	{
	  /* Directory may be write protected */
	  DWORD dwAttr = GetFileAttributesW(path);
	  if (IsAttrib(dwAttr, FILE_ATTRIBUTE_READONLY))
	    if (SetFileAttributesW(path, dwAttr & ~FILE_ATTRIBUTE_READONLY))
	      ret = RemoveDirectoryW(path);
	}
	if (ret)
	{
	  SHChangeNotify(SHCNE_RMDIR, SHCNF_PATHW, path, NULL);
	  return ERROR_SUCCESS;
	}
	return GetLastError();
}

/***********************************************************************/

BOOL WINAPI Win32RemoveDirectoryAW(LPCVOID path)
{
	if (SHELL_OsIsUnicode())
	  return (SHNotifyRemoveDirectoryW(path) == ERROR_SUCCESS);
	return (SHNotifyRemoveDirectoryA(path) == ERROR_SUCCESS);
}

/************************************************************************
 * Win32DeleteFile           [SHELL32.164]
 *
 * Deletes a file. Also triggers a change notify if one exists.
 *
 * PARAMS
 *  path       [I]   path to file to delete
 *
 * RETURNS
 *  TRUE if successful, FALSE otherwise
 *
 * NOTES
 *  Verified on Win98 / IE 5 (SHELL32 4.72, March 1999 build) to be ANSI.
 *  This is Unicode on NT/2000
 */
static DWORD SHNotifyDeleteFileA(LPCSTR path)
{
	LPWSTR wPath;
	DWORD retCode;

	TRACE("(%s)\n", debugstr_a(path));

	retCode = SHELL32_AnsiToUnicodeBuf(path, &wPath, 0);
	if (!retCode)
	{
	  retCode = SHNotifyDeleteFileW(NULL, wPath);
	  free(wPath);
	}
	return retCode;
}

/***********************************************************************/

static DWORD SHNotifyDeleteFileW(FILE_OPERATION *op, LPCWSTR path)
{
	BOOL ret;

	TRACE("(%s)\n", debugstr_w(path));

	ret = DeleteFileW(path);
	if (!ret)
	{
	  /* File may be write protected or a system file */
	  DWORD dwAttr = GetFileAttributesW(path);
	  if (IsAttrib(dwAttr, FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_SYSTEM))
	    if (SetFileAttributesW(path, dwAttr & ~(FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_SYSTEM)))
	      ret = DeleteFileW(path);
	}
	if (ret)
	{
	  notify_file(op, SHCNE_DELETE, path, NULL);
	  return ERROR_SUCCESS;
	}
	return GetLastError();
}

/***********************************************************************/

DWORD WINAPI Win32DeleteFileAW(LPCVOID path)
{
	if (SHELL_OsIsUnicode())
	  return (SHNotifyDeleteFileW(NULL, path) == ERROR_SUCCESS);
	return (SHNotifyDeleteFileA(path) == ERROR_SUCCESS);
}

/************************************************************************
 * SHNotifyMoveFile          [internal]
 *
 * Moves a file. Also triggers a change notify if one exists.
 *
 * PARAMS
 *  src        [I]   path to source file to move
 *  dest       [I]   path to target file to move to
 *
 * RETURNS
 *  ERROR_SUCCESS if successful
 */
/* A stick may be taken out when Windows has finished with it. Linux writes later: it is told to do so now. */
static void flush_removable_drive(const WCHAR *path)
{
    WCHAR root[] = L"A:\\", device[] = L"\\\\.\\A:";
    int drive = PathGetDriveNumberW(path);
    HANDLE file;

    if (drive == -1) return;
    root[0] += drive;
    device[4] += drive;
    if (GetDriveTypeW(root) != DRIVE_REMOVABLE) return;
    file = CreateFileW(device, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (file == INVALID_HANDLE_VALUE || !FlushFileBuffers(file)) WARN("%s is not written out, error %lu\n", debugstr_w(device), GetLastError());
    if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
}

/* The progress of a copy to a stick is what is on it, not what waits in the memory. */
static void flush_copied(FILE_OPERATION *op)
{
        if (op->done + op->file_done < op->flushed + 16 * 1024 * 1024) return;
        op->flushed = op->done + op->file_done;
        flush_removable_drive(op->target_dir);
}

static DWORD CALLBACK copy_progress(LARGE_INTEGER size, LARGE_INTEGER done, LARGE_INTEGER stream_size, LARGE_INTEGER stream_done,
                                    DWORD stream, DWORD reason, HANDLE src, HANDLE dest, void *arg)
{
        FILE_OPERATION *op = arg;

        op->file_done = done.QuadPart;
        flush_copied(op);
        return update_progress(op) ? PROGRESS_CONTINUE : PROGRESS_CANCEL;
}

static DWORD SHNotifyMoveFileW(FILE_OPERATION *op, LPCWSTR src, LPCWSTR dest)
{
	BOOL ret;
	DWORD err = ERROR_SUCCESS;

	TRACE("(%s %s)\n", debugstr_w(src), debugstr_w(dest));

        ret = MoveFileWithProgressW(src, dest, copy_progress, op, MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED);
        if (!ret)
        {
            err = GetLastError();
            /* MOVEFILE_REPLACE_EXISTING fails with dirs, so try MoveFile */
            if (err != ERROR_REQUEST_ABORTED && IsAttribDir(GetFileAttributesW(src)))
            {
                ret = MoveFileW(src, dest);
                err = GetLastError();
            }
        }
        op->done += op->file_done;
        op->file_done = 0;

	if (!ret && err != ERROR_REQUEST_ABORTED)
	{
	  DWORD dwAttr;


	  dwAttr = SHFindAttrW(dest, FALSE);
	  if (INVALID_FILE_ATTRIBUTES == dwAttr)
	  {
	    /* Source file may be write protected or a system file */
	    dwAttr = GetFileAttributesW(src);
	    if (IsAttrib(dwAttr, FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_SYSTEM))
	      if (SetFileAttributesW(src, dwAttr & ~(FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_SYSTEM)))
	        ret = MoveFileW(src, dest);
	  }
	}
	if (ret)
	{
	  notify_file(op, SHCNE_RENAMEITEM, src, dest);
	  return ERROR_SUCCESS;
	}
	return err;
}

/************************************************************************
 * SHNotifyCopyFile          [internal]
 *
 * Copies a file. Also triggers a change notify if one exists.
 *
 * PARAMS
 *  op            [I]   the operation, for its progress
 *  src           [I]   path to source file to copy
 *  dest          [I]   path to target file, overwritten if there is one
 *
 * RETURNS
 *  ERROR_SUCCESS if successful
 */
static DWORD SHNotifyCopyFileW(FILE_OPERATION *op, LPCWSTR src, LPCWSTR dest)
{
	BOOL ret;
	DWORD attribs;

	TRACE("(%s %s)\n", debugstr_w(src), debugstr_w(dest));

        /* Destination file may already exist with read only attribute */
        attribs = GetFileAttributesW(dest);
        if (IsAttrib(attribs, FILE_ATTRIBUTE_READONLY))
          SetFileAttributesW(dest, attribs & ~FILE_ATTRIBUTE_READONLY);

	ret = CopyFileExW(src, dest, copy_progress, op, NULL, 0);
	op->done += op->file_done;
	op->file_done = 0;
	if (ret)
	{
	  notify_file(op, SHCNE_CREATE, dest, NULL);
	  return ERROR_SUCCESS;
	}

	return GetLastError();
}

/*************************************************************************
 * SHCreateDirectory         [SHELL32.165]
 *
 * This function creates a file system folder whose fully qualified path is
 * given by path. If one or more of the intermediate folders do not exist,
 * they will be created as well.
 *
 * PARAMS
 *  hWnd       [I]
 *  path       [I]   path of directory to create
 *
 * RETURNS
 *  ERROR_SUCCESS or one of the following values:
 *  ERROR_BAD_PATHNAME if the path is relative
 *  ERROR_FILE_EXISTS when a file with that name exists
 *  ERROR_PATH_NOT_FOUND can't find the path, probably invalid
 *  ERROR_INVALID_NAME if the path contains invalid chars
 *  ERROR_ALREADY_EXISTS when the directory already exists
 *  ERROR_FILENAME_EXCED_RANGE if the filename was too long to process
 *
 * NOTES
 *  exported by ordinal
 *  Win9x exports ANSI
 *  WinNT/2000 exports Unicode
 */
DWORD WINAPI SHCreateDirectory(HWND hWnd, LPCVOID path)
{
	if (SHELL_OsIsUnicode())
	  return SHCreateDirectoryExW(hWnd, path, NULL);
	return SHCreateDirectoryExA(hWnd, path, NULL);
}

/*************************************************************************
 * SHCreateDirectoryExA      [SHELL32.@]
 *
 * This function creates a file system folder whose fully qualified path is
 * given by path. If one or more of the intermediate folders do not exist,
 * they will be created as well.
 *
 * PARAMS
 *  hWnd       [I]
 *  path       [I]   path of directory to create
 *  sec        [I]   security attributes to use or NULL
 *
 * RETURNS
 *  ERROR_SUCCESS or one of the following values:
 *  ERROR_BAD_PATHNAME or ERROR_PATH_NOT_FOUND if the path is relative
 *  ERROR_INVALID_NAME if the path contains invalid chars
 *  ERROR_FILE_EXISTS when a file with that name exists
 *  ERROR_ALREADY_EXISTS when the directory already exists
 *  ERROR_FILENAME_EXCED_RANGE if the filename was too long to process
 *
 *  FIXME: Not implemented yet;
 *  SHCreateDirectoryEx also verifies that the files in the directory will be visible
 *  if the path is a network path to deal with network drivers which might have a limited
 *  but unknown maximum path length. If not:
 *
 *  If hWnd is set to a valid window handle, a message box is displayed warning
 *  the user that the files may not be accessible. If the user chooses not to
 *  proceed, the function returns ERROR_CANCELLED.
 *
 *  If hWnd is set to NULL, no user interface is displayed and the function
 *  returns ERROR_CANCELLED.
 */
int WINAPI SHCreateDirectoryExA(HWND hWnd, LPCSTR path, LPSECURITY_ATTRIBUTES sec)
{
	LPWSTR wPath;
	DWORD retCode;

	TRACE("(%s, %p)\n", debugstr_a(path), sec);

	retCode = SHELL32_AnsiToUnicodeBuf(path, &wPath, 0);
	if (!retCode)
	{
	  retCode = SHCreateDirectoryExW(hWnd, wPath, sec);
	  free(wPath);
	}
	return retCode;
}

/*************************************************************************
 * SHCreateDirectoryExW      [SHELL32.@]
 *
 * See SHCreateDirectoryExA.
 */
int WINAPI SHCreateDirectoryExW(HWND hWnd, LPCWSTR path, LPSECURITY_ATTRIBUTES sec)
{
	int ret = ERROR_BAD_PATHNAME;
	TRACE("(%p, %s, %p)\n", hWnd, debugstr_w(path), sec);

	if (PathIsRelativeW(path))
	{
	  SetLastError(ret);
	}
	else
	{
	  ret = SHNotifyCreateDirectoryW(path, sec);
	  /* Refuse to work on certain error codes before trying to create directories recursively */
	  if (ret != ERROR_SUCCESS &&
	      ret != ERROR_FILE_EXISTS &&
	      ret != ERROR_ALREADY_EXISTS &&
	      ret != ERROR_FILENAME_EXCED_RANGE)
	  {
	    WCHAR *pEnd, *pSlash, szTemp[MAX_PATH + 1];  /* extra for PathAddBackslash() */

	    lstrcpynW(szTemp, path, MAX_PATH);
	    pEnd = PathAddBackslashW(szTemp);
	    pSlash = szTemp + 3;

	    while (*pSlash)
	    {
              while (*pSlash && *pSlash != '\\') pSlash++;
	      if (*pSlash)
	      {
	        *pSlash = 0;    /* terminate path at separator */

	        ret = SHNotifyCreateDirectoryW(szTemp, pSlash + 1 == pEnd ? sec : NULL);
	      }
	      *pSlash++ = '\\'; /* put the separator back */
	    }
	  }

	  if (ret && hWnd &&
	      ret != ERROR_CANCELLED &&
	      ret != ERROR_ALREADY_EXISTS)
	  {
	    /* We failed and should show a dialog box */
	    FIXME("Show system error message, creating path %s, failed with error %d\n", debugstr_w(path), ret);
	    ret = ERROR_CANCELLED; /* Error has been already presented to user (not really yet!) */
	  }
	}
	return ret;
}

/*************************************************************************
 * SHFindAttrW      [internal]
 *
 * Get the Attributes for a file or directory. The difference to GetAttributes()
 * is that this function will also work for paths containing wildcard characters
 * in its filename.

 * PARAMS
 *  path       [I]   path of directory or file to check
 *  fileOnly   [I]   TRUE if only files should be found
 *
 * RETURNS
 *  INVALID_FILE_ATTRIBUTES if the path does not exist, the actual attributes of
 *  the first file or directory found otherwise
 */
static DWORD SHFindAttrW(LPCWSTR pName, BOOL fileOnly)
{
	WIN32_FIND_DATAW wfd;
	BOOL b_FileMask = fileOnly && (NULL != StrPBrkW(pName, L"*?"));
	DWORD dwAttr = INVALID_FILE_ATTRIBUTES;
	HANDLE hFind = FindFirstFileW(pName, &wfd);

	TRACE("%s %d\n", debugstr_w(pName), fileOnly);
	if (INVALID_HANDLE_VALUE != hFind)
	{
	  do
	  {
	    if (b_FileMask && IsAttribDir(wfd.dwFileAttributes))
	       continue;
	    dwAttr = wfd.dwFileAttributes;
	    break;
	  }
	  while (FindNextFileW(hFind, &wfd));
	  FindClose(hFind);
	}
	return dwAttr;
}

/*************************************************************************
 *
 * SHNameTranslate HelperFunction for SHFileOperationA
 *
 * Translates a list of 0 terminated ANSI strings into Unicode. If *wString
 * is NULL, only the necessary size of the string is determined and returned,
 * otherwise the ANSI strings are copied into it and the buffer is increased
 * to point to the location after the final 0 termination char.
 */
static DWORD SHNameTranslate(LPWSTR* wString, LPCWSTR* pWToFrom, BOOL more)
{
	DWORD size = 0, aSize = 0;
	LPCSTR aString = (LPCSTR)*pWToFrom;

	if (aString)
	{
	  do
	  {
	    size = lstrlenA(aString) + 1;
	    aSize += size;
	    aString += size;
	  } while ((size != 1) && more);
	  /* The two sizes might be different in the case of multibyte chars */
	  size = MultiByteToWideChar(CP_ACP, 0, (LPCSTR)*pWToFrom, aSize, *wString, 0);
	  if (*wString) /* only in the second loop */
	  {
	    MultiByteToWideChar(CP_ACP, 0, (LPCSTR)*pWToFrom, aSize, *wString, size);
	    *pWToFrom = *wString;
	    *wString += size;
	  }
	}
	return size;
}
/*************************************************************************
 * SHFileOperationA          [SHELL32.@]
 *
 * Function to copy, move, delete and create one or more files with optional
 * user prompts.
 *
 * PARAMS
 *  lpFileOp   [I/O] pointer to a structure containing all the necessary information
 *
 * RETURNS
 *  Success: ERROR_SUCCESS.
 *  Failure: ERROR_CANCELLED.
 *
 * NOTES
 *  exported by name
 */
int WINAPI SHFileOperationA(LPSHFILEOPSTRUCTA lpFileOp)
{
	SHFILEOPSTRUCTW nFileOp = *((LPSHFILEOPSTRUCTW)lpFileOp);
	int retCode = 0;
	DWORD size;
	LPWSTR ForFree = NULL, /* we change wString in SHNameTranslate and can't use it for freeing */
	       wString = NULL; /* we change this in SHNameTranslate */

	TRACE("\n");
	if (FO_DELETE == (nFileOp.wFunc & FO_MASK))
	  nFileOp.pTo = NULL; /* we need a NULL or a valid pointer for translation */
	if (!(nFileOp.fFlags & FOF_SIMPLEPROGRESS))
	  nFileOp.lpszProgressTitle = NULL; /* we need a NULL or a valid pointer for translation */
	while (1) /* every loop calculate size, second translate also, if we have storage for this */
	{
	  size = SHNameTranslate(&wString, &nFileOp.lpszProgressTitle, FALSE); /* no loop */
	  size += SHNameTranslate(&wString, &nFileOp.pFrom, TRUE); /* internal loop */
	  size += SHNameTranslate(&wString, &nFileOp.pTo, TRUE); /* internal loop */

	  if (ForFree)
	  {
	    retCode = SHFileOperationW(&nFileOp);
	    /* Windows 95/98 returns S_OK for this case. */
	    if (retCode == ERROR_ACCESS_DENIED && (GetVersion() & 0x80000000))
	      retCode = S_OK;

	    free(ForFree); /* we cannot use wString, it was changed */
	    break;
	  }
	  else
	  {
	    wString = ForFree = malloc(size * sizeof(WCHAR));
	    if (ForFree) continue;
	    retCode = ERROR_OUTOFMEMORY;
	    nFileOp.fAnyOperationsAborted = TRUE;
	    return retCode;
	  }
	}

	lpFileOp->hNameMappings = nFileOp.hNameMappings;
	lpFileOp->fAnyOperationsAborted = nFileOp.fAnyOperationsAborted;
	return retCode;
}

#define ERROR_SHELL_INTERNAL_FILE_NOT_FOUND 1026

typedef struct
{
    DWORD attributes;
    LPWSTR szDirectory;
    LPWSTR szFilename;
    LPWSTR szFullPath;
    BOOL bFromWildcard;
    BOOL bExists;
} FILE_ENTRY;

typedef struct file_list
{
    FILE_ENTRY *feFiles;
    DWORD num_alloc;
    DWORD dwNumFiles;
    BOOL bAnyFromWildcard;
    BOOL bAnyDirectories;
    BOOL bAnyDontExist;
} FILE_LIST;

static DWORD do_copy_move(FILE_OPERATION *op, const FILE_ENTRY *from, const FILE_ENTRY *to, BOOL append_file_name);

static inline void grow_list(FILE_LIST *list)
{
    FILE_ENTRY *new = _recalloc(list->feFiles, list->num_alloc * 2, sizeof(*new));
    list->feFiles = new;
    list->num_alloc *= 2;
}

static void file_entry_init(FILE_ENTRY *file_entry,
        const WCHAR *file_name, DWORD attributes, BOOL from_wildcard)
{
    size_t file_name_len = wcslen(file_name) + 1;
    const WCHAR *ptr;

    file_entry->szFullPath = malloc(file_name_len * sizeof(WCHAR));
    wcscpy(file_entry->szFullPath, file_name);

    ptr = wcsrchr(file_name, '\\');
    if (ptr)
    {
        file_name_len = ptr - file_name + 1;
        file_entry->szDirectory = malloc(file_name_len * sizeof(WCHAR));
        lstrcpynW(file_entry->szDirectory, file_name, file_name_len);

        file_name_len = wcslen(file_entry->szFullPath) - file_name_len + 1;
        file_entry->szFilename = malloc(file_name_len * sizeof(WCHAR));
        lstrcpyW(file_entry->szFilename, ptr + 1); /* Skip over backslash. */
    }

    file_entry->attributes = attributes;
    file_entry->bFromWildcard = from_wildcard;
    file_entry->bExists = (attributes != INVALID_FILE_ATTRIBUTES);
}

static void file_entry_destroy(FILE_ENTRY *file_entry)
{
    if (!file_entry)
        return;
    if (file_entry->szDirectory)
        free(file_entry->szDirectory);
    if(file_entry->szFilename)
        free(file_entry->szFilename);
    if (file_entry->szFullPath)
        free(file_entry->szFullPath);
}

static void file_list_add_entry(FILE_LIST *file_list,
        const WCHAR *file_name, DWORD attributes, BOOL from_wildcard)
{
    FILE_ENTRY *file_entry;

    if (file_list->dwNumFiles >= file_list->num_alloc)
        grow_list(file_list);
    file_entry = &file_list->feFiles[file_list->dwNumFiles++];

    file_entry_init(file_entry, file_name, attributes, from_wildcard);

    if (IsAttribDir(attributes))
        file_list->bAnyDirectories = TRUE;
    if (from_wildcard)
        file_list->bAnyFromWildcard = TRUE;
    if (!file_entry->bExists && !file_entry->bFromWildcard)
        file_list->bAnyDontExist = TRUE;
}

static void file_list_destroy(FILE_LIST *flList)
{
    DWORD i;

    if (!flList || !flList->feFiles)
        return;

    for (i = 0; i < flList->dwNumFiles; i++)
        file_entry_destroy(&flList->feFiles[i]);
    free(flList->feFiles);
}

static BOOL has_wildcard(const WCHAR *str)
{
    return !!wcspbrk(str, L"*?");
}

static LPWSTR wildcard_to_file(LPCWSTR szWildCard, LPCWSTR szFileName)
{
    LPCWSTR ptr;
    LPWSTR szFullPath;
    DWORD dwDirLen, dwFullLen;

    ptr = StrRChrW(szWildCard, NULL, '\\');
    dwDirLen = ptr - szWildCard + 1;

    dwFullLen = dwDirLen + lstrlenW(szFileName) + 1;
    szFullPath = malloc(dwFullLen * sizeof(WCHAR));

    lstrcpynW(szFullPath, szWildCard, dwDirLen + 1);
    lstrcatW(szFullPath, szFileName);

    return szFullPath;
}

static void parse_wildcard_files(FILE_LIST *file_list, LPCWSTR szFile)
{
    WIN32_FIND_DATAW wfd;
    HANDLE hFile = FindFirstFileW(szFile, &wfd);
    LPWSTR szFullPath;
    BOOL res;

    if (hFile == INVALID_HANDLE_VALUE) return;

    for (res = TRUE; res; res = FindNextFileW(hFile, &wfd))
    {
        if (IsDotDir(wfd.cFileName)) continue;
        szFullPath = wildcard_to_file(szFile, wfd.cFileName);
        file_list_add_entry(file_list, szFullPath, wfd.dwFileAttributes, TRUE);
        free(szFullPath);
    }

    FindClose(hFile);
}

/* takes the null-separated file list and fills out the FILE_LIST */
static void parse_file_list(FILE_LIST *flList, LPCWSTR szFiles, BOOL parse_wildcard)
{
    LPCWSTR ptr = szFiles;
    WCHAR szCurFile[MAX_PATH];
    WCHAR *p;

    flList->bAnyFromWildcard = FALSE;
    flList->bAnyDirectories = FALSE;
    flList->bAnyDontExist = FALSE;
    flList->num_alloc = 32;
    flList->dwNumFiles = 0;
    flList->feFiles = calloc(flList->num_alloc, sizeof(FILE_ENTRY));

    while (*ptr)
    {
        BOOL from_wildcard = has_wildcard(ptr);

        /* change relative to absolute path */
        if (PathIsRelativeW(ptr))
        {
            GetCurrentDirectoryW(MAX_PATH, szCurFile);
            PathCombineW(szCurFile, szCurFile, ptr);
        }
        else
        {
            lstrcpyW(szCurFile, ptr);
        }

        for (p = szCurFile; *p; p++) if (*p == '/') *p = '\\';

        /* parse wildcard files if they are in the filename */
        if (from_wildcard && parse_wildcard)
            parse_wildcard_files(flList, szCurFile);
        else
            file_list_add_entry(flList, szCurFile, GetFileAttributesW(szCurFile), from_wildcard);

        /* advance to the next string */
        ptr += lstrlenW(ptr) + 1;
    }
}

static DWORD parse_target_file_list(const SHFILEOPSTRUCTW *op, DWORD source_file_count, FILE_LIST *out)
{
    DWORD i, check_count = 1;

    if (op->wFunc == FO_DELETE)
        return ERROR_SUCCESS;
    if (!op->pTo)
        return ERROR_ACCESS_DENIED;

    parse_file_list(out, op->pTo, FALSE);

    if (op->fFlags & FOF_MULTIDESTFILES)
        check_count = min(source_file_count, out->dwNumFiles);

    for (i = 0; i < check_count; ++i)
    {
        if (out->feFiles[i].bFromWildcard)
        {
            file_list_destroy(out);
            return ERROR_INVALID_NAME;
        }
    }

    return ERROR_SUCCESS;
}

/* Linux allows * and ? in a file's name. Windows has no such names, and no Windows function can open such a file. Says so;
 * stopped: other files of the operation were done already. */
static DWORD name_not_usable(SHFILEOPSTRUCTW *op, const WCHAR *path, BOOL stopped)
{
    WCHAR format[256], text[256 + MAX_PATH], title[64];
    const WCHAR *name = PathFindFileNameW(path);

    WARN("%s cannot be used\n", debugstr_w(path));
    op->fAnyOperationsAborted = TRUE;
    if (!(op->fFlags & FOF_NOERRORUI))
    {
        LoadStringW(shell32_hInstance, stopped ? IDS_NAME_STOPPED_AT : IDS_NAME_NOT_USABLE, format, ARRAY_SIZE(format));
        LoadStringW(shell32_hInstance, IDS_NAME_NOT_USABLE_TITLE, title, ARRAY_SIZE(title));
        swprintf(text, ARRAY_SIZE(text), format, !stopped && has_wildcard(name) ? name : path);
        MessageBoxW(dialog_owner(op->hwnd), text, title, MB_OK | MB_ICONEXCLAMATION);
    }
    return ERROR_INVALID_NAME;
}

static DWORD copy_move_wildcard(FILE_OPERATION *op, const FILE_ENTRY *from, const FILE_ENTRY *to)
{
    WCHAR buffer[MAX_PATH + 1] = {};
    DWORD i, ret = ERROR_SUCCESS;
    FILE_LIST from_files;

    wcscpy(buffer, from->szFullPath);
    parse_file_list(&from_files, buffer, TRUE);

    for (i = 0; i < from_files.dwNumFiles; ++i)
    {
        /* do_copy_move() would list it as a pattern, which finds the same file, without end */
        if (has_wildcard(from_files.feFiles[i].szFilename))
        {
            ret = name_not_usable(op->req, from_files.feFiles[i].szFullPath, TRUE);
            break;
        }
        if ((ret = do_copy_move(op, &from_files.feFiles[i], to, TRUE)) != ERROR_SUCCESS)
            break;
    }

    file_list_destroy(&from_files);
    return ret;
}

static DWORD copy_move_dir(FILE_OPERATION *op, const WCHAR *dir, const WCHAR *target)
{
    WCHAR buffer[MAX_PATH];
    FILE_ENTRY from_dir, to_dir;
    BOOL move_link;
    DWORD ret;

    if (op->req->fFlags & FOF_FILESONLY)
        return ERROR_SUCCESS;

    /* on the same drive a folder moves as it is, with the links in it */
    if (op->req->wFunc == FO_MOVE && !PathFileExistsW(target) && MoveFileExW(dir, target, 0))
    {
        SHChangeNotify(SHCNE_RENAMEFOLDER, SHCNF_PATHW, dir, target);
        return ERROR_SUCCESS;
    }
    /* what a link leads to is not moved away from there: it is copied, and the link removed */
    if ((move_link = op->req->wFunc == FO_MOVE && is_folder_link(dir))) op->req->wFunc = FO_COPY;

    PathCombineW(buffer, dir, L"*.*");
    file_entry_init(&from_dir, buffer, INVALID_FILE_ATTRIBUTES, TRUE);
    file_entry_init(&to_dir, target, GetFileAttributesW(target), FALSE);

    op->nested++;
    ret = do_copy_move(op, &from_dir, &to_dir, TRUE);
    op->nested--;

    if (move_link)
    {
        op->req->wFunc = FO_MOVE;
        if (!ret) ret = remove_folder_link(dir);
    }
    else if (op->req->wFunc == FO_MOVE && ret == ERROR_SUCCESS)
        RemoveDirectoryW(dir);

    file_entry_destroy(&to_dir);
    file_entry_destroy(&from_dir);
    return ret;
}

/* ---- the progress window ----
 *
 * It comes when an operation takes longer than a second, as on Windows; what there is to do is counted only then. The window has a thread
 * of its own. The caller's thread goes on with the work and looks after its own windows no further than that they are painted. */

#define PROGRESS_DELAY    1000
#define PROGRESS_INTERVAL 100

static IProgressDialog *create_progress_dialog(void)
{
    HRESULT (WINAPI *get_class_object)(REFCLSID, REFIID, void **);
    IProgressDialog *dialog = NULL;
    IClassFactory *factory;
    HMODULE browseui;

    /* not through COM: the caller may not have initialized it, or for many threads. The module stays */
    if ((browseui = LoadLibraryW(L"browseui.dll")) && (get_class_object = (void *)GetProcAddress(browseui, "DllGetClassObject")) &&
        SUCCEEDED(get_class_object(&CLSID_ProgressDialog, &IID_IClassFactory, (void **)&factory)))
    {
        if (FAILED(IClassFactory_CreateInstance(factory, NULL, &IID_IProgressDialog, (void **)&dialog))) dialog = NULL;
        IClassFactory_Release(factory);
    }
    return dialog;
}

/* what other threads send to this one's windows, the progress window first, and painting; no input, no timers */
static void look_after_windows(void)
{
    MSG msg;

    while (PeekMessageW(&msg, 0, 0, 0, PM_REMOVE | PM_QS_PAINT | PM_QS_SENDMESSAGE)) DispatchMessageW(&msg);
}

/* Adds what is to be done with the files of a name or pattern to the total, as the operation goes through them. */
static void count_files(FILE_OPERATION *op, const WCHAR *pattern)
{
    WCHAR path[MAX_PATH];
    WIN32_FIND_DATAW data;
    HANDLE find;

    if ((find = FindFirstFileW(pattern, &data)) == INVALID_HANDLE_VALUE) return;
    do
    {
        if (IsDotDir(data.cFileName)) continue;
        if (GetTickCount() - op->last_update >= PROGRESS_INTERVAL)
        {
            look_after_windows();
            op->last_update = GetTickCount();
        }
        if (op->req->wFunc == FO_DELETE) op->total++;
        else op->total += ((ULONGLONG)data.nFileSizeHigh << 32) | data.nFileSizeLow;
        if (!(data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        if (op->req->wFunc == FO_DELETE && (data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        lstrcpynW(path, pattern, ARRAY_SIZE(path));
        PathRemoveFileSpecW(path);
        if (PathAppendW(path, data.cFileName) && PathAppendW(path, L"*")) count_files(op, path);
    } while (!IProgressDialog_HasUserCancelled(op->progress) && FindNextFileW(find, &data));
    FindClose(find);
}

static void show_progress(FILE_OPERATION *op)
{
    HWND owner = op->req->hwnd ? GetAncestor(op->req->hwnd, GA_ROOT) : NULL;
    WCHAR title[64];
    DWORD i;

    if (!(op->progress = create_progress_dialog()))
    {
        op->no_progress = TRUE;
        return;
    }
    LoadStringW(shell32_hInstance, IDS_PROGRESS_MOVE + op->req->wFunc - FO_MOVE, title, ARRAY_SIZE(title));
    IProgressDialog_SetTitle(op->progress, title);
    IProgressDialog_SetAnimation(op->progress, shell32_hInstance, op->req->wFunc == FO_DELETE ? IDR_AVI_FILEDELETE : IDR_AVI_FILECOPY);
    /* A window of this thread stands still anyway. One of another thread goes on, and may be closed before this one. */
    if (owner && GetWindowThreadProcessId(owner, NULL) != GetCurrentThreadId()) owner = NULL;
    if (owner) op->owner_disabled = !EnableWindow(owner, FALSE);
    if (FAILED(IProgressDialog_StartProgressDialog(op->progress, owner, NULL, PROGDLG_AUTOTIME, NULL)))
        WARN("no progress window\n");
    for (i = 0; i < op->from->dwNumFiles; i++) count_files(op, op->from->feFiles[i].szFullPath);
    op->shown_from = op->done + op->file_done;
}

static void end_progress(FILE_OPERATION *op)
{
    if (!op->progress) return;
    if (op->owner_disabled) EnableWindow(GetAncestor(op->req->hwnd, GA_ROOT), TRUE);   /* first, or another window would become active */
    IProgressDialog_StopProgressDialog(op->progress);
    IProgressDialog_Release(op->progress);
    op->progress = NULL;
    op->no_progress = TRUE;
}

/* FALSE: the user has cancelled. */
static BOOL update_progress(FILE_OPERATION *op)
{
    WCHAR format[64], line[2 * MAX_PATH + 64];
    DWORD now = GetTickCount();
    DWORD_PTR args[2];
    ULONGLONG done;

    if (op->no_progress || (!op->progress && now - op->start < PROGRESS_DELAY)) return TRUE;
    if (!op->progress) show_progress(op);
    else if (now - op->last_update < PROGRESS_INTERVAL) return !IProgressDialog_HasUserCancelled(op->progress);
    if (!op->progress) return TRUE;
    op->last_update = now;

    look_after_windows();

    if ((op->req->fFlags & FOF_SIMPLEPROGRESS) && op->req->lpszProgressTitle)
        IProgressDialog_SetLine(op->progress, 1, op->req->lpszProgressTitle, FALSE, NULL);
    else
    {
        IProgressDialog_SetLine(op->progress, 1, op->item, FALSE, NULL);
        LoadStringW(shell32_hInstance, op->target_dir[0] ? IDS_PROGRESS_FROM_TO : IDS_PROGRESS_FROM, format, ARRAY_SIZE(format));
        args[0] = (DWORD_PTR)PathFindFileNameW(op->item_dir);
        args[1] = (DWORD_PTR)PathFindFileNameW(op->target_dir);
        if (FormatMessageW(FORMAT_MESSAGE_FROM_STRING | FORMAT_MESSAGE_ARGUMENT_ARRAY, format, 0, 0, line, ARRAY_SIZE(line), (va_list *)args))
            IProgressDialog_SetLine(op->progress, 2, line, FALSE, NULL);
    }
    done = op->done + op->file_done;
    IProgressDialog_SetProgress64(op->progress, done - op->shown_from, max(op->total, done) - op->shown_from);
    return !IProgressDialog_HasUserCancelled(op->progress);
}

/* FOF_RENAMEONCOLLISION: "Copy of name", then "Copy (2) of name" ..., as Windows Explorer names a copy in place */
static BOOL get_collision_name(WCHAR *target)
{
    WCHAR dir[MAX_PATH], name[MAX_PATH], format[64], new_name[MAX_PATH];
    DWORD_PTR args[2];
    UINT n;

    wcscpy(dir, target);
    PathRemoveFileSpecW(dir);
    lstrcpynW(name, PathFindFileNameW(target), MAX_PATH);
    for (n = 1; n < 1000; n++)
    {
        LoadStringW(shell32_hInstance, n == 1 ? IDS_COPY_OF : IDS_COPY_N_OF, format, ARRAY_SIZE(format));
        args[0] = (DWORD_PTR)name;
        args[1] = n;
        if (!FormatMessageW(FORMAT_MESSAGE_FROM_STRING | FORMAT_MESSAGE_ARGUMENT_ARRAY, format, 0, 0,
                            new_name, ARRAY_SIZE(new_name), (va_list *)args))
            return FALSE;
        if (!PathCombineW(target, dir, new_name)) return FALSE;
        if (!PathFileExistsW(target)) return TRUE;
    }
    return FALSE;
}

static DWORD copy_move_item(FILE_OPERATION *op, const FILE_ENTRY *from, const FILE_ENTRY *to, BOOL append_file_name)
{
    WCHAR target[MAX_PATH], target_dir[MAX_PATH];
    DWORD ret;

    TRACE("Copying %s to %s, flags %#x, append_file_name %d.\n",
            debugstr_w(from->szFullPath), debugstr_w(to->szFullPath), op->req->fFlags, append_file_name);

    /* Determine target path. */
    wcscpy(target_dir, to->szDirectory);
    wcscpy(target, to->szFullPath);
    if (append_file_name)
    {
        PathAppendW(target_dir, to->szFilename);
        PathAppendW(target, from->szFilename);
    }
    if (!set_progress_item(op, from->szFullPath, append_file_name ? to->szFullPath : target_dir))
    {
        op->req->fAnyOperationsAborted = TRUE;
        return ERROR_CANCELLED;
    }

    if ((op->req->fFlags & FOF_RENAMEONCOLLISION) && PathFileExistsW(target) && !get_collision_name(target))
        return DE_SAMEFILE;

    /* Fail if target is illegal. */
    if (PathFileExistsW(target))
    {
        BOOL target_is_dir = !!PathIsDirectoryW(target);
        if (target_is_dir != IsAttribDir(from->attributes))
            return target_is_dir ? DE_FILEDESTISFLD : DE_FLDDESTISFILE;
        if (wcscmp(target, from->szFullPath) == 0)
            return target_is_dir ? DE_DESTSAMETREE : DE_SAMEFILE;
        if (!(op->req->fFlags & FOF_NOCONFIRMATION)
                && !SHELL_ConfirmDialogW(op->req->hwnd, target_is_dir ? ASK_OVERWRITE_FOLDER : ASK_OVERWRITE_FILE,
                        PathFindFileNameW(target), op))
            return DE_OPCANCELLED;
    }
    if (PathIsPrefixW(from->szFullPath, to->szFullPath))
        return DE_DESTSUBTREE;

    /* Create target dir. An empty folder has nothing in it whose copy could fail for the want of one. */
    if (!PathFileExistsW(target_dir) && (ret = SHCreateDirectoryExW(NULL, target_dir, NULL)) == ERROR_ACCESS_DENIED)
    {
        while (PathRemoveFileSpecW(target_dir) && !PathFileExistsW(target_dir)) ;
        if (!op->failed_dir[0]) wcscpy(op->failed_dir, target_dir);
        return ret;
    }

    /* Source contains wildcard. */
    if (has_wildcard(from->szFullPath))
        return copy_move_wildcard(op, from, to);

    /* Source is a dir. */
    if (IsAttribDir(from->attributes))
        ret = copy_move_dir(op, from->szFullPath, target);
    /* Source is a single file. */
    else if (op->req->wFunc == FO_COPY)
        ret = SHNotifyCopyFileW(op, from->szFullPath, target);
    else
        ret = SHNotifyMoveFileW(op, from->szFullPath, target);
    if (ret == ERROR_REQUEST_ABORTED)
    {
        op->req->fAnyOperationsAborted = TRUE;
        return ERROR_CANCELLED;
    }

    if (!ret && !op->nested) undo_add(&op->undo, from->szFullPath, target);
    if (ret && !op->failed_dir[0]) wcscpy(op->failed_dir, target_dir);
    return ret;
}

static DWORD do_copy_move(FILE_OPERATION *op, const FILE_ENTRY *from, const FILE_ENTRY *to, BOOL append_file_name)
{
    DWORD ret = copy_move_item(op, from, to, append_file_name);

    /* the innermost one; a folder is copied as "*.*" of it, which is no item */
    if (ret && !op->failed[0] && !has_wildcard(from->szFullPath)) lstrcpynW(op->failed, from->szFullPath, ARRAY_SIZE(op->failed));
    return ret;
}

/* The FO_COPY operation. */
static DWORD copy_move_files(FILE_OPERATION *op, const FILE_LIST *from, FILE_LIST *to)
{
    BOOL append_file_name, multi_dst, multi_src;
    FILE_ENTRY current = {}, *target;
    DWORD ret = ERROR_SUCCESS, i;

    if (from->bAnyDontExist)
        return ERROR_FILE_NOT_FOUND;

    multi_src = from->dwNumFiles > 1;
    multi_dst = op->req->fFlags & FOF_MULTIDESTFILES;

    /* Do copy operation for each source file. */
    for (i = 0; i < from->dwNumFiles; ++i)
    {
        DWORD target_index = multi_dst ? i : 0;

        if (target_index < to->dwNumFiles && to->feFiles[target_index].szFullPath[0] != '\0')
        {
            target = &to->feFiles[target_index];
        }
        else
        {
            /* Empty target, use current directory. */
            if (!current.szFullPath)
            {
                WCHAR buffer[MAX_PATH];
                GetCurrentDirectoryW(MAX_PATH, buffer);
                file_entry_init(&current, buffer, GetFileAttributesW(buffer), FALSE);
            }
            target = &current;
        }

        append_file_name = from->bAnyFromWildcard
                || ((multi_src || IsAttribDir(target->attributes))
                && (!multi_dst || from->dwNumFiles != to->dwNumFiles));

        /* Do copy operation. */
        if ((ret = do_copy_move(op, &from->feFiles[i], target, append_file_name)) != ERROR_SUCCESS)
        {
            op->failed_index = i;
            break;
        }
    }

    file_entry_destroy(&current);
    return ret;
}

static BOOL confirm_delete_list(HWND hWnd, DWORD fFlags, BOOL fTrash, const FILE_LIST *flFrom)
{
    if (flFrom->dwNumFiles > 1)
    {
        WCHAR tmp[12];

        swprintf(tmp, ARRAY_SIZE(tmp), L"%d", flFrom->dwNumFiles);
        return SHELL_ConfirmDialogW(hWnd, (fTrash?ASK_TRASH_MULTIPLE_ITEM:ASK_DELETE_MULTIPLE_ITEM), tmp, NULL);
    }
    else
    {
        const FILE_ENTRY *fileEntry = &flFrom->feFiles[0];

        if (IsAttribFile(fileEntry->attributes))
            return SHELL_ConfirmDialogW(hWnd, (fTrash?ASK_TRASH_FILE:ASK_DELETE_FILE), fileEntry->szFullPath, NULL);
        else if (!(fFlags & FOF_FILESONLY && fileEntry->bFromWildcard))
            return SHELL_ConfirmDialogW(hWnd, (fTrash?ASK_TRASH_FOLDER:ASK_DELETE_FOLDER), fileEntry->szFullPath, NULL);
    }
    return TRUE;
}

/* the FO_DELETE operation */
static int delete_files(FILE_OPERATION *op, const FILE_LIST *flFrom)
{
    SHFILEOPSTRUCTW *lpFileOp = op->req;
    const FILE_ENTRY *fileEntry;
    DWORD i;
    int ret;
    BOOL bTrash;
    BOOL skip_confirm = FALSE;

    if (!flFrom->dwNumFiles)
        return ERROR_SUCCESS;

    /* Windows also checks only the first item */
    bTrash = (lpFileOp->fFlags & FOF_ALLOWUNDO) && is_trash_available(flFrom->feFiles[0].szFullPath);

    if (bTrash)
    {
        DWORD nuke = 0, size = sizeof(nuke);
        SHELLSTATE ss;

        if (!RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\BitBucket",
                          L"NukeOnDelete", RRF_RT_REG_DWORD, NULL, &nuke, &size) && nuke)
            bTrash = FALSE;

        memset(&ss, 0, sizeof(ss));
        SHGetSetSettings(&ss, SSF_NOCONFIRMRECYCLE, FALSE);
        if (bTrash && ss.fNoConfirmRecycle && !(lpFileOp->fFlags & FOF_WANTNUKEWARNING))
            skip_confirm = TRUE;
    }

    if (!skip_confirm && (!(lpFileOp->fFlags & FOF_NOCONFIRMATION) || (!bTrash && lpFileOp->fFlags & FOF_WANTNUKEWARNING)))
        if (!confirm_delete_list(lpFileOp->hwnd, lpFileOp->fFlags, bTrash, flFrom))
        {
            lpFileOp->fAnyOperationsAborted = TRUE;
            return 0;
        }
    op->start = GetTickCount();   /* without the time of the question */

    for (i = 0; i < flFrom->dwNumFiles; i++)
    {
        fileEntry = &flFrom->feFiles[i];

        if (!IsAttribFile(fileEntry->attributes) &&
            (lpFileOp->fFlags & FOF_FILESONLY && fileEntry->bFromWildcard))
            continue;

        if (!set_progress_item(op, fileEntry->szFullPath, NULL))
        {
            lpFileOp->fAnyOperationsAborted = TRUE;
            return ERROR_CANCELLED;
        }
        if (bTrash)
        {
            BOOL bDelete;
            if (trash_file(fileEntry->szFullPath))
            {
                undo_add(&op->undo, fileEntry->szFullPath, NULL);
                op->done++;
                continue;
            }

            /* Note: Windows silently deletes the file in such a situation, we show a dialog */
            if (!(lpFileOp->fFlags & FOF_NOCONFIRMATION) || (lpFileOp->fFlags & FOF_WANTNUKEWARNING))
                bDelete = SHELL_ConfirmDialogW(lpFileOp->hwnd, ASK_CANT_TRASH_ITEM, fileEntry->szFullPath, NULL);
            else
                bDelete = TRUE;
            if (!op->progress) op->start = GetTickCount();

            if (!bDelete)
            {
                lpFileOp->fAnyOperationsAborted = TRUE;
                break;
            }
        }
        
        /* delete the file or directory */
        if (IsAttribFile(fileEntry->attributes))
        {
            ret = SHNotifyDeleteFileW(op, fileEntry->szFullPath);   /* read-only ones too */
            op->done++;
        }
        else
            ret = SHELL_DeleteDirectoryW(op, fileEntry->szFullPath);
        if (ret == ERROR_CANCELLED)
        {
            lpFileOp->fAnyOperationsAborted = TRUE;
            return ret;
        }

        if (ret)
        {
            lstrcpynW(op->failed, fileEntry->szFullPath, ARRAY_SIZE(op->failed));
            op->failed_index = i;
            return ret;
        }
    }

    return ERROR_SUCCESS;
}

/* Whether there is write access, asked for with a file that goes when it is closed. */
static BOOL can_write_to(const WCHAR *dir)
{
    WCHAR path[MAX_PATH];
    HANDLE file;

    if (!GetTempFileNameW(dir, L"wex", GetTickCount() | 1, path)) return FALSE;   /* 0 would make the file */
    file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, NULL);
    if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
    return file != INVALID_HANDLE_VALUE || GetLastError() != ERROR_ACCESS_DENIED;
}

/* ---- going on as administrator ----
 *
 * An elevated program has the machine's own folders under the same names as everybody, and may change them. The user's folder it has
 * under another name: C:\users\NAME is the machine's copy there (BXSRV-34), so what is the user's is named by its Unix place. The
 * operation is handed to wexfileop.exe (WineExplorer), by its command line and nothing else: that is what the consent prompt shows,
 * and no other program of the user can change it afterwards. */

/* one of the machine's folders, which administrators may change: on the system drive, outside the users' profiles */
static BOOL is_machine_path(const WCHAR *path)
{
    WCHAR system[MAX_PATH], public[MAX_PATH], profiles[MAX_PATH];

    if (!GetWindowsDirectoryW(system, ARRAY_SIZE(system)) || path[1] != ':' || towupper(path[0]) != towupper(system[0])) return FALSE;
    if (!GetEnvironmentVariableW(L"PUBLIC", public, ARRAY_SIZE(public))) return FALSE;
    lstrcpyW(profiles, public);
    PathRemoveFileSpecW(profiles);
    return PathIsPrefixW(public, path) || !PathIsPrefixW(profiles, path);
}

/* The name of a file for an elevated program, without "..", doubled backslashes and quotation marks (Linux allows those in a name). */
static BOOL get_admin_path(const WCHAR *name, WCHAR *out)
{
    WCHAR path[MAX_PATH], *p;
    char *unix_name;
    int len;

    if (!(len = GetFullPathNameW(name, ARRAY_SIZE(path), path, NULL)) || len >= ARRAY_SIZE(path)) return FALSE;
    if (is_machine_path(path))
    {
        wcscpy(out, path);
        return TRUE;
    }
    if (!(unix_name = wine_get_unix_file_name(path))) return FALSE;
    wcscpy(out, L"Z:");
    len = MultiByteToWideChar(CP_UNIXCP, 0, unix_name, -1, out + 2, MAX_PATH - 2);
    HeapFree(GetProcessHeap(), 0, unix_name);
    for (p = out; len && *p; p++) if (*p == '/') *p = '\\';
    return len && !wcschr(out, '"');
}

/* Whether the consent prompt can give the user administrator rights: an administrator's own, or with the name and password of one where
 * that is switched on (the broker obeys the same value, and by itself). */
static BOOL can_become_administrator(void)
{
    TOKEN_ELEVATION_TYPE type;
    TOKEN_ELEVATION elevation;
    HANDLE token = GetCurrentThreadEffectiveToken();
    DWORD size, value;

    if (!__wine_elevation_enforced() || !GetTokenInformation(token, TokenElevationType, &type, sizeof(type), &size)) return FALSE;
    if (type != TokenElevationTypeDefault) return type == TokenElevationTypeLimited;
    if (!GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &size) || elevation.TokenIsElevated) return FALSE;
    size = sizeof(value);
    return !RegGetValueW(HKEY_LOCAL_MACHINE, L"Software\\WineExplorer\\Elevation", L"EnableStandardUserElevation",
                         RRF_RT_REG_DWORD | RRF_SUBKEY_WOW6464KEY, NULL, &value, &size) && value == 1;
}

/* Outside the machine's folders (Z:, a disk with the permissions of Linux) an elevated program may do no more than others: it is not root.
 * There Linux's own administrator is asked for, by a service (WineExplorer's scripts/wex-files1.py) that wexfileop.exe calls. It asks
 * in the user's session, which an elevated program is not in. */
static BOOL can_ask_linux_administrator(void)
{
    TOKEN_ELEVATION elevation;
    DWORD size;

    if (__wine_elevation_enforced() && GetTokenInformation(GetCurrentThreadEffectiveToken(), TokenElevation, &elevation, sizeof(elevation), &size) &&
        elevation.TokenIsElevated) return FALSE;
    return GetFileAttributesW(L"\\\\?\\unix\\usr\\share\\dbus-1\\system-services\\org.wineexplorer.Files1.service") != INVALID_FILE_ATTRIBUTES;
}

static BOOL append_admin_argument(WCHAR *line, size_t size, const WCHAR *path)
{
    WCHAR name[MAX_PATH];
    size_t len = wcslen(line);

    if (!get_admin_path(path, name) || len + wcslen(name) + 5 > size) return FALSE;
    wcscat(line, L" \"");
    wcscat(line, name);
    if (name[wcslen(name) - 1] == '\\') wcscat(line, L"\\");   /* or it would quote the quotation mark */
    wcscat(line, L"\"");
    return TRUE;
}

/* What is left of the operation as arguments of wexfileop.exe, NULL when that cannot do it. */
static WCHAR *get_admin_arguments(const FILE_OPERATION *op, const FILE_LIST *from, const FILE_LIST *to, BOOL linux)
{
    static const WCHAR *const names[] = {L"move", L"copy", L"delete", L"rename"};
    FILEOP_FLAGS flags = op->req->fFlags & (FOF_FILESONLY | FOF_NOCONFIRMATION | FOF_NOCONFIRMMKDIR | FOF_NORECURSION | FOF_RENAMEONCOLLISION | FOF_SILENT);
    const size_t size = 32000;   /* a command line has at most 32767 characters */
    WCHAR *line;
    DWORD i;

    if ((op->req->fFlags & FOF_MULTIDESTFILES) || from->bAnyFromWildcard) return NULL;
    if (op->req->wFunc != FO_DELETE && to->dwNumFiles != 1) return NULL;
    if ((linux || op->req->wFunc == FO_MOVE) && (flags & FOF_RENAMEONCOLLISION)) return NULL;
    /* It has been asked whether to delete. But if that was about the Recycle Bin, only this item was confirmed to go for good. */
    if (op->req->wFunc == FO_DELETE && (!(op->req->fFlags & FOF_ALLOWUNDO) || op->failed_index + 1 == from->dwNumFiles))
        flags |= FOF_NOCONFIRMATION;
    if (!(line = malloc(size * sizeof(*line)))) return NULL;
    swprintf(line, size, L"%s%s %x", linux ? L"linux " : L"", names[op->req->wFunc - FO_MOVE], flags);
    if (op->req->wFunc != FO_DELETE && !append_admin_argument(line, size, to->feFiles[0].szFullPath)) goto failed;
    for (i = op->failed_index; i < from->dwNumFiles; i++)
        if (!append_admin_argument(line, size, from->feFiles[i].szFullPath)) goto failed;
    return line;

failed:
    free(line);
    return NULL;
}

struct admin_question
{
    const WCHAR *title;
    const WCHAR *text;
};

static INT_PTR CALLBACK admin_question_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    const struct admin_question *question = (const struct admin_question *)lparam;

    switch (msg)
    {
    case WM_INITDIALOG:
        SetWindowTextW(hwnd, question->title);
        SetDlgItemTextW(hwnd, IDD_MESSAGE, question->text);
        SendDlgItemMessageW(hwnd, IDD_ICON, STM_SETICON, (WPARAM)LoadIconW(0, (const WCHAR *)IDI_WARNING), 0);
        SendDlgItemMessageW(hwnd, IDOK, BCM_SETSHIELD, 0, TRUE);
        return TRUE;
    case WM_COMMAND:
        if (LOWORD(wparam) != IDOK && LOWORD(wparam) != IDCANCEL) break;
        EndDialog(hwnd, LOWORD(wparam));
        return TRUE;
    }
    return FALSE;
}

/* Runs the operation elevated (not for one in Linux's folders) and waits for its end, while the caller's windows are painted. FALSE when it could not be started; *ret
 * is the operation's result, ERROR_CANCELLED also for a no in the consent prompt. */
static BOOL run_as_administrator(HWND owner, const WCHAR *arguments, BOOL linux, DWORD *ret)
{
    SHELLEXECUTEINFOW info = {sizeof(info)};
    BOOL enabled, started, quit = FALSE;
    WCHAR program[MAX_PATH];
    int quit_code = 0;
    MSG msg;

    GetSystemDirectoryW(program, ARRAY_SIZE(program));
    PathAppendW(program, L"wexfileop.exe");
    info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
    info.hwnd = owner;
    info.lpVerb = linux ? NULL : L"runas";
    info.lpFile = program;
    info.lpParameters = arguments;
    info.nShow = SW_SHOWNORMAL;
    enabled = owner && !EnableWindow(owner, FALSE);
    *ret = ERROR_SUCCESS;
    if (!(started = ShellExecuteExW(&info))) *ret = GetLastError();
    else if (info.hProcess)
    {
        while (MsgWaitForMultipleObjects(1, &info.hProcess, FALSE, INFINITE, QS_ALLINPUT) == WAIT_OBJECT_0 + 1)
        {
            while (PeekMessageW(&msg, 0, 0, 0, PM_REMOVE))
            {
                if (msg.message == WM_QUIT)
                {
                    quit = TRUE;
                    quit_code = msg.wParam;
                    continue;
                }
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        }
        if (!GetExitCodeProcess(info.hProcess, ret)) *ret = ERROR_CANCELLED;
        CloseHandle(info.hProcess);
    }
    if (enabled)
    {
        EnableWindow(owner, TRUE);
        SetForegroundWindow(owner);
    }
    if (quit) PostQuitMessage(quit_code);   /* for the caller's loop */
    return started || *ret == ERROR_CANCELLED;
}

/* where an item of the list goes to */
static BOOL get_admin_target(const FILE_LIST *to, const FILE_ENTRY *item, BOOL into, WCHAR *path)
{
    lstrcpynW(path, to->feFiles[0].szFullPath, MAX_PATH);
    return !into || PathAppendW(path, item->szFilename);
}

/* Asks an administrator whether to go on with administrator rights, and does so. FALSE: it is no question of that, *err stays. */
static BOOL continue_as_administrator(FILE_OPERATION *op, const FILE_LIST *from, const FILE_LIST *to, const WCHAR *denied_dir,
                                      const WCHAR *title, DWORD *err)
{
    WCHAR format[256], text[256 + MAX_PATH], dir[MAX_PATH], *arguments;
    struct admin_question question = {title, text};
    BOOL started = TRUE, linux, into;
    BOOL *is_new;
    DWORD i;
    DWORD_PTR args[1];
    DWORD ret;

    lstrcpynW(dir, op->failed, ARRAY_SIZE(dir));
    if (!denied_dir) PathRemoveFileSpecW(dir);
    linux = !is_machine_path(denied_dir ? denied_dir : dir);
    if (!(linux ? can_ask_linux_administrator() : can_become_administrator())) return FALSE;
    if (!(arguments = get_admin_arguments(op, from, to, linux))) return FALSE;

    /* what an undo takes back then; not what is there already: it may be kept, or is replaced */
    into = op->req->wFunc != FO_RENAME && to->dwNumFiles && PathIsDirectoryW(to->feFiles[0].szFullPath);
    is_new = calloc(from->dwNumFiles, sizeof(*is_new));
    for (i = op->failed_index; is_new && op->req->wFunc != FO_DELETE && !(op->req->fFlags & FOF_RENAMEONCOLLISION) && i < from->dwNumFiles; i++)
        is_new[i] = get_admin_target(to, &from->feFiles[i], into, text) && !PathFileExistsW(text);

    LoadStringW(shell32_hInstance, denied_dir ? IDS_FILEOP_ADMIN : IDS_FILEOP_ADMIN_ITEM, format, ARRAY_SIZE(format));
    args[0] = (DWORD_PTR)(denied_dir ? denied_dir : op->failed);
    FormatMessageW(FORMAT_MESSAGE_FROM_STRING | FORMAT_MESSAGE_ARGUMENT_ARRAY, format, 0, 0, text, ARRAY_SIZE(text), (va_list *)args);
    if (DialogBoxParamW(shell32_hInstance, MAKEINTRESOURCEW(IDD_FILEOP_ADMIN), dialog_owner(op->req->hwnd), admin_question_proc,
                        (LPARAM)&question) != IDOK) ret = ERROR_CANCELLED;
    else started = run_as_administrator(dialog_owner(op->req->hwnd), arguments, linux, &ret);
    free(arguments);

    TRACE("started %d, ret %lu\n", started, ret);
    for (i = op->failed_index; started && !ret && is_new && i < from->dwNumFiles; i++)
        if (is_new[i] && get_admin_target(to, &from->feFiles[i], into, text)) undo_add(&op->undo, from->feFiles[i].szFullPath, text);
    free(is_new);
    if (!started || (linux && ret && ret != ERROR_CANCELLED)) return FALSE;   /* the plain message */
    op->req->fAnyOperationsAborted = ret != ERROR_SUCCESS;
    *err = ret;
    /* the program's own notifications name the user's files otherwise */
    if (denied_dir) SHChangeNotify(SHCNE_UPDATEDIR, SHCNF_PATHW, denied_dir, NULL);
    SHChangeNotify(SHCNE_UPDATEDIR, SHCNF_PATHW, dir, NULL);
    return TRUE;
}

/* What stopped the operation is said by the shell, not by its callers, as on Windows; they are told that it was cancelled then. A
 * source that does not exist and a wrong use of the function are the caller's to report. Returns the operation's result. */
static DWORD show_operation_error(FILE_OPERATION *op, const FILE_LIST *from, const FILE_LIST *to, DWORD err)
{
    WCHAR format[256], reason[512] = {0}, text[1024], title[64];
    UINT func = op->req->wFunc, id = 0;
    DWORD_PTR args[2];

    switch (err)
    {
    case ERROR_SUCCESS:
    case ERROR_CANCELLED:
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
    case ERROR_INVALID_NAME:
    case DE_OPCANCELLED:
    case DE_MANYSRC1DEST:
    case DE_DIFFDIR:
    case DE_INVALIDFILES:
        return err;
    case DE_SAMEFILE:
    case DE_DESTSAMETREE:
        id = IDS_FILEOP_SAME;
        break;
    case DE_DESTSUBTREE:
        id = IDS_FILEOP_SUBTREE;
        break;
    case DE_FLDDESTISFILE:
    case DE_FILEDESTISFLD:
        id = IDS_FILEOP_OTHER_KIND;
        break;
    }
    if (op->req->fAnyOperationsAborted || (op->req->fFlags & FOF_NOERRORUI)) return err;
    /* the item, or where it was to go */
    if (err == ERROR_ACCESS_DENIED)
        id = op->failed_dir[0] && !can_write_to(op->failed_dir) ? IDS_FILEOP_NO_ACCESS_TO : IDS_FILEOP_NO_ACCESS;

    LoadStringW(shell32_hInstance, IDS_FILEOP_MOVE_TITLE + func - FO_MOVE, title, ARRAY_SIZE(title));
    if (err == ERROR_ACCESS_DENIED &&
        continue_as_administrator(op, from, to, id == IDS_FILEOP_NO_ACCESS_TO ? op->failed_dir : NULL, title, &err)) return err;

    if (id)
    {
        LoadStringW(shell32_hInstance, id, format, ARRAY_SIZE(format));
        args[0] = (DWORD_PTR)op->failed_dir;
        FormatMessageW(FORMAT_MESSAGE_FROM_STRING | FORMAT_MESSAGE_ARGUMENT_ARRAY, format, 0, 0, reason, ARRAY_SIZE(reason),
                       (va_list *)args);
    }
    else FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, err, 0, reason, ARRAY_SIZE(reason), NULL);

    LoadStringW(shell32_hInstance, IDS_FILEOP_MOVE_TEXT + func - FO_MOVE, format, ARRAY_SIZE(format));
    args[0] = (DWORD_PTR)PathFindFileNameW(op->failed);
    args[1] = (DWORD_PTR)reason;
    FormatMessageW(FORMAT_MESSAGE_FROM_STRING | FORMAT_MESSAGE_ARGUMENT_ARRAY, format, 0, 0, text, ARRAY_SIZE(text), (va_list *)args);
    MessageBoxW(dialog_owner(op->req->hwnd), text, title, MB_OK | MB_ICONERROR);
    op->req->fAnyOperationsAborted = TRUE;
    return ERROR_CANCELLED;
}

/* The FO_RENAME operation of SHFileOperation. */
static DWORD rename_files(FILE_OPERATION *op, const FILE_LIST *from, const FILE_LIST *to)
{
    const FILE_ENTRY *entry_from, *entry_to;
    DWORD ret;

    if (from->dwNumFiles != 1)
        return DE_MANYSRC1DEST;

    entry_from = &from->feFiles[0];
    if (entry_from->bFromWildcard)
        return DE_MANYSRC1DEST;
    if (!entry_from->bExists)
        return ERROR_FILE_NOT_FOUND;

    if (!to->dwNumFiles)
        return DE_DIFFDIR;
    entry_to = &to->feFiles[0];

    if (wcscmp(entry_from->szDirectory, entry_to->szDirectory) != 0)
        return DE_DIFFDIR;

    if (entry_to->bExists && IsAttribDir(entry_from->attributes) != IsAttribDir(entry_to->attributes))
        return IsAttribDir(entry_to->attributes) ? DE_FILEDESTISFLD : DE_FLDDESTISFILE;

    ret = SHNotifyMoveFileW(op, entry_from->szFullPath, entry_to->szFullPath);
    if (!ret) undo_add(&op->undo, entry_from->szFullPath, entry_to->szFullPath);
    return ret;
}

/* alert the user if an unsupported flag is used */
static void check_flags(FILEOP_FLAGS fFlags)
{
    WORD wUnsupportedFlags = FOF_NO_CONNECTED_ELEMENTS |
        FOF_NOCOPYSECURITYATTRIBS | FOF_NORECURSEREPARSE | FOF_WANTMAPPINGHANDLE;

    if (fFlags & wUnsupportedFlags)
        FIXME("Unsupported flags: %04x\n", fFlags);
}

/* SHFileOperationW for items out of a listing, a selection or the clipboard. SHFileOperationW takes * and ? for a pattern: to delete
 * the file "a*" would delete others that begin with a. With such a name nothing is done at all. */
int file_operation_on_items(SHFILEOPSTRUCTW *op)
{
    const WCHAR *path;

    for (path = op->pFrom; *path; path += wcslen(path) + 1)
    {
        if (has_wildcard(wcsncmp(path, L"\\\\?\\", 4) ? path : path + 4)) return name_not_usable(op, path, FALSE);
    }
    return SHFileOperationW(op);
}

/* ---- work in the background ----
 *
 * A folder window goes on while its files are copied, as on Windows. That takes a process that waits for its threads before it ends: it
 * says so by SHSetInstanceExplorer, as the desktop and the folder windows do. */

HRESULT WINAPI _SHGetInstanceExplorer(IUnknown **);

struct background
{
    void (*func)(void *);
    void *arg;
    DWORD thread;   /* whose window it is for */
    HANDLE done;    /* it is waited for */
};

static DWORD CALLBACK background_thread(void *arg)
{
    struct background background = *(struct background *)arg;

    if (!background.done) free(arg);   /* else it is the waiting thread's */
    /* a question gets the keyboard, as if the window itself had asked */
    AttachThreadInput(GetCurrentThreadId(), background.thread, TRUE);
    background.func(background.arg);
    AttachThreadInput(GetCurrentThreadId(), background.thread, FALSE);
    if (background.done) SetEvent(background.done);
    return 0;
}

/* Calls func on a thread of its own, or here when the process would not wait for one. With wait it returns when func has: the window is
 * painted meanwhile and, after a second, disabled, so that the thread's other windows can be used. */
void run_in_background(HWND hwnd, BOOL wait, void (*func)(void *), void *arg)
{
    struct background *background;
    BOOL disabled = FALSE, enable = FALSE, quit = FALSE;
    DWORD start = GetTickCount(), ret, code = 0;
    IUnknown *process;
    MSG msg;

    if (FAILED(_SHGetInstanceExplorer(&process)) || !(background = calloc(1, sizeof(*background))))
    {
        func(arg);
        return;
    }
    background->func = func;
    background->arg = arg;
    background->thread = GetCurrentThreadId();
    hwnd = hwnd ? GetAncestor(hwnd, GA_ROOT) : NULL;
    if ((wait && !(background->done = CreateEventW(NULL, TRUE, FALSE, NULL))) ||
        !SHCreateThread(background_thread, background, CTF_COINIT | CTF_PROCESS_REF, NULL))
    {
        if (background->done) CloseHandle(background->done);
        free(background);
        func(arg);
        IUnknown_Release(process);
        return;
    }
    IUnknown_Release(process);
    if (!wait) return;

    do
    {
        ret = MsgWaitForMultipleObjects(1, &background->done, FALSE, disabled ? INFINITE : 1000 - min(GetTickCount() - start, 1000),
                                        disabled ? QS_ALLINPUT : QS_SENDMESSAGE | QS_PAINT);
        if (!disabled && ret == WAIT_TIMEOUT)
        {
            enable = hwnd && !EnableWindow(hwnd, FALSE);
            disabled = TRUE;
        }
        if (!disabled) look_after_windows();
        else while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        {
            if (msg.message == WM_QUIT)
            {
                quit = TRUE;
                code = msg.wParam;
                continue;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    } while (ret != WAIT_OBJECT_0 && ret != WAIT_FAILED);
    if (ret == WAIT_FAILED) WaitForSingleObject(background->done, INFINITE);

    if (enable) EnableWindow(hwnd, TRUE);
    if (quit) PostQuitMessage(code);
    CloseHandle(background->done);
    free(background);
}

struct file_work
{
    SHFILEOPSTRUCTW op;
    IStream *source;   /* the IAsyncOperation of the data that was dropped, for this thread; nobody waits then */
    int ret;
};

static void do_file_work(void *arg)
{
    struct file_work *work = arg;
    IAsyncOperation *source;

    work->ret = file_operation_on_items(&work->op);
    if (!work->ret && work->op.fAnyOperationsAborted) work->ret = ERROR_CANCELLED;
    if (!work->source) return;
    if (SUCCEEDED(CoGetInterfaceAndReleaseStream(work->source, &IID_IAsyncOperation, (void **)&source)))
    {
        IAsyncOperation_EndOperation(source, HRESULT_FROM_WIN32(work->ret), NULL,
                                     work->ret ? DROPEFFECT_NONE : work->op.wFunc == FO_MOVE ? DROPEFFECT_MOVE : DROPEFFECT_COPY);
        IAsyncOperation_Release(source);
    }
}

static void free_file_work(struct file_work *work)
{
    free((void *)work->op.pFrom);
    free((void *)work->op.pTo);
    free(work);
}

static void do_file_work_alone(void *arg)
{
    do_file_work(arg);
    free_file_work(arg);
}

static WCHAR *copy_path_list(const WCHAR *list, BOOL single)
{
    const WCHAR *p = list;
    WCHAR *ret;

    if (single) p += wcslen(p);
    else while (*p) p += wcslen(p) + 1;
    if ((ret = calloc(p - list + 2, sizeof(WCHAR)))) memcpy(ret, list, (p - list) * sizeof(WCHAR));
    return ret;
}

/* file_operation_on_items in the background. source: the data that was dropped, or NULL. A program may remove its files as soon as the
 * drop returns, unless it has said that it waits for EndOperation: only then the drop does not wait for the files.
 * Returns 0 also when the operation goes on. */
int start_file_operation(const SHFILEOPSTRUCTW *op, IDataObject *source)
{
    IAsyncOperation *async = NULL;
    BOOL wait = FALSE, is_async;
    struct file_work *work;
    int ret = 0;

    if (!(work = calloc(1, sizeof(*work)))) return ERROR_OUTOFMEMORY;
    work->op = *op;
    work->op.pFrom = copy_path_list(op->pFrom, FALSE);
    work->op.pTo = op->pTo ? copy_path_list(op->pTo, !(op->fFlags & FOF_MULTIDESTFILES)) : NULL;   /* callers end a single one like a string */
    if (!work->op.pFrom || (op->pTo && !work->op.pTo))
    {
        free_file_work(work);
        return ERROR_OUTOFMEMORY;
    }
    if (source)
    {
        wait = TRUE;
        if (SUCCEEDED(IDataObject_QueryInterface(source, &IID_IAsyncOperation, (void **)&async)))
        {
            if (SUCCEEDED(IAsyncOperation_GetAsyncMode(async, &is_async)) && is_async &&
                SUCCEEDED(CoMarshalInterThreadInterfaceInStream(&IID_IAsyncOperation, (IUnknown *)async, &work->source)))
            {
                if (SUCCEEDED(IAsyncOperation_StartOperation(async, NULL))) wait = FALSE;
                else
                {
                    CoReleaseMarshalData(work->source);
                    IStream_Release(work->source);
                    work->source = NULL;
                }
            }
            IAsyncOperation_Release(async);
        }
    }
    if (!wait) run_in_background(op->hwnd, FALSE, do_file_work_alone, work);
    else
    {
        run_in_background(op->hwnd, TRUE, do_file_work, work);
        ret = work->ret;
        free_file_work(work);
    }
    return ret;
}

/*************************************************************************
 * SHFileOperationW          [SHELL32.@]
 *
 * See SHFileOperationA
 */
int WINAPI SHFileOperationW(LPSHFILEOPSTRUCTW lpFileOp)
{
    FILE_OPERATION op;
    FILE_LIST flFrom, flTo;
    int ret = 0;

    if (!lpFileOp || !lpFileOp->pFrom)
        return ERROR_INVALID_PARAMETER;

    check_flags(lpFileOp->fFlags);

    ZeroMemory(&op, sizeof(op));
    op.req = lpFileOp;
    op.from = &flFrom;
    op.start = GetTickCount();
    op.no_progress = (lpFileOp->fFlags & FOF_SILENT) || lpFileOp->wFunc == FO_RENAME;
    lpFileOp->fAnyOperationsAborted = FALSE;

    if (lpFileOp->wFunc != FO_MOVE
            && lpFileOp->wFunc != FO_COPY
            && lpFileOp->wFunc != FO_DELETE
            && lpFileOp->wFunc != FO_RENAME)
        return ERROR_INVALID_PARAMETER;

    /* Parse source file list. */
    memset(&flFrom, 0, sizeof(flFrom));
    parse_file_list(&flFrom, lpFileOp->pFrom, lpFileOp->wFunc == FO_DELETE);
    op.bManyItems = (flFrom.dwNumFiles > 1);

    memset(&flTo, 0, sizeof(flTo));
    if ((ret = parse_target_file_list(lpFileOp, flFrom.dwNumFiles, &flTo)) != ERROR_SUCCESS)
    {
        file_list_destroy(&flFrom);
        return ret;
    }

    /* Windows can undo what is done with FOF_ALLOWUNDO */
    if (lpFileOp->fFlags & FOF_ALLOWUNDO)
    {
        static const enum undo_kind kinds[] = { UNDO_NONE, UNDO_MOVE, UNDO_COPY, UNDO_DELETE, UNDO_RENAME };
        op.undo.kind = kinds[lpFileOp->wFunc];
    }

    switch (lpFileOp->wFunc)
    {
        case FO_COPY:
        case FO_MOVE:
            ret = copy_move_files(&op, &flFrom, &flTo);
            break;
        case FO_DELETE:
            ret = delete_files(&op, &flFrom);
            break;
        case FO_RENAME:
            ret = rename_files(&op, &flFrom, &flTo);
            if (ret && flFrom.dwNumFiles) lstrcpynW(op.failed, flFrom.feFiles[0].szFullPath, ARRAY_SIZE(op.failed));
            break;
        default:
            assert(0); /* Should never be here. */
    }

    if (lpFileOp->wFunc == FO_COPY || lpFileOp->wFunc == FO_MOVE) flush_removable_drive(op.target_dir);
    if (lpFileOp->wFunc != FO_COPY && flFrom.dwNumFiles) flush_removable_drive(flFrom.feFiles[0].szFullPath);
    end_progress(&op);
    notify_folder(&op, 0, NULL);
    notify_folder(&op, 1, NULL);
    ret = show_operation_error(&op, &flFrom, &flTo, ret);   /* perhaps the rest is done as administrator */
    undo_push(&op.undo);
    file_list_destroy(&flFrom);
    file_list_destroy(&flTo);

    if (ret == ERROR_CANCELLED)
        lpFileOp->fAnyOperationsAborted = TRUE;

    SetLastError(ERROR_SUCCESS);
    return ret;
}

#define SHDSA_GetItemCount(hdsa) (*(int*)(hdsa))

/*************************************************************************
 * SHFreeNameMappings      [shell32.246]
 *
 * Free the mapping handle returned by SHFileOperation if FOF_WANTSMAPPINGHANDLE
 * was specified.
 *
 * PARAMS
 *  hNameMapping [I] handle to the name mappings used during renaming of files
 *
 * RETURNS
 *  Nothing
 */
void WINAPI SHFreeNameMappings(HANDLE hNameMapping)
{
	if (hNameMapping)
	{
	  int i = SHDSA_GetItemCount((HDSA)hNameMapping) - 1;

	  for (; i>= 0; i--)
	  {
            LPSHNAMEMAPPINGW lp = DSA_GetItemPtr(hNameMapping, i);

	    SHFree(lp->pszOldPath);
	    SHFree(lp->pszNewPath);
	  }
          DSA_Destroy(hNameMapping);
	}
}

/*************************************************************************
 * SheGetDirA [SHELL32.@]
 *
 * drive = 0: returns the current directory path
 * drive > 0: returns the current directory path of the specified drive
 *            drive=1 -> A:  drive=2 -> B:  ...
 * returns 0 if successful
*/
DWORD WINAPI SheGetDirA(DWORD drive, LPSTR buffer)
{
    WCHAR org_path[MAX_PATH];
    DWORD ret;
    char drv_path[3];

    /* change current directory to the specified drive */
    if (drive) {
        strcpy(drv_path, "A:");
        drv_path[0] += (char)drive-1;

        GetCurrentDirectoryW(MAX_PATH, org_path);

        SetCurrentDirectoryA(drv_path);
    }

    /* query current directory path of the specified drive */
    ret = GetCurrentDirectoryA(MAX_PATH, buffer);

    /* back to the original drive */
    if (drive)
        SetCurrentDirectoryW(org_path);

    if (!ret)
        return GetLastError();

    return 0;
}

/*************************************************************************
 * SheGetDirW [SHELL32.@]
 *
 * drive = 0: returns the current directory path
 * drive > 0: returns the current directory path of the specified drive
 *            drive=1 -> A:  drive=2 -> B:  ...
 * returns 0 if successful
 */
DWORD WINAPI SheGetDirW(DWORD drive, LPWSTR buffer)
{
    WCHAR org_path[MAX_PATH];
    DWORD ret;
    char drv_path[3];

    /* change current directory to the specified drive */
    if (drive) {
        strcpy(drv_path, "A:");
        drv_path[0] += (char)drive-1;

        GetCurrentDirectoryW(MAX_PATH, org_path);

        SetCurrentDirectoryA(drv_path);
    }

    /* query current directory path of the specified drive */
    ret = GetCurrentDirectoryW(MAX_PATH, buffer);

    /* back to the original drive */
    if (drive)
        SetCurrentDirectoryW(org_path);

    if (!ret)
        return GetLastError();

    return 0;
}

/*************************************************************************
 * SheChangeDirA [SHELL32.@]
 *
 * changes the current directory to the specified path
 * and returns 0 if successful
 */
DWORD WINAPI SheChangeDirA(LPSTR path)
{
    if (SetCurrentDirectoryA(path))
        return 0;
    else
        return GetLastError();
}

/*************************************************************************
 * SheChangeDirW [SHELL32.@]
 *
 * changes the current directory to the specified path
 * and returns 0 if successful
 */
DWORD WINAPI SheChangeDirW(LPWSTR path)
{
    if (SetCurrentDirectoryW(path))
        return 0;
    else
        return GetLastError();
}

/*************************************************************************
 * IsNetDrive			[SHELL32.66]
 */
int WINAPI IsNetDrive(int drive)
{
	char root[4];
	strcpy(root, "A:\\");
	root[0] += (char)drive;
	return (GetDriveTypeA(root) == DRIVE_REMOTE);
}


/*************************************************************************
 * RealDriveType                [SHELL32.524]
 */
int WINAPI RealDriveType(int drive, BOOL bQueryNet)
{
    char root[] = "A:\\";
    root[0] += (char)drive;
    return GetDriveTypeA(root);
}

/***********************************************************************
 *              SHPathPrepareForWriteA (SHELL32.@)
 */
HRESULT WINAPI SHPathPrepareForWriteA(HWND hwnd, IUnknown *modless, LPCSTR path, DWORD flags)
{
    WCHAR wpath[MAX_PATH];
    MultiByteToWideChar( CP_ACP, 0, path, -1, wpath, MAX_PATH);
    return SHPathPrepareForWriteW(hwnd, modless, wpath, flags);
}

/***********************************************************************
 *              SHPathPrepareForWriteW (SHELL32.@)
 */
HRESULT WINAPI SHPathPrepareForWriteW(HWND hwnd, IUnknown *modless, LPCWSTR path, DWORD flags)
{
    DWORD res;
    DWORD err;
    LPCWSTR realpath;
    int len;
    WCHAR* last_slash;
    WCHAR* temppath=NULL;

    TRACE("%p %p %s 0x%08lx\n", hwnd, modless, debugstr_w(path), flags);

    if (flags & ~(SHPPFW_DIRCREATE|SHPPFW_ASKDIRCREATE|SHPPFW_IGNOREFILENAME))
        FIXME("unimplemented flags 0x%08lx\n", flags);

    /* cut off filename if necessary */
    if (flags & SHPPFW_IGNOREFILENAME)
    {
        last_slash = StrRChrW(path, NULL, '\\');
        if (last_slash == NULL)
            len = 1;
        else
            len = last_slash - path + 1;
        temppath = malloc(len * sizeof(WCHAR));
        if (!temppath)
            return E_OUTOFMEMORY;
        StrCpyNW(temppath, path, len);
        realpath = temppath;
    }
    else
    {
        realpath = path;
    }

    /* try to create the directory if asked to */
    if (flags & (SHPPFW_DIRCREATE|SHPPFW_ASKDIRCREATE))
    {
        if (flags & SHPPFW_ASKDIRCREATE)
            FIXME("treating SHPPFW_ASKDIRCREATE as SHPPFW_DIRCREATE\n");

        SHCreateDirectoryExW(0, realpath, NULL);
    }

    /* check if we can access the directory */
    res = GetFileAttributesW(realpath);

    free(temppath);

    if (res == INVALID_FILE_ATTRIBUTES)
    {
        err = GetLastError();
        if (err == ERROR_FILE_NOT_FOUND)
            return HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND);
        return HRESULT_FROM_WIN32(err);
    }
    else if (res & FILE_ATTRIBUTE_DIRECTORY)
        return S_OK;
    else
        return HRESULT_FROM_WIN32(ERROR_DIRECTORY);
}

/*************************************************************************
 * SHMultiFileProperties [SHELL32.@]
 */

HRESULT WINAPI SHMultiFileProperties(IDataObject *pdtobj, DWORD flags)
{
    FIXME("stub: %p %lu\n", pdtobj, flags);
    return E_NOTIMPL;
}

enum copy_engine_opcode
{
    COPY_ENGINE_MOVE,
    COPY_ENGINE_REMOVE_DIRECTORY_SILENT,
};

#define TSF_UNKNOWN_MEGRE_FLAG 0x1000

struct copy_engine_operation
{
    struct list entry;
    IFileOperationProgressSink *sink;
    enum copy_engine_opcode opcode;
    IShellItem *folder;
    PIDLIST_ABSOLUTE item_pidl;
    WCHAR *name;
    DWORD tsf;
};

struct file_operation_sink
{
    struct list entry;
    IFileOperationProgressSink *sink;
    DWORD cookie;
};

struct file_operation
{
    IFileOperation IFileOperation_iface;
    LONG ref;
    struct list sinks;
    DWORD next_cookie;
    struct list ops;
    DWORD flags;
    BOOL aborted;
    unsigned int progress_total, progress_sofar;
};

static void free_file_operation_ops(struct file_operation *operation)
{
    struct copy_engine_operation *op, *next;

    LIST_FOR_EACH_ENTRY_SAFE(op, next, &operation->ops, struct copy_engine_operation, entry)
    {
        if (op->sink)
            IFileOperationProgressSink_Release(op->sink);
        ILFree(op->item_pidl);
        if (op->folder)
            IShellItem_Release(op->folder);
        CoTaskMemFree(op->name);
        list_remove(&op->entry);
        free(op);
    }
}

static HRESULT add_operation(struct file_operation *operation, enum copy_engine_opcode opcode, IShellItem *item,
        IShellItem *folder, const WCHAR *name, IFileOperationProgressSink *sink, DWORD tsf, struct list *add_after)
{
    struct copy_engine_operation *op;
    HRESULT hr;

    if (!name)
        name = L"";

    if (!(op = calloc(1, sizeof(*op))))
        return E_OUTOFMEMORY;

    op->opcode = opcode;
    if (item && FAILED((hr = SHGetIDListFromObject((IUnknown *)item, &op->item_pidl))))
    {
        hr = E_INVALIDARG;
        goto error;
    }

    op->tsf = tsf;
    if (folder)
    {
        IShellItem_AddRef(folder);
        op->folder = folder;
    }
    if (!(op->name = wcsdup(name)))
    {
        hr = E_OUTOFMEMORY;
        goto error;
    }
    if (sink)
    {
        IFileOperationProgressSink_AddRef(sink);
        op->sink = sink;
    }
    if (add_after)
        list_add_after(add_after, &op->entry);
    else
        list_add_tail(&operation->ops, &op->entry);
    return S_OK;

error:
    ILFree(op->item_pidl);
    if (op->folder)
        IShellItem_Release(op->folder);
    if (op->sink)
        IFileOperationProgressSink_Release(sink);
    CoTaskMemFree(op->name);
    free(op);
    return hr;
}

static HRESULT file_operation_notify(struct file_operation *operation, struct copy_engine_operation *op, BOOL post_notif,
        void *context,
        HRESULT (*callback)(IFileOperationProgressSink *, struct file_operation *, struct copy_engine_operation *op, void *))
{
    struct file_operation_sink *op_sink;
    HRESULT hr = S_OK;

    if (op && op->sink && post_notif)
    {
        if (FAILED(hr = callback(op->sink, operation, op, context)))
            goto done;
    }
    LIST_FOR_EACH_ENTRY(op_sink, &operation->sinks, struct file_operation_sink, entry)
    {
        if (FAILED(hr = callback(op_sink->sink, operation, op, context)))
            goto done;
    }
    if (op && op->sink && !post_notif)
        hr = callback(op->sink, operation, op, context);

done:
    if (FAILED(hr))
        WARN("sink returned %#lx.\n", hr);
    return hr;
}

static HRESULT notify_start_operations(IFileOperationProgressSink *sink, struct file_operation *operations,
        struct copy_engine_operation *op, void *context)
{
    return IFileOperationProgressSink_StartOperations(sink);
}

static HRESULT notify_reset_timer(IFileOperationProgressSink *sink, struct file_operation *operations,
        struct copy_engine_operation *op, void *context)
{
    return IFileOperationProgressSink_ResetTimer(sink);
}

static HRESULT notify_finish_operations(IFileOperationProgressSink *sink, struct file_operation *operations,
        struct copy_engine_operation *op, void *context)
{
    return IFileOperationProgressSink_FinishOperations(sink, S_OK);
}

static HRESULT notify_update_progress(IFileOperationProgressSink *sink, struct file_operation *operations,
        struct copy_engine_operation *op, void *context)
{
    return IFileOperationProgressSink_UpdateProgress(sink, operations->progress_total, operations->progress_sofar);
}

struct notify_move_item_param
{
    IShellItem *item;
    IShellItem *new_item;
    HRESULT result;
};

static HRESULT notify_pre_move_item(IFileOperationProgressSink *sink, struct file_operation *operations,
        struct copy_engine_operation *op, void *context)
{
    struct notify_move_item_param *p = context;

    return IFileOperationProgressSink_PreMoveItem(sink, op->tsf & ~TSF_UNKNOWN_MEGRE_FLAG, p->item, op->folder, op->name);
}

static HRESULT notify_post_move_item(IFileOperationProgressSink *sink, struct file_operation *operations,
        struct copy_engine_operation *op, void *context)
{
    struct notify_move_item_param *p = context;

    return IFileOperationProgressSink_PostMoveItem(sink, op->tsf, p->item, op->folder, op->name, p->result, p->new_item);
}

static void set_file_operation_progress(struct file_operation *operation, unsigned int total, unsigned int sofar)
{
    operation->progress_total = total;
    operation->progress_sofar = sofar;
    file_operation_notify(operation, NULL, FALSE, NULL, notify_update_progress);
}

static HRESULT copy_engine_merge_dir(struct file_operation *operation, struct copy_engine_operation *op,
        const WCHAR *src_dir_path, IShellItem *dest_folder, struct list **add_after)
{
    struct list *add_files_after, *curr_add_after;
    WIN32_FIND_DATAW wfd;
    WCHAR path[MAX_PATH];
    IShellItem *item;
    HRESULT hr = S_OK;
    HANDLE fh;

    if (!PathCombineW(path, src_dir_path, L"*.*"))
        return HRESULT_FROM_WIN32(GetLastError());

    fh = FindFirstFileW(path, &wfd);
    if (fh == INVALID_HANDLE_VALUE) return S_OK;
    add_files_after = *add_after;
    do
    {
        if (!wcscmp(wfd.cFileName, L".") || !wcscmp(wfd.cFileName, L".."))
            continue;
        if (!PathCombineW(path, src_dir_path, wfd.cFileName))
        {
            hr = HRESULT_FROM_WIN32(GetLastError());
            break;
        }
        if (FAILED(hr = SHCreateItemFromParsingName(path, NULL, &IID_IShellItem, (void **)&item)))
            break;

        /* Queue files before directories. */
        curr_add_after = IsAttribFile(wfd.dwFileAttributes) ? add_files_after : *add_after;
        hr = add_operation(operation, COPY_ENGINE_MOVE, item, dest_folder, NULL, op->sink,
                (op->tsf & ~TSF_COPY_LOCALIZED_NAME) | TSF_UNKNOWN_MEGRE_FLAG, curr_add_after);
        IShellItem_Release(item);
        if (FAILED(hr))
            break;
        if (curr_add_after == *add_after)
            *add_after = (*add_after)->next;
        if (IsAttribFile(wfd.dwFileAttributes))
            add_files_after = add_files_after->next;
    } while (FindNextFileW(fh, &wfd));
    FindClose(fh);
    return hr;
}

static HRESULT copy_engine_move(struct file_operation *operation, struct copy_engine_operation *op, IShellItem *src_item,
        IShellItem **dest_folder)
{
    WCHAR path[MAX_PATH], item_path[MAX_PATH];
    DWORD src_attrs, dst_attrs;
    struct list *add_after;
    WCHAR *str, *ptr;
    HRESULT hr;

    *dest_folder = NULL;
    if (FAILED(hr = IShellItem_GetDisplayName(src_item, SIGDN_FILESYSPATH, &str)))
        return hr;
    wcscpy_s(item_path, ARRAY_SIZE(item_path), str);
    if (!*op->name && (ptr = StrRChrW(str, NULL, '\\')))
    {
        free(op->name);
        op->name = wcsdup(ptr + 1);
    }
    CoTaskMemFree(str);

    if (FAILED(hr = IShellItem_GetDisplayName(op->folder, SIGDN_FILESYSPATH, &str)))
        return hr;
    hr = PathCombineW(path, str, op->name) ? S_OK : HRESULT_FROM_WIN32(GetLastError());
    CoTaskMemFree(str);
    if (FAILED(hr))
        return hr;

    if ((src_attrs = GetFileAttributesW(item_path)) == INVALID_FILE_ATTRIBUTES)
        return HRESULT_FROM_WIN32(GetLastError());
    dst_attrs = GetFileAttributesW(path);
    if (IsAttribFile(src_attrs) && IsAttribDir(dst_attrs))
        return COPYENGINE_E_FILE_IS_FLD_DEST;
    if (IsAttribDir(src_attrs) && IsAttribFile(dst_attrs))
        return COPYENGINE_E_FLD_IS_FILE_DEST;
    if (dst_attrs == INVALID_FILE_ATTRIBUTES || (IsAttribFile(src_attrs) && IsAttribFile(dst_attrs)))
    {
        if (MoveFileExW(item_path, path, MOVEFILE_COPY_ALLOWED | MOVEFILE_REPLACE_EXISTING))
        {
            if (FAILED((hr = SHCreateItemFromParsingName(path, NULL, &IID_IShellItem, (void **)dest_folder))))
                return hr;
            return COPYENGINE_S_DONT_PROCESS_CHILDREN;
        }
        IShellItem_Release(*dest_folder);
        return HRESULT_FROM_WIN32(GetLastError());
    }

    /* Merge directory to existing directory. */
    if (FAILED((hr = SHCreateItemFromParsingName(path, NULL, &IID_IShellItem, (void **)dest_folder))))
        return hr;

    add_after = &op->entry;
    if (FAILED((hr = copy_engine_merge_dir(operation, op, item_path, *dest_folder, &add_after))))
    {
        IShellItem_Release(*dest_folder);
        *dest_folder = NULL;
        return hr;
    }
    add_operation(operation, COPY_ENGINE_REMOVE_DIRECTORY_SILENT, src_item, NULL, NULL, NULL, 0, add_after);

    return COPYENGINE_S_NOT_HANDLED;
}

static HRESULT perform_file_operations(struct file_operation *operation)
{
    struct copy_engine_operation *op;
    HRESULT hr;

    file_operation_notify(operation, NULL, FALSE, NULL, notify_start_operations);
    set_file_operation_progress(operation, 0, 0);
    set_file_operation_progress(operation, list_count(&operation->ops), 0);
    file_operation_notify(operation, NULL, FALSE, NULL, notify_reset_timer);

    LIST_FOR_EACH_ENTRY(op, &operation->ops, struct copy_engine_operation, entry)
    {
        hr = E_FAIL;
        switch (op->opcode)
        {
            case COPY_ENGINE_REMOVE_DIRECTORY_SILENT:
            {
                WCHAR *path;
                if (FAILED(SHGetNameFromIDList(op->item_pidl, SIGDN_FILESYSPATH, &path)))
                {
                    ERR("SHGetNameFromIDList failed.\n");
                    break;
                }
                if (!RemoveDirectoryW(path))
                    WARN("Remove directory failed, err %lu.\n", GetLastError());
                CoTaskMemFree(path);
                break;
            }

            case COPY_ENGINE_MOVE:
            {
                struct notify_move_item_param p;

                p.new_item = NULL;
                if (FAILED(hr = SHCreateItemFromIDList(op->item_pidl, &IID_IShellItem, (void**)&p.item)))
                    break;
                if (FAILED((hr = file_operation_notify(operation, op, FALSE, &p, notify_pre_move_item))))
                {
                    IShellItem_Release(p.item);
                    return hr;
                }
                hr = copy_engine_move(operation, op, p.item, &p.new_item);
                p.result = hr;
                if (FAILED(hr = file_operation_notify(operation, op, TRUE, &p, notify_post_move_item)))
                {
                    if (p.new_item)
                        IShellItem_Release(p.new_item);
                    return hr;
                }
                hr = p.result;
                IShellItem_Release(p.item);
                if (p.new_item)
                    IShellItem_Release(p.new_item);
                break;
            }
        }
        set_file_operation_progress(operation, list_count(&operation->ops), operation->progress_sofar + 1);
        TRACE("op %d, hr %#lx.\n", op->opcode, hr);
        operation->aborted = FAILED(hr) || operation->aborted;
    }
    file_operation_notify(operation, NULL, FALSE, NULL, notify_finish_operations);
    return S_OK;
}

static inline struct file_operation *impl_from_IFileOperation(IFileOperation *iface)
{
    return CONTAINING_RECORD(iface, struct file_operation, IFileOperation_iface);
}

static HRESULT WINAPI file_operation_QueryInterface(IFileOperation *iface, REFIID riid, void **out)
{
    struct file_operation *operation = impl_from_IFileOperation(iface);

    TRACE("(%p, %s, %p).\n", iface, debugstr_guid(riid), out);

    if (IsEqualIID(&IID_IFileOperation, riid) ||
        IsEqualIID(&IID_IUnknown, riid))
        *out = &operation->IFileOperation_iface;
    else
    {
        FIXME("not implemented for %s.\n", debugstr_guid(riid));
        *out = NULL;
        return E_NOINTERFACE;
    }

    IUnknown_AddRef((IUnknown *)*out);
    return S_OK;
}

static ULONG WINAPI file_operation_AddRef(IFileOperation *iface)
{
    struct file_operation *operation = impl_from_IFileOperation(iface);
    ULONG ref = InterlockedIncrement(&operation->ref);

    TRACE("(%p): ref=%lu.\n", iface, ref);

    return ref;
}

static ULONG WINAPI file_operation_Release(IFileOperation *iface)
{
    struct file_operation *operation = impl_from_IFileOperation(iface);
    ULONG ref = InterlockedDecrement(&operation->ref);

    TRACE("(%p): ref=%lu.\n", iface, ref);

    if (!ref)
    {
        struct file_operation_sink *sink, *next_sink;

        LIST_FOR_EACH_ENTRY_SAFE(sink, next_sink, &operation->sinks, struct file_operation_sink, entry)
        {
            IFileOperationProgressSink_Release(sink->sink);
            list_remove(&sink->entry);
            free(sink);
        }
        free_file_operation_ops(operation);
        free(operation);
    }

    return ref;
}

static HRESULT WINAPI file_operation_Advise(IFileOperation *iface, IFileOperationProgressSink *sink, DWORD *cookie)
{
    struct file_operation *operation = impl_from_IFileOperation(iface);
    struct file_operation_sink *op_sink;

    TRACE("(%p, %p, %p).\n", iface, sink, cookie);

    if (!sink)
        return E_INVALIDARG;
    if (!(op_sink = calloc(1, sizeof(*op_sink))))
        return E_OUTOFMEMORY;

    op_sink->cookie = ++operation->next_cookie;
    IFileOperationProgressSink_AddRef(sink);
    op_sink->sink = sink;
    list_add_tail(&operation->sinks, &op_sink->entry);
    return S_OK;
}

static HRESULT WINAPI file_operation_Unadvise(IFileOperation *iface, DWORD cookie)
{
    struct file_operation *operation = impl_from_IFileOperation(iface);
    struct file_operation_sink *sink;

    TRACE("(%p, %lx).\n", iface, cookie);
    LIST_FOR_EACH_ENTRY(sink, &operation->sinks, struct file_operation_sink, entry)
    {
        if (sink->cookie == cookie)
        {
            IFileOperationProgressSink_Release(sink->sink);
            list_remove(&sink->entry);
            free(sink);
            return S_OK;
        }
    }
    return S_OK;
}

static HRESULT WINAPI file_operation_SetOperationFlags(IFileOperation *iface, DWORD flags)
{
    struct file_operation *operation = impl_from_IFileOperation(iface);

    TRACE("(%p, %lx).\n", iface, flags);

    operation->flags = flags;
    return S_OK;
}

static HRESULT WINAPI file_operation_SetProgressMessage(IFileOperation *iface, LPCWSTR message)
{
    FIXME("(%p, %s): stub.\n", iface, debugstr_w(message));

    return E_NOTIMPL;
}

static HRESULT WINAPI file_operation_SetProgressDialog(IFileOperation *iface, IOperationsProgressDialog *dialog)
{
    FIXME("(%p, %p): stub.\n", iface, dialog);

    return E_NOTIMPL;
}

static HRESULT WINAPI file_operation_SetProperties(IFileOperation *iface, IPropertyChangeArray *array)
{
    FIXME("(%p, %p): stub.\n", iface, array);

    return E_NOTIMPL;
}

static HRESULT WINAPI file_operation_SetOwnerWindow(IFileOperation *iface, HWND owner)
{
    FIXME("(%p, %p): stub.\n", iface, owner);

    return E_NOTIMPL;
}

static HRESULT WINAPI file_operation_ApplyPropertiesToItem(IFileOperation *iface, IShellItem *item)
{
    FIXME("(%p, %p): stub.\n", iface, item);

    return E_NOTIMPL;
}

static HRESULT WINAPI file_operation_ApplyPropertiesToItems(IFileOperation *iface, IUnknown *items)
{
    FIXME("(%p, %p): stub.\n", iface, items);

    return E_NOTIMPL;
}

static HRESULT WINAPI file_operation_RenameItem(IFileOperation *iface, IShellItem *item, LPCWSTR name,
        IFileOperationProgressSink *sink)
{
    FIXME("(%p, %p, %s, %p): stub.\n", iface, item, debugstr_w(name), sink);

    return E_NOTIMPL;
}

static HRESULT WINAPI file_operation_RenameItems(IFileOperation *iface, IUnknown *items, LPCWSTR name)
{
    FIXME("(%p, %p, %s): stub.\n", iface, items, debugstr_w(name));

    return E_NOTIMPL;
}

static HRESULT WINAPI file_operation_MoveItem(IFileOperation *iface, IShellItem *item, IShellItem *folder,
        LPCWSTR name, IFileOperationProgressSink *sink)
{
    TRACE("(%p, %p, %p, %s, %p).\n", iface, item, folder, debugstr_w(name), sink);

    if (!folder || !item)
        return E_INVALIDARG;

    return add_operation(impl_from_IFileOperation(iface), COPY_ENGINE_MOVE, item, folder, name, sink,
            TSF_COPY_LOCALIZED_NAME | TSF_COPY_WRITE_TIME | TSF_COPY_CREATION_TIME | TSF_OVERWRITE_EXIST, NULL);
}

static HRESULT WINAPI file_operation_MoveItems(IFileOperation *iface, IUnknown *items, IShellItem *folder)
{
    FIXME("(%p, %p, %p): stub.\n", iface, items, folder);

    return E_NOTIMPL;
}

static HRESULT WINAPI file_operation_CopyItem(IFileOperation *iface, IShellItem *item, IShellItem *folder,
        LPCWSTR name, IFileOperationProgressSink *sink)
{
    FIXME("(%p, %p, %p, %s, %p): stub.\n", iface, item, folder, debugstr_w(name), sink);

    return E_NOTIMPL;
}

static HRESULT WINAPI file_operation_CopyItems(IFileOperation *iface, IUnknown *items, IShellItem *folder)
{
    FIXME("(%p, %p, %p): stub.\n", iface, items, folder);

    return E_NOTIMPL;
}

static HRESULT WINAPI file_operation_DeleteItem(IFileOperation *iface, IShellItem *item,
        IFileOperationProgressSink *sink)
{
    FIXME("(%p, %p, %p): stub.\n", iface, item, sink);

    return E_NOTIMPL;
}

static HRESULT WINAPI file_operation_DeleteItems(IFileOperation *iface, IUnknown *items)
{
    FIXME("(%p, %p): stub.\n", iface, items);

    return E_NOTIMPL;
}

static HRESULT WINAPI file_operation_NewItem(IFileOperation *iface, IShellItem *folder, DWORD attributes,
        LPCWSTR name, LPCWSTR template, IFileOperationProgressSink *sink)
{
    FIXME("(%p, %p, %lx, %s, %s, %p): stub.\n", iface, folder, attributes,
          debugstr_w(name), debugstr_w(template), sink);

    return E_NOTIMPL;
}

static HRESULT WINAPI file_operation_PerformOperations(IFileOperation *iface)
{
    struct file_operation *operation = impl_from_IFileOperation(iface);
    HRESULT hr;

    TRACE("(%p).\n", iface);

    if (list_empty(&operation->ops))
        return E_UNEXPECTED;

    if (operation->flags != FOF_NO_UI)
        FIXME("Unhandled flags %#lx.\n", operation->flags);
    hr = perform_file_operations(operation);
    free_file_operation_ops(operation);
    return hr;
}

static HRESULT WINAPI file_operation_GetAnyOperationsAborted(IFileOperation *iface, BOOL *aborted)
{
    struct file_operation *operation = impl_from_IFileOperation(iface);

    TRACE("(%p, %p).\n", iface, aborted);

    if (!aborted)
        return E_POINTER;
    *aborted = operation->aborted;
    TRACE("-> aborted %d.\n", *aborted);
    return S_OK;
}

static const IFileOperationVtbl file_operation_vtbl =
{
    file_operation_QueryInterface,
    file_operation_AddRef,
    file_operation_Release,
    file_operation_Advise,
    file_operation_Unadvise,
    file_operation_SetOperationFlags,
    file_operation_SetProgressMessage,
    file_operation_SetProgressDialog,
    file_operation_SetProperties,
    file_operation_SetOwnerWindow,
    file_operation_ApplyPropertiesToItem,
    file_operation_ApplyPropertiesToItems,
    file_operation_RenameItem,
    file_operation_RenameItems,
    file_operation_MoveItem,
    file_operation_MoveItems,
    file_operation_CopyItem,
    file_operation_CopyItems,
    file_operation_DeleteItem,
    file_operation_DeleteItems,
    file_operation_NewItem,
    file_operation_PerformOperations,
    file_operation_GetAnyOperationsAborted
};

HRESULT WINAPI IFileOperation_Constructor(IUnknown *outer, REFIID riid, void **out)
{
    struct file_operation *object;
    HRESULT hr;

    object = calloc(1, sizeof(*object));
    if (!object)
        return E_OUTOFMEMORY;

    object->IFileOperation_iface.lpVtbl = &file_operation_vtbl;
    list_init(&object->sinks);
    list_init(&object->ops);
    object->ref = 1;

    hr = IFileOperation_QueryInterface(&object->IFileOperation_iface, riid, out);
    IFileOperation_Release(&object->IFileOperation_iface);

    return hr;
}

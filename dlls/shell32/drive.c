/*
 * What a drive can do: eject, Format, Check Disk, and the pages of its Properties
 *
 * Copyright 2005 Johannes Anderwald
 * Copyright 2017 Katayama Hirofumi MZ
 * Copyright 2026 WineExplorer contributors
 *
 * The dialogs and the pie are ReactOS' (dll/win32/shell32/dialogs/drive.cpp and drvdefext.cpp), the work is Linux' (mountmgr.sys, UDisks2).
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

#include <math.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#include "windef.h"
#include "winbase.h"
#include "wingdi.h"
#include "winuser.h"
#include "winnls.h"
#include "winioctl.h"
#include "commctrl.h"
#include "prsht.h"
#include "shlobj.h"
#include "shlwapi.h"
#define WINE_MOUNTMGR_EXTENSIONS
#include "ddk/mountmgr.h"
#include "shell32_main.h"
#include "shresdef.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(shell);

#define WM_OPERATION_DONE (WM_APP + 1)

/* "STICK (D:)" */
static void get_drive_name(const WCHAR *root, WCHAR *name, UINT size)
{
    SHFILEINFOW info;

    if (SHGetFileInfoW(root, 0, &info, sizeof(info), SHGFI_DISPLAYNAME)) lstrcpynW(name, info.szDisplayName, size);
    else lstrcpynW(name, root, size);
}

static DWORD drive_operation(const struct mountmgr_drive_operation *op, BOOL *result)
{
    HANDLE mountmgr;
    ULONG value = 0;
    DWORD size, err = ERROR_SUCCESS;

    if ((mountmgr = CreateFileW(MOUNTMGR_DOS_DEVICE_NAME, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                                OPEN_EXISTING, 0, NULL)) == INVALID_HANDLE_VALUE) return GetLastError();
    if (!DeviceIoControl(mountmgr, IOCTL_MOUNTMGR_DRIVE_OPERATION, (void *)op, sizeof(*op), &value, sizeof(value), &size, NULL)) err = GetLastError();
    CloseHandle(mountmgr);
    *result = value;
    return err;
}

/* A disk that somebody has plugged in. The computer's own are refused by the mount manager too. */
BOOL is_external_drive(const WCHAR *root)
{
    struct mountmgr_drive_operation op = { MOUNTMGR_DRIVE_QUERY };
    BOOL result;

    op.letter = root[0];
    return !drive_operation(&op, &result) && result;
}

static void show_message(HWND hwnd, const WCHAR *root, UINT text_id, UINT title_id, UINT flags)
{
    WCHAR name[80], text[256], format[256], title[64];
    DWORD_PTR args[1] = {(DWORD_PTR)name};

    get_drive_name(root, name, ARRAY_SIZE(name));
    LoadStringW(shell32_hInstance, text_id, format, ARRAY_SIZE(format));
    LoadStringW(shell32_hInstance, title_id, title, ARRAY_SIZE(title));
    FormatMessageW(FORMAT_MESSAGE_FROM_STRING | FORMAT_MESSAGE_ARGUMENT_ARRAY, format, 0, 0, text, ARRAY_SIZE(text), (va_list *)args);
    MessageBoxW(IsWindow(hwnd) ? hwnd : NULL, text, title, flags);
}

struct label_work
{
    const WCHAR *root, *label;
    DWORD err;
};

static DWORD CALLBACK label_thread(void *arg)
{
    struct label_work *work = arg;

    work->err = SetVolumeLabelW(work->root, work->label) ? ERROR_SUCCESS : GetLastError();
    return 0;
}

/* The mount manager asks all windows to let go of the disk before it is renamed, this thread's too: they answer meanwhile. */
static DWORD change_label(const WCHAR *root, const WCHAR *label)
{
    struct label_work work = { root, label, ERROR_NOT_ENOUGH_MEMORY };
    HANDLE thread = CreateThread(NULL, 0, label_thread, &work, 0, NULL);
    MSG msg;

    if (!thread) return work.err;
    while (MsgWaitForMultipleObjects(1, &thread, FALSE, INFINITE, QS_SENDMESSAGE) == WAIT_OBJECT_0 + 1)
        PeekMessageW(&msg, NULL, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
    CloseHandle(thread);
    return work.err;
}

/* Gives a drive another name, and says why when that does not work. The name that Windows shows is asked for again at once by the caller, so
 * the new one is waited for: the mount manager hears of it when the disk is mounted again. */
BOOL set_drive_label(HWND hwnd, const WCHAR *root, const WCHAR *label)
{
    HCURSOR cursor = SetCursor(LoadCursorW(NULL, (const WCHAR *)IDC_WAIT));
    DWORD err = change_label(root, label);
    WCHAR now[64];
    int i;

    for (i = 0; !err && i < 40; i++)
    {
        if (GetVolumeInformationW(root, now, ARRAY_SIZE(now), NULL, NULL, NULL, NULL, 0) && !wcsicmp(now, label)) break;
        Sleep(50);
    }
    SetCursor(cursor);
    if (!err) SHChangeNotify(SHCNE_UPDATEITEM, SHCNF_PATHW, root, NULL);
    else
    {
        WARN("%s, %s: %lu\n", debugstr_w(root), debugstr_w(label), err);
        show_message(hwnd, root, err == ERROR_BUSY ? IDS_DRIVE_IN_USE : err == ERROR_ACCESS_DENIED ? IDS_DRIVE_NO_ACCESS : IDS_DRIVE_NOT_SUPPORTED,
                     IDS_DRIVE_RENAME_TITLE, MB_OK | MB_ICONEXCLAMATION);
    }
    return !err;
}

/* ---- eject */

struct eject_work
{
    HWND hwnd;
    WCHAR root[4];
};

static void do_eject(void *arg)
{
    struct eject_work *work = arg;
    WCHAR device[] = L"\\\\.\\A:";
    HANDLE handle;
    DWORD size;

    device[4] = work->root[0];
    handle = CreateFileW(device, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (handle == INVALID_HANDLE_VALUE || !DeviceIoControl(handle, IOCTL_STORAGE_EJECT_MEDIA, NULL, 0, NULL, 0, &size, NULL))
    {
        WARN("%s: %lu\n", debugstr_w(work->root), GetLastError());
        show_message(work->hwnd, work->root, IDS_EJECT_FAILED, IDS_EJECT_TITLE, MB_OK | MB_ICONEXCLAMATION);
    }
    if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
    free(work);
}

/* In the background: what was copied last is written first, and the folder windows of the drive are asked to leave it. */
void eject_drive(HWND hwnd, const WCHAR *root)
{
    struct eject_work *work;

    if (!(work = malloc(sizeof(*work)))) return;
    work->hwnd = hwnd;
    lstrcpynW(work->root, root, ARRAY_SIZE(work->root));
    run_in_background(hwnd, FALSE, do_eject, work);
}

/* ---- Format and Check Disk */

struct operation
{
    struct mountmgr_drive_operation op;
    WCHAR root[4];
    HWND hwnd;
    HANDLE thread;
    BOOL running, result;
    DWORD err;
    BOOL formatted;
};

static DWORD CALLBACK operation_thread(void *arg)
{
    struct operation *operation = arg;

    operation->err = drive_operation(&operation->op, &operation->result);
    PostMessageW(operation->hwnd, WM_OPERATION_DONE, 0, 0);
    return 0;
}

/* The dialog stays while it works, and cannot be closed: nobody can stop it half way. */
static void set_running(struct operation *operation, BOOL running, const UINT *controls, UINT count, UINT progress)
{
    UINT i;

    operation->running = running;
    for (i = 0; i < count; i++) EnableWindow(GetDlgItem(operation->hwnd, controls[i]), !running);
    EnableMenuItem(GetSystemMenu(operation->hwnd, FALSE), SC_CLOSE, MF_BYCOMMAND | (running ? MF_GRAYED : MF_ENABLED));
    SendDlgItemMessageW(operation->hwnd, progress, PBM_SETMARQUEE, running, 50);
    ShowWindow(GetDlgItem(operation->hwnd, progress), running ? SW_SHOW : SW_HIDE);
}

static BOOL start_operation(struct operation *operation)
{
    if (operation->thread) CloseHandle(operation->thread);
    return (operation->thread = CreateThread(NULL, 0, operation_thread, operation, 0, NULL)) != NULL;
}

/* ReactOS' dialogs with a progress bar */
static INT_PTR show_operation_dialog(HWND hwnd, UINT id, DLGPROC proc, struct operation *operation)
{
    static const INITCOMMONCONTROLSEX init = { sizeof(init), ICC_PROGRESS_CLASS };

    INT_PTR ret;

    InitCommonControlsEx(&init);
    ret = DialogBoxParamW(shell32_hInstance, MAKEINTRESOURCEW(id), hwnd, proc, (LPARAM)operation);
    if (operation->thread)
    {
        WaitForSingleObject(operation->thread, INFINITE);   /* the window may have gone with its owner */
        CloseHandle(operation->thread);
        operation->thread = NULL;
    }
    return ret;
}

static void init_operation_dialog(HWND hwnd, struct operation *operation)
{
    WCHAR title[128];
    UINT len = GetWindowTextW(hwnd, title, ARRAY_SIZE(title) - 1);

    operation->hwnd = hwnd;
    SetWindowLongPtrW(hwnd, DWLP_USER, (LONG_PTR)operation);
    title[len++] = ' ';
    get_drive_name(operation->root, title + len, ARRAY_SIZE(title) - len);
    SetWindowTextW(hwnd, title);
}

static UINT get_failure_text(const struct operation *operation, UINT otherwise)
{
    switch (operation->err)
    {
    case ERROR_BUSY:          return IDS_DRIVE_IN_USE;
    case ERROR_ACCESS_DENIED: return IDS_DRIVE_NO_ACCESS;
    case ERROR_NOT_SUPPORTED: return IDS_DRIVE_NOT_SUPPORTED;
    }
    return otherwise;
}

static const struct { const WCHAR *name; const char *mkfs; UINT label; } file_systems[] =
{
    { L"NTFS", "ntfs", 32 },
    { L"FAT32", "vfat", 11 },
    { L"exFAT", "exfat", 11 },
};

static const UINT format_controls[] = { IDOK, IDCANCEL, IDC_FORMAT_CAPACITY, IDC_FORMAT_FS, IDC_FORMAT_LABEL, IDC_FORMAT_QUICK };

static INT_PTR CALLBACK format_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    struct operation *operation = (struct operation *)GetWindowLongPtrW(hwnd, DWLP_USER);
    WCHAR text[64], fs[32];
    ULARGE_INTEGER size;
    UINT i, index;

    switch (msg)
    {
    case WM_INITDIALOG:
        operation = (struct operation *)lparam;
        init_operation_dialog(hwnd, operation);
        if (!GetVolumeInformationW(operation->root, text, 33, NULL, NULL, NULL, fs, ARRAY_SIZE(fs))) text[0] = fs[0] = 0;
        SetDlgItemTextW(hwnd, IDC_FORMAT_LABEL, text);
        for (i = 0, index = 1; i < ARRAY_SIZE(file_systems); i++)
        {
            SendDlgItemMessageW(hwnd, IDC_FORMAT_FS, CB_ADDSTRING, 0, (LPARAM)file_systems[i].name);
            if (!wcsicmp(fs, file_systems[i].name)) index = i;
        }
        SendDlgItemMessageW(hwnd, IDC_FORMAT_FS, CB_SETCURSEL, index, 0);
        SendDlgItemMessageW(hwnd, IDC_FORMAT_LABEL, EM_LIMITTEXT, file_systems[index].label, 0);
        if (GetDiskFreeSpaceExW(operation->root, NULL, &size, NULL)) StrFormatByteSizeW(size.QuadPart, text, ARRAY_SIZE(text));
        else LoadStringW(shell32_hInstance, IDS_FORMAT_CAPACITY_UNKNOWN, text, ARRAY_SIZE(text));
        SendDlgItemMessageW(hwnd, IDC_FORMAT_CAPACITY, CB_ADDSTRING, 0, (LPARAM)text);
        SendDlgItemMessageW(hwnd, IDC_FORMAT_CAPACITY, CB_SETCURSEL, 0, 0);
        LoadStringW(shell32_hInstance, IDS_FORMAT_DEFAULT_UNIT, text, ARRAY_SIZE(text));
        SendDlgItemMessageW(hwnd, IDC_FORMAT_UNIT, CB_ADDSTRING, 0, (LPARAM)text);
        SendDlgItemMessageW(hwnd, IDC_FORMAT_UNIT, CB_SETCURSEL, 0, 0);
        CheckDlgButton(hwnd, IDC_FORMAT_QUICK, BST_CHECKED);
        ShowWindow(GetDlgItem(hwnd, IDC_FORMAT_PROGRESS), SW_HIDE);
        return TRUE;

    case WM_COMMAND:
        if (operation->running) return TRUE;
        switch (LOWORD(wparam))
        {
        case IDC_FORMAT_FS:
            if (HIWORD(wparam) != CBN_SELCHANGE) break;
            index = SendDlgItemMessageW(hwnd, IDC_FORMAT_FS, CB_GETCURSEL, 0, 0);
            SendDlgItemMessageW(hwnd, IDC_FORMAT_LABEL, EM_LIMITTEXT, file_systems[index].label, 0);
            GetDlgItemTextW(hwnd, IDC_FORMAT_LABEL, text, file_systems[index].label + 1);
            SetDlgItemTextW(hwnd, IDC_FORMAT_LABEL, text);
            return TRUE;

        case IDOK:
            index = SendDlgItemMessageW(hwnd, IDC_FORMAT_FS, CB_GETCURSEL, 0, 0);
            GetDlgItemTextW(hwnd, IDC_FORMAT_LABEL, text, file_systems[index].label + 1);
            if (!strcmp(file_systems[index].mkfs, "vfat")) CharUpperW(text);
            operation->op.operation = MOUNTMGR_DRIVE_FORMAT;
            operation->op.quick = IsDlgButtonChecked(hwnd, IDC_FORMAT_QUICK) == BST_CHECKED;
            strcpy(operation->op.fs, file_systems[index].mkfs);
            WideCharToMultiByte(CP_UTF8, 0, text, -1, operation->op.label, sizeof(operation->op.label), NULL, NULL);
            operation->op.label[sizeof(operation->op.label) - 1] = 0;
            {
                WCHAR warning[256], title[128];

                LoadStringW(shell32_hInstance, IDS_FORMAT_WARNING, warning, ARRAY_SIZE(warning));
                GetWindowTextW(hwnd, title, ARRAY_SIZE(title));
                if (MessageBoxW(hwnd, warning, title, MB_OKCANCEL | MB_ICONWARNING | MB_DEFBUTTON2) != IDOK) return TRUE;
            }
            set_running(operation, TRUE, format_controls, ARRAY_SIZE(format_controls), IDC_FORMAT_PROGRESS);
            if (!start_operation(operation)) set_running(operation, FALSE, format_controls, ARRAY_SIZE(format_controls), IDC_FORMAT_PROGRESS);
            return TRUE;

        case IDCANCEL:
            EndDialog(hwnd, 0);
            return TRUE;
        }
        break;

    case WM_OPERATION_DONE:
        set_running(operation, FALSE, format_controls, ARRAY_SIZE(format_controls), IDC_FORMAT_PROGRESS);
        if (operation->err) show_message(hwnd, operation->root, get_failure_text(operation, IDS_FORMAT_FAILED), IDS_FORMAT_TITLE, MB_OK | MB_ICONERROR);
        else
        {
            operation->formatted = TRUE;
            show_message(hwnd, operation->root, IDS_FORMAT_COMPLETE, IDS_FORMAT_TITLE, MB_OK | MB_ICONINFORMATION);
        }
        return TRUE;
    }
    return FALSE;
}

/*************************************************************************
 * SHFormatDrive (SHELL32.@)
 */
DWORD WINAPI SHFormatDrive(HWND hwnd, UINT drive, UINT format, UINT options)
{
    struct operation operation = {0};
    WCHAR root[] = L"A:\\";

    TRACE("%p, %u, %#x, %#x\n", hwnd, drive, format, options);

    if (drive >= 26) return SHFMT_ERROR;
    root[0] += drive;
    if (!is_external_drive(root)) return SHFMT_NOFORMAT;
    lstrcpyW(operation.root, root);
    operation.op.letter = root[0];
    if (show_operation_dialog(hwnd, IDD_FORMAT_DRIVE, format_proc, &operation) == -1) return SHFMT_ERROR;
    if (operation.formatted) return SHFMT_ID_DEFAULT;
    return operation.err ? SHFMT_ERROR : SHFMT_CANCEL;
}

static const UINT check_controls[] = { IDOK, IDCANCEL, IDC_CHECK_FIX };

static INT_PTR CALLBACK check_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    struct operation *operation = (struct operation *)GetWindowLongPtrW(hwnd, DWLP_USER);
    UINT text;

    switch (msg)
    {
    case WM_INITDIALOG:
        init_operation_dialog(hwnd, (struct operation *)lparam);
        ShowWindow(GetDlgItem(hwnd, IDC_CHECK_PROGRESS), SW_HIDE);
        return TRUE;

    case WM_COMMAND:
        if (operation->running) return TRUE;
        if (LOWORD(wparam) == IDCANCEL) EndDialog(hwnd, 0);
        else if (LOWORD(wparam) == IDOK)
        {
            operation->op.operation = IsDlgButtonChecked(hwnd, IDC_CHECK_FIX) == BST_CHECKED ? MOUNTMGR_DRIVE_REPAIR : MOUNTMGR_DRIVE_CHECK;
            set_running(operation, TRUE, check_controls, ARRAY_SIZE(check_controls), IDC_CHECK_PROGRESS);
            if (!start_operation(operation)) set_running(operation, FALSE, check_controls, ARRAY_SIZE(check_controls), IDC_CHECK_PROGRESS);
        }
        else break;
        return TRUE;

    case WM_OPERATION_DONE:
        set_running(operation, FALSE, check_controls, ARRAY_SIZE(check_controls), IDC_CHECK_PROGRESS);
        if (operation->err) text = get_failure_text(operation, IDS_CHECK_FAILED);
        else if (operation->result) text = IDS_CHECK_COMPLETE;
        else text = operation->op.operation == MOUNTMGR_DRIVE_CHECK ? IDS_CHECK_ERRORS : IDS_CHECK_NOT_FIXED;
        show_message(hwnd, operation->root, text, IDS_CHECK_TITLE, MB_OK | (operation->err || !operation->result ? MB_ICONEXCLAMATION : MB_ICONINFORMATION));
        if (!operation->err && operation->result) EndDialog(hwnd, 1);
        return TRUE;
    }
    return FALSE;
}

/* ---- the pages of Properties */

struct drive_page
{
    WCHAR root[4];
    ULONGLONG total, free;
};

#define COLOR_USED      RGB(0, 0, 255)
#define COLOR_FREE      RGB(255, 0, 255)
#define COLOR_USED_SIDE RGB(0, 0, 128)
#define COLOR_FREE_SIDE RGB(128, 0, 128)
#define PIE_DEPTH       10

static void fill_box(const DRAWITEMSTRUCT *item, COLORREF color)
{
    HBRUSH brush = CreateSolidBrush(color);

    FillRect(item->hDC, &item->rcItem, brush);
    DeleteObject(brush);
}

/* the free part begins at the left and goes over the top */
static void draw_pie(const DRAWITEMSTRUCT *item, const struct drive_page *page)
{
    const RECT *rc = &item->rcItem;
    int cx = rc->right - rc->left, cy = rc->bottom - rc->top - PIE_DEPTH, x;
    int x_center = rc->left + cx / 2, y_center = rc->top + cy / 2;
    double part = page->total ? (double)page->free / page->total : 0, angle = M_PI - part * 2 * M_PI;
    int x_radial = x_center + (int)(cos(angle) * cx / 2), y_radial = y_center - (int)(sin(angle) * cy / 2);
    HBRUSH used = CreateSolidBrush(COLOR_USED), free_brush = CreateSolidBrush(COLOR_FREE);
    HPEN used_side = CreatePen(PS_SOLID, 1, COLOR_USED_SIDE), free_side = CreatePen(PS_SOLID, 1, COLOR_FREE_SIDE);
    HGDIOBJ old_pen = SelectObject(item->hDC, used_side), old_brush = SelectObject(item->hDC, used);

    /* the front of the disk: free space gets there from the right when it is more than a half */
    for (x = rc->left; x < rc->right; x++)
    {
        double pos = max(-1, min(1, (x - x_center) * 2.0 / cx));
        int y = y_center + (int)(sin(acos(pos)) * cy / 2) - 1;

        if (x == rc->left || x == rc->right - 1) SelectObject(item->hDC, GetStockObject(BLACK_PEN));
        else SelectObject(item->hDC, part > 0.5 && x >= x_radial ? free_side : used_side);
        MoveToEx(item->hDC, x, y, NULL);
        LineTo(item->hDC, x, y + PIE_DEPTH);
        SetPixel(item->hDC, x, y + PIE_DEPTH, RGB(0, 0, 0));
    }

    SelectObject(item->hDC, GetStockObject(BLACK_PEN));
    if (part >= 0.995) SelectObject(item->hDC, free_brush);
    Ellipse(item->hDC, rc->left, rc->top, rc->right, rc->bottom - PIE_DEPTH);
    if (part >= 0.005 && part < 0.995)
    {
        /* Pie draws against the clock */
        SelectObject(item->hDC, free_brush);
        Pie(item->hDC, rc->left, rc->top, rc->right, rc->bottom - PIE_DEPTH, x_radial, y_radial, rc->left, y_center);
    }
    SelectObject(item->hDC, old_brush);
    SelectObject(item->hDC, old_pen);
    DeleteObject(used);
    DeleteObject(free_brush);
    DeleteObject(used_side);
    DeleteObject(free_side);
}

static void set_size(HWND hwnd, UINT id_bytes, UINT id_size, ULONGLONG size)
{
    NUMBERFMTW format = { 0, 0, 3, (WCHAR *)L"", (WCHAR *)L",", 1 };
    WCHAR number[32], bytes[48], text[64], separator[4];

    if (GetLocaleInfoW(LOCALE_USER_DEFAULT, LOCALE_STHOUSAND, separator, ARRAY_SIZE(separator))) format.lpThousandSep = separator;
    swprintf(number, ARRAY_SIZE(number), L"%I64u", size);
    if (!GetNumberFormatW(LOCALE_USER_DEFAULT, 0, number, &format, bytes, ARRAY_SIZE(bytes))) lstrcpyW(bytes, number);
    LoadStringW(shell32_hInstance, IDS_DRIVE_BYTES, text, ARRAY_SIZE(text));
    lstrcatW(bytes, L" ");
    lstrcpynW(bytes + lstrlenW(bytes), text, ARRAY_SIZE(bytes) - lstrlenW(bytes));
    SetDlgItemTextW(hwnd, id_bytes, bytes);
    SetDlgItemTextW(hwnd, id_size, StrFormatByteSizeW(size, text, ARRAY_SIZE(text)));
}

static INT_PTR CALLBACK drive_general_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    struct drive_page *page = (struct drive_page *)GetWindowLongPtrW(hwnd, DWLP_USER);
    const DRAWITEMSTRUCT *item;
    ULARGE_INTEGER available, total;
    WCHAR label[64], fs[32], format[64];
    SHFILEINFOW info;

    switch (msg)
    {
    case WM_INITDIALOG:
        page = (struct drive_page *)((PROPSHEETPAGEW *)lparam)->lParam;
        SetWindowLongPtrW(hwnd, DWLP_USER, (LONG_PTR)page);
        if (GetVolumeInformationW(page->root, label, ARRAY_SIZE(label), NULL, NULL, NULL, fs, ARRAY_SIZE(fs)))
        {
            SetDlgItemTextW(hwnd, IDC_DRIVE_LABEL, label);
            SendDlgItemMessageW(hwnd, IDC_DRIVE_LABEL, EM_LIMITTEXT, wcsicmp(fs, L"NTFS") ? 11 : 32, 0);
            SendDlgItemMessageW(hwnd, IDC_DRIVE_LABEL, EM_SETMODIFY, FALSE, 0);
            SetDlgItemTextW(hwnd, IDC_DRIVE_FS, fs);
        }
        if (SHGetFileInfoW(page->root, 0, &info, sizeof(info), SHGFI_ICON | SHGFI_LARGEICON | SHGFI_TYPENAME))
        {
            SetDlgItemTextW(hwnd, IDC_DRIVE_TYPE, info.szTypeName);
            info.hIcon = (HICON)SendDlgItemMessageW(hwnd, IDC_DRIVE_ICON, STM_SETICON, (WPARAM)info.hIcon, 0);
            if (info.hIcon) DestroyIcon(info.hIcon);
        }
        SendDlgItemMessageW(hwnd, IDC_DRIVE_LABEL, EM_SETREADONLY,
                            GetDriveTypeW(page->root) != DRIVE_REMOVABLE && GetDriveTypeW(page->root) != DRIVE_FIXED, 0);
        if (GetDiskFreeSpaceExW(page->root, &available, &total, NULL))
        {
            page->total = total.QuadPart;
            page->free = min(available.QuadPart, total.QuadPart);
        }
        set_size(hwnd, IDC_DRIVE_USED, IDC_DRIVE_USED_SIZE, page->total - page->free);
        set_size(hwnd, IDC_DRIVE_FREE, IDC_DRIVE_FREE_SIZE, page->free);
        set_size(hwnd, IDC_DRIVE_TOTAL, IDC_DRIVE_TOTAL_SIZE, page->total);
        GetDlgItemTextW(hwnd, IDC_DRIVE_LETTER, format, ARRAY_SIZE(format));
        swprintf(label, ARRAY_SIZE(label), format, page->root[0]);
        SetDlgItemTextW(hwnd, IDC_DRIVE_LETTER, label);
        return TRUE;

    case WM_COMMAND:
        if (wparam == MAKEWPARAM(IDC_DRIVE_LABEL, EN_CHANGE) && SendDlgItemMessageW(hwnd, IDC_DRIVE_LABEL, EM_GETMODIFY, 0, 0))
            SendMessageW(GetParent(hwnd), PSM_CHANGED, (WPARAM)hwnd, 0);
        break;

    case WM_NOTIFY:
        if (((const NMHDR *)lparam)->code != PSN_APPLY) break;
        SetWindowLongPtrW(hwnd, DWLP_MSGRESULT, PSNRET_NOERROR);
        if (!SendDlgItemMessageW(hwnd, IDC_DRIVE_LABEL, EM_GETMODIFY, 0, 0)) return TRUE;
        GetDlgItemTextW(hwnd, IDC_DRIVE_LABEL, label, ARRAY_SIZE(label));
        if (set_drive_label(hwnd, page->root, label)) SendDlgItemMessageW(hwnd, IDC_DRIVE_LABEL, EM_SETMODIFY, FALSE, 0);
        else SetWindowLongPtrW(hwnd, DWLP_MSGRESULT, PSNRET_INVALID_NOCHANGEPAGE);
        return TRUE;

    case WM_DRAWITEM:
        item = (const DRAWITEMSTRUCT *)lparam;
        if (item->CtlID == IDC_DRIVE_USED_BOX) fill_box(item, COLOR_USED);
        else if (item->CtlID == IDC_DRIVE_FREE_BOX) fill_box(item, COLOR_FREE);
        else if (item->CtlID == IDC_DRIVE_PIE) draw_pie(item, page);
        else break;
        return TRUE;

    case WM_DESTROY:
        DestroyIcon((HICON)SendDlgItemMessageW(hwnd, IDC_DRIVE_ICON, STM_SETICON, 0, 0));
        break;
    }
    return FALSE;
}

static INT_PTR CALLBACK drive_tools_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    struct drive_page *page = (struct drive_page *)GetWindowLongPtrW(hwnd, DWLP_USER);

    if (msg == WM_INITDIALOG)
    {
        page = (struct drive_page *)((PROPSHEETPAGEW *)lparam)->lParam;
        SetWindowLongPtrW(hwnd, DWLP_USER, (LONG_PTR)page);
        EnableWindow(GetDlgItem(hwnd, IDC_DRIVE_CHECK), is_external_drive(page->root));
        return TRUE;
    }
    if (msg == WM_COMMAND && LOWORD(wparam) == IDC_DRIVE_CHECK)
    {
        struct operation operation = {0};

        lstrcpyW(operation.root, page->root);
        operation.op.letter = page->root[0];
        show_operation_dialog(hwnd, IDD_CHECK_DISK, check_proc, &operation);
        return TRUE;
    }
    return FALSE;
}

static UINT CALLBACK drive_page_callback(HWND hwnd, UINT msg, PROPSHEETPAGEW *page)
{
    if (msg == PSPCB_RELEASE) free((void *)page->lParam);
    return 1;
}

void add_drive_pages(const WCHAR *root, LPFNADDPROPSHEETPAGE add_page, LPARAM lparam)
{
    static const struct { UINT id; DLGPROC proc; } pages[] =
    {
        { IDD_DRIVE_PROPERTIES, drive_general_proc },
        { IDD_DRIVE_TOOLS, drive_tools_proc },
    };
    PROPSHEETPAGEW page = { sizeof(page), PSP_USECALLBACK };
    HPROPSHEETPAGE handle;
    struct drive_page *data;
    UINT i;

    for (i = 0; i < ARRAY_SIZE(pages); i++)
    {
        if (!(data = calloc(1, sizeof(*data)))) return;
        lstrcpynW(data->root, root, ARRAY_SIZE(data->root));
        page.hInstance = shell32_hInstance;
        page.pszTemplate = MAKEINTRESOURCEW(pages[i].id);
        page.pfnDlgProc = pages[i].proc;
        page.pfnCallback = drive_page_callback;
        page.lParam = (LPARAM)data;
        if (!(handle = CreatePropertySheetPageW(&page))) free(data);
        else add_page(handle, lparam);
    }
}

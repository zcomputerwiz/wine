/*
 * Printer Queue window implementation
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
#include <stdlib.h>

#include "windef.h"
#include "winbase.h"
#include "wingdi.h"
#include "winuser.h"
#include "winspool.h"
#include "commctrl.h"
#include "shlobj.h"

#include "wine/debug.h"
#include "printui_private.h"

WINE_DEFAULT_DEBUG_CHANNEL(printui);

#define QUEUE_REFRESH_TIMER  1
#define QUEUE_REFRESH_MS     3000

static const WCHAR queue_classW[] = L"WinePrintQueue";

struct queue_state
{
    HWND hwnd;
    HWND list;
    HWND status;
    WCHAR printer_name[256];
    BOOL is_paused;
    BOOL in_modal;
};

static void show_cups_error(struct queue_state *qs, const WCHAR *caption, DWORD winerr)
{
    WCHAR base[256], cups_err[PRINTUI_CUPS_ERRMSG_MAX], msg[PRINTUI_CUPS_ERRMSG_MAX + 300];
    int ipp_status = 0;

    __wine_cups_last_error(&ipp_status, cups_err, ARRAY_SIZE(cups_err));
    if (winerr == ERROR_ACCESS_DENIED || ipp_status == 0x0403 || ipp_status == 0x0401)
        LoadStringW(printui_instance, IDS_Q_ADMIN_NEEDED, base, ARRAY_SIZE(base));
    else
        LoadStringW(printui_instance, IDS_Q_OP_FAILED, base, ARRAY_SIZE(base));

    if (cups_err[0])
        swprintf(msg, ARRAY_SIZE(msg), L"%ls\n\n%ls", base, cups_err);
    else
        lstrcpynW(msg, base, ARRAY_SIZE(msg));

    qs->in_modal = TRUE;
    MessageBoxW(qs->hwnd, msg, caption, MB_OK | MB_ICONERROR);
    qs->in_modal = FALSE;
}

static void init_queue_columns(HWND list)
{
    static const struct
    {
        UINT id;
        int width;
    } cols[] =
    {
        { IDS_Q_COL_DOCUMENT,  180 },
        { IDS_Q_COL_STATUS,     80 },
        { IDS_Q_COL_OWNER,      90 },
        { IDS_Q_COL_PAGES,      55 },
        { IDS_Q_COL_SIZE,       75 },
        { IDS_Q_COL_SUBMITTED, 130 },
    };
    LVCOLUMNW lvc;
    WCHAR text[64];
    unsigned int i;

    memset(&lvc, 0, sizeof(lvc));
    lvc.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT;
    lvc.fmt = LVCFMT_LEFT;
    lvc.pszText = text;

    for (i = 0; i < ARRAY_SIZE(cols); i++)
    {
        LoadStringW(printui_instance, cols[i].id, text, ARRAY_SIZE(text));
        lvc.cx = cols[i].width;
        SendMessageW(list, LVM_INSERTCOLUMNW, i, (LPARAM)&lvc);
    }
}

static DWORD get_selected_job_id(struct queue_state *qs)
{
    int sel;
    LVITEMW item;

    sel = SendMessageW(qs->list, LVM_GETNEXTITEM, -1, LVNI_SELECTED);
    if (sel < 0) return 0;

    memset(&item, 0, sizeof(item));
    item.mask = LVIF_PARAM;
    item.iItem = sel;
    if (!SendMessageW(qs->list, LVM_GETITEMW, 0, (LPARAM)&item)) return 0;
    return (DWORD)item.lParam;
}

static void update_queue_menus(struct queue_state *qs)
{
    HMENU menu = GetMenu(qs->hwnd);
    WCHAR def_name[256];
    DWORD def_len = ARRAY_SIZE(def_name);
    BOOL is_default = FALSE;
    BOOL has_sel;

    if (!menu) return;

    if (GetDefaultPrinterW(def_name, &def_len) && !wcsicmp(def_name, qs->printer_name))
        is_default = TRUE;

    CheckMenuItem(menu, IDM_Q_PAUSE_PRINTER, MF_BYCOMMAND | (qs->is_paused ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(menu, IDM_Q_SET_DEFAULT, MF_BYCOMMAND | (is_default ? MF_CHECKED : MF_UNCHECKED));

    has_sel = (get_selected_job_id(qs) != 0);
    EnableMenuItem(menu, IDM_Q_DOC_PAUSE, MF_BYCOMMAND | (has_sel ? MF_ENABLED : MF_GRAYED));
    EnableMenuItem(menu, IDM_Q_DOC_RESUME, MF_BYCOMMAND | (has_sel ? MF_ENABLED : MF_GRAYED));
    EnableMenuItem(menu, IDM_Q_DOC_RESTART, MF_BYCOMMAND | (has_sel ? MF_ENABLED : MF_GRAYED));
    EnableMenuItem(menu, IDM_Q_DOC_CANCEL, MF_BYCOMMAND | (has_sel ? MF_ENABLED : MF_GRAYED));
}

static void refresh_queue(struct queue_state *qs)
{
    HANDLE hprinter = NULL;
    DWORD needed = 0, count = 0, i;
    DWORD selected_job;
    DWORD pstatus = 0;
    PRINTER_INFO_2W *pi2 = NULL;
    JOB_INFO_2W *jobs = NULL;
    WCHAR status_word[64], status_line[256], fmt[128], title[300];
    UINT status_id = IDS_Q_READY;
    LVITEMW item;

    selected_job = get_selected_job_id(qs);

    if (!OpenPrinterW(qs->printer_name, &hprinter, NULL))
    {
        LoadStringW(printui_instance, IDS_Q_OPEN_FAILED, fmt, ARRAY_SIZE(fmt));
        swprintf(status_line, ARRAY_SIZE(status_line), fmt, qs->printer_name);
        SetWindowTextW(qs->status, status_line);
        SendMessageW(qs->list, LVM_DELETEALLITEMS, 0, 0);
        return;
    }

    GetPrinterW(hprinter, 2, NULL, 0, &needed);
    if (needed && (pi2 = malloc(needed)) && GetPrinterW(hprinter, 2, (BYTE *)pi2, needed, &needed))
    {
        pstatus = pi2->Status;
    }
    free(pi2);

    qs->is_paused = !!(pstatus & PRINTER_STATUS_PAUSED);
    if (qs->is_paused) status_id = IDS_Q_PAUSED;
    else if (pstatus & (PRINTER_STATUS_ERROR | PRINTER_STATUS_PAPER_OUT | PRINTER_STATUS_NO_TONER))
        status_id = IDS_Q_ERROR;
    else if (pstatus & PRINTER_STATUS_PRINTING) status_id = IDS_Q_PRINTING;

    if (qs->is_paused)
    {
        LoadStringW(printui_instance, IDS_Q_TITLE_PAUSED, fmt, ARRAY_SIZE(fmt));
        swprintf(title, ARRAY_SIZE(title), fmt, qs->printer_name);
        SetWindowTextW(qs->hwnd, title);
    }
    else
    {
        SetWindowTextW(qs->hwnd, qs->printer_name);
    }

    needed = 0;
    EnumJobsW(hprinter, 0, 1000, 2, NULL, 0, &needed, &count);
    if (needed && (jobs = malloc(needed)))
    {
        if (!EnumJobsW(hprinter, 0, 1000, 2, (BYTE *)jobs, needed, &needed, &count))
            count = 0;
    }
    ClosePrinter(hprinter);

    SendMessageW(qs->list, WM_SETREDRAW, FALSE, 0);
    SendMessageW(qs->list, LVM_DELETEALLITEMS, 0, 0);

    for (i = 0; i < count; i++)
    {
        WCHAR buf[128];
        int idx;

        memset(&item, 0, sizeof(item));
        item.mask = LVIF_TEXT | LVIF_PARAM | LVIF_STATE;
        item.iItem = (int)i;
        item.pszText = jobs[i].pDocument ? jobs[i].pDocument : (WCHAR *)L"";
        item.lParam = (LPARAM)jobs[i].JobId;
        if (selected_job && jobs[i].JobId == selected_job)
        {
            item.state = LVIS_SELECTED | LVIS_FOCUSED;
            item.stateMask = LVIS_SELECTED | LVIS_FOCUSED;
        }
        idx = SendMessageW(qs->list, LVM_INSERTITEMW, 0, (LPARAM)&item);
        if (idx < 0) continue;

        item.mask = LVIF_TEXT;
        item.iItem = idx;

        item.iSubItem = 1;
        item.pszText = jobs[i].pStatus ? jobs[i].pStatus : (WCHAR *)L"";
        SendMessageW(qs->list, LVM_SETITEMW, 0, (LPARAM)&item);

        item.iSubItem = 2;
        item.pszText = jobs[i].pUserName ? jobs[i].pUserName : (WCHAR *)L"";
        SendMessageW(qs->list, LVM_SETITEMW, 0, (LPARAM)&item);

        item.iSubItem = 3;
        if (jobs[i].TotalPages)
        {
            LoadStringW(printui_instance, IDS_Q_PAGES_FMT, fmt, ARRAY_SIZE(fmt));
            swprintf(buf, ARRAY_SIZE(buf), fmt, jobs[i].TotalPages);
            item.pszText = buf;
        }
        else
        {
            item.pszText = (WCHAR *)L"";
        }
        SendMessageW(qs->list, LVM_SETITEMW, 0, (LPARAM)&item);

        item.iSubItem = 4;
        if (jobs[i].Size >= 1024)
        {
            LoadStringW(printui_instance, IDS_Q_SIZE_KB_FMT, fmt, ARRAY_SIZE(fmt));
            swprintf(buf, ARRAY_SIZE(buf), fmt, (jobs[i].Size - 1) / 1024 + 1);
            item.pszText = buf;
        }
        else if (jobs[i].Size > 0)
        {
            LoadStringW(printui_instance, IDS_Q_SIZE_BYTES_FMT, fmt, ARRAY_SIZE(fmt));
            swprintf(buf, ARRAY_SIZE(buf), fmt, jobs[i].Size);
            item.pszText = buf;
        }
        else
        {
            item.pszText = (WCHAR *)L"";
        }
        SendMessageW(qs->list, LVM_SETITEMW, 0, (LPARAM)&item);

        item.iSubItem = 5;
        if (jobs[i].Submitted.wYear)
        {
            SYSTEMTIME local;
            if (!SystemTimeToTzSpecificLocalTime(NULL, &jobs[i].Submitted, &local))
                local = jobs[i].Submitted;
            swprintf(buf, ARRAY_SIZE(buf), L"%04u-%02u-%02u %02u:%02u:%02u",
                     local.wYear, local.wMonth, local.wDay,
                     local.wHour, local.wMinute, local.wSecond);
            item.pszText = buf;
        }
        else
        {
            item.pszText = (WCHAR *)L"";
        }
        SendMessageW(qs->list, LVM_SETITEMW, 0, (LPARAM)&item);
    }

    free(jobs);
    SendMessageW(qs->list, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(qs->list, NULL, TRUE);

    LoadStringW(printui_instance, status_id, status_word, ARRAY_SIZE(status_word));
    LoadStringW(printui_instance, IDS_Q_STATUS_FMT, fmt, ARRAY_SIZE(fmt));
    swprintf(status_line, ARRAY_SIZE(status_line), fmt, count, status_word);
    SetWindowTextW(qs->status, status_line);

    update_queue_menus(qs);
}

static void do_printer_command(struct queue_state *qs, DWORD cmd)
{
    HANDLE hprinter;
    BOOL ok;
    DWORD err = 0;

    if (!OpenPrinterW(qs->printer_name, &hprinter, NULL))
    {
        show_cups_error(qs, qs->printer_name, GetLastError());
        return;
    }

    ok = SetPrinterW(hprinter, 0, NULL, cmd);
    if (!ok) err = GetLastError();
    ClosePrinter(hprinter);

    if (!ok) show_cups_error(qs, qs->printer_name, err);
    refresh_queue(qs);
    {
        LPITEMIDLIST pidl = NULL;
        if (SUCCEEDED(SHGetSpecialFolderLocation(NULL, CSIDL_PRINTERS, &pidl)) && pidl)
        {
            SHChangeNotify(SHCNE_UPDATEDIR, SHCNF_IDLIST, pidl, NULL);
            ILFree(pidl);
        }
    }
}

static void do_job_command(struct queue_state *qs, DWORD cmd)
{
    DWORD job_id = get_selected_job_id(qs);
    HANDLE hprinter;
    BOOL ok;
    DWORD err = 0;

    if (!job_id) return;
    if (!OpenPrinterW(qs->printer_name, &hprinter, NULL))
    {
        show_cups_error(qs, qs->printer_name, GetLastError());
        return;
    }

    ok = SetJobW(hprinter, job_id, 0, NULL, cmd);
    if (!ok) err = GetLastError();
    ClosePrinter(hprinter);

    if (!ok) show_cups_error(qs, qs->printer_name, err);
    refresh_queue(qs);
}

static void layout_queue(struct queue_state *qs, int width, int height)
{
    RECT sr;
    int status_h = 20;

    if (qs->status)
    {
        SendMessageW(qs->status, WM_SIZE, 0, 0);
        GetWindowRect(qs->status, &sr);
        status_h = sr.bottom - sr.top;
    }
    if (qs->list)
        MoveWindow(qs->list, 0, 0, width, max(0, height - status_h), TRUE);
}

static LRESULT CALLBACK queue_wnd_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    struct queue_state *qs = (struct queue_state *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);

    switch (msg)
    {
    case WM_CREATE:
    {
        CREATESTRUCTW *cs = (CREATESTRUCTW *)lparam;
        INITCOMMONCONTROLSEX icc;
        RECT rc;

        qs = cs->lpCreateParams;
        qs->hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)qs);

        icc.dwSize = sizeof(icc);
        icc.dwICC = ICC_LISTVIEW_CLASSES | ICC_BAR_CLASSES;
        InitCommonControlsEx(&icc);

        qs->list = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
                                   WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS,
                                   0, 0, 100, 100, hwnd, (HMENU)(INT_PTR)IDC_QUEUE_LIST, printui_instance, NULL);
        SendMessageW(qs->list, LVM_SETEXTENDEDLISTVIEWSTYLE,
                     LVS_EX_FULLROWSELECT, LVS_EX_FULLROWSELECT);
        init_queue_columns(qs->list);

        qs->status = CreateWindowExW(0, STATUSCLASSNAMEW, L"",
                                     WS_CHILD | WS_VISIBLE | SBARS_SIZEGRIP,
                                     0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_QUEUE_STATUS, printui_instance, NULL);

        GetClientRect(hwnd, &rc);
        layout_queue(qs, rc.right, rc.bottom);
        refresh_queue(qs);
        SetTimer(hwnd, QUEUE_REFRESH_TIMER, QUEUE_REFRESH_MS, NULL);
        return 0;
    }
    case WM_SIZE:
        if (qs) layout_queue(qs, LOWORD(lparam), HIWORD(lparam));
        return 0;
    case WM_TIMER:
        if (qs && wparam == QUEUE_REFRESH_TIMER && !qs->in_modal && IsWindow(hwnd))
            refresh_queue(qs);
        return 0;
    case WM_NOTIFY:
        if (qs)
        {
            NMHDR *nm = (NMHDR *)lparam;
            if (nm->idFrom == IDC_QUEUE_LIST && nm->code == LVN_ITEMCHANGED)
                update_queue_menus(qs);
            else if (nm->idFrom == IDC_QUEUE_LIST && nm->code == LVN_KEYDOWN)
            {
                NMLVKEYDOWN *kd = (NMLVKEYDOWN *)lparam;
                if (kd->wVKey == VK_F5) refresh_queue(qs);
            }
        }
        return 0;
    case WM_INITMENUPOPUP:
        if (qs) update_queue_menus(qs);
        return 0;
    case WM_COMMAND:
        if (!qs) return 0;
        switch (LOWORD(wparam))
        {
        case IDM_Q_PAUSE_PRINTER:
            do_printer_command(qs, qs->is_paused ? PRINTER_CONTROL_RESUME : PRINTER_CONTROL_PAUSE);
            return 0;
        case IDM_Q_CANCEL_ALL:
        {
            WCHAR fmt[256], prompt[512];
            int answer;
            LoadStringW(printui_instance, IDS_Q_CANCEL_ALL_CONFIRM, fmt, ARRAY_SIZE(fmt));
            swprintf(prompt, ARRAY_SIZE(prompt), fmt, qs->printer_name);
            qs->in_modal = TRUE;
            answer = MessageBoxW(hwnd, prompt, qs->printer_name, MB_YESNO | MB_ICONQUESTION);
            qs->in_modal = FALSE;
            if (answer == IDYES)
                do_printer_command(qs, PRINTER_CONTROL_PURGE);
            return 0;
        }
        case IDM_Q_SET_DEFAULT:
            if (!SetDefaultPrinterW(qs->printer_name))
                show_cups_error(qs, qs->printer_name, GetLastError());
            update_queue_menus(qs);
            return 0;
        case IDM_Q_PREFERENCES:
        {
            HANDLE hprinter;
            if (OpenPrinterW(qs->printer_name, &hprinter, NULL))
            {
                qs->in_modal = TRUE;
                DocumentPropertiesW(hwnd, hprinter, NULL, NULL, NULL, DM_IN_PROMPT);
                qs->in_modal = FALSE;
                ClosePrinter(hprinter);
            }
            return 0;
        }
        case IDM_Q_PROPERTIES:
        {
            HANDLE hprinter;
            if (OpenPrinterW(qs->printer_name, &hprinter, NULL))
            {
                qs->in_modal = TRUE;
                PrinterProperties(hwnd, hprinter);
                qs->in_modal = FALSE;
                ClosePrinter(hprinter);
                refresh_queue(qs);
            }
            return 0;
        }
        case IDM_Q_REFRESH:
            refresh_queue(qs);
            return 0;
        case IDM_Q_CLOSE:
            DestroyWindow(hwnd);
            return 0;
        case IDM_Q_DOC_PAUSE:
            do_job_command(qs, JOB_CONTROL_PAUSE);
            return 0;
        case IDM_Q_DOC_RESUME:
            do_job_command(qs, JOB_CONTROL_RESUME);
            return 0;
        case IDM_Q_DOC_RESTART:
            do_job_command(qs, JOB_CONTROL_RESTART);
            return 0;
        case IDM_Q_DOC_CANCEL:
            do_job_command(qs, JOB_CONTROL_CANCEL);
            return 0;
        }
        break;
    case WM_DESTROY:
        KillTimer(hwnd, QUEUE_REFRESH_TIMER);
        PostQuitMessage(0);
        return 0;
    case WM_NCDESTROY:
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        break;
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

void show_printer_queue(HWND parent, const WCHAR *printer_name, int show_cmd)
{
    WNDCLASSW wc;
    struct queue_state *qs;
    HMENU menu;
    HWND hwnd;
    MSG msg;

    if (!printer_name || !printer_name[0]) return;

    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = queue_wnd_proc;
    wc.hInstance = printui_instance;
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = queue_classW;
    RegisterClassW(&wc);

    qs = calloc(1, sizeof(*qs));
    if (!qs) return;
    lstrcpynW(qs->printer_name, printer_name, ARRAY_SIZE(qs->printer_name));

    menu = LoadMenuW(printui_instance, MAKEINTRESOURCEW(IDM_QUEUE_MENU));
    hwnd = CreateWindowExW(0, queue_classW, printer_name,
                           WS_OVERLAPPEDWINDOW,
                           CW_USEDEFAULT, CW_USEDEFAULT, 650, 360,
                           parent, menu, printui_instance, qs);
    if (!hwnd)
    {
        if (menu) DestroyMenu(menu);
        free(qs);
        return;
    }

    ShowWindow(hwnd, show_cmd ? show_cmd : SW_SHOWNORMAL);
    UpdateWindow(hwnd);

    while (GetMessageW(&msg, NULL, 0, 0) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    free(qs);
    /* the module may be unloaded now; it stays while another queue window is open */
    UnregisterClassW(queue_classW, printui_instance);
}

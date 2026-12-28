/*
 * Add Printer Wizard implementation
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

#include "ntstatus.h"
#define WIN32_NO_STATUS
#include "windef.h"
#include "winbase.h"
#include "winternl.h"
#include "wingdi.h"
#include "winuser.h"
#include "winspool.h"
#include "prsht.h"
#include "commctrl.h"
#include "shlobj.h"

#include "wine/debug.h"
#include "printui_private.h"

WINE_DEFAULT_DEBUG_CHANNEL(printui);

#define WM_APP_DISCOVERY_DONE (WM_APP + 1)

struct discover_job
{
    LONG ref;
    volatile LONG cancel;
    HWND dlg;
    struct printui_cups_discovered_printer *printers;
    unsigned int count;
    int has_smb_backend;
    LONG status;
    WCHAR error_msg[PRINTUI_CUPS_ERRMSG_MAX];
};

struct wizard_state
{
    struct printui_cups_discovered_printer *printers;
    unsigned int count;
    int has_smb_backend;
    BOOL use_manual_uri;
    int selected_index;
    struct discover_job *active_job;
    WCHAR uri[512];
    WCHAR name[128];
    WCHAR location[256];
    WCHAR comment[256];
    BOOL make_default;
    BOOL print_test;
};

static BOOL valid_printer_uri(const WCHAR *uri, int has_smb)
{
    const WCHAR *rest = NULL, *p;

    if (!uri || !uri[0]) return FALSE;
    if (!wcsnicmp(uri, L"ipp://", 6)) rest = uri + 6;
    else if (!wcsnicmp(uri, L"ipps://", 7)) rest = uri + 7;
    else if (!wcsnicmp(uri, L"socket://", 9)) rest = uri + 9;
    else if (!wcsnicmp(uri, L"lpd://", 6)) rest = uri + 6;
    else if (!wcsnicmp(uri, L"usb://", 6)) rest = uri + 6;
    else if (has_smb && !wcsnicmp(uri, L"smb://", 6)) rest = uri + 6;
    else return FALSE;

    if (!rest[0]) return FALSE;
    for (p = uri; *p; p++)
    {
        if (*p <= 0x20 || *p == 0x7f) return FALSE;
    }
    return TRUE;
}

static BOOL valid_queue_name(const WCHAR *name)
{
    const WCHAR *p;
    size_t len = 0;

    if (!name || !name[0]) return FALSE;
    for (p = name; *p; p++)
    {
        if (*p <= 0x20 || *p == 0x7f || *p == '/' || *p == '\\' ||
            *p == '#' || *p == ',' || *p == ':' || *p == '?' || *p == '@' || *p == ';')
            return FALSE;
        len++;
    }
    return len < 128;
}

static void init_discover_columns(HWND list)
{
    static const struct
    {
        UINT id;
        int width;
    } cols[] =
    {
        { IDS_WIZ_COL_NAME,  110 },
        { IDS_WIZ_COL_MODEL, 130 },
        { IDS_WIZ_COL_URI,   210 },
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

static void release_discover_job(struct discover_job *job)
{
    if (!job) return;
    if (!InterlockedDecrement(&job->ref))
    {
        free(job->printers);
        free(job);
    }
}

static DWORD WINAPI discovery_thread_proc(void *param)
{
    struct discover_job *job = param;
    unsigned int size = 16 * sizeof(*job->printers);
    unsigned int count = 0;
    int has_smb = 0, ipp_status = 0;
    LONG status;

    for (;;)
    {
        if (InterlockedCompareExchange(&job->cancel, 0, 0))
        {
            release_discover_job(job);
            return 0;
        }
        free(job->printers);
        job->printers = malloc(size);
        if (!job->printers)
        {
            status = STATUS_NO_MEMORY;
            break;
        }
        status = __wine_cups_discover_printers(4000, job->printers, &size, &count,
                                               &has_smb, &ipp_status,
                                               job->error_msg, ARRAY_SIZE(job->error_msg));
        if (status != STATUS_BUFFER_OVERFLOW) break;
    }

    job->count = count;
    job->has_smb_backend = has_smb;
    job->status = status;

    if (!InterlockedCompareExchange(&job->cancel, 0, 0) && IsWindow(job->dlg))
    {
        if (PostMessageW(job->dlg, WM_APP_DISCOVERY_DONE, 0, (LPARAM)job))
            return 0;
    }

    release_discover_job(job);
    return 0;
}

static void cancel_discovery(struct wizard_state *ws)
{
    if (ws->active_job)
    {
        InterlockedExchange(&ws->active_job->cancel, 1);
        release_discover_job(ws->active_job);
        ws->active_job = NULL;
    }
}

static void start_discovery(HWND dlg, struct wizard_state *ws)
{
    HWND list = GetDlgItem(dlg, IDC_WIZ_LIST);
    HWND status_ctrl = GetDlgItem(dlg, IDC_WIZ_STATUS);
    struct discover_job *job;
    WCHAR text[256];
    HANDLE thread;

    cancel_discovery(ws);

    free(ws->printers);
    ws->printers = NULL;
    ws->count = 0;
    ws->selected_index = -1;
    SendMessageW(list, LVM_DELETEALLITEMS, 0, 0);

    LoadStringW(printui_instance, IDS_WIZ_SEARCHING, text, ARRAY_SIZE(text));
    SetWindowTextW(status_ctrl, text);
    EnableWindow(GetDlgItem(dlg, IDC_WIZ_REFRESH), FALSE);

    job = calloc(1, sizeof(*job));
    if (!job)
    {
        EnableWindow(GetDlgItem(dlg, IDC_WIZ_REFRESH), TRUE);
        return;
    }
    job->ref = 2; /* one for wizard_state, one for thread */
    job->dlg = dlg;
    ws->active_job = job;

    thread = CreateThread(NULL, 0, discovery_thread_proc, job, 0, NULL);
    if (!thread)
    {
        ws->active_job = NULL;
        release_discover_job(job);
        release_discover_job(job);
        EnableWindow(GetDlgItem(dlg, IDC_WIZ_REFRESH), TRUE);
        return;
    }
    CloseHandle(thread);
}

static void finish_discovery(HWND dlg, struct wizard_state *ws, struct discover_job *job)
{
    HWND list = GetDlgItem(dlg, IDC_WIZ_LIST);
    HWND status_ctrl = GetDlgItem(dlg, IDC_WIZ_STATUS);
    WCHAR text[256], fmt[128];
    unsigned int i;

    if (job != ws->active_job)
    {
        release_discover_job(job);
        return;
    }

    ws->active_job = NULL;
    release_discover_job(job);   /* active_job's; the message has its own */
    ws->has_smb_backend = job->has_smb_backend;
    EnableWindow(GetDlgItem(dlg, IDC_WIZ_REFRESH), !ws->use_manual_uri);
    SendMessageW(list, LVM_DELETEALLITEMS, 0, 0);

    if (job->status == STATUS_NOT_SUPPORTED || job->status == STATUS_DLL_NOT_FOUND)
    {
        LoadStringW(printui_instance, IDS_WIZ_NO_CUPS, text, ARRAY_SIZE(text));
        SetWindowTextW(status_ctrl, text);
        release_discover_job(job);
        return;
    }

    if (job->status != 0)
    {
        if (job->error_msg[0]) SetWindowTextW(status_ctrl, job->error_msg);
        else
        {
            LoadStringW(printui_instance, IDS_WIZ_NONE_FOUND, text, ARRAY_SIZE(text));
            SetWindowTextW(status_ctrl, text);
        }
        release_discover_job(job);
        return;
    }

    free(ws->printers);
    ws->printers = job->printers;
    job->printers = NULL;
    ws->count = job->count;
    release_discover_job(job);

    for (i = 0; i < ws->count; i++)
    {
        LVITEMW item;
        int idx;

        memset(&item, 0, sizeof(item));
        item.mask = LVIF_TEXT | LVIF_PARAM;
        item.iItem = (int)i;
        item.pszText = ws->printers[i].name;
        item.lParam = (LPARAM)i;
        idx = SendMessageW(list, LVM_INSERTITEMW, 0, (LPARAM)&item);
        if (idx < 0) continue;

        item.mask = LVIF_TEXT;
        item.iItem = idx;
        item.iSubItem = 1;
        item.pszText = ws->printers[i].make_and_model;
        SendMessageW(list, LVM_SETITEMW, 0, (LPARAM)&item);

        item.iSubItem = 2;
        item.pszText = ws->printers[i].device_uri;
        SendMessageW(list, LVM_SETITEMW, 0, (LPARAM)&item);
    }

    if (ws->count)
    {
        LoadStringW(printui_instance, IDS_WIZ_FOUND_FMT, fmt, ARRAY_SIZE(fmt));
        swprintf(text, ARRAY_SIZE(text), fmt, ws->count);
    }
    else
    {
        LoadStringW(printui_instance, IDS_WIZ_NONE_FOUND, text, ARRAY_SIZE(text));
    }
    SetWindowTextW(status_ctrl, text);
}

static void print_test_page(HWND hwnd, const WCHAR *printer_name)
{
    WCHAR doc_name[64], title[128], msg[256], fmt[256];
    DOCINFOW di;
    HDC hdc;
    DWORD err;

    LoadStringW(printui_instance, IDS_WIZ_TITLE, title, ARRAY_SIZE(title));
    LoadStringW(printui_instance, IDS_WIZ_TEST_DOC, doc_name, ARRAY_SIZE(doc_name));

    hdc = CreateDCW(L"WINSPOOL", printer_name, NULL, NULL);
    if (!hdc)
    {
        err = GetLastError();
        LoadStringW(printui_instance, IDS_WIZ_TEST_FAILED, fmt, ARRAY_SIZE(fmt));
        swprintf(msg, ARRAY_SIZE(msg), fmt, err);
        MessageBoxW(hwnd, msg, title, MB_OK | MB_ICONWARNING);
        return;
    }

    memset(&di, 0, sizeof(di));
    di.cbSize = sizeof(di);
    di.lpszDocName = doc_name;
    if (StartDocW(hdc, &di) > 0 && StartPage(hdc) > 0)
    {
        TextOutW(hdc, 100, 100, doc_name, wcslen(doc_name));
        TextOutW(hdc, 100, 180, printer_name, wcslen(printer_name));
        if (EndPage(hdc) <= 0 || EndDoc(hdc) <= 0)
        {
            err = GetLastError();
            AbortDoc(hdc);
            LoadStringW(printui_instance, IDS_WIZ_TEST_FAILED, fmt, ARRAY_SIZE(fmt));
            swprintf(msg, ARRAY_SIZE(msg), fmt, err);
            MessageBoxW(hwnd, msg, title, MB_OK | MB_ICONWARNING);
        }
    }
    else
    {
        err = GetLastError();
        AbortDoc(hdc);
        LoadStringW(printui_instance, IDS_WIZ_TEST_FAILED, fmt, ARRAY_SIZE(fmt));
        swprintf(msg, ARRAY_SIZE(msg), fmt, err);
        MessageBoxW(hwnd, msg, title, MB_OK | MB_ICONWARNING);
    }
    DeleteDC(hdc);
}

static INT_PTR CALLBACK discover_page_proc(HWND dlg, UINT msg, WPARAM wparam, LPARAM lparam)
{
    struct wizard_state *ws;

    switch (msg)
    {
    case WM_INITDIALOG:
    {
        PROPSHEETPAGEW *psp = (PROPSHEETPAGEW *)lparam;
        HWND list = GetDlgItem(dlg, IDC_WIZ_LIST);

        ws = (struct wizard_state *)psp->lParam;
        SetWindowLongPtrW(dlg, DWLP_USER, (LONG_PTR)ws);
        SendMessageW(list, LVM_SETEXTENDEDLISTVIEWSTYLE,
                     LVS_EX_FULLROWSELECT, LVS_EX_FULLROWSELECT);
        init_discover_columns(list);
        CheckRadioButton(dlg, IDC_WIZ_RADIO_DISCOVER, IDC_WIZ_RADIO_URI, IDC_WIZ_RADIO_DISCOVER);
        start_discovery(dlg, ws);
        return TRUE;
    }
    case WM_APP_DISCOVERY_DONE:
        ws = (struct wizard_state *)GetWindowLongPtrW(dlg, DWLP_USER);
        if (ws) finish_discovery(dlg, ws, (struct discover_job *)lparam);
        else release_discover_job((struct discover_job *)lparam);
        return TRUE;
    case WM_DESTROY:
        ws = (struct wizard_state *)GetWindowLongPtrW(dlg, DWLP_USER);
        if (ws) cancel_discovery(ws);
        SetWindowLongPtrW(dlg, DWLP_USER, 0);
        return TRUE;
    case WM_COMMAND:
        ws = (struct wizard_state *)GetWindowLongPtrW(dlg, DWLP_USER);
        if (!ws) return FALSE;
        switch (LOWORD(wparam))
        {
        case IDC_WIZ_REFRESH:
            start_discovery(dlg, ws);
            return TRUE;
        case IDC_WIZ_RADIO_DISCOVER:
            ws->use_manual_uri = FALSE;
            EnableWindow(GetDlgItem(dlg, IDC_WIZ_LIST), TRUE);
            EnableWindow(GetDlgItem(dlg, IDC_WIZ_REFRESH), !ws->active_job);
            return TRUE;
        case IDC_WIZ_RADIO_URI:
            ws->use_manual_uri = TRUE;
            EnableWindow(GetDlgItem(dlg, IDC_WIZ_LIST), FALSE);
            EnableWindow(GetDlgItem(dlg, IDC_WIZ_REFRESH), FALSE);
            return TRUE;
        }
        break;
    case WM_NOTIFY:
    {
        NMHDR *nm = (NMHDR *)lparam;
        ws = (struct wizard_state *)GetWindowLongPtrW(dlg, DWLP_USER);
        if (!ws) return FALSE;
        switch (nm->code)
        {
        case PSN_SETACTIVE:
            PostMessageW(GetParent(dlg), PSM_SETWIZBUTTONS, 0, PSWIZB_NEXT);
            return TRUE;
        case PSN_WIZNEXT:
            if (!ws->use_manual_uri)
            {
                int sel = SendMessageW(GetDlgItem(dlg, IDC_WIZ_LIST), LVM_GETNEXTITEM, -1, LVNI_SELECTED);
                if (sel < 0 || (unsigned int)sel >= ws->count)
                {
                    WCHAR title[128], text[256];
                    LoadStringW(printui_instance, IDS_WIZ_TITLE, title, ARRAY_SIZE(title));
                    LoadStringW(printui_instance, IDS_WIZ_SELECT_PRINTER, text, ARRAY_SIZE(text));
                    MessageBoxW(dlg, text, title, MB_OK | MB_ICONWARNING);
                    SetWindowLongPtrW(dlg, DWLP_MSGRESULT, -1);
                    return TRUE;
                }
                ws->selected_index = sel;
                lstrcpynW(ws->uri, ws->printers[sel].device_uri, ARRAY_SIZE(ws->uri));
                lstrcpynW(ws->name, ws->printers[sel].name, ARRAY_SIZE(ws->name));
                lstrcpynW(ws->location, ws->printers[sel].location, ARRAY_SIZE(ws->location));
                lstrcpynW(ws->comment, ws->printers[sel].info, ARRAY_SIZE(ws->comment));
            }
            else
            {
                ws->selected_index = -1;
            }
            return TRUE;
        }
        break;
    }
    }
    return FALSE;
}

static INT_PTR CALLBACK details_page_proc(HWND dlg, UINT msg, WPARAM wparam, LPARAM lparam)
{
    struct wizard_state *ws;

    switch (msg)
    {
    case WM_INITDIALOG:
    {
        PROPSHEETPAGEW *psp = (PROPSHEETPAGEW *)lparam;
        ws = (struct wizard_state *)psp->lParam;
        SetWindowLongPtrW(dlg, DWLP_USER, (LONG_PTR)ws);
        return TRUE;
    }
    case WM_NOTIFY:
    {
        NMHDR *nm = (NMHDR *)lparam;
        ws = (struct wizard_state *)GetWindowLongPtrW(dlg, DWLP_USER);
        if (!ws) return FALSE;
        switch (nm->code)
        {
        case PSN_SETACTIVE:
        {
            WCHAR hint[256];
            LoadStringW(printui_instance,
                        ws->has_smb_backend ? IDS_WIZ_URI_HINT_SMB : IDS_WIZ_URI_HINT_BASE,
                        hint, ARRAY_SIZE(hint));
            SetDlgItemTextW(dlg, IDC_WIZ_URI_HINT, hint);
            SetDlgItemTextW(dlg, IDC_WIZ_URI, ws->uri);
            SetDlgItemTextW(dlg, IDC_WIZ_NAME, ws->name);
            SetDlgItemTextW(dlg, IDC_WIZ_LOCATION, ws->location);
            SetDlgItemTextW(dlg, IDC_WIZ_COMMENT, ws->comment);
            SendDlgItemMessageW(dlg, IDC_WIZ_URI, EM_SETREADONLY, !ws->use_manual_uri, 0);
            PostMessageW(GetParent(dlg), PSM_SETWIZBUTTONS, 0, PSWIZB_BACK | PSWIZB_FINISH);
            return TRUE;
        }
        case PSN_WIZFINISH:
        {
            WCHAR title[128], msg_buf[PRINTUI_CUPS_ERRMSG_MAX + 300], base[256], fmt[128];
            WCHAR err_msg[PRINTUI_CUPS_ERRMSG_MAX];
            int ipp_status = 0;
            LONG status;

            LoadStringW(printui_instance, IDS_WIZ_TITLE, title, ARRAY_SIZE(title));
            GetDlgItemTextW(dlg, IDC_WIZ_URI, ws->uri, ARRAY_SIZE(ws->uri));
            GetDlgItemTextW(dlg, IDC_WIZ_NAME, ws->name, ARRAY_SIZE(ws->name));
            GetDlgItemTextW(dlg, IDC_WIZ_LOCATION, ws->location, ARRAY_SIZE(ws->location));
            GetDlgItemTextW(dlg, IDC_WIZ_COMMENT, ws->comment, ARRAY_SIZE(ws->comment));
            ws->make_default = (IsDlgButtonChecked(dlg, IDC_WIZ_DEFAULT) == BST_CHECKED);
            ws->print_test = (IsDlgButtonChecked(dlg, IDC_WIZ_TESTPAGE) == BST_CHECKED);

            /* an address that CUPS found is taken as it is, whatever its kind (dnssd://...) */
            if (!ws->uri[0] || (ws->use_manual_uri && !valid_printer_uri(ws->uri, ws->has_smb_backend)))
            {
                LoadStringW(printui_instance, IDS_WIZ_BAD_URI, base, ARRAY_SIZE(base));
                MessageBoxW(dlg, base, title, MB_OK | MB_ICONWARNING);
                SetWindowLongPtrW(dlg, DWLP_MSGRESULT, TRUE);
                return TRUE;
            }
            if (!valid_queue_name(ws->name))
            {
                LoadStringW(printui_instance, IDS_WIZ_BAD_NAME, base, ARRAY_SIZE(base));
                MessageBoxW(dlg, base, title, MB_OK | MB_ICONWARNING);
                SetWindowLongPtrW(dlg, DWLP_MSGRESULT, TRUE);
                return TRUE;
            }

            err_msg[0] = 0;
            status = __wine_cups_add_printer(ws->name, ws->uri, ws->comment, ws->location,
                                             L"everywhere", ws->make_default,
                                             &ipp_status, err_msg, ARRAY_SIZE(err_msg));
            if (status != 0)
            {
                if (status == STATUS_ACCESS_DENIED || ipp_status == 0x0403 || ipp_status == 0x0401)
                    LoadStringW(printui_instance, IDS_WIZ_ADMIN_NEEDED, base, ARRAY_SIZE(base));
                else
                    LoadStringW(printui_instance, IDS_WIZ_ADD_FAILED, base, ARRAY_SIZE(base));

                if (err_msg[0])
                    swprintf(msg_buf, ARRAY_SIZE(msg_buf), L"%ls\n\n%ls", base, err_msg);
                else
                    lstrcpynW(msg_buf, base, ARRAY_SIZE(msg_buf));

                MessageBoxW(dlg, msg_buf, title, MB_OK | MB_ICONERROR);
                SetWindowLongPtrW(dlg, DWLP_MSGRESULT, TRUE);
                return TRUE;
            }

            {
                LPITEMIDLIST pidl = NULL;
                if (SUCCEEDED(SHGetSpecialFolderLocation(NULL, CSIDL_PRINTERS, &pidl)) && pidl)
                {
                    SHChangeNotify(SHCNE_UPDATEDIR, SHCNF_IDLIST, pidl, NULL);
                    ILFree(pidl);
                }
            }
            LoadStringW(printui_instance, IDS_WIZ_ADDED_FMT, fmt, ARRAY_SIZE(fmt));
            swprintf(msg_buf, ARRAY_SIZE(msg_buf), fmt, ws->name);
            MessageBoxW(dlg, msg_buf, title, MB_OK | MB_ICONINFORMATION);

            if (ws->print_test)
                print_test_page(dlg, ws->name);
            return TRUE;
        }
        }
        break;
    }
    }
    return FALSE;
}

void show_add_printer_wizard(HWND parent)
{
    struct wizard_state ws;
    INITCOMMONCONTROLSEX icc;
    PROPSHEETPAGEW pages[2];
    PROPSHEETHEADERW psh;
    WCHAR title[128];
    WCHAR disc_title[128], disc_sub[256];
    WCHAR det_title[128], det_sub[256];

    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_LISTVIEW_CLASSES;
    InitCommonControlsEx(&icc);

    memset(&ws, 0, sizeof(ws));
    ws.selected_index = -1;

    LoadStringW(printui_instance, IDS_WIZ_TITLE, title, ARRAY_SIZE(title));
    LoadStringW(printui_instance, IDS_WIZ_DISC_TITLE, disc_title, ARRAY_SIZE(disc_title));
    LoadStringW(printui_instance, IDS_WIZ_DISC_SUBTITLE, disc_sub, ARRAY_SIZE(disc_sub));
    LoadStringW(printui_instance, IDS_WIZ_DET_TITLE, det_title, ARRAY_SIZE(det_title));
    LoadStringW(printui_instance, IDS_WIZ_DET_SUBTITLE, det_sub, ARRAY_SIZE(det_sub));

    memset(pages, 0, sizeof(pages));
    pages[0].dwSize = sizeof(pages[0]);
    pages[0].dwFlags = PSP_DEFAULT | PSP_USETITLE | PSP_USEHEADERTITLE | PSP_USEHEADERSUBTITLE;
    pages[0].hInstance = printui_instance;
    pages[0].pszTemplate = MAKEINTRESOURCEW(IDD_WIZ_DISCOVER);
    pages[0].pfnDlgProc = discover_page_proc;
    pages[0].pszTitle = title;    /* a page of a wizard has no title of the wizard otherwise */
    pages[0].pszHeaderTitle = disc_title;
    pages[0].pszHeaderSubTitle = disc_sub;
    pages[0].lParam = (LPARAM)&ws;

    pages[1].dwSize = sizeof(pages[1]);
    pages[1].dwFlags = PSP_DEFAULT | PSP_USETITLE | PSP_USEHEADERTITLE | PSP_USEHEADERSUBTITLE;
    pages[1].hInstance = printui_instance;
    pages[1].pszTemplate = MAKEINTRESOURCEW(IDD_WIZ_DETAILS);
    pages[1].pfnDlgProc = details_page_proc;
    pages[1].pszTitle = title;
    pages[1].pszHeaderTitle = det_title;
    pages[1].pszHeaderSubTitle = det_sub;
    pages[1].lParam = (LPARAM)&ws;

    memset(&psh, 0, sizeof(psh));
    psh.dwSize = sizeof(psh);
    psh.dwFlags = PSH_PROPSHEETPAGE | PSH_WIZARD97_NEW | PSH_NOAPPLYNOW;
    psh.hwndParent = parent;
    psh.hInstance = printui_instance;
    psh.pszCaption = title;
    psh.nPages = ARRAY_SIZE(pages);
    psh.ppsp = pages;

    PropertySheetW(&psh);
    cancel_discovery(&ws);
    free(ws.printers);
}

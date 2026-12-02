/*
 * Implementation of the Microsoft Installer (msi.dll) basic UI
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

#include "windef.h"
#include "winbase.h"
#include "winerror.h"
#include "wingdi.h"
#include "winuser.h"
#include "commctrl.h"
#include "msi.h"
#include "msidefs.h"

#include "wine/debug.h"

#include "msipriv.h"
#include "resource.h"

WINE_DEFAULT_DEBUG_CHANNEL(msi);

#define BASIC_UI_CLASS L"MsiBasicUIClass"
#define BASIC_UI_PROGRESS_RANGE 1000

#define BASIC_UI_CLIENT_W  330
#define BASIC_UI_CLIENT_H  100
#define BASIC_UI_MARGIN     11
#define BASIC_UI_TEXT_H     16
#define BASIC_UI_TEXT_GAP    8
#define BASIC_UI_BAR_H      18
#define BASIC_UI_BTN_W      75
#define BASIC_UI_BTN_H      23

struct msi_basic_ui
{
    HWND hwnd;
    HWND status_text;
    HWND progress_bar;
    HWND cancel_btn;
    HFONT font;
    DWORD thread_id;
    ULONGLONG progress_total;
    ULONGLONG progress_pos;
    DWORD action_step;
    BOOL action_advance;
    BOOL progress_backward;
    BOOL progress_script;
    BOOL cancel_hidden;
    BOOL cancel_shown;
    BOOL cancelled;
};

static BOOL basic_ui_class_registered;

static INT scale_dpi( INT val, INT dpi )
{
    return MulDiv( val, dpi, 96 );
}

static void basic_ui_request_cancel( struct msi_basic_ui *ui )
{
    if (!ui || ui->cancel_hidden || !ui->cancel_shown || ui->cancelled)
        return;

    ui->cancelled = TRUE;
    if (ui->cancel_btn)
        EnableWindow( ui->cancel_btn, FALSE );
    if (ui->hwnd)
        EnableMenuItem( GetSystemMenu( ui->hwnd, FALSE ), SC_CLOSE, MF_BYCOMMAND | MF_GRAYED );
}

static LRESULT CALLBACK basic_ui_wndproc( HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam )
{
    struct msi_basic_ui *ui;

    if (msg == WM_NCCREATE)
    {
        CREATESTRUCTW *cs = (CREATESTRUCTW *)lParam;
        SetWindowLongPtrW( hwnd, GWLP_USERDATA, (LONG_PTR)cs->lpCreateParams );
        return DefWindowProcW( hwnd, msg, wParam, lParam );
    }

    ui = (struct msi_basic_ui *)GetWindowLongPtrW( hwnd, GWLP_USERDATA );

    switch (msg)
    {
    case WM_COMMAND:
        if (LOWORD(wParam) == IDCANCEL && HIWORD(wParam) == BN_CLICKED)
        {
            basic_ui_request_cancel( ui );
            return 0;
        }
        break;
    case WM_CLOSE:
        basic_ui_request_cancel( ui );
        return 0;
    case WM_DESTROY:
        if (ui)
        {
            ui->hwnd = NULL;
            ui->status_text = NULL;
            ui->progress_bar = NULL;
            ui->cancel_btn = NULL;
        }
        return 0;
    }

    return DefWindowProcW( hwnd, msg, wParam, lParam );
}

static BOOL basic_ui_register_class( void )
{
    WNDCLASSW cls;

    if (basic_ui_class_registered)
        return TRUE;

    memset( &cls, 0, sizeof(cls) );
    cls.lpfnWndProc   = basic_ui_wndproc;
    cls.hInstance     = msi_hInstance;
    cls.hIcon         = LoadIconW( 0, (const WCHAR *)IDI_APPLICATION );
    cls.hCursor       = LoadCursorW( 0, (const WCHAR *)IDC_ARROW );
    cls.hbrBackground = (HBRUSH)(COLOR_3DFACE + 1);
    cls.lpszClassName = BASIC_UI_CLASS;

    if (!RegisterClassW( &cls ) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return FALSE;

    basic_ui_class_registered = TRUE;
    return TRUE;
}

void msi_basic_ui_unregister_class( void )
{
    if (basic_ui_class_registered)
    {
        UnregisterClassW( BASIC_UI_CLASS, msi_hInstance );
        basic_ui_class_registered = FALSE;
    }
}

static void basic_ui_pump_messages( struct msi_basic_ui *ui )
{
    MSG msg;

    if (!ui || !ui->hwnd || ui->thread_id != GetCurrentThreadId())
        return;

    while (PeekMessageW( &msg, NULL, 0, 0, PM_REMOVE ))
    {
        if (msg.message == WM_QUIT)
        {
            PostQuitMessage( (int)msg.wParam );
            break;
        }
        if (ui->hwnd && IsDialogMessageW( ui->hwnd, &msg ))
            continue;
        TranslateMessage( &msg );
        DispatchMessageW( &msg );
    }
}

static struct msi_basic_ui *basic_ui_ensure_created( MSIPACKAGE *package )
{
    INITCOMMONCONTROLSEX icc;
    struct msi_basic_ui *ui;
    WCHAR default_title[128], cancel_text[64];
    WCHAR *product_name;
    const WCHAR *title;
    DWORD style, exstyle, btn_style;
    INT dpi_x = 96, dpi_y = 96;
    INT client_w, client_h, margin_x, margin_y, content_w;
    INT text_h, bar_y, bar_h, btn_w, btn_h, btn_x, btn_y;
    INT win_w, win_h, win_x, win_y;
    LOGFONTW lf;
    RECT rc, work;
    HDC hdc;

    if (package->basic_ui)
        return package->basic_ui;

    if (!(ui = calloc( 1, sizeof(*ui) )))
        return NULL;

    ui->cancel_hidden = !!(package->ui_level & INSTALLUILEVEL_HIDECANCEL);
    ui->cancel_shown = !ui->cancel_hidden;
    ui->thread_id = GetCurrentThreadId();
    package->basic_ui = ui;

    if (!basic_ui_register_class())
        return ui;

    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_PROGRESS_CLASS;
    InitCommonControlsEx( &icc );

    if ((hdc = GetDC( NULL )))
    {
        dpi_x = GetDeviceCaps( hdc, LOGPIXELSX );
        dpi_y = GetDeviceCaps( hdc, LOGPIXELSY );
        ReleaseDC( NULL, hdc );
    }
    if (dpi_x <= 0) dpi_x = 96;
    if (dpi_y <= 0) dpi_y = 96;

    client_w = scale_dpi( BASIC_UI_CLIENT_W, dpi_x );
    client_h = scale_dpi( BASIC_UI_CLIENT_H, dpi_y );
    margin_x = scale_dpi( BASIC_UI_MARGIN, dpi_x );
    margin_y = scale_dpi( BASIC_UI_MARGIN, dpi_y );
    content_w = client_w - 2 * margin_x;
    text_h = scale_dpi( BASIC_UI_TEXT_H, dpi_y );
    bar_y = margin_y + text_h + scale_dpi( BASIC_UI_TEXT_GAP, dpi_y );
    bar_h = scale_dpi( BASIC_UI_BAR_H, dpi_y );
    btn_w = scale_dpi( BASIC_UI_BTN_W, dpi_x );
    btn_h = scale_dpi( BASIC_UI_BTN_H, dpi_y );
    btn_x = client_w - margin_x - btn_w;
    btn_y = client_h - margin_y - btn_h;

    style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
    exstyle = WS_EX_DLGMODALFRAME;
    SetRect( &rc, 0, 0, client_w, client_h );
    AdjustWindowRectEx( &rc, style, FALSE, exstyle );
    win_w = rc.right - rc.left;
    win_h = rc.bottom - rc.top;

    if (!SystemParametersInfoW( SPI_GETWORKAREA, 0, &work, 0 ))
    {
        work.left = 0;
        work.top = 0;
        work.right = GetSystemMetrics( SM_CXSCREEN );
        work.bottom = GetSystemMetrics( SM_CYSCREEN );
    }
    win_x = work.left + (work.right - work.left - win_w) / 2;
    win_y = work.top + (work.bottom - work.top - win_h) / 2;

    product_name = msi_dup_property( package->db, INSTALLPROPERTY_PRODUCTNAMEW );
    if (product_name && *product_name)
        title = product_name;
    else
    {
        if (!LoadStringW( msi_hInstance, IDS_WINDOWS_INSTALLER, default_title, ARRAY_SIZE(default_title) ))
            lstrcpyW( default_title, L"Windows Installer" );
        title = default_title;
    }

    ui->hwnd = CreateWindowExW( exstyle, BASIC_UI_CLASS, title, style,
                                win_x, win_y, win_w, win_h,
                                gUIhwnd, NULL, msi_hInstance, ui );
    free( product_name );
    if (!ui->hwnd)
    {
        WARN( "failed to create basic UI window (%lu)\n", GetLastError() );
        return ui;
    }

    memset( &lf, 0, sizeof(lf) );
    lf.lfHeight = -MulDiv( 8, dpi_y, 72 );
    lf.lfWeight = FW_NORMAL;
    lf.lfCharSet = DEFAULT_CHARSET;
    lstrcpyW( lf.lfFaceName, L"MS Shell Dlg 2" );
    ui->font = CreateFontIndirectW( &lf );

    ui->status_text = CreateWindowExW( 0, L"STATIC", L"",
                                       WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX | SS_ENDELLIPSIS,
                                       margin_x, margin_y, content_w, text_h,
                                       ui->hwnd, NULL, msi_hInstance, NULL );
    if (ui->status_text && ui->font)
        SendMessageW( ui->status_text, WM_SETFONT, (WPARAM)ui->font, FALSE );

    ui->progress_bar = CreateWindowExW( 0, PROGRESS_CLASSW, NULL,
                                        WS_CHILD | WS_VISIBLE,
                                        margin_x, bar_y, content_w, bar_h,
                                        ui->hwnd, NULL, msi_hInstance, NULL );
    if (ui->progress_bar)
        SendMessageW( ui->progress_bar, PBM_SETRANGE32, 0, BASIC_UI_PROGRESS_RANGE );

    if (!LoadStringW( msi_hInstance, IDS_CANCEL, cancel_text, ARRAY_SIZE(cancel_text) ))
        lstrcpyW( cancel_text, L"Cancel" );

    btn_style = WS_CHILD | BS_PUSHBUTTON | WS_TABSTOP;
    if (ui->cancel_shown)
        btn_style |= WS_VISIBLE;

    ui->cancel_btn = CreateWindowExW( 0, L"BUTTON", cancel_text, btn_style,
                                      btn_x, btn_y, btn_w, btn_h,
                                      ui->hwnd, (HMENU)(INT_PTR)IDCANCEL, msi_hInstance, NULL );
    if (ui->cancel_btn && ui->font)
        SendMessageW( ui->cancel_btn, WM_SETFONT, (WPARAM)ui->font, FALSE );

    if (!ui->cancel_shown)
        EnableMenuItem( GetSystemMenu( ui->hwnd, FALSE ), SC_CLOSE, MF_BYCOMMAND | MF_GRAYED );

    ShowWindow( ui->hwnd, SW_SHOW );
    UpdateWindow( ui->hwnd );

    return ui;
}

static void basic_ui_update_bar( struct msi_basic_ui *ui )
{
    int pos = 0;

    if (!ui || !ui->progress_bar)
        return;

    if (ui->progress_script)
        pos = 0;
    else if (ui->progress_total > 0)
        pos = (int)((ui->progress_pos * BASIC_UI_PROGRESS_RANGE) / ui->progress_total);
    else if (ui->progress_backward)
        pos = BASIC_UI_PROGRESS_RANGE;

    SendMessageW( ui->progress_bar, PBM_SETPOS, pos, 0 );
}

static void basic_ui_advance_progress( struct msi_basic_ui *ui, DWORD ticks )
{
    if (!ui || ui->progress_script)
        return;

    if (ui->progress_backward)
    {
        if (ticks >= ui->progress_pos)
            ui->progress_pos = 0;
        else
            ui->progress_pos -= ticks;
    }
    else
    {
        ui->progress_pos += ticks;
        if (ui->progress_pos > ui->progress_total)
            ui->progress_pos = ui->progress_total;
    }

    basic_ui_update_bar( ui );
}

static void basic_ui_handle_progress( struct msi_basic_ui *ui, MSIRECORD *record )
{
    int msg_type, val2, val3, val4;
    DWORD ticks;

    msg_type = MSI_RecordGetInteger( record, 1 );
    if (msg_type == MSI_NULL_INTEGER)
        return;

    val2 = MSI_RecordGetInteger( record, 2 );
    val3 = MSI_RecordGetInteger( record, 3 );
    val4 = MSI_RecordGetInteger( record, 4 );
    ticks = (val2 == MSI_NULL_INTEGER || val2 < 0) ? 0 : (DWORD)val2;

    TRACE( "progress: type %d ticks %lu val3 %d val4 %d\n", msg_type, ticks, val3, val4 );

    switch (msg_type)
    {
    case 0: /* master reset */
        ui->progress_total = ticks;
        ui->progress_backward = (val3 == 1);
        ui->progress_script = (val4 == 1);
        ui->action_advance = FALSE;
        ui->action_step = 0;
        if (ui->progress_script)
            ui->progress_pos = 0;
        else if (ui->progress_backward)
            ui->progress_pos = ui->progress_total;
        else
            ui->progress_pos = 0;
        basic_ui_update_bar( ui );
        break;
    case 1: /* action info */
        if (val3 == 1)
        {
            ui->action_advance = TRUE;
            ui->action_step = ticks;
        }
        else
        {
            ui->action_advance = FALSE;
            ui->action_step = 0;
        }
        break;
    case 2: /* progress report */
        basic_ui_advance_progress( ui, ticks );
        break;
    case 3: /* add ticks to total */
        ui->progress_total += ticks;
        basic_ui_update_bar( ui );
        break;
    default:
        FIXME( "unknown progress message %d\n", msg_type );
        break;
    }
}

static void basic_ui_set_cancel_visible( struct msi_basic_ui *ui, BOOL show )
{
    if (!ui || ui->cancel_hidden)
        return;

    ui->cancel_shown = show;
    if (ui->cancel_btn)
        ShowWindow( ui->cancel_btn, show ? SW_SHOW : SW_HIDE );
    if (ui->hwnd)
        EnableMenuItem( GetSystemMenu( ui->hwnd, FALSE ), SC_CLOSE,
                        MF_BYCOMMAND | ((show && !ui->cancelled) ? MF_ENABLED : MF_GRAYED) );
}

static INT basic_ui_return_code( MSIPACKAGE *package, struct msi_basic_ui *ui )
{
    if (ui && ui->cancelled && !package->need_rollback && package->script != SCRIPT_ROLLBACK)
        return IDCANCEL;
    return IDOK;
}

HWND msi_basic_ui_get_hwnd( MSIPACKAGE *package )
{
    if (!package || !package->basic_ui)
        return NULL;
    return package->basic_ui->hwnd;
}

void msi_basic_ui_end_dialog( MSIPACKAGE *package, UINT rc, BOOL uninstall )
{
    INSTALLUILEVEL level;
    WCHAR default_title[128], fmt[256];
    WCHAR *product_name, *text;
    const WCHAR *name, *title;
    UINT str_id, mb_flags;
    HWND owner;
    size_t len;

    if (!package || !(package->ui_level & INSTALLUILEVEL_ENDDIALOG))
        return;

    level = package->ui_level & INSTALLUILEVEL_MASK;
    if (level != INSTALLUILEVEL_BASIC && level != INSTALLUILEVEL_NONE)
        return;

    if (rc == ERROR_SUCCESS || rc == ERROR_SUCCESS_REBOOT_REQUIRED || rc == ERROR_SUCCESS_REBOOT_INITIATED)
    {
        str_id = uninstall ? IDS_ENDDIALOG_REMOVE_OK : IDS_ENDDIALOG_INSTALL_OK;
        mb_flags = MB_OK | MB_ICONINFORMATION;
    }
    else if (rc == ERROR_INSTALL_USEREXIT)
    {
        str_id = IDS_ENDDIALOG_CANCELLED;
        mb_flags = MB_OK | MB_ICONEXCLAMATION;
    }
    else
    {
        str_id = IDS_ENDDIALOG_FAILED;
        mb_flags = MB_OK | MB_ICONERROR;
    }

    if (!LoadStringW( msi_hInstance, IDS_WINDOWS_INSTALLER, default_title, ARRAY_SIZE(default_title) ))
        lstrcpyW( default_title, L"Windows Installer" );

    product_name = msi_dup_property( package->db, INSTALLPROPERTY_PRODUCTNAMEW );
    if (product_name && *product_name)
    {
        name = product_name;
        title = product_name;
    }
    else
    {
        name = default_title;
        title = default_title;
    }

    if (!LoadStringW( msi_hInstance, str_id, fmt, ARRAY_SIZE(fmt) ))
    {
        free( product_name );
        return;
    }

    len = wcslen( fmt ) + wcslen( name ) + 1;
    if ((text = malloc( len * sizeof(WCHAR) )))
    {
        swprintf( text, len, fmt, name );
        owner = msi_basic_ui_get_hwnd( package );
        if (!owner) owner = gUIhwnd;
        MessageBoxW( owner, text, title, mb_flags );
        free( text );
    }
    free( product_name );
}

void msi_basic_ui_destroy( MSIPACKAGE *package )
{
    struct msi_basic_ui *ui;

    if (!package || !package->basic_ui)
        return;

    ui = package->basic_ui;
    package->basic_ui = NULL;

    if (ui->hwnd)
    {
        ShowWindow( ui->hwnd, SW_HIDE );
        DestroyWindow( ui->hwnd );
    }
    if (ui->font)
        DeleteObject( ui->font );
    free( ui );
}

INT msi_basic_ui_process_message( MSIPACKAGE *package, INSTALLMESSAGE eMessageType, MSIRECORD *record )
{
    struct msi_basic_ui *ui;

    switch (eMessageType & 0xff000000)
    {
    case INSTALLMESSAGE_INITIALIZE:
        ui = basic_ui_ensure_created( package );
        basic_ui_pump_messages( ui );
        return 0;

    case INSTALLMESSAGE_TERMINATE:
        msi_basic_ui_destroy( package );
        return 0;

    case INSTALLMESSAGE_ACTIONSTART:
        ui = basic_ui_ensure_created( package );
        if (ui)
        {
            ui->action_advance = FALSE;
            ui->action_step = 0;

            if (ui->status_text && record)
            {
                const WCHAR *raw = MSI_RecordGetString( record, 2 );
                WCHAR *text = NULL;

                if (raw && *raw)
                    deformat_string( package, raw, &text );
                if (!text || !*text)
                {
                    free( text );
                    text = NULL;
                    raw = MSI_RecordGetString( record, 1 );
                    if (raw && *raw)
                        deformat_string( package, raw, &text );
                }
                SetWindowTextW( ui->status_text, text ? text : L"" );
                free( text );
            }
        }
        basic_ui_pump_messages( ui );
        return basic_ui_return_code( package, ui );

    case INSTALLMESSAGE_ACTIONDATA:
        ui = basic_ui_ensure_created( package );
        if (ui && ui->action_advance && ui->action_step)
            basic_ui_advance_progress( ui, ui->action_step );
        basic_ui_pump_messages( ui );
        return basic_ui_return_code( package, ui );

    case INSTALLMESSAGE_PROGRESS:
        ui = basic_ui_ensure_created( package );
        if (ui && record)
            basic_ui_handle_progress( ui, record );
        basic_ui_pump_messages( ui );
        return basic_ui_return_code( package, ui );

    case INSTALLMESSAGE_COMMONDATA:
        if (!record) return 0;
        switch (MSI_RecordGetInteger( record, 1 ))
        {
        case 0: /* language / codepage */
            return 0;
        case 1: /* caption */
        {
            const WCHAR *caption = MSI_RecordGetString( record, 2 );
            if (package->basic_ui && package->basic_ui->hwnd && caption && *caption)
                SetWindowTextW( package->basic_ui->hwnd, caption );
            basic_ui_pump_messages( package->basic_ui );
            return 0;
        }
        case 2: /* CancelShow */
            if (package->basic_ui)
            {
                basic_ui_set_cancel_visible( package->basic_ui, MSI_RecordGetInteger( record, 2 ) != 0 );
                basic_ui_pump_messages( package->basic_ui );
            }
            return basic_ui_return_code( package, package->basic_ui );
        default:
            FIXME( "unhandled COMMONDATA type %d (UI level = %x)\n",
                   MSI_RecordGetInteger( record, 1 ), package->ui_level );
            return 0;
        }

    default:
        return 0;
    }
}

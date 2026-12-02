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

#include <limits.h>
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
#define BASIC_UI_PROGRESS_MAX   (ULLONG_MAX / 2)
#define BASIC_UI_TIMEOUT_MS     5000

#define BASIC_UI_DIRTY_STATUS   0x01
#define BASIC_UI_DIRTY_CAPTION  0x02
#define BASIC_UI_DIRTY_PROGRESS 0x04
#define BASIC_UI_DIRTY_CANCEL   0x08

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
    LONG ref;
    CRITICAL_SECTION cs;

    HANDLE thread;
    DWORD thread_id;
    HANDLE ready_event;
    HANDLE work_event;
    HMODULE module;

    /* Immutable after creation before thread start */
    HWND owner_hwnd;
    WCHAR *initial_title;
    BOOL cancel_hidden;

    /* UI-thread-only handles */
    HWND status_text;
    HWND progress_bar;
    HWND cancel_btn;
    HFONT font;

    /* Shared state guarded by cs */
    HWND hwnd;
    BOOL ready;
    BOOL failed;
    BOOL closing;
    DWORD dirty;

    WCHAR *status_str;
    WCHAR *caption_str;

    ULONGLONG progress_total;
    ULONGLONG progress_pos;
    DWORD action_step;
    BOOL action_advance;
    BOOL progress_backward;
    BOOL progress_script;

    BOOL cancel_shown;
    BOOL cancelled;

    /* End dialog (/qb+) handoff guarded by cs */
    BOOL end_dialog_pending;
    WCHAR *end_dialog_text;
    WCHAR *end_dialog_title;
    UINT end_dialog_flags;
    HANDLE end_dialog_done;
    BOOL end_dialog_shown;
};

static CRITICAL_SECTION basic_ui_cs;
static CRITICAL_SECTION_DEBUG basic_ui_cs_debug =
{
    0, 0, &basic_ui_cs,
    { &basic_ui_cs_debug.ProcessLocksList,
      &basic_ui_cs_debug.ProcessLocksList },
    0, 0, { (DWORD_PTR)(__FILE__ ": basic_ui_cs") }
};
static CRITICAL_SECTION basic_ui_cs = { &basic_ui_cs_debug, -1, 0, 0, 0, 0 };

static BOOL basic_ui_class_registered;
static LONG basic_ui_thread_count;

static void basic_ui_addref( struct msi_basic_ui *ui )
{
    InterlockedIncrement( &ui->ref );
}

static void basic_ui_free( struct msi_basic_ui *ui )
{
    if (ui->ready_event)
        CloseHandle( ui->ready_event );
    if (ui->work_event)
        CloseHandle( ui->work_event );
    if (ui->thread)
        CloseHandle( ui->thread );
    free( ui->initial_title );
    free( ui->status_str );
    free( ui->caption_str );
    free( ui->end_dialog_text );
    free( ui->end_dialog_title );
    ui->cs.DebugInfo->Spare[0] = 0;
    DeleteCriticalSection( &ui->cs );
    free( ui );
}

static void basic_ui_release( struct msi_basic_ui *ui )
{
    if (InterlockedDecrement( &ui->ref ) == 0)
        basic_ui_free( ui );
}

static struct msi_basic_ui *basic_ui_get( MSIPACKAGE *package )
{
    struct msi_basic_ui *ui;

    if (!package)
        return NULL;

    EnterCriticalSection( &basic_ui_cs );
    ui = package->basic_ui;
    if (ui)
        basic_ui_addref( ui );
    LeaveCriticalSection( &basic_ui_cs );
    return ui;
}

static INT scale_dpi( INT val, INT dpi )
{
    return MulDiv( val, dpi, 96 );
}

static ULONGLONG basic_ui_add_sat( ULONGLONG a, ULONGLONG b )
{
    if (a >= BASIC_UI_PROGRESS_MAX || b >= BASIC_UI_PROGRESS_MAX - a)
        return BASIC_UI_PROGRESS_MAX;
    return a + b;
}

static int basic_ui_calc_bar_pos( const struct msi_basic_ui *ui )
{
    int pos = 0;

    if (ui->progress_script)
        return 0;
    if (ui->progress_total > 0)
    {
        if (ui->progress_pos >= ui->progress_total)
            pos = BASIC_UI_PROGRESS_RANGE;
        else
            pos = (int)(((double)ui->progress_pos * BASIC_UI_PROGRESS_RANGE) / (double)ui->progress_total);
        if (pos < 0) pos = 0;
        if (pos > BASIC_UI_PROGRESS_RANGE) pos = BASIC_UI_PROGRESS_RANGE;
    }
    else if (ui->progress_backward)
        pos = BASIC_UI_PROGRESS_RANGE;

    return pos;
}

struct basic_ui_refresh
{
    DWORD dirty;
    WCHAR *status;
    WCHAR *caption;
    int bar_pos;
    BOOL cancel_hidden;
    BOOL cancel_shown;
    BOOL cancelled;
};

static void basic_ui_request_cancel( struct msi_basic_ui *ui, HWND hwnd )
{
    BOOL do_cancel = FALSE;

    if (!ui)
        return;

    EnterCriticalSection( &ui->cs );
    if (!ui->cancel_hidden && ui->cancel_shown && !ui->cancelled)
    {
        ui->cancelled = TRUE;
        do_cancel = TRUE;
    }
    LeaveCriticalSection( &ui->cs );

    if (!do_cancel)
        return;

    if (ui->cancel_btn)
        EnableWindow( ui->cancel_btn, FALSE );
    EnableMenuItem( GetSystemMenu( hwnd, FALSE ), SC_CLOSE, MF_BYCOMMAND | MF_GRAYED );
}

/* Caller holds ui->cs. */
static void basic_ui_take_refresh_locked( struct msi_basic_ui *ui, struct basic_ui_refresh *r )
{
    memset( r, 0, sizeof(*r) );
    r->dirty = ui->dirty;
    ui->dirty = 0;

    if (r->dirty & BASIC_UI_DIRTY_STATUS)
    {
        r->status = ui->status_str;
        ui->status_str = NULL;
    }
    if (r->dirty & BASIC_UI_DIRTY_CAPTION)
    {
        r->caption = ui->caption_str;
        ui->caption_str = NULL;
    }
    if (r->dirty & BASIC_UI_DIRTY_PROGRESS)
        r->bar_pos = basic_ui_calc_bar_pos( ui );
    if (r->dirty & BASIC_UI_DIRTY_CANCEL)
    {
        r->cancel_hidden = ui->cancel_hidden;
        r->cancel_shown = ui->cancel_shown;
        r->cancelled = ui->cancelled;
    }
}

static void basic_ui_apply_refresh( struct msi_basic_ui *ui, HWND hwnd, struct basic_ui_refresh *r )
{
    if (r->dirty & BASIC_UI_DIRTY_STATUS)
    {
        if (IsWindow( hwnd ) && ui->status_text)
            SetWindowTextW( ui->status_text, r->status ? r->status : L"" );
        free( r->status );
    }
    if (r->dirty & BASIC_UI_DIRTY_CAPTION)
    {
        if (IsWindow( hwnd ) && r->caption && *r->caption)
            SetWindowTextW( hwnd, r->caption );
        free( r->caption );
    }
    if (r->dirty & BASIC_UI_DIRTY_PROGRESS)
    {
        if (IsWindow( hwnd ) && ui->progress_bar)
            SendMessageW( ui->progress_bar, PBM_SETPOS, r->bar_pos, 0 );
    }
    if (r->dirty & BASIC_UI_DIRTY_CANCEL)
    {
        if (IsWindow( hwnd ) && !r->cancel_hidden)
        {
            if (ui->cancel_btn)
                ShowWindow( ui->cancel_btn, r->cancel_shown ? SW_SHOW : SW_HIDE );
            EnableMenuItem( GetSystemMenu( hwnd, FALSE ), SC_CLOSE,
                            MF_BYCOMMAND | ((r->cancel_shown && !r->cancelled) ? MF_ENABLED : MF_GRAYED) );
        }
    }
}

static BOOL basic_ui_process_work( struct msi_basic_ui *ui, HWND hwnd )
{
    struct basic_ui_refresh refresh;
    BOOL has_end_dialog = FALSE, can_show_end_dialog = FALSE;
    WCHAR *end_text = NULL, *end_title = NULL;
    UINT end_flags = 0;
    BOOL closing;

    EnterCriticalSection( &ui->cs );
    basic_ui_take_refresh_locked( ui, &refresh );
    if (ui->end_dialog_pending)
    {
        ui->end_dialog_pending = FALSE;
        has_end_dialog = TRUE;
        can_show_end_dialog = ui->hwnd && !ui->closing;
        end_text = ui->end_dialog_text;
        ui->end_dialog_text = NULL;
        end_title = ui->end_dialog_title;
        ui->end_dialog_title = NULL;
        end_flags = ui->end_dialog_flags;
    }
    closing = ui->closing;
    LeaveCriticalSection( &ui->cs );

    if (refresh.dirty)
        basic_ui_apply_refresh( ui, hwnd, &refresh );

    if (has_end_dialog)
    {
        BOOL shown = FALSE;
        HANDLE done_event;

        if (can_show_end_dialog && end_text && end_title && IsWindow( hwnd ))
        {
            MessageBoxW( hwnd, end_text, end_title, end_flags );
            shown = TRUE;
        }
        free( end_text );
        free( end_title );

        EnterCriticalSection( &ui->cs );
        done_event = ui->end_dialog_done;
        ui->end_dialog_done = NULL;
        ui->end_dialog_shown = shown;
        if (done_event)
            SetEvent( done_event );
        closing = ui->closing;
        LeaveCriticalSection( &ui->cs );
    }

    if (closing)
    {
        if (IsWindow( hwnd ))
        {
            ShowWindow( hwnd, SW_HIDE );
            DestroyWindow( hwnd );
        }
        return TRUE;
    }

    return FALSE;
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
            basic_ui_request_cancel( ui, hwnd );
            return 0;
        }
        break;
    case WM_CLOSE:
        if (ui)
        {
            BOOL closing;
            EnterCriticalSection( &ui->cs );
            closing = ui->closing;
            LeaveCriticalSection( &ui->cs );
            if (closing)
            {
                DestroyWindow( hwnd );
                return 0;
            }
            basic_ui_request_cancel( ui, hwnd );
        }
        return 0;
    case WM_DESTROY:
        if (ui)
        {
            EnterCriticalSection( &ui->cs );
            ui->hwnd = NULL;
            if (ui->end_dialog_pending)
            {
                HANDLE done_event = ui->end_dialog_done;
                ui->end_dialog_pending = FALSE;
                ui->end_dialog_done = NULL;
                ui->end_dialog_shown = FALSE;
                free( ui->end_dialog_text );
                ui->end_dialog_text = NULL;
                free( ui->end_dialog_title );
                ui->end_dialog_title = NULL;
                if (done_event)
                    SetEvent( done_event );
            }
            LeaveCriticalSection( &ui->cs );
            ui->status_text = NULL;
            ui->progress_bar = NULL;
            ui->cancel_btn = NULL;
            if (ui->font)
            {
                DeleteObject( ui->font );
                ui->font = NULL;
            }
            SetWindowLongPtrW( hwnd, GWLP_USERDATA, 0 );
        }
        PostQuitMessage( 0 );
        return 0;
    }

    return DefWindowProcW( hwnd, msg, wParam, lParam );
}

static BOOL basic_ui_register_class( void )
{
    WNDCLASSW cls;
    BOOL ret = TRUE;

    EnterCriticalSection( &basic_ui_cs );
    if (!basic_ui_class_registered)
    {
        memset( &cls, 0, sizeof(cls) );
        cls.lpfnWndProc   = basic_ui_wndproc;
        cls.hInstance     = msi_hInstance;
        cls.hIcon         = LoadIconW( 0, (const WCHAR *)IDI_APPLICATION );
        cls.hCursor       = LoadCursorW( 0, (const WCHAR *)IDC_ARROW );
        cls.hbrBackground = (HBRUSH)(COLOR_3DFACE + 1);
        cls.lpszClassName = BASIC_UI_CLASS;

        if (!RegisterClassW( &cls ) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
            ret = FALSE;
        else
            basic_ui_class_registered = TRUE;
    }
    LeaveCriticalSection( &basic_ui_cs );
    return ret;
}

void msi_basic_ui_unregister_class( void )
{
    if (InterlockedCompareExchange( &basic_ui_thread_count, 0, 0 ) != 0)
        return;

    EnterCriticalSection( &basic_ui_cs );
    if (basic_ui_class_registered)
    {
        UnregisterClassW( BASIC_UI_CLASS, msi_hInstance );
        basic_ui_class_registered = FALSE;
    }
    LeaveCriticalSection( &basic_ui_cs );
    DeleteCriticalSection( &basic_ui_cs );
}

static DWORD WINAPI basic_ui_thread_proc( void *arg )
{
    struct msi_basic_ui *ui = arg;
    INITCOMMONCONTROLSEX icc;
    WCHAR default_title[128], cancel_text[64];
    const WCHAR *title;
    DWORD style, exstyle, btn_style;
    INT dpi_x = 96, dpi_y = 96;
    INT client_w, client_h, margin_x, margin_y, content_w;
    INT text_h, bar_y, bar_h, btn_w, btn_h, btn_x, btn_y;
    INT win_w, win_h, win_x, win_y;
    LOGFONTW lf;
    RECT rc, work;
    HDC hdc;
    HWND hwnd = NULL;
    BOOL cancel_shown, closing;
    struct basic_ui_refresh refresh;
    HMODULE module;
    MSG msg;

    if (!basic_ui_register_class())
        goto failed;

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

    if (ui->initial_title && *ui->initial_title)
        title = ui->initial_title;
    else
    {
        if (!LoadStringW( msi_hInstance, IDS_WINDOWS_INSTALLER, default_title, ARRAY_SIZE(default_title) ))
            lstrcpyW( default_title, L"Windows Installer" );
        title = default_title;
    }

    hwnd = CreateWindowExW( exstyle, BASIC_UI_CLASS, title, style,
                            win_x, win_y, win_w, win_h,
                            ui->owner_hwnd, NULL, msi_hInstance, ui );
    /* the application's window (MsiSetInternalUI) may be gone, or not be a window at all: then no owner */
    if (!hwnd && ui->owner_hwnd)
        hwnd = CreateWindowExW( exstyle, BASIC_UI_CLASS, title, style,
                                win_x, win_y, win_w, win_h,
                                NULL, NULL, msi_hInstance, ui );
    if (!hwnd)
    {
        WARN( "failed to create basic UI window (%lu)\n", GetLastError() );
        goto failed;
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
                                       hwnd, NULL, msi_hInstance, NULL );
    if (ui->status_text && ui->font)
        SendMessageW( ui->status_text, WM_SETFONT, (WPARAM)ui->font, FALSE );

    ui->progress_bar = CreateWindowExW( 0, PROGRESS_CLASSW, NULL,
                                        WS_CHILD | WS_VISIBLE,
                                        margin_x, bar_y, content_w, bar_h,
                                        hwnd, NULL, msi_hInstance, NULL );
    if (ui->progress_bar)
        SendMessageW( ui->progress_bar, PBM_SETRANGE32, 0, BASIC_UI_PROGRESS_RANGE );

    if (!LoadStringW( msi_hInstance, IDS_CANCEL, cancel_text, ARRAY_SIZE(cancel_text) ))
        lstrcpyW( cancel_text, L"Cancel" );

    EnterCriticalSection( &ui->cs );
    cancel_shown = ui->cancel_shown;
    LeaveCriticalSection( &ui->cs );

    btn_style = WS_CHILD | BS_PUSHBUTTON | WS_TABSTOP;
    if (cancel_shown)
        btn_style |= WS_VISIBLE;

    ui->cancel_btn = CreateWindowExW( 0, L"BUTTON", cancel_text, btn_style,
                                      btn_x, btn_y, btn_w, btn_h,
                                      hwnd, (HMENU)(INT_PTR)IDCANCEL, msi_hInstance, NULL );
    if (ui->cancel_btn && ui->font)
        SendMessageW( ui->cancel_btn, WM_SETFONT, (WPARAM)ui->font, FALSE );

    if (!cancel_shown)
        EnableMenuItem( GetSystemMenu( hwnd, FALSE ), SC_CLOSE, MF_BYCOMMAND | MF_GRAYED );

    memset( &refresh, 0, sizeof(refresh) );
    EnterCriticalSection( &ui->cs );
    closing = ui->closing;
    if (!closing)
    {
        ui->hwnd = hwnd;
        ui->ready = TRUE;
        if (ui->dirty)
            basic_ui_take_refresh_locked( ui, &refresh );
    }
    else
        ui->ready = TRUE;
    LeaveCriticalSection( &ui->cs );

    SetEvent( ui->ready_event );

    if (closing)
    {
        DestroyWindow( hwnd );
        goto done;
    }

    if (refresh.dirty)
        basic_ui_apply_refresh( ui, hwnd, &refresh );

    ShowWindow( hwnd, SW_SHOW );
    UpdateWindow( hwnd );

    for (;;)
    {
        DWORD wait = MsgWaitForMultipleObjectsEx( 1, &ui->work_event, INFINITE,
                                                  QS_ALLINPUT, MWMO_INPUTAVAILABLE );
        if (wait == WAIT_OBJECT_0)
        {
            if (basic_ui_process_work( ui, hwnd ))
                break;
        }
        else if (wait == WAIT_OBJECT_0 + 1)
        {
            BOOL quit = FALSE;

            while (PeekMessageW( &msg, NULL, 0, 0, PM_REMOVE ))
            {
                if (msg.message == WM_QUIT)
                {
                    quit = TRUE;
                    break;
                }
                if (IsWindow( hwnd ) && IsDialogMessageW( hwnd, &msg ))
                    continue;
                TranslateMessage( &msg );
                DispatchMessageW( &msg );
            }
            if (quit)
            {
                basic_ui_process_work( ui, hwnd );
                break;
            }
        }
        else
        {
            WARN( "MsgWaitForMultipleObjectsEx failed (%lu)\n", GetLastError() );
            basic_ui_process_work( ui, hwnd );
            break;
        }
    }

    if (IsWindow( hwnd ))
        DestroyWindow( hwnd );
    goto done;

failed:
    EnterCriticalSection( &ui->cs );
    ui->failed = TRUE;
    ui->ready = TRUE;
    LeaveCriticalSection( &ui->cs );
    SetEvent( ui->ready_event );

done:
    EnterCriticalSection( &ui->cs );
    ui->hwnd = NULL;
    if (ui->end_dialog_done)
    {
        HANDLE done_event = ui->end_dialog_done;
        ui->end_dialog_pending = FALSE;
        ui->end_dialog_done = NULL;
        ui->end_dialog_shown = FALSE;
        free( ui->end_dialog_text );
        ui->end_dialog_text = NULL;
        free( ui->end_dialog_title );
        ui->end_dialog_title = NULL;
        SetEvent( done_event );
    }
    module = ui->module;
    ui->module = NULL;
    LeaveCriticalSection( &ui->cs );

    if (ui->font)
    {
        DeleteObject( ui->font );
        ui->font = NULL;
    }

    basic_ui_release( ui );
    InterlockedDecrement( &basic_ui_thread_count );
    if (module)
        FreeLibraryAndExitThread( module, 0 );
    return 0;
}

static struct msi_basic_ui *basic_ui_ensure_created( MSIPACKAGE *package )
{
    struct msi_basic_ui *ui;
    HANDLE thread;
    HMODULE module = NULL;
    BOOL creator = FALSE, ready, ok;

    if (!package)
        return NULL;

    EnterCriticalSection( &basic_ui_cs );
    if (package->basic_ui)
    {
        ui = package->basic_ui;
        basic_ui_addref( ui );
    }
    else
    {
        ui = calloc( 1, sizeof(*ui) );
        if (ui)
        {
            ui->ready_event = CreateEventW( NULL, TRUE, FALSE, NULL );
            ui->work_event = CreateEventW( NULL, FALSE, FALSE, NULL );
            if (!ui->ready_event || !ui->work_event)
            {
                if (ui->ready_event)
                    CloseHandle( ui->ready_event );
                if (ui->work_event)
                    CloseHandle( ui->work_event );
                free( ui );
                ui = NULL;
            }
            else
            {
                ui->ref = 2; /* package ref + caller ref */
                InitializeCriticalSectionEx( &ui->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
                ui->cs.DebugInfo->Spare[0] = (DWORD_PTR)(__FILE__ ": msi_basic_ui.cs");
                ui->cancel_hidden = !!(package->ui_level & INSTALLUILEVEL_HIDECANCEL);
                ui->cancel_shown = !ui->cancel_hidden;
                ui->owner_hwnd = gUIhwnd;
                package->basic_ui = ui;
                creator = TRUE;
            }
        }
    }
    LeaveCriticalSection( &basic_ui_cs );

    if (!ui)
        return NULL;

    if (creator)
    {
        ui->initial_title = msi_dup_property( package->db, INSTALLPROPERTY_PRODUCTNAMEW );
        if (!GetModuleHandleExW( GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                                 (const WCHAR *)msi_hInstance, &module ) || !module)
        {
            WARN( "failed to pin msi.dll for basic UI thread (%lu)\n", GetLastError() );
            EnterCriticalSection( &ui->cs );
            ui->failed = TRUE;
            ui->ready = TRUE;
            LeaveCriticalSection( &ui->cs );
            SetEvent( ui->ready_event );
            basic_ui_release( ui );
            return NULL;
        }

        EnterCriticalSection( &ui->cs );
        if (ui->closing)
        {
            ui->failed = TRUE;
            ui->ready = TRUE;
            LeaveCriticalSection( &ui->cs );
            FreeLibrary( module );
            SetEvent( ui->ready_event );
            basic_ui_release( ui );
            return NULL;
        }
        ui->module = module;
        basic_ui_addref( ui ); /* UI thread ref */
        InterlockedIncrement( &basic_ui_thread_count );
        thread = CreateThread( NULL, 0, basic_ui_thread_proc, ui, 0, &ui->thread_id );
        if (!thread)
        {
            ui->module = NULL;
            ui->failed = TRUE;
            ui->ready = TRUE;
            LeaveCriticalSection( &ui->cs );
            InterlockedDecrement( &basic_ui_thread_count );
            FreeLibrary( module );
            SetEvent( ui->ready_event );
            basic_ui_release( ui ); /* UI thread ref */
            basic_ui_release( ui ); /* caller ref */
            WARN( "failed to create basic UI thread (%lu)\n", GetLastError() );
            return NULL;
        }
        ui->thread = thread;
        LeaveCriticalSection( &ui->cs );
    }

    EnterCriticalSection( &ui->cs );
    ready = ui->ready;
    ok = ready && !ui->failed && !ui->closing;
    LeaveCriticalSection( &ui->cs );

    if (!ready)
    {
        if (WaitForSingleObject( ui->ready_event, BASIC_UI_TIMEOUT_MS ) != WAIT_OBJECT_0)
        {
            ERR( "timed out waiting for basic UI window creation\n" );
            EnterCriticalSection( &ui->cs );
            ui->failed = TRUE;
            ui->closing = TRUE;
            ui->ready = TRUE;
            LeaveCriticalSection( &ui->cs );
            SetEvent( ui->ready_event );
            SetEvent( ui->work_event );
            basic_ui_release( ui );
            return NULL;
        }

        EnterCriticalSection( &ui->cs );
        ok = !ui->failed && !ui->closing;
        LeaveCriticalSection( &ui->cs );
    }

    if (!ok)
    {
        basic_ui_release( ui );
        return NULL;
    }

    return ui;
}

/* Caller holds ui->cs. */
static BOOL basic_ui_advance_progress_locked( struct msi_basic_ui *ui, DWORD ticks )
{
    if (ui->progress_script)
        return FALSE;

    if (ui->progress_backward)
    {
        if (ticks >= ui->progress_pos)
            ui->progress_pos = 0;
        else
            ui->progress_pos -= ticks;
    }
    else
    {
        ui->progress_pos = basic_ui_add_sat( ui->progress_pos, ticks );
        if (ui->progress_pos > ui->progress_total)
            ui->progress_pos = ui->progress_total;
    }

    ui->dirty |= BASIC_UI_DIRTY_PROGRESS;
    return TRUE;
}

/* Caller holds ui->cs. */
static BOOL basic_ui_handle_progress_locked( struct msi_basic_ui *ui, int msg_type, DWORD ticks,
                                             int val3, int val4 )
{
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
        ui->dirty |= BASIC_UI_DIRTY_PROGRESS;
        return TRUE;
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
        return FALSE;
    case 2: /* progress report */
        return basic_ui_advance_progress_locked( ui, ticks );
    case 3: /* add ticks to total */
        ui->progress_total = basic_ui_add_sat( ui->progress_total, ticks );
        ui->dirty |= BASIC_UI_DIRTY_PROGRESS;
        return TRUE;
    default:
        FIXME( "unknown progress message %d\n", msg_type );
        return FALSE;
    }
}

/* Caller holds ui->cs. */
static INT basic_ui_return_code_locked( MSIPACKAGE *package, const struct msi_basic_ui *ui )
{
    if (ui->cancelled && !package->need_rollback && package->script != SCRIPT_ROLLBACK)
        return IDCANCEL;
    return IDOK;
}

HWND msi_basic_ui_get_hwnd( MSIPACKAGE *package )
{
    struct msi_basic_ui *ui;
    HWND hwnd = NULL;

    if (!(ui = basic_ui_get( package )))
        return NULL;

    EnterCriticalSection( &ui->cs );
    hwnd = ui->hwnd;
    LeaveCriticalSection( &ui->cs );

    basic_ui_release( ui );
    return hwnd;
}

void msi_basic_ui_end_dialog( MSIPACKAGE *package, UINT rc, BOOL uninstall )
{
    INSTALLUILEVEL level;
    WCHAR default_title[128], fmt[256];
    WCHAR *product_name, *text;
    const WCHAR *name, *title;
    UINT str_id, mb_flags;
    size_t len;

    if (!package || !(package->ui_level & INSTALLUILEVEL_ENDDIALOG))
        return;

    level = package->ui_level & INSTALLUILEVEL_MASK;
    if (level != INSTALLUILEVEL_BASIC && level != INSTALLUILEVEL_NONE)
        return;

    EnterCriticalSection( &basic_ui_cs );
    if (package->basic_ui_end_dialog_called)
    {
        LeaveCriticalSection( &basic_ui_cs );
        return;
    }
    package->basic_ui_end_dialog_called = TRUE;
    LeaveCriticalSection( &basic_ui_cs );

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
        struct msi_basic_ui *ui;
        BOOL shown = FALSE;

        swprintf( text, len, fmt, name );

        if ((ui = basic_ui_get( package )))
        {
            HANDLE done_event = CreateEventW( NULL, TRUE, FALSE, NULL );
            WCHAR *dup_text = wcsdup( text );
            WCHAR *dup_title = wcsdup( title );

            if (done_event && dup_text && dup_title)
            {
                BOOL queued = FALSE;

                EnterCriticalSection( &ui->cs );
                if (ui->ready && !ui->failed && !ui->closing && ui->hwnd && !ui->end_dialog_pending)
                {
                    ui->end_dialog_text = dup_text;
                    ui->end_dialog_title = dup_title;
                    ui->end_dialog_flags = mb_flags;
                    ui->end_dialog_done = done_event;
                    ui->end_dialog_shown = FALSE;
                    ui->end_dialog_pending = TRUE;
                    dup_text = NULL;
                    dup_title = NULL;
                    queued = TRUE;
                }
                LeaveCriticalSection( &ui->cs );

                if (queued)
                {
                    SetEvent( ui->work_event );
                    WaitForSingleObject( done_event, INFINITE );
                    EnterCriticalSection( &ui->cs );
                    shown = ui->end_dialog_shown;
                    ui->end_dialog_pending = FALSE;
                    ui->end_dialog_done = NULL;
                    free( ui->end_dialog_text );
                    ui->end_dialog_text = NULL;
                    free( ui->end_dialog_title );
                    ui->end_dialog_title = NULL;
                    LeaveCriticalSection( &ui->cs );
                }
            }

            free( dup_text );
            free( dup_title );
            if (done_event)
                CloseHandle( done_event );
            basic_ui_release( ui );
        }

        if (!shown)
            MessageBoxW( gUIhwnd, text, title, mb_flags );
        free( text );
    }
    free( product_name );
}

void msi_basic_ui_destroy( MSIPACKAGE *package )
{
    struct msi_basic_ui *ui;
    HANDLE thread;
    DWORD thread_id;

    if (!package)
        return;

    EnterCriticalSection( &basic_ui_cs );
    ui = package->basic_ui;
    package->basic_ui = NULL;
    LeaveCriticalSection( &basic_ui_cs );

    if (!ui)
        return;

    EnterCriticalSection( &ui->cs );
    ui->closing = TRUE;
    thread = ui->thread;
    thread_id = ui->thread_id;
    LeaveCriticalSection( &ui->cs );

    SetEvent( ui->work_event );

    if (thread && thread_id != GetCurrentThreadId())
    {
        DWORD wait = WaitForSingleObject( thread, BASIC_UI_TIMEOUT_MS );
        if (wait != WAIT_OBJECT_0)
            ERR( "basic UI thread did not exit in time (%lu)\n", wait );
    }

    basic_ui_release( ui );
}

INT msi_basic_ui_process_message( MSIPACKAGE *package, INSTALLMESSAGE eMessageType, MSIRECORD *record )
{
    struct msi_basic_ui *ui;
    BOOL signal = FALSE;
    INT rc;

    switch (eMessageType & 0xff000000)
    {
    case INSTALLMESSAGE_INITIALIZE:
        if ((ui = basic_ui_ensure_created( package )))
            basic_ui_release( ui );
        return 0;

    case INSTALLMESSAGE_TERMINATE:
        msi_basic_ui_destroy( package );
        return 0;

    case INSTALLMESSAGE_ACTIONSTART:
    {
        WCHAR *text = NULL;

        /* no window (no display, or it could not be made): the message is still handled, and nothing can be
         * cancelled */
        if (!(ui = basic_ui_ensure_created( package )))
            return IDOK;

        if (record)
        {
            const WCHAR *raw = MSI_RecordGetString( record, 2 );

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
        }

        EnterCriticalSection( &ui->cs );
        ui->action_advance = FALSE;
        ui->action_step = 0;
        if (record)
        {
            free( ui->status_str );
            ui->status_str = text;
            ui->dirty |= BASIC_UI_DIRTY_STATUS;
            signal = !ui->failed && !ui->closing;
        }
        rc = basic_ui_return_code_locked( package, ui );
        LeaveCriticalSection( &ui->cs );

        if (signal)
            SetEvent( ui->work_event );
        basic_ui_release( ui );
        return rc;
    }

    case INSTALLMESSAGE_ACTIONDATA:
        /* no window (no display, or it could not be made): the message is still handled, and nothing can be
         * cancelled */
        if (!(ui = basic_ui_ensure_created( package )))
            return IDOK;

        EnterCriticalSection( &ui->cs );
        if (ui->action_advance && ui->action_step)
        {
            if (basic_ui_advance_progress_locked( ui, ui->action_step ))
                signal = !ui->failed && !ui->closing;
        }
        rc = basic_ui_return_code_locked( package, ui );
        LeaveCriticalSection( &ui->cs );

        if (signal)
            SetEvent( ui->work_event );
        basic_ui_release( ui );
        return rc;

    case INSTALLMESSAGE_PROGRESS:
    {
        int msg_type = MSI_NULL_INTEGER, val2 = 0, val3 = 0, val4 = 0;
        DWORD ticks = 0;

        /* no window (no display, or it could not be made): the message is still handled, and nothing can be
         * cancelled */
        if (!(ui = basic_ui_ensure_created( package )))
            return IDOK;

        if (record)
        {
            msg_type = MSI_RecordGetInteger( record, 1 );
            if (msg_type != MSI_NULL_INTEGER)
            {
                val2 = MSI_RecordGetInteger( record, 2 );
                val3 = MSI_RecordGetInteger( record, 3 );
                val4 = MSI_RecordGetInteger( record, 4 );
                ticks = (val2 == MSI_NULL_INTEGER || val2 < 0) ? 0 : (DWORD)val2;
                TRACE( "progress: type %d ticks %lu val3 %d val4 %d\n", msg_type, ticks, val3, val4 );
            }
        }

        EnterCriticalSection( &ui->cs );
        if (msg_type != MSI_NULL_INTEGER &&
            basic_ui_handle_progress_locked( ui, msg_type, ticks, val3, val4 ))
            signal = !ui->failed && !ui->closing;
        rc = basic_ui_return_code_locked( package, ui );
        LeaveCriticalSection( &ui->cs );

        if (signal)
            SetEvent( ui->work_event );
        basic_ui_release( ui );
        return rc;
    }

    case INSTALLMESSAGE_COMMONDATA:
        if (!record) return 0;
        switch (MSI_RecordGetInteger( record, 1 ))
        {
        case 0: /* language / codepage */
            return 0;
        case 1: /* caption */
        {
            const WCHAR *caption = MSI_RecordGetString( record, 2 );
            if (caption && *caption && (ui = basic_ui_get( package )))
            {
                WCHAR *dup = wcsdup( caption );
                if (dup)
                {
                    EnterCriticalSection( &ui->cs );
                    free( ui->caption_str );
                    ui->caption_str = dup;
                    ui->dirty |= BASIC_UI_DIRTY_CAPTION;
                    signal = !ui->failed && !ui->closing;
                    LeaveCriticalSection( &ui->cs );
                    if (signal)
                        SetEvent( ui->work_event );
                }
                basic_ui_release( ui );
            }
            return 0;
        }
        case 2: /* CancelShow */
        {
            BOOL show = MSI_RecordGetInteger( record, 2 ) != 0;
            if ((ui = basic_ui_get( package )))
            {
                EnterCriticalSection( &ui->cs );
                if (!ui->failed && !ui->closing)
                {
                    if (!ui->cancel_hidden)
                    {
                        ui->cancel_shown = show;
                        ui->dirty |= BASIC_UI_DIRTY_CANCEL;
                        signal = TRUE;
                    }
                    rc = basic_ui_return_code_locked( package, ui );
                }
                else
                    rc = IDOK;   /* no window (it could not be made, or it is closing): handled, nothing to cancel */
                LeaveCriticalSection( &ui->cs );

                if (signal)
                    SetEvent( ui->work_event );
                basic_ui_release( ui );
                return rc;
            }
            return IDOK;
        }
        default:
            FIXME( "unhandled COMMONDATA type %d (UI level = %x)\n",
                   MSI_RecordGetInteger( record, 1 ), package->ui_level );
            return 0;
        }

    default:
        return 0;
    }
}

/*
 * USER initialization code
 *
 * Copyright 2000 Alexandre Julliard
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

#include "ntstatus.h"
#include "user_private.h"
#include "controls.h"
#include "imm.h"
#include "immdev.h"
#include "winreg.h"
#include "wine/debug.h"
#include "wine/wex_hotkey.h"
#include "wine/compat_layer.h"


WINE_DEFAULT_DEBUG_CHANNEL(graphics);
WINE_DECLARE_DEBUG_CHANNEL(message);

HMODULE user32_module = 0;

extern void WDML_NotifyThreadDetach(void);


static NTSTATUS WINAPI User32CopyImage( void *args, ULONG size )
{
    const struct copy_image_params *params = args;
    HANDLE ret = CopyImage( params->hwnd, params->type, params->dx, params->dy, params->flags );
    if (!ret) return STATUS_NO_MEMORY;
    return NtCallbackReturn( &ret, sizeof(ret), STATUS_SUCCESS );
}

static NTSTATUS WINAPI User32DrawNonClientButton( void *args, ULONG size )
{
    const struct draw_non_client_button_params *params = args;
    user_api->pNonClientButtonDraw( params->hwnd, params->hdc, params->type, params->rect,
                                    params->down, params->grayed );
    return STATUS_SUCCESS;
}

/* uxtheme draws the frames of high contrast, where no theme is active: then nobody has loaded it for a program that
 * does not do so itself (load_uxtheme), and such a program may also have started before high contrast */
static void load_high_contrast_frames(void)
{
    static BOOL tried;
    HIGHCONTRASTW info = { sizeof(info) };

    if (tried || user_api->pNonClientFrameDraw != USER_NonClientFrameDraw) return;
    if (!NtUserSystemParametersInfo( SPI_GETHIGHCONTRAST, sizeof(info), &info, 0 ) || !(info.dwFlags & HCF_HIGHCONTRASTON)) return;
    LoadLibraryW( L"uxtheme.dll" );
    tried = TRUE;  /* after it: another thread that draws its first frame now waits for the loader as well */
}

static NTSTATUS WINAPI User32DrawNonClientFrame( void *args, ULONG size )
{
    const struct draw_non_client_frame_params *params = args;
    BOOL ret;

    load_high_contrast_frames();
    ret = user_api->pNonClientFrameDraw( params->hwnd, params->hdc, params->rect, params->style,
                                         params->ex_style, params->flags );
    return NtCallbackReturn( &ret, sizeof(ret), STATUS_SUCCESS );
}

static NTSTATUS WINAPI User32DrawScrollBar( void *args, ULONG size )
{
    const struct draw_scroll_bar_params *params = args;
    RECT rect = params->rect;
    user_api->pScrollBarDraw( params->hwnd, params->hdc, params->bar, params->hit_test,
                              &params->tracking_info, params->arrows, params->interior,
                              &rect, params->enable_flags, params->arrow_size, params->thumb_pos,
                              params->thumb_size, params->vertical );
    return STATUS_SUCCESS;
}

static NTSTATUS WINAPI User32DrawText( void *args, ULONG size )
{
    const struct draw_text_params *params = args;
    struct draw_text_result result;

    size -= FIELD_OFFSET( struct draw_text_params, str );
    result.rect = params->rect;
    result.height = DrawTextW( params->hdc, params->str, size / sizeof(WCHAR), &result.rect, params->flags );
    return NtCallbackReturn( &result, sizeof(result), STATUS_SUCCESS );
}

static NTSTATUS WINAPI User32ImmProcessKey( void *args, ULONG size )
{
    const struct imm_process_key_params *params = args;
    if (ImmProcessKey( params->hwnd, params->hkl, params->vkey, params->key_data, 0 ))
        return STATUS_SUCCESS;
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS WINAPI User32ImmTranslateMessage( void *args, ULONG size )
{
    const struct imm_translate_message_params *params = args;
    if (ImmTranslateMessage( params->hwnd, params->msg, params->wparam, params->key_data ))
        return STATUS_SUCCESS;
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS WINAPI User32LoadImage( void *args, ULONG size )
{
    const struct load_image_params *params = args;
    HANDLE ret = LoadImageW( params->hinst, params->name, params->type,
                             params->dx, params->dy, params->flags );
    if (!ret) return STATUS_NO_MEMORY;
    return NtCallbackReturn( &ret, sizeof(ret), STATUS_SUCCESS );
}

static NTSTATUS WINAPI User32LoadSysMenu( void *args, ULONG size )
{
    const struct load_sys_menu_params *params = args;
    HMENU ret = LoadMenuW( user32_module, params->mdi ? L"SYSMENUMDI" : L"SYSMENU" );
    if (!ret) return STATUS_NO_MEMORY;
    return NtCallbackReturn( &ret, sizeof(ret), STATUS_SUCCESS );
}

static NTSTATUS WINAPI User32FreeCachedClipboardData( void *args, ULONG size )
{
    const struct free_cached_data_params *params = args;
    free_cached_data( params->format, params->handle );
    return STATUS_SUCCESS;
}

static NTSTATUS WINAPI User32PostDDEMessage( void *args, ULONG size )
{
    const struct post_dde_message_params *params = args;
    return post_dde_message( params->hwnd, params->msg, params->wparam, params->lparam,
                             params->dest_tid );
}

static NTSTATUS WINAPI User32RenderSynthesizedFormat( void *args, ULONG size )
{
    const struct render_synthesized_format_params *params = args;
    render_synthesized_format( params->format, params->from );
    return STATUS_SUCCESS;
}

static NTSTATUS WINAPI User32LoadDriver( void *args, ULONG size )
{
    const WCHAR *path = args;
    UNICODE_STRING str;
    HMODULE module;

    RtlInitUnicodeString( &str, path );
    return LdrLoadDll( L"c:\\windows\\system32", 0, &str, &module );
}

static NTSTATUS WINAPI User32UnpackDDEMessage( void *args, ULONG size )
{
    const struct unpack_dde_message_params *params = args;
    struct unpack_dde_message_result result = { .wparam = params->wparam, .lparam = params->lparam };

    size -= FIELD_OFFSET( struct unpack_dde_message_params, data );
    if (!unpack_dde_message( params->hwnd, params->message, &result.wparam, &result.lparam,
                             params->data, size ))
        return STATUS_NO_MEMORY;

    return NtCallbackReturn( &result, sizeof(result), STATUS_SUCCESS );
}

static NTSTATUS WINAPI User32CallDispatchCallback( void *args, ULONG size )
{
    struct dispatch_callback_params *params = args;
    ntuser_callback callback = (void *)(UINT_PTR)params->callback;
    return callback( params, size );
}

static NTSTATUS WINAPI User32DragDropEnter( void *args, ULONG size )
{
    if (!drag_drop_enter( size, args )) return STATUS_UNSUCCESSFUL;
    return STATUS_SUCCESS;
}

static NTSTATUS WINAPI User32DragDropLeave( void *args, ULONG size )
{
    drag_drop_leave();
    return STATUS_SUCCESS;
}

static NTSTATUS WINAPI User32DragDropDrag( void *args, ULONG size )
{
    const struct drag_drop_drag_params *params = args;
    UINT effect = drag_drop_drag( params->hwnd, params->point, params->effect );
    return NtCallbackReturn( &effect, sizeof(effect), STATUS_SUCCESS );
}

static NTSTATUS WINAPI User32DragDropDrop( void *args, ULONG size )
{
    const struct drag_drop_drop_params *params = args;
    UINT effect = drag_drop_drop( params->hwnd );
    return NtCallbackReturn( &effect, sizeof(effect), STATUS_SUCCESS );
}

static NTSTATUS WINAPI User32DragDropPost( void *args, ULONG size )
{
    const struct drag_drop_post_params *params = args;
    drag_drop_post( params->hwnd, params->drop_size, (DROPFILES *)&params->drop );
    return STATUS_SUCCESS;
}

static KERNEL_CALLBACK_PROC kernel_callback_table[NtUserCallCount] =
{
#define USER32_CALLBACK_ENTRY(name) User32##name,
    ALL_USER32_CALLBACKS
#undef USER32_CALLBACK_ENTRY
};


/***********************************************************************
 *           USER initialisation routine
 */
static BOOL process_attach(void)
{
    NtCurrentTeb()->Peb->KernelCallbackTable = kernel_callback_table;
    RegisterWaitForInputIdle( WaitForInputIdle );

    winproc_init();
    SYSPARAMS_Init();
    /* loading user32 makes the loading thread a GUI thread */
    NtUserCallOneParam( TRUE, NtUserCallOneParam_IsGUIThread );
    return TRUE;
}


/* "Run in 640x480 screen resolution" on the Compatibility page of this program: the mode is there before the program asks for the
 * size of the screen. It is one for this program only (CDS_FULLSCREEN): explorer puts the old one back when the process ends. */
static void set_compat_display_mode(void)
{
    DEVMODEW mode = { .dmSize = sizeof(mode), .dmFields = DM_PELSWIDTH | DM_PELSHEIGHT,
                      .dmPelsWidth = 640, .dmPelsHeight = 480 };

    if (!wine_has_compat_layer( L"640X480" )) return;
    if (ChangeDisplaySettingsW( &mode, CDS_FULLSCREEN )) WARN( "no mode of 640x480\n" );
}

/**********************************************************************
 *           thread_detach
 */
static void thread_detach(void)
{
    struct ntuser_thread_info *thread_info = NtUserGetThreadInfo();

    NtUserCallNoParam( NtUserExitingThread );

    WDML_NotifyThreadDetach();

    NtUserCallNoParam( NtUserThreadDetach );
    HeapFree( GetProcessHeap(), 0, (void *)(UINT_PTR)thread_info->wmchar_data );
}


/***********************************************************************
 *           UserClientDllInitialize  (USER32.@)
 *
 * USER dll initialisation routine (exported as UserClientDllInitialize for compatibility).
 */
BOOL WINAPI DllMain( HINSTANCE inst, DWORD reason, LPVOID reserved )
{
    static HMODULE imm32_module;
    BOOL ret = TRUE;

    switch(reason)
    {
    case DLL_PROCESS_ATTACH:
        user32_module = inst;
        ret = process_attach();
        if(ret)
        {
            imm32_module = LoadLibraryW(L"imm32.dll");
            set_compat_display_mode();
        }
        break;
    case DLL_THREAD_DETACH:
        thread_detach();
        break;
    case DLL_PROCESS_DETACH:
        FreeLibrary(imm32_module);
        break;
    }
    return ret;
}


/***********************************************************************
 *		ExitWindowsEx (USER32.@)
 */
BOOL WINAPI ExitWindowsEx( UINT flags, DWORD reason )
{
    WCHAR app[MAX_PATH];
    WCHAR cmdline[MAX_PATH + 64];
    PROCESS_INFORMATION pi;
    STARTUPINFOW si;
    void *redir;

    GetSystemDirectoryW( app, MAX_PATH - ARRAY_SIZE( L"\\wineboot.exe" ));
    lstrcatW( app, L"\\wineboot.exe" );
    lstrcpyW( cmdline, app );

    if (flags & EWX_FORCE) lstrcatW( cmdline, L" --kill" );
    else
    {
        lstrcatW( cmdline, L" --end-session" );
        if (flags & EWX_FORCEIFHUNG) lstrcatW( cmdline, L" --force" );
    }
    if (!(flags & EWX_REBOOT)) lstrcatW( cmdline, L" --shutdown" );

    memset( &si, 0, sizeof si );
    si.cb = sizeof si;
    Wow64DisableWow64FsRedirection( &redir );
    if (!CreateProcessW( app, cmdline, NULL, NULL, FALSE, DETACHED_PROCESS, NULL, NULL, &si, &pi ))
    {
        Wow64RevertWow64FsRedirection( redir );
        ERR( "Failed to run %s\n", debugstr_w(cmdline) );
        return FALSE;
    }
    Wow64RevertWow64FsRedirection( redir );
    CloseHandle( pi.hProcess );
    CloseHandle( pi.hThread );
    return TRUE;
}

/***********************************************************************
 *		LockWorkStation (USER32.@)
 */
#define WEX_POWER_NO   0
#define WEX_POWER_LOCK 6

typedef DWORD (WINAPI *wex_power_can_t)( DWORD action, DWORD *result );
typedef DWORD (WINAPI *wex_power_do_t)( HWND owner, DWORD action );

struct lock_workstation_ctx
{
    HMODULE wexhost;
    wex_power_do_t power_do;
};

static BOOL lock_workstation_disabled(void)
{
    static const HKEY roots[] = { HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER };
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(roots); i++)
    {
        DWORD val = 0, type = 0, size = sizeof(val);
        HKEY key;

        if (!RegOpenKeyExW( roots[i], L"Software\\Microsoft\\Windows\\CurrentVersion\\Policies\\System",
                            0, KEY_QUERY_VALUE, &key ))
        {
            if (!RegQueryValueExW( key, L"DisableLockWorkstation", NULL, &type, (BYTE *)&val, &size ) &&
                type == REG_DWORD && val)
            {
                RegCloseKey( key );
                return TRUE;
            }
            RegCloseKey( key );
        }
    }
    return FALSE;
}

static DWORD WINAPI lock_workstation_thread( void *arg )
{
    struct lock_workstation_ctx *ctx = arg;
    HMODULE wexhost = ctx->wexhost;
    DWORD err = ctx->power_do( NULL, WEX_POWER_LOCK );

    if (err) WARN( "WexPowerDo(WEX_POWER_LOCK) failed: %lu\n", err );
    free( ctx );
    FreeLibraryAndExitThread( wexhost, 0 );
}

BOOL WINAPI LockWorkStation(void)
{
    wex_power_can_t power_can;
    wex_power_do_t power_do;
    struct lock_workstation_ctx *ctx;
    DWORD can = WEX_POWER_NO, err;
    HMODULE wexhost;
    HANDLE thread;
    HWND tray;

    TRACE("()\n");

    if (lock_workstation_disabled())
    {
        SetLastError( ERROR_ACCESS_DENIED );
        return FALSE;
    }

    /* Prefer handing the lock to the running shell so it finishes even if the caller exits immediately,
     * and avoid loading wexhost.dll when the shell is present. */
    if ((tray = FindWindowW( L"Shell_TrayWnd", NULL )))
    {
        BOOL posted = PostMessageW( tray, WM_HOTKEY, WEX_IDHK_LOCK, 0 );
        if (!posted) SetLastError( GetLastError() );
        return posted;
    }

    if (!(wexhost = LoadLibraryExW( L"wexhost.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32 )))
    {
        SetLastError( ERROR_NOT_SUPPORTED );
        return FALSE;
    }
    power_can = (wex_power_can_t)GetProcAddress( wexhost, "WexPowerCan" );
    power_do = (wex_power_do_t)GetProcAddress( wexhost, "WexPowerDo" );
    if (!power_can || !power_do)
    {
        FreeLibrary( wexhost );
        SetLastError( ERROR_NOT_SUPPORTED );
        return FALSE;
    }
    if ((err = power_can( WEX_POWER_LOCK, &can )) || can == WEX_POWER_NO)
    {
        FreeLibrary( wexhost );
        SetLastError( err ? err : ERROR_NOT_SUPPORTED );
        return FALSE;
    }

    if (!(ctx = malloc( sizeof(*ctx) )))
    {
        FreeLibrary( wexhost );
        SetLastError( ERROR_NOT_ENOUGH_MEMORY );
        return FALSE;
    }
    ctx->wexhost = wexhost;
    ctx->power_do = power_do;
    if (!(thread = CreateThread( NULL, 0, lock_workstation_thread, ctx, 0, NULL )))
    {
        err = GetLastError();
        free( ctx );
        FreeLibrary( wexhost );
        SetLastError( err );
        return FALSE;
    }
    CloseHandle( thread );
    return TRUE;
}

/***********************************************************************
 *		RegisterServicesProcess (USER32.@)
 */
int WINAPI RegisterServicesProcess(DWORD ServicesProcessId)
{
    FIXME("(0x%lx): stub\n", ServicesProcessId);
    return 0;
}

/***********************************************************************
 *		ShutdownBlockReasonCreate (USER32.@)
 */
BOOL WINAPI ShutdownBlockReasonCreate(HWND hwnd, LPCWSTR reason)
{
    FIXME("(%p, %s): stub\n", hwnd, debugstr_w(reason));
    SetLastError( ERROR_CALL_NOT_IMPLEMENTED );
    return FALSE;
}

/***********************************************************************
 *		ShutdownBlockReasonDestroy (USER32.@)
 */
BOOL WINAPI ShutdownBlockReasonDestroy(HWND hwnd)
{
    FIXME("(%p): stub\n", hwnd);
    SetLastError( ERROR_CALL_NOT_IMPLEMENTED );
    return FALSE;
}

const char *SPY_GetMsgName( UINT msg, HWND hwnd )
{
    char buf[128];
    NtUserMessageCall( hwnd, msg, ARRAYSIZE(buf), 0, buf, NtUserSpyGetMsgName, FALSE );
    return wine_dbg_sprintf( "%s", buf );
}

void SPY_EnterMessage( INT flag, HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam )
{
    if (TRACE_ON(message)) NtUserMessageCall( hwnd, msg, wparam, lparam, 0, NtUserSpyEnter, flag );
}

void SPY_ExitMessage( INT flag, HWND hwnd, UINT msg, LRESULT lreturn, WPARAM wparam, LPARAM lparam )
{
    if (TRACE_ON(message)) NtUserMessageCall( hwnd, msg, wparam, lparam, (void *)lreturn,
                                              NtUserSpyExit, flag );
}

/*
 * WAYLANDDRV: the secure desktop's presentation
 *
 * What winex11.drv/secure.c does on X11: a process on the desktop WinSta0\Winlogon (the consent window of the elevation
 * broker) has the screen and the input for itself. A Wayland client cannot take them, so it asks the compositor
 * (wex_exclusive_v1), which dims everything else, keeps the input from it, and refuses pictures of the screen meanwhile.
 * The compositor grants it to the system role alone, and ends it when the connection ends, so also after a crash.
 *
 * The server decides who may be on that desktop. A program that gives a desktop that name elsewhere is refused by the
 * compositor.
 *
 * Without the protection the window is shown as well: the elevation would otherwise not work at all in such a session.
 * That is written to stderr, which is the elevation broker's log, whatever the debug channels are.
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

#if 0
#pragma makedep unix
#endif

#include "config.h"

#include "waylanddrv.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(waylanddrv);

/* as in winex11.drv/secure.c */
static BOOL on_secure_desktop(void)
{
    static const WCHAR winlogon[] = {'W','i','n','l','o','g','o','n',0};
    WCHAR name[64];
    HDESK desktop;
    DWORD needed;

    if (!(desktop = NtUserGetThreadDesktop(GetCurrentThreadId()))) return FALSE;
    if (!NtUserGetObjectInformation(desktop, UOI_NAME, name, sizeof(name), &needed)) return FALSE;
    return !wcsicmp(name, winlogon);
}

/* Is the input on this thread's desktop? While the consent window has it, the programs behind have no keyboard, but on their
 * desktop nothing has changed: the active window stays active, as on Windows, and has the keys again afterwards. */
BOOL wayland_desktop_has_input(void)
{
    WCHAR input[64], own[64];
    BOOL ret = FALSE;
    HDESK desktop;
    DWORD needed;

    /* a desktop that may not be opened at all is the secure one, not our own */
    if (!(desktop = NtUserOpenInputDesktop(0, FALSE, MAXIMUM_ALLOWED))) return FALSE;
    if (NtUserGetObjectInformation(desktop, UOI_NAME, input, sizeof(input), &needed) &&
        NtUserGetObjectInformation(NtUserGetThreadDesktop(GetCurrentThreadId()), UOI_NAME, own, sizeof(own), &needed))
        ret = !wcsicmp(input, own);
    NtUserCloseDesktop(desktop);
    return ret;
}

/* explorer.exe is what Wine starts to own the desktop window of a desktop */
static BOOL is_desktop_manager(void)
{
    static const WCHAR explorer[] = {'e','x','p','l','o','r','e','r','.','e','x','e',0};
    const UNICODE_STRING *path = &NtCurrentTeb()->Peb->ProcessParameters->ImagePathName;
    unsigned int len = path->Length / sizeof(WCHAR), name_len = ARRAY_SIZE(explorer) - 1;

    return len >= name_len && !wcsnicmp(path->Buffer + len - name_len, explorer, name_len) &&
           (len == name_len || path->Buffer[len - name_len - 1] == '\\');
}

static void manager_native_environment(void *data, struct wex_window_manager_v1 *manager, const char *socket, const char *xdisplay)
{
}
static void manager_frame(void *data, struct wex_window_manager_v1 *manager, uint32_t frame, uint32_t sec_hi, uint32_t sec_lo, uint32_t nsec)
{
}
static void manager_shell_key(void *data, struct wex_window_manager_v1 *manager, uint32_t keysym, uint32_t modifiers, uint32_t state)
{
}
static const struct wex_window_manager_v1_listener manager_listener =
{
    manager_native_environment,
    manager_frame,
    manager_shell_key,
};

static void exclusive_granted(void *data, struct wex_exclusive_v1 *exclusive)
{
    *(const char **)data = NULL;
}
static void exclusive_refused(void *data, struct wex_exclusive_v1 *exclusive)
{
    *(const char **)data = "the compositor refused it (its log says why)";
}
static const struct wex_exclusive_v1_listener exclusive_listener = {exclusive_granted, exclusive_refused};

/* asks and waits for the answer; NULL when the screen is ours, else why not */
static const char *make_exclusive(void)
{
    const char *why = "the compositor did not answer";
    struct wex_window_manager_v1 *manager;
    struct wex_exclusive_v1 *exclusive;
    struct wl_event_queue *queue;
    struct wl_registry *registry;

    if (!process_wayland.wex_manager) return "the compositor is not wexcomp, or this is not the shell's socket";
    if (process_wayland.wex_manager_version < 23) return "the compositor is too old";

    /* A queue of its own, so that any thread can wait here. The version of the driver's own manager stays as it is. */
    if (!(queue = wl_display_create_queue(process_wayland.wl_display)) ||
        !(registry = wl_proxy_create_wrapper(process_wayland.wl_registry)))
        return "out of memory";
    wl_proxy_set_queue((struct wl_proxy *)registry, queue);
    manager = wl_registry_bind(registry, process_wayland.wex_manager_id, &wex_window_manager_v1_interface, 23);
    wl_proxy_wrapper_destroy(registry);
    if (!manager) return "out of memory";
    wex_window_manager_v1_add_listener(manager, &manager_listener, NULL);

    if (!(exclusive = wex_window_manager_v1_get_exclusive(manager))) return "out of memory";
    wex_exclusive_v1_add_listener(exclusive, &exclusive_listener, &why);
    wl_display_roundtrip_queue(process_wayland.wl_display, queue);
    /* the objects stay until the process ends: with them the compositor would end the hold */
    return why;
}

/**********************************************************************
 *          wayland_secure_exclusive
 *
 * Called before the process creates a surface. On the secure desktop the first call takes the screen and the input.
 */
void wayland_secure_exclusive(void)
{
    static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
    static LONG done;
    const char *why;

    if (ReadAcquire(&done)) return;
    pthread_mutex_lock(&mutex);
    if (!done)
    {
        if (on_secure_desktop() && !is_desktop_manager())
        {
            if ((why = make_exclusive()))
                MESSAGE("winewayland: the window on the secure desktop is shown WITHOUT protection from other programs: %s\n", why);
            else
                MESSAGE("winewayland: the window on the secure desktop has the screen and the input alone\n");
        }
        WriteRelease(&done, TRUE);
    }
    pthread_mutex_unlock(&mutex);
}

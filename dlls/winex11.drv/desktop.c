/*
 * X11DRV desktop window handling
 *
 * Copyright 2001 Alexandre Julliard
 * Copyright 2020 Zhiyi Zhang for CodeWeavers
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

#if 0
#pragma makedep unix
#endif

#include "config.h"
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <unistd.h>
#include <X11/Xatom.h>
#include <X11/cursorfont.h>
#include <X11/Xlib.h>

#include "x11drv.h"

/* avoid conflict with field names in included win32 headers */
#undef Status
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(x11drv);

static RECT host_primary_rect;
static BOOL retain_desktop( const WCHAR *name );
static int ignore_x_error( Display *display, XErrorEvent *event, void *arg );
static BOOL window_is_from_this_host( Display *display, Window win );

/* B121 review (M1): the desktop windows this feature retains carry a mark, so that the orphan scan finds only them: not by
 * a title (translated, and a Wine of another container or session can have a desktop with the same one) and not by a pid
 * alone. The mark is the user id, this boot's id and the pid namespace: a Wine of another container on the same X display
 * has the same user and boot ids but its own processes, whose pids mean nothing here (B121 follow-up, S1'). */
static BOOL retained_mark( char *buf, size_t size )
{
    char boot[64] = "", ns[64] = "";
    FILE *f;
    ssize_t nslen;
    size_t len;

    if ((f = fopen( "/proc/sys/kernel/random/boot_id", "r" )))
    {
        if (!fgets( boot, sizeof(boot), f )) boot[0] = 0;
        fclose( f );
    }
    len = strlen( boot );
    while (len && (boot[len - 1] == '\n' || boot[len - 1] == '\r')) boot[--len] = 0;
    if (!boot[0]) return FALSE;   /* no boot id: no mark, and so nothing is retained or destroyed */
    /* "pid:[4026531836]": the same for every process of one pid namespace. Unreadable: no mark, like a missing boot id (a
     * mark that could match another namespace's windows would be the very thing this check is for) */
    nslen = readlink( "/proc/self/ns/pid", ns, sizeof(ns) );
    /* a link that does not fit (no room for the terminator) or is not "pid:[...]" gives no mark rather than a shortened one */
    if (nslen <= 0 || nslen >= (ssize_t)sizeof(ns) || strncmp( ns, "pid:[", 5 )) return FALSE;
    ns[nslen] = 0;
    if (snprintf( buf, size, "%u:%s:%s", (unsigned int)getuid(), boot, ns ) >= (int)size) return FALSE;
    return TRUE;
}

static void mark_retained_desktop( Display *display, Window win )
{
    char mark[128];

    if (!retained_mark( mark, sizeof(mark) )) return;
    XChangeProperty( display, win, x11drv_atom( _WEX_RETAINED_DESKTOP ), XA_STRING, 8, PropModeReplace,
                     (unsigned char *)mark, strlen( mark ));
}

static BOOL window_has_retained_mark( Display *display, Window win )
{
    char mark[128];
    Atom type;
    int format;
    unsigned long nitems, left;
    unsigned char *data;
    BOOL ret = FALSE;

    if (!retained_mark( mark, sizeof(mark) )) return FALSE;
    X11DRV_expect_error( display, ignore_x_error, NULL );
    if (!XGetWindowProperty( display, win, x11drv_atom( _WEX_RETAINED_DESKTOP ), 0, 32, False, XA_STRING,
                             &type, &format, &nitems, &left, &data ) && data)
    {
        ret = type == XA_STRING && format == 8 && !left && nitems == strlen( mark ) && !memcmp( data, mark, nitems );
        XFree( data );
    }
    XSync( display, False );
    X11DRV_check_error();
    return ret;
}

#define _NET_WM_STATE_REMOVE 0
#define _NET_WM_STATE_ADD 1

/* Return TRUE if Wine is currently in virtual desktop mode */
BOOL is_virtual_desktop(void)
{
    return root_window != DefaultRootWindow( gdi_display );
}

static BOOL own_desktop;  /* this process made the X desktop window, or took it over */

/* Return TRUE if our windows are inside the X desktop window of another process. It goes when that process ends (unless the
 * X server was asked to keep it, see retain_desktop), and all windows inside it go with it, ours too: at any time. */
BOOL is_foreign_desktop(void)
{
    return is_virtual_desktop() && !own_desktop;
}

/***********************************************************************
 *		X11DRV_init_desktop
 *
 * Setup the desktop when not using the root window.
 */
void X11DRV_init_desktop( Window win )
{
    host_primary_rect = get_host_primary_monitor_rect();
    root_window = win;
    managed_mode = FALSE;  /* no managed windows in desktop mode */
}

/***********************************************************************
 *           X11DRV_CreateDesktop
 *
 * Create the X11 desktop window for the desktop mode.
 */
BOOL X11DRV_CreateDesktop( const WCHAR *name, UINT width, UINT height )
{
    XSetWindowAttributes win_attr;
    Window win;
    Display *display = thread_init_display();

    TRACE( "%s %ux%u\n", debugstr_w(name), width, height );

    /* Create window */
    win_attr.event_mask = ExposureMask | KeyPressMask | KeyReleaseMask | EnterWindowMask |
                          PointerMotionMask | ButtonPressMask | ButtonReleaseMask | FocusChangeMask |
                          StructureNotifyMask | PropertyChangeMask;
    win_attr.cursor = XCreateFontCursor( display, XC_top_left_arrow );

    if (default_visual.visual != DefaultVisual( display, DefaultScreen(display) ))
        win_attr.colormap = XCreateColormap( display, DefaultRootWindow(display),
                                             default_visual.visual, AllocNone );
    else
        win_attr.colormap = None;

    win = XCreateWindow( display, DefaultRootWindow(display),
                         0, 0, width, height, 0, default_visual.depth, InputOutput,
                         default_visual.visual, CWEventMask | CWCursor | CWColormap, &win_attr );
    if (!win) return FALSE;

    x11drv_xinput2_enable( display, win );
    if (retain_desktop( name ))
    {
        mark_retained_desktop( display, win );
        XSetCloseDownMode( display, RetainTemporary );
    }
    XFlush( display );

    own_desktop = TRUE;
    X11DRV_init_desktop( win );
    return TRUE;
}

/* B121: the session shell's X desktop window outlives the shell. The programs that run across a shell restart (B120) have
 * windows inside it, and a destroyed desktop window takes them with it. With WINE_X11_RETAIN_DESKTOP set (the session
 * scripts do), the X server keeps the dead desktop manager's resources, and the new manager takes the window over. */
static BOOL retain_desktop( const WCHAR *name )
{
    static const char default_name[] = "Default";
    const char *env = getenv( "WINE_X11_RETAIN_DESKTOP" );
    unsigned int i;

    if (!env || !*env || *env == '0') return FALSE;
    if (!name) return TRUE;  /* the caller has no name: the desktop is the one that was retained */
    /* the session shell's desktop only: another desktop a program makes goes with it when it ends */
    for (i = 0; default_name[i]; i++)
        if (!name[i] || (name[i] | 0x20) != (default_name[i] | 0x20)) return FALSE;
    return !name[i];
}

static int ignore_x_error( Display *display, XErrorEvent *event, void *arg )
{
    return 1;
}

/* the dead manager's own windows (the taskbar and the like) stay in the retained desktop: their process is gone */
static void destroy_dead_children( Display *display, Window desktop )
{
    Window root, parent, *children;
    unsigned int i, count;

    if (!window_has_retained_mark( display, desktop )) return;   /* only the desktop this feature retained */
    if (!XQueryTree( display, desktop, &root, &parent, &children, &count )) return;
    for (i = 0; i < count; i++)
    {
        Atom type;
        int format;
        unsigned long nitems, left;
        unsigned char *data;
        long pid = 0;

        X11DRV_expect_error( display, ignore_x_error, NULL );
        if (!XGetWindowProperty( display, children[i], x11drv_atom(_NET_WM_PID), 0, 1, False, XA_CARDINAL,
                                 &type, &format, &nitems, &left, &data ) && data)
        {
            if (nitems == 1 && format == 32) pid = *(long *)data;
            XFree( data );
        }
        XSync( display, False );
        X11DRV_check_error();
        /* after the expectation above has ended: window_is_from_this_host sets its own, and the two must not nest (the
         * desktop thread hung in the first version, B121 review) */
        if (pid > 0 && pid != getpid() && window_is_from_this_host( display, children[i] ) &&
            kill( pid, 0 ) == -1 && errno == ESRCH)
        {
            TRACE( "destroying %lx of the dead process %ld\n", children[i], pid );
            X11DRV_expect_error( display, ignore_x_error, NULL );
            XDestroyWindow( display, children[i] );
            XSync( display, False );
            X11DRV_check_error();
        }
    }
    if (children) XFree( children );
}

/* the pid in _NET_WM_PID is only ours to judge when the client runs on this machine (WM_CLIENT_MACHINE) */
static BOOL window_is_from_this_host( Display *display, Window win )
{
    XTextProperty prop;
    char host[256];
    BOOL same = FALSE;

    if (gethostname( host, sizeof(host) )) return FALSE;
    host[sizeof(host) - 1] = 0;
    X11DRV_expect_error( display, ignore_x_error, NULL );
    if (XGetWMClientMachine( display, win, &prop ))
    {
        if (prop.value && prop.nitems && prop.nitems < sizeof(host) && prop.format == 8)
            same = !strncmp( (char *)prop.value, host, prop.nitems ) && !host[prop.nitems];
        XFree( prop.value );
    }
    XSync( display, False );
    X11DRV_check_error();
    return same;
}

static BOOL window_owner_is_dead( Display *display, Window win )
{
    Atom type;
    int format;
    unsigned long nitems, left;
    unsigned char *data;
    long pid = 0;
    BOOL dead = FALSE;

    X11DRV_expect_error( display, ignore_x_error, NULL );
    if (!XGetWindowProperty( display, win, x11drv_atom(_NET_WM_PID), 0, 1, False, XA_CARDINAL,
                             &type, &format, &nitems, &left, &data ) && data)
    {
        if (nitems == 1 && format == 32) pid = *(long *)data;
        XFree( data );
    }
    XSync( display, False );
    X11DRV_check_error();
    if (pid > 0 && pid != getpid() && window_is_from_this_host( display, win ) &&
        kill( pid, 0 ) == -1 && errno == ESRCH) dead = TRUE;
    return dead;
}

static void destroy_orphans_in( Display *display, Window parent, Window ours, int depth )
{
    Window root, up, *children;
    unsigned int i, count;

    X11DRV_expect_error( display, ignore_x_error, NULL );
    if (!XQueryTree( display, parent, &root, &up, &children, &count )) count = 0, children = NULL;
    XSync( display, False );
    X11DRV_check_error();
    for (i = 0; i < count; i++)
    {
        if (children[i] == ours) continue;
        if (window_has_retained_mark( display, children[i] ) && window_owner_is_dead( display, children[i] ))
        {
            WARN( "destroying the desktop window %lx of a manager that is gone\n", children[i] );
            X11DRV_expect_error( display, ignore_x_error, NULL );
            XDestroyWindow( display, children[i] );
            XSync( display, False );
            X11DRV_check_error();
        }
        else if (depth > 0) destroy_orphans_in( display, children[i], ours, depth - 1 );  /* a window manager's frames */
    }
    if (children) XFree( children );
}

/***********************************************************************
 *           X11DRV_destroy_orphan_desktops
 *
 * With the X server keeping a dead manager's resources (WINE_X11_RETAIN_DESKTOP), a manager that died together with its
 * wineserver (no other Wine program held the server) leaves no stored window id to take over, and its desktop window,
 * taskbar and desktop view would stay on screen, orphaned, above the new desktop. The new manager destroys the windows
 * that carry this session's retained-desktop mark (_WEX_RETAINED_DESKTOP: user, boot and pid namespace) and whose
 * _NET_WM_PID is a process that no longer exists (with their children), except its own. Not by title: a title is translated,
 * and a Wine of another container has the same one.
 */
void X11DRV_destroy_orphan_desktops( Window ours )
{
    Display *display = thread_init_display();

    if (!retain_desktop( NULL ) || !is_virtual_desktop()) return;
    destroy_orphans_in( display, DefaultRootWindow( display ), ours, 1 );
    XFlush( display );
}

/* whether the X window still exists */
BOOL x_window_exists( Display *display, Window win, XWindowAttributes *attrs )
{
    int ok;

    X11DRV_expect_error( display, ignore_x_error, NULL );
    ok = XGetWindowAttributes( display, win, attrs );
    XSync( display, False );
    return !X11DRV_check_error() && ok;
}

/* The old desktop window is left behind and not taken over. It must not stay: it is a full-screen window of the dead
 * manager, covering the new desktop (a blank screen) and listed by the window manager as a second "Wine Desktop". It goes
 * with the dead manager's taskbar and the windows of the programs inside it, as before B121, when the manager's
 * connection closing took them. */
static void destroy_retained_desktop( Display *display, Window old )
{
    XWindowAttributes attrs;

    if (!x_window_exists( display, old, &attrs )) return;
    WARN( "destroying the retained desktop window %lx\n", old );
    X11DRV_expect_error( display, ignore_x_error, NULL );
    XDestroyWindow( display, old );
    XSync( display, False );
    X11DRV_check_error();
}

/* Wine tests only (a test of the failed takeover): WINE_X11_RETAIN_TEST_REFUSE set refuses the takeover as if another
 * client held the window's events */
static BOOL test_refuse_takeover(void)
{
    const char *env = getenv( "WINE_X11_RETAIN_TEST_REFUSE" );
    return env && *env && *env != '0';
}

/* The old connection can still be closing when the replacement starts (the manager was killed): the window is not there
 * yet or still held. A short wait, 20 tries of 50 ms. */
#define ADOPT_TRIES 20

/***********************************************************************
 *           X11DRV_adopt_desktop
 *
 * The desktop manager that replaces a dead one takes over the X window the dead one left (the stored id): returns FALSE
 * when there is none (not retained, or gone), and the window this process made is used. When the window is there and
 * cannot be taken over, it is destroyed (see destroy_retained_desktop), so that the window made here is the only one.
 */
BOOL X11DRV_adopt_desktop( Window old )
{
    Display *display = thread_init_display();
    XWindowAttributes attrs;
    XSetWindowAttributes win_attr;
    Window ours = root_window;
    unsigned int tries;
    BOOL taken = FALSE;

    if (!old || old == ours || !is_virtual_desktop() || old == DefaultRootWindow( display ))
    {
        if (old != ours)  /* the same id is this process's own window: nothing was left behind */
            WARN( "no desktop window to take over: stored %lx, ours %lx, virtual desktop %d\n", old, ours, is_virtual_desktop() );
        return FALSE;
    }

    if (!retain_desktop( NULL ))
    {
        WARN( "the desktop window %lx is not taken over: WINE_X11_RETAIN_DESKTOP is not set\n", old );
        destroy_retained_desktop( display, old );
        return FALSE;
    }

    for (tries = 0; !x_window_exists( display, old, &attrs ); tries++)
    {
        if (tries >= ADOPT_TRIES)
        {
            WARN( "the desktop window %lx is gone\n", old );
            return FALSE;
        }
        usleep( 50000 );
    }

    TRACE( "taking over the desktop window %lx from %lx\n", old, ours );
    /* the dead manager's ButtonPress selection is still held by the X server (one client only), and the shell's own windows cover the desktop */
    win_attr.event_mask = ExposureMask | KeyPressMask | KeyReleaseMask | EnterWindowMask |
                          PointerMotionMask | ButtonReleaseMask | FocusChangeMask |
                          StructureNotifyMask | PropertyChangeMask;
    win_attr.cursor = XCreateFontCursor( display, XC_top_left_arrow );
    for (tries = 0; tries < ADOPT_TRIES && !taken; tries++)
    {
        if (tries) usleep( 50000 );
        if (test_refuse_takeover()) break;
        X11DRV_expect_error( display, ignore_x_error, NULL );
        XChangeWindowAttributes( display, old, CWEventMask | CWCursor, &win_attr );
        XSync( display, False );
        taken = !X11DRV_check_error();
    }
    if (!taken)  /* another client refuses part of the mask: the window made here is the desktop, and the old one goes */
    {
        WARN( "cannot take over the desktop window %lx\n", old );
        destroy_retained_desktop( display, old );
        return FALSE;
    }
    if (XGetWindowAttributes( display, ours, &attrs ))
        XResizeWindow( display, old, attrs.width, attrs.height );
    X11DRV_expect_error( display, ignore_x_error, NULL );  /* a button selection of the dead manager may remain */
    x11drv_xinput2_enable( display, old );
    XSync( display, False );
    X11DRV_check_error();
    X11DRV_init_desktop( old );
    XDestroyWindow( display, ours );
    destroy_dead_children( display, old );
    XFlush( display );
    return TRUE;
}

BOOL is_desktop_fullscreen(void)
{
    RECT primary_rect = NtUserGetPrimaryMonitorRect();
    return (primary_rect.right - primary_rect.left == host_primary_rect.right - host_primary_rect.left &&
            primary_rect.bottom - primary_rect.top == host_primary_rect.bottom - host_primary_rect.top);
}

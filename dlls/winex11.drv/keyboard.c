/*
 * X11 keyboard driver
 *
 * Copyright 1993 Bob Amstadt
 * Copyright 1996 Albrecht Kleine
 * Copyright 1997 David Faure
 * Copyright 1998 Morten Welinder
 * Copyright 1998 Ulrich Weigand
 * Copyright 1999 Ove Kåven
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

#include <X11/Xatom.h>
#include <X11/keysym.h>
#include <X11/Xlib.h>
#include <X11/Xresource.h>
#include <X11/Xutil.h>
#include <X11/XKBlib.h>

#ifdef SONAME_LIBXKBREGISTRY
#include <xkbcommon/xkbregistry.h>
#endif

#include <ctype.h>
#include <limits.h>
#include <stdarg.h>
#include <string.h>

#include <dlfcn.h>

#include "x11drv.h"

#include "wingdi.h"
#include "winuser.h"
#include "winreg.h"
#include "winnls.h"
#include "kbd.h"
#include "wine/server.h"
#include "wine/debug.h"
#include "wine/list.h"
#include "wine/wex_layout_keys.h"

#ifdef HAVE_LINUX_INPUT_H
#include <linux/input.h>
#elif defined HAVE_DEV_EVDEV_INPUT_H
#include <dev/evdev/input.h>
#else
#define KEY_KPDOT 83
#endif

/* log format (add 0-padding as appropriate):
    keycode  %u  as in output from xev
    keysym   %lx as in X11/keysymdef.h
    vkey     %X  as in winuser.h
    scancode %x
*/
WINE_DEFAULT_DEBUG_CHANNEL(keyboard);
WINE_DECLARE_DEBUG_CHANNEL(key);

struct layout
{
    struct list entry;

    int xkb_group;
    char *xkb_layout;

    LANGID lang;
    DWORD klid;
    WORD layout_id;
};

static const unsigned int ControlMask = 1 << 2;

static int min_keycode, max_keycode, keysyms_per_keycode;
static WORD default_keyc2scan[0x100];
/* the layouts of the X server's keyboard map are its groups; each has its own virtual keys and, if there are several, its HKL */
static WORD group_keyc2vkey[XkbNumKbdGroups][256];
static HKL group_hkl[XkbNumKbdGroups];
static BOOL group_altgr[XkbNumKbdGroups]; /* the right Alt key is AltGr in that group */
static unsigned int altgr_modifier = Mod5Mask; /* what X has in the state while AltGr is down */
static BOOL altgr_control_sent; /* a left Ctrl key that nobody pressed went down with AltGr */
static int nb_groups = 1, active_group;
static BYTE pressed_group[256];  /* group + 1 with which a key went down */
int xkb_event_base = 0;
static BOOL use_xkb;

static void init_default_keyc2scan( Display *display )
{
    static const struct
    {
        WORD scancode;
        KeySym keysym;
    } keysym_map[] =
    {
        {0x01, XK_Escape}, {0x02, XK_1}, {0x03, XK_2}, {0x04, XK_3}, {0x05, XK_4}, {0x06, XK_5},
        {0x07, XK_6}, {0x08, XK_7}, {0x09, XK_8}, {0x0a, XK_9}, {0x0b, XK_0}, {0x0c, XK_minus},
        {0x0d, XK_equal}, {0x0e, XK_BackSpace}, {0x0f, XK_Tab}, {0x10, XK_q}, {0x11, XK_w},
        {0x12, XK_e}, {0x13, XK_r}, {0x14, XK_t}, {0x15, XK_y}, {0x16, XK_u}, {0x17, XK_i},
        {0x18, XK_o}, {0x19, XK_p}, {0x1a, XK_bracketleft}, {0x1b, XK_bracketright}, {0x1c, XK_Return},
        {0x1d, XK_Control_L}, {0x1e, XK_a}, {0x1f, XK_s}, {0x20, XK_d}, {0x21, XK_f}, {0x22, XK_g},
        {0x23, XK_h}, {0x24, XK_j}, {0x25, XK_k}, {0x26, XK_l}, {0x27, XK_semicolon},
        {0x28, XK_apostrophe}, {0x29, XK_grave}, {0x2a, XK_Shift_L}, {0x2b, XK_backslash},
        {0x2c, XK_z}, {0x2d, XK_x}, {0x2e, XK_c}, {0x2f, XK_v}, {0x30, XK_b}, {0x31, XK_n},
        {0x32, XK_m}, {0x33, XK_comma}, {0x34, XK_period}, {0x35, XK_slash}, {0x36, XK_Shift_R},
        {0x37, XK_asterisk}, {0x38, XK_Alt_L}, {0x38, XK_Meta_L}, {0x39, XK_space}, {0x3a, XK_Caps_Lock},
        {0x3b, XK_F1}, {0x3c, XK_F2}, {0x3d, XK_F3}, {0x3e, XK_F4}, {0x3f, XK_F5}, {0x40, XK_F6},
        {0x41, XK_F7}, {0x42, XK_F8}, {0x43, XK_F9}, {0x44, XK_F10}, {0x45, XK_Num_Lock},
        {0x46, XK_Scroll_Lock}, {0x47, XK_KP_7}, {0x48, XK_KP_8}, {0x49, XK_KP_9},
        {0x4a, XK_KP_Subtract}, {0x4b, XK_KP_4}, {0x4c, XK_KP_5}, {0x4d, XK_KP_6},
        {0x4e, XK_KP_Add}, {0x4f, XK_KP_1}, {0x50, XK_KP_2}, {0x51, XK_KP_3},
        {0x52, XK_KP_0}, {0x53, XK_KP_Decimal}, {0x57, XK_F11}, {0x58, XK_F12},

        {0x11c, XK_KP_Enter}, {0x11d, XK_Control_R}, {0x135, XK_KP_Divide},
        {0x138, XK_Alt_R}, {0x138, XK_Meta_R}, {0x138, XK_ISO_Level3_Shift},
        {0x147, XK_Home}, {0x148, XK_Up}, {0x149, XK_Page_Up},
        {0x14b, XK_Left}, {0x14d, XK_Right}, {0x14f, XK_End},
        {0x150, XK_Down}, {0x151, XK_Page_Down}, {0x152, XK_Insert}, {0x153, XK_Delete},
        {0x15b, XK_Super_L}, {0x15c, XK_Super_R}, {0x15d, XK_Menu},
    };

    for (unsigned int keyc = min_keycode; keyc <= max_keycode; keyc++)
    {
        XKeyEvent event = { .display = display, .keycode = keyc };
        unsigned int i;
        KeySym keysym;

        if (!(keysym = XLookupKeysym( &event, 0 ))) continue;
        for (i = 0; i < ARRAY_SIZE(keysym_map); i++) if (keysym_map[i].keysym == keysym) break;
        if (i < ARRAY_SIZE(keysym_map)) default_keyc2scan[keyc - min_keycode] = keysym_map[i].scancode;
        else WARN( "Failed to map keyc %#x keysym %#lx\n", keyc, keysym );
    }
}

static WORD keyc2scan( unsigned int keycode, unsigned int state )
{
    unsigned int key = keycode - 8;

    if (!use_xkb) return default_keyc2scan[keycode - min_keycode];

    /* base keys can be mapped directly */
    if (key <= KEY_KPDOT) return key;

#ifdef KEY_SYSRQ
    /* map keys found in KBDTABLES definitions (Txx Xxx Yxx macros) */
    switch (key)
    {
    case 84 /* ISO_Level3_Shift */: return 0x005a; /* T5A / VK_OEM_WSCTRL */
    case KEY_SYSRQ: return 0x0054; /* T54 / VK_SNAPSHOT */
    case KEY_102ND: return 0x0056; /* T56 / VK_OEM_102 */
    case KEY_F11: return 0x0057; /* T57 / VK_F11 */
    case KEY_F12: return 0x0058; /* T58 / VK_F12 */
    case KEY_LINEFEED: return 0x0059; /* T59 / VK_CLEAR */
    case KEY_EXIT: return 0x005b; /* T5B / VK_OEM_FINISH */
    case KEY_OPEN: return 0x005c; /* T5C / VK_OEM_JUMP */
    /* FIXME: map a KEY to T5D / VK_EREOF */
    /* FIXME: map a KEY to T5E / VK_OEM_BACKTAB */
    case KEY_COMPOSE: return 0x005f; /* T5F / VK_OEM_AUTO */
    case KEY_SCALE: return 0x0062; /* T62 / VK_ZOOM */
    case KEY_HELP: return 0x0063; /* T63 / VK_HELP */
    case KEY_F13: return 0x0064; /* T64 / VK_F13 */
    case KEY_F14: return 0x0065; /* T65 / VK_F14 */
    case KEY_F15: return 0x0066; /* T66 / VK_F15 */
    case KEY_F16: return 0x0067; /* T67 / VK_F16 */
    case KEY_F17: return 0x0068; /* T68 / VK_F17 */
    case KEY_F18: return 0x0069; /* T69 / VK_F18 */
    case KEY_F19: return 0x006a; /* T6A / VK_F19 */
    case KEY_F20: return 0x006b; /* T6B / VK_F20 */
    case KEY_F21: return 0x006c; /* T6C / VK_F21 */
    case KEY_F22: return 0x006d; /* T6D / VK_F22 */
    case KEY_F23: return 0x006e; /* T6E / VK_F23 */
    /* FIXME: map a KEY to T6F / VK_OEM_PA3 */
    case KEY_COMPUTER: return 0x0071; /* T71 / VK_OEM_RESET */
    case KEY_RO: return 0x0073; /* T73 / VK_ABNT_C1 */
    case KEY_F24: return 0x0076; /* T76 / VK_F24 */
    case KEY_KPPLUSMINUS: return 0x007b; /* T7B / VK_OEM_PA1 */
    /* FIXME: map a KEY to T7C / VK_TAB */
    /* FIXME: map a KEY to T7E / VK_ABNT_C2 */
    /* FIXME: map a KEY to T7F / VK_OEM_PA2 */
    case KEY_PREVIOUSSONG: return 0x0110; /* X10 / VK_MEDIA_PREV_TRACK */
    case KEY_NEXTSONG: return 0x0119; /* X19 / VK_MEDIA_NEXT_TRACK */
    case KEY_KPENTER: return 0x011c; /* X1C / VK_RETURN */
    case KEY_RIGHTCTRL: return 0x011d; /* X1D / VK_RCONTROL */
    case KEY_MUTE: return 0x0120; /* X20 / VK_VOLUME_MUTE */
    case KEY_PROG2: return 0x0121; /* X21 / VK_LAUNCH_APP2 */
    case KEY_PLAYPAUSE: return 0x0122; /* X22 / VK_MEDIA_PLAY_PAUSE */
    case KEY_STOPCD: return 0x0124; /* X24 / VK_MEDIA_STOP */
    case KEY_VOLUMEDOWN: return 0x012e; /* X2E / VK_VOLUME_DOWN */
    case KEY_VOLUMEUP: return 0x0130; /* X30 / VK_VOLUME_UP */
    case KEY_HOMEPAGE: return 0x0132; /* X32 / VK_BROWSER_HOME */
    case KEY_KPSLASH: return 0x0135; /* X35 / VK_DIVIDE */
    case KEY_PRINT: return 0x0137; /* X37 / VK_SNAPSHOT */
    case KEY_RIGHTALT: return 0x0138; /* X38 / VK_RMENU */
    case KEY_CANCEL: return 0x0146; /* X46 / VK_CANCEL */
    case KEY_HOME: return 0x0147; /* X47 / VK_HOME */
    case KEY_UP: return 0x0148; /* X48 / VK_UP */
    case KEY_PAGEUP: return 0x0149; /* X49 / VK_PRIOR */
    case KEY_LEFT: return 0x014b; /* X4B / VK_LEFT */
    case KEY_RIGHT: return 0x014d; /* X4D / VK_RIGHT */
    case KEY_END: return 0x014f; /* X4F / VK_END */
    case KEY_DOWN: return 0x0150; /* X50 / VK_DOWN */
    case KEY_PAGEDOWN: return 0x0151; /* X51 / VK_NEXT */
    case KEY_INSERT: return 0x0152; /* X52 / VK_INSERT */
    case KEY_DELETE: return 0x0153; /* X53 / VK_DELETE */
    case KEY_LEFTMETA: return 0x015b; /* X5B / VK_LWIN */
    case KEY_RIGHTMETA: return 0x015c; /* X5C / VK_RWIN */
    case KEY_MENU: return 0x015d; /* X5D / VK_APPS */
    case KEY_POWER: return 0x015e; /* X5E / VK_POWER */
    case KEY_SLEEP: return 0x015f; /* X5F / VK_SLEEP */
    case KEY_FIND: return 0x0165; /* X65 / VK_BROWSER_SEARCH */
    case KEY_BOOKMARKS: return 0x0166; /* X66 / VK_BROWSER_FAVORITES */
    case KEY_REFRESH: return 0x0167; /* X67 / VK_BROWSER_REFRESH */
    case KEY_STOP: return 0x0168; /* X68 / VK_BROWSER_STOP */
    case KEY_FORWARD: return 0x0169; /* X69 / VK_BROWSER_FORWARD */
    case KEY_BACK: return 0x016a; /* X6A / VK_BROWSER_BACK */
    case KEY_PROG1: return 0x016b; /* X6B / VK_LAUNCH_APP1 */
    case KEY_MAIL: return 0x016c; /* X6C / VK_LAUNCH_MAIL */
    case KEY_MEDIA: return 0x016d; /* X6D / VK_LAUNCH_MEDIA_SELECT */
    case KEY_PAUSE:
        if (state & ControlMask) return 0x0146; /* X46 / VK_CANCEL */
        return 0x021d; /* Y1D / VK_PAUSE */
    }
#else
    FIXME( "evdev keycodes not available, scancode mapping is going to be broken\n" );
#endif

    /* otherwise just make up some extended scancode */
    return 0x200 | (key & 0x7f);
}

static int NumLockMask, ScrollLockMask, AltGrMask; /* mask in the XKeyEvent state */

static pthread_mutex_t kbd_mutex = PTHREAD_MUTEX_INITIALIZER;
static struct list xkb_layouts = LIST_INIT( xkb_layouts );

static char KEYBOARD_MapDeadKeysym(KeySym keysym);

static const WCHAR keyboard_layouts_keyW[] =
{
    '\\','R','e','g','i','s','t','r','y',
    '\\','M','a','c','h','i','n','e',
    '\\','S','y','s','t','e','m',
    '\\','C','u','r','r','e','n','t','C','o','n','t','r','o','l','S','e','t',
    '\\','C','o','n','t','r','o','l',
    '\\','K','e','y','b','o','a','r','d',' ','L','a','y','o','u','t','s'
};

static ULONG query_reg_ascii_value( HKEY hkey, const char *name, KEY_VALUE_PARTIAL_INFORMATION *info, ULONG size )
{
    WCHAR nameW[64];

    asciiz_to_unicode( nameW, name );
    return query_reg_value( hkey, nameW, info, size );
}

static WORD get_layout_id_from_klid( DWORD klid )
{
    static WORD next_layout_id = 0x100;

    char buffer[2048];
    KEY_VALUE_PARTIAL_INFORMATION *value = (KEY_VALUE_PARTIAL_INFORMATION *)buffer;
    WORD layout_id = 0;
    HKEY hkey = NULL, subkey;
    WCHAR name[16];

    TRACE( "klid %08x\n", klid );

    if (!HIWORD(klid)) return 0;
    if (klid == -1) goto done;

    snprintf( buffer, sizeof(buffer), "%08x", klid );
    asciiz_to_unicode( name, buffer );

    if (!(hkey = reg_open_key( NULL, keyboard_layouts_keyW, sizeof(keyboard_layouts_keyW) ))) goto done;

    if (!(subkey = reg_open_key( hkey, name, 8 * sizeof(WCHAR) ))) goto done;

    if (query_reg_ascii_value( subkey, "Layout Id", value, sizeof(buffer) ) && value->Type == REG_SZ)
        layout_id = wcstoul( (const WCHAR *)value->Data, NULL, 16 );
    NtClose( subkey );

done:
    if (hkey) NtClose( hkey );
    if (!layout_id) layout_id = next_layout_id++;
    TRACE( "layout_id %04x\n", layout_id );
    return layout_id;
}

static struct layout *create_layout_from_xkb( int xkb_group, const char *xkb_layout, LANGID lang, DWORD klid )
{
    struct layout *layout;
    WORD index = 0;

    TRACE( "xkb_group %u, xkb_layout %s, lang %04x, klid %08x\n", xkb_group, xkb_layout, lang, klid );

    LIST_FOR_EACH_ENTRY( layout, &xkb_layouts, struct layout, entry )
    {
        if (!strcmp( layout->xkb_layout, xkb_layout ))
        {
            TRACE( "Found existing layout entry %p, lang %04x, klid %08x, layout_id %04x\n",
                   layout, layout->lang, layout->klid, layout->layout_id );
            if (layout->xkb_group == -1) layout->xkb_group = xkb_group;
            return layout;
        }
        if (lang == layout->lang && HIWORD(layout->klid) >= 0x20) index++;
    }

    if (!(layout = calloc( 1, sizeof(*layout) + strlen( xkb_layout ) + 1 )))
    {
        WARN( "Failed to allocate memory for Xkb layout entry\n" );
        return NULL;
    }
    list_add_tail( &xkb_layouts, &layout->entry );

    layout->xkb_group = xkb_group;
    layout->xkb_layout = strcpy( (char *)(layout + 1), xkb_layout );

    layout->lang = lang;
    layout->klid = !klid ? MAKELONG(lang, 0) : (klid == -1) ? MAKELONG(lang, index + 0x20) : klid;
    layout->layout_id = get_layout_id_from_klid( klid );

    TRACE( "Created layout entry %p, lang %04x, klid %08x, layout_id %04x\n", layout, layout->lang, layout->klid, layout->layout_id );
    return layout;
}

/* Keyboard translation tables */
#define MAIN_LEN 49
static const WORD main_key_vkey_qwerty[MAIN_LEN] =
{
/* NOTE: this layout must concur with the scan codes layout above */
   VK_OEM_3,'1','2','3','4','5','6','7','8','9','0',VK_OEM_MINUS,VK_OEM_PLUS,
   'Q','W','E','R','T','Y','U','I','O','P',VK_OEM_4,VK_OEM_6,
   'A','S','D','F','G','H','J','K','L',VK_OEM_1,VK_OEM_7,VK_OEM_5,
   'Z','X','C','V','B','N','M',VK_OEM_COMMA,VK_OEM_PERIOD,VK_OEM_2,
   VK_OEM_102 /* the 102nd key (actually to the right of l-shift) */
};

static const WORD main_key_vkey_qwerty_jp106[MAIN_LEN] =
{
/* NOTE: this layout must concur with the scan codes layout above */
   '1','2','3','4','5','6','7','8','9','0',VK_OEM_MINUS,VK_OEM_7,VK_OEM_5,
   'Q','W','E','R','T','Y','U','I','O','P',VK_OEM_3,VK_OEM_4,
   'A','S','D','F','G','H','J','K','L',VK_OEM_PLUS,VK_OEM_1,VK_OEM_6,
   'Z','X','C','V','B','N','M',VK_OEM_COMMA,VK_OEM_PERIOD,VK_OEM_2,
   VK_OEM_102 /* the 102nd key (actually to the left of r-shift) */
};

static const WORD main_key_vkey_qwerty_v2[MAIN_LEN] =
{
/* NOTE: this layout must concur with the scan codes layout above */
   VK_OEM_5,'1','2','3','4','5','6','7','8','9','0',VK_OEM_PLUS,VK_OEM_4,
   'Q','W','E','R','T','Y','U','I','O','P',VK_OEM_6,VK_OEM_1,
   'A','S','D','F','G','H','J','K','L',VK_OEM_3,VK_OEM_7,VK_OEM_2,
   'Z','X','C','V','B','N','M',VK_OEM_COMMA,VK_OEM_PERIOD,VK_OEM_MINUS,
   VK_OEM_102 /* the 102nd key (actually to the right of l-shift) */
};

static const WORD main_key_vkey_qwertz[MAIN_LEN] =
{
/* NOTE: this layout must concur with the scan codes layout above */
   VK_OEM_3,'1','2','3','4','5','6','7','8','9','0',VK_OEM_MINUS,VK_OEM_PLUS,
   'Q','W','E','R','T','Z','U','I','O','P',VK_OEM_4,VK_OEM_6,
   'A','S','D','F','G','H','J','K','L',VK_OEM_1,VK_OEM_7,VK_OEM_5,
   'Y','X','C','V','B','N','M',VK_OEM_COMMA,VK_OEM_PERIOD,VK_OEM_2,
   VK_OEM_102 /* the 102nd key (actually to the right of l-shift) */
};

static const WORD main_key_vkey_abnt_qwerty[MAIN_LEN] =
{
/* NOTE: this layout must concur with the scan codes layout above */
   VK_OEM_3,'1','2','3','4','5','6','7','8','9','0',VK_OEM_MINUS,VK_OEM_PLUS,
   'Q','W','E','R','T','Y','U','I','O','P',VK_OEM_4,VK_OEM_6,
   'A','S','D','F','G','H','J','K','L',VK_OEM_1,VK_OEM_8,VK_OEM_5,
   VK_OEM_7,'Z','X','C','V','B','N','M',VK_OEM_COMMA,VK_OEM_PERIOD,VK_OEM_2,
   VK_OEM_102, /* the 102nd key (actually to the right of l-shift) */
};

static const WORD main_key_vkey_azerty[MAIN_LEN] =
{
/* NOTE: this layout must concur with the scan codes layout above */
   VK_OEM_7,'1','2','3','4','5','6','7','8','9','0',VK_OEM_4,VK_OEM_PLUS,
   'A','Z','E','R','T','Y','U','I','O','P',VK_OEM_6,VK_OEM_1,
   'Q','S','D','F','G','H','J','K','L','M',VK_OEM_3,VK_OEM_5,
   'W','X','C','V','B','N',VK_OEM_COMMA,VK_OEM_PERIOD,VK_OEM_2,VK_OEM_8,
   VK_OEM_102 /* the 102nd key (actually to the right of l-shift) */
};

static const WORD main_key_vkey_dvorak[MAIN_LEN] =
{
/* NOTE: this layout must concur with the scan codes layout above */
   VK_OEM_3,'1','2','3','4','5','6','7','8','9','0',VK_OEM_4,VK_OEM_6,
   VK_OEM_7,VK_OEM_COMMA,VK_OEM_PERIOD,'P','Y','F','G','C','R','L',VK_OEM_2,VK_OEM_PLUS,
   'A','O','E','U','I','D','H','T','N','S',VK_OEM_MINUS,VK_OEM_5,
   VK_OEM_1,'Q','J','K','X','B','M','W','V','Z',
   VK_OEM_102 /* the 102nd key (actually to the right of l-shift) */
};

/*** DEFINE YOUR NEW LANGUAGE-SPECIFIC MAPPINGS BELOW, SEE EXISTING TABLES */

/* the VK mappings for the main keyboard will be auto-assigned as before,
   so what we have here is just the character tables */
/* order: Normal, Shift, AltGr, Shift-AltGr */
/* We recommend you write just what is guaranteed to be correct (i.e. what's
   written on the keycaps), not the bunch of special characters behind AltGr
   and Shift-AltGr if it can vary among different X servers */
/* These tables serve to guess the keyboard type and scancode mapping.
   Complete modeling is not important, identification/discrimination is. */
/* Remember that your 102nd key (to the right of l-shift) should be on a
   separate line, see existing tables */
/* If Wine fails to match your new table, use WINEDEBUG=+key to find out why */
/* Remember to also add your new table to the layout index table far below! */

/*** United States keyboard layout (mostly contributed by Uwe Bonnes) */
static const char main_key_US[MAIN_LEN][4] =
{
 "`~","1!","2@","3#","4$","5%","6^","7&","8*","9(","0)","-_","=+",
 "qQ","wW","eE","rR","tT","yY","uU","iI","oO","pP","[{","]}",
 "aA","sS","dD","fF","gG","hH","jJ","kK","lL",";:","'\"","\\|",
 "zZ","xX","cC","vV","bB","nN","mM",",<",".>","/?"
};

/*** United States keyboard layout (phantom key version) */
/* (XFree86 reports the <> key even if it's not physically there) */
static const char main_key_US_phantom[MAIN_LEN][4] =
{
 "`~","1!","2@","3#","4$","5%","6^","7&","8*","9(","0)","-_","=+",
 "qQ","wW","eE","rR","tT","yY","uU","iI","oO","pP","[{","]}",
 "aA","sS","dD","fF","gG","hH","jJ","kK","lL",";:","'\"","\\|",
 "zZ","xX","cC","vV","bB","nN","mM",",<",".>","/?",
 "<>" /* the phantom key */
};

/*** United States keyboard layout (dvorak version) */
static const char main_key_US_dvorak[MAIN_LEN][4] =
{
 "`~","1!","2@","3#","4$","5%","6^","7&","8*","9(","0)","[{","]}",
 "'\"",",<",".>","pP","yY","fF","gG","cC","rR","lL","/?","=+",
 "aA","oO","eE","uU","iI","dD","hH","tT","nN","sS","-_","\\|",
 ";:","qQ","jJ","kK","xX","bB","mM","wW","vV","zZ"
};

/*** United States keyboard layout (programmer dvorak version) */
static const char main_key_US_programmer_dvorak[MAIN_LEN][4] =
{
    "$~","&%","[7","{5","}3","(1","=9","*0",")2","+4","]6","!8","#`",
    ";:",",<",".>","pP","yY","fF","gG","cC","rR","lL","/?","@^",
    "aA","oO","eE","uU","iI","dD","hH","tT","nN","sS","-_","\\|",
    "'\"","qQ","jJ","kK","xX","bB","mM","wW","vV","zZ"
};

/*** United States keyboard layout (dvorak phantom key version) */
static const char main_key_US_dvorak_phantom[MAIN_LEN][4] =
{
 "`~","1!","2@","3#","4$","5%","6^","7&","8*","9(","0)","[{","]}",
 "'\"",",<",".>","pP","yY","fF","gG","cC","rR","lL","/?","=+",
 "aA","oO","eE","uU","iI","dD","hH","tT","nN","sS","-_","\\|",
 ";:","qQ","jJ","kK","xX","bB","mM","wW","vV","zZ",
 "<>"
};

/*** British keyboard layout */
static const char main_key_UK[MAIN_LEN][4] =
{
 "`","1!","2\"","3\xa3","4$","5%","6^","7&","8*","9(","0)","-_","=+",
 "qQ","wW","eE","rR","tT","yY","uU","iI","oO","pP","[{","]}",
 "aA","sS","dD","fF","gG","hH","jJ","kK","lL",";:","'@","#~",
 "zZ","xX","cC","vV","bB","nN","mM",",<",".>","/?",
 "\\|"
};

/*** French keyboard layout (setxkbmap fr) */
static const char main_key_FR[MAIN_LEN][4] =
{
 "\xb2","&1","\xe9""2","\"3","'4","(5","-6","\xe8""7","_8","\xe7""9","\xe0""0",")\xb0","=+",
 "aA","zZ","eE","rR","tT","yY","uU","iI","oO","pP","^\xa8","$\xa3",
 "qQ","sS","dD","fF","gG","hH","jJ","kK","lL","mM","\xf9%","*\xb5",
 "wW","xX","cC","vV","bB","nN",",?",";.",":/","!\xa7",
 "<>"
};

/*** Icelandic keyboard layout (setxkbmap is) */
static const char main_key_IS[MAIN_LEN][4] =
{
 "\xb0","1!","2\"","3#","4$","5%","6&","7/","8(","9)","0=","\xf6\xd6","-_",
 "qQ","wW","eE","rR","tT","yY","uU","iI","oO","pP","\xf0\xd0","'?",
 "aA","sS","dD","fF","gG","hH","jJ","kK","lL","\xe6\xc6","\xb4\xc4","+*",
 "zZ","xX","cC","vV","bB","nN","mM",",;",".:","\xfe\xde",
 "<>"
};

/* All german keyb layout tables have the acute/apostrophe symbol next to
 * the BACKSPACE key removed (replaced with NULL which is ignored by the
 * detection code).
 * This was done because the mapping of the acute (and apostrophe) is done
 * differently in various xkb-data/xkeyboard-config versions. Some replace
 * the acute with a normal apostrophe, so that the apostrophe is found twice
 * on the keyboard (one next to BACKSPACE and one next to ENTER).
 * Others put the acute and grave accents on the key left of BACKSPACE.
 * More information on the fd.o bugtracker:
 * https://bugs.freedesktop.org/show_bug.cgi?id=11514
 * Keys reachable via AltGr (@, [], ~, \, |, {}) differ completely
 * among PC and Mac keyboards, so these are not listed.
 */

/*** German keyboard layout (setxkbmap de [-variant nodeadkeys|deadacute etc.]) */
static const char main_key_DE[MAIN_LEN][4] =
{
 "^\xb0","1!","2\"","3\xa7","4$","5%","6&","7/","8(","9)","0=","\xdf?","",
 "qQ","wW","eE","rR","tT","zZ","uU","iI","oO","pP","\xfc\xdc","+*",
 "aA","sS","dD","fF","gG","hH","jJ","kK","lL","\xf6\xd6","\xe4\xc4","#'",
 "yY","xX","cC","vV","bB","nN","mM",",;",".:","-_",
 "<>"
};

/*** Swiss German keyboard layout (setxkbmap ch -variant de) */
static const char main_key_SG[MAIN_LEN][4] =
{
 "\xa7\xb0","1+","2\"","3*","4\xe7","5%","6&","7/","8(","9)","0=","'?","^`",
 "qQ","wW","eE","rR","tT","zZ","uU","iI","oO","pP","\xfc\xe8","\xa8!",
 "aA","sS","dD","fF","gG","hH","jJ","kK","lL","\xf6\xe9","\xe4\xe0","$\xa3",
 "yY","xX","cC","vV","bB","nN","mM",",;",".:","-_",
 "<>"
};

/*** Swiss French keyboard layout (setxkbmap ch -variant fr) */
static const char main_key_SF[MAIN_LEN][4] =
{
 "\xa7\xb0","1+","2\"","3*","4\xe7","5%","6&","7/","8(","9)","0=","'?","^`",
 "qQ","wW","eE","rR","tT","zZ","uU","iI","oO","pP","\xe8\xfc","\xa8!",
 "aA","sS","dD","fF","gG","hH","jJ","kK","lL","\xe9\xf6","\xe0\xe4","$\xa3",
 "yY","xX","cC","vV","bB","nN","mM",",;",".:","-_",
 "<>"
};

/*** Norwegian keyboard layout (contributed by Ove Kåven) */
static const char main_key_NO[MAIN_LEN][4] =
{
 "|\xa7","1!","2\"@","3#\xa3","4\xa4$","5%","6&","7/{","8([","9)]","0=}","+?","\\`\xb4",
 "qQ","wW","eE","rR","tT","yY","uU","iI","oO","pP","\xe5\xc5","\xa8^~",
 "aA","sS","dD","fF","gG","hH","jJ","kK","lL","\xf8\xd8","\xe6\xc6","'*",
 "zZ","xX","cC","vV","bB","nN","mM",",;",".:","-_",
 "<>"
};

/*** Danish keyboard layout (setxkbmap dk) */
static const char main_key_DA[MAIN_LEN][4] =
{
 "\xbd\xa7","1!","2\"","3#","4\xa4","5%","6&","7/","8(","9)","0=","+?","\xb4`",
 "qQ","wW","eE","rR","tT","yY","uU","iI","oO","pP","\xe5\xc5","\xa8^",
 "aA","sS","dD","fF","gG","hH","jJ","kK","lL","\xe6\xc6","\xf8\xd8","'*",
 "zZ","xX","cC","vV","bB","nN","mM",",;",".:","-_",
 "<>"
};

/*** Swedish keyboard layout (setxkbmap se) */
static const char main_key_SE[MAIN_LEN][4] =
{
 "\xa7\xbd","1!","2\"","3#","4\xa4","5%","6&","7/","8(","9)","0=","+?","\xb4`",
 "qQ","wW","eE","rR","tT","yY","uU","iI","oO","pP","\xe5\xc5","\xa8^",
 "aA","sS","dD","fF","gG","hH","jJ","kK","lL","\xf6\xd6","\xe4\xc4","'*",
 "zZ","xX","cC","vV","bB","nN","mM",",;",".:","-_",
 "<>"
};

/*** Estonian keyboard layout (setxkbmap ee) */
static const char main_key_ET[MAIN_LEN][4] =
{
 "\xb7~","1!","2\"","3#","4\xa4","5%","6&","7/","8(","9)","0=","+?","\xb4`",
 "qQ","wW","eE","rR","tT","yY","uU","iI","oO","pP","\xfc\xdc","\xf5\xd5",
 "aA","sS","dD","fF","gG","hH","jJ","kK","lL","\xf6\xd6","\xe4\xc4","'*",
 "zZ","xX","cC","vV","bB","nN","mM",",;",".:","-_",
 "<>"
};

/*** Canadian French keyboard layout (setxkbmap ca_enhanced) */
static const char main_key_CF[MAIN_LEN][4] =
{
 "#|\\","1!\xb1","2\"@","3/\xa3","4$\xa2","5%\xa4","6?\xac","7&\xa6","8*\xb2","9(\xb3","0)\xbc","-_\xbd","=+\xbe",
 "qQ","wW","eE","rR","tT","yY","uU","iI","oO\xa7","pP\xb6","^^[","\xb8\xa8]",
 "aA","sS","dD","fF","gG","hH","jJ","kK","lL",";:~","``{","<>}",
 "zZ","xX","cC","vV","bB","nN","mM",",'-",".","\xe9\xc9",
 "\xab\xbb\xb0"
};

/*** Canadian French keyboard layout (setxkbmap ca -variant fr) */
static const char main_key_CA_fr[MAIN_LEN][4] =
{
 "#|","1!","2\"","3/","4$","5%","6?","7&","8*","9(","0)","-_","=+",
 "qQ","wW","eE","rR","tT","yY","uU","iI","oO","pP","^^","\xb8\xa8",
 "aA","sS","dD","fF","gG","hH","jJ","kK","lL",";:","``","<>",
 "zZ","xX","cC","vV","bB","nN","mM",",'",".","\xe9\xc9",
 "\xab\xbb"
};

/*** Canadian keyboard layout (setxkbmap ca) */
static const char main_key_CA[MAIN_LEN][4] =
{
 "/\\","1!\xb9\xa1","2@\xb2","3#\xb3\xa3","4$\xbc\xa4","5%\xbd","6?\xbe","7&","8*","9(","0)","-_","=+",
 "qQ","wW","eE","rR","tT","yY","uU","iI","oO\xf8\xd8","pP\xfe\xde","^\xa8\xa8","\xe7\xc7~",
 "aA\xe6\xc6","sS\xdf\xa7","dD\xf0\xd0","fF","gG","hH","jJ","kK","lL",";:\xb4","\xe8\xc8","\xe0\xc0",
 "zZ","xX","cC\xa2\xa9","vV","bB","nN","mM\xb5\xba",",'",".\"\xb7\xf7","\xe9\xc9",
 "\xf9\xd9"
};

/*** Portuguese keyboard layout (setxkbmap pt) */
static const char main_key_PT[MAIN_LEN][4] =
{
 "\\|","1!","2\"","3#","4$","5%","6&","7/","8(","9)","0=","'?","\xab\xbb",
 "qQ","wW","eE","rR","tT","yY","uU","iI","oO","pP","+*","\xb4`",
 "aA","sS","dD","fF","gG","hH","jJ","kK","lL","\xe7\xc7","\xba\xaa","~^",
 "zZ","xX","cC","vV","bB","nN","mM",",;",".:","-_",
 "<>"
};

/*** Italian keyboard layout (setxkbmap it) */
static const char main_key_IT[MAIN_LEN][4] =
{
 "\\|","1!","2\"","3\xa3","4$","5%","6&","7/","8(","9)","0=","'?","\xec^",
 "qQ","wW","eE","rR","tT","yY","uU","iI","oO","pP","\xe8\xe9","+*",
 "aA","sS","dD","fF","gG","hH","jJ","kK","lL","\xf2\xe7","\xe0\xb0","\xf9\xa7",
 "zZ","xX","cC","vV","bB","nN","mM",",;",".:","-_",
 "<>"
};

/*** Finnish keyboard layout (setxkbmap fi) */
static const char main_key_FI[MAIN_LEN][4] =
{
 "\xa7\xbd","1!","2\"","3#","4\xa4","5%","6&","7/","8(","9)","0=","+?","\xb4`",
 "qQ","wW","eE","rR","tT","yY","uU","iI","oO","pP","\xe5\xc5","\xa8^",
 "aA","sS","dD","fF","gG","hH","jJ","kK","lL","\xf6\xd6","\xe4\xc4","'*",
 "zZ","xX","cC","vV","bB","nN","mM",",;",".:","-_",
 "<>"
};

/*** Bulgarian bds keyboard layout */
static const char main_key_BG_bds[MAIN_LEN][4] =
{
 "`~()","1!","2@2?","3#3+","4$4\"","5%","6^6=","7&7:","8*8/","9(","0)","-_-I","=+.V",
 "qQ,\xfb","wW\xf3\xd3","eE\xe5\xc5","rR\xe8\xc8","tT\xf8\xd8","yY\xf9\xd9","uU\xea\xca","iI\xf1\xd1","oO\xe4\xc4","pP\xe7\xc7","[{\xf6\xd6","]};",
 "aA\xfc\xdc","sS\xff\xdf","dD\xe0\xc0","fF\xee\xce","gG\xe6\xc6","hH\xe3\xc3","jJ\xf2\xd2","kK\xed\xcd","lL\xe2\xc2",";:\xec\xcc","'\"\xf7\xd7","\\|'\xdb",
 "zZ\xfe\xde","xX\xe9\xc9","cC\xfa\xda","vV\xfd\xdd","bB\xf4\xd4","nN\xf5\xd5","mM\xef\xcf",",<\xf0\xd0",".>\xeb\xcb","/?\xe1\xc1",
 "<>" /* the phantom key */
};

/*** Bulgarian phonetic keyboard layout */
static const char main_key_BG_phonetic[MAIN_LEN][4] =
{
 "`~\xf7\xd7","1!","2@","3#","4$","5%","6^","7&","8*","9(","0)","-_","=+",
 "qQ\xff\xdf","wW\xe2\xc2","eE\xe5\xc5","rR\xf0\xd0","tT\xf2\xd2","yY\xfa\xda","uU\xf3\xd3","iI\xe8\xc8","oO\xee\xce","pP\xef\xcf","[{\xf8\xd8","]}\xf9\xd9",
 "aA\xe0\xc0","sS\xf1\xd1","dD\xe4\xc4","fF\xf4\xd4","gG\xe3\xc3","hH\xf5\xd5","jJ\xe9\xc9","kK\xea\xca","lL\xeb\xcb",";:","'\"","\\|\xfe\xde",
 "zZ\xe7\xc7","xX\xfc\xdc","cC\xf6\xd6","vV\xe6\xc6","bB\xe1\xc1","nN\xed\xcd","mM\xec\xcc",",<",".>","/?",
 "<>" /* the phantom key */
};

/*** Belarusian standard keyboard layout (contributed by Hleb Valoska) */
/*** It matches Belarusian layout for XKB from Alexander Mikhailian    */
static const char main_key_BY[MAIN_LEN][4] =
{
 "`~\xa3\xb3","1!","2@","3#","4$","5%","6^","7&","8*","9(","0)","-_","=+",
 "qQ\xca\xea","wW\xc3\xe3","eE\xd5\xf5","rR\xcb\xeb","tT\xc5\xe5","yY\xce\xee","uU\xc7\xe7","iI\xdb\xfb","oO\xae\xbe","pP\xda\xfa","[{\xc8\xe8","]}''",
 "aA\xc6\xe6","sS\xd9\xf9","dD\xd7\xf7","fF\xc1\xe1","gG\xd0\xf0","hH\xd2\xf2","jJ\xcf\xef","kK\xcc\xec","lL\xc4\xe4",";:\xd6\xf6","'\"\xdc\xfc","\\|/|",
 "zZ\xd1\xf1","xX\xde\xfe","cC\xd3\xf3","vV\xcd\xed","bB\xa6\xb6","nN\xd4\xf4","mM\xd8\xf8",",<\xc2\xe2",".>\xc0\xe0","/?.,", "<>|\xa6",
};


/*** Russian keyboard layout (contributed by Pavel Roskin) */
static const char main_key_RU[MAIN_LEN][4] =
{
 "`~","1!","2@","3#","4$","5%","6^","7&","8*","9(","0)","-_","=+",
 "qQ\xca\xea","wW\xc3\xe3","eE\xd5\xf5","rR\xcb\xeb","tT\xc5\xe5","yY\xce\xee","uU\xc7\xe7","iI\xdb\xfb","oO\xdd\xfd","pP\xda\xfa","[{\xc8\xe8","]}\xdf\xff",
 "aA\xc6\xe6","sS\xd9\xf9","dD\xd7\xf7","fF\xc1\xe1","gG\xd0\xf0","hH\xd2\xf2","jJ\xcf\xef","kK\xcc\xec","lL\xc4\xe4",";:\xd6\xf6","'\"\xdc\xfc","\\|",
 "zZ\xd1\xf1","xX\xde\xfe","cC\xd3\xf3","vV\xcd\xed","bB\xc9\xe9","nN\xd4\xf4","mM\xd8\xf8",",<\xc2\xe2",".>\xc0\xe0","/?"
};

/*** Russian keyboard layout (phantom key version) */
static const char main_key_RU_phantom[MAIN_LEN][4] =
{
 "`~","1!","2@","3#","4$","5%","6^","7&","8*","9(","0)","-_","=+",
 "qQ\xca\xea","wW\xc3\xe3","eE\xd5\xf5","rR\xcb\xeb","tT\xc5\xe5","yY\xce\xee","uU\xc7\xe7","iI\xdb\xfb","oO\xdd\xfd","pP\xda\xfa","[{\xc8\xe8","]}\xdf\xff",
 "aA\xc6\xe6","sS\xd9\xf9","dD\xd7\xf7","fF\xc1\xe1","gG\xd0\xf0","hH\xd2\xf2","jJ\xcf\xef","kK\xcc\xec","lL\xc4\xe4",";:\xd6\xf6","'\"\xdc\xfc","\\|",
 "zZ\xd1\xf1","xX\xde\xfe","cC\xd3\xf3","vV\xcd\xed","bB\xc9\xe9","nN\xd4\xf4","mM\xd8\xf8",",<\xc2\xe2",".>\xc0\xe0","/?",
 "<>" /* the phantom key */
};

/*** Russian keyboard layout KOI8-R */
static const char main_key_RU_koi8r[MAIN_LEN][4] =
{
 "()","1!","2\"","3/","4$","5:","6,","7.","8;","9?","0%","-_","=+",
 "\xca\xea","\xc3\xe3","\xd5\xf5","\xcb\xeb","\xc5\xe5","\xce\xee","\xc7\xe7","\xdb\xfb","\xdd\xfd","\xda\xfa","\xc8\xe8","\xdf\xff",
 "\xc6\xe6","\xd9\xf9","\xd7\xf7","\xc1\xe1","\xd0\xf0","\xd2\xf2","\xcf\xef","\xcc\xec","\xc4\xe4","\xd6\xf6","\xdc\xfc","\\|",
 "\xd1\xf1","\xde\xfe","\xd3\xf3","\xcd\xed","\xc9\xe9","\xd4\xf4","\xd8\xf8","\xc2\xe2","\xc0\xe0","/?",
 "<>" /* the phantom key */
};

/*** Russian keyboard layout cp1251 */
static const char main_key_RU_cp1251[MAIN_LEN][4] =
{
 "`~","1!","2@","3#","4$","5%","6^","7&","8*","9(","0)","-_","=+",
 "qQ\xe9\xc9","wW\xf6\xd6","eE\xf3\xd3","rR\xea\xca","tT\xe5\xc5","yY\xed\xcd","uU\xe3\xc3","iI\xf8\xd8","oO\xf9\xd9","pP\xe7\xc7","[{\xf5\xd5","]}\xfa\xda",
 "aA\xf4\xd4","sS\xfb\xdb","dD\xe2\xc2","fF\xe0\xc0","gG\xef\xcf","hH\xf0\xd0","jJ\xee\xce","kK\xeb\xcb","lL\xe4\xc4",";:\xe6\xc6","'\"\xfd\xdd","\\|",
 "zZ\xff\xdf","xX\xf7\xd7","cC\xf1\xd1","vV\xec\xcc","bB\xe8\xc8","nN\xf2\xd2","mM\xfc\xdc",",<\xe1\xc1",".>\xfe\xde","/?",
 "<>" /* the phantom key */
};

/*** Russian phonetic keyboard layout */
static const char main_key_RU_phonetic[MAIN_LEN][4] =
{
 "`~","1!","2@","3#","4$","5%","6^","7&","8*","9(","0)","-_","=+",
 "qQ\xd1\xf1","wW\xd7\xf7","eE\xc5\xe5","rR\xd2\xf2","tT\xd4\xf4","yY\xd9\xf9","uU\xd5\xf5","iI\xc9\xe9","oO\xcf\xef","pP\xd0\xf0","[{\xdb\xfb","]}\xdd\xfd",
 "aA\xc1\xe1","sS\xd3\xf3","dD\xc4\xe4","fF\xc6\xe6","gG\xc7\xe7","hH\xc8\xe8","jJ\xca\xea","kK\xcb\xeb","lL\xcc\xec",";:","'\"","\\|",
 "zZ\xda\xfa","xX\xd8\xf8","cC\xc3\xe3","vV\xd6\xf6","bB\xc2\xe2","nN\xce\xee","mM\xcd\xed",",<",".>","/?",
 "<>" /* the phantom key */
};

/*** Ukrainian keyboard layout KOI8-U */
static const char main_key_UA[MAIN_LEN][4] =
{
 "`~\xad\xbd","1!1!","2@2\"","3#3'","4$4*","5%5:","6^6,","7&7.","8*8;","9(9(","0)0)","-_-_","=+=+",
 "qQ\xca\xea","wW\xc3\xe3","eE\xd5\xf5","rR\xcb\xeb","tT\xc5\xe5","yY\xce\xee","uU\xc7\xe7","iI\xdb\xfb","oO\xdd\xfd","pP\xda\xfa","[{\xc8\xe8","]}\xa7\xb7",
 "aA\xc6\xe6","sS\xa6\xb6","dD\xd7\xf7","fF\xc1\xe1","gG\xd0\xf0","hH\xd2\xf2","jJ\xcf\xef","kK\xcc\xec","lL\xc4\xe4",";:\xd6\xf6","'\"\xa4\xb4","\\|\\|",
 "zZ\xd1\xf1","xX\xde\xfe","cC\xd3\xf3","vV\xcd\xed","bB\xc9\xe9","nN\xd4\xf4","mM\xd8\xf8",",<\xc2\xe2",".>\xc0\xe0","/?/?",
 "<>" /* the phantom key */
};

/*** Ukrainian keyboard layout KOI8-U by O. Nykyforchyn */
/***  (as it appears on most of keyboards sold today)   */
static const char main_key_UA_std[MAIN_LEN][4] =
{
 "\xad\xbd","1!","2\"","3'","4;","5%","6:","7?","8*","9(","0)","-_","=+",
 "\xca\xea","\xc3\xe3","\xd5\xf5","\xcb\xeb","\xc5\xe5","\xce\xee","\xc7\xe7","\xdb\xfb","\xdd\xfd","\xda\xfa","\xc8\xe8","\xa7\xb7",
 "\xc6\xe6","\xa6\xb6","\xd7\xf7","\xc1\xe1","\xd0\xf0","\xd2\xf2","\xcf\xef","\xcc\xec","\xc4\xe4","\xd6\xf6","\xa4\xb4","\\/",
 "\xd1\xf1","\xde\xfe","\xd3\xf3","\xcd\xed","\xc9\xe9","\xd4\xf4","\xd8\xf8","\xc2\xe2","\xc0\xe0",".,",
 "<>" /* the phantom key */
};

/*** Russian keyboard layout KOI8-R (pair to the previous) */
static const char main_key_RU_std[MAIN_LEN][4] =
{
 "\xa3\xb3","1!","2\"","3'","4;","5%","6:","7?","8*","9(","0)","-_","=+",
 "\xca\xea","\xc3\xe3","\xd5\xf5","\xcb\xeb","\xc5\xe5","\xce\xee","\xc7\xe7","\xdb\xfb","\xdd\xfd","\xda\xfa","\xc8\xe8","\xdf\xff",
 "\xc6\xe6","\xd9\xf9","\xd7\xf7","\xc1\xe1","\xd0\xf0","\xd2\xf2","\xcf\xef","\xcc\xec","\xc4\xe4","\xd6\xf6","\xdc\xfc","\\/",
 "\xd1\xf1","\xde\xfe","\xd3\xf3","\xcd\xed","\xc9\xe9","\xd4\xf4","\xd8\xf8","\xc2\xe2","\xc0\xe0",".,",
 "<>" /* the phantom key */
};

/*** Spanish keyboard layout (setxkbmap es) */
static const char main_key_ES[MAIN_LEN][4] =
{
 "\xba\xaa","1!","2\"","3\xb7","4$","5%","6&","7/","8(","9)","0=","'?","\xa1\xbf",
 "qQ","wW","eE","rR","tT","yY","uU","iI","oO","pP","`^","+*",
 "aA","sS","dD","fF","gG","hH","jJ","kK","lL","\xf1\xd1","\xb4\xa8","\xe7\xc7",
 "zZ","xX","cC","vV","bB","nN","mM",",;",".:","-_",
 "<>"
};

/*** Belgian keyboard layout ***/
static const char main_key_BE[MAIN_LEN][4] =
{
 "","&1|","\xe9""2@","\"3#","'4","(5","\xa7""6^","\xe8""7","!8","\xe7""9{","\xe0""0}",")\xb0","-_",
 "aA","zZ","eE\xa4","rR","tT","yY","uU","iI","oO","pP","^\xa8[","$*]",
 "qQ","sS\xdf","dD","fF","gG","hH","jJ","kK","lL","mM","\xf9%\xb4","\xb5\xa3`",
 "wW","xX","cC","vV","bB","nN",",?",";.",":/","=+~",
 "<>\\"
};

/*** Hungarian keyboard layout (setxkbmap hu) */
static const char main_key_HU[MAIN_LEN][4] =
{
 "0\xa7","1'","2\"","3+","4!","5%","6/","7=","8(","9)","\xf6\xd6","\xfc\xdc","\xf3\xd3",
 "qQ","wW","eE","rR","tT","zZ","uU","iI","oO","pP","\xf5\xd5","\xfa\xda",
 "aA","sS","dD","fF","gG","hH","jJ","kK","lL","\xe9\xc9","\xe1\xc1","\xfb\xdb",
 "yY","xX","cC","vV","bB","nN","mM",",?",".:","-_",
 "\xed\xcd"
};

/*** Polish (programmer's) keyboard layout ***/
static const char main_key_PL[MAIN_LEN][4] =
{
 "`~","1!","2@","3#","4$","5%","6^","7&\xa7","8*","9(","0)","-_","=+",
 "qQ","wW","eE\xea\xca","rR","tT","yY","uU","iI","oO\xf3\xd3","pP","[{","]}",
 "aA\xb1\xa1","sS\xb6\xa6","dD","fF","gG","hH","jJ","kK","lL\xb3\xa3",";:","'\"","\\|",
 "zZ\xbf\xaf","xX\xbc\xac","cC\xe6\xc6","vV","bB","nN\xf1\xd1","mM",",<",".>","/?",
 "<>|"
};

/*** Slovenian keyboard layout (setxkbmap si) ***/
static const char main_key_SI[MAIN_LEN][4] =
{
 "\xb8\xa8","1!","2\"","3#","4$","5%","6&","7/","8(","9)","0=","'?","+*",
 "qQ","wW","eE","rR","tT","zZ","uU","iI","oO","pP","\xb9\xa9","\xf0\xd0",
 "aA","sS","dD","fF","gG","hH","jJ","kK","lL","\xe8\xc8","\xe6\xc6","\xbe\xae",
 "yY","xX","cC","vV","bB","nN","mM",",;",".:","-_",
 "<>"
};

/*** Serbian keyboard layout (setxkbmap sr) ***/
static const char main_key_SR[MAIN_LEN][4] =
{
 "`~","1!","2\"","3#","4$","5%","6&","7/","8(","9)","0=","'?","+*",
 "\xa9\xb9","\xaa\xba","\xc5\xe5","\xd2\xf2","\xd4\xf4","\xda\xfa","\xd5\xf5","\xc9\xe9","\xcf\xef","\xd0\xf0","\xdb\xfb","[]",
 "\xc1\xe1","\xd3\xf3","\xc4\xe4","\xc6\xe6","\xc7\xe7","\xc8\xe8","\xa8\xb8","\xcb\xeb","\xcc\xec","\xde\xfe","\xab\xbb","-_",
 "\xa1\xb1","\xaf\xbf","\xc3\xe3","\xd7\xf7","\xc2\xe2","\xce\xee","\xcd\xed",",;",".:","\xd6\xf6",
 "<>" /* the phantom key */
};

/*** Serbian keyboard layout (setxkbmap us,sr) ***/
static const char main_key_US_SR[MAIN_LEN][4] =
{
 "`~","1!","2@2\"","3#","4$","5%","6^6&","7&7/","8*8(","9(9)","0)0=","-_'?","=++*",
 "qQ\xa9\xb9","wW\xaa\xba","eE\xc5\xe5","rR\xd2\xf2","tT\xd4\xf4","yY\xda\xfa","uU\xd5\xf5","iI\xc9\xe9","oO\xcf\xef","pP\xd0\xf0","[{\xdb\xfb","]}[]",
 "aA\xc1\xe1","sS\xd3\xf3","dD\xc4\xe4","fF\xc6\xe6","gG\xc7\xe7","hH\xc8\xe8","jJ\xa8\xb8","kK\xcb\xeb","lL\xcc\xec",";:\xde\xfe","'\"\xab\xbb","\\|-_",
 "zZ\xa1\xb1","xX\xaf\xbf","cC\xc3\xe3","vV\xd7\xf7","bB\xc2\xe2","nN\xce\xee","mM\xcd\xed",",<,;",".>.:","/?\xd6\xf6",
 "<>" /* the phantom key */
};

/*** Croatian keyboard layout specific for me <jelly@srk.fer.hr> ***/
static const char main_key_HR_jelly[MAIN_LEN][4] =
{
 "`~","1!","2@","3#","4$","5%","6^","7&","8*","9(","0)","-_","=+",
 "qQ","wW","eE","rR","tT","yY","uU","iI","oO","pP","[{\xb9\xa9","]}\xf0\xd0",
 "aA","sS","dD","fF","gG","hH","jJ","kK","lL",";:\xe8\xc8","'\"\xe6\xc6","\\|\xbe\xae",
 "zZ","xX","cC","vV","bB","nN","mM",",<",".>","/?",
 "<>|"
};

/*** Croatian keyboard layout (setxkbmap hr) ***/
static const char main_key_HR[MAIN_LEN][4] =
{
 "\xb8\xa8","1!","2\"","3#","4$","5%","6&","7/","8(","9)","0=","'?","+*",
 "qQ","wW","eE","rR","tT","zZ","uU","iI","oO","pP","\xb9\xa9","\xf0\xd0",
 "aA","sS","dD","fF","gG","hH","jJ","kK","lL","\xe8\xc8","\xe6\xc6","\xbe\xae",
 "yY","xX","cC","vV","bB","nN","mM",",;",".:","/?",
 "<>"
};

/*** Japanese 106 keyboard layout ***/
static const char main_key_JA_jp106[MAIN_LEN][4] =
{
 "1!","2\"","3#","4$","5%","6&","7'","8(","9)","0~","-=","^~","\\|",
 "qQ","wW","eE","rR","tT","yY","uU","iI","oO","pP","@`","[{",
 "aA","sS","dD","fF","gG","hH","jJ","kK","lL",";+",":*","]}",
 "zZ","xX","cC","vV","bB","nN","mM",",<",".>","/?",
 "\\_",
};

static const char main_key_JA_macjp[MAIN_LEN][4] =
{
 "1!","2\"","3#","4$","5%","6&","7'","8(","9)","0","-=","^~","\\|",
 "qQ","wW","eE","rR","tT","yY","uU","iI","oO","pP","@`","[{",
 "aA","sS","dD","fF","gG","hH","jJ","kK","lL",";+",":*","]}",
 "zZ","xX","cC","vV","bB","nN","mM",",<",".>","/?",
 "__",
};

/*** Japanese pc98x1 keyboard layout ***/
static const char main_key_JA_pc98x1[MAIN_LEN][4] =
{
 "1!","2\"","3#","4$","5%","6&","7'","8(","9)","0","-=","^`","\\|",
 "qQ","wW","eE","rR","tT","yY","uU","iI","oO","pP","@~","[{",
 "aA","sS","dD","fF","gG","hH","jJ","kK","lL",";+",":*","]}",
 "zZ","xX","cC","vV","bB","nN","mM",",<",".>","/?",
 "\\_",
};

/*** Brazilian ABNT-2 keyboard layout (contributed by Raul Gomes Fernandes) */
static const char main_key_PT_br[MAIN_LEN][4] =
{
 "'\"","1!","2@","3#","4$","5%","6\xa8","7&","8*","9(","0)","-_","=+",
 "qQ","wW","eE","rR","tT","yY","uU","iI","oO","pP","\xb4`","[{",
 "aA","sS","dD","fF","gG","hH","jJ","kK","lL","\xe7\xc7","~^","]}",
 "\\|","zZ","xX","cC","vV","bB","nN","mM",",<",".>",";:","/?",
};

/*** Brazilian ABNT-2 keyboard layout with <ALT GR> (contributed by Mauro Carvalho Chehab) */
static const char main_key_PT_br_alt_gr[MAIN_LEN][4] =
{
 "'\"","1!9","2@2","3#3","4$#","5%\"","6(,","7&","8*","9(","0)","-_","=+'",
 "qQ","wW","eE","rR","tT","yY","uU","iI","oO","pP","4`","[{*",
 "aA","sS","dD","fF","gG","hH","jJ","kK","lL","gG","~^","]}:",
 "\\|","zZ","xX","cC","vV","bB","nN","mM",",<",".>",";:","/?0"
};

/*** US international keyboard layout (contributed by Gustavo Noronha (kov@debian.org)) */
static const char main_key_US_intl[MAIN_LEN][4] =
{
  "`~", "1!", "2@", "3#", "4$", "5%", "6^", "7&", "8*", "9(", "0)", "-_", "=+", "\\|",
  "qQ", "wW", "eE", "rR", "tT", "yY", "uU", "iI", "oO", "pP", "[{", "]}",
  "aA", "sS", "dD", "fF", "gG", "hH", "jJ", "kK", "lL", ";:", "'\"",
  "zZ", "xX", "cC", "vV", "bB", "nN", "mM", ",<", ".>", "/?"
};

/*** Slovak keyboard layout (see cssk_ibm(sk_qwerty) in xkbsel)
  - dead_abovering replaced with degree - no symbol in iso8859-2
  - brokenbar replaced with bar					*/
static const char main_key_SK[MAIN_LEN][4] =
{
 ";0","+1","\xb5""2","\xb9""3","\xe8""4","\xbb""5","\xbe""6","\xfd""7","\xe1""8","\xed""9","\xe9""0","=%","'v",
 "qQ","wW","eE","rR","tT","yY","uU","iI","oO","pP","\xfa/","\xe4(",
 "aA","sS","dD","fF","gG","hH","jJ","kK","lL","\xf4\"","\xa7!","\xf2)",
 "zZ","xX","cC","vV","bB","nN","mM",",?",".:","-_",
 "<>"
};

/*** Czech keyboard layout (setxkbmap cz) */
static const char main_key_CZ[MAIN_LEN][4] =
{
 ";","+1","\xec""2","\xb9""3","\xe8""4","\xf8""5","\xbe""6","\xfd""7","\xe1""8","\xed""9","\xe9""0","=%","\xb4\xb7",
 "qQ","wW","eE","rR","tT","zZ","uU","iI","oO","pP","\xfa/",")(",
 "aA","sS","dD","fF","gG","hH","jJ","kK","lL","\xf9\"","\xa7!","\xa8'",
 "yY","xX","cC","vV","bB","nN","mM",",?",".:","-_",
 "\\"
};

/*** Czech keyboard layout (setxkbmap cz_qwerty) */
static const char main_key_CZ_qwerty[MAIN_LEN][4] =
{
 ";","+1","\xec""2","\xb9""3","\xe8""4","\xf8""5","\xbe""6","\xfd""7","\xe1""8","\xed""9","\xe9""0","=%","\xb4\xb7",
 "qQ","wW","eE","rR","tT","yY","uU","iI","oO","pP","\xfa/",")(",
 "aA","sS","dD","fF","gG","hH","jJ","kK","lL","\xf9\"","\xa7!","\xa8'",
 "zZ","xX","cC","vV","bB","nN","mM",",?",".:","-_",
 "\\"
};

/*** Slovak and Czech (programmer's) keyboard layout (see cssk_dual(cs_sk_ucw)) */
static const char main_key_SK_prog[MAIN_LEN][4] =
{
 "`~","1!","2@","3#","4$","5%","6^","7&","8*","9(","0)","-_","=+",
 "qQ\xe4\xc4","wW\xec\xcc","eE\xe9\xc9","rR\xf8\xd8","tT\xbb\xab","yY\xfd\xdd","uU\xf9\xd9","iI\xed\xcd","oO\xf3\xd3","pP\xf6\xd6","[{","]}",
 "aA\xe1\xc1","sS\xb9\xa9","dD\xef\xcf","fF\xeb\xcb","gG\xe0\xc0","hH\xfa\xda","jJ\xfc\xdc","kK\xf4\xd4","lL\xb5\xa5",";:","'\"","\\|",
 "zZ\xbe\xae","xX\xa4","cC\xe8\xc8","vV\xe7\xc7","bB","nN\xf2\xd2","mM\xe5\xc5",",<",".>","/?",
 "<>"
};

/*** Czech keyboard layout (see cssk_ibm(cs_qwerty) in xkbsel) */
static const char main_key_CS[MAIN_LEN][4] =
{
 ";","+1","\xec""2","\xb9""3","\xe8""4","\xf8""5","\xbe""6","\xfd""7","\xe1""8","\xed""9","\xe9""0\xbd)","=%","",
 "qQ\\","wW|","eE","rR","tT","yY","uU","iI","oO","pP","\xfa/[{",")(]}",
 "aA","sS\xf0","dD\xd0","fF[","gG]","hH","jJ","kK\xb3","lL\xa3","\xf9\"$","\xa7!\xdf","\xa8'",
 "zZ>","xX#","cC&","vV@","bB{","nN}","mM",",?<",".:>","-_*",
 "<>\\|"
};

/*** Latin American keyboard layout (contributed by Gabriel Orlando Garcia) */
static const char main_key_LA[MAIN_LEN][4] =
{
 "|\xb0","1!","2\"","3#","4$","5%","6&","7/","8(","9)","0=","'?","\xbf\xa1",
 "qQ@","wW","eE","rR","tT","yY","uU","iI","oO","pP","\xb4\xa8","+*",
 "aA","sS","dD","fF","gG","hH","jJ","kK","lL","\xf1\xd1","{[^","}]",
 "zZ","xX","cC","vV","bB","nN","mM",",;",".:","-_",
 "<>"
};

/*** Lithuanian keyboard layout (setxkbmap lt) */
static const char main_key_LT_B[MAIN_LEN][4] =
{
 "`~","\xe0\xc0","\xe8\xc8","\xe6\xc6","\xeb\xcb","\xe1\xc1","\xf0\xd0","\xf8\xd8","\xfb\xdb","\xa5(","\xb4)","-_","\xfe\xde",
 "qQ","wW","eE","rR","tT","yY","uU","iI","oO","pP","[{","]}",
 "aA","sS","dD","fF","gG","hH","jJ","kK","lL",";:","'\"","\\|",
 "zZ","xX","cC","vV","bB","nN","mM",",<",".>","/?",
 "\xaa\xac"
};

/*** Turkish keyboard Layout */
static const char main_key_TK[MAIN_LEN][4] =
{
"\"\xe9","1!","2'","3^#","4+$","5%","6&","7/{","8([","9)]","0=}","*?\\","-_",
"qQ@","wW","eE","rR","tT","yY","uU","\xfdI\xee","oO","pP","\xf0\xd0","\xfc\xdc~",
"aA\xe6","sS\xdf","dD","fF","gG","hH","jJ","kK","lL","\xfe\xde","i\xdd",",;`",
"zZ","xX","cC","vV","bB","nN","mM","\xf6\xd6","\xe7\xc7",".:"
};

/*** Turkish keyboard layout (setxkbmap tr) */
static const char main_key_TR[MAIN_LEN][4] =
{
"\"\\","1!","2'","3^","4+","5%","6&","7/","8(","9)","0=","*?","-_",
"qQ","wW","eE","rR","tT","yY","uU","\xb9I","oO","pP","\xbb\xab","\xfc\xdc",
"aA","sS","dD","fF","gG","hH","jJ","kK","lL","\xba\xaa","i\0",",;",
"zZ","xX","cC","vV","bB","nN","mM","\xf6\xd6","\xe7\xc7",".:",
"<>"
};

/*** Turkish F keyboard layout (setxkbmap trf) */
static const char main_key_TR_F[MAIN_LEN][4] =
{
"+*","1!","2\"","3^#","4$","5%","6&","7'","8(","9)","0=","/?","-_",
"fF","gG","\xbb\xab","\xb9I","oO","dD","rR","nN","hH","pP","qQ","wW",
"uU","i\0","eE","aA","\xfc\xdc","tT","kK","mM","lL","yY","\xba\xaa","xX",
"jJ","\xf6\xd6","vV","cC","\xe7\xc7","zZ","sS","bB",".:",",;",
"<>"
};

/*** Israelian keyboard layout (setxkbmap us,il) */
static const char main_key_IL[MAIN_LEN][4] =
{
 "`~;","1!","2@","3#","4$","5%","6^","7&","8*","9(","0)","-_","=+",
 "qQ/","wW'","eE\xf7","rR\xf8","tT\xe0","yY\xe8","uU\xe5","iI\xef","oO\xed","pP\xf4","[{","]}",
 "aA\xf9","sS\xe3","dD\xe2","fF\xeb","gG\xf2","hH\xe9","jJ\xe7","kK\xec","lL\xea",";:\xf3","\'\",","\\|",
 "zZ\xe6","xX\xf1","cC\xe1","vV\xe4","bB\xf0","nN\xee","mM\xf6",",<\xfa",".>\xf5","/?.",
 "<>"
};

/*** Israelian phonetic keyboard layout (setxkbmap us,il_phonetic) */
static const char main_key_IL_phonetic[MAIN_LEN][4] =
{
 "`~","1!","2@","3#","4$","5%","6^","7&","8*","9(","0)","-_","=+",
 "qQ\xf7","wW\xe5","eE\xe0","rR\xf8","tT\xfa","yY\xf2","uU\xe5","iI\xe9","oO\xf1","pP\xf4","[{","]}",
 "aA\xe0","sS\xf9","dD\xe3","fF\xf4","gG\xe2","hH\xe4","jJ\xe9","kK\xeb","lL\xec",";:","'\"","\\|",
 "zZ\xe6","xX\xe7","cC\xf6","vV\xe5","bB\xe1","nN\xf0","mM\xee",",<",".>","/?",
 "<>"
};

/*** Israelian Saharon keyboard layout (setxkbmap -symbols "us(pc105)+il_saharon") */
static const char main_key_IL_saharon[MAIN_LEN][4] =
{
 "`~","1!","2@","3#","4$","5%","6^","7&","8*","9(","0)","-_","=+",
 "qQ\xf7","wW\xf1","eE","rR\xf8","tT\xe8","yY\xe3","uU","iI","oO","pP\xf4","[{","]}",
 "aA\xe0","sS\xe5","dD\xec","fF\xfa","gG\xe2","hH\xe4","jJ\xf9","kK\xeb","lL\xe9",";:","'\"","\\|",
 "zZ\xe6","xX\xe7","cC\xf6","vV\xf2","bB\xe1","nN\xf0","mM\xee",",<",".>","/?",
 "<>"
};

/*** Greek keyboard layout (contributed by Kriton Kyrimis <kyrimis@cti.gr>)
  Greek characters for "wW" and "sS" are omitted to not produce a mismatch
  message since they have different characters in gr and el XFree86 layouts. */
static const char main_key_EL[MAIN_LEN][4] =
{
 "`~","1!","2@","3#","4$","5%","6^","7&","8*","9(","0)","-_","=+",
 "qQ;:","wW","eE\xe5\xc5","rR\xf1\xd1","tT\xf4\xd4","yY\xf5\xd5","uU\xe8\xc8","iI\xe9\xc9","oO\xef\xcf","pP\xf0\xd0","[{","]}",
 "aA\xe1\xc1","sS","dD\xe4\xc4","fF\xf6\xd6","gG\xe3\xc3","hH\xe7\xc7","jJ\xee\xce","kK\xea\xca","lL\xeb\xcb",";:\xb4\xa8","'\"","\\|",
 "zZ\xe6\xc6","xX\xf7\xd7","cC\xf8\xd8","vV\xf9\xd9","bB\xe2\xc2","nN\xed\xcd","mM\xec\xcc",",<",".>","/?",
 "<>"
};

/*** Thai (Kedmanee) keyboard layout by Supphachoke Suntiwichaya <mrchoke@opentle.org> */
static const char main_key_th[MAIN_LEN][4] =
{
 "`~_%","1!\xe5+","2@/\xf1","3#-\xf2","4$\xc0\xf3","5%\xb6\xf4","6^\xd8\xd9","7&\xd6\xdf","8*\xa4\xf5","9(\xb5\xf6","0)\xa8\xf7","-_\xa2\xf8","=+\xaa\xf9",
 "qQ\xe6\xf0","wW\xe4\"","eE\xd3\xae","rR\xbe\xb1","tT\xd0\xb8","yY\xd1\xed","uU\xd5\xea","iI\xc3\xb3","oO\xb9\xcf","pP\xc2\xad","[{\xba\xb0","]}\xc5,",
 "aA\xbf\xc4","sS\xcb\xa6","dD\xa1\xaf","fF\xb4\xe2","gG\xe0\xac","hH\xe9\xe7","jJ\xe8\xeb","kK\xd2\xc9","lL\xca\xc8",";:\xc7\xab","\'\"\xa7.","\\|\xa3\xa5",
 "zZ\xbc(","xX\xbb)","cC\xe1\xa9","vV\xcd\xce","bB\xda","nN\xd7\xec","mM\xb7?",",<\xc1\xb2",".>\xe3\xcc","/?\xbd\xc6"
}; 

/*** VNC keyboard layout */
static const WORD main_key_vkey_vnc[MAIN_LEN] =
{
   '1','2','3','4','5','6','7','8','9','0',VK_OEM_MINUS,VK_OEM_PLUS,VK_OEM_4,VK_OEM_6,VK_OEM_1,VK_OEM_7,VK_OEM_3,VK_OEM_COMMA,VK_OEM_PERIOD,VK_OEM_2,VK_OEM_5,
   'A','B','C','D','E','F','G','H','I','J','K','L','M','N','O','P','Q','R','S','T','U','V','W','X','Y','Z',
   VK_OEM_102
};

static const char main_key_vnc[MAIN_LEN][4] =
{
 "1!","2@","3#","4$","5%","6^","7&","8*","9(","0)","-_","=+","[{","]}",";:","'\"","`~",",<",".>","/?","\\|",
 "aA","bB","cC","dD","eE","fF","gG","hH","iI","jJ","kK","lL","mM","nN","oO","pP","qQ","rR","sS","tT","uU","vV","wW","xX","yY","zZ"
};

/*** Dutch keyboard layout (setxkbmap nl) ***/
static const char main_key_NL[MAIN_LEN][4] =
{
 "@\xa7","1!","2\"","3#","4$","5%","6&","7_","8(","9)","0'","/?","\xb0~",
 "qQ","wW","eE","rR","tT","yY","uU","iI","oO","pP","\xa8~","*|",
 "aA","sS","dD","fF","gG","hH","jJ","kK","lL","+\xb1","'`","<>",
 "zZ","xX","cC","vV","bB","nN","mM",",;",".:","-=",
 "[]"
};



/*** Layout table. Add your keyboard mappings to this list */
static const struct {
    LCID lcid; /* input locale identifier, look for LOCALE_ILANGUAGE
                 in the appropriate dlls/kernel/nls/.nls file */
    const char *comment;
    const char (*key)[MAIN_LEN][4];
    const WORD (*vkey)[MAIN_LEN]; /* virtual key codes mapping */
} main_key_tab[]={
 {0x0409, "United States keyboard layout", &main_key_US, &main_key_vkey_qwerty},
 {0x0409, "United States keyboard layout (phantom key version)", &main_key_US_phantom, &main_key_vkey_qwerty},
 {0x0409, "United States keyboard layout (dvorak)", &main_key_US_dvorak, &main_key_vkey_dvorak},
 {0x0409, "United States keyboard layout (programmer dvorak)", &main_key_US_programmer_dvorak, &main_key_vkey_dvorak},
 {0x0409, "United States keyboard layout (dvorak with phantom key)", &main_key_US_dvorak_phantom, &main_key_vkey_dvorak},
 {0x0409, "United States International keyboard layout", &main_key_US_intl, &main_key_vkey_qwerty},
 {0x0809, "British keyboard layout", &main_key_UK, &main_key_vkey_qwerty},
 {0x0407, "German keyboard layout", &main_key_DE, &main_key_vkey_qwertz},
 {0x0807, "Swiss German keyboard layout", &main_key_SG, &main_key_vkey_qwertz},
 {0x100c, "Swiss French keyboard layout", &main_key_SF, &main_key_vkey_qwertz},
 {0x041d, "Swedish keyboard layout", &main_key_SE, &main_key_vkey_qwerty_v2},
 {0x0425, "Estonian keyboard layout", &main_key_ET, &main_key_vkey_qwerty},
 {0x0414, "Norwegian keyboard layout", &main_key_NO, &main_key_vkey_qwerty},
 {0x0406, "Danish keyboard layout", &main_key_DA, &main_key_vkey_qwerty},
 {0x040c, "French keyboard layout", &main_key_FR, &main_key_vkey_azerty},
 {0x0c0c, "Canadian French keyboard layout", &main_key_CF, &main_key_vkey_qwerty},
 {0x0c0c, "Canadian French keyboard layout (CA_fr)", &main_key_CA_fr, &main_key_vkey_qwerty},
 {0x0c0c, "Canadian keyboard layout", &main_key_CA, &main_key_vkey_qwerty},
 {0x080c, "Belgian keyboard layout", &main_key_BE, &main_key_vkey_azerty},
 {0x0816, "Portuguese keyboard layout", &main_key_PT, &main_key_vkey_qwerty},
 {0x0416, "Brazilian ABNT-2 keyboard layout", &main_key_PT_br, &main_key_vkey_abnt_qwerty},
 {0x0416, "Brazilian ABNT-2 keyboard layout ALT GR", &main_key_PT_br_alt_gr,&main_key_vkey_abnt_qwerty},
 {0x040b, "Finnish keyboard layout", &main_key_FI, &main_key_vkey_qwerty},
 {0x0402, "Bulgarian bds keyboard layout", &main_key_BG_bds, &main_key_vkey_qwerty},
 {0x0402, "Bulgarian phonetic keyboard layout", &main_key_BG_phonetic, &main_key_vkey_qwerty},
 {0x0423, "Belarusian keyboard layout", &main_key_BY, &main_key_vkey_qwerty},
 {0x0419, "Russian keyboard layout", &main_key_RU, &main_key_vkey_qwerty},
 {0x0419, "Russian keyboard layout (phantom key version)", &main_key_RU_phantom, &main_key_vkey_qwerty},
 {0x0419, "Russian keyboard layout KOI8-R", &main_key_RU_koi8r, &main_key_vkey_qwerty},
 {0x0419, "Russian keyboard layout cp1251", &main_key_RU_cp1251, &main_key_vkey_qwerty},
 {0x0419, "Russian phonetic keyboard layout", &main_key_RU_phonetic, &main_key_vkey_qwerty},
 {0x0422, "Ukrainian keyboard layout KOI8-U", &main_key_UA, &main_key_vkey_qwerty},
 {0x0422, "Ukrainian keyboard layout (standard)", &main_key_UA_std, &main_key_vkey_qwerty},
 {0x0419, "Russian keyboard layout (standard)", &main_key_RU_std, &main_key_vkey_qwerty},
 {0x040a, "Spanish keyboard layout", &main_key_ES, &main_key_vkey_qwerty},
 {0x0410, "Italian keyboard layout", &main_key_IT, &main_key_vkey_qwerty},
 {0x040f, "Icelandic keyboard layout", &main_key_IS, &main_key_vkey_qwerty},
 {0x040e, "Hungarian keyboard layout", &main_key_HU, &main_key_vkey_qwertz},
 {0x0415, "Polish (programmer's) keyboard layout", &main_key_PL, &main_key_vkey_qwerty},
 {0x0424, "Slovenian keyboard layout", &main_key_SI, &main_key_vkey_qwertz},
 {0x0c1a, "Serbian keyboard layout sr", &main_key_SR, &main_key_vkey_qwerty}, /* LANG_SERBIAN,SUBLANG_SERBIAN_CYRILLIC */
 {0x0c1a, "Serbian keyboard layout us,sr", &main_key_US_SR, &main_key_vkey_qwerty}, /* LANG_SERBIAN,SUBLANG_SERBIAN_CYRILLIC */
 {0x041a, "Croatian keyboard layout", &main_key_HR, &main_key_vkey_qwertz},
 {0x041a, "Croatian keyboard layout (specific)", &main_key_HR_jelly, &main_key_vkey_qwerty},
 {0x0411, "Japanese 106 keyboard layout", &main_key_JA_jp106, &main_key_vkey_qwerty_jp106},
 {0x0411, "Japanese Mac keyboard layout", &main_key_JA_macjp, &main_key_vkey_qwerty_jp106},
 {0x0411, "Japanese pc98x1 keyboard layout", &main_key_JA_pc98x1, &main_key_vkey_qwerty},
 {0x041b, "Slovak keyboard layout", &main_key_SK, &main_key_vkey_qwerty},
 {0x041b, "Slovak and Czech keyboard layout without dead keys", &main_key_SK_prog, &main_key_vkey_qwerty},
 {0x0405, "Czech keyboard layout", &main_key_CS, &main_key_vkey_qwerty},
 {0x0405, "Czech keyboard layout cz", &main_key_CZ, &main_key_vkey_qwertz},
 {0x0405, "Czech keyboard layout cz_qwerty", &main_key_CZ_qwerty, &main_key_vkey_qwerty},
 {0x040a, "Latin American keyboard layout", &main_key_LA, &main_key_vkey_qwerty},
 {0x0427, "Lithuanian (Baltic) keyboard layout", &main_key_LT_B, &main_key_vkey_qwerty},
 {0x041f, "Turkish keyboard layout", &main_key_TK, &main_key_vkey_qwerty},
 {0x041f, "Turkish keyboard layout tr", &main_key_TR, &main_key_vkey_qwerty},
 {0x041f, "Turkish keyboard layout trf", &main_key_TR_F, &main_key_vkey_qwerty},
 {0x040d, "Israelian keyboard layout", &main_key_IL, &main_key_vkey_qwerty},
 {0x040d, "Israelian phonetic keyboard layout", &main_key_IL_phonetic, &main_key_vkey_qwerty},
 {0x040d, "Israelian Saharon keyboard layout", &main_key_IL_saharon, &main_key_vkey_qwerty},
 {0x0409, "VNC keyboard layout", &main_key_vnc, &main_key_vkey_vnc},
 {0x0408, "Greek keyboard layout", &main_key_EL, &main_key_vkey_qwerty},
 {0x041e, "Thai (Kedmanee)  keyboard layout", &main_key_th, &main_key_vkey_qwerty},
 {0x0413, "Dutch keyboard layout", &main_key_NL, &main_key_vkey_qwerty},

 {0, NULL, NULL, NULL} /* sentinel */
};

/* group of the X server's keyboard map in the state of an event; with a single one the state does not matter */
static int event_group( unsigned int state )
{
    return nb_groups > 1 ? XkbGroupForCoreState( state ) % nb_groups : 0;
}

static unsigned int set_event_group( unsigned int state, int group )
{
    return nb_groups > 1 ? XkbBuildCoreState( state & 0x1fff, group ) : state;
}

/* group of a layout, -1 if the X server has none for it. kbd_mutex must be held */
static int find_hkl_group( HKL hkl )
{
    int group;

    for (group = 0; hkl && group < nb_groups; group++) if (group_hkl[group] == hkl) return group;
    return -1;
}

/* the group that translates for a layout: a layout the X server does not have is taken for the active one. kbd_mutex must be held */
static int translation_group( HKL hkl )
{
    int group = find_hkl_group( hkl );
    return group == -1 ? active_group : group;
}

static KeySym group_keysym( Display *display, int keyc, int group, int level )
{
    /* a key with one group has it in every layout */
    if (group && !XkbKeycodeToKeysym( display, keyc, group, 0 )) group = 0;
    return XkbKeycodeToKeysym( display, keyc, group, level );
}

/* column of a key in the core protocol's table; that has the groups one after the other, so with several it does not do */
static KeySym lookup_group_keysym( XKeyEvent *event, int group, int column )
{
    if (nb_groups == 1) return XLookupKeysym( event, column );
    return column < 4 ? group_keysym( event->display, event->keycode, group, column ) : NoSymbol;
}
#ifdef SONAME_LIBXKBREGISTRY
static struct rxkb_context *rxkb_context;

static void *xkbregistry_handle;
#define MAKE_FUNCPTR(f) static typeof(f) * p_##f;
MAKE_FUNCPTR(rxkb_context_new)
MAKE_FUNCPTR(rxkb_context_parse_default_ruleset)
MAKE_FUNCPTR(rxkb_layout_first)
MAKE_FUNCPTR(rxkb_layout_get_description)
MAKE_FUNCPTR(rxkb_layout_get_name)
MAKE_FUNCPTR(rxkb_layout_get_variant)
MAKE_FUNCPTR(rxkb_layout_next)
#undef MAKE_FUNCPTR
#endif

/* maybe more of these scancodes should be extended? */
                /* extended must be set for ALT_R, CTRL_R,
                   INS, DEL, HOME, END, PAGE_UP, PAGE_DOWN, ARROW keys,
                   keypad / and keypad ENTER (SDK 3.1 Vol.3 p 138) */
                /* FIXME should we set extended bit for NumLock ? My
                 * Windows does ... DF */
                /* Yes, to distinguish based on scan codes, also
                   for PrtScn key ... GA */

static const WORD nonchar_key_vkey[256] =
{
    /* unused */
    0, 0, 0, 0, 0, 0, 0, 0,                                     /* FF00 */
    /* special keys */
    VK_BACK, VK_TAB, 0, VK_CLEAR, 0, VK_RETURN, 0, 0,           /* FF08 */
    0, 0, 0, VK_PAUSE, VK_SCROLL, 0, 0, 0,                      /* FF10 */
    0, 0, 0, VK_ESCAPE, 0, 0, 0, 0,                             /* FF18 */
    /* Japanese special keys */
    0, VK_KANJI, VK_NONCONVERT, VK_CONVERT,                     /* FF20 */
    VK_DBE_ROMAN, 0, 0, VK_DBE_HIRAGANA,
    0, 0, VK_DBE_SBCSCHAR, 0, 0, 0, 0, 0,                       /* FF28 */
    /* Korean special keys (FF31-) */
    VK_DBE_ALPHANUMERIC, VK_HANGUL, 0, 0, VK_HANJA, 0, 0, 0,    /* FF30 */
    0, 0, 0, 0, 0, 0, 0, 0,                                     /* FF38 */
    /* unused */
    0, 0, 0, 0, 0, 0, 0, 0,                                     /* FF40 */
    0, 0, 0, 0, 0, 0, 0, 0,                                     /* FF48 */
    /* cursor keys */
    VK_HOME, VK_LEFT, VK_UP, VK_RIGHT,                          /* FF50 */
    VK_DOWN, VK_PRIOR, VK_NEXT, VK_END,
    0, 0, 0, 0, 0, 0, 0, 0,                                     /* FF58 */
    /* misc keys */
    VK_SELECT, VK_SNAPSHOT, VK_EXECUTE, VK_INSERT, 0,0,0, VK_APPS, /* FF60 */
    0, VK_CANCEL, VK_HELP, VK_CANCEL, 0, 0, 0, 0,               /* FF68 */
    0, 0, 0, 0, 0, 0, 0, 0,                                     /* FF70 */
    /* keypad keys */
    0, 0, 0, 0, 0, 0, 0, VK_NUMLOCK,                            /* FF78 */
    0, 0, 0, 0, 0, 0, 0, 0,                                     /* FF80 */
    0, 0, 0, 0, 0, VK_RETURN, 0, 0,                             /* FF88 */
    0, 0, 0, 0, 0, VK_HOME, VK_LEFT, VK_UP,                     /* FF90 */
    VK_RIGHT, VK_DOWN, VK_PRIOR, VK_NEXT,                       /* FF98 */
    VK_END, VK_CLEAR, VK_INSERT, VK_DELETE,
    0, 0, 0, 0, 0, 0, 0, 0,                                     /* FFA0 */
    0, 0, VK_MULTIPLY, VK_ADD,                                  /* FFA8 */
    /* Windows always generates VK_DECIMAL for Del/. on keypad while some
     * X11 keyboard layouts generate XK_KP_Separator instead of XK_KP_Decimal
     * in order to produce a locale dependent numeric separator.
     */
    VK_DECIMAL, VK_SUBTRACT, VK_DECIMAL, VK_DIVIDE,
    VK_NUMPAD0, VK_NUMPAD1, VK_NUMPAD2, VK_NUMPAD3,             /* FFB0 */
    VK_NUMPAD4, VK_NUMPAD5, VK_NUMPAD6, VK_NUMPAD7,
    VK_NUMPAD8, VK_NUMPAD9, 0, 0, 0, VK_OEM_NEC_EQUAL,          /* FFB8 */
    /* function keys */
    VK_F1, VK_F2,
    VK_F3, VK_F4, VK_F5, VK_F6, VK_F7, VK_F8, VK_F9, VK_F10,    /* FFC0 */
    VK_F11, VK_F12, VK_F13, VK_F14, VK_F15, VK_F16, VK_F17, VK_F18, /* FFC8 */
    VK_F19, VK_F20, VK_F21, VK_F22, VK_F23, VK_F24, 0, 0,       /* FFD0 */
    0, 0, 0, 0, 0, 0, 0, 0,                                     /* FFD8 */
    /* modifier keys */
    0, VK_LSHIFT, VK_RSHIFT, VK_LCONTROL,                       /* FFE0 */
    VK_RCONTROL, VK_CAPITAL, 0, VK_LMENU,
    VK_RMENU, VK_LMENU, VK_RMENU, VK_LWIN, VK_RWIN, 0, 0, 0,    /* FFE8 */
    0, 0, 0, 0, 0, 0, 0, 0,                                     /* FFF0 */
    0, 0, 0, 0, 0, 0, 0, VK_DELETE                              /* FFF8 */
};

static const WORD xfree86_vendor_key_vkey[256] =
{
    0, 0, 0, 0, 0, 0, 0, 0,                                     /* 1008FF00 */
    0, 0, 0, 0, 0, 0, 0, 0,                                     /* 1008FF08 */
    0, VK_VOLUME_DOWN, VK_VOLUME_MUTE, VK_VOLUME_UP,            /* 1008FF10 */
    VK_MEDIA_PLAY_PAUSE, VK_MEDIA_STOP,
    VK_MEDIA_PREV_TRACK, VK_MEDIA_NEXT_TRACK,
    0, VK_LAUNCH_MAIL, 0, VK_BROWSER_SEARCH,                    /* 1008FF18 */
    0, 0, 0, VK_BROWSER_HOME,
    0, 0, 0, 0, 0, 0, VK_BROWSER_BACK, VK_BROWSER_FORWARD,      /* 1008FF20 */
    VK_BROWSER_STOP, VK_BROWSER_REFRESH, 0, 0, 0, 0, 0, 0,      /* 1008FF28 */
    VK_BROWSER_FAVORITES, 0, VK_LAUNCH_MEDIA_SELECT, 0,         /* 1008FF30 */
    0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0,                                     /* 1008FF38 */
    0, 0, 0, 0, 0, 0, 0, 0,                                     /* 1008FF40 */
    0, 0, 0, 0, 0, 0, 0, 0,                                     /* 1008FF48 */
    0, 0, 0, 0, 0, 0, 0, 0,                                     /* 1008FF50 */
    0, 0, 0, 0, 0, 0, 0, 0,                                     /* 1008FF58 */
    0, 0, 0, 0, 0, 0, 0, 0,                                     /* 1008FF60 */
    0, 0, 0, 0, 0, 0, 0, 0,                                     /* 1008FF68 */
    0, 0, 0, 0, 0, 0, 0, 0,                                     /* 1008FF70 */
    0, 0, 0, 0, 0, 0, 0, 0,                                     /* 1008FF78 */
    0, 0, 0, 0, 0, 0, 0, 0,                                     /* 1008FF80 */
    0, 0, 0, 0, 0, 0, 0, 0,                                     /* 1008FF88 */
    0, 0, 0, 0, 0, 0, 0, 0,                                     /* 1008FF90 */
    0, 0, 0, 0, 0, 0, 0, 0,                                     /* 1008FF98 */
    0, 0, 0, 0, 0, 0, 0, 0,                                     /* 1008FFA0 */
    0, 0, 0, 0, 0, 0, 0, 0,                                     /* 1008FFA8 */
    0, 0, 0, 0, 0, 0, 0, 0,                                     /* 1008FFB0 */
    0, 0, 0, 0, 0, 0, 0, 0,                                     /* 1008FFB8 */
    0, 0, 0, 0, 0, 0, 0, 0,                                     /* 1008FFC0 */
    0, 0, 0, 0, 0, 0, 0, 0,                                     /* 1008FFC8 */
    0, 0, 0, 0, 0, 0, 0, 0,                                     /* 1008FFD0 */
    0, 0, 0, 0, 0, 0, 0, 0,                                     /* 1008FFD8 */
    0, 0, 0, 0, 0, 0, 0, 0,                                     /* 1008FFE0 */
    0, 0, 0, 0, 0, 0, 0, 0,                                     /* 1008FFE8 */
    0, 0, 0, 0, 0, 0, 0, 0,                                     /* 1008FFF0 */
    0, 0, 0, 0, 0, 0, 0, 0                                      /* 1008FFF8 */
};

/* Returns the Windows virtual key code associated with the X event <e> */
/* kbd_section must be held */
static WORD EVENT_event_to_vkey( XIC xic, XKeyEvent *e)
{
    KeySym keysym = 0;
    Status status;
    char buf[24];

    /* Clients should pass only KeyPress events to XmbLookupString */
    if (xic && e->type == KeyPress)
        XmbLookupString(xic, e, buf, sizeof(buf), &keysym, &status);
    else
        XLookupString(e, buf, sizeof(buf), &keysym, NULL);

    if ((e->state & NumLockMask) &&
        (keysym == XK_KP_Separator || keysym == XK_KP_Decimal ||
         (keysym >= XK_KP_0 && keysym <= XK_KP_9)))
        /* Only the Keypad keys 0-9 and . send different keysyms
         * depending on the NumLock state */
        return nonchar_key_vkey[keysym & 0xFF];

    /* Pressing the Pause/Break key alone produces VK_PAUSE vkey, while
     * pressing Ctrl+Pause/Break produces VK_CANCEL. */
    if ((e->state & ControlMask) && (keysym == XK_Break))
        return VK_CANCEL;

    TRACE_(key)("e->keycode = %u\n", e->keycode);

    return group_keyc2vkey[event_group( e->state )][e->keycode];
}


/* whether the user holds the left Ctrl key */
static BOOL left_control_pressed(void)
{
    char keys[32];
    int keycode;

    XQueryKeymap( thread_init_display(), keys );
    for (keycode = min_keycode; keycode <= max_keycode; keycode++)
        if ((group_keyc2vkey[active_group][keycode] & 0xff) == VK_LCONTROL && (keys[keycode / 8] & (1 << (keycode % 8)))) return TRUE;
    return FALSE;
}

/***********************************************************************
 *           X11DRV_send_keyboard_input
 */
static void X11DRV_send_keyboard_input( HWND hwnd, WORD vkey, WORD scan, UINT flags, UINT time )
{
    INPUT input;

    /* As on Windows, AltGr is the left Ctrl key and the right Alt key: Ctrl goes down first, unless there is one down, and up
     * first, unless the user holds it. The flag may be another process's, when the focus has changed in between. */
    if (vkey == VK_RMENU && (flags & KEYEVENTF_KEYUP))
    {
        if ((group_altgr[active_group] || altgr_control_sent) && !left_control_pressed())
            X11DRV_send_keyboard_input( hwnd, VK_LCONTROL, 0x21d, KEYEVENTF_KEYUP, time );
        altgr_control_sent = FALSE;
    }
    else if (vkey == VK_RMENU && group_altgr[active_group] && !(NtUserGetAsyncKeyState( VK_CONTROL ) & 0x8000))
    {
        X11DRV_send_keyboard_input( hwnd, VK_LCONTROL, 0x21d, 0, time );
        altgr_control_sent = TRUE;
    }

    TRACE_(key)( "hwnd %p vkey=%04x scan=%04x flags=%04x\n", hwnd, vkey, scan, flags );

    input.type           = INPUT_KEYBOARD;
    input.ki.wVk         = vkey;
    input.ki.wScan       = scan;
    input.ki.dwFlags     = flags;
    input.ki.time        = time;
    input.ki.dwExtraInfo = 0;

    NtUserSendHardwareInput( hwnd, 0, &input, 0 );
}


/***********************************************************************
 *           set_async_key_state
 */
static void set_async_key_state( const BYTE state[256] )
{
    SERVER_START_REQ( set_key_state )
    {
        req->async = 1;
        wine_server_add_data( req, state, 256 );
        wine_server_call( req );
    }
    SERVER_END_REQ;
}

static void update_key_state( BYTE *keystate, BYTE key, int down )
{
    if (down)
    {
        if (!(keystate[key] & 0x80)) keystate[key] ^= 0x01;
        keystate[key] |= 0x80;
    }
    else keystate[key] &= ~0x80;
}

static BOOL scan_is_extended( WORD scan )
{
    return scan & 0x100 || scan == 0x36;
}

/***********************************************************************
 *           X11DRV_KeymapNotify
 *
 * Update modifiers state (Ctrl, Alt, Shift) when window is activated.
 *
 * This handles the case where one uses Ctrl+... Alt+... or Shift+.. to switch
 * from wine to another application and back.
 * Toggle keys are handled in HandleEvent.
 */
BOOL X11DRV_KeymapNotify( HWND hwnd, XEvent *event )
{
    int i, j;
    BYTE keystate[256];
    WORD vkey;
    DWORD flags;
    KeyCode keycode;
    HWND keymapnotify_hwnd;
    BOOL changed = FALSE;
    struct {
        WORD vkey;
        WORD scan;
        WORD pressed;
    } keys[256];
    struct x11drv_thread_data *thread_data = x11drv_thread_data();

    keymapnotify_hwnd = thread_data->keymapnotify_hwnd;
    thread_data->keymapnotify_hwnd = NULL;

    if (!NtUserGetAsyncKeyboardState( keystate )) return FALSE;

    memset(keys, 0, sizeof(keys));

    pthread_mutex_lock( &kbd_mutex );

    /* the minimum keycode is always greater or equal to 8, so we can
     * skip the first 8 values, hence start at 1
     */
    for (i = 1; i < 32; i++)
    {
        for (j = 0; j < 8; j++)
        {
            keycode = (i * 8) + j;
            vkey = group_keyc2vkey[active_group][keycode];

            /* If multiple keys map to the same vkey, we want to report it as
             * pressed iff any of them are pressed. */
            if (!keys[vkey & 0xff].vkey)
            {
                keys[vkey & 0xff].vkey = vkey;
                keys[vkey & 0xff].scan = keyc2scan( keycode, 0 );
            }

            if (event->xkeymap.key_vector[i] & (1<<j)) keys[vkey & 0xff].pressed = TRUE;
        }
    }

    /* the left Ctrl key goes with AltGr */
    if (keys[VK_RMENU].pressed && group_altgr[active_group] && !keys[VK_RCONTROL].pressed) keys[VK_LCONTROL].pressed = TRUE;

    /* X11DRV_KeymapNotify reports physical keys only, and may arrive ahead of
     * a queued ButtonPress or KeyPress; never drop a modifier that Sticky Keys
     * is actively holding (its own release paths drop it when inactive). */
    for (vkey = 1; vkey <= 0xff; vkey++)
    {
        if (keys[vkey].vkey && !(keystate[vkey] & 0x80) != !keys[vkey].pressed)
        {
            if (thread_data && thread_data->sticky_keys && thread_data->held_mods_count && !keys[vkey].pressed)
            {
                unsigned int idx;
                for (idx = 0; idx < thread_data->held_mods_count; idx++)
                    if (thread_data->held_mods[idx].vkey == vkey) break;
                if (idx < thread_data->held_mods_count) continue;
            }
            TRACE( "Adjusting state for vkey %#.2x. State before %#.2x\n",
                   keys[vkey].vkey, keystate[vkey]);

            /* This KeymapNotify follows a FocusIn(mode=NotifyUngrab) event,
             * which is caused by a keyboard grab being released.
             * See XGrabKeyboard().
             *
             * We might have missed some key press/release events while the
             * keyboard was grabbed, but keyboard grab doesn't generate focus
             * lost / focus gained events on the Windows side, so the affected
             * program is not aware that it needs to resync the keyboard state.
             *
             * This, for example, may cause Alt being stuck after using Alt+Tab.
             *
             * To work around that problem we sync any possible key releases.
             *
             * Syncing key presses is not feasible as window managers differ in
             * event sequences, e.g. KDE performs two keyboard grabs for
             * Alt+Tab, which would sync the Tab press.
             */
            if (keymapnotify_hwnd && !keys[vkey].pressed)
            {
                TRACE( "Sending KEYUP for a modifier %#.2x\n", vkey);
                flags = KEYEVENTF_KEYUP;
                if (scan_is_extended( keys[vkey].scan )) flags |= KEYEVENTF_EXTENDEDKEY;
                X11DRV_send_keyboard_input( keymapnotify_hwnd, vkey, keys[vkey].scan & 0xff, flags, NtGetTickCount() );
            }

            update_key_state( keystate, vkey, keys[vkey].pressed );
            changed = TRUE;
        }
    }

    pthread_mutex_unlock( &kbd_mutex );
    if (!changed) return FALSE;

    update_key_state( keystate, VK_CONTROL, (keystate[VK_LCONTROL] | keystate[VK_RCONTROL]) & 0x80 );
    update_key_state( keystate, VK_MENU, (keystate[VK_LMENU] | keystate[VK_RMENU]) & 0x80 );
    update_key_state( keystate, VK_SHIFT, (keystate[VK_LSHIFT] | keystate[VK_RSHIFT]) & 0x80 );
    set_async_key_state( keystate );
    return TRUE;
}

static void adjust_lock_state( BYTE *keystate, HWND hwnd, WORD vkey, WORD scan, DWORD flags, DWORD time )
{
    BYTE prev_state = keystate[vkey] & 0x01;

    X11DRV_send_keyboard_input( hwnd, vkey, scan, flags, time );
    X11DRV_send_keyboard_input( hwnd, vkey, scan, flags ^ KEYEVENTF_KEYUP, time );

    /* Keyboard hooks may have blocked processing lock keys causing our state
     * to be different than state on X server side. Although Windows allows hooks
     * to block changing state, we can't prevent it on X server side. Having
     * different states would cause us to try to adjust it again on the next
     * key event. We prevent that by overriding hooks and setting key states here. */
    if (NtUserGetAsyncKeyboardState( keystate ) && (keystate[vkey] & 0x01) == prev_state)
    {
        WARN("keystate %x not changed (%#.2x), probably blocked by hooks\n", vkey, keystate[vkey]);
        keystate[vkey] ^= 0x01;
        set_async_key_state( keystate );
    }
}

static void update_lock_state( HWND hwnd, WORD vkey, UINT state, UINT time )
{
    BYTE keystate[256];

    /* Note: X sets the below states on key down and clears them on key up.
       Windows triggers them on key down. */

    if (!NtUserGetAsyncKeyboardState( keystate )) return;

    /* Adjust the CAPSLOCK state if it has been changed outside wine */
    if (!(keystate[VK_CAPITAL] & 0x01) != !(state & LockMask) && vkey != VK_CAPITAL)
    {
        DWORD flags = 0;
        if (keystate[VK_CAPITAL] & 0x80) flags ^= KEYEVENTF_KEYUP;
        TRACE("Adjusting CapsLock state (%#.2x)\n", keystate[VK_CAPITAL]);
        adjust_lock_state( keystate, hwnd, VK_CAPITAL, 0x3a, flags, time );
    }

    /* Adjust the NUMLOCK state if it has been changed outside wine */
    if (!(keystate[VK_NUMLOCK] & 0x01) != !(state & NumLockMask) && (vkey & 0xff) != VK_NUMLOCK)
    {
        DWORD flags = KEYEVENTF_EXTENDEDKEY;
        if (keystate[VK_NUMLOCK] & 0x80) flags ^= KEYEVENTF_KEYUP;
        TRACE("Adjusting NumLock state (%#.2x)\n", keystate[VK_NUMLOCK]);
        adjust_lock_state( keystate, hwnd, VK_NUMLOCK, 0x45, flags, time );
    }

    /* Adjust the SCROLLLOCK state if it has been changed outside wine */
    if (!(keystate[VK_SCROLL] & 0x01) != !(state & ScrollLockMask) && vkey != VK_SCROLL)
    {
        DWORD flags = 0;
        if (keystate[VK_SCROLL] & 0x80) flags ^= KEYEVENTF_KEYUP;
        TRACE("Adjusting ScrLock state (%#.2x)\n", keystate[VK_SCROLL]);
        adjust_lock_state( keystate, hwnd, VK_SCROLL, 0x46, flags, time );
    }
}

#define STICKY_MOUSE_BTN_MASK (Button1Mask | Button2Mask | Button3Mask)
#define STICKY_XKB_MOD_MASK (XkbModifierStateMask | XkbModifierBaseMask | \
                             XkbModifierLatchMask | XkbModifierLockMask)

static UINT sticky_mod_mask( Display *display, unsigned int keycode, int group, WORD vkey )
{
    switch (vkey)
    {
    case VK_LSHIFT:
    case VK_RSHIFT:
        return ShiftMask;
    case VK_LCONTROL:
    case VK_RCONTROL:
        return ControlMask;
    case VK_LMENU:
        return Mod1Mask;
    case VK_RMENU:
        if (display && group_keysym( display, keycode, group, 0 ) == XK_ISO_Level3_Shift)
            return Mod5Mask;
        return Mod1Mask;
    case VK_LWIN:
    case VK_RWIN:
        return Mod4Mask;
    default:
        return 0;
    }
}

static int sticky_find_held( const struct x11drv_thread_data *thread, WORD vkey )
{
    unsigned int i;
    for (i = 0; i < thread->held_mods_count; i++)
        if (thread->held_mods[i].vkey == vkey) return (int)i;
    return -1;
}

static void sticky_push_held( struct x11drv_thread_data *thread, HWND hwnd, WORD vkey,
                              WORD scan, DWORD flags, UINT mask )
{
    int idx = sticky_find_held( thread, vkey );
    if (idx >= 0)
    {
        thread->held_mods[idx].hwnd = hwnd;
        thread->held_mods[idx].scan = scan;
        thread->held_mods[idx].flags = flags & ~KEYEVENTF_KEYUP;
        thread->held_mods[idx].mask = mask;
        return;
    }
    if (thread->held_mods_count < MAX_STICKY_HELD_MODS)
    {
        struct sticky_held_mod *mod = &thread->held_mods[thread->held_mods_count++];
        mod->hwnd = hwnd;
        mod->vkey = vkey;
        mod->scan = scan;
        mod->flags = flags & ~KEYEVENTF_KEYUP;
        mod->mask = mask;
    }
}

static void sticky_remove_held( struct x11drv_thread_data *thread, unsigned int idx,
                                HWND hwnd, BOOL send_keyup, DWORD time )
{
    struct sticky_held_mod mod = thread->held_mods[idx];
    memmove( &thread->held_mods[idx], &thread->held_mods[idx + 1],
             (thread->held_mods_count - idx - 1) * sizeof(thread->held_mods[0]) );
    thread->held_mods_count--;
    if (send_keyup)
        X11DRV_send_keyboard_input( hwnd, mod.vkey, mod.scan, mod.flags | KEYEVENTF_KEYUP, time );
}

void x11drv_sticky_release_all( HWND hwnd )
{
    struct x11drv_thread_data *thread = x11drv_thread_data();
    DWORD time = NtGetTickCount();

    if (!thread) return;
    while (thread->held_mods_count)
        sticky_remove_held( thread, thread->held_mods_count - 1, hwnd, TRUE, time );
    memset( thread->non_mod_keys, 0, sizeof(thread->non_mod_keys) );
    thread->non_mod_down = 0;
}

static void sticky_release_missing( struct x11drv_thread_data *thread, HWND hwnd,
                                    unsigned int state, WORD vkey, DWORD time )
{
    unsigned int i;

    for (i = thread->held_mods_count; i--;)
        if (thread->held_mods[i].vkey != vkey && !(state & thread->held_mods[i].mask))
            sticky_remove_held( thread, i, hwnd, TRUE, time );
}

void x11drv_sticky_release_hwnd( HWND hwnd )
{
    struct x11drv_thread_data *thread = x11drv_thread_data();
    DWORD time = NtGetTickCount();
    unsigned int i;

    if (!thread || !hwnd) return;
    for (i = thread->held_mods_count; i--;)
        if (thread->held_mods[i].hwnd == hwnd)
            sticky_remove_held( thread, i, 0, TRUE, time );
}

static void sticky_release_inactive( struct x11drv_thread_data *thread, HWND hwnd,
                                     Display *display, BOOL release_latched, DWORD time )
{
    XkbStateRec st = {0};
    unsigned int keep = 0, i;

    if (!thread->held_mods_count) return;
    if (display && XkbGetState( display, XkbUseCoreKbd, &st ) == Success)
        keep = release_latched ? (st.base_mods | st.locked_mods)
                               : (st.base_mods | st.latched_mods | st.locked_mods);

    for (i = thread->held_mods_count; i--;)
    {
        if (keep & thread->held_mods[i].mask) continue;
        if (release_latched && display && (st.latched_mods & thread->held_mods[i].mask))
            XkbLatchModifiers( display, XkbUseCoreKbd, thread->held_mods[i].mask, 0 );
        sticky_remove_held( thread, i, hwnd, TRUE, time );
    }
}

void x11drv_sticky_button_event( HWND hwnd, UINT button, BOOL press, const XButtonEvent *event )
{
    static const struct
    {
        UINT mask;
        WORD left, right, scan;
        DWORD flags;
    } mods[] =
    {
        { ShiftMask, VK_LSHIFT, VK_RSHIFT, 0x2a, 0 },
        { ControlMask, VK_LCONTROL, VK_RCONTROL, 0x1d, 0 },
        { Mod1Mask, VK_LMENU, VK_RMENU, 0x38, 0 },
        { Mod4Mask, VK_LWIN, VK_RWIN, 0x5b, KEYEVENTF_EXTENDEDKEY },
    };
    struct x11drv_thread_data *thread = x11drv_thread_data();
    DWORD time = EVENT_x11_time_to_win32_time( event->time );

    if (!thread) return;
    if (press)
    {
        if (thread->held_mods_count)
            sticky_release_missing( thread, hwnd, event->state, 0, time );
        if (thread->sticky_keys && (event->state & (ShiftMask | ControlMask | Mod1Mask | Mod4Mask)))
        {
            BYTE state[256];
            XkbStateRec st;
            unsigned int latched = 0, i;

            if (XkbGetState( event->display, XkbUseCoreKbd, &st ) == Success)
                latched = st.latched_mods | st.locked_mods;
            if ((latched & (ShiftMask | ControlMask | Mod1Mask | Mod4Mask)) &&
                NtUserGetAsyncKeyboardState( state ))
            {
                for (i = 0; i < ARRAY_SIZE(mods); i++)
                {
                    if (!(latched & mods[i].mask) ||
                        ((state[mods[i].left] | state[mods[i].right]) & 0x80)) continue;
                    X11DRV_send_keyboard_input( hwnd, mods[i].left, mods[i].scan, mods[i].flags, time );
                    sticky_push_held( thread, hwnd, mods[i].left, mods[i].scan, mods[i].flags, mods[i].mask );
                }
            }
        }
    }
    else
    {
        unsigned int buttons = event->state & STICKY_MOUSE_BTN_MASK;
        if (button < 3) buttons &= ~(Button1Mask << button);
        if (!buttons && thread->held_mods_count)
            sticky_release_inactive( thread, hwnd, event->display, TRUE, time );
    }
}

/* While Sticky Keys are on, hold back the release of a modifier that XKB kept
 * latched or locked after its physical key-up, so Alt+F / Win+E / Ctrl+click
 * arrive as real chords instead of a lone modifier tap. Release when the next
 * non-modifier key or click ends, or when XKB drops the latch/lock. */
static void send_x_key( HWND hwnd, WORD vkey, WORD scan, DWORD flags, DWORD time,
                        const XKeyEvent *event, int group )
{
    static const struct
    {
        UINT mask;
        WORD left, right, scan;
        DWORD flags;
    } mods[] =
    {
        { ShiftMask, VK_LSHIFT, VK_RSHIFT, 0x2a, 0 },
        { ControlMask, VK_LCONTROL, VK_RCONTROL, 0x1d, 0 },
        { Mod1Mask, VK_LMENU, VK_RMENU, 0x38, 0 },
        { Mod4Mask, VK_LWIN, VK_RWIN, 0x5b, KEYEVENTF_EXTENDEDKEY },
    };
    struct x11drv_thread_data *thread = x11drv_thread_data();
    UINT mod_mask = sticky_mod_mask( event->display, event->keycode, group, vkey );
    BYTE state[256];
    unsigned int inserted = 0, i;

    if (!(flags & KEYEVENTF_KEYUP) && thread && thread->held_mods_count)
        sticky_release_missing( thread, hwnd, event->state, vkey, time );

    if (mod_mask && thread)
    {
        int held = sticky_find_held( thread, vkey );
        if (!(flags & KEYEVENTF_KEYUP))
        {
            if (held >= 0) return; /* already down from a previous latch or lock */
            X11DRV_send_keyboard_input( hwnd, vkey, scan, flags, time );
            return;
        }
        if (thread->sticky_keys)
        {
            XkbStateRec st;
            if (XkbGetState( event->display, XkbUseCoreKbd, &st ) == Success &&
                ((st.latched_mods | st.locked_mods) & mod_mask))
            {
                sticky_push_held( thread, hwnd, vkey, scan, flags, mod_mask );
                return;
            }
        }
        if (held >= 0) sticky_remove_held( thread, (unsigned int)held, hwnd, FALSE, time );
        X11DRV_send_keyboard_input( hwnd, vkey, scan, flags, time );
        return;
    }

    if (thread)
    {
        unsigned int kc = event->keycode & 0xff;
        BYTE bit = 1u << (kc & 7);
        if (!(flags & KEYEVENTF_KEYUP))
        {
            if (!(thread->non_mod_keys[kc >> 3] & bit))
            {
                thread->non_mod_keys[kc >> 3] |= bit;
                thread->non_mod_down++;
            }
        }
        else if (thread->non_mod_keys[kc >> 3] & bit)
        {
            thread->non_mod_keys[kc >> 3] &= ~bit;
            thread->non_mod_down--;
        }
    }

    /* Fallback if a modifier was latched in a different X client before focus arrived here. */
    if (!(flags & KEYEVENTF_KEYUP) && thread && thread->sticky_keys &&
        (event->state & (ShiftMask | ControlMask | Mod1Mask | Mod4Mask)) && NtUserGetAsyncKeyboardState( state ))
    {
        for (i = 0; i < ARRAY_SIZE(mods); i++)
        {
            if (vkey == mods[i].left || vkey == mods[i].right || !(event->state & mods[i].mask) ||
                ((state[mods[i].left] | state[mods[i].right]) & 0x80)) continue;
            X11DRV_send_keyboard_input( hwnd, mods[i].left, mods[i].scan, mods[i].flags, time );
            inserted |= 1u << i;
        }
    }
    X11DRV_send_keyboard_input( hwnd, vkey, scan, flags, time );
    for (i = ARRAY_SIZE(mods); inserted && i--;)
        if (inserted & (1u << i))
            X11DRV_send_keyboard_input( hwnd, mods[i].left, mods[i].scan, mods[i].flags | KEYEVENTF_KEYUP, time );

    if ((flags & KEYEVENTF_KEYUP) && thread && !thread->non_mod_down && thread->held_mods_count)
        sticky_release_inactive( thread, hwnd, event->display, FALSE, time );
}

/***********************************************************************
 *           X11DRV_KeyEvent
 *
 * Handle a X key event
 */
BOOL X11DRV_KeyEvent( HWND hwnd, XEvent *xev )
{
    XKeyEvent *event = &xev->xkey;
    char buf[24];
    char *Str = buf;
    KeySym keysym = 0;
    WORD vkey = 0, scan;
    DWORD dwFlags;
    int ascii_chars;
    XIC xic = X11DRV_get_ic( hwnd );
    DWORD event_time = EVENT_x11_time_to_win32_time(event->time);
    struct x11drv_win_data *data;
    Status status = 0;
    int group;

    TRACE_(key)("type %d, window %lx, state 0x%04x, keycode %u\n",
		event->type, event->window, event->state, event->keycode);

    if (event->type == KeyPress && (data = get_win_data( hwnd )))
    {
        window_set_user_time( data, event->time, FALSE );
        release_win_data( data );
    }

    /* Clients should pass only KeyPress events to XmbLookupString */
    if (xic && event->type == KeyPress)
    {
        ascii_chars = XmbLookupString(xic, event, buf, sizeof(buf), &keysym, &status);
        TRACE_(key)("XmbLookupString needs %i byte(s)\n", ascii_chars);
        if (status == XBufferOverflow)
        {
            Str = malloc( ascii_chars );
            if (Str == NULL)
            {
                ERR_(key)("Failed to allocate memory!\n");
                return FALSE;
            }
            ascii_chars = XmbLookupString(xic, event, Str, ascii_chars, &keysym, &status);
        }
    }
    else
        ascii_chars = XLookupString(event, buf, sizeof(buf), &keysym, NULL);

    TRACE_(key)("nbyte = %d, status %d\n", ascii_chars, status);

    if (status == XLookupChars)
    {
        xim_set_result_string( hwnd, Str, ascii_chars );
        if (buf != Str)
            free( Str );
        return TRUE;
    }

    pthread_mutex_lock( &kbd_mutex );

    /* Save also all possible modifier states. */
    AltGrMask = event->state & (0x6000 | Mod1Mask | Mod2Mask | Mod3Mask | Mod4Mask | Mod5Mask);
    active_group = event_group( event->state );

    /* a key goes up as the virtual key that went down, though the layout may be another by then */
    if (event->type == KeyPress) pressed_group[event->keycode & 0xff] = active_group + 1;
    else if (pressed_group[event->keycode & 0xff])
    {
        event->state = set_event_group( event->state, pressed_group[event->keycode & 0xff] - 1 );
        pressed_group[event->keycode & 0xff] = 0;
    }
    group = event_group( event->state );

    if (TRACE_ON(key)){
	const char *ksname;

        ksname = XKeysymToString(keysym);
	if (!ksname)
	  ksname = "No Name";
	TRACE_(key)("%s : keysym=%lx (%s), # of chars=%d / %s\n",
                    (event->type == KeyPress) ? "KeyPress" : "KeyRelease",
                    keysym, ksname, ascii_chars, debugstr_an(Str, ascii_chars));
    }
    if (buf != Str)
        free( Str );

    scan = keyc2scan( event->keycode, event->state );
    vkey = EVENT_event_to_vkey(xic,event);
    /* X returns keycode 0 for composed characters */
    if (!vkey && ascii_chars) vkey = VK_NONAME;

    TRACE_(key)("keycode %u converted to vkey 0x%X scan %04x\n",
                event->keycode, vkey, scan);

    pthread_mutex_unlock( &kbd_mutex );

    if (!vkey) return FALSE;

    dwFlags = 0;
    if ( event->type == KeyRelease ) dwFlags |= KEYEVENTF_KEYUP;
    if (scan_is_extended( scan )) dwFlags |= KEYEVENTF_EXTENDEDKEY;

    update_lock_state( hwnd, vkey, event->state, event_time );

    send_x_key( hwnd, vkey & 0xff, scan & 0xff, dwFlags, event_time, event, group );
    return TRUE;
}

static const struct layout_id_map_entry
{
    const char *name;
    LANGID langid;
} layout_ids[] =
{
    { "af", MAKELANGID(LANG_DARI, SUBLANG_DEFAULT) },
    { "al", MAKELANGID(LANG_ALBANIAN, SUBLANG_DEFAULT) },
    { "am", MAKELANGID(LANG_ARMENIAN, SUBLANG_DEFAULT) },
    { "ara", MAKELANGID(LANG_ARABIC, SUBLANG_DEFAULT) },
    { "at", MAKELANGID(LANG_GERMAN, SUBLANG_GERMAN_AUSTRIAN) },
    { "az", MAKELANGID(LANG_AZERBAIJANI, SUBLANG_DEFAULT) },
    { "au", MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_AUS) },
    { "ba", MAKELANGID(LANG_BOSNIAN, SUBLANG_BOSNIAN_BOSNIA_HERZEGOVINA_CYRILLIC) },
    { "bd", MAKELANGID(LANG_BANGLA, SUBLANG_BANGLA_BANGLADESH) },
    { "be", MAKELANGID(LANG_FRENCH, SUBLANG_FRENCH_BELGIAN) },
    { "bg", MAKELANGID(LANG_BULGARIAN, SUBLANG_DEFAULT) },
    { "br", MAKELANGID(LANG_PORTUGUESE, SUBLANG_PORTUGUESE_BRAZILIAN) },
    { "brai", MAKELANGID(LANG_NEUTRAL, SUBLANG_CUSTOM_DEFAULT) },
    { "bt", MAKELANGID(LANG_TIBETAN, 3) },
    { "bw", MAKELANGID(LANG_TSWANA, SUBLANG_TSWANA_BOTSWANA) },
    { "by", MAKELANGID(LANG_BELARUSIAN, SUBLANG_DEFAULT) },
    { "ca", MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_CAN) },
    { "cd", MAKELANGID(LANG_FRENCH, SUBLANG_CUSTOM_UNSPECIFIED) },
    { "ch", MAKELANGID(LANG_GERMAN, SUBLANG_GERMAN_SWISS) },
    { "cm", MAKELANGID(LANG_FRENCH, 11) },
    { "cn", MAKELANGID(LANG_CHINESE, SUBLANG_CHINESE_SIMPLIFIED) },
    { "cz", MAKELANGID(LANG_CZECH, SUBLANG_DEFAULT) },
    { "de", MAKELANGID(LANG_GERMAN, SUBLANG_DEFAULT) },
    { "dk", MAKELANGID(LANG_DANISH, SUBLANG_DEFAULT) },
    { "dz", MAKELANGID(LANG_TAMAZIGHT, SUBLANG_TAMAZIGHT_ALGERIA_LATIN) },
    { "ee", MAKELANGID(LANG_ESTONIAN, SUBLANG_DEFAULT) },
    { "epo", MAKELANGID(LANG_NEUTRAL, SUBLANG_CUSTOM_DEFAULT) },
    { "es", MAKELANGID(LANG_SPANISH, SUBLANG_DEFAULT) },
    { "et", MAKELANGID(LANG_AMHARIC, SUBLANG_DEFAULT) },
    { "fi", MAKELANGID(LANG_FINNISH, SUBLANG_DEFAULT) },
    { "fo", MAKELANGID(LANG_FAEROESE, SUBLANG_DEFAULT) },
    { "fr", MAKELANGID(LANG_FRENCH, SUBLANG_DEFAULT) },
    { "gb", MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_UK) },
    { "ge", MAKELANGID(LANG_GEORGIAN, SUBLANG_DEFAULT) },
    { "gh", MAKELANGID(LANG_ENGLISH, SUBLANG_CUSTOM_UNSPECIFIED) },
    { "gn", MAKELANGID(LANG_NEUTRAL, SUBLANG_CUSTOM_DEFAULT) },
    { "gr", MAKELANGID(LANG_GREEK, SUBLANG_DEFAULT) },
    { "hr", MAKELANGID(LANG_CROATIAN, SUBLANG_DEFAULT) },
    { "hu", MAKELANGID(LANG_HUNGARIAN, SUBLANG_DEFAULT) },
    { "id", MAKELANGID(LANG_INDONESIAN, SUBLANG_DEFAULT) },
    { "ie", MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_EIRE) },
    { "il", MAKELANGID(LANG_HEBREW, SUBLANG_DEFAULT) },
    { "in", MAKELANGID(LANG_HINDI, SUBLANG_DEFAULT) },
    { "iq", MAKELANGID(LANG_ARABIC, SUBLANG_ARABIC_IRAQ) },
    { "ir", MAKELANGID(LANG_PERSIAN, SUBLANG_DEFAULT) },
    { "is", MAKELANGID(LANG_ICELANDIC, SUBLANG_DEFAULT) },
    { "it", MAKELANGID(LANG_ITALIAN, SUBLANG_DEFAULT) },
    { "jp", MAKELANGID(LANG_JAPANESE, SUBLANG_DEFAULT) },
    { "ke", MAKELANGID(LANG_NEUTRAL, SUBLANG_CUSTOM_DEFAULT) },
    { "kg", MAKELANGID(LANG_KYRGYZ, SUBLANG_DEFAULT) },
    { "kh", MAKELANGID(LANG_KHMER, SUBLANG_DEFAULT) },
    { "kr", MAKELANGID(LANG_KOREAN, SUBLANG_DEFAULT) },
    { "kz", MAKELANGID(LANG_KAZAK, SUBLANG_DEFAULT) },
    { "la", MAKELANGID(LANG_LAO, SUBLANG_DEFAULT) },
    { "latam", MAKELANGID(LANG_SPANISH, SUBLANG_CUSTOM_UNSPECIFIED) },
    { "lk", MAKELANGID(LANG_SINHALESE, SUBLANG_DEFAULT) },
    { "lt", MAKELANGID(LANG_LITHUANIAN, SUBLANG_DEFAULT) },
    { "lv", MAKELANGID(LANG_LATVIAN, SUBLANG_DEFAULT) },
    { "ma", MAKELANGID(LANG_ARABIC, SUBLANG_ARABIC_MOROCCO) },
    { "mao", MAKELANGID(LANG_MAORI, SUBLANG_DEFAULT) },
    { "md", MAKELANGID(LANG_ROMANIAN, SUBLANG_CUSTOM_UNSPECIFIED) },
    { "me", MAKELANGID(LANG_SERBIAN, SUBLANG_SERBIAN_MONTENEGRO_LATIN) },
    { "mk", MAKELANGID(LANG_MACEDONIAN, SUBLANG_DEFAULT) },
    { "ml", MAKELANGID(LANG_NEUTRAL, SUBLANG_CUSTOM_DEFAULT) },
    { "mm", MAKELANGID(0x55 /*LANG_BURMESE*/, SUBLANG_DEFAULT) },
    { "mn", MAKELANGID(LANG_MONGOLIAN, SUBLANG_DEFAULT) },
    { "mt", MAKELANGID(LANG_MALTESE, SUBLANG_DEFAULT) },
    { "mv", MAKELANGID(LANG_DIVEHI, SUBLANG_DEFAULT) },
    { "my", MAKELANGID(LANG_MALAY, SUBLANG_DEFAULT) },
    { "ng", MAKELANGID(LANG_ENGLISH, SUBLANG_CUSTOM_UNSPECIFIED) },
    { "nl", MAKELANGID(LANG_DUTCH, SUBLANG_DEFAULT) },
    { "no", MAKELANGID(LANG_NORWEGIAN, SUBLANG_DEFAULT) },
    { "np", MAKELANGID(LANG_NEPALI, SUBLANG_DEFAULT) },
    { "ph", MAKELANGID(LANG_FILIPINO, SUBLANG_DEFAULT) },
    { "pk", MAKELANGID(LANG_URDU, SUBLANG_DEFAULT) },
    { "pl", MAKELANGID(LANG_POLISH, SUBLANG_DEFAULT) },
    { "pt", MAKELANGID(LANG_PORTUGUESE, SUBLANG_PORTUGUESE) },
    { "ro", MAKELANGID(LANG_ROMANIAN, SUBLANG_DEFAULT) },
    { "rs", MAKELANGID(LANG_SERBIAN, SUBLANG_SERBIAN_LATIN) },
    { "ru", MAKELANGID(LANG_RUSSIAN, SUBLANG_DEFAULT) },
    { "se", MAKELANGID(LANG_SWEDISH, SUBLANG_DEFAULT) },
    { "si", MAKELANGID(LANG_SLOVENIAN, SUBLANG_DEFAULT) },
    { "sk", MAKELANGID(LANG_SLOVAK, SUBLANG_DEFAULT) },
    { "sn", MAKELANGID(LANG_WOLOF, SUBLANG_DEFAULT) },
    { "sy", MAKELANGID(LANG_SYRIAC, SUBLANG_DEFAULT) },
    { "tg", MAKELANGID(LANG_FRENCH, SUBLANG_CUSTOM_UNSPECIFIED) },
    { "th", MAKELANGID(LANG_THAI, SUBLANG_DEFAULT) },
    { "tj", MAKELANGID(LANG_TAJIK, SUBLANG_DEFAULT) },
    { "tm", MAKELANGID(LANG_TURKMEN, SUBLANG_DEFAULT) },
    { "tr", MAKELANGID(LANG_TURKISH, SUBLANG_DEFAULT) },
    { "tw", MAKELANGID(LANG_CHINESE, SUBLANG_CHINESE_TRADITIONAL) },
    { "tz", MAKELANGID(LANG_SWAHILI, SUBLANG_CUSTOM_UNSPECIFIED) },
    { "ua", MAKELANGID(LANG_UKRAINIAN, SUBLANG_DEFAULT) },
    { "us", MAKELANGID(LANG_ENGLISH, SUBLANG_DEFAULT) },
    { "uz", MAKELANGID(LANG_UZBEK, 2) },
    { "vn", MAKELANGID(LANG_VIETNAMESE, SUBLANG_DEFAULT) },
    { "za", MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_SOUTH_AFRICA) },
};

static int layout_id_map_cmp( const void *key, const void *element )
{
    const struct layout_id_map_entry *entry = element;
    return strcmp( key, entry->name );
}

static LANGID langid_from_xkb_layout( const char *layout )
{
    const struct layout_id_map_entry *entry;

    entry = bsearch( layout, layout_ids, ARRAY_SIZE(layout_ids), sizeof(*layout_ids), layout_id_map_cmp );
    if (entry) return entry->langid;

    FIXME( "Unknown layout %s\n", debugstr_a(layout) );
    return MAKELANGID(LANG_NEUTRAL, SUBLANG_CUSTOM_UNSPECIFIED);
};

static const char *xkb_layout_from_langid( LANGID langid )
{
    for (int i = 0; i < ARRAY_SIZE(layout_ids); i++)
        if (langid == layout_ids[i].langid)
            return layout_ids[i].name;
    return NULL;
}

static const struct klid_map_entry
{
    const char *layout;
    const char *variant;
    DWORD klid;
} klid_map[] =
{
    { "us", "dvorak", 0x00010409 },
    { "us", "dvorak-l", 0x00030409 },
    { "us", "dvorak-r", 0x00040409 },
};

static int klid_map_cmp( const void *key, const void *element )
{
    const struct klid_map_entry *map_key = key;
    const struct klid_map_entry *entry = element;
    int c;

    if ((c = strcmp( map_key->layout, entry->layout ))) return c;
    return strcmp( map_key->variant, entry->variant );
}

static DWORD klid_from_xkb_layout( const char *layout, const char *variant )
{
    struct klid_map_entry key = { layout, variant };
    const struct klid_map_entry *entry;

    if (!variant)
        return 0;

    entry = bsearch( &key, klid_map, ARRAY_SIZE(klid_map), sizeof(*klid_map), klid_map_cmp );
    if (entry) return entry->klid;

    FIXME( "Unknown variant %s\n", debugstr_a(variant) );
    return -1;
}

/* fuzzy layout detection through keysym / keycode matching, kbd_section must be held */
static unsigned int detect_keyboard_layout( Display *display, XModifierKeymap *modmap, unsigned int xkb_group )
{
  unsigned current, match, mismatch, seq, i, syms, best_layout = 0;
  int score, keyc, key, pkey, ok;
  KeySym keysym;
  const char (*lkey)[MAIN_LEN][4];
  unsigned max_seq = 0;
  int max_score = INT_MIN, ismatch = 0;
  char ckey[256][4];
  unsigned int state, altgr_mod = 0, dummy, mod;

  TRACE( "display %p, mmp %p, xkb_group %u\n", display, modmap, xkb_group );

  for (mod = 0; mod < 8 * modmap->max_keypermod; mod++)
  {
      int xmod = 1 << (mod / modmap->max_keypermod);

      if (!(keyc = modmap->modifiermap[mod])) continue;
      XkbLookupKeySym( display, keyc, xkb_group * 0x2000, &dummy, &keysym );
      if (keysym == XK_ISO_Level3_Shift) altgr_mod = xmod;
  }
  TRACE( "AltGr is mapped to mod %#x\n", altgr_mod );

  syms = keysyms_per_keycode;
  if (syms > 4) {
    WARN("%d keysyms per keycode not supported, set to 4\n", syms);
    syms = 4;
  }

  memset( ckey, 0, sizeof(ckey) );
  for (keyc = min_keycode; keyc <= max_keycode; keyc++)
  {
      /* get data for keycode from X server */
      for (i = 0; i < syms; i++)
      {
          /* With Xkb, the current group index is encoded in bits 13-14 of the state field.
           * Ref: X Keyboard Extension: Library specification (section 18.1.1)
           */
          state = xkb_group << 13 | (i & 1 ? ShiftMask : 0) | (i & 2 ? altgr_mod : 0);
          if (!XkbLookupKeySym( display, keyc, state, &dummy, &keysym )) continue;
	/* Allow both one-byte and two-byte national keysyms */
	if ((keysym < 0x8000) && (keysym != ' '))
        {
            if (!XkbTranslateKeySym(display, &keysym, 0, &ckey[keyc][i], 1, NULL))
            {
                TRACE("XKB could not translate keysym %04lx\n", keysym);
                /* FIXME: query what keysym is used as Mode_switch, fill XKeyEvent
                 * with appropriate ShiftMask and Mode_switch, use XLookupString
                 * to get character in the local encoding.
                 */
                ckey[keyc][i] = keysym & 0xFF;
            }
        }
	else {
	  ckey[keyc][i] = KEYBOARD_MapDeadKeysym(keysym);
	}
      }
  }

  for (current = 0; main_key_tab[current].comment; current++) {
    TRACE("Attempting to match against \"%s\"\n", main_key_tab[current].comment);
    match = 0;
    mismatch = 0;
    score = 0;
    seq = 0;
    lkey = main_key_tab[current].key;
    pkey = -1;
    for (keyc = min_keycode; keyc <= max_keycode; keyc++) {
      if (ckey[keyc][0]) {
	/* search for a match in layout table */
	/* right now, we just find an absolute match for defined positions */
	/* (undefined positions are ignored, so if it's defined as "3#" in */
	/* the table, it's okay that the X server has "3#£", for example) */
	/* however, the score will be higher for longer matches */
	for (key = 0; key < MAIN_LEN; key++) {
	  for (ok = 0, i = 0; (ok >= 0) && (i < syms); i++) {
	    if ((*lkey)[key][i] && ((*lkey)[key][i] == ckey[keyc][i]))
	      ok++;
	    if ((*lkey)[key][i] && ((*lkey)[key][i] != ckey[keyc][i]))
	      ok = -1;
	  }
	  if (ok > 0) {
	    score += ok;
	    break;
	  }
	}
	/* count the matches and mismatches */
	if (ok > 0) {
	  match++;
	  /* and how much the keycode order matches */
	  if (key > pkey) seq++;
	  pkey = key;
	} else {
          /* print spaces instead of \0's */
          char str[5];
          for (i = 0; i < 4; i++) str[i] = ckey[keyc][i] ? ckey[keyc][i] : ' ';
          str[4] = 0;
          TRACE_(key)("mismatch for keycode %u, got %s\n", keyc, debugstr_a(str));
          mismatch++;
          score -= syms;
	}
      }
    }
    TRACE("matches=%d, mismatches=%d, seq=%d, score=%d\n",
	   match, mismatch, seq, score);
    if (score + (int)seq > max_score + (int)max_seq) {
      /* best match so far */
      best_layout = current;
      max_score = score;
      max_seq = seq;
      ismatch = !mismatch;
    }
  }
  /* we're done, report results if necessary */
  if (!ismatch)
    WARN("Using closest match (%s) for scan/virtual codes mapping.\n",
        main_key_tab[best_layout].comment);

  TRACE("detected layout is \"%s\"\n", main_key_tab[best_layout].comment);
  return best_layout;
}


/* The virtual key of a key by its place, as on Windows' US layout. Layouts without Latin letters have it on Windows too, so
 * that Ctrl+C is the same key in all of them */
static WORD scan_to_qwerty_vkey( WORD scan )
{
    if (scan == 0x29) return main_key_vkey_qwerty[0];
    if (scan >= 0x02 && scan <= 0x0d) return main_key_vkey_qwerty[scan - 0x02 + 1];
    if (scan >= 0x10 && scan <= 0x1b) return main_key_vkey_qwerty[scan - 0x10 + 13];
    if (scan >= 0x1e && scan <= 0x28) return main_key_vkey_qwerty[scan - 0x1e + 25];
    if (scan == 0x2b) return main_key_vkey_qwerty[36];
    if (scan >= 0x2c && scan <= 0x35) return main_key_vkey_qwerty[scan - 0x2c + 37];
    if (scan == 0x56) return main_key_vkey_qwerty[47];
    return 0;
}

static BOOL group_has_latin_letters( Display *display, int group )
{
    KeySym keysym;
    int keyc;

    for (keyc = min_keycode; keyc <= max_keycode; keyc++)
        if ((keysym = group_keysym( display, keyc, group, 0 )) >= XK_a && keysym <= XK_z) return TRUE;
    return FALSE;
}

/* The virtual keys that Windows has in the layout of a group, NULL if it has no such layout */
static const char *get_group_layout_keys( Display *display, int group, const struct layout *layout )
{
    BYTE letters[WEX_LAYOUT_SCANS] = {0};
    KeySym keysym;
    WORD scan;
    int keyc;

    if (!use_xkb || !layout) return NULL;
    for (keyc = min_keycode; keyc <= max_keycode; keyc++)
    {
        if ((scan = keyc2scan( keyc, 0 )) >= ARRAY_SIZE(letters)) continue;
        if ((keysym = group_keysym( display, keyc, group, 0 )) >= XK_a && keysym <= XK_z) letters[scan] = keysym - XK_a + 'A';
    }
    return wex_layout_keys( layout->xkb_layout, letters );
}

/* initialize the virtual keys of a group; layout_keys are those of Windows' layout if there is one like it, kbd_layout is the
 * index in main_key_tab, for the others */
static void init_keycode_mappings( Display *display, int group, const char *layout_keys, unsigned int kbd_layout )
{
    WORD *keyc2vkey = group_keyc2vkey[group];
    BOOL by_place = !group_has_latin_letters( display, group );
    KeySym keysym;
    XKeyEvent e2;
    WORD vkey;
    int keyc, i, keyn, syms;
    char ckey[4]={0,0,0,0};
    const char (*lkey)[MAIN_LEN][4];
    char vkey_used[256] = { 0 };
    BOOL altgr = FALSE;

    /* Ranges of OEM, function key, and character virtual key codes.
     * Don't include those handled specially in X11DRV_ToUnicodeEx and
     * X11DRV_MapVirtualKeyEx, like VK_NUMPAD0 - VK_DIVIDE. */
    static const struct {
        WORD first, last;
    } vkey_ranges[] = {
        { VK_OEM_1, VK_OEM_3 },
        { VK_OEM_4, VK_OEM_8 },
        { VK_OEM_AX, VK_ICO_00 },
        { 0xe6, 0xe6 },
        { 0xe9, 0xf5 },
        { VK_OEM_NEC_EQUAL, VK_OEM_NEC_EQUAL },
        { VK_F1, VK_F24 },
        { 0x30, 0x39 }, /* VK_0 - VK_9 */
        { 0x41, 0x5a }, /* VK_A - VK_Z */
        { 0, 0 }
    };
    int vkey_range;

    lkey = main_key_tab[kbd_layout].key;
    syms = (keysyms_per_keycode > 4) ? 4 : keysyms_per_keycode;

    /* Now build two conversion arrays :
     * keycode -> vkey + scancode + extended
     * vkey + extended -> keycode */

    e2.display = display;
    e2.state = set_event_group( 0, group );
    e2.type = KeyPress;

    memset(keyc2vkey, 0, sizeof(group_keyc2vkey[group]));
    for (keyc = min_keycode; keyc <= max_keycode; keyc++)
    {
        char buf[30];
        int have_chars;

        keysym = 0;
        e2.keycode = (KeyCode)keyc;
        have_chars = XLookupString(&e2, buf, sizeof(buf), &keysym, NULL);
        vkey = 0;
        if (keysym)  /* otherwise, keycode not used */
        {
            if ((keysym >> 8) == 0xFF)         /* non-character key */
            {
                vkey = nonchar_key_vkey[keysym & 0xff];
            } else if (keysym == XK_ISO_Level3_Shift && keyc2scan( keyc, 0 ) == 0x138) {
                vkey = VK_RMENU;
                altgr = TRUE;
            } else if ((keysym >> 8) == 0x1008FF) { /* XFree86 vendor keys */
                vkey = xfree86_vendor_key_vkey[keysym & 0xff];
                /* All vendor keys are extended with a scan code of 0 per testing on WinXP */
		vkey |= 0x100;
            } else if (keysym == 0x20) {                 /* Spacebar */
	        vkey = VK_SPACE;
            } else if (layout_keys && (vkey = wex_layout_vkey( layout_keys, keyc2scan( keyc, 0 ) ))) {
                /* found */
            } else if (by_place && (vkey = scan_to_qwerty_vkey( keyc2scan( keyc, 0 ) ))) {
                /* found */
	    } else if (have_chars) {
	      /* we seem to need to search the layout-dependent scancodes */
	      int maxlen=0,maxval=-1,ok;
	      for (i=0; i<syms; i++) {
		keysym = group_keysym( display, keyc, group, i );
		if ((keysym<0x8000) && (keysym!=' '))
                {
                    if (!XkbTranslateKeySym(display, &keysym, 0, &ckey[i], 1, NULL))
                    {
                        /* FIXME: query what keysym is used as Mode_switch, fill XKeyEvent
                         * with appropriate ShiftMask and Mode_switch, use XLookupString
                         * to get character in the local encoding.
                         */
                        ckey[i] = (keysym <= 0x7F) ? keysym : 0;
                    }
		} else {
		  ckey[i] = KEYBOARD_MapDeadKeysym(keysym);
		}
	      }
	      /* find key with longest match streak */
	      for (keyn=0; keyn<MAIN_LEN; keyn++) {
		for (ok=(*lkey)[keyn][i=0]; ok&&(i<4); i++)
		  if ((*lkey)[keyn][i] && (*lkey)[keyn][i]!=ckey[i]) ok=0;
		if (!ok) i--; /* we overshot */
		if (ok||(i>maxlen)) {
		  maxlen=i; maxval=keyn;
		}
		if (ok) break;
	      }
	      if (maxval>=0) {
		/* got it */
		const WORD (*lvkey)[MAIN_LEN] = main_key_tab[kbd_layout].vkey;
		vkey = (*lvkey)[maxval];
	      }
	    }
        }
        TRACE("keycode %u => vkey %04X\n", e2.keycode, vkey);
        keyc2vkey[e2.keycode] = vkey;
        if ((vkey & 0xff) && vkey_used[(vkey & 0xff)])
            WARN("vkey %04X is being used by more than one keycode\n", vkey);
        vkey_used[(vkey & 0xff)] = 1;
    } /* for */
    group_altgr[group] = altgr; /* once: another thread may send a key just now */

#define VKEY_IF_NOT_USED(vkey) (vkey_used[(vkey)] ? 0 : (vkey_used[(vkey)] = 1, (vkey)))
    for (keyc = min_keycode; keyc <= max_keycode; keyc++)
    {
        vkey = keyc2vkey[keyc] & 0xff;
        if (vkey)
            continue;

        e2.keycode = (KeyCode)keyc;
        keysym = lookup_group_keysym(&e2, group, 0);
        if (!keysym)
           continue;

        /* find a suitable layout-dependent VK code */
        /* (most Winelib apps ought to be able to work without layout tables!) */
        for (i = 0; (i < keysyms_per_keycode) && (!vkey); i++)
        {
            keysym = lookup_group_keysym(&e2, group, i);
            if ((keysym >= XK_0 && keysym <= XK_9)
                || (keysym >= XK_A && keysym <= XK_Z)) {
                vkey = VKEY_IF_NOT_USED(keysym);
            }
        }

        for (i = 0; (i < keysyms_per_keycode) && (!vkey); i++)
        {
            keysym = lookup_group_keysym(&e2, group, i);
            switch (keysym)
            {
            case ';':             vkey = VKEY_IF_NOT_USED(VK_OEM_1); break;
            case '/':             vkey = VKEY_IF_NOT_USED(VK_OEM_2); break;
            case '`':             vkey = VKEY_IF_NOT_USED(VK_OEM_3); break;
            case '[':             vkey = VKEY_IF_NOT_USED(VK_OEM_4); break;
            case '\\':            vkey = VKEY_IF_NOT_USED(VK_OEM_5); break;
            case ']':             vkey = VKEY_IF_NOT_USED(VK_OEM_6); break;
            case '\'':            vkey = VKEY_IF_NOT_USED(VK_OEM_7); break;
            case ',':             vkey = VKEY_IF_NOT_USED(VK_OEM_COMMA); break;
            case '.':             vkey = VKEY_IF_NOT_USED(VK_OEM_PERIOD); break;
            case '-':             vkey = VKEY_IF_NOT_USED(VK_OEM_MINUS); break;
            case '+':             vkey = VKEY_IF_NOT_USED(VK_OEM_PLUS); break;
            }
        }

        if (vkey)
        {
            TRACE("keycode %u => vkey %04X\n", e2.keycode, vkey);
            keyc2vkey[e2.keycode] = vkey;
        }
    } /* for */

    /* For any keycodes which still don't have a vkey, assign any spare
     * character, function key, or OEM virtual key code. */
    vkey_range = 0;
    vkey = vkey_ranges[vkey_range].first;
    for (keyc = min_keycode; keyc <= max_keycode; keyc++)
    {
        if (keyc2vkey[keyc] & 0xff)
            continue;

        e2.keycode = (KeyCode)keyc;
        keysym = lookup_group_keysym(&e2, group, 0);
        if (!keysym)
           continue;

        while (vkey && vkey_used[vkey])
        {
            if (vkey == vkey_ranges[vkey_range].last)
            {
                vkey_range++;
                vkey = vkey_ranges[vkey_range].first;
            }
            else
                vkey++;
        }

        if (!vkey)
        {
            WARN("No more vkeys available!\n");
            break;
        }

        if (TRACE_ON(keyboard))
        {
            TRACE("spare virtual key %04X assigned to keycode %u:\n",
                             vkey, e2.keycode);
            TRACE("(");
            for (i = 0; i < keysyms_per_keycode; i += 1)
            {
                const char *ksname;

                keysym = lookup_group_keysym(&e2, group, i);
                ksname = XKeysymToString(keysym);
                if (!ksname)
                    ksname = "NoSymbol";
                TRACE( "%lx (%s) ", keysym, ksname);
            }
            TRACE(")\n");
        }

        TRACE("keycode %u => vkey %04X\n", e2.keycode, vkey);
        keyc2vkey[e2.keycode] = vkey;
        vkey_used[vkey] = 1;
    } /* for */
#undef VKEY_IF_NOT_USED
}

static void find_xkb_layout_variant( Display *display, XModifierKeymap *mmp, int group, const char *name,
                                     const char **layout, const char **variant )
{
    unsigned int index;
#ifdef SONAME_LIBXKBREGISTRY
    struct rxkb_layout *iter;

    if (!rxkb_context) WARN( "libxkbregistry not available, falling back to fuzzy layout detection\n" );
    else if (!name) WARN( "Xkb layout name not found, falling back to fuzzy layout detection\n" );
    else
    {
        for (iter = p_rxkb_layout_first( rxkb_context ); iter; iter = p_rxkb_layout_next( iter ))
        {
            const char *desc = p_rxkb_layout_get_description( iter );

            if (desc && !strcmp( name, desc ))
            {
                *layout = p_rxkb_layout_get_name( iter );
                *variant = p_rxkb_layout_get_variant( iter );
                return;
            }
        }

        WARN( "Unknown Xkb layout name %s\n", debugstr_a(name) );
    }
#else
    WARN( "libxkbregistry support not compiled in, falling back to fuzzy layout detection\n" );
#endif

    index = detect_keyboard_layout( display, mmp, group );
    *layout = xkb_layout_from_langid( main_key_tab[index].lcid );
    if (strstr( main_key_tab[index].comment, "dvorak" )) *variant = "dvorak";
}

/* The HKLs of the groups, if there is more than one layout. The low word is the language of the layout (the user's, if it
 * only differs in the country), the high word the layout: its language or, as on Windows, 0xf000 and the layout id. A
 * variant that Windows does not have stands for the plain layout, unless that is there too. kbd_mutex must be held */
static void init_group_hkls( struct layout **layouts )
{
    HKL hkls[XkbNumKbdGroups] = {0};
    BOOL several = FALSE;
    LCID locale;
    int i, j;

    NtQueryDefaultLocale( TRUE, &locale );
    for (int variants = 0; variants < 2; variants++)
    {
        for (i = 0; i < nb_groups; i++)
        {
            struct layout *layout = layouts[i];
            LANGID lang = LOWORD(locale), layout_lang = LOWORD(locale);

            if (!layout || variants != (HIWORD(layout->klid) >= 0x20)) continue;
            if (PRIMARYLANGID(layout->lang) != LANG_NEUTRAL) layout_lang = layout->lang;
            if (PRIMARYLANGID(layout_lang) != PRIMARYLANGID(lang)) lang = layout_lang;
            if (layout->layout_id && !variants) hkls[i] = ULongToHandle( MAKELONG( lang, 0xf000 | layout->layout_id ) );
            else hkls[i] = ULongToHandle( MAKELONG( lang, layout_lang ) );

            for (j = 0; j < nb_groups; j++)
            {
                if (j == i || hkls[j] != hkls[i] || layouts[j] == layout) continue;
                hkls[i] = ULongToHandle( MAKELONG( lang, 0xf000 | (layout->layout_id ? layout->layout_id : 0xff0 + i) ) );
                break;
            }
        }
    }
    for (i = 1; i < nb_groups; i++) if (hkls[i] && hkls[i] != hkls[0]) several = TRUE;
    for (i = 0; i < XkbNumKbdGroups; i++)
    {
        group_hkl[i] = several ? hkls[i] : 0;
        if (group_hkl[i]) TRACE( "group %u is layout %p\n", i, group_hkl[i] );
    }
}

/* initialize or update keyboard layouts */
void init_keyboard_layouts( Display *display )
{
    struct layout *layouts[XkbNumKbdGroups] = { NULL };
    char *names[4] = { NULL };
    unsigned int xkb_group;
    XkbStateRec xkb_state;
    XModifierKeymap *mmp;
    XkbDescRec *xkb_desc;
    struct layout *entry;
    LANGID xkb_lang = 0;
    Status status;
    KeyCode *kcp;
    int count;

    pthread_mutex_lock( &kbd_mutex );
    XDisplayKeycodes( display, &min_keycode, &max_keycode );
    XFree( XGetKeyboardMapping( display, min_keycode, max_keycode + 1 - min_keycode, &keysyms_per_keycode ) );

    mmp = XGetModifierMapping( display );
    kcp = mmp->modifiermap;
    for (int i = 0; i < 8; i += 1) /* There are 8 modifier keys */
    {
        for (int j = 0; j < mmp->max_keypermod; j += 1, kcp += 1)
        {
            for (int k = 0; *kcp && k < keysyms_per_keycode; k += 1)
            {
                if (XkbKeycodeToKeysym( display, *kcp, 0, k ) == XK_Num_Lock)
                {
                    NumLockMask = 1 << i;
                    TRACE_(key)( "NumLockMask is %x\n", NumLockMask );
                }
                else if (XkbKeycodeToKeysym( display, *kcp, 0, k ) == XK_Scroll_Lock)
                {
                    ScrollLockMask = 1 << i;
                    TRACE_(key)( "ScrollLockMask is %x\n", ScrollLockMask );
                }
            }
        }
    }

    /* Flag any previously created Xkb layout as invalid */
    LIST_FOR_EACH_ENTRY( entry, &xkb_layouts, struct layout, entry )
        entry->xkb_group = -1;

    if (!use_xkb) init_default_keyc2scan( display );

    status = XkbGetState( display, XkbUseCoreKbd, &xkb_state );
    xkb_group = status ? 0 : xkb_state.group;
    TRACE( "current group %u (status %#x)\n", xkb_group, status );

    if ((xkb_desc = XkbGetMap( display, XkbAllClientInfoMask, XkbUseCoreKbd )))
    {
        XkbGetNames( display, XkbGroupNamesMask, xkb_desc );
        for (count = 0; count < ARRAY_SIZE(xkb_desc->names->groups); count++)
            if (!xkb_desc->names->groups[count]) break;

        if (!XGetAtomNames( display, xkb_desc->names->groups, count, names )) count = 0;
        TRACE( "Found %u group names\n", count );
        XkbFreeKeyboard( xkb_desc, 0, True );
    }
    else count = status ? 1 : 4;
    nb_groups = use_xkb && xkb_desc && count > 1 ? min( count, XkbNumKbdGroups ) : 1;
    active_group = nb_groups > 1 ? xkb_group % nb_groups : 0;

    for (int i = 0; i < count; i++)
    {
        const char *layout, *variant = NULL;
        char buffer[1024];
        DWORD klid;
        LANGID lang;

        find_xkb_layout_variant( display, mmp, i, names[i], &layout, &variant );
        lang = langid_from_xkb_layout( layout );
        klid = klid_from_xkb_layout( layout, variant );
        if (i == xkb_group) xkb_lang = lang;

        TRACE( "Found group %u with name %s -> layout %s:%s, lang %04x, klid %08x\n", i, debugstr_a(names[i]),
               debugstr_a(layout), debugstr_a(variant), lang, klid );

        snprintf( buffer, ARRAY_SIZE(buffer), "%s:%s", layout, variant );
        layouts[i] = create_layout_from_xkb( i, buffer, lang, klid );

        if (names[i]) XFree( names[i] );
    }

    for (int i = 0; i < nb_groups; i++)
    {
        int group = nb_groups > 1 ? i : xkb_group;
        unsigned int kbd_layout = detect_keyboard_layout( display, mmp, group );
        const char *layout_keys;

        if (group == xkb_group && xkb_lang && xkb_lang != main_key_tab[kbd_layout].lcid)
            WARN( "Xkb langid %04x differs from detected langid %04x\n",
                  xkb_lang, main_key_tab[kbd_layout].lcid );
        layout_keys = get_group_layout_keys( display, group, group < ARRAY_SIZE(layouts) ? layouts[group] : NULL );
        TRACE( "group %d %s Windows' virtual keys\n", group, layout_keys ? "has" : "does not have" );
        init_keycode_mappings( display, i, layout_keys, kbd_layout );

        for (int key = 0; group_altgr[i] && key < 8 * mmp->max_keypermod; key++)
        {
            KeyCode keycode = mmp->modifiermap[key];
            if (keycode && group_keysym( display, keycode, group, 0 ) == XK_ISO_Level3_Shift) altgr_modifier = 1 << (key / mmp->max_keypermod);
        }
    }
    XFreeModifiermap( mmp );
    init_group_hkls( layouts );

    pthread_mutex_unlock( &kbd_mutex );
}


/* makes a layout the one of the session, for the programs of X too */
static void lock_keyboard_group( Display *display, int group )
{
    TRACE( "group %d\n", group );

    XkbLockGroup( display, XkbUseCoreKbd, group );
    XSync( display, False );  /* threads ask for it through other connections */
    pthread_mutex_lock( &kbd_mutex );
    if (group < nb_groups) active_group = group;
    pthread_mutex_unlock( &kbd_mutex );
}

/* the layout that the X server has active, 0 if it has only one */
static HKL get_active_layout( Display *display )
{
    XkbStateRec state;
    HKL layout = 0;

    if (nb_groups == 1 || XkbGetState( display, XkbUseCoreKbd, &state )) return 0;
    pthread_mutex_lock( &kbd_mutex );
    if (nb_groups > 1) layout = group_hkl[active_group = state.group % nb_groups];
    pthread_mutex_unlock( &kbd_mutex );
    return layout;
}

/* the thread has the window in front, or the focus with it */
static BOOL is_thread_in_front(void)
{
    HWND focus, foreground = NtUserGetForegroundWindow();

    if (!foreground) return FALSE;
    if (NtUserGetWindowThread( foreground, NULL ) == GetCurrentThreadId()) return TRUE;
    return get_active_window() == foreground && (focus = get_focus()) &&
           NtUserGetWindowThread( focus, NULL ) == GetCurrentThreadId();
}

/***********************************************************************
 *           x11drv_update_keyboard_layout
 *
 * The program in front has the layout of the session. Called when a thread comes to the front and when the layout changes,
 * which is mostly the X server's doing (its keys, a panel); others hear of it when they come to the front. win32u sends
 * WM_INPUTLANGCHANGE if there is a window with the focus. It is not a posted message, which would wait for a program that
 * only asks for keys.
 */
void x11drv_update_keyboard_layout(void)
{
    struct x11drv_thread_data *data = x11drv_thread_data();
    HKL layout, current, wanted;
    LCID locale;
    int group;

    if (!data || !is_thread_in_front()) return;
    current = NtUserGetKeyboardLayout( 0 );

    if ((wanted = data->wanted_layout))
    {
        if (!is_current_process_focused()) return;
        data->wanted_layout = 0;
        pthread_mutex_lock( &kbd_mutex );
        group = find_hkl_group( wanted );
        pthread_mutex_unlock( &kbd_mutex );
        if (group != -1 && wanted == current)
        {
            lock_keyboard_group( data->display, group );
            return;
        }
    }

    if (!(layout = get_active_layout( data->display )))
    {
        /* a single layout has the user's language; the thread can still have one of several */
        if (NtQueryDefaultLocale( TRUE, &locale ) || LOWORD(current) == LOWORD(locale)) return;
        layout = ULongToHandle( MAKELONG( locale, locale ) );
    }
    if (layout == current) return;
    /* the input method has put its own on top of this one */
    if ((HIWORD(current) & 0xf000) == 0xe000 && LOWORD(current) == LOWORD(layout)) return;

    data->adopting_layout = TRUE;
    NtUserActivateKeyboardLayout( layout, 0 );
    data->adopting_layout = FALSE;
}

/* One Explorer desktop per X server owns the _WINE_KEYBOARD_AIDS selection and
 * saves the server's prior controls in the _WINE_KEYBOARD_AIDS_SAVED root
 * property. Other desktops stay passive (even if the owner later exits). */
static struct
{
    Display *display;
    Window owner_win;
    Atom selection;
    Atom saved_prop;
    XkbControlsRec saved;
    HWND desktop;
    BOOL refused;
    BOOL was_owner;
    KeyCode scroll_feedback;
} accessx;

#define ACCESSX_SAVED_VERSION 1
#define ACCESSX_SAVED_COUNT 16

#define ACCESSX_SWITCHES (XkbStickyKeysMask | XkbSlowKeysMask | XkbBounceKeysMask | \
                          XkbMouseKeysMask | XkbMouseKeysAccelMask | XkbAccessXKeysMask)
#define ACCESSX_OPTIONS (XkbAX_LatchToLockMask | XkbAX_TwoKeysMask | XkbAX_StickyKeysFBMask | \
                         XkbAX_FeatureFBMask | XkbAX_SlowWarnFBMask | XkbAX_IndicatorFBMask | \
                         XkbAX_SKPressFBMask | XkbAX_SKAcceptFBMask | XkbAX_SKRejectFBMask | XkbAX_BKRejectFBMask)

static int accessx_error( Display *display, XErrorEvent *event, void *arg )
{
    return event->error_code;
}

static BOOL accessx_get_controls( Display *display, XkbControlsRec *controls )
{
    XkbDescRec desc = { .device_spec = XkbUseCoreKbd, .ctrls = controls };
    int status;

    X11DRV_expect_error( display, accessx_error, NULL );
    status = XkbGetControls( display, XkbAllControlsMask, &desc );
    return !X11DRV_check_error() && status == Success;
}

static BOOL accessx_set_controls( Display *display, const XkbControlsRec *old, XkbControlsRec *ctrls )
{
    XkbDescRec desc = { .device_spec = XkbUseCoreKbd, .ctrls = ctrls };
    unsigned int mask = 0, changed = old->enabled_ctrls ^ ctrls->enabled_ctrls;
    BOOL sent = TRUE;

    if (old->ax_options != ctrls->ax_options) mask |= XkbStickyKeysMask | XkbAccessXFeedbackMask;
    if (old->axt_ctrls_mask != ctrls->axt_ctrls_mask || old->axt_opts_mask != ctrls->axt_opts_mask ||
        old->axt_ctrls_values != ctrls->axt_ctrls_values || old->axt_opts_values != ctrls->axt_opts_values)
        mask |= XkbAccessXTimeoutMask;
    if (old->repeat_delay != ctrls->repeat_delay || old->repeat_interval != ctrls->repeat_interval)
        mask |= XkbRepeatKeysMask;
    if (old->slow_keys_delay != ctrls->slow_keys_delay) mask |= XkbSlowKeysMask;
    if (old->debounce_delay != ctrls->debounce_delay) mask |= XkbBounceKeysMask;
    if (old->mk_delay != ctrls->mk_delay || old->mk_interval != ctrls->mk_interval ||
        old->mk_time_to_max != ctrls->mk_time_to_max || old->mk_max_speed != ctrls->mk_max_speed ||
        old->mk_curve != ctrls->mk_curve)
        mask |= XkbMouseKeysAccelMask;
    if (!changed && !mask) return TRUE;

    X11DRV_expect_error( display, accessx_error, NULL );
    if (mask) sent = XkbSetControls( display, mask, &desc );
    if (sent && changed) sent = XkbChangeEnabledControls( display, XkbUseCoreKbd, changed, ctrls->enabled_ctrls & changed );
    XSync( display, False );
    return !X11DRV_check_error() && sent;
}

static void accessx_scroll_feedback( Display *display, BOOL enable )
{
    XkbIndicatorMapRec indicator;
    KeyCode key = 0;

    /* The default XKB map has Caps and Num indicators, but no Scroll Lock
     * action. In that case listen for its key rather than changing the map. */
    if (enable &&
        (!XkbGetNamedIndicator( display, XInternAtom( display, "Scroll Lock", True ), NULL, NULL, &indicator, NULL ) ||
         !(indicator.mods.mask & XkbKeysymToModifiers( display, XK_Scroll_Lock ))))
        key = XKeysymToKeycode( display, XK_Scroll_Lock );
    TRACE( "Toggle Keys enabled %d; Scroll Lock fallback key %u\n", enable, key );
    if (!!key != !!accessx.scroll_feedback) x11drv_select_accessx_raw_key( !!key );
    accessx.scroll_feedback = key;
}

BOOL x11drv_accessx_raw_key( Display *display, unsigned int keycode )
{
    if (display != accessx.display || keycode != accessx.scroll_feedback) return FALSE;
    TRACE( "Scroll Lock without a mapped indicator\n" );
    XkbBell( display, None, 0, None );
    XFlush( display );
    return TRUE;
}

static void accessx_refresh( BOOL restore )
{
    static const unsigned int switches = ACCESSX_SWITCHES | XkbRepeatKeysMask | XkbAccessXFeedbackMask;
    const XkbControlsRec *saved = &accessx.saved;
    STICKYKEYS sticky = { sizeof(sticky) };
    FILTERKEYS filter = { sizeof(filter) };
    TOGGLEKEYS toggle = { sizeof(toggle) };
    MOUSEKEYS mouse = { sizeof(mouse) };
    XkbControlsRec old, ctrls;
    unsigned int enable, options;
    Display *display = accessx.display;

    if (!display || (accessx.refused && !restore)) return;
    if (!accessx_get_controls( display, &old )) goto refused;
    ctrls = old;
    enable = saved->enabled_ctrls & switches;
    options = saved->ax_options & ACCESSX_OPTIONS;
    ctrls.repeat_delay = saved->repeat_delay;
    ctrls.repeat_interval = saved->repeat_interval;
    ctrls.slow_keys_delay = saved->slow_keys_delay;
    ctrls.debounce_delay = saved->debounce_delay;
    ctrls.mk_delay = saved->mk_delay;
    ctrls.mk_interval = saved->mk_interval;
    ctrls.mk_time_to_max = saved->mk_time_to_max;
    ctrls.mk_max_speed = saved->mk_max_speed;
    ctrls.mk_curve = saved->mk_curve;
    ctrls.axt_ctrls_mask = (old.axt_ctrls_mask & ~switches) | (saved->axt_ctrls_mask & switches);
    ctrls.axt_ctrls_values = (old.axt_ctrls_values & ~switches) | (saved->axt_ctrls_values & switches);
    ctrls.axt_opts_mask = (old.axt_opts_mask & ~ACCESSX_OPTIONS) | (saved->axt_opts_mask & ACCESSX_OPTIONS);
    ctrls.axt_opts_values = (old.axt_opts_values & ~ACCESSX_OPTIONS) | (saved->axt_opts_values & ACCESSX_OPTIONS);

    if (!restore)
    {
        if (!NtUserSystemParametersInfo( SPI_GETSTICKYKEYS, 0, &sticky, 0 ) ||
            !NtUserSystemParametersInfo( SPI_GETFILTERKEYS, 0, &filter, 0 ) ||
            !NtUserSystemParametersInfo( SPI_GETTOGGLEKEYS, 0, &toggle, 0 ) ||
            !NtUserSystemParametersInfo( SPI_GETMOUSEKEYS, 0, &mouse, 0 )) return;

        enable &= ~ACCESSX_SWITCHES;
        options = 0;
        if (sticky.dwFlags & SKF_STICKYKEYSON) enable |= XkbStickyKeysMask;
        if (sticky.dwFlags & SKF_TRISTATE) options |= XkbAX_LatchToLockMask;
        if (sticky.dwFlags & SKF_TWOKEYSOFF) options |= XkbAX_TwoKeysMask;
        if (sticky.dwFlags & SKF_AUDIBLEFEEDBACK) options |= XkbAX_StickyKeysFBMask;
        if ((sticky.dwFlags & SKF_HOTKEYACTIVE) || (filter.dwFlags & FKF_HOTKEYACTIVE))
            enable |= XkbAccessXKeysMask;
        if ((sticky.dwFlags & SKF_HOTKEYSOUND) || (filter.dwFlags & FKF_HOTKEYSOUND))
            options |= XkbAX_FeatureFBMask;
        if (filter.dwFlags & FKF_FILTERKEYSON)
        {
            if (filter.iBounceMSec)
            {
                ctrls.debounce_delay = min( filter.iBounceMSec, USHRT_MAX );
                enable |= XkbBounceKeysMask;
            }
            else if (filter.iWaitMSec)
            {
                ctrls.slow_keys_delay = min( filter.iWaitMSec, USHRT_MAX );
                enable |= XkbSlowKeysMask;
            }
            if (filter.iDelayMSec && filter.iRepeatMSec)
            {
                ctrls.repeat_delay = min( filter.iDelayMSec, USHRT_MAX );
                ctrls.repeat_interval = min( filter.iRepeatMSec, USHRT_MAX );
                enable |= XkbRepeatKeysMask;
            }
            else enable &= ~XkbRepeatKeysMask;

            if (filter.dwFlags & FKF_CLICKON)
                options |= XkbAX_SKPressFBMask | XkbAX_SKAcceptFBMask | XkbAX_SKRejectFBMask | XkbAX_BKRejectFBMask;
        }
        if (mouse.dwFlags & MKF_MOUSEKEYSON)
        {
            /* XKB specifies pixels and steps per interval, not pixels/sec and ms. */
            ctrls.mk_max_speed = max( 1, min( mouse.iMaxSpeed, 1638375 ) / 25 );
            ctrls.mk_interval = 40;
            ctrls.mk_delay = 40;
            ctrls.mk_time_to_max = max( 1, min( mouse.iTimeToMaxSpeed, 2621400 ) / ctrls.mk_interval );
            ctrls.mk_curve = 0;
            enable |= XkbMouseKeysMask | XkbMouseKeysAccelMask;
        }
        if (toggle.dwFlags & TKF_TOGGLEKEYSON) options |= XkbAX_IndicatorFBMask;
        if (options) enable |= XkbAccessXFeedbackMask;

        /* The X server's idle timer must not turn off Wine's enabled aids. */
        ctrls.axt_ctrls_mask &= ~switches;
        ctrls.axt_ctrls_values &= ~switches;
        ctrls.axt_opts_mask &= ~ACCESSX_OPTIONS;
        ctrls.axt_opts_values &= ~ACCESSX_OPTIONS;
    }
    ctrls.enabled_ctrls = (old.enabled_ctrls & ~switches) | enable;
    ctrls.ax_options = (old.ax_options & ~ACCESSX_OPTIONS) | options;
    if (accessx_set_controls( display, &old, &ctrls ))
    {
        accessx_scroll_feedback( display, !restore && (toggle.dwFlags & TKF_TOGGLEKEYSON) );
        return;
    }

refused:
    accessx_scroll_feedback( display, FALSE );
    WARN( "X server refused keyboard accessibility controls; Wine settings are unchanged\n" );
    accessx.refused = TRUE;
}

static BOOL accessx_read_saved_prop( Display *display, Window root, Atom prop, XkbControlsRec *saved )
{
    Atom actual_type = None;
    int actual_format = 0;
    unsigned long nitems = 0, bytes_after = 0;
    unsigned char *raw = NULL;
    const unsigned long *data;
    unsigned int i;
    BOOL valid = FALSE;

    if (XGetWindowProperty( display, root, prop, 0, ACCESSX_SAVED_COUNT, False, XA_CARDINAL,
                            &actual_type, &actual_format, &nitems, &bytes_after, &raw ) != Success || !raw)
        return FALSE;

    data = (const unsigned long *)raw;
    if (actual_type == XA_CARDINAL && actual_format == 32 &&
        nitems == ACCESSX_SAVED_COUNT && bytes_after == 0 &&
        data[0] == ACCESSX_SAVED_VERSION &&
        data[2] <= USHRT_MAX && data[14] <= USHRT_MAX && data[15] <= USHRT_MAX)
    {
        valid = TRUE;
        for (i = 3; i <= 11; i++)
            if (data[i] > USHRT_MAX) valid = FALSE;
    }
    if (valid)
    {
        memset( saved, 0, sizeof(*saved) );
        saved->enabled_ctrls = data[1];
        saved->ax_options = data[2];
        saved->repeat_delay = data[3];
        saved->repeat_interval = data[4];
        saved->slow_keys_delay = data[5];
        saved->debounce_delay = data[6];
        saved->mk_delay = data[7];
        saved->mk_interval = data[8];
        saved->mk_time_to_max = data[9];
        saved->mk_max_speed = data[10];
        saved->mk_curve = (short)(data[11] & 0xffff);
        saved->axt_ctrls_mask = data[12];
        saved->axt_ctrls_values = data[13];
        saved->axt_opts_mask = data[14];
        saved->axt_opts_values = data[15];
    }
    XFree( raw );
    return valid;
}

static void accessx_write_saved_prop( Display *display, Window root, Atom prop, const XkbControlsRec *saved )
{
    unsigned long data[ACCESSX_SAVED_COUNT] =
    {
        ACCESSX_SAVED_VERSION,
        saved->enabled_ctrls,
        saved->ax_options,
        saved->repeat_delay,
        saved->repeat_interval,
        saved->slow_keys_delay,
        saved->debounce_delay,
        saved->mk_delay,
        saved->mk_interval,
        saved->mk_time_to_max,
        saved->mk_max_speed,
        (unsigned long)(unsigned short)saved->mk_curve,
        saved->axt_ctrls_mask,
        saved->axt_ctrls_values,
        saved->axt_opts_mask,
        saved->axt_opts_values,
    };

    XChangeProperty( display, root, prop, XA_CARDINAL, 32, PropModeReplace,
                     (unsigned char *)data, ACCESSX_SAVED_COUNT );
}

BOOL x11drv_accessx_selection_clear( const XSelectionClearEvent *event )
{
    BOOL was_owner;

    if (!accessx.display || event->window != accessx.owner_win || event->selection != accessx.selection)
        return FALSE;

    WARN( "lost %s selection; stopping keyboard aid control\n", "_WINE_KEYBOARD_AIDS" );
    was_owner = accessx.was_owner;
    accessx_scroll_feedback( accessx.display, FALSE );
    X11DRV_expect_error( accessx.display, accessx_error, NULL );
    XDestroyWindow( accessx.display, accessx.owner_win );
    XSync( accessx.display, False );
    X11DRV_check_error();
    memset( &accessx, 0, sizeof(accessx) );
    accessx.was_owner = was_owner;
    return TRUE;
}

static BOOL accessx_on_winlogon(void)
{
    static const WCHAR winlogonW[] = { 'W','i','n','l','o','g','o','n',0 };
    WCHAR name[64];
    HDESK desktop;
    DWORD needed;

    if (!(desktop = NtUserGetThreadDesktop( GetCurrentThreadId() ))) return FALSE;
    if (!NtUserGetObjectInformation( desktop, UOI_NAME, name, sizeof(name), &needed )) return FALSE;
    return !wcsicmp( name, winlogonW );
}

static void accessx_start( HWND hwnd )
{
    Display *display;
    Window root, owner_win;
    Atom selection, saved_prop;
    XkbControlsRec initial;

    if (!xkb_event_base || accessx.display || accessx_on_winlogon()) return;
    display = x11drv_init_thread_data()->display;
    root = DefaultRootWindow( display );
    selection = XInternAtom( display, "_WINE_KEYBOARD_AIDS", False );
    saved_prop = XInternAtom( display, "_WINE_KEYBOARD_AIDS_SAVED", False );
    /* If another desktop already owns the selection, stay passive; a shell or
     * former-owner desktop retries on REFRESH if the owner goes away. */
    if (XGetSelectionOwner( display, selection ) != None)
    {
        TRACE( "keyboard aids already owned on this X server; staying passive\n" );
        return;
    }
    if (!accessx_get_controls( display, &initial ))
    {
        WARN( "XKB controls not available on the desktop connection\n" );
        return;
    }
    owner_win = XCreateWindow( display, root, -1, -1, 1, 1, 0, 0, InputOnly, CopyFromParent, 0, NULL );
    XGrabServer( display );
    if (XGetSelectionOwner( display, selection ) != None)
    {
        XUngrabServer( display );
        XDestroyWindow( display, owner_win );
        XFlush( display );
        TRACE( "lost keyboard aids ownership race; staying passive\n" );
        return;
    }
    XSetSelectionOwner( display, selection, owner_win, CurrentTime );
    if (XGetSelectionOwner( display, selection ) != owner_win)
    {
        XUngrabServer( display );
        XDestroyWindow( display, owner_win );
        XFlush( display );
        TRACE( "could not acquire keyboard aids selection; staying passive\n" );
        return;
    }
    if (!accessx_read_saved_prop( display, root, saved_prop, &accessx.saved ))
    {
        accessx.saved = initial;
        accessx_write_saved_prop( display, root, saved_prop, &accessx.saved );
    }
    XUngrabServer( display );
    XFlush( display );
    accessx.display = display;
    accessx.owner_win = owner_win;
    accessx.selection = selection;
    accessx.saved_prop = saved_prop;
    accessx.desktop = hwnd;
    accessx.refused = FALSE;
    accessx.was_owner = TRUE;
    accessx_refresh( FALSE );
}

void x11drv_keyboard_aids( HWND hwnd, enum wine_keyboard_aids_op op )
{
    Display *display;
    Window root;

    switch (op)
    {
    case WINE_KEYBOARD_AIDS_START:
        accessx_start( hwnd );
        break;
    case WINE_KEYBOARD_AIDS_REFRESH:
        if (accessx.desktop == hwnd) accessx_refresh( FALSE );
        else if (!accessx.display && !accessx_on_winlogon() &&
                 (accessx.was_owner || (hwnd && hwnd == NtUserGetShellWindow())))
            accessx_start( hwnd );
        break;
    case WINE_KEYBOARD_AIDS_STOP:
        if (accessx.desktop != hwnd) break;
        display = accessx.display;
        root = DefaultRootWindow( display );
        accessx_refresh( TRUE );
        X11DRV_expect_error( display, accessx_error, NULL );
        XDeleteProperty( display, root, accessx.saved_prop );
        if (XGetSelectionOwner( display, accessx.selection ) == accessx.owner_win)
            XSetSelectionOwner( display, accessx.selection, None, CurrentTime );
        XDestroyWindow( display, accessx.owner_win );
        XSync( display, False );
        X11DRV_check_error();
        memset( &accessx, 0, sizeof(accessx) );
        break;
    }
}

static void accessx_broadcast_change( UINT action )
{
    static const WCHAR emptyW[1];
    send_notify_message( HWND_BROADCAST, WM_SETTINGCHANGE, action, (LPARAM)emptyW );
}

static void accessx_controls_notify( const XkbControlsNotifyEvent *event )
{
    const UINT save = SPIF_UPDATEINIFILE;
    STICKYKEYS sticky = { sizeof(sticky) };
    FILTERKEYS filter = { sizeof(filter) };
    MOUSEKEYS mouse = { sizeof(mouse) };
    unsigned int changed = event->enabled_ctrl_changes, enabled = event->enabled_ctrls;
    BOOL on;

    /* Ignore requests from X clients (including our own) and idle timeouts.
     * These notifications are for server-side keyboard actions. */
    if (event->display != accessx.display || accessx.refused || !event->keycode || event->req_major) return;
    if ((changed & XkbStickyKeysMask) && NtUserSystemParametersInfo( SPI_GETSTICKYKEYS, 0, &sticky, 0 ))
    {
        on = !!(enabled & XkbStickyKeysMask);
        if (on != !!(sticky.dwFlags & SKF_STICKYKEYSON))
        {
            if (!on || (sticky.dwFlags & SKF_HOTKEYACTIVE))
            {
                sticky.dwFlags ^= SKF_STICKYKEYSON;
                if (NtUserSystemParametersInfo( SPI_SETSTICKYKEYS, 0, &sticky, save ))
                {
                    accessx_broadcast_change( SPI_SETSTICKYKEYS );
                    if (on && (sticky.dwFlags & SKF_CONFIRMHOTKEY))
                        NtUserPostMessage( accessx.desktop, WM_WINE_CONFIRM_KEYBOARD_AID, SPI_SETSTICKYKEYS, 0 );
                }
            }
            else accessx_refresh( FALSE );
        }
    }
    if ((changed & (XkbSlowKeysMask | XkbBounceKeysMask)) && NtUserSystemParametersInfo( SPI_GETFILTERKEYS, 0, &filter, 0 ))
    {
        on = !!(enabled & (XkbSlowKeysMask | XkbBounceKeysMask));
        if ((changed & XkbSlowKeysMask) && event->keycode != XKeysymToKeycode( event->display, XK_Shift_R ))
            accessx_refresh( FALSE );
        else if (on != !!(filter.dwFlags & FKF_FILTERKEYSON) && (filter.dwFlags & FKF_HOTKEYACTIVE))
        {
            filter.dwFlags ^= FKF_FILTERKEYSON;
            if (NtUserSystemParametersInfo( SPI_SETFILTERKEYS, 0, &filter, save ))
            {
                accessx_broadcast_change( SPI_SETFILTERKEYS );
                if (on && (filter.dwFlags & FKF_CONFIRMHOTKEY))
                    NtUserPostMessage( accessx.desktop, WM_WINE_CONFIRM_KEYBOARD_AID, SPI_SETFILTERKEYS, 0 );
            }
        }
        else accessx_refresh( FALSE );
    }
    if ((changed & XkbMouseKeysMask) && NtUserSystemParametersInfo( SPI_GETMOUSEKEYS, 0, &mouse, 0 ))
    {
        on = !!(enabled & XkbMouseKeysMask);
        if (on != !!(mouse.dwFlags & MKF_MOUSEKEYSON) && (mouse.dwFlags & MKF_HOTKEYACTIVE))
        {
            mouse.dwFlags ^= MKF_MOUSEKEYSON;
            if (NtUserSystemParametersInfo( SPI_SETMOUSEKEYS, 0, &mouse, save ))
            {
                accessx_broadcast_change( SPI_SETMOUSEKEYS );
                if (on && (mouse.dwFlags & MKF_CONFIRMHOTKEY))
                    NtUserPostMessage( accessx.desktop, WM_WINE_CONFIRM_KEYBOARD_AID, SPI_SETMOUSEKEYS, 0 );
            }
        }
        else accessx_refresh( FALSE );
    }
}

static void sticky_select_xkb_state( Display *display, BOOL sticky_keys )
{
    unsigned long all = XkbGroupStateMask | STICKY_XKB_MOD_MASK;
    unsigned long on = XkbGroupStateMask | (sticky_keys ? STICKY_XKB_MOD_MASK : 0);

    XkbSelectEventDetails( display, XkbUseCoreKbd, XkbStateNotify, all, on );
}

static BOOL X11DRV_XkbEvent( HWND hwnd, XEvent *xev )
{
    XkbEvent *event = (XkbEvent *)xev;
    struct x11drv_thread_data *thread = x11drv_thread_data();

    if (event->any.xkb_type == XkbControlsNotify)
    {
        BOOL sticky = !!(event->ctrls.enabled_ctrls & XkbStickyKeysMask);
        if (thread && sticky != thread->sticky_keys)
        {
            thread->sticky_keys = sticky;
            sticky_select_xkb_state( event->any.display, sticky );
            if (!sticky && thread->held_mods_count)
                x11drv_sticky_release_all( hwnd ? hwnd : thread->last_focus );
        }
        accessx_controls_notify( &event->ctrls );
        return TRUE;
    }
    if (event->any.xkb_type != XkbStateNotify) return FALSE;
    if ((event->state.changed & STICKY_XKB_MOD_MASK) &&
        thread && thread->held_mods_count && !thread->non_mod_down &&
        !(event->state.ptr_buttons & STICKY_MOUSE_BTN_MASK))
        sticky_release_inactive( thread, hwnd ? hwnd : thread->last_focus,
                                 event->any.display, FALSE, NtGetTickCount() );
    if (event->state.changed & XkbGroupStateMask)
    {
        TRACE( "group %d\n", event->state.group );
        x11drv_update_keyboard_layout();
    }
    return TRUE;
}

/***********************************************************************
 *           x11drv_init_thread_keyboard
 */
void x11drv_init_thread_keyboard( struct x11drv_thread_data *thread )
{
    Display *display = thread->display;
    XkbControlsRec ctrls;

    if (!xkb_event_base) return;
    XkbSelectEventDetails( display, XkbUseCoreKbd, XkbControlsNotify, XkbAllControlsMask, XkbControlsEnabledMask );
    if (accessx_get_controls( display, &ctrls )) thread->sticky_keys = !!(ctrls.enabled_ctrls & XkbStickyKeysMask);
    sticky_select_xkb_state( display, thread->sticky_keys );
}

/***********************************************************************
 *		GetKeyboardLayout (X11DRV.@)
 */
HKL X11DRV_GetKeyboardLayout(void)
{
    return get_active_layout( gdi_display );
}

/***********************************************************************
 *		GetKeyboardLayoutList (X11DRV.@)
 */
UINT X11DRV_GetKeyboardLayoutList( INT size, HKL *layouts )
{
    UINT count = 0;
    int i, j;

    pthread_mutex_lock( &kbd_mutex );
    for (i = 0; i < nb_groups; i++)
    {
        for (j = 0; j < i; j++) if (group_hkl[j] == group_hkl[i]) break;
        if (j < i || !group_hkl[i]) continue;
        if (size && layouts && count < size) layouts[count] = group_hkl[i];
        count++;
    }
    pthread_mutex_unlock( &kbd_mutex );

    if (!count) return ~0u;  /* a single layout: the registry has the list */
    return size && layouts ? min( count, size ) : count;
}

/***********************************************************************
 *		ActivateKeyboardLayout (X11DRV.@)
 */
BOOL X11DRV_ActivateKeyboardLayout(HKL hkl, UINT flags)
{
    struct x11drv_thread_data *data = x11drv_thread_data();
    HWND foreground;
    DWORD pid = 0;
    int group;

    if (data && data->adopting_layout)
    {
        data->adopting_layout = FALSE;
        return TRUE;
    }

    pthread_mutex_lock( &kbd_mutex );
    group = find_hkl_group( hkl );
    pthread_mutex_unlock( &kbd_mutex );

    if (group != -1)
    {
        data = x11drv_init_thread_data();
        data->wanted_layout = 0;

        /* as on Windows, only a program in front changes the layout of the session, others that of their thread */
        if ((foreground = NtUserGetForegroundWindow())) NtUserGetWindowThread( foreground, &pid );
        if (pid != GetCurrentProcessId()) return TRUE;
        /* In front among the windows it knows; another user's program can have the keyboard. A window that is being activated
         * gets the X focus after its messages: x11drv_update_keyboard_layout does the rest then. */
        if (is_current_process_focused()) lock_keyboard_group( data->display, group );
        else data->wanted_layout = hkl;
        return TRUE;
    }

    WARN("%p, %04x: semi-stub!\n", hkl, flags);

    if (flags & KLF_SETFORPROCESS)
    {
        RtlSetLastWin32Error( ERROR_CALL_NOT_IMPLEMENTED );
        FIXME("KLF_SETFORPROCESS not supported\n");
        return FALSE;
    }

    return TRUE;
}

/***********************************************************************
 *           X11DRV_ResetKeyboardGroup
 *
 * Lock XKB group 0 (the first layout). Used only through the private
 * X11DRV_RESET_KBD_GROUP ExtEscape code (e.g. by the logon screens).
 */
BOOL X11DRV_ResetKeyboardGroup(void)
{
    BOOL ret;

    if (!use_xkb || !gdi_display) return FALSE;
    XLockDisplay( gdi_display );
    ret = XkbLockGroup( gdi_display, XkbUseCoreKbd, 0 );
    if (ret) XFlush( gdi_display );
    XUnlockDisplay( gdi_display );
    return ret;
}

/***********************************************************************
 *           X11DRV_GetKeyboardGroup
 *
 * Report the XKB layout count, active group, and LANGID for that group.
 * Used only through the private X11DRV_GET_KBD_GROUP ExtEscape code.
 * Display lock and kbd_mutex are taken separately (never nested).
 */
BOOL X11DRV_GetKeyboardGroup( struct x11drv_escape_kbd_group *out )
{
    XkbStateRec state;
    XkbDescRec *desc;
    struct layout *entry;
    unsigned int group, count = 0, lang = 0, num_groups = 0;
    Status status;

    if (!use_xkb || !gdi_display || !out) return FALSE;

    XLockDisplay( gdi_display );
    status = XkbGetState( gdi_display, XkbUseCoreKbd, &state );
    if (status == Success && (desc = XkbAllocKeyboard()))
    {
        if (XkbGetControls( gdi_display, XkbGroupsWrapMask, desc ) == Success && desc->ctrls)
            num_groups = desc->ctrls->num_groups;
        XkbFreeKeyboard( desc, 0, True );
    }
    XUnlockDisplay( gdi_display );

    if (status != Success) return FALSE;
    group = state.group;

    pthread_mutex_lock( &kbd_mutex );
    LIST_FOR_EACH_ENTRY( entry, &xkb_layouts, struct layout, entry )
    {
        if (entry->xkb_group < 0) continue;
        count++;
        if (entry->xkb_group == (int)group) lang = entry->lang;
    }
    pthread_mutex_unlock( &kbd_mutex );

    if (num_groups && count > num_groups) count = num_groups;
    out->count = count;
    out->group = group;
    out->lang = lang;
    return TRUE;
}

static BOOL X11DRV_KeyboardMappingNotify( HWND dummy, XEvent *event )
{
    HWND hwnd;

    XRefreshKeyboardMapping(&event->xmapping);
    init_keyboard_layouts( event->xmapping.display );
    x11drv_update_keyboard_layout();

    hwnd = get_focus();
    if (!hwnd) hwnd = get_active_window();
    /* every thread with a display comes here; without a window it would be a thread message, which not every loop takes.
     * With several layouts the thread has been told above, and a request that is read late would undo the user's next change */
    if (hwnd && nb_groups < 2) NtUserPostMessage( hwnd, WM_INPUTLANGCHANGEREQUEST,
                                 0 /*FIXME*/, (LPARAM)NtUserGetKeyboardLayout(0) );
    return TRUE;
}

BOOL X11DRV_MappingNotify( HWND dummy, XEvent *event )
{
    switch (event->xmapping.request)
    {
    case MappingModifier:
    case MappingKeyboard:
        return X11DRV_KeyboardMappingNotify( dummy, event );
    case MappingPointer:
        x11drv_init_mouse( event->xmapping.display );
        break;
    }

    return TRUE;
}

/***********************************************************************
 *           x11drv_init_keyboard
 */
void x11drv_init_keyboard( Display *display )
{
    use_xkb = XkbUseExtension( display, NULL, NULL );
    TRACE( "XkbUseExtension returned %#x\n", use_xkb );
    if (use_xkb && XkbQueryExtension( display, NULL, &xkb_event_base, NULL, NULL, NULL ))
        X11DRV_register_event_handler( xkb_event_base, X11DRV_XkbEvent, "XkbEvent" );

#ifdef SONAME_LIBXKBREGISTRY
    if (!(xkbregistry_handle = dlopen( SONAME_LIBXKBREGISTRY, RTLD_NOW )))
    {
        WARN( "Failed to load %s\n", SONAME_LIBXKBREGISTRY );
        goto xkbregistry_init_done;
    }
#define LOAD_FUNCPTR( f )                                                                          \
    if (!(p_##f = dlsym( xkbregistry_handle, #f )))                                                \
    {                                                                                              \
        ERR( "Failed to find " #f "\n" );                                                          \
        dlclose( xkbregistry_handle );                                                             \
        goto xkbregistry_init_done;                                                                \
    }

    LOAD_FUNCPTR(rxkb_context_new)
    LOAD_FUNCPTR(rxkb_context_parse_default_ruleset)
    LOAD_FUNCPTR(rxkb_layout_first)
    LOAD_FUNCPTR(rxkb_layout_get_description)
    LOAD_FUNCPTR(rxkb_layout_get_name)
    LOAD_FUNCPTR(rxkb_layout_get_variant)
    LOAD_FUNCPTR(rxkb_layout_next)
#undef LOAD_FUNCPTR

    if (!(rxkb_context = p_rxkb_context_new( RXKB_CONTEXT_NO_FLAGS )) ||
        !p_rxkb_context_parse_default_ruleset( rxkb_context ))
        ERR( "Failed to parse default Xkb ruleset\n" );

xkbregistry_init_done:
#endif

    init_keyboard_layouts( display );
}


/* The key and shift level that type a keysym, as Windows' layout tables would give them: of the keys that have a virtual
 * key, the one on the lowest shift level; the pc105 extra key (VK_OEM_102) only when no other key has the keysym without
 * AltGr (US: '<' is Shift+VK_OEM_COMMA, though the extra key has it unshifted; Danish: it is the extra key, though there is an
 * AltGr one), and the slash key of Brazil last, as win32u does with a layout's tables. XKeysymToKeycode's first key can be one without a
 * virtual key (the keypad parentheses of evdev, so '(' and ')' had no key). Called with kbd_mutex held; returns 0 if no
 * key has it. */
static KeyCode find_keysym_key( Display *display, int group, KeySym keysym, int *level )
{
    const WORD *keyc2vkey = group_keyc2vkey[group];
    KeyCode best = 0;
    int best_level = 4, best_rank = 0, rank, keyc, index;

    for (keyc = min_keycode; keyc <= max_keycode; keyc++)
    {
        if (!keyc2vkey[keyc]) continue;
        for (index = 0; index < 4; index++)
            if (group_keysym( display, keyc, group, index ) == keysym) break;
        if (index == 4) continue;
        if ((keyc2vkey[keyc] & 0xff) == VK_ABNT_C1) rank = 3;
        else if (index > 1) rank = 2;
        else rank = (keyc2vkey[keyc] & 0xff) == VK_OEM_102;
        if (best && (rank > best_rank || (rank == best_rank && index >= best_level))) continue;
        best = keyc;
        best_level = index;
        best_rank = rank;
    }
    *level = best_level;
    return best;
}

/* A character outside ASCII in one of several layouts; 0 if this is not one. Such a character has a virtual key in
 * its own layout only. */
static SHORT find_national_char( Display *display, WCHAR ch, HKL hkl )
{
    static const WORD states[] = { 0, 0x100, 0x600, 0x700 };
    SHORT ret = 0;
    int keyc, level, best = ARRAY_SIZE(states), group, len;
    KeySym keysym;
    WCHAR wch;
    char buf[8];

    if (ch < 0x80 || nb_groups == 1) return 0;

    pthread_mutex_lock( &kbd_mutex );
    group = translation_group( hkl );
    for (keyc = min_keycode; keyc <= max_keycode; keyc++)
    {
        if (!group_keyc2vkey[group][keyc]) continue;
        for (level = 0; level < best; level++)
        {
            if ((keysym = group_keysym( display, keyc, group, level )) < 0x80) continue;
            if (keysym < 0x100 || (keysym & 0xff000000) == 0x01000000) wch = keysym;
            else if ((len = XkbTranslateKeySym( display, &keysym, 0, buf, sizeof(buf), NULL )) <= 0 || len > sizeof(buf) ||
                     ntdll_umbstowcs( buf, len, &wch, 1 ) != 1) continue;
            if (wch != ch) continue;
            best = level;
            ret = (group_keyc2vkey[group][keyc] & 0xff) | states[level];
            break;
        }
    }
    pthread_mutex_unlock( &kbd_mutex );
    return ret;
}

/***********************************************************************
 *		VkKeyScanEx (X11DRV.@)
 *
 * The layout is one of the X server's, else the active one
 */
SHORT X11DRV_VkKeyScanEx( WCHAR wChar, HKL hkl )
{
    Display *display = thread_init_display();
    KeyCode keycode;
    KeySym keysym;
    int index, group;
    CHAR cChar;
    SHORT ret;

    /* Control characters are Ctrl combinations of the Windows layout, not X keysyms (Windows' US layout: 0x03 is VK_CANCEL,
     * 0x0a Ctrl+Return, 0x13 Ctrl+S, 0x1c Ctrl+VK_OEM_5, 0x00 Ctrl+Shift+2, 0x7f Ctrl+Backspace; X gave Pause, Scroll Lock
     * and no key for some): let win32u answer them from the layout tables. */
    if (wChar < 0x20 || wChar == 0x7f) return -256;

    if ((ret = find_national_char( display, wChar, hkl ))) return ret;

    /* FIXME: what happens if wChar is not a Latin1 character and CP_UNIXCP
     * is UTF-8 (multibyte encoding)?
     */
    if (!ntdll_wcstoumbs( &wChar, 1, &cChar, 1, FALSE ))
    {
        WARN("no translation from unicode to CP_UNIXCP for 0x%02x\n", wChar);
        return -1;
    }

    TRACE("wChar 0x%02x -> cChar '%c'\n", wChar, cChar);

    /* char->keysym (same for ANSI chars) */
    keysym = (unsigned char)cChar; /* (!) cChar is signed */

    pthread_mutex_lock( &kbd_mutex );
    group = translation_group( hkl );
    if (!(keycode = find_keysym_key( display, group, keysym, &index )))
    {
        /* It didn't work ... let's try with deadchar code. */
        TRACE("retrying with | 0xFE00\n");
        keycode = find_keysym_key( display, group, keysym | 0xFE00, &index );
        keysym |= 0xFE00;
    }
    TRACE("'%c'(%lx): got keycode %u\n", cChar, keysym, keycode);
    if (!keycode)
    {
        pthread_mutex_unlock( &kbd_mutex );
        TRACE("keycode for '%c' not found, returning -1\n", cChar);
        return -1;
    }
    /* keycode -> (keyc2vkey) vkey */
    ret = group_keyc2vkey[group][keycode];
    pthread_mutex_unlock( &kbd_mutex );

    switch (index)
    {
        case 0: break;
        case 1: ret += 0x0100; break;
        case 2: ret += 0x0600; break;
        case 3: ret += 0x0700; break;
        default:
            WARN("Keysym %lx not found while parsing the keycode table\n", keysym);
            return -1;
    }
    /*
      index : 0     adds 0x0000
      index : 1     adds 0x0100 (shift)
      index : ?     adds 0x0200 (ctrl)
      index : 2     adds 0x0600 (ctrl+alt)
      index : 3     adds 0x0700 (ctrl+alt+shift)
     */

    TRACE(" ... returning %#.2x\n", ret);
    return ret;
}

/***********************************************************************
 *		MapVirtualKeyEx (X11DRV.@)
 */
UINT X11DRV_MapVirtualKeyEx( UINT wCode, UINT wMapType, HKL hkl )
{
    UINT ret = 0;
    int keyc, group;
    const WORD *keyc2vkey;
    Display *display = thread_init_display();

    TRACE("wCode=0x%x, wMapType=%d, hkl %p\n", wCode, wMapType, hkl);

    pthread_mutex_lock( &kbd_mutex );
    group = translation_group( hkl );
    keyc2vkey = group_keyc2vkey[group];

    switch(wMapType)
    {
        case MAPVK_VK_TO_VSC: /* vkey-code to scan-code */
        case MAPVK_VK_TO_VSC_EX:
            switch (wCode)
            {
                case VK_SHIFT: wCode = VK_LSHIFT; break;
                case VK_CONTROL: wCode = VK_LCONTROL; break;
                case VK_MENU: wCode = VK_LMENU; break;
            }

            /* let's do vkey -> keycode -> scan */
            for (keyc = min_keycode; keyc <= max_keycode; keyc++)
            {
                if ((keyc2vkey[keyc] & 0xFF) == wCode)
                {
                    ret = keyc2scan( keyc, 0 ) & 0xFF;
                    break;
                }
            }

            /* set scan code prefix */
            if (wMapType == MAPVK_VK_TO_VSC_EX &&
                (wCode == VK_RCONTROL || wCode == VK_RMENU))
                ret |= 0xe000;
            break;

        case MAPVK_VSC_TO_VK: /* scan-code to vkey-code */
        case MAPVK_VSC_TO_VK_EX:

            /* let's do scan -> keycode -> vkey */
            for (keyc = min_keycode; keyc <= max_keycode; keyc++)
                if ((keyc2scan( keyc, 0 ) & 0xFF) == (wCode & 0xFF))
                {
                    ret = keyc2vkey[keyc] & 0xFF;
                    /* Only stop if it's not a numpad vkey; otherwise keep
                       looking for a potential better vkey. */
                    if (ret && (ret < VK_NUMPAD0 || VK_DIVIDE < ret))
                        break;
                }

            if (wMapType == MAPVK_VSC_TO_VK)
                switch (ret)
                {
                    case VK_LSHIFT:
                    case VK_RSHIFT:
                        ret = VK_SHIFT; break;
                    case VK_LCONTROL:
                    case VK_RCONTROL:
                        ret = VK_CONTROL; break;
                    case VK_LMENU:
                    case VK_RMENU:
                        ret = VK_MENU; break;
                }

            break;

        case MAPVK_VK_TO_CHAR: /* vkey-code to unshifted ANSI code */
        {
            /* let's do vkey -> keycode -> (XLookupString) ansi char */
            XKeyEvent e;
            KeySym keysym;
            int len;
            char s[10];

            /* VK_A to VK_Z just return the uppercase letter regardless of the layout */
            if (wCode >= 'A' && wCode <= 'Z')
            {
                ret = wCode;
                break;
            }

            e.display = display;
            e.state = set_event_group( 0, group );
            e.keycode = 0;
            e.type = KeyPress;

            /* We exit on the first keycode found, to speed up the thing. */
            for (keyc=min_keycode; (keyc<=max_keycode) && (!e.keycode) ; keyc++)
            { /* Find a keycode that could have generated this virtual key */
                if  ((keyc2vkey[keyc] & 0xFF) == wCode)
                { /* We filter the extended bit, we don't know it */
                    e.keycode = keyc; /* Store it temporarily */
                    if ((EVENT_event_to_vkey(0,&e) & 0xFF) != wCode) {
                        e.keycode = 0; /* Wrong one (ex: because of the NumLock
                                          state), so set it to 0, we'll find another one */
                    }
                }
            }

            if ((wCode>=VK_NUMPAD0) && (wCode<=VK_NUMPAD9))
                e.keycode = XKeysymToKeycode(e.display, wCode-VK_NUMPAD0+XK_KP_0);

            /* Windows always generates VK_DECIMAL for Del/. on keypad while some
             * X11 keyboard layouts generate XK_KP_Separator instead of XK_KP_Decimal
             * in order to produce a locale dependent numeric separator.
             */
            if (wCode == VK_DECIMAL || wCode == VK_SEPARATOR)
            {
                e.keycode = XKeysymToKeycode(e.display, XK_KP_Separator);
                if (!e.keycode)
                    e.keycode = XKeysymToKeycode(e.display, XK_KP_Decimal);
            }

            if (!e.keycode)
            {
                WARN("Unknown virtual key %X !!!\n", wCode);
                break;
            }
            TRACE("Found keycode %u\n",e.keycode);

            len = XLookupString(&e, s, sizeof(s), &keysym, NULL);
            if (len)
            {
                WCHAR wch;
                if (ntdll_umbstowcs( s, len, &wch, 1 )) ret = wch;
            }
            break;
        }

        default: /* reserved */
            FIXME("Unknown wMapType %d !\n", wMapType);
            break;
    }

    pthread_mutex_unlock( &kbd_mutex );
    TRACE( "returning 0x%x.\n", ret );
    return ret;
}

/***********************************************************************
 *		GetKeyNameText (X11DRV.@)
 */
INT X11DRV_GetKeyNameText( LONG lParam, LPWSTR lpBuffer, INT nSize )
{
  Display *display = thread_init_display();
  int vkey, ansi, scanCode;
  KeyCode keyc;
  int keyi;
  KeySym keys;
  char *name;

  scanCode = lParam >> 16;
  scanCode &= 0x1ff;  /* keep "extended-key" flag with code */
  if (scanCode == 0x145) return -1; /* use default implementation for VK_PAUSE */

  vkey = X11DRV_MapVirtualKeyEx( scanCode, MAPVK_VSC_TO_VK_EX, NtUserGetKeyboardLayout(0) );

  /*  handle "don't care" bit (0x02000000) */
  if (!(lParam & 0x02000000)) {
    switch (vkey) {
         case VK_RSHIFT:
         case VK_LSHIFT:
                          vkey = VK_SHIFT;
                          break;
       case VK_LCONTROL:
       case VK_RCONTROL:
                          vkey = VK_CONTROL;
                          break;
          case VK_LMENU:
          case VK_RMENU:
                          vkey = VK_MENU;
                          break;
    }
  }

  ansi = X11DRV_MapVirtualKeyEx( vkey, MAPVK_VK_TO_CHAR, NtUserGetKeyboardLayout(0) );
  TRACE("scan 0x%04x, vkey 0x%04X, ANSI 0x%04x\n", scanCode, vkey, ansi);

  /* first get the name of the "regular" keys which is the Upper case
     value of the keycap imprint.                                     */
  if ( ((ansi >= 0x21) && (ansi <= 0x7e)) &&
       (scanCode != 0x137) &&   /* PrtScn   */
       (scanCode != 0x135) &&   /* numpad / */
       (scanCode != 0x37 ) &&   /* numpad * */
       (scanCode != 0x4a ) &&   /* numpad - */
       (scanCode != 0x4e ) )    /* numpad + */
      {
        if (nSize >= 2)
	{
          *lpBuffer = RtlUpcaseUnicodeChar( ansi );
          *(lpBuffer+1) = 0;
          return 1;
        }
     else
        return 0;
  }

  /* FIXME: horrible hack to fix function keys. Windows reports scancode
            without "extended-key" flag. However Wine generates scancode
            *with* "extended-key" flag. Seems to occur *only* for the
            function keys. Soooo.. We will leave the table alone and
            fudge the lookup here till the other part is found and fixed!!! */

  if ( ((scanCode >= 0x13b) && (scanCode <= 0x144)) ||
       (scanCode == 0x157) || (scanCode == 0x158))
    scanCode &= 0xff;   /* remove "extended-key" flag for Fx keys */

  /* let's do scancode -> keycode -> keysym -> String */

  pthread_mutex_lock( &kbd_mutex );

  for (keyi=min_keycode; keyi<=max_keycode; keyi++)
      if (keyc2scan( keyi, 0 ) == scanCode)
         break;
  if (keyi <= max_keycode)
  {
      INT rc;

      keyc = (KeyCode) keyi;
      keys = XkbKeycodeToKeysym( display, keyc, 0, 0 );
      name = XKeysymToString(keys);

      if (name && (vkey == VK_SHIFT || vkey == VK_CONTROL || vkey == VK_MENU))
      {
          char* idx = strrchr(name, '_');
          if (idx && (idx[1] == 'r' || idx[1] == 'R' || idx[1] == 'l' || idx[1] == 'L') && !idx[2])
          {
              pthread_mutex_unlock( &kbd_mutex );
              TRACE("found scan=%04x keyc=%u keysym=%lx modified_string=%s\n",
                    scanCode, keyc, keys, debugstr_an(name,idx-name));
              rc = ntdll_umbstowcs( name, idx - name + 1, lpBuffer, nSize );
              if (!rc) rc = nSize;
              lpBuffer[--rc] = 0;
              return rc;
          }
      }

      if (name)
      {
          pthread_mutex_unlock( &kbd_mutex );
          TRACE("found scan=%04x keyc=%u keysym=%04x vkey=%04x string=%s\n",
                scanCode, keyc, (int)keys, vkey, debugstr_a(name));
          rc = ntdll_umbstowcs( name, strlen(name) + 1, lpBuffer, nSize );
          if (!rc) rc = nSize;
          lpBuffer[--rc] = 0;
          return rc;
      }
  }

  /* Finally issue WARN for unknown keys   */

  pthread_mutex_unlock( &kbd_mutex );
  WARN("(%08x,%p,%d): unsupported key, vkey=%04X, ansi=%04x\n",(int)lParam,lpBuffer,nSize,vkey,ansi);
  *lpBuffer = 0;
  return 0;
}

/***********************************************************************
 *		X11DRV_KEYBOARD_MapDeadKeysym
 */
static char KEYBOARD_MapDeadKeysym(KeySym keysym)
{
	switch (keysym)
	    {
	/* symbolic ASCII is the same as defined in rfc1345 */
#ifdef XK_dead_tilde
	    case XK_dead_tilde :
#endif
	    case 0x1000FE7E : /* Xfree's XK_Dtilde */
		return '~';	/* '? */
#ifdef XK_dead_acute
	    case XK_dead_acute :
#endif
	    case 0x1000FE27 : /* Xfree's XK_Dacute_accent */
		return 0xb4;	/* '' */
#ifdef XK_dead_circumflex
	    case XK_dead_circumflex:
#endif
	    case 0x1000FE5E : /* Xfree's XK_Dcircumflex_accent */
		return '^';	/* '> */
#ifdef XK_dead_grave
	    case XK_dead_grave :
#endif
	    case 0x1000FE60 : /* Xfree's XK_Dgrave_accent */
		return '`';	/* '! */
#ifdef XK_dead_diaeresis
	    case XK_dead_diaeresis :
#endif
	    case 0x1000FE22 : /* Xfree's XK_Ddiaeresis */
		return 0xa8;	/* ': */
#ifdef XK_dead_cedilla
	    case XK_dead_cedilla :
	        return 0xb8;	/* ', */
#endif
#ifdef XK_dead_macron
	    case XK_dead_macron :
	        return '-';	/* 'm isn't defined on iso-8859-x */
#endif
#ifdef XK_dead_breve
	    case XK_dead_breve :
	        return 0xa2;	/* '( */
#endif
#ifdef XK_dead_abovedot
	    case XK_dead_abovedot :
	        return 0xff;	/* '. */
#endif
#ifdef XK_dead_abovering
	    case XK_dead_abovering :
	        return '0';	/* '0 isn't defined on iso-8859-x */
#endif
#ifdef XK_dead_doubleacute
	    case XK_dead_doubleacute :
	        return 0xbd;	/* '" */
#endif
#ifdef XK_dead_caron
	    case XK_dead_caron :
	        return 0xb7;	/* '< */
#endif
#ifdef XK_dead_ogonek
	    case XK_dead_ogonek :
	        return 0xb2;	/* '; */
#endif
/* FIXME: I don't know this three.
	    case XK_dead_iota :
	        return 'i';
	    case XK_dead_voiced_sound :
	        return 'v';
	    case XK_dead_semivoiced_sound :
	        return 's';
*/
	    }
	TRACE("no character for dead keysym 0x%08lx\n",keysym);
	return 0;
}

/***********************************************************************
 *		ToUnicodeEx (X11DRV.@)
 *
 * The ToUnicode function translates the specified virtual-key code and keyboard
 * state to the corresponding Windows character or characters.
 *
 * If the specified key is a dead key, the return value is negative. Otherwise,
 * it is one of the following values:
 * Value	Meaning
 * 0	The specified virtual key has no translation for the current state of the keyboard.
 * 1	One Windows character was copied to the buffer.
 * 2	Two characters were copied to the buffer. This usually happens when a
 *      dead-key character (accent or diacritic) stored in the keyboard layout cannot
 *      be composed with the specified virtual key to form a single character.
 *
 * FIXME : should do the above (return 2 for non matching deadchar+char combinations)
 *
 */
INT X11DRV_ToUnicodeEx( UINT virtKey, UINT scanCode, const BYTE *lpKeyState,
                        LPWSTR bufW, int bufW_size, UINT flags, HKL hkl )
{
    Display *display = thread_init_display();
    XKeyEvent e;
    KeySym keysym = 0;
    INT ret;
    int keyc, group;
    BOOL altgr = FALSE;
    const WORD *keyc2vkey;
    char buf[10];
    char *lpChar = buf;
    HWND focus;
    XIC xic;
    Status status = 0;

    if (scanCode & 0x8000)
    {
        TRACE_(key)("Key UP, doing nothing\n" );
        return 0;
    }

    if ((lpKeyState[VK_MENU] & 0x80) && (lpKeyState[VK_CONTROL] & 0x80))
    {
        /* AltGr is Ctrl and Alt, and with a layout that has AltGr so are any Ctrl and any Alt key, as on Windows */
        pthread_mutex_lock( &kbd_mutex );
        altgr = group_altgr[translation_group( hkl )];
        pthread_mutex_unlock( &kbd_mutex );
        if (!altgr)
        {
            TRACE_(key)("Ctrl+Alt+[key] won't generate a character\n");
            return 0;
        }
    }

    e.display = display;
    e.keycode = 0;
    e.state = 0;
    e.type = KeyPress;

    focus = x11drv_thread_data()->last_xic_hwnd;
    if (!focus)
    {
        focus = get_focus();
        if (focus) focus = NtUserGetAncestor( focus, GA_ROOT );
        if (!focus) focus = get_active_window();
    }
    e.window = X11DRV_get_whole_window( focus );
    xic = X11DRV_get_ic( focus );

    pthread_mutex_lock( &kbd_mutex );

    if (lpKeyState[VK_SHIFT] & 0x80)
    {
	TRACE_(key)("ShiftMask = %04x\n", ShiftMask);
	e.state |= ShiftMask;
    }
    if (lpKeyState[VK_CAPITAL] & 0x01)
    {
	TRACE_(key)("LockMask = %04x\n", LockMask);
	e.state |= LockMask;
    }
    if (altgr) e.state |= altgr_modifier;
    else if (lpKeyState[VK_CONTROL] & 0x80)
    {
	TRACE_(key)("ControlMask = %04x\n", ControlMask);
	e.state |= ControlMask;
    }
    if (lpKeyState[VK_NUMLOCK] & 0x01)
    {
	TRACE_(key)("NumLockMask = %04x\n", NumLockMask);
	e.state |= NumLockMask;
    }

    /* Restore saved AltGr state */
    TRACE_(key)("AltGrMask = %04x\n", AltGrMask);
    e.state |= AltGrMask;
    group = translation_group( hkl );
    e.state = set_event_group( e.state, group );
    keyc2vkey = group_keyc2vkey[group];

    TRACE_(key)("(%04X, %04X) : faked state = 0x%04x\n",
		virtKey, scanCode, e.state);

    /* We exit on the first keycode found, to speed up the thing. */
    for (keyc=min_keycode; (keyc<=max_keycode) && (!e.keycode) ; keyc++)
      { /* Find a keycode that could have generated this virtual key */
          if  ((keyc2vkey[keyc] & 0xFF) == virtKey)
          { /* We filter the extended bit, we don't know it */
              e.keycode = keyc; /* Store it temporarily */
              if ((EVENT_event_to_vkey(xic,&e) & 0xFF) != virtKey) {
                  e.keycode = 0; /* Wrong one (ex: because of the NumLock
                         state), so set it to 0, we'll find another one */
              }
	  }
      }

    if (virtKey >= VK_LEFT && virtKey <= VK_DOWN)
        e.keycode = XKeysymToKeycode(e.display, virtKey - VK_LEFT + XK_Left);

    if ((virtKey>=VK_NUMPAD0) && (virtKey<=VK_NUMPAD9))
        e.keycode = XKeysymToKeycode(e.display, virtKey-VK_NUMPAD0+XK_KP_0);

    /* Windows always generates VK_DECIMAL for Del/. on keypad while some
     * X11 keyboard layouts generate XK_KP_Separator instead of XK_KP_Decimal
     * in order to produce a locale dependent numeric separator.
     */
    if (virtKey == VK_DECIMAL || virtKey == VK_SEPARATOR)
    {
        e.keycode = XKeysymToKeycode(e.display, XK_KP_Separator);
        if (!e.keycode)
            e.keycode = XKeysymToKeycode(e.display, XK_KP_Decimal);
    }

    /* Ctrl-Space generates space on Windows */
    if ((nb_groups > 1 ? e.state & 0x1fff : e.state) == ControlMask && virtKey == VK_SPACE)
    {
        bufW[0] = ' ';
        ret = 1;
        goto found;
    }

    if (!e.keycode && virtKey != VK_NONAME)
      {
	WARN_(key)("Unknown virtual key %X !!!\n", virtKey);
        pthread_mutex_unlock( &kbd_mutex );
	return 0;
      }
    else TRACE_(key)("Found keycode %u\n",e.keycode);

    TRACE_(key)("type %d, window %lx, state 0x%04x, keycode %u\n",
		e.type, e.window, e.state, e.keycode);

    /* Clients should pass only KeyPress events to XmbLookupString,
     * e.type was set to KeyPress above.
     */
    if (xic)
    {
        ret = XmbLookupString(xic, &e, buf, sizeof(buf), &keysym, &status);
        TRACE_(key)("XmbLookupString needs %d byte(s)\n", ret);
        if (status == XBufferOverflow)
        {
            lpChar = malloc( ret );
            if (lpChar == NULL)
            {
                ERR_(key)("Failed to allocate memory!\n");
                pthread_mutex_unlock( &kbd_mutex );
                return 0;
            }
            ret = XmbLookupString(xic, &e, lpChar, ret, &keysym, &status);
        }
    }
    else
        ret = XLookupString(&e, buf, sizeof(buf), &keysym, NULL);

    TRACE_(key)("nbyte = %d, status 0x%x\n", ret, status);

    if (TRACE_ON(key))
    {
        const char *ksname;

        ksname = XKeysymToString(keysym);
        if (!ksname) ksname = "No Name";
        TRACE_(key)("%s : keysym=%lx (%s), # of chars=%d / %s\n",
                    (e.type == KeyPress) ? "KeyPress" : "KeyRelease",
                    keysym, ksname, ret, debugstr_an(lpChar, ret));
    }

    /* a key that is the same with AltGr as without it has no character with AltGr on Windows (Space, Enter, the number pad) */
    if (altgr)
    {
        XKeyEvent plain = e;
        KeySym plain_keysym = 0;

        plain.state &= ~altgr_modifier;
        XLookupString( &plain, NULL, 0, &plain_keysym, NULL );
        if (plain_keysym == keysym)
        {
            ret = 0;
            goto found;
        }
    }

    /* Ctrl and a letter key of a layout without Latin letters: X takes the character from another layout, if there is one */
    if ((e.state & (ControlMask | Mod1Mask | AltGrMask)) == ControlMask && virtKey >= 'A' && virtKey <= 'Z' && keysym > 0x7f)
    {
        lpChar[0] = virtKey - '@';
        ret = 1;
    }

    if (ret == 0)
    {
	char dead_char;

#ifdef XK_EuroSign
        /* An ugly hack for EuroSign: X can't translate it to a character
           for some locales. */
        if (keysym == XK_EuroSign)
        {
            bufW[0] = 0x20AC;
            ret = 1;
            goto found;
        }
#endif
        /* Special case: X turns shift-tab into ISO_Left_Tab. */
        /* Here we change it back. */
        if (keysym == XK_ISO_Left_Tab && !(e.state & ControlMask))
        {
            bufW[0] = 0x09;
            ret = 1;
            goto found;
        }

	dead_char = KEYBOARD_MapDeadKeysym(keysym);
	if (dead_char)
        {
	    ntdll_umbstowcs( &dead_char, 1, bufW, bufW_size );
	    ret = -1;
            goto found;
        }

        if (keysym >= 0x01000100 && keysym <= 0x0100ffff)
        {
            /* Unicode direct mapping */
            bufW[0] = keysym & 0xffff;
            ret = 1;
            goto found;
        }
        else if ((keysym >> 8) == 0x1008FF) {
            bufW[0] = 0;
            ret = 0;
            goto found;
        }
	else
	    {
	    const char *ksname;

	    ksname = XKeysymToString(keysym);
	    if (!ksname)
		ksname = "No Name";
	    if ((keysym >> 8) != 0xff)
		{
		WARN_(key)("no char for keysym %04lx (%s) :\n",
                    keysym, ksname);
		WARN_(key)("virtKey=%X, scanCode=%X, keycode=%u, state=%X\n",
                    virtKey, scanCode, e.keycode, e.state);
		}
	    }
	}
    else {  /* ret != 0 */
        /* We have a special case to handle : Shift + arrow, shift + home, ...
           X returns a char for it, but Windows doesn't. Let's eat it. */
        if (!(e.state & NumLockMask)  /* NumLock is off */
            && (e.state & ShiftMask) /* Shift is pressed */
            && (keysym>=XK_KP_0) && (keysym<=XK_KP_9))
        {
            lpChar[0] = 0;
            ret = 0;
        }

        /* more areas where X returns characters but Windows does not
           CTRL + number or CTRL + symbol */
        if (e.state & ControlMask)
        {
            if (((keysym>=33) && (keysym < '@')) ||
                (keysym == '`') ||
                (keysym == XK_Tab))
            {
                lpChar[0] = 0;
                ret = 0;
            }
        }

        /* We have another special case for delete key (XK_Delete) on an
         extended keyboard. X returns a char for it, but Windows doesn't */
        if (keysym == XK_Delete)
        {
            lpChar[0] = 0;
            ret = 0;
        }
	else if((lpKeyState[VK_SHIFT] & 0x80) /* Shift is pressed */
		&& (keysym == XK_KP_Decimal))
        {
            lpChar[0] = 0;
            ret = 0;
        }
	else if((lpKeyState[VK_CONTROL] & 0x80) /* Control is pressed */
		&& (keysym == XK_Return || keysym == XK_KP_Enter))
        {
            if (lpKeyState[VK_SHIFT] & 0x80)
            {
                lpChar[0] = 0;
                ret = 0;
            }
            else
            {
                lpChar[0] = '\n';
                ret = 1;
            }
        }

        /* Hack to detect an XLookupString hard-coded to Latin1 */
        if (ret == 1 && keysym >= 0x00a0 && keysym <= 0x00ff && (BYTE)lpChar[0] == keysym)
        {
            bufW[0] = (BYTE)lpChar[0];
            goto found;
        }

	/* perform translation to unicode */
	if(ret)
	{
	    TRACE_(key)("Translating char 0x%02x to unicode\n", *(BYTE *)lpChar);
            ret = ntdll_umbstowcs( lpChar, ret, bufW, bufW_size );
	}
    }

found:
    if (buf != lpChar)
        free( lpChar );

    pthread_mutex_unlock( &kbd_mutex );

    /* Ctrl and the left Alt key are for shortcuts too, and X's layouts have characters with AltGr on nearly every key where Windows'
     * have a few. As long as we do not know which, that way types only what people type so: ASCII and the euro sign. */
    if (ret == 1 && altgr && (lpKeyState[VK_LMENU] & 0x80) && !(lpKeyState[VK_RMENU] & 0x80) && bufW[0] > 0x7e && bufW[0] != 0x20ac)
        ret = 0;

    /* Null-terminate the buffer, if there's room.  MSDN clearly states that the
       caller must not assume this is done, but some programs (e.g. Audiosurf) do. */
    if (1 <= ret && ret < bufW_size)
        bufW[ret] = 0;

    TRACE_(key)("returning %d with %s\n", ret, debugstr_wn(bufW, ret));
    return ret;
}

/***********************************************************************
 *		Beep (X11DRV.@)
 */
void X11DRV_Beep(void)
{
    XBell(gdi_display, 0);
}

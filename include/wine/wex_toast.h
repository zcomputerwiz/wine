/*
 * WineExplorer Desktop Environment - wex_toast.h
 *
 * What wpnapps.dll and the shell say to each other about notifications: the pipe's name, the messages and the checks a
 * receiver makes before it uses anything of one. The transport is wex_pipe.h. Nothing in a message says who sends it: the
 * shell takes that from the connection. Design: docs/uwp/TOAST_DESIGN.md of WineExplorer.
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

#ifndef __WINE_WEX_TOAST_H
#define __WINE_WEX_TOAST_H

#include <stdarg.h>
#include "windef.h"
#include "winbase.h"

/* the user's SID, "-" and the session follow */
#define WEX_TOAST_PIPE_PREFIX   L"\\\\.\\pipe\\WineExplorerToast-"

#define WEX_TOAST_MAGIC         0x54584557      /* "WEXT" */
#define WEX_TOAST_VERSION       1

/* the most a message may carry; characters, without terminators (there are none in a message) */
#define WEX_TOAST_ID_MAX        128     /* an application's id, desktop programs only */
#define WEX_TOAST_TITLE_MAX     128
#define WEX_TOAST_TEXT_MAX      1024
#define WEX_TOAST_TAG_MAX       64
#define WEX_TOAST_PICTURE_MAX   256     /* pixels, each way */

enum wex_toast_kind
{
    WEX_TOAST_SHOW = 1,     /* to the shell: struct wex_toast_show */
    WEX_TOAST_HIDE,         /* to the shell: the toast number, no body */
    WEX_TOAST_SETTING,      /* to the shell: struct wex_toast_show with the id only */
    WEX_TOAST_RESULT,       /* to the program, the answer to each of these: the number, value is an HRESULT or, to
                             * WEX_TOAST_SETTING, a NotificationSetting */
    WEX_TOAST_ENDED,        /* to the program: value is a ToastDismissalReason */
};

struct wex_toast_header
{
    UINT32 magic;
    UINT16 version;
    UINT16 kind;
    UINT32 size;            /* of the whole message */
    UINT32 number;          /* the toast, chosen by the program: its answers and events carry it */
    UINT32 value;           /* 0 in a request */
    UINT32 reserved;        /* 0 */
};

/* After it: id, title, text, tag, group (UTF-16, none terminated), a UINT16 0 when their number is odd, then the picture,
 * 32-bit pixels (BGRA, premultiplied), top down, without gaps. */
struct wex_toast_show
{
    struct wex_toast_header hdr;
    UINT16 id_len;          /* characters */
    UINT16 title_len;
    UINT16 text_len;
    UINT16 tag_len;
    UINT16 group_len;
    UINT16 picture_width;   /* pixels; both 0: no picture */
    UINT16 picture_height;
    UINT16 reserved;        /* 0 */
    UINT32 expires_ms;      /* from now, 0: no limit of the program's */
};

#define WEX_TOAST_STRINGS_MAX   (WEX_TOAST_ID_MAX + WEX_TOAST_TITLE_MAX + WEX_TOAST_TEXT_MAX + 2 * WEX_TOAST_TAG_MAX)
#define WEX_TOAST_MESSAGE_MAX   (sizeof(struct wex_toast_show) + (WEX_TOAST_STRINGS_MAX + 1) * sizeof(WCHAR) + \
                                 WEX_TOAST_PICTURE_MAX * WEX_TOAST_PICTURE_MAX * 4)

/* where the parts of a checked message are; the pointers point into it */
struct wex_toast_parts
{
    const struct wex_toast_show *show;
    const WCHAR *id, *title, *text, *tag, *group;
    const BYTE *picture;    /* NULL without one */
    UINT32 picture_size;
};

/* a message of size bytes in a buffer aligned for UINT32: is its header right? */
static inline BOOL wex_toast_check_header( const void *message, DWORD size )
{
    const struct wex_toast_header *hdr = message;

    return size >= sizeof(*hdr) && hdr->magic == WEX_TOAST_MAGIC && hdr->version == WEX_TOAST_VERSION &&
           hdr->size == size && !hdr->reserved;
}

/* Bytes of the message a wex_toast_show describes, or 0 when one of its numbers is not allowed. No sum here can overflow:
 * every term is checked against its limit first. */
static inline UINT32 wex_toast_show_size( const struct wex_toast_show *show )
{
    UINT32 chars;

    if (show->id_len > WEX_TOAST_ID_MAX || show->title_len > WEX_TOAST_TITLE_MAX || show->text_len > WEX_TOAST_TEXT_MAX ||
        show->tag_len > WEX_TOAST_TAG_MAX || show->group_len > WEX_TOAST_TAG_MAX || show->reserved)
        return 0;
    if (show->picture_width > WEX_TOAST_PICTURE_MAX || show->picture_height > WEX_TOAST_PICTURE_MAX ||
        !show->picture_width != !show->picture_height)
        return 0;
    chars = (UINT32)show->id_len + show->title_len + show->text_len + show->tag_len + show->group_len;
    chars += chars & 1;
    return sizeof(*show) + chars * sizeof(WCHAR) + (UINT32)show->picture_width * show->picture_height * 4;
}

/* Checks a WEX_TOAST_SHOW (or WEX_TOAST_SETTING) message of size bytes against itself and finds its parts. Anything
 * that does not add up exactly refuses it as a whole. The buffer must not be shared with the sender: a pipe's is not. */
static inline BOOL wex_toast_parse_show( const void *message, DWORD size, struct wex_toast_parts *parts )
{
    const struct wex_toast_show *show = message;
    const WCHAR *str;
    UINT32 chars;

    if (!wex_toast_check_header( message, size ) || size < sizeof(*show)) return FALSE;
    if (show->hdr.kind != WEX_TOAST_SHOW && show->hdr.kind != WEX_TOAST_SETTING) return FALSE;
    if (show->hdr.value || wex_toast_show_size( show ) != size) return FALSE;

    str = (const WCHAR *)(show + 1);
    parts->show = show;
    parts->id = str;
    parts->title = parts->id + show->id_len;
    parts->text = parts->title + show->title_len;
    parts->tag = parts->text + show->text_len;
    parts->group = parts->tag + show->tag_len;
    chars = parts->group + show->group_len - str;
    if ((chars & 1) && str[chars++]) return FALSE;
    parts->picture_size = (UINT32)show->picture_width * show->picture_height * 4;
    parts->picture = parts->picture_size ? (const BYTE *)(str + chars) : NULL;
    if (show->hdr.kind == WEX_TOAST_SETTING &&
        (show->title_len || show->text_len || show->tag_len || show->group_len || parts->picture || show->expires_ms))
        return FALSE;
    return TRUE;
}

#endif /* __WINE_WEX_TOAST_H */

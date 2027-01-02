/*
 * A link that opens a packaged application (WineExplorer docs/uwp/DESIGN_PROTOCOL_ACTIVATION.md)
 *
 * Copyright 2026 WineExplorer contributors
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

#ifndef __WINE_WINE_WEX_LINK_H
#define __WINE_WINE_WEX_LINK_H

#include "wine/wex_appx_record.h"

/* the longest link that is handed on, in characters; a longer one is refused, never cut */
#define WEX_LINK_MAX    32767

/* The one check of a link's form, for the sender and the app-service broker: a scheme (as in the catalog's x-protocol lines, in
 * capitals or not), a colon, something after it or nothing, and no control character. Returns the length of the scheme, 0 for a link
 * that is refused. A link begins with a letter, so it can never look like an option on a command line. */
static inline size_t wex_link_scheme( const WCHAR *link, size_t len )
{
    WCHAR scheme[WEX_RECORD_PROTOCOL_MAX];
    struct wex_record_field field = { scheme, 0 };
    size_t i;

    if (!len || len > WEX_LINK_MAX) return 0;
    for (i = 0; i < len && link[i] != ':'; i++)
    {
        if (i == WEX_RECORD_PROTOCOL_MAX) return 0;
        scheme[i] = wex_record_lower( link[i] );
    }
    if (i == len) return 0;
    field.len = i;
    if (!wex_record_valid_protocol( &field )) return 0;
    for (; i < len; i++) if (link[i] < 0x20 || (link[i] >= 0x7f && link[i] < 0xa0)) return 0;
    return field.len;
}

#endif /* __WINE_WINE_WEX_LINK_H */

/* What fills a capture session's frames
 *
 * Copyright (C) 2026 WineExplorer contributors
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

/* No pixel source yet: a started session delivers no frames, and IsSupported says FALSE. */

#include "private.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(capture);

BOOL capture_source_supported(void)
{
    return FALSE;
}

HRESULT capture_source_start( struct frame_pool *pool, struct capture_item *item, BOOL cursor, struct capture_source **out )
{
    static LONG once;

    if (!InterlockedExchange( &once, 1 )) FIXME( "no pixel source, no frames will be delivered.\n" );
    *out = NULL;
    return S_OK;
}

void capture_source_stop( struct capture_source *source )
{
}

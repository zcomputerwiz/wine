/*
 * The parts of a glass frame that are not glass, for the display drivers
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

#ifndef __WINE_WINE_WEX_OPAQUE_BARS_H
#define __WINE_WINE_WEX_OPAQUE_BARS_H

/* The menu bar and the scroll bars are part of the frame but not of its glass: GDI draws them, without alpha. bars: how far they
 * reach over the client area's left, right, top and bottom edge, in the pixels in which that area is width x height. It asks win32u
 * about the window: not to be called with a lock of the driver held that win32u's calls into the driver take. */
static inline void wex_get_opaque_bars( HWND hwnd, int width, int height, int bars[4] )
{
    MENUBARINFO menu = { .cbSize = sizeof(menu) };
    DWORD style = NtUserGetWindowLongW( hwnd, GWL_STYLE );
    UINT dpi = NtUserGetDpiForWindow( hwnd );
    RECT client;
    int i;

    for (i = 0; i < 4; i++) bars[i] = 0;
    if (!NtUserGetClientRect( hwnd, &client, dpi ) || IsRectEmpty( &client )) return;
    NtUserMapWindowPoints( hwnd, 0, (POINT *)&client, 2, dpi );
    if (!(style & WS_CHILD) && NtUserGetMenuBarInfo( hwnd, OBJID_MENU, 0, &menu ) && !IsRectEmpty( &menu.rcBar ))
        bars[2] = client.top - menu.rcBar.top;
    if (style & WS_VSCROLL)
    {
        SCROLLBARINFO info = { .cbSize = sizeof(info) };
        if (NtUserGetScrollBarInfo( hwnd, OBJID_VSCROLL, &info ) && !IsRectEmpty( &info.rcScrollBar ))
        {
            bars[0] = client.left - info.rcScrollBar.left;
            bars[1] = info.rcScrollBar.right - client.right;
        }
    }
    if (style & WS_HSCROLL)
    {
        SCROLLBARINFO info = { .cbSize = sizeof(info) };
        if (NtUserGetScrollBarInfo( hwnd, OBJID_HSCROLL, &info ) && !IsRectEmpty( &info.rcScrollBar ))
            bars[3] = info.rcScrollBar.bottom - client.bottom;
    }
    bars[0] = max( bars[0], 0 ) * width / (client.right - client.left);
    bars[1] = max( bars[1], 0 ) * width / (client.right - client.left);
    bars[2] = max( bars[2], 0 ) * height / (client.bottom - client.top);
    bars[3] = max( bars[3], 0 ) * height / (client.bottom - client.top);
}

#endif  /* __WINE_WINE_WEX_OPAQUE_BARS_H */

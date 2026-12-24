/*
 * Private Wine definitions shared between winhttp.dll and WinRT HTTP DLLs.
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

#ifndef __WINE_WINE_WINHTTP_PRIV_H
#define __WINE_WINE_WINHTTP_PRIV_H

#include <windef.h>
#include <winhttp.h>

/* Private request option (well above public WINHTTP_OPTION_* values).
 * Registers a callback invoked on every connection before request headers leave
 * the wire (including WinHTTP-initiated resends). Returning a non-zero Win32
 * error code aborts send_request with that error before sending headers.
 * Pass a zeroed struct (or buffer NULL, buflen 0) to clear. */
#define WINHTTP_OPTION_WINE_PRE_SEND_CHECK 0x7f000001

typedef DWORD (CALLBACK *wine_winhttp_pre_send_cb)( HINTERNET hreq, void *ctx );

struct wine_winhttp_pre_send_check
{
    wine_winhttp_pre_send_cb cb;
    void *ctx;
};

/* Private request option, query only: a BOOL that tells whether the answer came from a proxy that refused the CONNECT
 * for a secure request. Such an answer is not the origin's: its cookies and redirects must not be used. */
#define WINHTTP_OPTION_WINE_PROXY_REFUSED 0x7f000002

#endif /* __WINE_WINE_WINHTTP_PRIV_H */

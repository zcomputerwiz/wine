/*
 * The keys of CryptProtectData blobs
 *
 * Copyright 2026 WineExplorer contributors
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
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, see <https://www.gnu.org/licenses/>.
 */

#ifndef __WINE_SERVER_WEX_PROTECT_H
#define __WINE_SERVER_WEX_PROTECT_H

struct token;

/* The secret of TOKEN's user (user scope) or of the machine, from this server's own store: its record WANT_ID, or the
 * current one (made when MAKE and there is none) when WANT_ID is NULL. STATUS_NOT_IMPLEMENTED when another server
 * answers for it (the machine in a user's server; a user's SID in session 0). DPAPI_SECRETS.md 4.1, 4.2. */
extern unsigned int wex_protect_secret( struct token *token, unsigned int scope, int make, const unsigned char *want_id,
                                        unsigned char id[16], unsigned char secret[32] );

#endif /* __WINE_SERVER_WEX_PROTECT_H */

/*
 * Small secrets kept by the server: hashing, random bytes, private files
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

#ifndef __WINE_SERVER_WEX_SECRET_H
#define __WINE_SERVER_WEX_SECRET_H

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

/* SHA-256 (FIPS 180-4) */
struct wex_sha256
{
    uint32_t h[8];
    uint64_t len;
    unsigned char buf[64];
    unsigned int used;
};

extern void wex_sha256_init( struct wex_sha256 *ctx );
extern void wex_sha256_update( struct wex_sha256 *ctx, const void *data, size_t size );
extern void wex_sha256_final( struct wex_sha256 *ctx, unsigned char out[32] );

/* HMAC-SHA256 (RFC 2104) of the concatenation a || b, with a key of at most 64 bytes */
extern void wex_hmac_sha256( const unsigned char *key, size_t key_len, const void *a, size_t a_len,
                             const void *b, size_t b_len, unsigned char out[32] );

/* constant-time comparison */
extern int wex_secret_equal( const void *a, const void *b, size_t size );

/* wipe memory the compiler must not drop */
extern void wex_secret_wipe( void *ptr, size_t size );

/* SIZE bytes from the kernel's random source (getrandom, else /dev/urandom); 0 on failure */
extern int wex_random( void *buffer, size_t size );

/* A private file of this server's uid in the folder DIR_FD: read exactly SIZE bytes (min_size..size when MIN_SIZE is
 * not 0, returning the size read). The file must be a regular file owned by getuid() with no group or other bits.
 * Returns the size read, 0 when the file does not exist (errno ENOENT), -1 for anything else (errno set; EBADMSG for
 * a file that fails the checks). */
extern ssize_t wex_secret_read( int dir_fd, const char *name, void *buffer, size_t min_size, size_t size );

/* Create NAME in DIR_FD atomically with DATA (C4): a temporary file in the same folder is written and synced, then
 * linked onto the name; an existing name is never replaced. Returns 1 when this call created it, 0 when the name
 * existed already (the caller reads the winner's), -1 on error (errno set). */
extern int wex_secret_create( int dir_fd, const char *name, const void *data, size_t size );

/* Replace NAME in DIR_FD atomically with DATA (a temporary file renamed over it); the caller holds the folder lock. */
extern int wex_secret_replace( int dir_fd, const char *name, const void *data, size_t size );

/* Open (and create with mode 0700 when CREATE) the folder PATH below DIR_FD, one component at a time without
 * following links; each component created here is 0700. Returns the folder's descriptor or -1. */
extern int wex_secret_open_dir( int dir_fd, const char *path, int create );

#endif /* __WINE_SERVER_WEX_SECRET_H */

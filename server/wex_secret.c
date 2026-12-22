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

/*
 * Shared by the stored descriptors' machine key (stored_sd.c, wexsd.key) and the CryptProtectData secrets
 * (wex_protect.c; WineExplorer docs/DPAPI_SECRETS.md 4.1, C4: atomic creation).
 */

#include "config.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef HAVE_SYS_RANDOM_H
# include <sys/random.h>
#endif

#include "wex_secret.h"

static const uint32_t sha256_k[64] =
{
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
};

#define ROR32(x, n) (((x) >> (n)) | ((x) << (32 - (n))))

static void sha256_block( struct wex_sha256 *ctx, const unsigned char *p )
{
    uint32_t w[64], a, b, c, d, e, f, g, h, t1, t2;
    unsigned int i;

    for (i = 0; i < 16; i++)
        w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
    for (i = 16; i < 64; i++)
    {
        uint32_t s0 = ROR32( w[i - 15], 7 ) ^ ROR32( w[i - 15], 18 ) ^ (w[i - 15] >> 3);
        uint32_t s1 = ROR32( w[i - 2], 17 ) ^ ROR32( w[i - 2], 19 ) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    a = ctx->h[0]; b = ctx->h[1]; c = ctx->h[2]; d = ctx->h[3];
    e = ctx->h[4]; f = ctx->h[5]; g = ctx->h[6]; h = ctx->h[7];
    for (i = 0; i < 64; i++)
    {
        t1 = h + (ROR32( e, 6 ) ^ ROR32( e, 11 ) ^ ROR32( e, 25 )) + ((e & f) ^ (~e & g)) + sha256_k[i] + w[i];
        t2 = (ROR32( a, 2 ) ^ ROR32( a, 13 ) ^ ROR32( a, 22 )) + ((a & b) ^ (a & c) ^ (b & c));
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    ctx->h[0] += a; ctx->h[1] += b; ctx->h[2] += c; ctx->h[3] += d;
    ctx->h[4] += e; ctx->h[5] += f; ctx->h[6] += g; ctx->h[7] += h;
}

void wex_sha256_init( struct wex_sha256 *ctx )
{
    static const uint32_t init[8] =
        { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };

    memcpy( ctx->h, init, sizeof(init) );
    ctx->len = 0;
    ctx->used = 0;
}

void wex_sha256_update( struct wex_sha256 *ctx, const void *data, size_t size )
{
    const unsigned char *p = data;

    ctx->len += size;
    while (size)
    {
        unsigned int n = 64 - ctx->used;

        if (n > size) n = size;
        memcpy( ctx->buf + ctx->used, p, n );
        ctx->used += n;
        p += n;
        size -= n;
        if (ctx->used == 64)
        {
            sha256_block( ctx, ctx->buf );
            ctx->used = 0;
        }
    }
}

void wex_sha256_final( struct wex_sha256 *ctx, unsigned char out[32] )
{
    uint64_t bits = ctx->len * 8;
    unsigned char pad = 0x80, zero = 0, len[8];
    unsigned int i;

    wex_sha256_update( ctx, &pad, 1 );
    while (ctx->used != 56) wex_sha256_update( ctx, &zero, 1 );
    for (i = 0; i < 8; i++) len[i] = bits >> (56 - 8 * i);
    wex_sha256_update( ctx, len, 8 );
    for (i = 0; i < 8; i++)
    {
        out[4 * i]     = ctx->h[i] >> 24;
        out[4 * i + 1] = ctx->h[i] >> 16;
        out[4 * i + 2] = ctx->h[i] >> 8;
        out[4 * i + 3] = ctx->h[i];
    }
    wex_secret_wipe( ctx, sizeof(*ctx) );
}

void wex_hmac_sha256( const unsigned char *key, size_t key_len, const void *a, size_t a_len,
                      const void *b, size_t b_len, unsigned char out[32] )
{
    unsigned char pad[64], inner[32];
    struct wex_sha256 ctx;
    unsigned int i;

    if (key_len > sizeof(pad)) key_len = sizeof(pad);  /* callers pass 32 bytes; longer keys are not used */
    memset( pad, 0x36, sizeof(pad) );
    for (i = 0; i < key_len; i++) pad[i] ^= key[i];
    wex_sha256_init( &ctx );
    wex_sha256_update( &ctx, pad, sizeof(pad) );
    if (a_len) wex_sha256_update( &ctx, a, a_len );
    if (b_len) wex_sha256_update( &ctx, b, b_len );
    wex_sha256_final( &ctx, inner );

    memset( pad, 0x5c, sizeof(pad) );
    for (i = 0; i < key_len; i++) pad[i] ^= key[i];
    wex_sha256_init( &ctx );
    wex_sha256_update( &ctx, pad, sizeof(pad) );
    wex_sha256_update( &ctx, inner, sizeof(inner) );
    wex_sha256_final( &ctx, out );
    wex_secret_wipe( pad, sizeof(pad) );
    wex_secret_wipe( inner, sizeof(inner) );
}

int wex_secret_equal( const void *a, const void *b, size_t size )
{
    const volatile unsigned char *x = a, *y = b;
    unsigned char diff = 0;
    size_t i;

    for (i = 0; i < size; i++) diff |= x[i] ^ y[i];
    return !diff;
}

void wex_secret_wipe( void *ptr, size_t size )
{
    volatile unsigned char *p = ptr;

    while (size--) *p++ = 0;
}

int wex_random( void *buffer, size_t size )
{
    unsigned char *p = buffer;
    ssize_t ret;
    int fd;

#ifdef HAVE_GETRANDOM
    while (size)
    {
        if ((ret = getrandom( p, size, 0 )) < 0)
        {
            if (errno == EINTR) continue;
            break;
        }
        p += ret;
        size -= ret;
    }
    if (!size) return 1;
#endif
    if ((fd = open( "/dev/urandom", O_RDONLY | O_CLOEXEC )) == -1) return 0;
    while (size)
    {
        if ((ret = read( fd, p, size )) <= 0)
        {
            if (ret < 0 && errno == EINTR) continue;
            break;
        }
        p += ret;
        size -= ret;
    }
    close( fd );
    return !size;
}

ssize_t wex_secret_read( int dir_fd, const char *name, void *buffer, size_t min_size, size_t size )
{
    struct stat st;
    ssize_t ret;
    int fd;

    if ((fd = openat( dir_fd, name, O_RDONLY | O_NOFOLLOW | O_CLOEXEC )) == -1)
        return errno == ENOENT ? 0 : -1;
    if (!min_size) min_size = size;
    if (fstat( fd, &st ) || !S_ISREG( st.st_mode ) || st.st_uid != getuid() || (st.st_mode & 077) ||
        st.st_size < (off_t)min_size || st.st_size > (off_t)size)
    {
        close( fd );
        errno = EBADMSG;
        return -1;
    }
    ret = pread( fd, buffer, st.st_size, 0 );
    close( fd );
    if (ret != st.st_size)
    {
        if (ret > 0) wex_secret_wipe( buffer, ret );
        errno = EBADMSG;
        return -1;
    }
    return ret;
}

/* a new temporary file in DIR_FD holding DATA, synced; its name in TMP */
static int write_temp( int dir_fd, char tmp[32], const void *data, size_t size )
{
    unsigned char rnd[8];
    unsigned int i;
    int fd, ok;

    if (!wex_random( rnd, sizeof(rnd) )) { errno = EIO; return -1; }
    strcpy( tmp, ".tmp-" );
    for (i = 0; i < sizeof(rnd); i++) sprintf( tmp + 5 + 2 * i, "%02x", rnd[i] );
    if ((fd = openat( dir_fd, tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600 )) == -1) return -1;
    ok = write( fd, data, size ) == (ssize_t)size && !fsync( fd );
    close( fd );
    if (!ok)
    {
        unlinkat( dir_fd, tmp, 0 );
        errno = EIO;
        return -1;
    }
    return 0;
}

int wex_secret_create( int dir_fd, const char *name, const void *data, size_t size )
{
    char tmp[32];
    int ret, err;

    if (write_temp( dir_fd, tmp, data, size )) return -1;
    ret = linkat( dir_fd, tmp, dir_fd, name, 0 );
    err = errno;
    unlinkat( dir_fd, tmp, 0 );
    if (!ret)
    {
        fsync( dir_fd );
        return 1;
    }
    if (err == EEXIST) return 0;
    errno = err;
    return -1;
}

int wex_secret_replace( int dir_fd, const char *name, const void *data, size_t size )
{
    char tmp[32];

    if (write_temp( dir_fd, tmp, data, size )) return -1;
    if (renameat( dir_fd, tmp, dir_fd, name ))
    {
        int err = errno;
        unlinkat( dir_fd, tmp, 0 );
        errno = err;
        return -1;
    }
    fsync( dir_fd );
    return 0;
}

int wex_secret_open_dir( int dir_fd, const char *path, int create )
{
    char part[256];
    const char *p = path, *end;
    int fd = dup( dir_fd ), next;

    if (fd == -1) return -1;
    while (*p)
    {
        size_t len;

        if (*p == '/') { p++; continue; }
        if (!(end = strchr( p, '/' ))) end = p + strlen( p );
        if ((len = end - p) >= sizeof(part) || (len == 2 && p[0] == '.' && p[1] == '.'))
        {
            close( fd );
            errno = EINVAL;
            return -1;
        }
        memcpy( part, p, len );
        part[len] = 0;
        next = openat( fd, part, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC );
        if (next == -1 && errno == ENOENT && create)
        {
            if (mkdirat( fd, part, 0700 ) && errno != EEXIST) { close( fd ); return -1; }
            next = openat( fd, part, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC );
        }
        close( fd );
        if (next == -1) return -1;
        fd = next;
        p = end;
    }
    {
        /* the folder that holds secrets: this account's, and nobody else may add or replace a file in it */
        struct stat st;

        if (fstat( fd, &st ) || st.st_uid != getuid() || (st.st_mode & (S_IWGRP | S_IWOTH)))
        {
            fprintf( stderr, "wineserver: the secrets folder %s is not this account's alone; it is not used\n", path );
            close( fd );
            errno = EACCES;
            return -1;
        }
    }
    return fd;
}

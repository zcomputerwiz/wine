/*
 * Stored file descriptors: the descriptor a file or directory was created or set with, kept for read-back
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
 * WineExplorer docs/STORED_FILE_DESCRIPTORS.md (WO-B, BWO-1), steps 1 and 2. The design follows Samba's vfs_acl_xattr
 * (a versioned blob in an xattr, bound to the underlying permissions, falling back to the descriptor made from them);
 * no Samba code is used.
 *
 * Wine has no stored descriptor for files: the server makes one from the Unix mode (mode_to_sd) whenever it is
 * queried, and access is decided by the mode. This keeps, in the user.WINESD attribute, the descriptor a file was
 * created or set with, and returns it to a query instead of the made one. It is used for read-back and for inheritance
 * at creation only: the access check and the open path never read it, and obj->sd (what check_object_access sees)
 * stays the descriptor made from the mode. One exception, and no other: an open that the mode has already refused and
 * that asks for nothing but READ_CONTROL and WRITE_DAC (B300, file_owner_rights, docs/OWNER_RIGHTS_FILES.md).
 *
 * Each server uses it for the files and directories owned by its own Unix user: session 0's for the machine account's,
 * a user's server for the user's (step 3). The blob is bound to the inode (the file system, ino, uid, gid and permission
 * bits) and carries an HMAC-SHA256 with the key of the server's prefix (wexsd.key next to system.reg, 0600): session 0's
 * is the machine key, a user's the user key. Any mismatch, an unknown version, a bad MAC, a missing key or a file system
 * without user xattrs means "no stored descriptor", never an error: the caller falls back to the descriptor made from
 * the mode. In a user's server the mode of a new entry is made as before; the inherited descriptor is only kept.
 *
 * Version 2 names the file system by f_fsid (fstatfs), which survives a remount and another device number (measured on
 * ext4 and btrfs); version 1 used st_dev. Version 1 is still read.
 */

#include "config.h"

#include <dirent.h>
#include <errno.h>
#include <grp.h>
#include <pwd.h>
#include <limits.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef HAVE_SYS_VFS_H
# include <sys/vfs.h>
#endif
#ifdef HAVE_SYS_STATFS_H
# include <sys/statfs.h>
#endif
#ifdef HAVE_SYS_XATTR_H
# include <sys/xattr.h>
#endif

#include "ntstatus.h"
#include "windef.h"
#include "winternl.h"

#include "file.h"
#include "object.h"
#include "process.h"
#include "thread.h"
#include "request.h"
#include "security.h"
#include "session0.h"
#include "sysrun.h"
#include "accounts.h"

#define STORED_SD_XATTR     "user.WINESD"
#define STORED_SD_KEY_FILE  "wexsd.key"
#define STORED_SD_VERSION   2  /* written; 1 (st_dev in the binding) is still read */
#define STORED_SD_HASH_HMAC_SHA256 1
#define STORED_SD_MAX       65536  /* the largest descriptor kept (Samba reads up to 64 KiB too) */
#define STORED_SD_WARN_PER_MINUTE 10

struct stored_sd_header
{
    char     magic[4];      /* "WXSD" */
    uint8_t  version;       /* STORED_SD_VERSION */
    uint8_t  hash_type;     /* STORED_SD_HASH_HMAC_SHA256 */
    uint16_t flags;         /* 0 */
    uint64_t dev;           /* the binding: the inode the descriptor was written for (version 2: f_fsid) */
    uint64_t ino;
    uint32_t uid;
    uint32_t gid;
    uint32_t perm;          /* st_mode & 07777 when written */
    uint32_t sd_len;        /* the descriptor that follows */
    uint8_t  mac[32];       /* HMAC-SHA256 over this header (mac zeroed) and the descriptor */
};

/* SHA-256 (FIPS 180-4) and HMAC (RFC 2104) */

struct sha256
{
    uint32_t h[8];
    uint64_t len;
    unsigned char buf[64];
    unsigned int used;
};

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

static void sha256_block( struct sha256 *ctx, const unsigned char *p )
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

static void sha256_init( struct sha256 *ctx )
{
    static const uint32_t init[8] =
        { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };

    memcpy( ctx->h, init, sizeof(init) );
    ctx->len = 0;
    ctx->used = 0;
}

static void sha256_update( struct sha256 *ctx, const void *data, size_t size )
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

static void sha256_final( struct sha256 *ctx, unsigned char out[32] )
{
    uint64_t bits = ctx->len * 8;
    unsigned char pad = 0x80, zero = 0, len[8];
    unsigned int i;

    sha256_update( ctx, &pad, 1 );
    while (ctx->used != 56) sha256_update( ctx, &zero, 1 );
    for (i = 0; i < 8; i++) len[i] = bits >> (56 - 8 * i);
    sha256_update( ctx, len, 8 );
    for (i = 0; i < 8; i++)
    {
        out[4 * i]     = ctx->h[i] >> 24;
        out[4 * i + 1] = ctx->h[i] >> 16;
        out[4 * i + 2] = ctx->h[i] >> 8;
        out[4 * i + 3] = ctx->h[i];
    }
}

static unsigned char machine_key[32];
static int key_state;  /* 0 not loaded yet, 1 loaded, -1 none (not session 0, or no usable key) */

static void hmac_sha256( const void *a, size_t a_len, const void *b, size_t b_len, unsigned char out[32] )
{
    unsigned char pad[64], inner[32];
    struct sha256 ctx;
    unsigned int i;

    memset( pad, 0x36, sizeof(pad) );
    for (i = 0; i < sizeof(machine_key); i++) pad[i] ^= machine_key[i];
    sha256_init( &ctx );
    sha256_update( &ctx, pad, sizeof(pad) );
    sha256_update( &ctx, a, a_len );
    sha256_update( &ctx, b, b_len );
    sha256_final( &ctx, inner );

    memset( pad, 0x5c, sizeof(pad) );
    for (i = 0; i < sizeof(machine_key); i++) pad[i] ^= machine_key[i];
    sha256_init( &ctx );
    sha256_update( &ctx, pad, sizeof(pad) );
    sha256_update( &ctx, inner, sizeof(inner) );
    sha256_final( &ctx, out );
}

static int mac_equal( const unsigned char *a, const unsigned char *b )
{
    unsigned char diff = 0;
    unsigned int i;

    for (i = 0; i < 32; i++) diff |= a[i] ^ b[i];
    return !diff;
}

/* rate-limited across inodes, so that restoring many files cannot flood the log (session 0's stderr is the journal) */
static void stored_sd_warn( const char *what, const struct stat *st )
{
    static timeout_t window;
    static unsigned int count, dropped;
    timeout_t now = monotonic_counter();

    if (now - window >= 60 * (timeout_t)TICKS_PER_SEC)
    {
        if (dropped) fprintf( stderr, "wineserver: stored descriptors: %u more warnings in the last minute\n", dropped );
        window = now;
        count = dropped = 0;
    }
    if (count++ >= STORED_SD_WARN_PER_MINUTE) { dropped++; return; }
    if (st) fprintf( stderr, "wineserver: stored descriptor of inode %llu ignored: %s\n",
                     (unsigned long long)st->st_ino, what );
    else fprintf( stderr, "wineserver: stored descriptors: %s\n", what );
}

static int read_random( void *buffer, size_t size )
{
    int fd = open( "/dev/urandom", O_RDONLY | O_CLOEXEC );
    ssize_t ret;

    if (fd == -1) return 0;
    ret = read( fd, buffer, size );
    close( fd );
    return ret == (ssize_t)size;
}

/* the key of this server's prefix (session 0: the machine key; a user's server: the user key), created on first use;
 * anything unexpected disables the feature and is said once. A lost or new key makes every stored descriptor count as
 * missing: nothing fails, sandboxed programs lose what was granted to them */
static dev_t key_dev;  /* the key's inode (step 3: refused to confined tokens) */
static ino_t key_ino;

static int load_key(void)
{
    struct stat st;
    int fd;

    if (key_state) return key_state > 0;
    key_state = -1;
    if (config_dir_fd == -1) return 0;

    fd = openat( config_dir_fd, STORED_SD_KEY_FILE, O_RDONLY | O_NOFOLLOW | O_CLOEXEC );
    if (fd == -1 && errno == ENOENT)
    {
        unsigned char key[32];

        if (!read_random( key, sizeof(key) )) { stored_sd_warn( "no random source for the key", NULL ); return 0; }
        fd = openat( config_dir_fd, STORED_SD_KEY_FILE, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600 );
        if (fd != -1)
        {
            int ok = write( fd, key, sizeof(key) ) == sizeof(key) && !fsync( fd );
            close( fd );
            if (!ok) unlinkat( config_dir_fd, STORED_SD_KEY_FILE, 0 );
        }
        memset( key, 0, sizeof(key) );
        fd = openat( config_dir_fd, STORED_SD_KEY_FILE, O_RDONLY | O_NOFOLLOW | O_CLOEXEC );
    }
    if (fd == -1) { stored_sd_warn( "the key cannot be opened", NULL ); return 0; }
    if (fstat( fd, &st ) || !S_ISREG( st.st_mode ) || st.st_uid != getuid() || (st.st_mode & 077) ||
        st.st_size != sizeof(machine_key) || read( fd, machine_key, sizeof(machine_key) ) != sizeof(machine_key))
    {
        close( fd );
        memset( machine_key, 0, sizeof(machine_key) );
        stored_sd_warn( "the key is not a private 32-byte file of this account", NULL );
        return 0;
    }
    close( fd );
    key_dev = st.st_dev;
    key_ino = st.st_ino;
    key_state = 1;
    return 1;
}

/* step 3: the key's inode, by any name, which no confined token may open, delete or replace whatever its mode says (Wine's
 * Z: drive reaches every path) */
int stored_sd_is_key( const struct stat *st )
{
    return load_key() && st->st_dev == key_dev && st->st_ino == key_ino;
}

/* step 3: the key's name in the prefix, which no confined token may make, or rename or link something onto (it would
 * be a key of its own) */
int stored_sd_is_key_name( int dir_fd, const char *leaf )
{
    struct stat st_dir, st_config;

    if (!leaf || strcmp( leaf, STORED_SD_KEY_FILE ) || config_dir_fd == -1) return 0;
    if (fstat( dir_fd, &st_dir ) || fstat( config_dir_fd, &st_config )) return 1;  /* unsure: refused */
    return st_dir.st_dev == st_config.st_dev && st_dir.st_ino == st_config.st_ino;
}

/* only the server's own files and directories (session 0: the machine account's; a user's server: the user's) */
static int stored_sd_applies( const struct stat *st )
{
    return (S_ISREG( st->st_mode ) || S_ISDIR( st->st_mode )) && st->st_uid == getuid() && load_key();
}

static data_size_t sd_size( const struct security_descriptor *sd )
{
    return sizeof(*sd) + sd->owner_len + sd->group_len + sd->sacl_len + sd->dacl_len;
}

/* the file system in the binding: version 1 st_dev; version 2 f_fsid, which ext4 and btrfs make from the file system's
 * UUID (others from the device number), or st_dev where it is 0 or unknown */
static uint64_t binding_fs( int unix_fd, const struct stat *st, int version )
{
#if defined(HAVE_SYS_VFS_H) || defined(HAVE_SYS_STATFS_H)
    struct statfs sfs;
    uint64_t id = 0;

    if (version >= 2 && !fstatfs( unix_fd, &sfs ))
    {
        memcpy( &id, &sfs.f_fsid, sizeof(id) < sizeof(sfs.f_fsid) ? sizeof(id) : sizeof(sfs.f_fsid) );
        if (id) return id;
    }
#endif
    return st->st_dev;
}

static void fill_header( struct stored_sd_header *hdr, const struct stat *st, data_size_t len, int version, uint64_t fs )
{
    memset( hdr, 0, sizeof(*hdr) );
    memcpy( hdr->magic, "WXSD", 4 );
    hdr->version = version;
    hdr->hash_type = STORED_SD_HASH_HMAC_SHA256;
    hdr->dev = fs;
    hdr->ino = st->st_ino;
    hdr->uid = st->st_uid;
    hdr->gid = st->st_gid;
    hdr->perm = st->st_mode & 07777;
    hdr->sd_len = len;
}

/* the attribute of an open file, also through a descriptor opened for the owner's rights only (B300, path_fd_name) */
static int get_attr( int unix_fd, void *value, size_t size )
{
    char name[32];
    const char *path = path_fd_name( unix_fd, name );

    return path ? xattr_get( path, STORED_SD_XATTR, value, size ) : xattr_fget( unix_fd, STORED_SD_XATTR, value, size );
}

static int set_attr( int unix_fd, const void *value, size_t size )
{
#if defined(HAVE_SYS_XATTR_H) && defined(__linux__)
    char name[32];
    const char *path = path_fd_name( unix_fd, name );

    if (path) return setxattr( path, STORED_SD_XATTR, value, size, 0 );
#endif
    return xattr_fset( unix_fd, STORED_SD_XATTR, value, size );
}

static int remove_attr( int unix_fd )
{
#if defined(HAVE_SYS_XATTR_H) && defined(__linux__)
    char name[32];
    const char *path = path_fd_name( unix_fd, name );

    if (path) return removexattr( path, STORED_SD_XATTR );
#endif
    return xattr_fremove( unix_fd, STORED_SD_XATTR );
}

/* whether the file has the attribute; the names can be listed whatever the mode is */
static int has_stored_sd( int unix_fd )
{
#if defined(HAVE_SYS_XATTR_H) && defined(__linux__)
    char names[1024], name[32], *p;
    const char *path = path_fd_name( unix_fd, name );
    ssize_t len = path ? listxattr( path, names, sizeof(names) ) : flistxattr( unix_fd, names, sizeof(names) );

    if (len == -1) return errno == ERANGE;  /* a long list: let the read find out */
    for (p = names; p < names + len; p += strlen( p ) + 1) if (!strcmp( p, STORED_SD_XATTR )) return 1;
#endif
    return 0;
}

static struct security_descriptor *last_read;  /* the descriptor returned by the last stored_sd_get */

static const struct security_descriptor *read_stored_sd( int unix_fd, struct stat *st, int check_mac );
static struct acl *label_acl( unsigned int rid, unsigned char flags, unsigned int policy );
static struct security_descriptor *with_mode_dacl( const struct security_descriptor *sd, const struct stat *st );

/* step 3, THE reader of a file's access ACL, also through an O_PATH descriptor (fgetxattr fails there with EBADF), as
 * get_attr reads the descriptor: its length when it has one (size 0: only the length), 0 when it has none (ENODATA,
 * ENOTSUP), -1 when that is not known (any other error, or an empty value). Not known is never "none" */
static int get_access_acl( int unix_fd, void *buf, size_t size )
{
    char name[32];
    const char *path = path_fd_name( unix_fd, name );
    int len = path ? xattr_get( path, "system.posix_acl_access", buf, size )
                   : xattr_fget( unix_fd, "system.posix_acl_access", buf, size );

    if (len > 0) return len;
    if (len < 0 && (errno == ENODATA || errno == ENOTSUP)) return 0;
    return -1;
}

/* step 3: the POSIX ACL of a file lets nobody write but its owner and the system group: no named user, others without
 * write, the owning group and named groups with write only when that group is the system group. 1 with no ACL */
static int acl_writers_trusted( int unix_fd, const struct stat *st, gid_t system )
{
    struct { uint16_t tag, perm; uint32_t id; } entry;
    unsigned char buf[1024];
    int len, i;

    if (!(len = get_access_acl( unix_fd, buf, sizeof(buf) ))) return 1;
    if (len < 4 || (len - 4) % sizeof(entry)) return 0;  /* not known (-1) or not an ACL: not trusted */
    for (i = 4; i < len; i += sizeof(entry))
    {
        memcpy( &entry, buf + i, sizeof(entry) );
        switch (entry.tag)
        {
        case 0x01: break;                                              /* the owner */
        case 0x02: return 0;                                           /* a named user */
        case 0x04: if ((entry.perm & 2) && st->st_gid != system) return 0; break;  /* the owning group */
        case 0x08: if ((entry.perm & 2) && entry.id != system) return 0; break;   /* a named group */
        case 0x10: break;                                              /* the mask grants nothing by itself */
        case 0x20: if (entry.perm & 2) return 0; break;                /* others */
        default: return 0;
        }
    }
    return 1;
}

/* step 3, trust by ownership (docs/STORED_FILE_DESCRIPTORS.md): a user's server takes the stored descriptor of a file of
 * session 0's account without the MAC, which it cannot check, when the user cannot have written it. Linux lets a process
 * set a user. attribute only with write permission on the inode, as its owner or with CAP_FOWNER. So: the file is session
 * 0's account's; this server's user is not root and the user's ACCOUNT is not in the system group (the group database:
 * the launcher starts this server with the system group as its saved group, which says nothing about the user's
 * programs); only the owner and the system group may write it (mode, or the POSIX ACL). Members of the system group are
 * elevated programs and session 0. */
static int trusted_by_ownership( int unix_fd, const struct stat *st )
{
    static int account_state;  /* 0 unknown, 1 not a member, -1 a member or unknown */
    gid_t system = sysrun_group();

    /* the owner: root, admins_user (elevated programs' files, setup's) or session 0's account, on a volume of this system
     * (measured on an installed 1274: the machine root's folders and files are admins_user's, its builtin modules links
     * to root's files); the user's own account must be none of them */
    if (session0_server || !sysrun_active || sysrun_is_trusted_owner( getuid() )) return 0;
    if (!S_ISREG( st->st_mode ) && !S_ISDIR( st->st_mode )) return 0;
    if (!sysrun_owner_says_system( unix_fd, st )) return 0;
    if (!account_state)
    {
        struct passwd *pw = getpwuid( getuid() );

        account_state = pw && !account_in_group( pw->pw_name, pw->pw_gid, system ) ? 1 : -1;
        if (account_state < 0)
            stored_sd_warn( "the user is in the system group: machine files are not trusted by ownership", NULL );
    }
    if (account_state < 0) return 0;
    if (st->st_mode & S_IWOTH) return 0;
    if ((st->st_mode & S_IWGRP) && st->st_gid != system) return 0;
    return acl_writers_trusted( unix_fd, st, system );
}

/* the stored descriptor of a machine file trusted by ownership: no MAC, the binding exact, version 1 or 2 */
static const struct security_descriptor *stored_sd_get_trusted( int unix_fd, struct stat *st )
{
    free( last_read );
    last_read = NULL;
    if (unix_fd == -1 || !trusted_by_ownership( unix_fd, st )) return NULL;
    return read_stored_sd( unix_fd, st, 0 );
}

/* the stored descriptor of an open file, if there is a valid one; valid until the next call. st gets the file's mode
 * when an interrupted change is finished here (interrupted_mode). */
const struct security_descriptor *stored_sd_get( int unix_fd, struct stat *st )
{
    const struct security_descriptor *ret;
    mode_t mode = st->st_mode & 07777;
    int lent = 0;

    free( last_read );
    last_read = NULL;
    if (unix_fd == -1) return NULL;
    if (!stored_sd_applies( st )) return stored_sd_get_trusted( unix_fd, st );  /* step 3: machine files */

    /* B292: Linux lets even the owner read a user attribute only with the owner's read bit. A file of session 0 that
     * has a stored descriptor and not that bit (an empty DACL) gets it for the read. */
    if (!(mode & S_IRUSR))
    {
        if (!has_stored_sd( unix_fd )) return NULL;
        lent = !sysrun_fchmod( unix_fd, mode | S_IRUSR );
    }
    ret = read_stored_sd( unix_fd, st, 1 );
    if ((lent || (st->st_mode & 07777) != mode) && sysrun_fchmod( unix_fd, st->st_mode & 07777 ) == -1)
    {
        stored_sd_warn( "the mode cannot be set back", st );
        fstat( unix_fd, st );
        return NULL;  /* not the mode the descriptor was written for */
    }
    return ret;
}

/* B292: a server killed while it lent a file the owner's read or write bit leaves that one bit behind. ntdll clears the
 * read-only attribute by adding both, which adds the write bit alone to a file that has the read bit: neither is taken for
 * a leftover, so a write bit left on a file the owner may read is not recognized. Any other difference than a leftover
 * leaves the descriptor ignored. */
static int interrupted_mode( const struct stored_sd_header *hdr, const struct stat *st )
{
    mode_t now = st->st_mode & 07777, extra = now & ~hdr->perm;

    if (hdr->perm & ~now) return 0;
    return extra == S_IRUSR || (extra == S_IWUSR && !(hdr->perm & S_IRUSR));
}

static const struct security_descriptor *read_stored_sd( int unix_fd, struct stat *st, int check_mac )
{
    struct stored_sd_header hdr, expect;
    unsigned char mac[32], *blob;
    struct security_descriptor *sd;
    int len;

    len = get_attr( unix_fd, NULL, 0 );  /* the size; usually ENODATA, one call */
    if (len < 0)
    {
        if (errno != ENODATA && errno != ENOTSUP && errno != ENOSYS) stored_sd_warn( "unreadable", st );
        return NULL;  /* missing, no xattr support: the made descriptor */
    }
    if ((size_t)len > sizeof(hdr) + STORED_SD_MAX) { stored_sd_warn( "too large", st ); return NULL; }
    if (!(blob = malloc( len ? len : 1 ))) return NULL;
    if (get_attr( unix_fd, blob, len ) != len) goto invalid;
    if ((size_t)len < sizeof(hdr)) goto invalid;
    memcpy( &hdr, blob, sizeof(hdr) );
    if (memcmp( hdr.magic, "WXSD", 4 ) || hdr.version < 1 || hdr.version > STORED_SD_VERSION ||
        hdr.hash_type != STORED_SD_HASH_HMAC_SHA256 || hdr.flags) goto invalid;  /* unknown version: ignored */
    if (hdr.sd_len != len - sizeof(hdr) || hdr.sd_len < sizeof(struct security_descriptor)) goto invalid;

    /* the binding: a copy (another inode), chown, chgrp or chmod since the descriptor was written */
    fill_header( &expect, st, hdr.sd_len, hdr.version, binding_fs( unix_fd, st, hdr.version ) );
    memcpy( expect.mac, hdr.mac, sizeof(expect.mac) );
    expect.perm = hdr.perm;  /* compared below, once the descriptor is known to be the server's own */
    if (memcmp( &hdr, &expect, sizeof(hdr) )) { stored_sd_warn( "the file changed since it was written", st ); goto ignored; }

    if (check_mac)
    {
        memset( expect.mac, 0, sizeof(expect.mac) );
        hmac_sha256( &expect, sizeof(expect), blob + sizeof(hdr), hdr.sd_len, mac );
        if (!mac_equal( mac, hdr.mac )) goto invalid;
    }

    sd = (struct security_descriptor *)(blob + sizeof(hdr));
    if (!sd_is_valid( sd, hdr.sd_len )) goto invalid;
    if (hdr.perm != (st->st_mode & 07777))
    {
        if (check_mac && interrupted_mode( &hdr, st ))
        {
            stored_sd_warn( "an interrupted change is finished", st );
            st->st_mode = (st->st_mode & ~07777) | hdr.perm;  /* set by the caller */
        }
        /* the write bits are the read-only attribute (ntdll takes them away and gives the owner's back, with fchmod in
         * the client, which the server does not see): on Windows the attribute leaves the DACL as it is, so the
         * descriptor stays valid. Any other change of the mode is the Linux owner's word and ends it */
        else if ((hdr.perm ^ st->st_mode) & 07777 & ~(S_IWUSR | S_IWGRP | S_IWOTH))
        {
            stored_sd_warn( "the file changed since it was written", st );
            goto ignored;
        }
    }
    if (!(last_read = malloc( hdr.sd_len ))) goto ignored;
    memcpy( last_read, sd, hdr.sd_len );
    free( blob );
    return last_read;

invalid:
    stored_sd_warn( "not a valid stored descriptor", st );
ignored:
    free( blob );
    return NULL;
}

/* B292: Linux lets even the owner write or remove a user attribute only with the owner's write bit, so a restrictive
 * mode must come after the attribute. A SetSecurity keeps that bit in its first chmod (this is the mode for it) and
 * stored_sd_store takes it away once the descriptor is written. */
mode_t stored_sd_first_mode( const struct stat *st, mode_t mode )
{
    return stored_sd_applies( st ) ? mode | S_IWUSR : mode;
}

/* write the blob, bound to the mode in st (the file may get that mode only afterwards) */
static int write_stored_sd( int unix_fd, const struct security_descriptor *sd, const struct stat *st )
{
    struct stored_sd_header *hdr;
    data_size_t len = sd_size( sd );
    unsigned char *blob;
    int ret;

    if (len > STORED_SD_MAX || !(blob = malloc( sizeof(*hdr) + len )))
    {
        stored_sd_warn( "a descriptor too large to keep", st );
        return 0;
    }
    hdr = (struct stored_sd_header *)blob;
    fill_header( hdr, st, len, STORED_SD_VERSION, binding_fs( unix_fd, st, STORED_SD_VERSION ) );
    memcpy( blob + sizeof(*hdr), sd, len );
    hmac_sha256( hdr, sizeof(*hdr), blob + sizeof(*hdr), len, hdr->mac );
    ret = !set_attr( unix_fd, blob, sizeof(*hdr) + len );
    if (!ret && errno != ENOTSUP && errno != ENOSYS) stored_sd_warn( "the attribute cannot be written", st );
    free( blob );
    return ret;
}

/* keep sd as the stored descriptor of an open file of session 0, or none when sd is NULL, and leave the file with the
 * permission bits of *final (NULL: those it has). A mode without the owner's write bit gets it for the write only: a
 * new file, whose mode came with its creation, and one that was locked before. When the descriptor cannot be written,
 * the one made from the mode is read back. Returns 0, with errno, when the mode cannot be set or an older descriptor
 * that can no longer be removed would still be taken for the file's: the change must then fail. */
int stored_sd_store( int unix_fd, const struct security_descriptor *sd, const mode_t *final )
{
    const mode_t perm = S_IRWXU | S_IRWXG | S_IRWXO;
    struct security_descriptor *completed = NULL;
    struct stat st;
    mode_t now, mode;
    int stale = 0, present = 0;

    if (unix_fd == -1 || fstat( unix_fd, &st ) || !stored_sd_applies( &st )) return 1;
    now = st.st_mode & 07777;
    mode = final ? (now & ~perm) | (*final & perm) : now;
    if (!(now & S_IWUSR) && !sysrun_fchmod( unix_fd, now | S_IWUSR )) now |= S_IWUSR;

    st.st_mode = (st.st_mode & ~07777) | mode;
    if (sd && (completed = with_mode_dacl( sd, &st ))) sd = completed;  /* a label alone */
    else if (sd && !sd_get_dacl( sd, &present ) && !present) sd = NULL;
    if (!sd || !write_stored_sd( unix_fd, sd, &st ))  /* an older one must not outlive the change */
        stale = remove_attr( unix_fd ) == -1 && errno != ENODATA && errno != ENOTSUP && errno != ENOSYS;
    free( completed );

    if (now != mode && sysrun_fchmod( unix_fd, mode ) == -1)
    {
        int err = errno;
        stored_sd_warn( "the mode cannot be set", &st );
        errno = err;
        return 0;
    }
    if (stale && stored_sd_get( unix_fd, &st ))  /* this may take the file back to the older one's mode */
    {
        stored_sd_warn( "an older descriptor cannot be removed", &st );
        errno = EACCES;
        return 0;
    }
    return 1;
}

/* before a SetSecurity: a copy of what a query reads back now (the stored descriptor, else the one made from the
 * mode), for stored_sd_after_set; NULL outside session 0's own files, at no cost */
struct security_descriptor *stored_sd_before_set( int unix_fd, struct stat *st,
                                                  const struct security_descriptor *made )
{
    const struct security_descriptor *stored;

    if (unix_fd == -1 || !stored_sd_applies( st )) return NULL;
    if ((stored = stored_sd_get( unix_fd, st ))) return memdup( stored, sd_size( stored ) );
    return made ? memdup( made, sd_size( made ) ) : NULL;
}

/* after a SetSecurity that the mode took: store the merged descriptor (as default_set_sd would make it) and give the
 * file its final mode; 0 with errno when that fails (stored_sd_store) */
int stored_sd_after_set( int unix_fd, const struct security_descriptor *before,
                         const struct security_descriptor *sd, unsigned int set_info, mode_t final )
{
    static const struct object_ops ops = { .type = &file_type };
    const unsigned int kept = OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION |
                              LABEL_SECURITY_INFORMATION;
    struct object tmp = { .ops = &ops };
    struct security_descriptor *packed;
    const struct sid *owner, *group;
    const struct acl *dacl;
    struct acl *labels;
    struct stat st;
    int present, ret;
    char *ptr;

    if (!(set_info & kept)) return 1;
    if (unix_fd == -1 || fstat( unix_fd, &st ) || !stored_sd_applies( &st )) return 1;
    if (before && !(tmp.sd = memdup( before, sd_size( before ) ))) goto failed;
    if (!set_sd_defaults_from_token( &tmp, sd, set_info & kept, current->process->token )) goto failed;

    /* kept: owner, group, DACL and of the SACL the mandatory label only (step 3) */
    owner = sd_get_owner( tmp.sd );
    group = sd_get_group( tmp.sd );
    dacl = sd_get_dacl( tmp.sd, &present );
    {
        unsigned int rid, policy;
        unsigned char flags;

        labels = sd_get_label( tmp.sd, &rid, &policy, &flags ) ? label_acl( rid, flags, policy ) : NULL;
    }
    if (!(packed = mem_alloc( sizeof(*packed) + tmp.sd->owner_len + tmp.sd->group_len +
                              (labels ? labels->size : 0) + tmp.sd->dacl_len )))
        goto failed;
    *packed = *tmp.sd;
    packed->control &= ~SE_SACL_PRESENT;
    packed->sacl_len = 0;
    if (labels)
    {
        packed->control |= SE_SACL_PRESENT;
        packed->sacl_len = labels->size;
    }
    ptr = (char *)(packed + 1);
    ptr = mem_append( ptr, owner, packed->owner_len );
    ptr = mem_append( ptr, group, packed->group_len );
    if (labels) ptr = mem_append( ptr, labels, labels->size );
    mem_append( ptr, dacl, packed->dacl_len );
    free( labels );
    ret = stored_sd_store( unix_fd, packed, &final );
    free( packed );
    free( tmp.sd );
    return ret;

failed:
    free( tmp.sd );
    return stored_sd_store( unix_fd, NULL, &final );
}

/* does a create of name need a stored descriptor: a disposition that can create, a key, and no entry yet */
static int parent_may_have_sd( int dir_fd, const char *name );

int stored_sd_create_wanted( int dir_fd, const char *name, unsigned int disposition, int have_sd )
{
    struct stat st;

    if (disposition == FILE_OPEN || disposition == FILE_OVERWRITE) return 0;
    if (!load_key()) return 0;
    if (!have_sd && !parent_may_have_sd( dir_fd, name )) return 0;  /* the usual case: one getxattr */
    if (!fstatat( dir_fd, name, &st, AT_SYMLINK_NOFOLLOW )) return 0;
    return errno == ENOENT;
}

static const struct sid creator_owner_sid = { SID_REVISION, 1, SECURITY_CREATOR_SID_AUTHORITY, { SECURITY_CREATOR_OWNER_RID } };
static const struct sid creator_group_sid = { SID_REVISION, 1, SECURITY_CREATOR_SID_AUTHORITY, { SECURITY_CREATOR_GROUP_RID } };

static struct security_descriptor *build_sd( unsigned int control, const struct sid *owner, const struct sid *group,
                                             const struct acl *dacl, const struct acl *sacl )
{
    struct security_descriptor *sd;
    char *ptr;

    if (!(sd = mem_alloc( sizeof(*sd) + sid_len( owner ) + sid_len( group ) + (sacl ? sacl->size : 0) +
                          (dacl ? dacl->size : 0) )))
        return NULL;
    sd->control = (control & ~(SE_SACL_PRESENT | SE_DACL_PRESENT)) | (sacl ? SE_SACL_PRESENT : 0) |
                  (dacl ? SE_DACL_PRESENT : 0);
    sd->owner_len = sid_len( owner );
    sd->group_len = sid_len( group );
    sd->sacl_len = sacl ? sacl->size : 0;
    sd->dacl_len = dacl ? dacl->size : 0;
    ptr = (char *)(sd + 1);
    ptr = mem_append( ptr, owner, sd->owner_len );
    ptr = mem_append( ptr, group, sd->group_len );
    if (sacl) ptr = mem_append( ptr, sacl, sacl->size );
    if (dacl) mem_append( ptr, dacl, dacl->size );
    return sd;
}

/* step 3: a descriptor that carries a label and no DACL (what is made in a folder whose label, and nothing else, is
 * inherited) takes its DACL from the mode, the one an ordinary check uses; NULL when sd has a DACL or on failure. A
 * descriptor without a DACL is never stored or judged by as it is: no DACL would grant everything */
static struct security_descriptor *with_mode_dacl( const struct security_descriptor *sd, const struct stat *st )
{
    struct security_descriptor *made, *ret;
    const struct acl *dacl, *sacl;
    int present = 0;

    sd_get_dacl( sd, &present );
    if (present) return NULL;  /* a NULL DACL is a DACL */
    if (!(made = mode_to_sd( st->st_mode, sd_get_owner( sd ), sd_get_group( sd ) ))) return NULL;
    dacl = sd_get_dacl( made, &present );
    if (!present || !dacl)
    {
        free( made );
        return NULL;
    }
    sacl = sd_get_sacl( sd, &present );
    ret = build_sd( SE_DACL_PRESENT, sd_get_owner( sd ), sd_get_group( sd ), dacl, present ? sacl : NULL );
    free( made );
    return ret;
}

/* step 3, mandatory labels: the only part of a SACL that is stored. A label ACE (type, flags, policy, the label SID) */
static struct acl *label_acl( unsigned int rid, unsigned char flags, unsigned int policy )
{
    struct sid sid = { SID_REVISION, 1, SECURITY_MANDATORY_LABEL_AUTHORITY, { rid } };
    struct acl *acl;
    struct ace *ace;
    size_t size = sizeof(*acl) + sizeof(*ace) + sid_len( &sid );

    if (!(acl = mem_alloc( size ))) return NULL;
    acl->revision = ACL_REVISION;
    acl->pad1 = 0;
    acl->size = size;
    acl->count = 1;
    acl->pad2 = 0;
    ace = (struct ace *)(acl + 1);
    ace->type = SYSTEM_MANDATORY_LABEL_ACE_TYPE;
    ace->flags = flags;
    ace->size = sizeof(*ace) + sid_len( &sid );
    ace->mask = policy;
    copy_sid( (struct sid *)(ace + 1), &sid );
    return acl;
}

/* the label ACE a new entry inherits from parent's SACL (object-inherit for a file, container-inherit for a folder, which
 * keeps the inherit flags unless no-propagate); NULL when none */
static struct acl *inherit_label( const struct security_descriptor *parent, int is_dir )
{
    const struct acl *sacl;
    const struct ace *ace;
    unsigned int i;
    int present;

    if (!parent || !(sacl = sd_get_sacl( parent, &present )) || !present) return NULL;
    for (i = 0, ace = ace_first( sacl ); i < sacl->count; i++, ace = ace_next( ace ))
    {
        const struct sid *sid = (const struct sid *)(ace + 1);
        unsigned char flags;

        if (ace->type != SYSTEM_MANDATORY_LABEL_ACE_TYPE || sid->sub_count != 1) continue;
        if (!(ace->flags & (is_dir ? CONTAINER_INHERIT_ACE : OBJECT_INHERIT_ACE))) continue;
        if (!is_dir || (ace->flags & NO_PROPAGATE_INHERIT_ACE)) flags = INHERITED_ACE;
        else flags = (ace->flags & (OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE)) | INHERITED_ACE;
        return label_acl( sid->sub_auth[0], flags, ace->mask );
    }
    return NULL;
}

/* step 3: what the label of the descriptor a confined token is judged by refuses a token of integrity integrity, as
 * token_access_check does for a label it finds; no label counts as Medium with no write up, as on Windows (measured on
 * Windows 11: a Low program may read a Medium file as its DACL says, not write, delete, change attributes or the
 * descriptor, or add to a folder). 0 at Medium and above */
unsigned int stored_sd_label_denied( const struct security_descriptor *sd, unsigned int integrity )
{
    unsigned int rid = SECURITY_MANDATORY_MEDIUM_RID, policy = SYSTEM_MANDATORY_LABEL_NO_WRITE_UP, denied;

    if (integrity >= SECURITY_MANDATORY_MEDIUM_RID) return 0;
    sd_get_label( sd, &rid, &policy, NULL );
    if (integrity >= rid) return 0;
    /* the rule of every object (label_policy_denied); measured on Windows 11: no write up refuses FILE_DELETE_CHILD too,
     * also on a file, and the generic rights that contain writing (this check may see them unmapped) */
    denied = label_policy_denied( policy, &file_type.mapping );
    if (denied & WRITE_DAC) denied |= FILE_DELETE_CHILD | GENERIC_WRITE | GENERIC_ALL;
    return denied;
}

/* step 3: a label set on a file may be at most the caller's own level, unless SeRelabelPrivilege is enabled (Windows 11,
 * measured: 1299, also for a Medium program setting High); only labels are kept of a SACL */
unsigned int stored_sd_check_label_set( const struct security_descriptor *sd, unsigned int set_info )
{
    struct token *token = current->token ? current->token : current->process->token;
    unsigned int rid, policy;

    if (!(set_info & LABEL_SECURITY_INFORMATION) || !sd_get_label( sd, &rid, &policy, NULL )) return STATUS_SUCCESS;
    if (!token_may_label( token, rid )) return STATUS_INVALID_LABEL;
    return STATUS_SUCCESS;
}

/* append an ACE (sid may replace the original's) when out is not NULL; returns its size */
static size_t put_ace( char *out, const struct ace *ace, unsigned char flags, unsigned int mask, const struct sid *sid )
{
    size_t size = sizeof(*ace) + sid_len( sid );

    if (out)
    {
        struct ace *dst = (struct ace *)out;
        dst->type = ace->type;
        dst->flags = flags;
        dst->size = size;
        dst->mask = mask;
        copy_sid( (struct sid *)(dst + 1), sid );
    }
    return size;
}

/* the ACEs a new child inherits from its parent's DACL (two passes: sizing, then filling) */
static size_t inherit_aces( const struct acl *dacl, int is_dir, const struct sid *owner, const struct sid *group,
                            char *out, unsigned int *count )
{
    const unsigned char inherit = OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE;
    const struct ace *ace;
    size_t size = 0;
    unsigned int i;

    *count = 0;
    for (i = 0, ace = ace_first( dacl ); i < dacl->count; i++, ace = ace_next( ace ))
    {
        const struct sid *sid = (const struct sid *)(ace + 1), *eff = sid;
        unsigned int mapped = map_ace_mask( &file_type, ace->mask );
        int creator = 0;

        if (ace->type != ACCESS_ALLOWED_ACE_TYPE && ace->type != ACCESS_DENIED_ACE_TYPE) continue;
        if (equal_sid( sid, &creator_owner_sid )) { eff = owner; creator = 1; }
        else if (equal_sid( sid, &creator_group_sid )) { eff = group; creator = 1; }

        if (!is_dir)
        {
            if (!(ace->flags & OBJECT_INHERIT_ACE)) continue;
            size += put_ace( out ? out + size : NULL, ace, INHERITED_ACE, mapped, eff );
            (*count)++;
        }
        else if (ace->flags & CONTAINER_INHERIT_ACE)
        {
            if ((ace->flags & NO_PROPAGATE_INHERIT_ACE) || creator || mapped != ace->mask)
            {
                /* the effective ACE for the child itself */
                size += put_ace( out ? out + size : NULL, ace, INHERITED_ACE, mapped, eff );
                (*count)++;
                if (ace->flags & NO_PROPAGATE_INHERIT_ACE) continue;
                /* CREATOR OWNER / GROUP, and a mask that the mapping changes (BXSRV-1, measured on Windows 11): also
                 * kept as it is, inherit-only, for the child's own children */
                size += put_ace( out ? out + size : NULL, ace,
                                 (ace->flags & inherit) | INHERIT_ONLY_ACE | INHERITED_ACE, ace->mask, sid );
                (*count)++;
            }
            else
            {
                size += put_ace( out ? out + size : NULL, ace, (ace->flags & inherit) | INHERITED_ACE, mapped, sid );
                (*count)++;
            }
        }
        else if ((ace->flags & OBJECT_INHERIT_ACE) && !(ace->flags & NO_PROPAGATE_INHERIT_ACE))
        {
            /* for the files below the new directory only */
            size += put_ace( out ? out + size : NULL, ace, OBJECT_INHERIT_ACE | INHERIT_ONLY_ACE | INHERITED_ACE,
                             ace->mask, sid );
            (*count)++;
        }
    }
    return size;
}

/* the parent of name, relative to dir_fd, if it has a valid stored descriptor */
/* the parent directory of a name relative to dir_fd: a new string, or NULL when it is dir_fd itself */
static char *parent_name( const char *name, int *failed )
{
    char *parent, *slash;
    size_t end;

    *failed = 0;
    if (!(parent = strdup( name ))) { *failed = 1; return NULL; }
    end = strlen( parent );
    while (end > 1 && parent[end - 1] == '/') parent[--end] = 0;
    if (!(slash = strrchr( parent, '/' ))) { free( parent ); return NULL; }
    if (slash == parent) slash[1] = 0;
    else *slash = 0;
    return parent;
}

/* whether the parent may have a stored descriptor: one getxattr, so that a create in a directory without one costs
 * a single system call; the trusted read (stored_sd_get, through an open descriptor) follows only on a yes. A parent whose
 * attribute cannot be read here (its owner may add to it but not read it, or the root handle is an O_PATH one) may have
 * one: the trusted read finds out (BXSRV-3) */
static int parent_may_have_sd( int dir_fd, const char *name )
{
    char *parent;
    int failed, len, ret;

    parent = parent_name( name, &failed );
    if (failed) return 0;
    if (!parent) len = dir_fd == AT_FDCWD ? xattr_get( ".", STORED_SD_XATTR, NULL, 0 )
                                          : xattr_fget( dir_fd, STORED_SD_XATTR, NULL, 0 );
    else if (parent[0] == '/' || dir_fd == AT_FDCWD) len = xattr_get( parent, STORED_SD_XATTR, NULL, 0 );
    else len = 0;  /* relative to another directory: no path to probe, take the full read */
    ret = len >= 0 || errno == EACCES || errno == EBADF;
    free( parent );
    return ret;
}

static struct security_descriptor *parent_stored_sd( int dir_fd, const char *name );

/* step 3, known folders: one folder below dir by its own name, as a directory of this server's user that is no link, no
 * reparse point (Wine's attribute, or the '?' name it uses) and on no other path than the open folder; -1 otherwise */
static int open_low_component( int dir, const char *name )
{
    struct stat st;
    int fd;

    if (dir == -1 || !*name || strchr( name, '/' ) || strchr( name, '?' ) || !strcmp( name, "." ) || !strcmp( name, ".." ))
        return -1;
    if ((fd = openat( dir, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC )) == -1) return -1;
    if (fstat( fd, &st ) || !S_ISDIR( st.st_mode ) || st.st_uid != getuid() ||
        xattr_fget( fd, "user.WINEREPARSE", NULL, 0 ) >= 0 || (errno != ENODATA && errno != ENOTSUP))
    {
        close( fd );
        return -1;
    }
    return fd;
}

/* give the folder open as fd the Low label that what is in it inherits (object and container inherit, no write up), as
 * Windows has it, unless it has a label of its own; its DACL stays (its valid stored one, else the mode's) */
static void label_low( int fd )
{
    struct security_descriptor *base, *sd;
    const struct security_descriptor *stored;
    unsigned int rid, policy;
    unsigned char flags;
    const struct acl *dacl;
    struct acl *label;
    struct stat st;
    int present = 0;

    if (fd == -1 || fstat( fd, &st ) || !stored_sd_applies( &st )) return;
    if ((stored = stored_sd_get( fd, &st )))
    {
        if (sd_get_label( stored, &rid, &policy, &flags ) && !(flags & INHERITED_ACE)) return;
        base = memdup( stored, sd_size( stored ) );
    }
    else base = NULL;  /* none, or not valid: the mode's, as everywhere else */
    if (!base && !(base = mode_to_sd( st.st_mode, security_unix_uid_to_sid( st.st_uid ),
                                      token_get_primary_group( current->process->token ) )))
        return;
    dacl = sd_get_dacl( base, &present );
    if ((label = label_acl( SECURITY_MANDATORY_LOW_RID, OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE,
                            SYSTEM_MANDATORY_LABEL_NO_WRITE_UP )))
    {
        if ((sd = build_sd( base->control, sd_get_owner( base ), sd_get_group( base ), present ? dacl : NULL, label )))
        {
            stored_sd_store( fd, sd, NULL );  /* on the open folder (fsetxattr), never again by name */
            free( sd );
        }
        free( label );
    }
    free( base );
}

/* a package's AC and AC\Temp, below its folder open as package */
static void label_low_package( int package )
{
    int ac = open_low_component( package, "AC" ), temp = open_low_component( ac, "Temp" );

    label_low( ac );
    label_low( temp );
    if (temp != -1) close( temp );
    if (ac != -1) close( ac );
}

/* step 3: the folders that Windows labels Low, below the profile folder open as dir (AppData\LocalLow, Local\Temp\Low,
 * Local\Microsoft\Windows\INetCache\Low, each package's AC and AC\Temp) or below one package's folder. The server does
 * the whole walk, from the open folder, one component at a time (open_low_component): wineboot is not confined, but a
 * package may write its AC and could put a link or a junction to Documents in place of Temp */
void stored_sd_low_folders( int dir, int package )
{
    static const char * const paths[][6] =
    {
        { "AppData", "LocalLow" },
        { "AppData", "Local", "Temp", "Low" },
        { "AppData", "Local", "Microsoft", "Windows", "INetCache", "Low" },
    };
    unsigned int i, j;
    struct dirent *entry;
    int fd, next, packages;
    DIR *list;

    if (!load_key()) return;
    if (package)
    {
        label_low_package( dir );
        return;
    }
    for (i = 0; i < ARRAY_SIZE(paths); i++)
    {
        for (j = 0, fd = dup( dir ); fd != -1 && j < ARRAY_SIZE(paths[i]) && paths[i][j]; j++)
        {
            next = open_low_component( fd, paths[i][j] );
            close( fd );
            fd = next;
        }
        if (fd != -1)
        {
            label_low( fd );
            close( fd );
        }
    }

    fd = open_low_component( dir, "AppData" );
    next = open_low_component( fd, "Local" );
    packages = open_low_component( next, "Packages" );
    if (fd != -1) close( fd );
    if (next != -1) close( next );
    if (packages == -1 || (fd = dup( packages )) == -1 || !(list = fdopendir( fd )))
    {
        if (fd != -1 && packages != -1) close( fd );
        if (packages != -1) close( packages );
        return;
    }
    while ((entry = readdir( list )))
    {
        if ((fd = open_low_component( packages, entry->d_name )) == -1) continue;
        label_low_package( fd );
        close( fd );
    }
    closedir( list );
    close( packages );
}

/* step 3, THE walk of stored_sd_inherited: from the folder open as dir (O_PATH; closed here) up through "..", never by
 * a path, to the nearest folder with a valid stored descriptor. Each folder is on dev, the user's own and written by no
 * one else (or trusted by ownership); an invalid attribute, a folder that fails, the root or more than 16 folders without
 * one end the walk without a result. *levels counts the folders without one, dir among them */
static struct security_descriptor *stored_sd_above( int dir, dev_t dev, unsigned int *levels )
{
    struct security_descriptor *base = NULL;
    const struct security_descriptor *stored;
    struct stat st_dir;
    ino_t below = 0;
    int up;

    *levels = 0;
    while (dir != -1)
    {
        if (fstat( dir, &st_dir ) || st_dir.st_dev != dev || (*levels && st_dir.st_ino == below) ||
            ((st_dir.st_uid != getuid() || (st_dir.st_mode & (S_IWGRP | S_IWOTH)) ||
              get_access_acl( dir, NULL, 0 )) && !trusted_by_ownership( dir, &st_dir )))  /* an ACL, or not known */
            break;
        if ((stored = stored_sd_get( dir, &st_dir )))
        {
            base = memdup( stored, sd_size( stored ) );
            break;
        }
        if (has_stored_sd( dir ) || ++*levels >= 16) break;  /* an invalid one decides nothing, nor anything above it */
        below = st_dir.st_ino;  /* ".." of the root is the root */
        up = openat( dir, "..", O_PATH | O_DIRECTORY | O_CLOEXEC );
        close( dir );
        dir = up;
    }
    if (dir != -1) close( dir );
    return base;
}

/* step 3 (moves and links): before the server renames name's entry, open as unix_fd, into a folder, or makes a hard link
 * of it there, an entry without an attribute gets the mode's descriptor (no label: Medium), what it has now, when the
 * folder has a valid stored descriptor or would hand one down by stored_sd_inherited (the same walk, stored_sd_above);
 * else it would be judged by the new folder, and a document moved into LocalLow\SomeProgram would become writable for
 * Low programs. A failure is logged; the rename or link goes on, as Windows keeps the descriptor */
void stored_sd_before_move( int unix_fd, const char *name )
{
    struct security_descriptor *parent, *made;
    unsigned int levels;
    struct stat st;
    char *folder;
    int dir, failed;

    if (unix_fd == -1 || fstat( unix_fd, &st ) || !stored_sd_applies( &st ) || !load_key() ||
        has_stored_sd( unix_fd ))
        return;
    folder = parent_name( name, &failed );
    if (failed) return;
    dir = open( folder ? folder : ".", O_PATH | O_DIRECTORY | O_CLOEXEC );
    free( folder );
    if (dir == -1 || !(parent = stored_sd_above( dir, st.st_dev, &levels ))) return;
    free( parent );
    if (!(made = mode_to_sd( st.st_mode, security_unix_uid_to_sid( st.st_uid ),
                             token_get_primary_group( current->process->token ) )))
        return;
    stored_sd_store( unix_fd, made, NULL );
    free( made );
}

static struct security_descriptor *parent_stored_sd( int dir_fd, const char *name )
{
    const struct security_descriptor *stored;
    struct security_descriptor *ret = NULL;
    char *parent;
    struct stat st;
    int fd, failed;

    parent = parent_name( name, &failed );
    if (failed) return NULL;
    fd = openat( dir_fd, parent ? parent : ".", O_RDONLY | O_DIRECTORY | O_NONBLOCK | O_CLOEXEC );
#ifdef O_PATH
    /* BXSRV-3: the owner may add to the directory but not read it; stored_sd_get lends itself the read bit */
    if (fd == -1 && errno == EACCES &&
        (fd = openat( dir_fd, parent ? parent : ".", O_PATH | O_DIRECTORY | O_CLOEXEC )) != -1 &&
        (fstat( fd, &st ) || !path_fd_is_safe( fd, &st )))
    {
        close( fd );
        fd = -1;
    }
#endif
    free( parent );
    if (fd == -1) return NULL;
    if (!fstat( fd, &st ) && (stored = stored_sd_get( fd, &st ))) ret = memdup( stored, sd_size( stored ) );
    close( fd );
    return ret;
}

/* the descriptor a new entry gets from parent's inheritable ACEs; NULL when nothing is inheritable (or with
 * STATUS_BAD_INHERITANCE_ACL when it does not fit into an ACL and report is set) */
static struct security_descriptor *inherit_sd( const struct security_descriptor *parent, int is_dir,
                                               const struct sid *owner, const struct sid *group, int report )
{
    struct security_descriptor *ret;
    const struct acl *dacl;
    unsigned int count;
    struct acl *acl, *labels;
    int present = 0;
    size_t size = 0;

    if (!(dacl = sd_get_dacl( parent, &present )) || !present) count = 0;
    else size = inherit_aces( dacl, is_dir, owner, group, NULL, &count );
    if (!count)  /* nothing inheritable: the made descriptor, as before, with the label if one is inherited */
    {
        if (!(labels = inherit_label( parent, is_dir ))) return NULL;
        ret = build_sd( 0, owner, group, NULL, labels );
        free( labels );
        return ret;
    }
    if (sizeof(*acl) + size > 0xffff)  /* acl->size is 16 bits, and one ACE can become two */
    {
        if (report) set_error( STATUS_BAD_INHERITANCE_ACL );
        return NULL;
    }
    if (!(acl = mem_alloc( sizeof(*acl) + size ))) return NULL;
    acl->revision = ACL_REVISION;
    acl->pad1 = 0;
    acl->size = sizeof(*acl) + size;
    acl->count = count;
    acl->pad2 = 0;
    inherit_aces( dacl, is_dir, owner, group, (char *)(acl + 1), &count );
    labels = inherit_label( parent, is_dir );
    ret = build_sd( SE_DACL_PRESENT, owner, group, acl, labels );
    free( labels );
    free( acl );
    return ret;
}

/* step 3: what a program below Medium makes carries its own level when it gets no label otherwise, as on Windows (an
 * object made by a Low token is labelled Low, no write up) */
static struct security_descriptor *creator_label( struct security_descriptor *sd, const struct sid *owner,
                                                  const struct sid *group )
{
    struct token *token = current->token ? current->token : current->process->token;
    unsigned int integrity = token_get_integrity( token ), rid, policy;
    const struct acl *dacl = NULL;
    struct security_descriptor *ret;
    struct acl *label;
    int present = 0;

    if (integrity >= SECURITY_MANDATORY_MEDIUM_RID || (sd && sd_get_label( sd, &rid, &policy, NULL ))) return sd;
    if (!(label = label_acl( integrity, 0, SYSTEM_MANDATORY_LABEL_NO_WRITE_UP ))) return sd;
    if (sd)
    {
        dacl = sd_get_dacl( sd, &present );
        if (!present) dacl = NULL;
        owner = sd_get_owner( sd );
        group = sd_get_group( sd );
    }
    ret = build_sd( sd ? sd->control : 0, owner, group, dacl, label );  /* without a DACL: the mode's (with_mode_dacl) */
    free( label );
    if (!ret) return sd;
    free( sd );
    return ret;
}

/* the descriptor to keep for a new file or directory of session 0: the one supplied (its DACL protected, as Windows
 * reads it back), or the ACEs it inherits from a parent with a stored descriptor; NULL when there is nothing to keep.
 * The caller derives the new entry's mode from the result, as it does for a supplied descriptor. NULL with the error
 * STATUS_BAD_INHERITANCE_ACL: what it inherits does not fit into an ACL, and the create has to fail, as on Windows. */
struct security_descriptor *stored_sd_for_create( int dir_fd, const char *name, int is_dir,
                                                  const struct security_descriptor *sd )
{
    struct token *token = current->process->token;
    const struct sid *owner = NULL, *group = NULL;
    struct security_descriptor *parent, *ret = NULL;
    const struct acl *dacl;
    struct acl *acl;
    int present = 0;

    if (sd)
    {
        owner = sd_get_owner( sd );
        group = sd_get_group( sd );
    }
    if (!owner) owner = token_get_owner( token );
    if (!group) group = token_get_primary_group( token );

    if (sd && (dacl = sd_get_dacl( sd, &present )) && present)
    {
        unsigned int rid, policy;
        unsigned char flags;
        struct acl *labels = sd_get_label( sd, &rid, &policy, &flags ) ? label_acl( rid, flags, policy ) : NULL;

        if (!(acl = map_dacl( dacl, &file_type ))) return NULL;
        ret = build_sd( SE_DACL_PRESENT | SE_DACL_PROTECTED, owner, group, acl, labels );
        free( labels );
        free( acl );
        return creator_label( ret, owner, group );
    }

    /* step 2: inheritance from a parent with a stored descriptor */
    if (!(parent = parent_stored_sd( dir_fd, name ))) return NULL;
    ret = inherit_sd( parent, is_dir, owner, group, 1 );
    free( parent );
    if (!ret && get_error() == STATUS_BAD_INHERITANCE_ACL) return NULL;
    return creator_label( ret, owner, group );
}

/* WineExplorer step 3 (docs/STORED_FILE_DESCRIPTORS.md): THE ONE PLACE that decides what a confined token
 * (token_is_confined) is judged by for a disk file besides its own stored descriptor. Ordinary tokens never come here:
 * their checks use the descriptor made from the mode, as decided on 2026-12-12, and a stored descriptor never refuses or
 * grants them anything. Both callers (confined_granted in fd.c, check_object_access in token.c) ask stored_sd_get first,
 * then this, then take the mode's.
 *
 * An entry with no attribute at all (made by a Linux program, saved by an editor's rename) and a single link is judged by
 * what it would inherit from the nearest folder above with a valid stored descriptor, through folders without one, as
 * if each had been made there. An attribute that is there but not valid (a chmod, attrib +r, a copy, a forgery), a file
 * with more than one link, a folder on the way with an invalid attribute, of another owner, that others may write or
 * that has an ACL, a mount point, or more than 16 levels: NULL, the mode's descriptor and nothing more. Valid until the
 * next call. */
static struct security_descriptor *last_inherited;

const struct security_descriptor *stored_sd_inherited( int unix_fd, const struct stat *st )
{
    struct security_descriptor *base, *cur, *next;
    const struct sid *user;
    char link[32], path[PATH_MAX], *slash;
    unsigned int levels, i;
    struct stat st_leaf;
    ssize_t len;
    int dir, present = 0;

    free( last_inherited );
    last_inherited = NULL;
    if (unix_fd == -1 || (!S_ISREG( st->st_mode ) && !S_ISDIR( st->st_mode ))) return NULL;
    if (!S_ISDIR( st->st_mode ) && st->st_nlink > 1) return NULL;
    if (!(st->st_uid == getuid() && load_key()) && !trusted_by_ownership( unix_fd, st )) return NULL;
    if (has_stored_sd( unix_fd )) return NULL;

    snprintf( link, sizeof(link), "/proc/self/fd/%d", unix_fd );
    if ((len = readlink( link, path, sizeof(path) - 1 )) <= 0) return NULL;
    path[len] = 0;
    if (path[0] != '/' || !(slash = strrchr( path, '/' )) || !slash[1]) return NULL;
    /* the first folder by the text of the link, believed only when its entry of that name is this inode (a rename may
     * have moved either); from there up by "..", which no rename under the walk can swap */
    *slash = 0;
    if ((dir = open( slash == path ? "/" : path, O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC )) == -1) return NULL;
    if (fstatat( dir, slash + 1, &st_leaf, AT_SYMLINK_NOFOLLOW ) ||
        st_leaf.st_dev != st->st_dev || st_leaf.st_ino != st->st_ino)
    {
        close( dir );
        return NULL;
    }
    if (!(base = stored_sd_above( dir, st->st_dev, &levels ))) return NULL;

    /* through the folders without a descriptor of their own, then the entry itself */
    user = security_unix_uid_to_sid( getuid() );
    for (i = 0, cur = base; cur && i <= levels; i++)
    {
        int last = i == levels;

        next = inherit_sd( cur, last ? S_ISDIR( st->st_mode ) : 1, user,
                           token_get_primary_group( current->process->token ), 0 );
        free( cur );
        cur = next;
    }
    if (cur && (next = with_mode_dacl( cur, st )))
    {
        free( cur );
        cur = next;
    }
    else if (cur && !sd_get_dacl( cur, &present ) && !present)
    {
        free( cur );
        cur = NULL;
    }
    return last_inherited = cur;
}

/* the same for an object of a confined token's check (check_object_access) */
const struct security_descriptor *stored_sd_object_inherited( struct object *obj )
{
    const struct security_descriptor *ret = NULL;
    struct fd *fd = get_obj_fd( obj );
    struct stat st;
    int unix_fd;

    if (!fd)
    {
        clear_error();
        return NULL;
    }
    unix_fd = get_unix_fd( fd );
    if (unix_fd == -1) clear_error();
    else if (!fstat( unix_fd, &st )) ret = stored_sd_inherited( unix_fd, &st );
    release_object( fd );
    return ret;
}

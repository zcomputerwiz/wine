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

/*
 * WineExplorer docs/DPAPI_SECRETS.md, build step 1 (4.1-4.7). crypt32 asks for the key of a blob (get_protect_key);
 * the server derives it from a secret it keeps per SID, or from the machine's secret, and never hands out a secret:
 *
 *   key = HMAC-SHA256( secret, "WineDPAPI1" || scope (32-bit little endian) || salt (16 bytes) )
 *
 * Where the secret of the caller's effective SID lives (4.1, one rule in every server):
 *  - a user's own SID in that user's server (a server that uses session 0): ~/.local/share/wineexplorer/protect/<SID>,
 *    the protector file of 4.8.2 (WEXPROT). Its secret comes from the user keyring (the key the logon step left, one
 *    per record) or from a "file" protector; step 1 makes only the latter.
 *  - any other SID, and every SID in a server without session 0: <prefix>/wex/protect/<SID>, 16 bytes of id and
 *    32 of secret;
 *  - the machine (CRYPTPROTECT_LOCAL_MACHINE): <prefix>/wex/protect/machine in session 0's prefix, or in the one prefix
 *    of a server without session 0. A user's server never makes one (C3): it asks session 0 (WEX_X_PROTECT).
 * Session 0 asks a user's own server for the key of a thread impersonating that user. Only a derived key crosses.
 * Secrets are made at first use, atomically (C4). An identification or anonymous impersonation token is refused (C2).
 */

#include "config.h"

#include <errno.h>
#include <fcntl.h>
#include <pwd.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>
#ifdef __linux__
# include <sys/syscall.h>
#endif

#include "ntstatus.h"
#include "windef.h"
#include "winternl.h"

#include "object.h"
#include "thread.h"
#include "request.h"
#include "security.h"
#include "session0.h"
#include "e1s_token.h"
#include "wex_secret.h"
#include "accounts.h"
#include "file.h"
#include "handle.h"
#include "process.h"
#include "session0_x.h"

#define PREFIX_PROTECT_DIR  "wex/protect"
#define HOME_PROTECT_DIR    ".local/share/wineexplorer/protect"
#define MACHINE_FILE        "machine"
#define SECRET_SIZE         32
#define PLAIN_FILE_SIZE     (WEX_PROTECT_ID_SIZE + SECRET_SIZE)
#define WEXPROT_MAX         65536
#define WEXPROT_VERSION     1
#define KCV_SIZE            16

/* protector types and states of the WEXPROT file (4.8.2); others are skipped */
#define PROTECTOR_PASSWORD      1
#define PROTECTOR_FILE          2
#define PROTECTOR_DOMAIN_BACKUP 3
#define PROTECTOR_ACTIVE        0
#define PROTECTOR_PENDING       1
#define PROTECTOR_KEPT          2  /* a "file" protector that stays beside a password on purpose (4.8.5) */

static const char derive_label[] = "WineDPAPI1";
static const char kcv_label[] = "wex-kcv";
static const char wexprot_magic[8] = { 'W','E','X','P','R','O','T',0 };

/* "S-1-5-21-..." */
static int sid_to_ascii( const struct sid *sid, char *buf, size_t size )
{
    unsigned long long auth = 0;
    size_t len;
    int i;

    for (i = 0; i < 6; i++) auth = auth << 8 | sid->id_auth[i];
    len = snprintf( buf, size, "S-%u-%llu", sid->revision, auth );
    for (i = 0; i < sid->sub_count && len < size; i++) len += snprintf( buf + len, size - len, "-%u", sid->sub_auth[i] );
    return len < size;
}

static void make_kcv( const unsigned char secret[SECRET_SIZE], unsigned char kcv[KCV_SIZE] )
{
    unsigned char mac[32];

    wex_hmac_sha256( secret, SECRET_SIZE, kcv_label, sizeof(kcv_label) - 1, NULL, 0, mac );
    memcpy( kcv, mac, KCV_SIZE );
    wex_secret_wipe( mac, sizeof(mac) );
}

static void derive_key( const unsigned char secret[SECRET_SIZE], unsigned int scope,
                        const unsigned char salt[WEX_PROTECT_SALT_SIZE], unsigned char key[WEX_PROTECT_KEY_SIZE] )
{
    unsigned char msg[sizeof(derive_label) - 1 + 4 + WEX_PROTECT_SALT_SIZE], *p = msg;

    memcpy( p, derive_label, sizeof(derive_label) - 1 );
    p += sizeof(derive_label) - 1;
    p[0] = scope; p[1] = scope >> 8; p[2] = scope >> 16; p[3] = scope >> 24;
    p += 4;
    memcpy( p, salt, WEX_PROTECT_SALT_SIZE );
    wex_hmac_sha256( secret, SECRET_SIZE, msg, sizeof(msg), NULL, 0, key );
}

/* a secret file of 4.1 (id, then secret); made when MAKE and it does not exist */
static unsigned int plain_secret( int dir_fd, const char *name, int make, unsigned char id[WEX_PROTECT_ID_SIZE],
                                  unsigned char secret[SECRET_SIZE] )
{
    unsigned char buf[PLAIN_FILE_SIZE];
    ssize_t got;

    if (!(got = wex_secret_read( dir_fd, name, buf, 0, sizeof(buf) )))
    {
        if (!make) return STATUS_OBJECT_PATH_NOT_FOUND;
        if (!wex_random( buf, sizeof(buf) )) return STATUS_INTERNAL_ERROR;
        if (wex_secret_create( dir_fd, name, buf, sizeof(buf) ) < 0)
        {
            wex_secret_wipe( buf, sizeof(buf) );
            fprintf( stderr, "wineserver: protect: %s cannot be created (errno %d)\n", name, errno );
            return STATUS_ACCESS_DENIED;
        }
        wex_secret_wipe( buf, sizeof(buf) );
        got = wex_secret_read( dir_fd, name, buf, 0, sizeof(buf) );  /* ours, or the winner's of a race */
    }
    if (got != sizeof(buf))
    {
        fprintf( stderr, "wineserver: protect: %s is not a private %u-byte file of this account\n", name, PLAIN_FILE_SIZE );
        return STATUS_FILE_CORRUPT_ERROR;
    }
    memcpy( id, buf, WEX_PROTECT_ID_SIZE );
    memcpy( secret, buf + WEX_PROTECT_ID_SIZE, SECRET_SIZE );
    wex_secret_wipe( buf, sizeof(buf) );
    return STATUS_SUCCESS;
}

/* WEXPROT (4.8.2), all integers little endian:
 *   "WEXPROT\0", u16 version, u16 SID length, SID, u32 record count,
 *   per record: id (16), u64 creation time, kcv (16), u32 protector count,
 *     per protector: u16 type, u16 state, u32 payload length, payload.
 * A "file" protector's payload is the secret itself (32 bytes). */
struct reader
{
    const unsigned char *p;
    size_t left;
};

static const void *take( struct reader *r, size_t size )
{
    const unsigned char *ret = r->p;

    if (r->left < size) return NULL;
    r->p += size;
    r->left -= size;
    return ret;
}

static int take_u16( struct reader *r, unsigned int *val )
{
    const unsigned char *p = take( r, 2 );

    if (!p) return 0;
    *val = p[0] | p[1] << 8;
    return 1;
}

static int take_u32( struct reader *r, unsigned int *val )
{
    const unsigned char *p = take( r, 4 );

    if (!p) return 0;
    *val = p[0] | p[1] << 8 | p[2] << 16 | (unsigned int)p[3] << 24;
    return 1;
}

struct wexprot_record
{
    const unsigned char *id;
    const unsigned char *kcv;
    const unsigned char *file_secret;  /* a "file" protector's secret, or NULL */
};

/* the record WANT_ID names (the current one, the first, when NULL); 0 when the file is malformed or not SID's */
static int wexprot_find( const unsigned char *data, size_t size, const struct sid *sid,
                         const unsigned char *want_id, struct wexprot_record *rec, int *found )
{
    struct reader r = { data, size };
    const unsigned char *magic, *file_sid;
    unsigned int version, sid_size, count, i, j, nprot, type, state, len;

    *found = 0;
    if (!(magic = take( &r, sizeof(wexprot_magic) )) || memcmp( magic, wexprot_magic, sizeof(wexprot_magic) ) ||
        !take_u16( &r, &version ) || version != WEXPROT_VERSION || !take_u16( &r, &sid_size ) ||
        !(file_sid = take( &r, sid_size )) || sid_size != sid_len( sid ) || memcmp( file_sid, sid, sid_size ) ||
        !take_u32( &r, &count ))
        return 0;
    for (i = 0; i < count; i++)
    {
        struct wexprot_record cur = { NULL, NULL, NULL };

        if (!(cur.id = take( &r, WEX_PROTECT_ID_SIZE )) || !take( &r, 8 ) || !(cur.kcv = take( &r, KCV_SIZE )) ||
            !take_u32( &r, &nprot ))
            return 0;
        for (j = 0; j < nprot; j++)
        {
            const unsigned char *payload;

            if (!take_u16( &r, &type ) || !take_u16( &r, &state ) || !take_u32( &r, &len ) ||
                !(payload = take( &r, len )))
                return 0;
            if (type == PROTECTOR_FILE && state <= PROTECTOR_KEPT &&
                len == SECRET_SIZE && !cur.file_secret)
                cur.file_secret = payload;
            /* PROTECTOR_PASSWORD and PROTECTOR_DOMAIN_BACKUP are opened by the logon step, not here; unknown types
             * and states are skipped */
        }
        if (!*found && (want_id ? !memcmp( cur.id, want_id, WEX_PROTECT_ID_SIZE ) : i == 0))
        {
            *rec = cur;
            *found = 1;
        }
    }
    return !r.left;  /* nothing after the last record (a versioned format) */
}

static size_t put_u16( unsigned char *p, unsigned int val ) { p[0] = val; p[1] = val >> 8; return 2; }
static size_t put_u32( unsigned char *p, unsigned int val )
{
    p[0] = val; p[1] = val >> 8; p[2] = val >> 16; p[3] = val >> 24;
    return 4;
}

/* a new WEXPROT file: one record with a "file" protector (4.8.5: a first use before any password logon) */
static size_t wexprot_new( unsigned char *buf, size_t size, const struct sid *sid, const unsigned char id[WEX_PROTECT_ID_SIZE],
                           const unsigned char secret[SECRET_SIZE] )
{
    unsigned long long now = (unsigned long long)time( NULL );
    unsigned char kcv[KCV_SIZE], *p = buf;
    unsigned int i;

    if (size < sizeof(wexprot_magic) + 4 + sid_len( sid ) + 4 + WEX_PROTECT_ID_SIZE + 8 + KCV_SIZE + 4 + 8 + SECRET_SIZE)
        return 0;
    memcpy( p, wexprot_magic, sizeof(wexprot_magic) ); p += sizeof(wexprot_magic);
    p += put_u16( p, WEXPROT_VERSION );
    p += put_u16( p, sid_len( sid ) );
    memcpy( p, sid, sid_len( sid ) ); p += sid_len( sid );
    p += put_u32( p, 1 );
    memcpy( p, id, WEX_PROTECT_ID_SIZE ); p += WEX_PROTECT_ID_SIZE;
    for (i = 0; i < 8; i++) *p++ = now >> (8 * i);
    make_kcv( secret, kcv );
    memcpy( p, kcv, KCV_SIZE ); p += KCV_SIZE;
    p += put_u32( p, 1 );
    p += put_u16( p, PROTECTOR_FILE );
    p += put_u16( p, PROTECTOR_ACTIVE );
    p += put_u32( p, SECRET_SIZE );
    memcpy( p, secret, SECRET_SIZE ); p += SECRET_SIZE;
    return p - buf;
}

/* the secret the logon step left in the user keyring for this record (4.8.1, 4.8.2), checked against the record */
static int keyring_secret( const char *sid_str, const unsigned char id[WEX_PROTECT_ID_SIZE],
                           const unsigned char kcv[KCV_SIZE], unsigned char secret[SECRET_SIZE] )
{
#if defined(__linux__) && defined(SYS_keyctl)
    enum { KEYCTL_SEARCH_ = 10, KEYCTL_READ_ = 11, KEY_SPEC_USER_KEYRING_ = -4 };
    char desc[160];
    unsigned char got[SECRET_SIZE + 1], check[KCV_SIZE];
    long serial, len;
    size_t n;
    unsigned int i;

    n = snprintf( desc, sizeof(desc), "wex:protect:%s:", sid_str );
    if (n + 2 * WEX_PROTECT_ID_SIZE >= sizeof(desc)) return 0;
    for (i = 0; i < WEX_PROTECT_ID_SIZE; i++) n += sprintf( desc + n, "%02x", id[i] );
    serial = syscall( SYS_keyctl, KEYCTL_SEARCH_, KEY_SPEC_USER_KEYRING_, "user", desc, 0 );
    if (serial < 0) return 0;
    len = syscall( SYS_keyctl, KEYCTL_READ_, serial, got, sizeof(got) );
    if (len != SECRET_SIZE)
    {
        wex_secret_wipe( got, sizeof(got) );
        return 0;
    }
    make_kcv( got, check );
    if (!wex_secret_equal( check, kcv, KCV_SIZE ))
    {
        fprintf( stderr, "wineserver: protect: the keyring's key of %s does not match its record\n", sid_str );
        wex_secret_wipe( got, sizeof(got) );
        return 0;
    }
    memcpy( secret, got, SECRET_SIZE );
    wex_secret_wipe( got, sizeof(got) );
    return 1;
#else
    return 0;
#endif
}

/* the user's own secret (4.8.2): the keyring key of the record, then a "file" protector of it, else fail at once */
static unsigned int own_secret( const struct sid *sid, int make, const unsigned char *want_id,
                                unsigned char id[WEX_PROTECT_ID_SIZE], unsigned char secret[SECRET_SIZE] )
{
    static unsigned char data[WEXPROT_MAX];
    struct passwd *pw = getpwuid( getuid() );
    struct wexprot_record rec;
    char sid_str[160];
    unsigned char kcv[KCV_SIZE];
    unsigned int status;
    ssize_t got;
    int home_fd, dir_fd, found;

    if (!pw || !pw->pw_dir || !sid_to_ascii( sid, sid_str, sizeof(sid_str) )) return STATUS_INTERNAL_ERROR;
    if ((home_fd = open( pw->pw_dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC )) == -1) return STATUS_OBJECT_PATH_NOT_FOUND;
    dir_fd = wex_secret_open_dir( home_fd, HOME_PROTECT_DIR, make );
    close( home_fd );
    if (dir_fd == -1) return errno == ENOENT ? STATUS_OBJECT_PATH_NOT_FOUND : STATUS_ACCESS_DENIED;

    if (!(got = wex_secret_read( dir_fd, sid_str, data, 1, sizeof(data) )) && make)
    {
        /* the first use: under the folder lock the logon step takes too (P3); the server never waits for it: the
         * caller tries again (NtWexGetProtectKey), so a busy lock is never reported as missing keys */
        if (flock( dir_fd, LOCK_EX | LOCK_NB ))
        {
            close( dir_fd );
            return STATUS_RETRY;
        }
        if (!(got = wex_secret_read( dir_fd, sid_str, data, 1, sizeof(data) )))
        {
            unsigned char new_id[WEX_PROTECT_ID_SIZE], new_secret[SECRET_SIZE];
            size_t size = 0;

            if (wex_random( new_id, sizeof(new_id) ) && wex_random( new_secret, sizeof(new_secret) ))
                size = wexprot_new( data, sizeof(data), sid, new_id, new_secret );
            wex_secret_wipe( new_secret, sizeof(new_secret) );
            if (!size || wex_secret_create( dir_fd, sid_str, data, size ) < 0)
                fprintf( stderr, "wineserver: protect: the protector file of %s cannot be created\n", sid_str );
            wex_secret_wipe( data, size );
            got = wex_secret_read( dir_fd, sid_str, data, 1, sizeof(data) );
        }
        flock( dir_fd, LOCK_UN );
    }
    close( dir_fd );
    if (!got) return STATUS_OBJECT_PATH_NOT_FOUND;
    if (got < 0 || !wexprot_find( data, got, sid, want_id, &rec, &found ))
    {
        if (got > 0) wex_secret_wipe( data, got );
        fprintf( stderr, "wineserver: protect: the protector file of %s is not valid\n", sid_str );
        return STATUS_FILE_CORRUPT_ERROR;
    }
    status = STATUS_NOT_FOUND;
    if (found)
    {
        memcpy( id, rec.id, WEX_PROTECT_ID_SIZE );
        memcpy( kcv, rec.kcv, KCV_SIZE );
        if (keyring_secret( sid_str, id, kcv, secret )) status = STATUS_SUCCESS;
        else if (rec.file_secret)
        {
            unsigned char check[KCV_SIZE];

            make_kcv( rec.file_secret, check );
            if (wex_secret_equal( check, kcv, KCV_SIZE ))
            {
                memcpy( secret, rec.file_secret, SECRET_SIZE );
                status = STATUS_SUCCESS;
            }
            else
            {
                fprintf( stderr, "wineserver: protect: a file protector of %s does not match its record\n", sid_str );
                status = STATUS_NO_SUCH_LOGON_SESSION;
            }
        }
        else status = STATUS_NO_SUCH_LOGON_SESSION;  /* a password-bound record, not open in this session */
    }
    wex_secret_wipe( data, got );
    return status;
}

/* a secret of 4.1 in this server's prefix: a SID's, or the machine's when SID is NULL */
static unsigned int prefix_secret( const struct sid *sid, int make, unsigned char id[WEX_PROTECT_ID_SIZE],
                                   unsigned char secret[SECRET_SIZE] )
{
    char name[160];
    unsigned int status;
    int dir_fd;

    if (config_dir_fd == -1) return STATUS_OBJECT_PATH_NOT_FOUND;
    if (sid) { if (!sid_to_ascii( sid, name, sizeof(name) )) return STATUS_INTERNAL_ERROR; }
    else strcpy( name, MACHINE_FILE );
    if ((dir_fd = wex_secret_open_dir( config_dir_fd, PREFIX_PROTECT_DIR, make )) == -1)
        return errno == ENOENT ? STATUS_OBJECT_PATH_NOT_FOUND : STATUS_ACCESS_DENIED;
    status = plain_secret( dir_fd, name, make, id, secret );
    close( dir_fd );
    return status;
}

/* a SID that session 0 serves itself: its own accounts (SYSTEM, LocalService, NetworkService, the machine account's
 * user) and anything that is no account of a user; a user's SID is forwarded to that user's server (4.2) */
static const unsigned char nt_authority[6] = { 0, 0, 0, 0, 0, 5 };

static int is_user_account_sid( const struct sid *sid )
{
    return sid->sub_count == 5 && sid->sub_auth[0] == 21 && !memcmp( sid->id_auth, nt_authority, sizeof(nt_authority) );
}

static int session0_own_sid( const struct sid *sid )
{
    return !is_user_account_sid( sid ) || equal_sid( sid, security_server_user_sid() );
}

/* the key of a blob from this server's own secrets (4.1): the machine's when SID is NULL. WANT_ID is the blob's
 * secret id, or NULL for a new blob (MAKE) */
static unsigned int local_key( const struct sid *sid, unsigned int scope, int make, const unsigned char *want_id,
                               const unsigned char salt[WEX_PROTECT_SALT_SIZE], struct wex_protect_key *out )
{
    unsigned char secret[SECRET_SIZE];
    unsigned int status;

    if (!sid) status = prefix_secret( NULL, make, out->id, secret );
    else if (session0_client && equal_sid( sid, security_server_user_sid() ))
        status = own_secret( sid, make, want_id, out->id, secret );
    else status = prefix_secret( sid, make, out->id, secret );
    if (status) return status;
    /* N3: a blob whose secret id is not this secret's gets the error, not a key */
    if (!make && memcmp( out->id, want_id, WEX_PROTECT_ID_SIZE ))
    {
        wex_secret_wipe( secret, sizeof(secret) );
        return STATUS_NOT_FOUND;
    }
    memcpy( out->salt, salt, WEX_PROTECT_SALT_SIZE );
    derive_key( secret, scope, salt, out->key );
    wex_secret_wipe( secret, sizeof(secret) );
    return STATUS_SUCCESS;
}

/* ---- a request another server answers (4.2, 4.3) ---- */

#define PROTECT_DEADLINE 30  /* seconds: the linked server answers at once; this only ends a call to a stuck one */

struct protect_call
{
    struct object          obj;
    struct object         *sync;      /* signaled when the call has ended */
    struct process        *caller;    /* only this process takes the key */
    struct timeout_user   *timeout;
    unsigned int           status;    /* STATUS_PENDING while it runs */
    int                    make;
    int                    taken;
    struct wex_x_protect_req req;
    struct wex_protect_key key;
};

static void protect_call_dump( struct object *obj, int verbose );
static struct object *protect_call_get_sync( struct object *obj );
static void protect_call_destroy( struct object *obj );

static const struct object_ops protect_call_ops =
{
    .size     = sizeof(struct protect_call),
    .type     = &no_type,
    .dump     = protect_call_dump,
    .get_sync = protect_call_get_sync,
    .destroy  = protect_call_destroy,
};

static void protect_call_dump( struct object *obj, int verbose )
{
    struct protect_call *call = (struct protect_call *)obj;
    fprintf( stderr, "Protect key call scope=%u status=%08x\n", call->req.scope, call->status );
}

static struct object *protect_call_get_sync( struct object *obj )
{
    struct protect_call *call = (struct protect_call *)obj;
    return grab_object( call->sync );
}

static void protect_call_destroy( struct object *obj )
{
    struct protect_call *call = (struct protect_call *)obj;

    if (call->timeout) remove_timeout_user( call->timeout );
    if (call->caller) release_object( call->caller );
    if (call->sync) release_object( call->sync );
    wex_secret_wipe( &call->key, sizeof(call->key) );
}

static void protect_call_end( struct protect_call *call, unsigned int status )
{
    if (call->status != STATUS_PENDING) return;
    if (call->timeout) remove_timeout_user( call->timeout );
    call->timeout = NULL;
    call->status = status;
    signal_sync( call->sync );
}

static void protect_call_done( void *ctx, unsigned int status, const struct wex_x_header *reply, const void *body,
                               size_t body_size )
{
    struct protect_call *call = ctx;
    struct wex_x_protect_reply rep;

    if (!status)
    {
        if (body_size != sizeof(rep)) status = STATUS_INVALID_PARAMETER;
        else
        {
            memcpy( &rep, body, sizeof(rep) );
            /* the answer is for this blob: the salt sent, and the secret id asked for */
            if (memcmp( rep.salt, call->req.salt, sizeof(rep.salt) ) ||
                (!call->make && memcmp( rep.id, call->req.id, sizeof(rep.id) )))
                status = STATUS_INVALID_PARAMETER;
            else if (call->status == STATUS_PENDING)
            {
                memcpy( call->key.key, rep.key, sizeof(call->key.key) );
                memcpy( call->key.id, rep.id, sizeof(call->key.id) );
                memcpy( call->key.salt, rep.salt, sizeof(call->key.salt) );
            }
            wex_secret_wipe( &rep, sizeof(rep) );
        }
    }
    protect_call_end( call, status );
    release_object( call );
}

static void protect_call_deadline( void *private )
{
    struct protect_call *call = private;

    call->timeout = NULL;
    fprintf( stderr, "wex_protect: a linked server did not answer a key request in %u s\n", PROTECT_DEADLINE );
    protect_call_end( call, STATUS_IO_TIMEOUT );
}

/* ask PEER for the key; always handled: STATUS_PENDING with the call in *wait, or the error set */
static void forward_key( struct x_peer *peer, const struct wex_x_protect_req *req, const struct sid *sid,
                         obj_handle_t *wait )
{
    unsigned char body[sizeof(struct wex_x_protect_req) + sizeof(struct sid)];
    data_size_t size = sizeof(*req);
    struct protect_call *call;
    unsigned int status;

    if (sid)
    {
        if (sid_len( sid ) > sizeof(body) - sizeof(*req))
        {
            set_error( STATUS_INVALID_SID );
            return;
        }
        memcpy( body + sizeof(*req), sid, sid_len( sid ));
        size += sid_len( sid );
    }
    memcpy( body, req, sizeof(*req) );
    if (!(call = alloc_object( &protect_call_ops ))) return;
    call->sync = NULL;
    call->caller = (struct process *)grab_object( current->process );
    call->timeout = NULL;
    call->status = STATUS_PENDING;
    call->make = !!(req->flags & WEX_PROTECT_NEW);
    call->taken = 0;
    call->req = *req;
    memset( &call->key, 0, sizeof(call->key) );
    if (!(call->sync = create_internal_sync( 1, 0 )))
    {
        release_object( call );
        return;
    }
    grab_object( call );  /* for the call in flight */
    status = x_call( peer, WEX_X_PROTECT, 0, body, size, NULL, 0, NULL, 0, 0, protect_call_done, call );
    if (status != STATUS_PENDING)
    {
        release_object( call );
        set_error( status );
        release_object( call );
        return;
    }
    call->timeout = add_timeout_user( -(timeout_t)PROTECT_DEADLINE * TICKS_PER_SEC, protect_call_deadline, call );
    if ((*wait = alloc_handle_no_access_check( current->process, call, SYNCHRONIZE, 0 )))
        set_error( STATUS_PENDING );
    release_object( call );
}

/* session 0: the server to ask for the keys of the user a thread impersonates, or NULL. The gate for tokens without a
 * logon (DPAPI_SECRETS.md 4.10.2): only a link-bound token, which came from that user's session or was made for it, and
 * only the server of that very session, if it is the server of the token's user. A token that session 0 made itself
 * (NtCreateToken, an S4U logon one day) opens nobody's keys, as on Windows */
static struct x_peer *peer_of_token( struct token *token, const struct sid *sid )
{
    unsigned int i, subauth[5], session = token_link_session( token );
    struct x_peer *peer;

    if (!session || !is_user_account_sid( sid ) || !(peer = x_peer_of_session( session ))) return NULL;
    if (!accounts_own_sid( x_peer_uid( peer ), subauth )) return NULL;
    for (i = 0; i < 5; i++) if (subauth[i] != sid->sub_auth[i]) return NULL;
    return peer;
}

/* ---- the linked server's side ---- */

void x_protect_serve( struct x_peer *peer, const struct wex_x_header *hdr, const char *body, size_t size )
{
    unsigned int type = hdr->type | WEX_X_REPLY, status;
    struct wex_x_protect_req req;
    struct wex_x_protect_reply rep;
    struct wex_protect_key key;
    struct sid sid;
    size_t sid_size;
    int make;

    if (size < sizeof(req) || hdr->desc_size || size - sizeof(req) > sizeof(sid))
    {
        x_peer_reply( peer, type, hdr->call, STATUS_INVALID_PARAMETER, 0, NULL, 0 );
        return;
    }
    memcpy( &req, body, sizeof(req) );
    sid_size = size - sizeof(req);
    make = !!(req.flags & WEX_PROTECT_NEW);
    if (req.flags & ~WEX_PROTECT_NEW)
    {
        x_peer_reply( peer, type, hdr->call, STATUS_INVALID_PARAMETER, 0, NULL, 0 );
        return;
    }
    if (session0_server)
    {
        /* a user's server asks for the machine's key only (4.3): any user of the computer may */
        if (req.scope != WEX_PROTECT_SCOPE_MACHINE || sid_size)
        {
            x_peer_reply( peer, type, hdr->call, STATUS_ACCESS_DENIED, 0, NULL, 0 );
            return;
        }
        status = local_key( NULL, req.scope, make, make ? NULL : req.id, req.salt, &key );
    }
    else
    {
        /* session 0 asks for this server's user's key only (4.2): the channel is session 0's alone */
        if (sid_size) memcpy( &sid, body + sizeof(req), sid_size );
        if (req.scope != WEX_PROTECT_SCOPE_USER || !sid_size || !sid_valid_size( &sid, sid_size ) ||
            !equal_sid( &sid, security_server_user_sid() ))
        {
            x_peer_reply( peer, type, hdr->call, STATUS_ACCESS_DENIED, 0, NULL, 0 );
            return;
        }
        status = local_key( &sid, req.scope, make, make ? NULL : req.id, req.salt, &key );
    }
    if (status)
    {
        x_peer_reply( peer, type, hdr->call, status, 0, NULL, 0 );
        return;
    }
    memcpy( rep.key, key.key, sizeof(rep.key) );
    memcpy( rep.id, key.id, sizeof(rep.id) );
    memcpy( rep.salt, key.salt, sizeof(rep.salt) );
    x_peer_reply( peer, type, hdr->call, STATUS_SUCCESS, 0, &rep, sizeof(rep) );
    wex_secret_wipe( &key, sizeof(key) );
    wex_secret_wipe( &rep, sizeof(rep) );
}

/* ---- the requests ---- */

DECL_HANDLER(get_protect_key)
{
    struct token *token = thread_get_impersonation_token( current );
    struct wex_x_protect_req fwd;
    struct wex_protect_key out;
    const unsigned char *in = get_req_data();
    const struct sid *sid = NULL;
    int make = !!(req->flags & WEX_PROTECT_NEW);
    unsigned int status;

    reply->wait = 0;
    if ((req->scope != WEX_PROTECT_SCOPE_USER && req->scope != WEX_PROTECT_SCOPE_MACHINE) ||
        (req->flags & ~WEX_PROTECT_NEW) ||
        get_req_data_size() != (make ? 0 : WEX_PROTECT_ID_SIZE + WEX_PROTECT_SALT_SIZE))
    {
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }
    if (get_reply_max_size() < sizeof(out))
    {
        set_error( STATUS_BUFFER_TOO_SMALL );
        return;
    }
    if (!token)
    {
        set_error( STATUS_NO_TOKEN );
        return;
    }
    /* C2: a service holding only an identification or anonymous token gets no keys, in every server, and in session 0
     * before anything is forwarded */
    if (token_below_impersonation( token ))
    {
        set_error( STATUS_BAD_IMPERSONATION_LEVEL );
        return;
    }
    memset( &fwd, 0, sizeof(fwd) );
    fwd.scope = req->scope;
    fwd.flags = req->flags;
    if (make)
    {
        if (!wex_random( fwd.salt, sizeof(fwd.salt) ))
        {
            set_error( STATUS_INTERNAL_ERROR );
            return;
        }
    }
    else
    {
        memcpy( fwd.id, in, WEX_PROTECT_ID_SIZE );
        memcpy( fwd.salt, in + WEX_PROTECT_ID_SIZE, WEX_PROTECT_SALT_SIZE );
    }

    if (req->scope == WEX_PROTECT_SCOPE_MACHINE)
    {
        if (session0_client)  /* asked of session 0 (4.3); never a local file (C3) */
        {
            struct x_peer *peer = x_peer_of_session( 0 );

            if (!peer) set_error( STATUS_CONNECTION_DISCONNECTED );
            else forward_key( peer, &fwd, NULL, &reply->wait );
            return;
        }
    }
    else
    {
        if (!(sid = token_get_user_sid( token )))
        {
            set_error( STATUS_NO_TOKEN );
            return;
        }
        if (session0_server && !session0_own_sid( sid ))  /* forwarded to the user's own server (4.2) */
        {
            struct x_peer *peer = peer_of_token( token, sid );

            /* no server of the user's, or a token without a logon: the keys are closed (measurements 4, 8) */
            if (!peer) set_error( STATUS_NO_SUCH_LOGON_SESSION );
            else forward_key( peer, &fwd, sid, &reply->wait );
            return;
        }
    }
    status = local_key( sid, req->scope, make, make ? NULL : fwd.id, fwd.salt, &out );
    if (status)
    {
        set_error( status );
        return;
    }
    set_reply_data( &out, sizeof(out) );
    wex_secret_wipe( &out, sizeof(out) );
}

DECL_HANDLER(get_protect_key_result)
{
    struct protect_call *call;

    if (!(call = (struct protect_call *)get_handle_obj( current->process, req->wait, 0, &protect_call_ops ))) return;
    if (call->caller != current->process) set_error( STATUS_ACCESS_DENIED );
    else if (call->status == STATUS_PENDING) set_error( STATUS_PENDING );
    else if (call->status) set_error( call->status );
    else if (call->taken) set_error( STATUS_INVALID_HANDLE );  /* a key is handed out once */
    else if (get_reply_max_size() < sizeof(call->key)) set_error( STATUS_BUFFER_TOO_SMALL );
    else
    {
        set_reply_data( &call->key, sizeof(call->key) );
        wex_secret_wipe( &call->key, sizeof(call->key) );
        call->taken = 1;
    }
    release_object( call );
}

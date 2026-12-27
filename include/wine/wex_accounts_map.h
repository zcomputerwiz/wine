/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * The reader of /etc/wineexplorer/accounts.map (docs/E1_S4_ACCOUNTS_MAP.md): the server and the provisioning tool
 * (server/accounts.c) and WineExplorer's PAM module compile this one, so that no program uses a map that another refuses.
 * GPL, among the LGPL headers of this folder: only for programs under the GPL, never for a DLL of Wine.
 *
 * struct account_map takes 3.5 MB and parse_map() clears it whole: allocate it, and do not parse in a loop.
 */
#ifndef __WINE_WEX_ACCOUNTS_MAP_H
#define __WINE_WEX_ACCOUNTS_MAP_H

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "wex_accounts_status.h"
#include "wex_sysrun_conf.h"

#define MAP_LIMIT (1024 * 1024)
/* Every serialized record exceeds 40 bytes, so this bounds all records that
 * can fit in the map without imposing a smaller account-count ceiling. */
#define ACCOUNT_LIMIT (MAP_LIMIT / 40)
#define U32_MAX_VALUE UINT64_C(4294967295)

/* sid[]: the three subauthorities between 21 and the RID: the machine's, 0 0 0 for the legacy record, or the
 * domain's for a domain record (docs/DOMAIN_LOGON.md) */
struct account_record
{
    char name[64], key[33];
    uint32_t uid, rid, sid[3];
    int active, legacy, domain;
};

/* version 2 (docs/DOMAIN_LOGON.md) adds the joined domain to the header (domain[], domain_name) and a kind to
 * every record; version 1 maps are read and written as before */
struct account_map
{
    uint64_t generation, next_rid;
    uint32_t machine[3], domain[3];
    char domain_name[16];
    unsigned int version, count;
    struct account_record records[ACCOUNT_LIMIT];
};

/* Reserved RID of the built-in Administrator account (well-known machine-SID-500). */
#define BUILTIN_ADMIN_RID 500

/* a domain's flat (NetBIOS) name: 1 to 15 of the characters of an account name */
static int valid_domain_name( const char *s )
{
    return strlen( s ) <= 15 && wex_sysrun_conf_valid_name( s ) && !strchr( s, '$' );
}

/* DOMAIN\user, as Winbind names a domain user with "winbind use default domain = no"; the domain part goes to
 * *domain_len. The whole name fits an account name's 63 characters. */
static int valid_domain_account( const char *s, size_t *domain_len )
{
    const char *sep = strchr( s, '\\' );
    char flat[16];
    size_t len;

    if (!sep || strlen( s ) > 63 || (len = sep - s) == 0 || len > 15 || strchr( sep + 1, '\\' )) return 0;
    memcpy( flat, s, len );
    flat[len] = 0;
    if (!valid_domain_name( flat ) || !wex_sysrun_conf_valid_name( sep + 1 )) return 0;
    if (domain_len) *domain_len = len;
    return 1;
}

static int parse_number( const char *s, uint64_t max, uint64_t *value )
{
    uint64_t n = 0;
    if (!*s || (s[0] == '0' && s[1])) return 0;
    for (; *s; s++)
    {
        unsigned int digit = *s - '0';
        if (digit > 9 || digit > max || n > (max - digit) / 10) return 0;
        n = n * 10 + digit;
    }
    *value = n;
    return 1;
}

/* Root provisioning diagnostics only. The server keeps status-only replies;
 * no map contents or account records are emitted. */
#ifdef WEX_ACCOUNTS_TOOL
static void protection_error( const char *name, const char *reason, int fd, gid_t expected_gid )
{
    struct stat st;
    int saved_errno = errno;
    fprintf( stderr, "wex-accounts: protection: %s: %s", name ? name : "(null)", reason );
    if (fd >= 0 && !fstat( fd, &st ))
        fprintf( stderr, " uid=%lu gid=%lu mode=%04lo links=%lu", (unsigned long)st.st_uid,
                 (unsigned long)st.st_gid, (unsigned long)(st.st_mode & 07777), (unsigned long)st.st_nlink );
    if (expected_gid != (gid_t)-1) fprintf( stderr, " expected_gid=%lu", (unsigned long)expected_gid );
    fputc( '\n', stderr );
    errno = saved_errno;
}
#else
#define protection_error(name, reason, fd, gid) ((void)(name))
#endif

/* NAME in the folder DIR: root's own file that nobody else writes, of the group GID ((gid_t)-1: any) */
static enum wex_account_status read_protected( int dir, const char *name, gid_t gid,
                                              char **text, size_t *length )
{
    struct stat before, after;
    enum wex_account_status status = WEX_ACCOUNT_MAP_UNREADABLE;
    size_t used = 0;
    ssize_t n;
    int fd;
    char *buf = NULL;

    *text = NULL;
    if ((fd = openat( dir, name, O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC )) == -1)
    {
        int error = errno;
        protection_error( name, strerror(error), -1, gid );
        return error == ELOOP ? WEX_ACCOUNT_MAP_UNPROTECTED : status;
    }
    if (fstat( fd, &before ))
    { protection_error( name, "file stat failed", fd, gid ); goto done; }
    status = WEX_ACCOUNT_MAP_UNPROTECTED;
    if (!S_ISREG( before.st_mode ))
    { protection_error( name, "not a regular file", fd, gid ); goto done; }
    if (before.st_uid)
    { protection_error( name, "owner is not root", fd, gid ); goto done; }
    if (before.st_mode & 0022)
    { protection_error( name, "group/other writable", fd, gid ); goto done; }
    if (before.st_nlink != 1)
    { protection_error( name, "link count is not one", fd, gid ); goto done; }
    if (!wex_sysrun_conf_no_acl( fd ))
    { protection_error( name, "extended access ACL or ACL query failure", fd, gid ); goto done; }
    if (gid != (gid_t)-1 && before.st_gid != gid)
    { protection_error( name, "group mismatch", fd, gid ); goto done; }
    status = WEX_ACCOUNT_MAP_INVALID;
    if (before.st_size <= 0 || before.st_size > MAP_LIMIT) goto done;
    status = WEX_ACCOUNT_MAP_UNREADABLE;
    if (!(buf = malloc( (size_t)before.st_size + 1 ))) goto done;
    while (used < (size_t)before.st_size)
    {
        n = read( fd, buf + used, (size_t)before.st_size - used );
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) goto done;
        used += n;
    }
    if (fstat( fd, &after ) || before.st_size != after.st_size ||
        before.st_mtime != after.st_mtime || before.st_ctime != after.st_ctime) goto done;
    status = WEX_ACCOUNT_MAP_INVALID;
    if (memchr( buf, 0, used ) || buf[used - 1] != '\n') goto done;
    buf[used] = 0;
    *text = buf;
    *length = used;
    buf = NULL;
    status = WEX_ACCOUNT_OK;
done:
    free( buf );
    close( fd );
    return status;
}

/* Split exact single-space fields. No ignored lines, trailing fields, signs,
 * whitespace variants or alternate numeric representations in the map. */
static int fields( char *line, char **out, unsigned int count )
{
    unsigned int i;
    for (i = 0; i < count; i++)
    {
        out[i] = line;
        if (!*line) return 0;
        line = strchr( line, ' ' );
        if (i == count - 1) return !line;
        if (!line) return 0;
        *line++ = 0;
    }
    return 0;
}

/* Version 1:
 *   WEXACCOUNTS 1 <generation> <next_rid> <machine_a> <machine_b> <machine_c>
 *   <name> <uid> <key> <active|tombstone> 21 <a> <b> <c> <rid>
 * Version 2 (docs/DOMAIN_LOGON.md) adds the joined domain and a kind to every record:
 *   WEXACCOUNTS 2 <generation> <next_rid> <machine_a> <machine_b> <machine_c> <domain_a> <domain_b> <domain_c> <DOMAIN>
 *   <name> <uid> <key> <active|tombstone> <local|domain> 21 <a> <b> <c> <rid>
 * A local record follows the rules of version 1. A domain record is named DOMAIN\user, has a UID of 1000 or more
 * and the domain RID as it is (500 or more); while active its SID and name are of the header's domain, as a
 * tombstone they may be of a domain the machine left. Anything else makes the whole map invalid, as in
 * version 1: a damaged map denies every lookup rather than drop or re-pick identities. */
static enum wex_account_status parse_map( char *buf, struct account_map *map )
{
    char *line = buf, *next, *v[11];
    unsigned int i, j, f;
    uint64_t n;
    int legacy = 0;

    memset( map, 0, sizeof(*map) );
    next = strchr( line, '\n' );
    *next++ = 0;
    if (!strncmp( line, "WEXACCOUNTS 1 ", 14 )) map->version = 1;
    else if (!strncmp( line, "WEXACCOUNTS 2 ", 14 )) map->version = 2;
    else return WEX_ACCOUNT_MAP_INVALID;
    if (!fields( line, v, map->version == 1 ? 7 : 11 ) ||
        !parse_number( v[2], UINT64_MAX, &map->generation ) || !map->generation ||
        !parse_number( v[3], U32_MAX_VALUE + 1, &map->next_rid ) || map->next_rid < 1001)
        return WEX_ACCOUNT_MAP_INVALID;
    for (i = 0; i < 3; i++)
    {
        if (!parse_number( v[4 + i], U32_MAX_VALUE, &n ) || !n) return WEX_ACCOUNT_MAP_INVALID;
        map->machine[i] = n;
    }
    if (map->version == 2)
    {
        for (i = 0; i < 3; i++)
        {
            if (!parse_number( v[7 + i], U32_MAX_VALUE, &n ) || !n) return WEX_ACCOUNT_MAP_INVALID;
            map->domain[i] = n;
        }
        /* the domain is not the machine */
        if (!memcmp( map->domain, map->machine, sizeof(map->domain) )) return WEX_ACCOUNT_MAP_INVALID;
        if (!valid_domain_name( v[10] )) return WEX_ACCOUNT_MAP_INVALID;
        strcpy( map->domain_name, v[10] );
    }
    for (line = next; *line; line = next)
    {
        struct account_record *r;
        if (map->count == ACCOUNT_LIMIT) return WEX_ACCOUNT_MAP_INVALID;
        next = strchr( line, '\n' );
        *next++ = 0;
        if (!fields( line, v, map->version == 1 ? 9 : 10 )) return WEX_ACCOUNT_MAP_INVALID;
        r = &map->records[map->count++];
        /* f: the first SID field ("21") */
        f = 4;
        if (map->version == 2)
        {
            if (!strcmp( v[4], "domain" )) r->domain = 1;
            else if (strcmp( v[4], "local" )) return WEX_ACCOUNT_MAP_INVALID;
            f = 5;
        }
        if (!(r->domain ? valid_domain_account( v[0], NULL ) : wex_sysrun_conf_valid_name( v[0] )) ||
            !parse_number( v[1], U32_MAX_VALUE - 1, &n ) || !n)
            return WEX_ACCOUNT_MAP_INVALID;
        strcpy( r->name, v[0] );
        r->uid = n;
        if (strlen( v[2] ) != 32 || strspn( v[2], "0123456789abcdef" ) != 32 ||
            !strcmp( v[2], "00000000000000000000000000000000" )) return WEX_ACCOUNT_MAP_INVALID;
        strcpy( r->key, v[2] );
        if (!strcmp( v[3], "active" )) r->active = 1;
        else if (strcmp( v[3], "tombstone" )) return WEX_ACCOUNT_MAP_INVALID;
        /* The SID is written as five decimal subauthorities after S-1-5,
         * avoiding any platform-dependent native SID layout. */
        if (strcmp( v[f], "21" )) return WEX_ACCOUNT_MAP_INVALID;
        for (i = 0; i < 3; i++)
        {
            if (!parse_number( v[f + 1 + i], U32_MAX_VALUE, &n )) return WEX_ACCOUNT_MAP_INVALID;
            r->sid[i] = n;
        }
        if (!parse_number( v[f + 4], U32_MAX_VALUE, &n )) return WEX_ACCOUNT_MAP_INVALID;
        r->rid = n;
        if (r->domain)
        {
            size_t len;

            valid_domain_account( r->name, &len );
            if (!r->sid[0] || !r->sid[1] || !r->sid[2] || r->uid < 1000 || r->rid < 500 ||
                !memcmp( r->sid, map->machine, sizeof(r->sid) )) return WEX_ACCOUNT_MAP_INVALID;
            if (r->active && (memcmp( r->sid, map->domain, sizeof(r->sid) ) || strlen( map->domain_name ) != len ||
                strncmp( r->name, map->domain_name, len ))) return WEX_ACCOUNT_MAP_INVALID;
        }
        else
        {
            for (i = 0; i < 3; i++)
                if (r->sid[i] != map->machine[i] && r->sid[i] != 0) return WEX_ACCOUNT_MAP_INVALID;
            r->legacy = !r->sid[0] && !r->sid[1] && !r->sid[2];
            if (!r->legacy && memcmp( r->sid, map->machine, sizeof(r->sid) )) return WEX_ACCOUNT_MAP_INVALID;
        }
        for (j = 0; j + 1 < map->count; j++)
        {
            const struct account_record *old = &map->records[j];
            /* every SID once, tombstones included */
            if (!memcmp( old->sid, r->sid, sizeof(r->sid) ) && old->rid == r->rid) return WEX_ACCOUNT_SID_COLLISION;
            if (!strcmp( old->key, r->key ) || (old->active && r->active &&
                (old->uid == r->uid || !strcmp( old->name, r->name )))) return WEX_ACCOUNT_MAP_INVALID;
        }
        if (r->domain) continue;
        if (r->legacy)
        {
            if (legacy++ || r->rid != 1000) return WEX_ACCOUNT_LEGACY_CONFLICT;
        }
        /* Counter RIDs start at 1001; RID 500 is the reserved built-in
         * Administrator. The SID collision check above keeps it unique. */
        else if (r->rid != BUILTIN_ADMIN_RID && (r->rid < 1001 || r->rid >= map->next_rid))
            return WEX_ACCOUNT_MAP_INVALID;
    }
    return WEX_ACCOUNT_OK;
}

#endif /* __WINE_WEX_ACCOUNTS_MAP_H */

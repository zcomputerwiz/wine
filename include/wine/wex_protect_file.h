/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * The protector file of an account's CryptProtectData secrets (WEXPROT; WineExplorer docs/DPAPI_SECRETS.md 4.8.2): its numbers and the one
 * reader. The server (server/wex_protect.c) and WineExplorer's login module (src/pam_wexprotect/wexprot.c) compile this one, so
 * that both take the same files. GPL, among the LGPL headers of this folder: only for programs under the GPL, never for a DLL of Wine.
 *
 * All integers are little endian:
 *   "WEXPROT\0", u16 version, u16 SID length, SID, u32 record count,
 *   per record: id (16), u64 creation time, kcv (16), u32 protector count,
 *     per protector: u16 type, u16 state, u32 payload length, payload.
 * The current record is the first. When two records have the same id, the first counts. Types and states that a program does not know are
 * skipped, and kept as they are when it writes the file.
 */
#ifndef __WINE_WEX_PROTECT_FILE_H
#define __WINE_WEX_PROTECT_FILE_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define WEXPROT_MAX         65536   /* no longer file is read */
#define WEXPROT_VERSION     1
#define WEXPROT_ID_SIZE     16
#define WEXPROT_KCV_SIZE    16
#define WEXPROT_SECRET_SIZE 32
#define WEXPROT_SID_MIN     8
#define WEXPROT_SID_MAX     68      /* 15 subauthorities */

/* WEXPROT_FILE: the payload is the secret itself. WEXPROT_LINK: an older record's secret, sealed with a newer record's (only the login
 * module reads it) */
enum { WEXPROT_PASSWORD = 1, WEXPROT_FILE = 2, WEXPROT_DOMAIN_BACKUP = 3, WEXPROT_LINK = 4 };
/* WEXPROT_KEPT: a "file" protector that stays beside a password on purpose (automatic logon, 4.11) */
enum { WEXPROT_ACTIVE = 0, WEXPROT_PENDING = 1, WEXPROT_KEPT = 2 };

static const uint8_t wexprot_magic[8] = { 'W','E','X','P','R','O','T',0 };

/* a walk through the file, in its order: wexprot_open, then for each record wexprot_next_record and for each of its protectors
 * wexprot_next_protector, then wexprot_at_end. Nothing is copied or allocated: what they give points into the data. A count is believed only as
 * far as the bytes go */
struct wexprot_reader
{
    const uint8_t *p;
    size_t         left;
    uint32_t       records;     /* still to come */
    uint32_t       protectors;  /* of the current record, still to come */
};

struct wexprot_record_head
{
    const uint8_t *id;          /* WEXPROT_ID_SIZE */
    const uint8_t *kcv;         /* WEXPROT_KCV_SIZE */
    uint64_t       time;
};

struct wexprot_protector_head
{
    uint16_t       type;
    uint16_t       state;
    uint32_t       len;
    const uint8_t *payload;
};

static inline const uint8_t *wexprot_take( struct wexprot_reader *r, size_t size )
{
    const uint8_t *ret = r->p;

    if (r->left < size) return NULL;
    r->p += size;
    r->left -= size;
    return ret;
}

static inline int wexprot_take_int( struct wexprot_reader *r, unsigned int size, uint64_t *val )
{
    const uint8_t *p = wexprot_take( r, size );
    unsigned int i;

    if (!p) return 0;
    for (*val = 0, i = 0; i < size; i++) *val |= (uint64_t)p[i] << (8 * i);
    return 1;
}

/* a SID's length follows from its subauthority count */
static inline int wexprot_valid_sid( const uint8_t *sid, size_t len )
{
    return len >= WEXPROT_SID_MIN && len <= WEXPROT_SID_MAX && sid[0] == 1 && len == 8 + 4 * (size_t)sid[1];
}

/* 1 when the header is right; the file's SID in *sid and *sid_len */
static inline int wexprot_open( struct wexprot_reader *r, const void *data, size_t size, const uint8_t **sid, size_t *sid_len )
{
    uint64_t version, len, count;
    const uint8_t *p;

    r->p = data;
    r->left = size;
    r->records = r->protectors = 0;
    if (size > WEXPROT_MAX || !(p = wexprot_take( r, sizeof(wexprot_magic) )) || memcmp( p, wexprot_magic, sizeof(wexprot_magic) ) ||
        !wexprot_take_int( r, 2, &version ) || version != WEXPROT_VERSION || !wexprot_take_int( r, 2, &len ) ||
        !(*sid = wexprot_take( r, len )) || !wexprot_valid_sid( *sid, len ) || !wexprot_take_int( r, 4, &count ))
        return 0;
    *sid_len = len;
    r->records = count;
    return 1;
}

/* 1 and the record; 0 when there is none left; -1 when the file is malformed (also when protectors of the last one were not read) */
static inline int wexprot_next_record( struct wexprot_reader *r, struct wexprot_record_head *rec )
{
    uint64_t count;

    if (r->protectors) return -1;
    if (!r->records) return 0;
    if (!(rec->id = wexprot_take( r, WEXPROT_ID_SIZE )) || !wexprot_take_int( r, 8, &rec->time ) ||
        !(rec->kcv = wexprot_take( r, WEXPROT_KCV_SIZE )) || !wexprot_take_int( r, 4, &count ))
        return -1;
    r->records--;
    r->protectors = count;
    return 1;
}

/* the same for the current record's protectors */
static inline int wexprot_next_protector( struct wexprot_reader *r, struct wexprot_protector_head *prot )
{
    uint64_t type, state, len;

    if (!r->protectors) return 0;
    if (!wexprot_take_int( r, 2, &type ) || !wexprot_take_int( r, 2, &state ) || !wexprot_take_int( r, 4, &len ) ||
        !(prot->payload = wexprot_take( r, len )))
        return -1;
    prot->type = type;
    prot->state = state;
    prot->len = len;
    r->protectors--;
    return 1;
}

/* the whole file has been read, and nothing comes after the last record (a versioned format) */
static inline int wexprot_at_end( const struct wexprot_reader *r )
{
    return !r->left && !r->records && !r->protectors;
}

/* may the payload be the secret itself? Its check value (kcv) says whether it is the record's */
static inline int wexprot_is_file_secret( const struct wexprot_protector_head *prot )
{
    return prot->type == WEXPROT_FILE && prot->state <= WEXPROT_KEPT && prot->len == WEXPROT_SECRET_SIZE;
}

#endif /* __WINE_WEX_PROTECT_FILE_H */

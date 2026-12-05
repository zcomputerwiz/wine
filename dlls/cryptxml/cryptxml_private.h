/* CryptXML private definitions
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

#ifndef __WINE_CRYPTXML_PRIVATE_H
#define __WINE_CRYPTXML_PRIVATE_H

#include <limits.h>
#include <stdint.h>

/* document tree */

enum node_type
{
    NODE_DOCUMENT,
    NODE_ELEMENT,
    NODE_TEXT,
    NODE_COMMENT,
    NODE_PI,
};

struct attr
{
    const WCHAR *prefix;
    const WCHAR *local;
    const WCHAR *uri;
    const WCHAR *value;
};

struct node
{
    enum node_type type;
    struct node   *parent;
    struct node   *first;
    struct node   *last;
    struct node   *next;
    const WCHAR   *prefix;  /* element */
    const WCHAR   *local;   /* element, PI target */
    const WCHAR   *uri;     /* element */
    const WCHAR   *value;   /* text, comment, PI data */
    UINT           value_len;
    struct attr   *attrs;   /* attributes and namespace declarations */
    UINT           attr_count;
};

static inline BOOL is_nsdecl( const struct attr *attr )
{
    return !wcscmp( attr->prefix, L"xmlns" ) || (!attr->prefix[0] && !wcscmp( attr->local, L"xmlns" ));
}

static inline const WCHAR *nsdecl_prefix( const struct attr *attr )
{
    return attr->prefix[0] ? attr->local : L"";
}

static inline struct node *first_element( const struct node *node )
{
    struct node *child;
    for (child = node->first; child; child = child->next) if (child->type == NODE_ELEMENT) return child;
    return NULL;
}

static inline struct node *next_element( const struct node *node )
{
    struct node *next;
    for (next = node->next; next; next = next->next) if (next->type == NODE_ELEMENT) return next;
    return NULL;
}

static inline const WCHAR *get_attr( const struct node *node, const WCHAR *local )
{
    UINT i;
    for (i = 0; i < node->attr_count; i++)
    {
        const struct attr *attr = &node->attrs[i];
        if (!attr->prefix[0] && !is_nsdecl( attr ) && !wcscmp( attr->local, local )) return attr->value;
    }
    return NULL;
}

/* growable buffers */

/* at most this many characters: a canonical form must convert to UTF-8 with int lengths, whole */
#define MAX_STRBUF_LEN (INT_MAX / 3)

struct strbufW
{
    WCHAR *str;
    SIZE_T len;
    SIZE_T size;
    BOOL   error;
};

void strbufW_append( struct strbufW *buf, const WCHAR *str, SIZE_T len );
void strbufW_appendz( struct strbufW *buf, const WCHAR *str );

/* canonicalization */

enum c14n_method
{
    C14N_UNSUPPORTED,
    C14N_INCLUSIVE,
    C14N_EXCLUSIVE,
};

enum c14n_method get_c14n_method( const WCHAR *alg, BOOL *comments );
HRESULT canonicalize( const struct node *apex, const struct node *exclude, enum c14n_method method,
                      BOOL comments, BYTE **ret, ULONG *ret_len );

#endif /* __WINE_CRYPTXML_PRIVATE_H */

/* Canonical XML 1.0 and Exclusive XML Canonicalization 1.0 over cryptxml's document tree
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

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#include "windef.h"
#include "winbase.h"
#include "winnls.h"

#include "cryptxml_private.h"

static const WCHAR alg_c14n[]     = L"http://www.w3.org/TR/2001/REC-xml-c14n-20010315";
static const WCHAR alg_c14n_c[]   = L"http://www.w3.org/TR/2001/REC-xml-c14n-20010315#WithComments";
static const WCHAR alg_exc[]      = L"http://www.w3.org/2001/10/xml-exc-c14n#";
static const WCHAR alg_exc_c[]    = L"http://www.w3.org/2001/10/xml-exc-c14n#WithComments";

void strbufW_append( struct strbufW *buf, const WCHAR *str, SIZE_T len )
{
    if (buf->error) return;
    /* buf->len never exceeds MAX_STRBUF_LEN, so neither the sums nor the byte sizes below can wrap */
    if (len > MAX_STRBUF_LEN - buf->len)
    {
        buf->error = TRUE;
        return;
    }
    if (buf->len + len + 1 > buf->size)
    {
        SIZE_T new_size = max( buf->len + len + 1, min( max( 256, buf->size * 2 ), MAX_STRBUF_LEN + 1 ) );
        WCHAR *new_str;

        if (!(new_str = realloc( buf->str, new_size * sizeof(WCHAR) )))
        {
            buf->error = TRUE;
            return;
        }
        buf->str = new_str;
        buf->size = new_size;
    }
    memcpy( buf->str + buf->len, str, len * sizeof(WCHAR) );
    buf->len += len;
    buf->str[buf->len] = 0;
}

void strbufW_appendz( struct strbufW *buf, const WCHAR *str )
{
    strbufW_append( buf, str, wcslen( str ) );
}

struct nsmap
{
    const WCHAR  *prefix;
    const WCHAR  *uri;
    struct nsmap *next;
};

struct c14n
{
    struct strbufW  out;
    const struct node *apex;
    const struct node *exclude;
    BOOL            comments;
    BOOL            exclusive;
};

static const WCHAR *nsmap_lookup( const struct nsmap *map, const WCHAR *prefix )
{
    for (; map; map = map->next) if (!wcscmp( map->prefix, prefix )) return map->uri;
    return NULL;
}

/* namespace in scope for an element of the input document */
static const WCHAR *scope_lookup( const struct node *node, const WCHAR *prefix )
{
    UINT i;

    if (!wcscmp( prefix, L"xml" )) return L"http://www.w3.org/XML/1998/namespace";
    for (; node && node->type == NODE_ELEMENT; node = node->parent)
    {
        for (i = 0; i < node->attr_count; i++)
            if (is_nsdecl( &node->attrs[i] ) && !wcscmp( nsdecl_prefix( &node->attrs[i] ), prefix ))
                return node->attrs[i].value;
    }
    return prefix[0] ? NULL : L"";
}

static void put_escaped( struct strbufW *out, const WCHAR *str, SIZE_T len, BOOL attr )
{
    SIZE_T i, start = 0;

    for (i = 0; i < len; i++)
    {
        const WCHAR *rep = NULL;
        switch (str[i])
        {
        case '&':  rep = L"&amp;"; break;
        case '<':  rep = L"&lt;"; break;
        case '>':  if (!attr) rep = L"&gt;"; break;
        case '"':  if (attr) rep = L"&quot;"; break;
        case '\t': if (attr) rep = L"&#x9;"; break;
        case '\n': if (attr) rep = L"&#xA;"; break;
        case '\r': rep = L"&#xD;"; break;
        }
        if (!rep) continue;
        strbufW_append( out, str + start, i - start );
        strbufW_appendz( out, rep );
        start = i + 1;
    }
    strbufW_append( out, str + start, len - start );
}

static void put_qname( struct strbufW *out, const WCHAR *prefix, const WCHAR *local )
{
    if (prefix && prefix[0])
    {
        strbufW_appendz( out, prefix );
        strbufW_append( out, L":", 1 );
    }
    strbufW_appendz( out, local );
}

struct ns_out
{
    const WCHAR *prefix;
    const WCHAR *uri;
};

static int __cdecl ns_cmp( const void *a, const void *b )
{
    const struct ns_out *x = a, *y = b;
    return wcscmp( x->prefix, y->prefix );
}

static int __cdecl attr_cmp( const void *a, const void *b )
{
    const struct attr *x = *(const struct attr **)a, *y = *(const struct attr **)b;
    int ret = wcscmp( x->uri, y->uri );
    return ret ? ret : wcscmp( x->local, y->local );
}

static BOOL add_ns_candidate( struct ns_out *list, UINT *count, UINT max, const WCHAR *prefix, const WCHAR *uri )
{
    UINT i;
    for (i = 0; i < *count; i++) if (!wcscmp( list[i].prefix, prefix )) return TRUE;
    if (*count == max) return FALSE;
    list[*count].prefix = prefix;
    list[*count].uri = uri;
    (*count)++;
    return TRUE;
}

static void c14n_children( struct c14n *c, const struct node *node, const struct nsmap *rendered );

static UINT count_nsdecls( const struct node *node )
{
    UINT i, count = 0;
    for (i = 0; i < node->attr_count; i++) if (is_nsdecl( &node->attrs[i] )) count++;
    return count;
}

/* Scratch storage is sized from what the element can render and released with the element. In Canonical XML
 * every element but the apex can only add its own declarations, since its parent rendered all others. */
static void c14n_element( struct c14n *c, const struct node *node, const struct nsmap *rendered )
{
    const struct attr **attrs = NULL;
    struct ns_out *ns = NULL;
    struct nsmap *entries = NULL;
    const struct nsmap *map = rendered;
    const struct node *anc;
    UINT i, ns_count = 0, attr_count = 0, ns_max = 0, attr_max;

    /* gather the candidate namespace declarations */
    if (c->exclusive) ns_max = 1 + node->attr_count;
    else if (node == c->apex)
        for (anc = node; anc && anc->type == NODE_ELEMENT; anc = anc->parent) ns_max += count_nsdecls( anc );
    else ns_max = count_nsdecls( node );
    if (ns_max && !(ns = calloc( ns_max, sizeof(*ns) ))) goto oom;

    if (!c->exclusive)
    {
        /* the namespaces in scope, nearest declaration first */
        for (anc = node; anc && anc->type == NODE_ELEMENT; anc = (node == c->apex) ? anc->parent : NULL)
        {
            for (i = 0; i < anc->attr_count; i++)
            {
                const struct attr *attr = &anc->attrs[i];
                if (!is_nsdecl( attr )) continue;
                add_ns_candidate( ns, &ns_count, ns_max, nsdecl_prefix( attr ), attr->value );
            }
        }
    }
    else
    {
        /* visibly utilized prefixes */
        const WCHAR *uri;

        if ((uri = scope_lookup( node, node->prefix )))
            add_ns_candidate( ns, &ns_count, ns_max, node->prefix, uri );
        for (i = 0; i < node->attr_count; i++)
        {
            const struct attr *attr = &node->attrs[i];
            if (is_nsdecl( attr ) || !attr->prefix[0] || !wcscmp( attr->prefix, L"xml" )) continue;
            if ((uri = scope_lookup( node, attr->prefix )))
                add_ns_candidate( ns, &ns_count, ns_max, attr->prefix, uri );
        }
    }

    /* drop what the nearest output ancestor already rendered */
    for (i = 0; i < ns_count;)
    {
        const WCHAR *prev = nsmap_lookup( rendered, ns[i].prefix );
        BOOL drop;

        if (!wcscmp( ns[i].prefix, L"xml" )) drop = TRUE;
        else if (!ns[i].prefix[0] && !ns[i].uri[0]) drop = !prev || !prev[0];
        else drop = prev && !wcscmp( prev, ns[i].uri );

        if (drop) ns[i] = ns[--ns_count];
        else i++;
    }
    if (ns_count) qsort( ns, ns_count, sizeof(*ns), ns_cmp );

    /* attributes, with xml:* attributes inherited by the apex in Canonical XML 1.0 */
    attr_max = node->attr_count;
    if (!c->exclusive && node == c->apex)
    {
        for (anc = node->parent; anc && anc->type == NODE_ELEMENT; anc = anc->parent)
            for (i = 0; i < anc->attr_count; i++)
                if (!wcscmp( anc->attrs[i].prefix, L"xml" )) attr_max++;
    }
    if (attr_max && !(attrs = calloc( attr_max, sizeof(*attrs) ))) goto oom;
    for (i = 0; i < node->attr_count; i++)
        if (!is_nsdecl( &node->attrs[i] )) attrs[attr_count++] = &node->attrs[i];
    if (!c->exclusive && node == c->apex)
    {
        for (anc = node->parent; anc && anc->type == NODE_ELEMENT; anc = anc->parent)
        {
            for (i = 0; i < anc->attr_count; i++)
            {
                const struct attr *attr = &anc->attrs[i];
                UINT j;

                if (wcscmp( attr->prefix, L"xml" )) continue;
                for (j = 0; j < attr_count; j++)
                    if (!wcscmp( attrs[j]->prefix, L"xml" ) && !wcscmp( attrs[j]->local, attr->local )) break;
                if (j == attr_count) attrs[attr_count++] = attr;
            }
        }
    }
    if (attr_count) qsort( attrs, attr_count, sizeof(*attrs), attr_cmp );

    if (ns_count && !(entries = calloc( ns_count, sizeof(*entries) ))) goto oom;

    strbufW_append( &c->out, L"<", 1 );
    put_qname( &c->out, node->prefix, node->local );
    for (i = 0; i < ns_count; i++)
    {
        strbufW_appendz( &c->out, ns[i].prefix[0] ? L" xmlns:" : L" xmlns" );
        strbufW_appendz( &c->out, ns[i].prefix );
        strbufW_append( &c->out, L"=\"", 2 );
        put_escaped( &c->out, ns[i].uri, wcslen( ns[i].uri ), TRUE );
        strbufW_append( &c->out, L"\"", 1 );

        entries[i].prefix = ns[i].prefix;
        entries[i].uri = ns[i].uri;
        entries[i].next = (struct nsmap *)map;
        map = &entries[i];
    }
    for (i = 0; i < attr_count; i++)
    {
        strbufW_append( &c->out, L" ", 1 );
        put_qname( &c->out, attrs[i]->prefix, attrs[i]->local );
        strbufW_append( &c->out, L"=\"", 2 );
        put_escaped( &c->out, attrs[i]->value, wcslen( attrs[i]->value ), TRUE );
        strbufW_append( &c->out, L"\"", 1 );
    }
    strbufW_append( &c->out, L">", 1 );
    free( attrs );
    free( ns );

    c14n_children( c, node, map );
    free( entries );

    strbufW_append( &c->out, L"</", 2 );
    put_qname( &c->out, node->prefix, node->local );
    strbufW_append( &c->out, L">", 1 );
    return;

oom:
    free( attrs );
    free( ns );
    c->out.error = TRUE;
}

static void c14n_node( struct c14n *c, const struct node *node, const struct nsmap *rendered )
{
    if (node == c->exclude) return;

    switch (node->type)
    {
    case NODE_ELEMENT:
        c14n_element( c, node, rendered );
        break;
    case NODE_TEXT:
        put_escaped( &c->out, node->value, node->value_len, FALSE );
        break;
    case NODE_COMMENT:
        if (!c->comments) break;
        strbufW_append( &c->out, L"<!--", 4 );
        strbufW_append( &c->out, node->value, node->value_len );
        strbufW_append( &c->out, L"-->", 3 );
        break;
    case NODE_PI:
        strbufW_append( &c->out, L"<?", 2 );
        strbufW_appendz( &c->out, node->local );
        if (node->value_len)
        {
            strbufW_append( &c->out, L" ", 1 );
            strbufW_append( &c->out, node->value, node->value_len );
        }
        strbufW_append( &c->out, L"?>", 2 );
        break;
    case NODE_DOCUMENT:
        break;
    }
}

static void c14n_children( struct c14n *c, const struct node *node, const struct nsmap *rendered )
{
    const struct node *child;
    for (child = node->first; child; child = child->next) c14n_node( c, child, rendered );
}

static void c14n_document( struct c14n *c, const struct node *doc )
{
    const struct node *child;
    BOOL after_root = FALSE;

    for (child = doc->first; child; child = child->next)
    {
        if (child == c->exclude) continue;
        if (child->type == NODE_COMMENT && !c->comments) continue;
        if (child->type == NODE_ELEMENT)
        {
            c14n_node( c, child, NULL );
            after_root = TRUE;
            continue;
        }
        if (after_root) strbufW_append( &c->out, L"\n", 1 );
        c14n_node( c, child, NULL );
        if (!after_root) strbufW_append( &c->out, L"\n", 1 );
    }
}

/* Canonical XML 1.1 is not supported, like native: its xml:base fixup and its rules for xml:id are not
 * implemented, and running it as 1.0 would let a changed base URI pass. */
enum c14n_method get_c14n_method( const WCHAR *alg, BOOL *comments )
{
    if (!alg) return C14N_UNSUPPORTED;
    *comments = FALSE;
    if (!wcscmp( alg, alg_c14n )) return C14N_INCLUSIVE;
    if (!wcscmp( alg, alg_exc )) return C14N_EXCLUSIVE;
    *comments = TRUE;
    if (!wcscmp( alg, alg_c14n_c )) return C14N_INCLUSIVE;
    if (!wcscmp( alg, alg_exc_c )) return C14N_EXCLUSIVE;
    return C14N_UNSUPPORTED;
}

/* MAX_STRBUF_LEN keeps the length and the UTF-8 size (3 bytes per WCHAR at most) within an int, so the whole
 * text is converted, never a prefix */
static HRESULT to_utf8( const WCHAR *str, SIZE_T len, BYTE **ret, ULONG *ret_len )
{
    int size;

    if (len > MAX_STRBUF_LEN) return E_OUTOFMEMORY;
    size = WideCharToMultiByte( CP_UTF8, 0, str, (int)len, NULL, 0, NULL, NULL );
    if (len && size <= 0) return E_FAIL;
    if (!(*ret = malloc( max( size, 1 ) ))) return E_OUTOFMEMORY;
    WideCharToMultiByte( CP_UTF8, 0, str, (int)len, (char *)*ret, size, NULL, NULL );
    *ret_len = size;
    return S_OK;
}

/* Canonicalizes the subtree of apex (an element or the document), leaving out exclude. Exclusive canonicalization
 * has no InclusiveNamespaces PrefixList: native ignores one on SignedInfo's method and refuses a transform that
 * has one. */
HRESULT canonicalize( const struct node *apex, const struct node *exclude, enum c14n_method method,
                             BOOL comments, BYTE **ret, ULONG *ret_len )
{
    struct c14n c;
    HRESULT hr;

    memset( &c, 0, sizeof(c) );
    c.apex = apex;
    c.exclude = exclude;
    c.comments = comments;
    c.exclusive = (method == C14N_EXCLUSIVE);

    strbufW_append( &c.out, L"", 0 );
    if (apex->type == NODE_DOCUMENT) c14n_document( &c, apex );
    else c14n_node( &c, apex, NULL );

    if (c.out.error) hr = E_OUTOFMEMORY;
    else hr = to_utf8( c.out.str, c.out.len, ret, ret_len );

    free( c.out.str );
    return hr;
}

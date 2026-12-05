/* CryptXML Implementation
 *
 * Copyright (C) 2025 Mohamad Al-Jaf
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

#define COBJMACROS
#include "windef.h"
#include "winbase.h"
#include "winnls.h"
#include "objbase.h"
#include "shlwapi.h"
#include "initguid.h"
#include "xmllite.h"
#include "cryptxml.h"
#include "cryptxml_private.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(cryptxml);

#define DOC_MAGIC 0x584d4c44
#define SIG_MAGIC 0x5349474e
#define REF_MAGIC 0x52454646

/* native's default limits: elements nested more deeply or with more attributes fail the decode with
 * WS_E_QUOTA_EXCEEDED, more signatures than CRYPT_XML_PROPERTY_MAX_SIGNATURES with
 * CRYPT_XML_E_TOO_MANY_SIGNATURES */
#define MAX_DEPTH          31
#define MAX_ATTRIBUTES     128
#define DEFAULT_MAX_SIGNATURES 16

static const WCHAR ns_dsig[]      = L"http://www.w3.org/2000/09/xmldsig#";
static const WCHAR ns_xml[]       = L"http://www.w3.org/XML/1998/namespace";
static const WCHAR alg_enveloped[] = L"http://www.w3.org/2000/09/xmldsig#enveloped-signature";
static const WCHAR alg_base64[]   = L"http://www.w3.org/2000/09/xmldsig#base64";

/* simple allocation list, everything is released with the document */

struct heap
{
    void  **ptrs;
    SIZE_T  count;
    SIZE_T  size;
    SIZE_T  limit;      /* CRYPT_XML_PROPERTY_MAX_HEAP_SIZE, 0 for none */
    SIZE_T  used;
    BOOL    exceeded;
};

/* Allocations counted against the heap limit. Like native, the document's text is not counted. */
static void *heap_alloc_ex( struct heap *heap, SIZE_T size, BOOL counted )
{
    void *ret;

    if (counted && heap->limit)
    {
        if (size > heap->limit - heap->used)
        {
            heap->exceeded = TRUE;
            return NULL;
        }
        heap->used += size;
    }
    if (heap->count == heap->size)
    {
        SIZE_T new_size = max( 64, heap->size * 2 );
        void **new_ptrs;

        if (new_size > SIZE_MAX / sizeof(*new_ptrs)) return NULL;
        if (!(new_ptrs = realloc( heap->ptrs, new_size * sizeof(*new_ptrs) ))) return NULL;
        heap->ptrs = new_ptrs;
        heap->size = new_size;
    }
    if (!(ret = calloc( 1, size ? size : 1 ))) return NULL;
    heap->ptrs[heap->count++] = ret;
    return ret;
}

static void *heap_alloc( struct heap *heap, SIZE_T size )
{
    return heap_alloc_ex( heap, size, TRUE );
}

static void *heap_alloc_array( struct heap *heap, SIZE_T count, SIZE_T size )
{
    if (size && count > SIZE_MAX / size)
    {
        heap->exceeded = TRUE;
        return NULL;
    }
    return heap_alloc_ex( heap, count * size, TRUE );
}

static void heap_free_all( struct heap *heap )
{
    SIZE_T i;
    for (i = 0; i < heap->count; i++) free( heap->ptrs[i] );
    free( heap->ptrs );
    heap->ptrs = NULL;
    heap->count = heap->size = 0;
}

static WCHAR *heap_strdupW( struct heap *heap, const WCHAR *str, UINT len )
{
    WCHAR *ret;

    if (!str) return NULL;
    if (!(ret = heap_alloc_array( heap, (SIZE_T)len + 1, sizeof(WCHAR) ))) return NULL;
    memcpy( ret, str, len * sizeof(WCHAR) );
    ret[len] = 0;
    return ret;
}

static BOOL is_dsig( const struct node *node, const WCHAR *local )
{
    return node && node->type == NODE_ELEMENT && !wcscmp( node->uri, ns_dsig ) && !wcscmp( node->local, local );
}

/* objects */

struct object
{
    ULONG magic;
    CRYPT_XML_STATUS status;
};

struct xmldoc;
struct signature;

struct reference
{
    struct object        hdr;
    CRYPT_XML_REFERENCE  ref;
    struct signature    *sig;
    struct node         *node;
    struct node        **transforms;
};

struct signature
{
    struct object        hdr;
    CRYPT_XML_SIGNATURE  sig;
    CRYPT_XML_KEY_INFO   key_info;
    struct xmldoc       *doc;
    struct node         *node;
    struct node         *signed_info;
    struct reference   **refs;
    BCRYPT_KEY_HANDLE    key;
    BYTE                *hmac_secret;
    ULONG                hmac_secret_len;
};

struct id_entry
{
    const WCHAR         *value;
    const struct node   *node;
};

struct xmldoc
{
    struct object        hdr;
    CRYPT_XML_DOC_CTXT   ctx;
    struct heap          heap;
    struct node         *root;
    struct signature   **sigs;
    struct id_entry     *ids;       /* sorted by value */
    ULONG                id_count;
    LONG                 refs;      /* the handle and the calls in progress */
    BOOL                 serialize; /* no CRYPT_XML_FLAG_NO_SERIALIZE */
    CRITICAL_SECTION     cs;
};

static struct xmldoc *get_doc( HCRYPTXML handle )
{
    struct xmldoc *doc = handle;
    if (!doc || doc->hdr.magic != DOC_MAGIC) return NULL;
    return doc;
}

static struct signature *get_sig( HCRYPTXML handle )
{
    struct signature *sig = handle;
    if (!sig || sig->hdr.magic != SIG_MAGIC) return NULL;
    return sig;
}

static struct reference *get_ref( HCRYPTXML handle )
{
    struct reference *ref = handle;
    if (!ref || ref->hdr.magic != REF_MAGIC) return NULL;
    return ref;
}

/* parsing */

static struct node *append_node( struct heap *heap, struct node *parent, enum node_type type )
{
    struct node *node;

    if (!(node = heap_alloc( heap, sizeof(*node) ))) return NULL;
    node->type = type;
    node->parent = parent;
    if (parent->last) parent->last->next = node;
    else parent->first = node;
    parent->last = node;
    return node;
}

/* Adjacent text and CDATA sections are gathered in one growing buffer and become one text node when another
 * node follows, so their cost stays linear in the input. */
static HRESULT flush_text( struct heap *heap, struct node *parent, struct strbufW *text )
{
    struct node *node;
    WCHAR *str;

    if (text->error) return E_OUTOFMEMORY;
    if (!text->len) return S_OK;
    if (!(node = append_node( heap, parent, NODE_TEXT ))) return E_OUTOFMEMORY;
    /* the buffer keeps text->len below MAX_STRBUF_LEN, so this cannot wrap */
    if (!(str = heap_alloc_ex( heap, (text->len + 1) * sizeof(WCHAR), FALSE ))) return E_OUTOFMEMORY;
    memcpy( str, text->str, text->len * sizeof(WCHAR) );
    node->value = str;
    node->value_len = text->len;
    text->len = 0;
    return S_OK;
}

static HRESULT read_element( IXmlReader *reader, struct heap *heap, struct node *node )
{
    const WCHAR *str;
    UINT len, count = 0, i;
    HRESULT hr;

    if (FAILED(hr = IXmlReader_GetPrefix( reader, &str, &len ))) return hr;
    if (!(node->prefix = heap_strdupW( heap, str, len ))) return E_OUTOFMEMORY;
    if (FAILED(hr = IXmlReader_GetLocalName( reader, &str, &len ))) return hr;
    if (!(node->local = heap_strdupW( heap, str, len ))) return E_OUTOFMEMORY;
    if (FAILED(hr = IXmlReader_GetNamespaceUri( reader, &str, &len ))) return hr;
    if (!(node->uri = heap_strdupW( heap, str, len ))) return E_OUTOFMEMORY;

    if (FAILED(hr = IXmlReader_GetAttributeCount( reader, &count ))) return hr;
    if (count > MAX_ATTRIBUTES) return WS_E_QUOTA_EXCEEDED;
    if (!count) return S_OK;
    if (!(node->attrs = heap_alloc_array( heap, count, sizeof(*node->attrs) ))) return E_OUTOFMEMORY;

    hr = IXmlReader_MoveToFirstAttribute( reader );
    for (i = 0; i < count && hr == S_OK; i++)
    {
        struct attr *attr = &node->attrs[i];

        if (FAILED(hr = IXmlReader_GetPrefix( reader, &str, &len ))) return hr;
        if (!(attr->prefix = heap_strdupW( heap, str, len ))) return E_OUTOFMEMORY;
        if (FAILED(hr = IXmlReader_GetLocalName( reader, &str, &len ))) return hr;
        if (!(attr->local = heap_strdupW( heap, str, len ))) return E_OUTOFMEMORY;
        if (FAILED(hr = IXmlReader_GetNamespaceUri( reader, &str, &len ))) return hr;
        if (!(attr->uri = heap_strdupW( heap, str, len ))) return E_OUTOFMEMORY;
        if (FAILED(hr = IXmlReader_GetValue( reader, &str, &len ))) return hr;
        if (!(attr->value = heap_strdupW( heap, str, len ))) return E_OUTOFMEMORY;
        node->attr_count++;
        hr = IXmlReader_MoveToNextAttribute( reader );
    }
    if (FAILED(hr)) return hr;
    return IXmlReader_MoveToElement( reader );
}

/* Native cryptxml turns a literal CR LF in an attribute value into two spaces, where XML and xmllite (Windows'
 * too, measured on Windows 11) give one: it does not join the pair into one line end first. In text a CR LF is one
 * line feed for both. To canonicalize such attributes as native does, the pairs in attribute values become CR CR,
 * two line ends that xmllite turns into two spaces, before xmllite reads the input; text is left alone. The input
 * is scanned in code units, 16-bit for UTF-16 and bytes otherwise: CR and LF are single bytes in UTF-8 and in the
 * other ASCII-compatible encodings. Returns a changed copy in *ret, or NULL when nothing is to change. */
struct units
{
    BYTE  *data;
    ULONG  size;     /* in bytes; an odd last byte of UTF-16 is copied but not scanned */
    ULONG  count;
    UINT   width;    /* 1 or 2 */
    BOOL   big_endian;
    BYTE  *copy;
};

static WCHAR unit_at( const struct units *u, ULONG i )
{
    const BYTE *p = (u->copy ? u->copy : u->data) + i * u->width;
    if (u->width == 1) return p[0];
    return u->big_endian ? (p[0] << 8 | p[1]) : (p[1] << 8 | p[0]);
}

static BOOL units_match( const struct units *u, ULONG i, const char *str )
{
    for (; *str; i++, str++) if (i >= u->count || unit_at( u, i ) != (BYTE)*str) return FALSE;
    return TRUE;
}

/* the index after the first occurrence of str at or after i */
static ULONG units_skip_past( const struct units *u, ULONG i, const char *str )
{
    for (; i < u->count; i++) if (units_match( u, i, str )) return i + strlen( str );
    return u->count;
}

static BOOL set_unit_cr( struct units *u, ULONG i )
{
    BYTE *p;

    if (!u->copy)
    {
        if (!(u->copy = malloc( u->size ))) return FALSE;
        memcpy( u->copy, u->data, u->size );
    }
    p = u->copy + i * u->width;
    if (u->width == 1) p[0] = '\r';
    else if (u->big_endian) { p[0] = 0; p[1] = '\r'; }
    else { p[0] = '\r'; p[1] = 0; }
    return TRUE;
}

/* Whether the XML declaration, if any, names an encoding in which CR and LF are the code units scanned: UTF-8,
 * UTF-16, US-ASCII and the ASCII-compatible single- and double-byte code pages (ISO-8859-*, windows-*, where CR and
 * LF are never part of a multibyte character). Other encodings are left to xmllite. */
static BOOL scannable_encoding( const struct units *u, ULONG start )
{
    /* whole names, or prefixes ending in '-' */
    static const char *prefixes[] = { "utf-8", "utf-16", "utf-16le", "utf-16be", "us-ascii", "iso-8859-", "windows-" };
    char name[32];
    ULONG i, end, len = 0;
    WCHAR quote;
    unsigned int j;

    if (!units_match( u, start, "<?xml" )) return TRUE;
    end = units_skip_past( u, start + 5, "?>" );
    for (i = start + 5; i < end; i++) if (units_match( u, i, "encoding" )) break;
    if (i >= end) return TRUE;
    for (i += 8; i < end && unit_at( u, i ) != '"' && unit_at( u, i ) != '\''; i++) ;
    if (i >= end) return FALSE;
    quote = unit_at( u, i );
    for (i++; i < end && unit_at( u, i ) != quote && len < sizeof(name) - 1; i++)
    {
        WCHAR c = unit_at( u, i );
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        if (c > 0x7f) return FALSE;
        name[len++] = c;
    }
    name[len] = 0;
    for (j = 0; j < ARRAY_SIZE(prefixes); j++)
    {
        size_t n = strlen( prefixes[j] );
        if (!strncmp( name, prefixes[j], n ) && (prefixes[j][n - 1] == '-' || !name[n])) return TRUE;
    }
    return FALSE;
}

static HRESULT native_attribute_line_ends( BYTE *data, ULONG size, BYTE **ret )
{
    struct units u = { data, size, size, 1, FALSE, NULL };
    ULONG i = 0;

    *ret = NULL;
    if (size >= 2 && ((data[0] == 0xff && data[1] == 0xfe) || (data[0] == '<' && !data[1])))
        u.width = 2;
    else if (size >= 2 && ((data[0] == 0xfe && data[1] == 0xff) || (!data[0] && data[1] == '<')))
    {
        u.width = 2;
        u.big_endian = TRUE;
    }
    u.count = size / u.width;
    /* native refuses UTF-16 of an odd length; Wine's xmllite would ignore the last byte */
    if (u.width == 2 && (size & 1)) return WS_E_INVALID_FORMAT;

    /* skip a byte order mark */
    if (u.width == 2 && u.count && unit_at( &u, 0 ) == 0xfeff) i = 1;
    else if (u.width == 1 && size >= 3 && data[0] == 0xef && data[1] == 0xbb && data[2] == 0xbf) i = 3;
    if (!scannable_encoding( &u, i )) return S_OK;

    while (i < u.count)
    {
        if (unit_at( &u, i ) != '<')
        {
            i++;
            continue;
        }
        if (units_match( &u, i, "<!--" )) i = units_skip_past( &u, i + 4, "-->" );
        else if (units_match( &u, i, "<![CDATA[" )) i = units_skip_past( &u, i + 9, "]]>" );
        else if (units_match( &u, i, "<?" )) i = units_skip_past( &u, i + 2, "?>" );
        else if (units_match( &u, i, "<!" )) i = units_skip_past( &u, i + 2, ">" );
        else
        {
            /* a tag: change the CR LF pairs inside its quoted values */
            for (i++; i < u.count && unit_at( &u, i ) != '>'; i++)
            {
                WCHAR quote = unit_at( &u, i );

                if (quote != '"' && quote != '\'') continue;
                for (i++; i < u.count && unit_at( &u, i ) != quote; i++)
                {
                    if (unit_at( &u, i ) == '\r' && i + 1 < u.count && unit_at( &u, i + 1 ) == '\n' &&
                        !set_unit_cr( &u, i + 1 ))
                    {
                        free( u.copy );
                        return E_OUTOFMEMORY;
                    }
                }
            }
        }
    }
    *ret = u.copy;
    return S_OK;
}

static HRESULT parse_document( struct heap *heap, const CRYPT_XML_BLOB *blob, struct node **ret )
{
    struct node *doc, *cur, *node;
    struct strbufW text = { 0 };
    IXmlReader *reader = NULL;
    IStream *stream = NULL;
    XmlNodeType type;
    BYTE *copy;
    BOOL have_root = FALSE;
    const WCHAR *str;
    UINT len, depth = 0;
    HRESULT hr;

    if (!(doc = heap_alloc( heap, sizeof(*doc) ))) return E_OUTOFMEMORY;
    doc->type = NODE_DOCUMENT;

    if (FAILED(hr = native_attribute_line_ends( blob->pbData, blob->cbData, &copy ))) return hr;
    stream = SHCreateMemStream( copy ? copy : blob->pbData, blob->cbData );  /* the stream has its own copy */
    free( copy );
    if (!stream) return E_OUTOFMEMORY;
    if (FAILED(hr = CreateXmlReader( &IID_IXmlReader, (void **)&reader, NULL ))) goto done;
    if (FAILED(hr = IXmlReader_SetProperty( reader, XmlReaderProperty_DtdProcessing, DtdProcessing_Prohibit ))) goto done;
    if (FAILED(hr = IXmlReader_SetInput( reader, (IUnknown *)stream ))) goto done;

    cur = doc;
    for (;;)
    {
        hr = IXmlReader_Read( reader, &type );
        if (hr != S_OK) break;

        if (type != XmlNodeType_Text && type != XmlNodeType_CDATA && type != XmlNodeType_Whitespace &&
            FAILED(hr = flush_text( heap, cur, &text )))
            goto done;

        switch (type)
        {
        case XmlNodeType_Element:
        {
            BOOL empty = IXmlReader_IsEmptyElement( reader );

            if (cur == doc && have_root)
            {
                hr = WS_E_INVALID_FORMAT;
                goto done;
            }
            if (depth == MAX_DEPTH)
            {
                hr = WS_E_QUOTA_EXCEEDED;
                goto done;
            }
            if (!(node = append_node( heap, cur, NODE_ELEMENT )))
            {
                hr = E_OUTOFMEMORY;
                goto done;
            }
            if (FAILED(hr = read_element( reader, heap, node ))) goto done;
            if (cur == doc) have_root = TRUE;
            if (!empty)
            {
                cur = node;
                depth++;
            }
            break;
        }
        case XmlNodeType_EndElement:
            if (cur == doc)
            {
                hr = WS_E_INVALID_FORMAT;
                goto done;
            }
            cur = cur->parent;
            depth--;
            break;

        case XmlNodeType_Text:
        case XmlNodeType_CDATA:
        case XmlNodeType_Whitespace:
            if (FAILED(hr = IXmlReader_GetValue( reader, &str, &len ))) goto done;
            if (cur == doc)
            {
                /* only white space may appear outside the document element */
                if (type != XmlNodeType_Whitespace)
                {
                    hr = WS_E_INVALID_FORMAT;
                    goto done;
                }
                break;
            }
            strbufW_append( &text, str, len );
            break;

        case XmlNodeType_Comment:
        case XmlNodeType_ProcessingInstruction:
            if (!(node = append_node( heap, cur, type == XmlNodeType_Comment ? NODE_COMMENT : NODE_PI )))
            {
                hr = E_OUTOFMEMORY;
                goto done;
            }
            if (type == XmlNodeType_ProcessingInstruction)
            {
                if (FAILED(hr = IXmlReader_GetLocalName( reader, &str, &len ))) goto done;
                if (!(node->local = heap_strdupW( heap, str, len )))
                {
                    hr = E_OUTOFMEMORY;
                    goto done;
                }
            }
            if (FAILED(hr = IXmlReader_GetValue( reader, &str, &len ))) goto done;
            if (!(node->value = heap_strdupW( heap, str, len )))
            {
                hr = E_OUTOFMEMORY;
                goto done;
            }
            node->value_len = len;
            break;

        case XmlNodeType_XmlDeclaration:
            break;

        default:
            WARN( "unexpected node type %d\n", type );
            hr = WS_E_INVALID_FORMAT;
            goto done;
        }
    }

    if (hr == S_FALSE && IXmlReader_IsEOF( reader ) && cur == doc && have_root) hr = S_OK;
    else if (hr != E_OUTOFMEMORY)
    {
        WARN( "malformed document, hr %#lx\n", hr );
        hr = WS_E_INVALID_FORMAT;
    }

done:
    free( text.str );
    if (reader) IXmlReader_Release( reader );
    IStream_Release( stream );
    if (hr == S_OK) *ret = doc;
    else if (hr != E_OUTOFMEMORY && FAILED(hr) && (hr & 0xffff0000) == 0xc00c0000) hr = WS_E_INVALID_FORMAT;
    return hr;
}

/* algorithms */

struct hash_alg
{
    const WCHAR *uri;
    const WCHAR *bcrypt;
};

static const struct hash_alg hash_algs[] =
{
    { L"http://www.w3.org/2000/09/xmldsig#sha1",        BCRYPT_SHA1_ALGORITHM },
    { L"http://www.w3.org/2001/04/xmlenc#sha256",       BCRYPT_SHA256_ALGORITHM },
    { L"http://www.w3.org/2001/04/xmldsig-more#sha384", BCRYPT_SHA384_ALGORITHM },
    { L"http://www.w3.org/2001/04/xmlenc#sha512",       BCRYPT_SHA512_ALGORITHM },
};

enum sig_type
{
    SIG_RSA,
    SIG_ECDSA,
    SIG_HMAC,
};

struct sig_alg
{
    const WCHAR  *uri;
    enum sig_type type;
    const WCHAR  *hash;
};

static const struct sig_alg sig_algs[] =
{
    { L"http://www.w3.org/2000/09/xmldsig#rsa-sha1",            SIG_RSA,   BCRYPT_SHA1_ALGORITHM },
    { L"http://www.w3.org/2001/04/xmldsig-more#rsa-sha256",     SIG_RSA,   BCRYPT_SHA256_ALGORITHM },
    { L"http://www.w3.org/2001/04/xmldsig-more#rsa-sha384",     SIG_RSA,   BCRYPT_SHA384_ALGORITHM },
    { L"http://www.w3.org/2001/04/xmldsig-more#rsa-sha512",     SIG_RSA,   BCRYPT_SHA512_ALGORITHM },
    { L"http://www.w3.org/2001/04/xmldsig-more#ecdsa-sha1",     SIG_ECDSA, BCRYPT_SHA1_ALGORITHM },
    { L"http://www.w3.org/2001/04/xmldsig-more#ecdsa-sha256",   SIG_ECDSA, BCRYPT_SHA256_ALGORITHM },
    { L"http://www.w3.org/2001/04/xmldsig-more#ecdsa-sha384",   SIG_ECDSA, BCRYPT_SHA384_ALGORITHM },
    { L"http://www.w3.org/2001/04/xmldsig-more#ecdsa-sha512",   SIG_ECDSA, BCRYPT_SHA512_ALGORITHM },
    { L"http://www.w3.org/2000/09/xmldsig#hmac-sha1",           SIG_HMAC,  BCRYPT_SHA1_ALGORITHM },
    { L"http://www.w3.org/2001/04/xmldsig-more#hmac-sha256",    SIG_HMAC,  BCRYPT_SHA256_ALGORITHM },
    { L"http://www.w3.org/2001/04/xmldsig-more#hmac-sha384",    SIG_HMAC,  BCRYPT_SHA384_ALGORITHM },
    { L"http://www.w3.org/2001/04/xmldsig-more#hmac-sha512",    SIG_HMAC,  BCRYPT_SHA512_ALGORITHM },
};

static const struct hash_alg *find_hash_alg( const WCHAR *uri )
{
    unsigned int i;
    if (!uri) return NULL;
    for (i = 0; i < ARRAY_SIZE(hash_algs); i++) if (!wcscmp( hash_algs[i].uri, uri )) return &hash_algs[i];
    return NULL;
}

static const struct sig_alg *find_sig_alg( const WCHAR *uri )
{
    unsigned int i;
    if (!uri) return NULL;
    for (i = 0; i < ARRAY_SIZE(sig_algs); i++) if (!wcscmp( sig_algs[i].uri, uri )) return &sig_algs[i];
    return NULL;
}

static HRESULT compute_hash( const WCHAR *alg_id, const BYTE *secret, ULONG secret_len, const BYTE *data,
                             ULONG len, BYTE *hash, ULONG *hash_len )
{
    BCRYPT_ALG_HANDLE alg;
    BCRYPT_HASH_HANDLE handle = NULL;
    ULONG size, out;
    NTSTATUS status;

    if ((status = BCryptOpenAlgorithmProvider( &alg, alg_id, NULL, secret ? BCRYPT_ALG_HANDLE_HMAC_FLAG : 0 )))
        return HRESULT_FROM_NT( status );
    if (!(status = BCryptGetProperty( alg, BCRYPT_HASH_LENGTH, (UCHAR *)&size, sizeof(size), &out, 0 )) &&
        !(status = BCryptCreateHash( alg, &handle, NULL, 0, (UCHAR *)secret, secret_len, 0 )) &&
        !(status = BCryptHashData( handle, (UCHAR *)data, len, 0 )) &&
        !(status = BCryptFinishHash( handle, hash, size, 0 )))
        *hash_len = size;
    if (handle) BCryptDestroyHash( handle );
    BCryptCloseAlgorithmProvider( alg, 0 );
    return status ? HRESULT_FROM_NT( status ) : S_OK;
}

/* decoding of the Signature element */

static const WCHAR *get_text( struct heap *heap, const struct node *node )
{
    struct strbufW buf = { 0 };
    const struct node *child;
    WCHAR *ret;

    for (child = node->first; child; child = child->next)
        if (child->type == NODE_TEXT) strbufW_append( &buf, child->value, child->value_len );
    if (buf.error) return NULL;
    ret = heap_strdupW( heap, buf.str ? buf.str : L"", buf.len );
    free( buf.str );
    return ret;
}

static HRESULT decode_base64( struct heap *heap, const struct node *node, BYTE **data, ULONG *len )
{
    const WCHAR *text;
    DWORD size = 0;

    if (!(text = get_text( heap, node ))) return E_OUTOFMEMORY;
    *data = NULL;
    *len = 0;
    if (!text[0]) return S_OK;
    if (!CryptStringToBinaryW( text, 0, CRYPT_STRING_BASE64, NULL, &size, NULL, NULL ))
        return WS_E_INVALID_FORMAT;
    if (!(*data = heap_alloc( heap, size ))) return E_OUTOFMEMORY;
    if (!CryptStringToBinaryW( text, 0, CRYPT_STRING_BASE64, *data, &size, NULL, NULL ))
        return WS_E_INVALID_FORMAT;
    *len = size;
    return S_OK;
}

static HRESULT encode_node( struct heap *heap, const struct node *node, enum c14n_method method, BOOL comments,
                            CRYPT_XML_BLOB *blob )
{
    BYTE *data;
    ULONG len;
    HRESULT hr;

    if (FAILED(hr = canonicalize( node, NULL, method, comments, &data, &len ))) return hr;
    if (!(blob->pbData = heap_alloc( heap, len )))
    {
        free( data );
        return E_OUTOFMEMORY;
    }
    memcpy( blob->pbData, data, len );
    free( data );
    blob->cbData = len;
    blob->dwCharset = CRYPT_XML_CHARSET_UTF8;
    return S_OK;
}

/* native sets cbSize for the reference algorithms only, and leaves Encoded empty */
static HRESULT decode_algorithm( const struct node *node, CRYPT_XML_ALGORITHM *alg, BOOL set_size )
{
    const WCHAR *uri;

    if (set_size) alg->cbSize = sizeof(*alg);
    if (!(uri = get_attr( node, L"Algorithm" ))) return WS_E_INVALID_FORMAT;
    alg->wszAlgorithm = uri;
    return S_OK;
}

static HRESULT decode_reference( struct signature *sig, struct node *node, struct reference **ret )
{
    struct heap *heap = &sig->doc->heap;
    struct reference *ref;
    struct node *child, *t;
    BYTE *data;
    ULONG len, count;
    HRESULT hr;

    if (!(ref = heap_alloc( heap, sizeof(*ref) ))) return E_OUTOFMEMORY;
    ref->hdr.magic = REF_MAGIC;
    ref->hdr.status.cbSize = sizeof(ref->hdr.status);
    ref->sig = sig;
    ref->node = node;
    ref->ref.cbSize = sizeof(ref->ref);
    ref->ref.hReference = ref;
    ref->ref.wszId = get_attr( node, L"Id" );
    ref->ref.wszUri = get_attr( node, L"URI" );
    ref->ref.wszType = get_attr( node, L"Type" );

    child = first_element( node );
    if (is_dsig( child, L"Transforms" ))
    {
        count = 0;
        for (t = first_element( child ); t; t = next_element( t ))
        {
            if (!is_dsig( t, L"Transform" )) return WS_E_INVALID_FORMAT;
            count++;
        }
        if (!count) return WS_E_INVALID_FORMAT;
        if (!(ref->ref.rgTransform = heap_alloc_array( heap, count, sizeof(*ref->ref.rgTransform) ))) return E_OUTOFMEMORY;
        if (!(ref->transforms = heap_alloc_array( heap, count, sizeof(*ref->transforms) ))) return E_OUTOFMEMORY;
        for (t = first_element( child ); t; t = next_element( t ))
        {
            ref->transforms[ref->ref.cTransform] = t;
            if (FAILED(hr = decode_algorithm( t, &ref->ref.rgTransform[ref->ref.cTransform], TRUE ))) return hr;
            ref->ref.cTransform++;
        }
        child = next_element( child );
    }

    if (!is_dsig( child, L"DigestMethod" )) return WS_E_INVALID_FORMAT;
    if (FAILED(hr = decode_algorithm( child, &ref->ref.DigestMethod, TRUE ))) return hr;

    child = next_element( child );
    if (!is_dsig( child, L"DigestValue" )) return WS_E_INVALID_FORMAT;
    if (FAILED(hr = decode_base64( heap, child, &data, &len ))) return hr;
    ref->ref.DigestValue.pbData = data;
    ref->ref.DigestValue.cbData = len;
    if (!len) return CRYPT_XML_E_UNEXPECTED_XML;  /* an empty value fails the decode, like native */

    if (next_element( child )) return WS_E_INVALID_FORMAT;

    *ret = ref;
    return S_OK;
}

static BOOL is_xml_space( WCHAR c )
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

/* Native reads HMACOutputLength as a number: no digits, a sign other than '-' or more than 63 bits fail the decode
 * with WS_E_INVALID_FORMAT, a negative value or one above 32 bits with WS_E_NUMERIC_OVERFLOW. The value is not
 * used otherwise: the whole HMAC must match (see verify_signature_value). */
static HRESULT check_hmac_output_length( struct heap *heap, const struct node *method )
{
    const struct node *child;
    const WCHAR *text, *p;
    BOOL negative = FALSE, digits = FALSE;
    UINT64 value = 0;

    for (child = first_element( method ); child; child = next_element( child ))
        if (is_dsig( child, L"HMACOutputLength" )) break;
    if (!child) return S_OK;
    if (!(text = get_text( heap, child ))) return E_OUTOFMEMORY;

    for (p = text; is_xml_space( *p ); p++) ;
    if (*p == '-')
    {
        negative = TRUE;
        p++;
    }
    for (; *p >= '0' && *p <= '9'; p++)
    {
        if (value > (UINT64)(INT64_MAX - (*p - '0')) / 10) return WS_E_INVALID_FORMAT;
        value = value * 10 + (*p - '0');
        digits = TRUE;
    }
    for (; is_xml_space( *p ); p++) ;
    if (!digits || *p) return WS_E_INVALID_FORMAT;
    if ((negative && value) || value > 0xffffffff) return WS_E_NUMERIC_OVERFLOW;
    return S_OK;
}

static HRESULT decode_signed_info( struct signature *sig, struct node *node )
{
    struct heap *heap = &sig->doc->heap;
    CRYPT_XML_SIGNED_INFO *info = &sig->sig.SignedInfo;
    struct node *child, *r;
    enum c14n_method method;
    BOOL comments;
    ULONG count = 0;
    HRESULT hr;

    /* native leaves cbSize zero here */
    info->wszId = get_attr( node, L"Id" );

    child = first_element( node );
    if (!is_dsig( child, L"CanonicalizationMethod" )) return WS_E_INVALID_FORMAT;
    if (FAILED(hr = decode_algorithm( child, &info->Canonicalization, FALSE ))) return hr;

    /* Encoded holds the canonical form; an unknown method fails the decode */
    if ((method = get_c14n_method( info->Canonicalization.wszAlgorithm, &comments )) == C14N_UNSUPPORTED)
    {
        FIXME( "unsupported canonicalization %s\n", debugstr_w( info->Canonicalization.wszAlgorithm ) );
        return CRYPT_XML_E_TRANSFORM;
    }
    if (FAILED(hr = encode_node( heap, node, method, comments, &info->Encoded ))) return hr;

    child = next_element( child );
    if (!is_dsig( child, L"SignatureMethod" )) return WS_E_INVALID_FORMAT;
    if (FAILED(hr = decode_algorithm( child, &info->SignatureMethod, FALSE ))) return hr;
    if (FAILED(hr = check_hmac_output_length( heap, child ))) return hr;

    for (r = next_element( child ); r; r = next_element( r ))
    {
        if (!is_dsig( r, L"Reference" )) return WS_E_INVALID_FORMAT;
        count++;
    }
    if (!count) return WS_E_INVALID_FORMAT;

    if (!(info->rgpReference = heap_alloc_array( heap, count, sizeof(*info->rgpReference) ))) return E_OUTOFMEMORY;
    if (!(sig->refs = heap_alloc_array( heap, count, sizeof(*sig->refs) ))) return E_OUTOFMEMORY;
    for (r = next_element( child ); r; r = next_element( r ))
    {
        struct reference *ref;
        if (FAILED(hr = decode_reference( sig, r, &ref ))) return hr;
        sig->refs[info->cReference] = ref;
        info->rgpReference[info->cReference++] = &ref->ref;
    }
    return S_OK;
}

static BCRYPT_KEY_HANDLE import_rsa_key( const BYTE *modulus, ULONG modulus_len, const BYTE *exponent, ULONG exponent_len )
{
    BCRYPT_RSAKEY_BLOB *hdr;
    BCRYPT_ALG_HANDLE alg;
    BCRYPT_KEY_HANDLE key = NULL;
    ULONG size;
    BYTE *blob;

    while (modulus_len && !modulus[0]) { modulus++; modulus_len--; }
    while (exponent_len && !exponent[0]) { exponent++; exponent_len--; }
    if (!modulus_len || !exponent_len) return NULL;

    size = sizeof(*hdr) + modulus_len + exponent_len;
    if (!(blob = calloc( 1, size ))) return NULL;
    hdr = (BCRYPT_RSAKEY_BLOB *)blob;
    hdr->Magic = BCRYPT_RSAPUBLIC_MAGIC;
    hdr->BitLength = modulus_len * 8;
    hdr->cbPublicExp = exponent_len;
    hdr->cbModulus = modulus_len;
    memcpy( blob + sizeof(*hdr), exponent, exponent_len );
    memcpy( blob + sizeof(*hdr) + exponent_len, modulus, modulus_len );

    if (!BCryptOpenAlgorithmProvider( &alg, BCRYPT_RSA_ALGORITHM, NULL, 0 ))
    {
        if (BCryptImportKeyPair( alg, NULL, BCRYPT_RSAPUBLIC_BLOB, &key, blob, size, 0 )) key = NULL;
        BCryptCloseAlgorithmProvider( alg, 0 );
    }
    free( blob );
    return key;
}

static HRESULT decode_key_info( struct signature *sig, struct node *node )
{
    struct heap *heap = &sig->doc->heap;
    CRYPT_XML_KEY_INFO *info = &sig->key_info;
    struct node *child;
    UINT count = 0;
    HRESULT hr;

    info->cbSize = sizeof(*info);
    info->wszId = get_attr( node, L"Id" );
    for (child = first_element( node ); child; child = next_element( child )) count++;
    if (count && !(info->rgKeyInfo = heap_alloc_array( heap, count, sizeof(*info->rgKeyInfo) ))) return E_OUTOFMEMORY;

    for (child = first_element( node ); child; child = next_element( child ))
    {
        CRYPT_XML_KEY_INFO_ITEM *item = &info->rgKeyInfo[info->cKeyInfo];

        if (is_dsig( child, L"KeyName" ))
        {
            item->dwType = CRYPT_XML_KEYINFO_TYPE_KEYNAME;
            if (!(item->wszKeyName = get_text( heap, child ))) return E_OUTOFMEMORY;
        }
        else if (is_dsig( child, L"KeyValue" ) && is_dsig( first_element( child ), L"RSAKeyValue" ))
        {
            CRYPT_XML_KEY_RSA_KEY_VALUE *rsa = &item->KeyValue.RSAKeyValue;
            struct node *value = first_element( first_element( child ) );

            item->dwType = CRYPT_XML_KEYINFO_TYPE_KEYVALUE;
            item->KeyValue.dwType = CRYPT_XML_KEY_VALUE_TYPE_RSA;
            if (!is_dsig( value, L"Modulus" )) return WS_E_INVALID_FORMAT;
            if (FAILED(hr = decode_base64( heap, value, &rsa->Modulus.pbData, &rsa->Modulus.cbData ))) return hr;
            value = next_element( value );
            if (!is_dsig( value, L"Exponent" )) return WS_E_INVALID_FORMAT;
            if (FAILED(hr = decode_base64( heap, value, &rsa->Exponent.pbData, &rsa->Exponent.cbData ))) return hr;

            if (!sig->key)
                sig->key = import_rsa_key( rsa->Modulus.pbData, rsa->Modulus.cbData, rsa->Exponent.pbData,
                                           rsa->Exponent.cbData );
        }
        else
        {
            FIXME( "unsupported KeyInfo element %s\n", debugstr_w( child->local ) );
            item->dwType = CRYPT_XML_KEYINFO_TYPE_CUSTOM;
            if (FAILED(hr = encode_node( heap, child, C14N_INCLUSIVE, TRUE, &item->Custom ))) return hr;
        }
        info->cKeyInfo++;
    }

    info->hVerifyKey = sig->key;
    sig->sig.pKeyInfo = info;
    return S_OK;
}

static HRESULT decode_signature( struct xmldoc *doc, struct node *node, struct signature **ret )
{
    struct signature *sig;
    struct node *child;
    BYTE *data;
    ULONG len;
    HRESULT hr;

    if (!(sig = heap_alloc( &doc->heap, sizeof(*sig) ))) return E_OUTOFMEMORY;
    sig->hdr.magic = SIG_MAGIC;
    sig->hdr.status.cbSize = sizeof(sig->hdr.status);
    sig->doc = doc;
    sig->node = node;
    sig->sig.cbSize = sizeof(sig->sig);
    sig->sig.hSignature = sig;
    sig->sig.wszId = get_attr( node, L"Id" );
    *ret = sig;

    child = first_element( node );
    if (!is_dsig( child, L"SignedInfo" )) return WS_E_INVALID_FORMAT;
    sig->signed_info = child;
    if (FAILED(hr = decode_signed_info( sig, child ))) return hr;

    child = next_element( child );
    if (!is_dsig( child, L"SignatureValue" )) return WS_E_INVALID_FORMAT;
    if (FAILED(hr = decode_base64( &doc->heap, child, &data, &len ))) return hr;
    sig->sig.SignatureValue.pbData = data;
    sig->sig.SignatureValue.cbData = len;
    if (!len) return CRYPT_XML_E_UNEXPECTED_XML;  /* an empty value fails the decode, like native */

    child = next_element( child );
    if (is_dsig( child, L"KeyInfo" ))
    {
        if (FAILED(hr = decode_key_info( sig, child ))) return hr;
        child = next_element( child );
    }
    for (; child; child = next_element( child ))
    {
        if (!is_dsig( child, L"Object" )) return WS_E_INVALID_FORMAT;
        FIXME( "Object elements are not exposed\n" );
    }
    return S_OK;
}

/* identifiers */

static BOOL is_id_attr( const struct attr *attr )
{
    return !is_nsdecl( attr ) && !wcsicmp( attr->local, L"id" );
}

static void collect_ids( const struct node *node, struct id_entry *ids, ULONG *count )
{
    const struct node *child;
    UINT i;

    for (i = 0; i < node->attr_count; i++)
    {
        const struct attr *attr = &node->attrs[i];

        if (!is_id_attr( attr )) continue;
        if (ids)
        {
            ids[*count].value = attr->value;
            ids[*count].node = node;
        }
        (*count)++;
    }
    for (child = node->first; child; child = child->next)
        if (child->type == NODE_ELEMENT) collect_ids( child, ids, count );
}

static int __cdecl id_cmp( const void *a, const void *b )
{
    const struct id_entry *x = a, *y = b;
    int ret = wcscmp( x->value, y->value );

    if (ret) return ret;
    if (x->node == y->node) return 0;
    return x->node < y->node ? -1 : 1;
}

/* Native names an element by every attribute whose local name is "id" in any case and any namespace (Id, ID, wsu:Id,
 * xml:id...), and refuses a document in which two elements carry the same name, whether a reference uses it or not.
 * So a reference can never be steered to a second element of the same name. */
static HRESULT index_ids( struct xmldoc *doc )
{
    struct id_entry *ids;
    ULONG count = 0, i, j;

    collect_ids( doc->root, NULL, &count );
    if (!count) return S_OK;
    if (!(ids = heap_alloc_array( &doc->heap, count, sizeof(*ids) ))) return E_OUTOFMEMORY;
    count = 0;
    collect_ids( doc->root, ids, &count );
    qsort( ids, count, sizeof(*ids), id_cmp );

    for (i = j = 0; i < count; i++)
    {
        if (j && !wcscmp( ids[j - 1].value, ids[i].value ))
        {
            if (ids[j - 1].node != ids[i].node)
            {
                WARN( "identifier %s is not unique\n", debugstr_w( ids[i].value ) );
                return CRYPT_XML_E_NON_UNIQUE_ID;
            }
            continue;
        }
        ids[j++] = ids[i];
    }
    doc->ids = ids;
    doc->id_count = j;
    return S_OK;
}

static const struct id_entry *find_id( const struct xmldoc *doc, const WCHAR *value )
{
    ULONG lo = 0, hi = doc->id_count;

    while (lo < hi)
    {
        ULONG mid = (lo + hi) / 2;
        int ret = wcscmp( value, doc->ids[mid].value );

        if (!ret) return &doc->ids[mid];
        if (ret < 0) hi = mid;
        else lo = mid + 1;
    }
    return NULL;
}

static void find_signatures( const struct node *node, struct node **list, ULONG *count, ULONG max )
{
    const struct node *child;

    for (child = node->first; child; child = child->next)
    {
        if (child->type != NODE_ELEMENT) continue;
        if (is_dsig( child, L"Signature" ))
        {
            if (list && *count < max) list[*count] = (struct node *)child;
            (*count)++;
            continue;
        }
        find_signatures( child, list, count, max );
    }
}

static void free_doc( struct xmldoc *doc )
{
    ULONG i;

    for (i = 0; i < doc->ctx.cSignature; i++)
    {
        if (!doc->sigs[i]) continue;
        if (doc->sigs[i]->key) BCryptDestroyKey( doc->sigs[i]->key );
        free( doc->sigs[i]->hmac_secret );
        doc->sigs[i]->hdr.magic = 0;
        if (doc->sigs[i]->refs)
        {
            ULONG j;
            for (j = 0; j < doc->sigs[i]->sig.SignedInfo.cReference; j++) doc->sigs[i]->refs[j]->hdr.magic = 0;
        }
    }
    doc->hdr.magic = 0;
    heap_free_all( &doc->heap );
    doc->cs.DebugInfo->Spare[0] = 0;
    DeleteCriticalSection( &doc->cs );
    free( doc );
}

static void init_status( struct xmldoc *doc )
{
    ULONG i, j;

    doc->hdr.status.dwErrorStatus = doc->hdr.status.dwInfoStatus = 0;
    for (i = 0; i < doc->ctx.cSignature; i++)
    {
        struct signature *sig = doc->sigs[i];

        sig->hdr.status.dwErrorStatus = sig->hdr.status.dwInfoStatus = 0;
        for (j = 0; j < sig->sig.SignedInfo.cReference; j++)
        {
            struct reference *ref = sig->refs[j];
            const WCHAR *uri = ref->ref.wszUri;

            ref->hdr.status.dwErrorStatus = CRYPT_XML_STATUS_ERROR_NOT_RESOLVED;
            ref->hdr.status.dwInfoStatus = 0;
            if (uri && (!uri[0] || uri[0] == '#')) ref->hdr.status.dwInfoStatus |= CRYPT_XML_STATUS_INTERNAL_REFERENCE;
            sig->hdr.status.dwErrorStatus |= ref->hdr.status.dwErrorStatus;
        }
        doc->hdr.status.dwErrorStatus |= sig->hdr.status.dwErrorStatus;
        doc->hdr.status.dwInfoStatus |= sig->hdr.status.dwInfoStatus;
    }
}

static BOOL register_doc( struct xmldoc *doc );

HRESULT WINAPI CryptXmlOpenToDecode( const CRYPT_XML_TRANSFORM_CHAIN_CONFIG *config, DWORD flags,
                                     const CRYPT_XML_PROPERTY *property, ULONG property_count,
                                     const CRYPT_XML_BLOB *blob, HCRYPTXML *handle )
{
    struct node **nodes = NULL;
    struct xmldoc *doc;
    ULONG i, count = 0, total, max_sigs = DEFAULT_MAX_SIGNATURES, heap_limit = 0;
    HRESULT hr;

    TRACE( "config %p, flags %lx, property %p, property_count %lu, blob %p, handle %p\n",
           config, flags, property, property_count, blob, handle );

    if (!blob || !handle || !blob->cbData) return E_INVALIDARG;
    if (config) FIXME( "custom transforms not supported\n" );

    /* like native, a value of the wrong size and unknown properties are ignored */
    for (i = 0; i < property_count; i++)
    {
        const CRYPT_XML_PROPERTY *prop = &property[i];

        if (prop->dwPropId == CRYPT_XML_PROPERTY_MAX_HEAP_SIZE && prop->cbValue == sizeof(ULONG) && prop->pvValue)
            heap_limit = *(const ULONG *)prop->pvValue;
        else if (prop->dwPropId == CRYPT_XML_PROPERTY_MAX_SIGNATURES && prop->cbValue == sizeof(ULONG) && prop->pvValue)
            max_sigs = *(const ULONG *)prop->pvValue;
        else FIXME( "property %u ignored\n", prop->dwPropId );
    }
    *handle = NULL;

    if (!(doc = calloc( 1, sizeof(*doc) ))) return E_OUTOFMEMORY;
    doc->hdr.magic = DOC_MAGIC;
    doc->hdr.status.cbSize = sizeof(doc->hdr.status);
    doc->ctx.cbSize = sizeof(doc->ctx);
    doc->ctx.hDocCtxt = doc;
    doc->heap.limit = heap_limit;
    doc->refs = 1;
    doc->serialize = !(flags & CRYPT_XML_FLAG_NO_SERIALIZE);
    InitializeCriticalSectionEx( &doc->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    doc->cs.DebugInfo->Spare[0] = (DWORD_PTR)(__FILE__ ": xmldoc.cs");

    if (FAILED(hr = parse_document( &doc->heap, blob, &doc->root ))) goto failed;
    if (FAILED(hr = index_ids( doc ))) goto failed;

    find_signatures( doc->root, NULL, &count, 0 );
    if (count > max_sigs)
    {
        WARN( "%lu signatures, at most %lu allowed\n", count, max_sigs );
        hr = CRYPT_XML_E_TOO_MANY_SIGNATURES;
        goto failed;
    }
    if (count)
    {
        if (!(nodes = calloc( count, sizeof(*nodes) )) ||
            !(doc->sigs = heap_alloc_array( &doc->heap, count, sizeof(*doc->sigs) )) ||
            !(doc->ctx.rgpSignature = heap_alloc_array( &doc->heap, count, sizeof(*doc->ctx.rgpSignature) )))
        {
            hr = E_OUTOFMEMORY;
            goto failed;
        }
        total = count;
        count = 0;
        find_signatures( doc->root, nodes, &count, total );
    }

    for (i = 0; i < count; i++)
    {
        hr = decode_signature( doc, nodes[i], &doc->sigs[i] );
        if (doc->sigs[i]) doc->ctx.cSignature = i + 1;
        if (FAILED(hr)) goto failed;
        doc->ctx.rgpSignature[i] = &doc->sigs[i]->sig;
    }
    free( nodes );
    nodes = NULL;

    init_status( doc );
    if (!register_doc( doc ))
    {
        hr = E_OUTOFMEMORY;
        goto failed;
    }
    *handle = doc;
    return S_OK;

failed:
    if (doc->heap.exceeded) hr = WS_E_QUOTA_EXCEEDED;
    free( nodes );
    free_doc( doc );
    return hr;
}

/* Live handles. A handle is looked up in this table under a global lock, never dereferenced before it is found,
 * and the call takes its reference on the document before the lock is released; CryptXmlClose removes all of a
 * document's handles under the lock taken exclusively. So a call either finds a live document and keeps it alive
 * until it returns, or does not find the handle; closing never frees a document under another thread's call.
 * Unless CRYPT_XML_FLAG_NO_SERIALIZE was given, the calls on one document are serialized as well. */

struct handle_entry
{
    const void    *handle;  /* NULL: free, HANDLE_REMOVED: removed */
    struct xmldoc *doc;
};

#define HANDLE_REMOVED ((const void *)1)

static SRWLOCK handle_lock = SRWLOCK_INIT;
static struct handle_entry *handle_table;
static SIZE_T handle_size;   /* a power of two */
static SIZE_T handle_used;   /* live and removed entries */
static SIZE_T handle_count;  /* live entries */

static SIZE_T hash_handle( const void *handle )
{
    UINT_PTR value = (UINT_PTR)handle;
    value ^= value >> 16;
    value *= 0x45d9f3b;
    value ^= value >> 16;
    return value;
}

static struct handle_entry *find_handle( const void *handle )
{
    SIZE_T i, mask = handle_size - 1;

    if (!handle_size || handle == HANDLE_REMOVED) return NULL;
    for (i = hash_handle( handle ) & mask; handle_table[i].handle; i = (i + 1) & mask)
        if (handle_table[i].handle == handle) return &handle_table[i];
    return NULL;
}

static void insert_handle( const void *handle, struct xmldoc *doc )
{
    SIZE_T i, mask = handle_size - 1;

    for (i = hash_handle( handle ) & mask; handle_table[i].handle; i = (i + 1) & mask) ;
    handle_table[i].handle = handle;
    handle_table[i].doc = doc;
    handle_used++;
    handle_count++;
}

/* makes room for count more handles, keeping the table at most three quarters full */
static BOOL reserve_handles( SIZE_T count )
{
    struct handle_entry *old = handle_table;
    SIZE_T i, old_size = handle_size, size = 64;

    if (count > SIZE_MAX / 8 - handle_used) return FALSE;
    if ((handle_used + count) * 4 <= handle_size * 3) return TRUE;
    while (size < (handle_count + count) * 2) size *= 2;
    if (!(handle_table = calloc( size, sizeof(*handle_table) )))
    {
        handle_table = old;
        return FALSE;
    }
    handle_size = size;
    handle_used = handle_count = 0;
    for (i = 0; i < old_size; i++)
        if (old[i].handle && old[i].handle != HANDLE_REMOVED) insert_handle( old[i].handle, old[i].doc );
    free( old );
    return TRUE;
}

static void remove_handle( const void *handle )
{
    struct handle_entry *entry;

    if (!(entry = find_handle( handle ))) return;
    entry->handle = HANDLE_REMOVED;
    entry->doc = NULL;
    handle_count--;
}

static BOOL register_doc( struct xmldoc *doc )
{
    SIZE_T count = 1;
    ULONG i, j;
    BOOL ret;

    for (i = 0; i < doc->ctx.cSignature; i++) count += 1 + doc->sigs[i]->sig.SignedInfo.cReference;

    AcquireSRWLockExclusive( &handle_lock );
    if ((ret = reserve_handles( count )))
    {
        insert_handle( doc, doc );
        for (i = 0; i < doc->ctx.cSignature; i++)
        {
            insert_handle( doc->sigs[i], doc );
            for (j = 0; j < doc->sigs[i]->sig.SignedInfo.cReference; j++) insert_handle( doc->sigs[i]->refs[j], doc );
        }
    }
    ReleaseSRWLockExclusive( &handle_lock );
    return ret;
}

static struct xmldoc *lock_doc( HCRYPTXML handle )
{
    struct handle_entry *entry;
    struct xmldoc *doc = NULL;

    AcquireSRWLockShared( &handle_lock );
    if ((entry = find_handle( handle )))
    {
        doc = entry->doc;
        InterlockedIncrement( &doc->refs );
    }
    ReleaseSRWLockShared( &handle_lock );

    if (doc && doc->serialize) EnterCriticalSection( &doc->cs );
    return doc;
}

static void release_doc( struct xmldoc *doc )
{
    if (!InterlockedDecrement( &doc->refs )) free_doc( doc );
}

static void unlock_doc( struct xmldoc *doc )
{
    if (doc->serialize) LeaveCriticalSection( &doc->cs );
    release_doc( doc );
}

HRESULT WINAPI CryptXmlClose( HCRYPTXML handle )
{
    struct handle_entry *entry;
    struct xmldoc *doc = NULL;
    HRESULT hr = S_OK;
    ULONG i, j;

    TRACE( "handle %p\n", handle );

    if (!handle) return E_INVALIDARG;

    AcquireSRWLockExclusive( &handle_lock );
    if (!(entry = find_handle( handle ))) hr = CRYPT_XML_E_HANDLE;
    else if (entry->doc != handle) hr = S_FALSE;  /* a signature or reference belongs to its document */
    else
    {
        doc = entry->doc;
        for (i = 0; i < doc->ctx.cSignature; i++)
        {
            for (j = 0; j < doc->sigs[i]->sig.SignedInfo.cReference; j++) remove_handle( doc->sigs[i]->refs[j] );
            remove_handle( doc->sigs[i] );
        }
        remove_handle( doc );
        if (!handle_count)
        {
            /* no document left: release the table */
            free( handle_table );
            handle_table = NULL;
            handle_size = handle_used = 0;
        }
    }
    ReleaseSRWLockExclusive( &handle_lock );

    if (doc) release_doc( doc );
    return hr;
}

HRESULT WINAPI CryptXmlGetDocContext( HCRYPTXML handle, const CRYPT_XML_DOC_CTXT **ctx )
{
    struct xmldoc *doc;
    HRESULT hr = S_OK;

    TRACE( "handle %p, ctx %p\n", handle, ctx );

    if (!handle || !ctx) return E_INVALIDARG;
    if (!(doc = lock_doc( handle )))
    {
        *ctx = NULL;
        return CRYPT_XML_E_HANDLE;
    }

    if (get_doc( handle )) *ctx = &doc->ctx;
    else
    {
        *ctx = NULL;
        hr = CRYPT_XML_E_HANDLE;
    }
    unlock_doc( doc );
    return hr;
}

HRESULT WINAPI CryptXmlGetSignature( HCRYPTXML handle, const CRYPT_XML_SIGNATURE **ret_sig )
{
    struct signature *sig;
    struct xmldoc *doc;
    HRESULT hr = S_OK;

    TRACE( "handle %p, ret_sig %p\n", handle, ret_sig );

    if (!handle || !ret_sig) return E_INVALIDARG;
    if (!(doc = lock_doc( handle )))
    {
        *ret_sig = NULL;
        return CRYPT_XML_E_HANDLE;
    }

    if ((sig = get_sig( handle ))) *ret_sig = &sig->sig;
    else
    {
        *ret_sig = NULL;
        hr = CRYPT_XML_E_HANDLE;
    }
    unlock_doc( doc );
    return hr;
}

HRESULT WINAPI CryptXmlGetReference( HCRYPTXML handle, const CRYPT_XML_REFERENCE **ret_ref )
{
    struct reference *ref;
    struct xmldoc *doc;
    HRESULT hr = S_OK;

    TRACE( "handle %p, ret_ref %p\n", handle, ret_ref );

    if (!handle || !ret_ref) return E_INVALIDARG;
    if (!(doc = lock_doc( handle )))
    {
        *ret_ref = NULL;
        return CRYPT_XML_E_HANDLE;
    }

    if ((ref = get_ref( handle ))) *ret_ref = &ref->ref;
    else
    {
        *ret_ref = NULL;
        hr = CRYPT_XML_E_HANDLE;
    }
    unlock_doc( doc );
    return hr;
}

HRESULT WINAPI CryptXmlGetStatus( HCRYPTXML handle, CRYPT_XML_STATUS *status )
{
    struct object *obj = handle;
    struct xmldoc *doc;

    TRACE( "handle %p, status %p\n", handle, status );

    if (!obj || !status) return E_INVALIDARG;
    if (!(doc = lock_doc( handle ))) return CRYPT_XML_E_HANDLE;

    *status = obj->status;
    unlock_doc( doc );
    return S_OK;
}

HRESULT WINAPI CryptXmlSetHMACSecret( HCRYPTXML handle, const BYTE *secret, ULONG secret_len )
{
    struct signature *sig;
    struct xmldoc *doc;
    BYTE *copy;
    HRESULT hr = S_OK;

    TRACE( "handle %p, secret %p, secret_len %lu\n", handle, secret, secret_len );

    if (!handle || (!secret && secret_len)) return E_INVALIDARG;
    if (!(doc = lock_doc( handle ))) return CRYPT_XML_E_HANDLE;

    if (!(sig = get_sig( handle ))) hr = CRYPT_XML_E_HANDLE;
    else if (!(copy = malloc( max( secret_len, 1 ) ))) hr = E_OUTOFMEMORY;
    else
    {
        if (secret_len) memcpy( copy, secret, secret_len );
        free( sig->hmac_secret );
        sig->hmac_secret = copy;
        sig->hmac_secret_len = secret_len;
    }
    unlock_doc( doc );
    return hr;
}

/* reference processing */

struct ref_data
{
    const struct node *apex;      /* node-set: subtree of apex ... */
    const struct node *exclude;   /* ... without this subtree */
    BOOL               comments;
    BYTE              *octets;    /* octet stream, once converted */
    ULONG              len;
};

/* whether an element or one of its ancestors has attributes in the xml namespace, xml:base aside */
static BOOL has_xml_attributes( const struct node *node )
{
    UINT i;

    for (; node && node->type == NODE_ELEMENT; node = node->parent)
        for (i = 0; i < node->attr_count; i++)
            if (!is_nsdecl( &node->attrs[i] ) && !wcscmp( node->attrs[i].uri, ns_xml ) &&
                wcscmp( node->attrs[i].local, L"base" ))
                return TRUE;
    return FALSE;
}

static BOOL resolve_uri( const struct xmldoc *doc, const WCHAR *uri, struct ref_data *data )
{
    const struct id_entry *entry;
    WCHAR *id;
    SIZE_T len;
    BOOL ret;

    memset( data, 0, sizeof(*data) );
    if (!uri) return FALSE;
    if (!uri[0])
    {
        data->apex = doc->root;
        return TRUE;
    }
    if (uri[0] != '#') return FALSE;
    uri++;

    if (!wcscmp( uri, L"xpointer(/)" ))
    {
        data->apex = doc->root;
        data->comments = TRUE;
        return TRUE;
    }
    if (!wcsncmp( uri, L"xpointer(id(", 12 ))
    {
        WCHAR quote;

        uri += 12;
        quote = *uri;
        len = wcslen( uri );
        if ((quote != '\'' && quote != '"') || len < 4 || uri[len - 3] != quote || wcscmp( uri + len - 2, L"))" ))
            return FALSE;
        if (!(id = calloc( len - 3, sizeof(WCHAR) ))) return FALSE;
        memcpy( id, uri + 1, (len - 4) * sizeof(WCHAR) );
        id[len - 4] = 0;
        data->comments = TRUE;
    }
    else
    {
        if (!(id = wcsdup( uri ))) return FALSE;
    }

    entry = find_id( doc, id );
    free( id );
    if (!(ret = (entry != NULL))) return FALSE;
    data->apex = entry->node;
    return TRUE;
}

static void collect_text( const struct node *node, const struct node *exclude, struct strbufW *buf )
{
    const struct node *child;

    if (node == exclude) return;
    if (node->type == NODE_TEXT) strbufW_append( buf, node->value, node->value_len );
    for (child = node->first; child; child = child->next) collect_text( child, exclude, buf );
}

/* applies the transforms; returns the error status bits */
static DWORD process_transforms( struct reference *ref, struct ref_data *data )
{
    struct signature *sig = ref->sig;
    ULONG i;

    for (i = 0; i < ref->ref.cTransform; i++)
    {
        const WCHAR *alg = ref->ref.rgTransform[i].wszAlgorithm;
        enum c14n_method method;
        BOOL comments;

        if (!wcscmp( alg, alg_enveloped ))
        {
            if (data->octets) return CRYPT_XML_STATUS_ERROR_NOT_SUPPORTED_TRANSFORM;
            data->exclude = sig->node;
        }
        else if ((method = get_c14n_method( alg, &comments )) != C14N_UNSUPPORTED)
        {
            if (data->octets) return CRYPT_XML_STATUS_ERROR_NOT_SUPPORTED_TRANSFORM;
            if (method == C14N_EXCLUSIVE && first_element( ref->transforms[i] ))
            {
                /* parameters (an InclusiveNamespaces PrefixList) are refused once digesting began, like native */
                FIXME( "exclusive canonicalization with parameters not supported\n" );
                ref->hdr.status.dwInfoStatus |= CRYPT_XML_STATUS_DIGESTING;
                return CRYPT_XML_STATUS_ERROR_NOT_SUPPORTED_TRANSFORM;
            }
            if (FAILED(canonicalize( data->apex, data->exclude, method, comments && data->comments,
                                     &data->octets, &data->len )))
                return CRYPT_XML_STATUS_ERROR_NOT_SUPPORTED_TRANSFORM;
        }
        else if (!wcscmp( alg, alg_base64 ))
        {
            struct strbufW buf = { 0 };
            DWORD size = 0;
            BYTE *out;

            if (data->octets)
            {
                FIXME( "base64 transform of an octet stream not supported\n" );
                return CRYPT_XML_STATUS_ERROR_NOT_SUPPORTED_TRANSFORM;
            }
            collect_text( data->apex, data->exclude, &buf );
            strbufW_append( &buf, L"", 0 );
            if (buf.error || !CryptStringToBinaryW( buf.str, buf.len, CRYPT_STRING_BASE64, NULL, &size, NULL, NULL ) ||
                !(out = malloc( max( size, 1 ) )) ||
                !CryptStringToBinaryW( buf.str, buf.len, CRYPT_STRING_BASE64, out, &size, NULL, NULL ))
            {
                free( buf.str );
                return CRYPT_XML_STATUS_ERROR_NOT_SUPPORTED_TRANSFORM;
            }
            free( buf.str );
            data->octets = out;
            data->len = size;
        }
        else
        {
            FIXME( "unsupported transform %s\n", debugstr_w( alg ) );
            return CRYPT_XML_STATUS_ERROR_NOT_SUPPORTED_TRANSFORM;
        }
    }

    if (!data->octets &&
        FAILED(canonicalize( data->apex, data->exclude, C14N_INCLUSIVE, FALSE, &data->octets, &data->len )))
        return CRYPT_XML_STATUS_ERROR_NOT_SUPPORTED_TRANSFORM;
    return 0;
}

static void reset_reference_status( struct reference *ref )
{
    const WCHAR *uri = ref->ref.wszUri;

    ref->hdr.status.dwErrorStatus = CRYPT_XML_STATUS_ERROR_NOT_RESOLVED;
    ref->hdr.status.dwInfoStatus = 0;
    if (uri && (!uri[0] || uri[0] == '#')) ref->hdr.status.dwInfoStatus = CRYPT_XML_STATUS_INTERNAL_REFERENCE;
}

/* Digests a reference. A digest mismatch is reported in the status only; an unresolved reference, a
 * transform or a digest method that cannot be applied fails the call, like native. */
static HRESULT verify_reference( struct reference *ref )
{
    const struct hash_alg *hash_alg;
    struct ref_data data;
    BYTE hash[64];
    ULONG hash_len;
    HRESULT hr = S_OK;

    reset_reference_status( ref );

    if (!(ref->hdr.status.dwInfoStatus & CRYPT_XML_STATUS_INTERNAL_REFERENCE))
    {
        FIXME( "external reference %s not supported\n", debugstr_w( ref->ref.wszUri ) );
        return CRYPT_XML_E_UNRESOLVED_REFERENCE;
    }
    if (!resolve_uri( ref->sig->doc, ref->ref.wszUri, &data )) return CRYPT_XML_E_UNRESOLVED_REFERENCE;
    ref->hdr.status.dwErrorStatus = 0;

    if (has_xml_attributes( data.apex ))
    {
        /* Native 64-bit never matches the digest of an element that has, or inherits, xml:* attributes other
         * than xml:base (xml:id, xml:lang; native 32-bit crashes), whichever canonical form was signed. */
        FIXME( "reference %s to an element with xml:* attributes reported invalid, like native\n",
               debugstr_w( ref->ref.wszUri ) );
        ref->hdr.status.dwErrorStatus = CRYPT_XML_STATUS_ERROR_DIGEST_INVALID;
        return S_OK;
    }

    if (process_transforms( ref, &data ))
    {
        free( data.octets );
        return CRYPT_XML_E_TRANSFORM;
    }

    if (!(hash_alg = find_hash_alg( ref->ref.DigestMethod.wszAlgorithm )))
    {
        FIXME( "unsupported digest method %s\n", debugstr_w( ref->ref.DigestMethod.wszAlgorithm ) );
        ref->hdr.status.dwErrorStatus = CRYPT_XML_STATUS_ERROR_NOT_SUPPORTED_ALGORITHM;
        hr = CRYPT_XML_E_ALGORITHM;
    }
    else if (FAILED(hr = compute_hash( hash_alg->bcrypt, NULL, 0, data.octets, data.len, hash, &hash_len )))
    {
        ref->hdr.status.dwErrorStatus = CRYPT_XML_STATUS_ERROR_DIGEST_INVALID;
        hr = CRYPT_XML_E_HASH_FAILED;
    }
    else if (hash_len != ref->ref.DigestValue.cbData || memcmp( hash, ref->ref.DigestValue.pbData, hash_len ))
    {
        ref->hdr.status.dwErrorStatus = CRYPT_XML_STATUS_ERROR_DIGEST_INVALID;
    }
    else
    {
        ref->hdr.status.dwInfoStatus |= CRYPT_XML_STATUS_DIGEST_VALID;
    }
    free( data.octets );
    return hr;
}

/* compares in a time that does not depend on where the values differ */
static BOOL equal_secret( const BYTE *a, const BYTE *b, ULONG len )
{
    BYTE diff = 0;
    ULONG i;

    for (i = 0; i < len; i++) diff |= a[i] ^ b[i];
    return !diff;
}

/* The signature method names the key's algorithm: bcrypt verifies with whatever the key is, so an RSA method with
 * an ECDSA key (or the reverse) would otherwise check an ECDSA signature. Native fails such a pair. */
static BOOL key_matches( BCRYPT_KEY_HANDLE key, enum sig_type type )
{
    WCHAR name[32];
    ULONG size;

    if (BCryptGetProperty( key, BCRYPT_ALGORITHM_NAME, (UCHAR *)name, sizeof(name), &size, 0 )) return FALSE;
    if (type == SIG_RSA) return !wcscmp( name, BCRYPT_RSA_ALGORITHM ) || !wcscmp( name, BCRYPT_RSA_SIGN_ALGORITHM );
    if (type == SIG_ECDSA) return !wcsncmp( name, BCRYPT_ECDSA_ALGORITHM, wcslen( BCRYPT_ECDSA_ALGORITHM ) );
    return FALSE;
}

static HRESULT verify_signature_value( struct signature *sig, BCRYPT_KEY_HANDLE key )
{
    const struct sig_alg *alg;
    enum c14n_method method;
    BYTE hash[64], *data;
    ULONG hash_len, len;
    BOOL comments;
    HRESULT ret = CRYPT_XML_E_VERIFY_FAILED;

    /* the decode rejected unsupported methods already */
    if ((method = get_c14n_method( sig->sig.SignedInfo.Canonicalization.wszAlgorithm, &comments )) == C14N_UNSUPPORTED)
        return CRYPT_XML_E_TRANSFORM;
    if (!(alg = find_sig_alg( sig->sig.SignedInfo.SignatureMethod.wszAlgorithm )))
    {
        FIXME( "unsupported signature method %s\n", debugstr_w( sig->sig.SignedInfo.SignatureMethod.wszAlgorithm ) );
        return CRYPT_XML_E_ALGORITHM;
    }

    if (FAILED(canonicalize( sig->signed_info, NULL, method, comments, &data, &len )))
        return E_OUTOFMEMORY;

    switch (alg->type)
    {
    case SIG_HMAC:
        /* HMAC takes the secret only; a key is refused, like native. Like native, an HMACOutputLength parameter
         * is not read and the whole HMAC must match: a truncated value fails whatever length is declared, so no
         * short tag can pass (the CVE-2009-0217 class), while a declared length is not checked either. */
        if (!key && sig->hmac_secret &&
            SUCCEEDED(compute_hash( alg->hash, sig->hmac_secret, sig->hmac_secret_len, data, len, hash, &hash_len )) &&
            hash_len == sig->sig.SignatureValue.cbData &&
            equal_secret( hash, sig->sig.SignatureValue.pbData, hash_len ))
            ret = S_OK;
        break;

    case SIG_RSA:
    case SIG_ECDSA:
    {
        BCRYPT_PKCS1_PADDING_INFO padding = { alg->hash };

        if (!key || !key_matches( key, alg->type )) break;
        if (FAILED(compute_hash( alg->hash, NULL, 0, data, len, hash, &hash_len ))) break;
        if (!BCryptVerifySignature( key, alg->type == SIG_RSA ? &padding : NULL, hash, hash_len,
                                    sig->sig.SignatureValue.pbData, sig->sig.SignatureValue.cbData,
                                    alg->type == SIG_RSA ? BCRYPT_PAD_PKCS1 : 0 ))
            ret = S_OK;
        break;
    }
    }

    free( data );
    return ret;
}

HRESULT WINAPI CryptXmlVerifySignature( HCRYPTXML handle, BCRYPT_KEY_HANDLE key, DWORD flags )
{
    struct signature *sig;
    struct xmldoc *doc;
    BOOL all_valid = TRUE;
    HRESULT hr;
    ULONG i;

    TRACE( "handle %p, key %p, flags %lx\n", handle, key, flags );

    if (!handle) return E_INVALIDARG;
    if (!(doc = lock_doc( handle ))) return CRYPT_XML_E_HANDLE;
    if (!(sig = get_sig( handle )))
    {
        unlock_doc( doc );
        return CRYPT_XML_E_HANDLE;
    }
    if (flags & ~CRYPT_XML_FLAG_DISABLE_EXTENSIONS) FIXME( "unsupported flags %#lx\n", flags );

    /* The signature value is checked first; the references are digested only when it is valid. The key
     * from KeyInfo is not used on its own: callers pass KeyInfo's hVerifyKey or their own key. */
    for (i = 0; i < sig->sig.SignedInfo.cReference; i++) reset_reference_status( sig->refs[i] );
    sig->hdr.status.dwErrorStatus = sig->hdr.status.dwInfoStatus = 0;

    if (SUCCEEDED(hr = verify_signature_value( sig, key )))
    {
        sig->hdr.status.dwInfoStatus |= CRYPT_XML_STATUS_SIGNATURE_VALID;
        for (i = 0; i < sig->sig.SignedInfo.cReference; i++)
            if (FAILED(hr = verify_reference( sig->refs[i] ))) break;
    }
    else sig->hdr.status.dwErrorStatus |= CRYPT_XML_STATUS_ERROR_SIGNATURE_INVALID;

    for (i = 0; i < sig->sig.SignedInfo.cReference; i++)
    {
        sig->hdr.status.dwErrorStatus |= sig->refs[i]->hdr.status.dwErrorStatus;
        if (!(sig->refs[i]->hdr.status.dwInfoStatus & CRYPT_XML_STATUS_DIGEST_VALID)) all_valid = FALSE;
    }
    if (all_valid && !sig->hdr.status.dwErrorStatus) sig->hdr.status.dwInfoStatus |= CRYPT_XML_STATUS_DIGEST_VALID;

    /* the document reports the signature results, without the digest summary */
    doc->hdr.status.dwErrorStatus = doc->hdr.status.dwInfoStatus = 0;
    for (i = 0; i < doc->ctx.cSignature; i++)
    {
        doc->hdr.status.dwErrorStatus |= doc->sigs[i]->hdr.status.dwErrorStatus;
        doc->hdr.status.dwInfoStatus |= doc->sigs[i]->hdr.status.dwInfoStatus & ~CRYPT_XML_STATUS_DIGEST_VALID;
    }

    unlock_doc( doc );
    return hr;
}

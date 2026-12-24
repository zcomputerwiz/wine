/*
 * Copyright 2026 WineExplorer contributors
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

#ifndef __WINE_WINDOWS_WEB_HTTP_PRIVATE_H
#define __WINE_WINDOWS_WEB_HTTP_PRIVATE_H

#include <limits.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>

/* IHttpClient3 and IHttpRequestMessage2 are in contract 15. */
#define WINDOWS_FOUNDATION_UNIVERSALAPICONTRACT_VERSION 0xf0000

#include "windef.h"
#include "winbase.h"
#include "winhttp.h"
#include "wincrypt.h"

#define COBJMACROS
#include "objbase.h"
#include "winstring.h"
#include "roapi.h"
#include "activation.h"
#include "wine/list.h"

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#define WIDL_using_Windows_Globalization
#define WIDL_using_Windows_Networking
#define WIDL_using_Windows_Networking_Sockets
#define WIDL_using_Windows_Security_Credentials
#define WIDL_using_Windows_Security_Cryptography_Certificates
#define WIDL_using_Windows_Storage_Streams
#define WIDL_using_Windows_System
#define WIDL_using_Windows_Web_Http
#define WIDL_using_Windows_Web_Http_Headers
#define WIDL_using_Windows_Web_Http_Filters
#include "robuffer.h"
#include "windows.foundation.h"
#include "windows.globalization.h"
#include "windows.networking.h"
#include "windows.networking.sockets.h"
#include "windows.security.credentials.h"
#include "windows.security.cryptography.certificates.h"
#include "windows.storage.streams.h"
#include "windows.system.h"
#include "windows.web.http.h"

#include "wine/debug.h"

/* Helper to create an HSTRING from a wide string literal. */
#define create_hstring_literal( str, out ) WindowsCreateString( str, ARRAY_SIZE(str) - 1, out )

/* ---- Static factory helpers (main.c) ---- */

struct static_factory;
struct static_iface
{
    const void *lpVtbl;
    struct static_factory *factory;
};

struct static_factory
{
    IActivationFactory IActivationFactory_iface;
    LONG ref;
    const WCHAR *class_name;
    HRESULT (*activate)( IInspectable **instance );
    UINT32 count;
    struct
    {
        const GUID *iid;
        struct static_iface iface;
    } statics[4];
};

extern const struct IActivationFactoryVtbl static_factory_vtbl;
extern HRESULT WINAPI static_factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out );
extern ULONG WINAPI static_factory_AddRef( IActivationFactory *iface );
extern ULONG WINAPI static_factory_Release( IActivationFactory *iface );
extern HRESULT WINAPI static_factory_GetIids( IActivationFactory *iface, ULONG *count, IID **iids );
extern HRESULT WINAPI static_factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *name );
extern HRESULT WINAPI static_factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *level );

#define DEFINE_STATICS_IINSPECTABLE( pfx, type )                                       \
    static HRESULT WINAPI pfx##_QueryInterface( type *iface, REFIID iid, void **out )  \
    {                                                                                  \
        return static_factory_QueryInterface( (IActivationFactory *)iface, iid, out ); \
    }                                                                                  \
    static ULONG WINAPI pfx##_AddRef( type *iface )                                    \
    {                                                                                  \
        return static_factory_AddRef( (IActivationFactory *)iface );                   \
    }                                                                                  \
    static ULONG WINAPI pfx##_Release( type *iface )                                   \
    {                                                                                  \
        return static_factory_Release( (IActivationFactory *)iface );                  \
    }                                                                                  \
    static HRESULT WINAPI pfx##_GetIids( type *iface, ULONG *count, IID **iids )       \
    {                                                                                  \
        return static_factory_GetIids( (IActivationFactory *)iface, count, iids );     \
    }                                                                                  \
    static HRESULT WINAPI pfx##_GetRuntimeClassName( type *iface, HSTRING *name )      \
    {                                                                                  \
        return static_factory_GetRuntimeClassName( (IActivationFactory *)iface, name );\
    }                                                                                  \
    static HRESULT WINAPI pfx##_GetTrustLevel( type *iface, TrustLevel *level )        \
    {                                                                                  \
        return static_factory_GetTrustLevel( (IActivationFactory *)iface, level );     \
    }

#define DEFINE_IINSPECTABLE_( pfx, iface_type, impl_type, impl_from, iface_mem, expr )             \
    static inline impl_type *impl_from( iface_type *iface )                                        \
    {                                                                                              \
        return CONTAINING_RECORD( iface, impl_type, iface_mem );                                   \
    }                                                                                              \
    static HRESULT WINAPI pfx##_QueryInterface( iface_type *iface, REFIID iid, void **out )        \
    {                                                                                              \
        impl_type *impl = impl_from( iface );                                                      \
        return IInspectable_QueryInterface( (IInspectable *)(expr), iid, out );                    \
    }                                                                                              \
    static ULONG WINAPI pfx##_AddRef( iface_type *iface )                                          \
    {                                                                                              \
        impl_type *impl = impl_from( iface );                                                      \
        return IInspectable_AddRef( (IInspectable *)(expr) );                                      \
    }                                                                                              \
    static ULONG WINAPI pfx##_Release( iface_type *iface )                                         \
    {                                                                                              \
        impl_type *impl = impl_from( iface );                                                      \
        return IInspectable_Release( (IInspectable *)(expr) );                                     \
    }                                                                                              \
    static HRESULT WINAPI pfx##_GetIids( iface_type *iface, ULONG *iid_count, IID **iids )         \
    {                                                                                              \
        impl_type *impl = impl_from( iface );                                                      \
        return IInspectable_GetIids( (IInspectable *)(expr), iid_count, iids );                    \
    }                                                                                              \
    static HRESULT WINAPI pfx##_GetRuntimeClassName( iface_type *iface, HSTRING *class_name )      \
    {                                                                                              \
        impl_type *impl = impl_from( iface );                                                      \
        return IInspectable_GetRuntimeClassName( (IInspectable *)(expr), class_name );             \
    }                                                                                              \
    static HRESULT WINAPI pfx##_GetTrustLevel( iface_type *iface, TrustLevel *trust_level )        \
    {                                                                                              \
        impl_type *impl = impl_from( iface );                                                      \
        return IInspectable_GetTrustLevel( (IInspectable *)(expr), trust_level );                  \
    }

#define DEFINE_IINSPECTABLE( pfx, iface_type, impl_type, base_iface )                              \
    DEFINE_IINSPECTABLE_( pfx, iface_type, impl_type, impl_from_##iface_type, iface_type##_iface, &impl->base_iface )

/* Shared boxing helpers (main.c) using Windows.Foundation.PropertyValue */
HRESULT box_uint32( UINT32 value, IReference_UINT32 **out );
HRESULT box_uint64( UINT64 value, IReference_UINT64 **out );
HRESULT box_double( DOUBLE value, IReference_DOUBLE **out );
HRESULT box_datetime( DateTime value, IReference_DateTime **out );
HRESULT box_timespan( TimeSpan value, IReference_TimeSpan **out );

/* Shared buffer / stream helpers (main.c) */
HRESULT create_buffer_from_bytes( const BYTE *data, UINT32 len, IBuffer **out );
HRESULT get_buffer_bytes( IBuffer *buffer, BYTE **data, UINT32 *len );
HRESULT create_uri_from_string( const WCHAR *str, IUriRuntimeClass **out );
HRESULT create_hostname_from_string( const WCHAR *str, IHostName **out );
HRESULT create_language_from_string( const WCHAR *str, ILanguage **out );
HRESULT wcsdup_hstring( HSTRING hstr, WCHAR **out );
WCHAR *wcsdup_len( const WCHAR *s, SIZE_T len );
char *wstr_to_utf8( const WCHAR *ws, UINT32 wlen, UINT32 *out_len );
WCHAR *utf8_to_wstr( const char *s, UINT32 len, UINT32 *out_wlen );
HRESULT http_hr_from_win32( DWORD err );
BOOL is_http_token( const WCHAR *s, UINT32 len );
BOOL is_http_token_char( WCHAR c );
BOOL is_valid_header_value( const WCHAR *s, UINT32 len );
BOOL http_bytes_reserve( BYTE **buf, UINT32 *cap, UINT32 cur, UINT32 add );

/* ---- Async operations (async.c) ---- */

struct http_async_op;

typedef void (*http_async_cancel_cb)( void *ctx );
typedef HRESULT (*http_async_work_cb)( struct http_async_op *op, void *ctx, IUnknown **result_obj,
                                       HSTRING *result_str, UINT64 *result_u64 );

/* Create and start an asynchronous operation. If work_cb is NULL, completes immediately. */
HRESULT http_async_op_create_http( http_async_work_cb work_cb, http_async_cancel_cb cancel_cb,
                                   void *ctx, void (*free_ctx)( void * ),
                                   const IID *op_iid, const WCHAR *class_name,
                                   int result_kind, BOOL has_http_progress, void **out );

enum http_async_result_kind
{
    HTTP_ASYNC_RES_OBJECT,
    HTTP_ASYNC_RES_HSTRING,
    HTTP_ASYNC_RES_UINT64,
};

void http_async_op_report_http_progress( struct http_async_op *op, const HttpProgress *progress );
void http_async_op_report_u64_progress( struct http_async_op *op, UINT64 progress );
BOOL http_async_op_is_canceled( struct http_async_op *op );
HANDLE http_async_op_get_cancel_event( struct http_async_op *op );
void http_async_op_addref( struct http_async_op *op );
void http_async_op_release( struct http_async_op *op );

HRESULT async_http_response_create( http_async_work_cb work_cb, http_async_cancel_cb cancel_cb,
                                    void *ctx, void (*free_ctx)( void * ),
                                    IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress **out );
HRESULT async_http_buffer_create( http_async_work_cb work_cb, http_async_cancel_cb cancel_cb,
                                  void *ctx, void (*free_ctx)( void * ),
                                  IAsyncOperationWithProgress_IBuffer_HttpProgress **out );
HRESULT async_http_stream_create( http_async_work_cb work_cb, http_async_cancel_cb cancel_cb,
                                  void *ctx, void (*free_ctx)( void * ),
                                  IAsyncOperationWithProgress_IInputStream_HttpProgress **out );
HRESULT async_http_string_create( http_async_work_cb work_cb, http_async_cancel_cb cancel_cb,
                                  void *ctx, void (*free_ctx)( void * ),
                                  IAsyncOperationWithProgress_HSTRING_HttpProgress **out );
HRESULT async_http_request_result_create( http_async_work_cb work_cb, http_async_cancel_cb cancel_cb,
                                          void *ctx, void (*free_ctx)( void * ),
                                          IAsyncOperationWithProgress_HttpRequestResult_HttpProgress **out );
HRESULT async_http_get_buffer_result_create( http_async_work_cb work_cb, http_async_cancel_cb cancel_cb,
                                             void *ctx, void (*free_ctx)( void * ),
                                             IAsyncOperationWithProgress_HttpGetBufferResult_HttpProgress **out );
HRESULT async_http_get_stream_result_create( http_async_work_cb work_cb, http_async_cancel_cb cancel_cb,
                                             void *ctx, void (*free_ctx)( void * ),
                                             IAsyncOperationWithProgress_HttpGetInputStreamResult_HttpProgress **out );
HRESULT async_http_get_string_result_create( http_async_work_cb work_cb, http_async_cancel_cb cancel_cb,
                                             void *ctx, void (*free_ctx)( void * ),
                                             IAsyncOperationWithProgress_HttpGetStringResult_HttpProgress **out );

HRESULT async_content_u64_create( http_async_work_cb work_cb, http_async_cancel_cb cancel_cb,
                                  void *ctx, void (*free_ctx)( void * ),
                                  IAsyncOperationWithProgress_UINT64_UINT64 **out );
HRESULT async_content_buffer_create( http_async_work_cb work_cb, http_async_cancel_cb cancel_cb,
                                     void *ctx, void (*free_ctx)( void * ),
                                     IAsyncOperationWithProgress_IBuffer_UINT64 **out );
HRESULT async_content_stream_create( http_async_work_cb work_cb, http_async_cancel_cb cancel_cb,
                                     void *ctx, void (*free_ctx)( void * ),
                                     IAsyncOperationWithProgress_IInputStream_UINT64 **out );
HRESULT async_content_string_create( http_async_work_cb work_cb, http_async_cancel_cb cancel_cb,
                                     void *ctx, void (*free_ctx)( void * ),
                                     IAsyncOperationWithProgress_HSTRING_UINT64 **out );

/* ---- Generic HTTP/Cookie/Cert vectors (cookies.c / filter.c) ---- */

HRESULT cert_error_vector_create( IVector_ChainValidationResult **out );
HRESULT cert_error_vector_view_create( const ChainValidationResult *items, UINT32 count,
                                       IVectorView_ChainValidationResult **out );
HRESULT cert_error_vector_get_snapshot( IVector_ChainValidationResult *vec, ChainValidationResult **items, UINT32 *count );
HRESULT winrt_cert_create( const CERT_CONTEXT *ctx, ICertificate **out );
HRESULT cert_vector_view_create( ICertificate **items, UINT32 count, IVectorView_Certificate **out );
HRESULT empty_cert_vector_view_create( IVectorView_Certificate **out );
HRESULT empty_cert_error_vector_view_create( IVectorView_ChainValidationResult **out );

/* ---- Cookies (cookies.c) ---- */

HRESULT cookie_create( HSTRING name, HSTRING domain, HSTRING path, IHttpCookie **out );
HRESULT cookie_manager_create( IHttpCookieManager **out );
HRESULT cookie_store_get_header( const WCHAR *scheme, const WCHAR *host, const WCHAR *path, WCHAR **out_header );
void cookie_store_set_from_header( const WCHAR *scheme, const WCHAR *host, const WCHAR *path, const WCHAR *set_cookie );

/* ---- HttpMethod (message.c) ---- */

HRESULT http_method_create( HSTRING method, IHttpMethod **out );
HRESULT http_method_get_static( const WCHAR *name, IHttpMethod **out );

/* ---- Headers (headers.c / header_values.c) ---- */

HRESULT request_headers_create( IHttpRequestHeaderCollection **out );
HRESULT response_headers_create( IHttpResponseHeaderCollection **out );
HRESULT content_headers_create( IHttpContentHeaderCollection **out );
void header_map_remove_internal( IHttpRequestHeaderCollection *headers, const WCHAR *name );

HRESULT header_name_value_create( HSTRING name, HSTRING value, IHttpNameValueHeaderValue **out );
HRESULT header_name_value_parse( HSTRING input, IHttpNameValueHeaderValue **out );
HRESULT header_name_value_vector_create( void (*on_change)( void *ctx ), void *ctx,
                                         IVector_HttpNameValueHeaderValue **out );
HRESULT header_media_type_create( HSTRING media_type, IHttpMediaTypeHeaderValue **out );
HRESULT header_media_type_parse( HSTRING input, IHttpMediaTypeHeaderValue **out );
HRESULT header_credentials_create( HSTRING scheme, HSTRING token, IHttpCredentialsHeaderValue **out );
HRESULT header_credentials_parse( HSTRING input, IHttpCredentialsHeaderValue **out );
HRESULT header_challenge_create( HSTRING scheme, HSTRING token, IHttpChallengeHeaderValue **out );
HRESULT header_challenge_parse( HSTRING input, IHttpChallengeHeaderValue **out );
HRESULT header_content_disposition_create( HSTRING type, IHttpContentDispositionHeaderValue **out );
HRESULT header_content_disposition_parse( HSTRING input, IHttpContentDispositionHeaderValue **out );
HRESULT header_content_range_create_length( UINT64 length, IHttpContentRangeHeaderValue **out );
HRESULT header_content_range_create_range( UINT64 from, UINT64 to, IHttpContentRangeHeaderValue **out );
HRESULT header_content_range_create_range_length( UINT64 from, UINT64 to, UINT64 length, IHttpContentRangeHeaderValue **out );
HRESULT header_content_range_parse( HSTRING input, IHttpContentRangeHeaderValue **out );
HRESULT header_date_or_delta_parse( HSTRING input, IHttpDateOrDeltaHeaderValue **out );
HRESULT header_date_or_delta_create_date( DateTime dt, IHttpDateOrDeltaHeaderValue **out );
HRESULT header_date_or_delta_create_delta( TimeSpan ts, IHttpDateOrDeltaHeaderValue **out );
HRESULT header_cookie_pair_create( HSTRING name, HSTRING value, IHttpCookiePairHeaderValue **out );
HRESULT header_cookie_pair_parse( HSTRING input, IHttpCookiePairHeaderValue **out );
HRESULT header_expectation_create( HSTRING name, HSTRING value, IHttpExpectationHeaderValue **out );
HRESULT header_expectation_parse( HSTRING input, IHttpExpectationHeaderValue **out );
HRESULT header_product_create( HSTRING name, HSTRING version, IHttpProductHeaderValue **out );
HRESULT header_product_parse( HSTRING input, IHttpProductHeaderValue **out );
HRESULT header_product_info_create_comment( HSTRING comment, IHttpProductInfoHeaderValue **out );
HRESULT header_product_info_create_product( HSTRING name, HSTRING version, IHttpProductInfoHeaderValue **out );
HRESULT header_product_info_parse( HSTRING input, IHttpProductInfoHeaderValue **out );
HRESULT header_connection_option_create( HSTRING token, IHttpConnectionOptionHeaderValue **out );
HRESULT header_connection_option_parse( HSTRING input, IHttpConnectionOptionHeaderValue **out );
HRESULT header_content_coding_create( HSTRING coding, IHttpContentCodingHeaderValue **out );
HRESULT header_content_coding_parse( HSTRING input, IHttpContentCodingHeaderValue **out );
HRESULT header_content_coding_q_create( HSTRING coding, BOOL has_q, DOUBLE q, IHttpContentCodingWithQualityHeaderValue **out );
HRESULT header_content_coding_q_parse( HSTRING input, IHttpContentCodingWithQualityHeaderValue **out );
HRESULT header_lang_range_q_create( HSTRING range, BOOL has_q, DOUBLE q, IHttpLanguageRangeWithQualityHeaderValue **out );
HRESULT header_lang_range_q_parse( HSTRING input, IHttpLanguageRangeWithQualityHeaderValue **out );
HRESULT header_media_type_q_create( HSTRING media_type, BOOL has_q, DOUBLE q, IHttpMediaTypeWithQualityHeaderValue **out );
HRESULT header_media_type_q_parse( HSTRING input, IHttpMediaTypeWithQualityHeaderValue **out );
HRESULT header_transfer_coding_create( HSTRING input, IHttpTransferCodingHeaderValue **out );
HRESULT header_transfer_coding_parse( HSTRING input, IHttpTransferCodingHeaderValue **out );

/* HTTP date formatting/parsing (header_values.c) */
BOOL http_parse_date( const WCHAR *str, DateTime *out );
HRESULT http_format_date( DateTime dt, WCHAR *buf, SIZE_T buf_len );
BOOL http_parse_timespan_seconds( const WCHAR *str, TimeSpan *out );
BOOL http_parse_quality( const WCHAR *str, DOUBLE *out );
BOOL http_parse_uint64( const WCHAR *str, UINT64 *out );
BOOL http_parse_uint32( const WCHAR *str, UINT32 *out );
void http_trim_ows( const WCHAR **start, const WCHAR **end );

/* Typed collection constructors bound to a parent header map (headers.c) */
typedef void (*header_collection_sync_cb)( void *ctx );

HRESULT header_cache_directive_collection_create( header_collection_sync_cb cb, void *ctx,
                                                  IHttpCacheDirectiveHeaderValueCollection **out );
HRESULT header_challenge_collection_create( header_collection_sync_cb cb, void *ctx,
                                            IHttpChallengeHeaderValueCollection **out );
HRESULT header_connection_option_collection_create( header_collection_sync_cb cb, void *ctx,
                                                    IHttpConnectionOptionHeaderValueCollection **out );
HRESULT header_content_coding_collection_create( header_collection_sync_cb cb, void *ctx,
                                                 IHttpContentCodingHeaderValueCollection **out );
HRESULT header_content_coding_q_collection_create( header_collection_sync_cb cb, void *ctx,
                                                   IHttpContentCodingWithQualityHeaderValueCollection **out );
HRESULT header_cookie_pair_collection_create( header_collection_sync_cb cb, void *ctx,
                                              IHttpCookiePairHeaderValueCollection **out );
HRESULT header_expectation_collection_create( header_collection_sync_cb cb, void *ctx,
                                              IHttpExpectationHeaderValueCollection **out );
HRESULT header_language_collection_create( header_collection_sync_cb cb, void *ctx,
                                           IHttpLanguageHeaderValueCollection **out );
HRESULT header_lang_range_q_collection_create( header_collection_sync_cb cb, void *ctx,
                                               IHttpLanguageRangeWithQualityHeaderValueCollection **out );
HRESULT header_media_type_q_collection_create( header_collection_sync_cb cb, void *ctx,
                                               IHttpMediaTypeWithQualityHeaderValueCollection **out );
HRESULT header_method_collection_create( header_collection_sync_cb cb, void *ctx,
                                         IHttpMethodHeaderValueCollection **out );
HRESULT header_product_info_collection_create( header_collection_sync_cb cb, void *ctx,
                                               IHttpProductInfoHeaderValueCollection **out );
HRESULT header_transfer_coding_collection_create( header_collection_sync_cb cb, void *ctx,
                                                  IHttpTransferCodingHeaderValueCollection **out );

/* ---- Shared WinHTTP transfer object (content.c) ---- */

struct http_transfer;

struct http_transfer *http_transfer_create( HINTERNET hsession, HINTERNET hconnect, HINTERNET hrequest );
void http_transfer_addref( struct http_transfer *tr );
void http_transfer_release( struct http_transfer *tr );
void http_transfer_close( struct http_transfer *tr );
BOOL http_transfer_is_closed( struct http_transfer *tr );
void http_transfer_set_body_info( struct http_transfer *tr, BOOL has_cl, UINT64 content_len );
HRESULT http_transfer_read( struct http_transfer *tr, void *buf, DWORD to_read, DWORD *out_read );

/* ---- Content (content.c) ---- */

HRESULT http_string_content_create( HSTRING content, UnicodeEncoding encoding, HSTRING media_type, IHttpContent **out );
HRESULT http_buffer_content_create( IBuffer *buffer, UINT32 offset, UINT32 count, BOOL use_range, IHttpContent **out );
HRESULT http_stream_content_create( IInputStream *stream, IHttpContent **out );
HRESULT http_form_content_create( IIterable_IKeyValuePair_HSTRING_HSTRING *items, IHttpContent **out );
HRESULT http_response_stream_content_create( struct http_transfer *tr, IHttpContent **out );

/* ---- Messages (message.c) ---- */

HRESULT http_transport_info_create( IHttpTransportInformation **out );
HRESULT http_request_message_create( IHttpMethod *method, IUriRuntimeClass *uri, IHttpRequestMessage **out );
HRESULT http_response_message_create( HttpStatusCode status_code, IHttpResponseMessage **out );
HRESULT http_request_result_create( HRESULT err, IHttpRequestMessage *req, IHttpResponseMessage *resp, IHttpRequestResult **out );
HRESULT http_get_buffer_result_create( HRESULT err, IHttpRequestMessage *req, IHttpResponseMessage *resp, IBuffer *val, IHttpGetBufferResult **out );
HRESULT http_get_stream_result_create( HRESULT err, IHttpRequestMessage *req, IHttpResponseMessage *resp, IInputStream *val, IHttpGetInputStreamResult **out );
HRESULT http_get_string_result_create( HRESULT err, IHttpRequestMessage *req, IHttpResponseMessage *resp, HSTRING val, IHttpGetStringResult **out );
const WCHAR *http_default_reason_phrase( HttpStatusCode status );

/* ---- Filter & Client (filter.c / client.c) ---- */

HRESULT http_base_filter_create( IHttpBaseProtocolFilter **out );
BOOL http_is_own_base_filter( IHttpFilter *filter, IHttpBaseProtocolFilter **out );
HRESULT http_base_filter_send_request( IHttpBaseProtocolFilter *filter, IHttpRequestMessage *request,
                                       HttpCompletionOption option,
                                       struct http_async_op *op, IHttpResponseMessage **out_resp );
HRESULT http_client_create( IHttpFilter *filter, IHttpClient **out );

/* ---- Activation Factories ---- */

extern IActivationFactory *http_buffer_content_factory;
extern IActivationFactory *http_client_factory;
extern IActivationFactory *http_cookie_factory;
extern IActivationFactory *http_form_content_factory;
extern IActivationFactory *http_method_factory;
extern IActivationFactory *http_request_message_factory;
extern IActivationFactory *http_response_message_factory;
extern IActivationFactory *http_stream_content_factory;
extern IActivationFactory *http_string_content_factory;
extern IActivationFactory *http_base_filter_factory;

extern IActivationFactory *http_challenge_value_factory;
extern IActivationFactory *http_connection_option_value_factory;
extern IActivationFactory *http_content_coding_value_factory;
extern IActivationFactory *http_content_coding_q_value_factory;
extern IActivationFactory *http_content_disposition_value_factory;
extern IActivationFactory *http_content_header_collection_factory;
extern IActivationFactory *http_content_range_value_factory;
extern IActivationFactory *http_cookie_pair_value_factory;
extern IActivationFactory *http_credentials_value_factory;
extern IActivationFactory *http_date_or_delta_value_factory;
extern IActivationFactory *http_expectation_value_factory;
extern IActivationFactory *http_lang_range_q_value_factory;
extern IActivationFactory *http_media_type_value_factory;
extern IActivationFactory *http_media_type_q_value_factory;
extern IActivationFactory *http_name_value_value_factory;
extern IActivationFactory *http_product_value_factory;
extern IActivationFactory *http_product_info_value_factory;
extern IActivationFactory *http_transfer_coding_value_factory;

#endif /* __WINE_WINDOWS_WEB_HTTP_PRIVATE_H */

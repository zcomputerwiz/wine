/*
 * WinRT Windows.Web.Http Implementation
 *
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

#include "initguid.h"
#include "private.h"
#include "weakreference.h" /* its identifiers, for client.c and filter.c */

WINE_DEFAULT_DEBUG_CHANNEL(http);

BOOL WINAPI DllMain( HINSTANCE instance, DWORD reason, void *reserved )
{
    if (reason == DLL_PROCESS_ATTACH)
        DisableThreadLibraryCalls( instance );
    return TRUE;
}

HRESULT WINAPI DllGetClassObject( REFCLSID clsid, REFIID riid, void **out )
{
    FIXME( "clsid %s, riid %s, out %p stub!\n", debugstr_guid( clsid ), debugstr_guid( riid ), out );
    if (!out) return E_POINTER;
    *out = NULL;
    return CLASS_E_CLASSNOTAVAILABLE;
}

HRESULT WINAPI DllGetActivationFactory( HSTRING classid, IActivationFactory **factory )
{
    static const struct
    {
        const WCHAR *name;
        IActivationFactory **factory;
    } classes[] =
    {
        { RuntimeClass_Windows_Web_Http_HttpBufferContent, &http_buffer_content_factory },
        { RuntimeClass_Windows_Web_Http_HttpClient, &http_client_factory },
        { RuntimeClass_Windows_Web_Http_HttpCookie, &http_cookie_factory },
        { RuntimeClass_Windows_Web_Http_HttpFormUrlEncodedContent, &http_form_content_factory },
        { RuntimeClass_Windows_Web_Http_HttpMethod, &http_method_factory },
        { RuntimeClass_Windows_Web_Http_HttpRequestMessage, &http_request_message_factory },
        { RuntimeClass_Windows_Web_Http_HttpResponseMessage, &http_response_message_factory },
        { RuntimeClass_Windows_Web_Http_HttpStreamContent, &http_stream_content_factory },
        { RuntimeClass_Windows_Web_Http_HttpStringContent, &http_string_content_factory },
        { RuntimeClass_Windows_Web_Http_Filters_HttpBaseProtocolFilter, &http_base_filter_factory },
        { RuntimeClass_Windows_Web_Http_Headers_HttpChallengeHeaderValue, &http_challenge_value_factory },
        { RuntimeClass_Windows_Web_Http_Headers_HttpConnectionOptionHeaderValue, &http_connection_option_value_factory },
        { RuntimeClass_Windows_Web_Http_Headers_HttpContentCodingHeaderValue, &http_content_coding_value_factory },
        { RuntimeClass_Windows_Web_Http_Headers_HttpContentCodingWithQualityHeaderValue, &http_content_coding_q_value_factory },
        { RuntimeClass_Windows_Web_Http_Headers_HttpContentDispositionHeaderValue, &http_content_disposition_value_factory },
        { RuntimeClass_Windows_Web_Http_Headers_HttpContentHeaderCollection, &http_content_header_collection_factory },
        { RuntimeClass_Windows_Web_Http_Headers_HttpContentRangeHeaderValue, &http_content_range_value_factory },
        { RuntimeClass_Windows_Web_Http_Headers_HttpCookiePairHeaderValue, &http_cookie_pair_value_factory },
        { RuntimeClass_Windows_Web_Http_Headers_HttpCredentialsHeaderValue, &http_credentials_value_factory },
        { RuntimeClass_Windows_Web_Http_Headers_HttpDateOrDeltaHeaderValue, &http_date_or_delta_value_factory },
        { RuntimeClass_Windows_Web_Http_Headers_HttpExpectationHeaderValue, &http_expectation_value_factory },
        { RuntimeClass_Windows_Web_Http_Headers_HttpLanguageRangeWithQualityHeaderValue, &http_lang_range_q_value_factory },
        { RuntimeClass_Windows_Web_Http_Headers_HttpMediaTypeHeaderValue, &http_media_type_value_factory },
        { RuntimeClass_Windows_Web_Http_Headers_HttpMediaTypeWithQualityHeaderValue, &http_media_type_q_value_factory },
        { RuntimeClass_Windows_Web_Http_Headers_HttpNameValueHeaderValue, &http_name_value_value_factory },
        { RuntimeClass_Windows_Web_Http_Headers_HttpProductHeaderValue, &http_product_value_factory },
        { RuntimeClass_Windows_Web_Http_Headers_HttpProductInfoHeaderValue, &http_product_info_value_factory },
        { RuntimeClass_Windows_Web_Http_Headers_HttpTransferCodingHeaderValue, &http_transfer_coding_value_factory },
    };
    const WCHAR *buffer;
    unsigned int i;

    TRACE( "class %s, factory %p.\n", debugstr_hstring( classid ), factory );

    if (!factory) return E_POINTER;
    *factory = NULL;
    if (!classid) return E_INVALIDARG;

    buffer = WindowsGetStringRawBuffer( classid, NULL );
    for (i = 0; i < ARRAY_SIZE(classes); i++)
    {
        if (!wcscmp( buffer, classes[i].name ))
            return IActivationFactory_QueryInterface( *classes[i].factory, &IID_IActivationFactory, (void **)factory );
    }

    FIXME( "class %s not implemented.\n", debugstr_hstring( classid ) );
    return CLASS_E_CLASSNOTAVAILABLE;
}

/* ---- Static factory helpers ---- */

static inline struct static_factory *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct static_factory, IActivationFactory_iface );
}

static struct static_factory *factory_from_iface( void *iface )
{
    struct static_iface *statics = iface;

    if (statics->lpVtbl == &static_factory_vtbl)
        return impl_from_IActivationFactory( iface );
    return statics->factory;
}

HRESULT WINAPI static_factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct static_factory *impl = factory_from_iface( iface );
    UINT32 i;

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IActivationFactory ))
        *out = &impl->IActivationFactory_iface;
    else
    {
        for (i = 0; i < impl->count; i++)
        {
            if (IsEqualGUID( iid, impl->statics[i].iid ))
            {
                *out = &impl->statics[i].iface;
                break;
            }
        }
    }
    if (!*out)
    {
        FIXME( "%s: %s not implemented.\n", debugstr_w( impl->class_name ), debugstr_guid( iid ) );
        return E_NOINTERFACE;
    }
    IUnknown_AddRef( (IUnknown *)*out );
    return S_OK;
}

ULONG WINAPI static_factory_AddRef( IActivationFactory *iface )
{
    return InterlockedIncrement( &factory_from_iface( iface )->ref );
}

ULONG WINAPI static_factory_Release( IActivationFactory *iface )
{
    return InterlockedDecrement( &factory_from_iface( iface )->ref );
}

HRESULT WINAPI static_factory_GetIids( IActivationFactory *iface, ULONG *count, IID **iids )
{
    struct static_factory *impl = factory_from_iface( iface );
    IID *list;
    UINT32 i, n;

    if (!count || !iids) return E_POINTER;
    n = impl->count ? impl->count : 1;
    if (!(list = CoTaskMemAlloc( n * sizeof(*list) ))) return E_OUTOFMEMORY;
    for (i = 0; i < impl->count; i++) list[i] = *impl->statics[i].iid;
    if (!impl->count) list[0] = IID_IActivationFactory;
    *count = n;
    *iids = list;
    return S_OK;
}

HRESULT WINAPI static_factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *name )
{
    struct static_factory *impl = factory_from_iface( iface );

    if (!name) return E_POINTER;
    return WindowsCreateString( impl->class_name, wcslen( impl->class_name ), name );
}

HRESULT WINAPI static_factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *level )
{
    if (!level) return E_POINTER;
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI static_factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    struct static_factory *impl = impl_from_IActivationFactory( iface );

    TRACE( "iface %p, instance %p.\n", iface, instance );
    if (!instance) return E_POINTER;
    *instance = NULL;
    return impl->activate ? impl->activate( instance ) : E_NOTIMPL;
}

const struct IActivationFactoryVtbl static_factory_vtbl =
{
    static_factory_QueryInterface,
    static_factory_AddRef,
    static_factory_Release,
    static_factory_GetIids,
    static_factory_GetRuntimeClassName,
    static_factory_GetTrustLevel,
    static_factory_ActivateInstance,
};

/* ---- Shared helpers ---- */

static HRESULT get_property_value_statics( IPropertyValueStatics **out )
{
    HSTRING name;
    HRESULT hr;

    if (FAILED(hr = create_hstring_literal( RuntimeClass_Windows_Foundation_PropertyValue, &name )))
        return hr;
    hr = RoGetActivationFactory( name, &IID_IPropertyValueStatics, (void **)out );
    WindowsDeleteString( name );
    return hr;
}

#define DEFINE_BOXER( fn_name, type, ref_iface, method )                   \
HRESULT fn_name( type value, ref_iface **out )                             \
{                                                                          \
    IPropertyValueStatics *statics;                                        \
    IInspectable *boxed = NULL;                                            \
    HRESULT hr;                                                            \
                                                                           \
    *out = NULL;                                                           \
    if (FAILED(hr = get_property_value_statics( &statics ))) return hr;    \
    hr = IPropertyValueStatics_##method( statics, value, &boxed );         \
    IPropertyValueStatics_Release( statics );                              \
    if (SUCCEEDED(hr))                                                     \
    {                                                                      \
        hr = IInspectable_QueryInterface( boxed, &IID_##ref_iface, (void **)out ); \
        IInspectable_Release( boxed );                                     \
    }                                                                      \
    return hr;                                                             \
}

DEFINE_BOXER( box_uint32, UINT32, IReference_UINT32, CreateUInt32 )
DEFINE_BOXER( box_uint64, UINT64, IReference_UINT64, CreateUInt64 )
DEFINE_BOXER( box_double, DOUBLE, IReference_DOUBLE, CreateDouble )
DEFINE_BOXER( box_datetime, DateTime, IReference_DateTime, CreateDateTime )
DEFINE_BOXER( box_timespan, TimeSpan, IReference_TimeSpan, CreateTimeSpan )

HRESULT create_buffer_from_bytes( const BYTE *data, UINT32 len, IBuffer **out )
{
    IBufferFactory *factory;
    IBufferByteAccess *access;
    IBuffer *buffer = NULL;
    HSTRING name;
    BYTE *ptr;
    HRESULT hr;

    *out = NULL;
    if (FAILED(hr = create_hstring_literal( RuntimeClass_Windows_Storage_Streams_Buffer, &name )))
        return hr;
    hr = RoGetActivationFactory( name, &IID_IBufferFactory, (void **)&factory );
    WindowsDeleteString( name );
    if (FAILED(hr)) return hr;

    hr = IBufferFactory_Create( factory, len, &buffer );
    IBufferFactory_Release( factory );
    if (FAILED(hr)) return hr;

    if (len)
    {
        if (FAILED(hr = IBuffer_QueryInterface( buffer, &IID_IBufferByteAccess, (void **)&access )))
        {
            IBuffer_Release( buffer );
            return hr;
        }
        hr = IBufferByteAccess_Buffer( access, &ptr );
        IBufferByteAccess_Release( access );
        if (FAILED(hr))
        {
            IBuffer_Release( buffer );
            return hr;
        }
        memcpy( ptr, data, len );
    }
    if (FAILED(hr = IBuffer_put_Length( buffer, len )))
    {
        IBuffer_Release( buffer );
        return hr;
    }
    *out = buffer;
    return S_OK;
}

HRESULT get_buffer_bytes( IBuffer *buffer, BYTE **data, UINT32 *len )
{
    IBufferByteAccess *access;
    HRESULT hr;

    *data = NULL;
    *len = 0;
    if (!buffer) return E_POINTER;
    if (FAILED(hr = IBuffer_get_Length( buffer, len ))) return hr;
    if (FAILED(hr = IBuffer_QueryInterface( buffer, &IID_IBufferByteAccess, (void **)&access )))
        return hr;
    hr = IBufferByteAccess_Buffer( access, data );
    IBufferByteAccess_Release( access );
    return hr;
}

HRESULT create_uri_from_string( const WCHAR *str, IUriRuntimeClass **out )
{
    IUriRuntimeClassFactory *factory;
    HSTRING class_name, uri_str;
    HRESULT hr;

    *out = NULL;
    if (!str) return E_INVALIDARG;
    if (FAILED(hr = create_hstring_literal( RuntimeClass_Windows_Foundation_Uri, &class_name )))
        return hr;
    hr = RoGetActivationFactory( class_name, &IID_IUriRuntimeClassFactory, (void **)&factory );
    WindowsDeleteString( class_name );
    if (FAILED(hr)) return hr;

    if (SUCCEEDED(hr = WindowsCreateString( str, wcslen( str ), &uri_str )))
    {
        hr = IUriRuntimeClassFactory_CreateUri( factory, uri_str, out );
        WindowsDeleteString( uri_str );
    }
    IUriRuntimeClassFactory_Release( factory );
    return hr;
}

HRESULT create_hostname_from_string( const WCHAR *str, IHostName **out )
{
    IHostNameFactory *factory;
    HSTRING class_name, hstr;
    HRESULT hr;

    *out = NULL;
    if (!str) return E_INVALIDARG;
    if (FAILED(hr = create_hstring_literal( RuntimeClass_Windows_Networking_HostName, &class_name )))
        return hr;
    hr = RoGetActivationFactory( class_name, &IID_IHostNameFactory, (void **)&factory );
    WindowsDeleteString( class_name );
    if (FAILED(hr)) return hr;

    if (SUCCEEDED(hr = WindowsCreateString( str, wcslen( str ), &hstr )))
    {
        hr = IHostNameFactory_CreateHostName( factory, hstr, out );
        WindowsDeleteString( hstr );
    }
    IHostNameFactory_Release( factory );
    return hr;
}

HRESULT create_language_from_string( const WCHAR *str, ILanguage **out )
{
    ILanguageFactory *factory;
    HSTRING class_name, hstr;
    HRESULT hr;

    *out = NULL;
    if (!str) return E_INVALIDARG;
    if (FAILED(hr = create_hstring_literal( RuntimeClass_Windows_Globalization_Language, &class_name )))
        return hr;
    hr = RoGetActivationFactory( class_name, &IID_ILanguageFactory, (void **)&factory );
    WindowsDeleteString( class_name );
    if (FAILED(hr)) return hr;

    if (SUCCEEDED(hr = WindowsCreateString( str, wcslen( str ), &hstr )))
    {
        hr = ILanguageFactory_CreateLanguage( factory, hstr, out );
        WindowsDeleteString( hstr );
    }
    ILanguageFactory_Release( factory );
    return hr;
}

WCHAR *wcsdup_len( const WCHAR *s, SIZE_T len )
{
    WCHAR *copy;

    if (!(copy = malloc( (len + 1) * sizeof(WCHAR) ))) return NULL;
    if (len) memcpy( copy, s, len * sizeof(WCHAR) );
    copy[len] = 0;
    return copy;
}

HRESULT wcsdup_hstring( HSTRING hstr, WCHAR **out )
{
    const WCHAR *raw;
    UINT32 len = 0;

    raw = WindowsGetStringRawBuffer( hstr, &len );
    if (!(*out = wcsdup_len( raw ? raw : L"", len ))) return E_OUTOFMEMORY;
    return S_OK;
}

char *wstr_to_utf8( const WCHAR *ws, UINT32 wlen, UINT32 *out_len )
{
    int needed;
    char *buf;

    *out_len = 0;
    if (!wlen)
    {
        buf = malloc( 1 );
        if (buf) buf[0] = 0;
        return buf;
    }
    if (wlen > (UINT32)INT_MAX) return NULL;
    needed = WideCharToMultiByte( CP_UTF8, 0, ws, (int)wlen, NULL, 0, NULL, NULL );
    if (needed <= 0) return NULL;
    if (!(buf = malloc( (SIZE_T)needed + 1 ))) return NULL;
    WideCharToMultiByte( CP_UTF8, 0, ws, (int)wlen, buf, needed, NULL, NULL );
    buf[needed] = 0;
    *out_len = (UINT32)needed;
    return buf;
}

WCHAR *utf8_to_wstr( const char *s, UINT32 len, UINT32 *out_wlen )
{
    int needed;
    WCHAR *buf;

    *out_wlen = 0;
    if (!len)
    {
        buf = malloc( sizeof(WCHAR) );
        if (buf) buf[0] = 0;
        return buf;
    }
    if (len > (UINT32)INT_MAX) return NULL;
    needed = MultiByteToWideChar( CP_UTF8, 0, s, (int)len, NULL, 0 );
    if (needed <= 0) return NULL;
    if (!(buf = malloc( ((SIZE_T)needed + 1) * sizeof(WCHAR) ))) return NULL;
    MultiByteToWideChar( CP_UTF8, 0, s, (int)len, buf, needed );
    buf[needed] = 0;
    *out_wlen = (UINT32)needed;
    return buf;
}

HRESULT http_hr_from_win32( DWORD err )
{
    if (!err) return S_OK;
    if (err == ERROR_WINHTTP_OPERATION_CANCELLED || err == ERROR_CANCELLED)
        return HRESULT_FROM_WIN32( ERROR_CANCELLED );
    return HRESULT_FROM_WIN32( err );
}

BOOL is_http_token_char( WCHAR c )
{
    if (c <= 0x20 || c >= 0x7f) return FALSE;
    switch (c)
    {
    case '(': case ')': case '<': case '>': case '@':
    case ',': case ';': case ':': case '\\': case '"':
    case '/': case '[': case ']': case '?': case '=':
    case '{': case '}':
        return FALSE;
    default:
        return TRUE;
    }
}

BOOL is_http_token( const WCHAR *s, UINT32 len )
{
    UINT32 i;

    if (!s || !len) return FALSE;
    for (i = 0; i < len; i++)
        if (!is_http_token_char( s[i] )) return FALSE;
    return TRUE;
}

BOOL is_valid_header_value( const WCHAR *s, UINT32 len )
{
    UINT32 i;

    if (!s) return !len;
    for (i = 0; i < len; i++)
    {
        WCHAR c = s[i];
        if ((c < 0x20 && c != '\t') || c == 0x7f) return FALSE;
    }
    return TRUE;
}

BOOL http_bytes_reserve( BYTE **buf, UINT32 *cap, UINT32 cur, UINT32 add )
{
    UINT32 needed, ncap;
    BYTE *tmp;

    if (add > UINT32_MAX - cur) return FALSE;
    needed = cur + add;
    if (needed <= *cap) return TRUE;
    ncap = *cap ? *cap : 4096;
    while (ncap < needed)
    {
        if (ncap > UINT32_MAX / 2) { ncap = needed; break; }
        ncap *= 2;
    }
    if (!(tmp = realloc( *buf, ncap ))) return FALSE;
    *buf = tmp;
    *cap = ncap;
    return TRUE;
}

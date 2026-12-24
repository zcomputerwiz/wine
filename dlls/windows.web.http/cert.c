/*
 * WinRT Windows.Security.Cryptography.Certificates.Certificate wrapper over CERT_CONTEXT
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

#include "private.h"
#include "wincrypt.h"
#include "bcrypt.h"

WINE_DEFAULT_DEBUG_CHANNEL(http);

struct winrt_cert
{
    ICertificate ICertificate_iface;
    ICertificate2 ICertificate2_iface;
    LONG ref;
    CRITICAL_SECTION cs;
    const CERT_CONTEXT *ctx;
    BOOL has_friendly_name;
    HSTRING friendly_name;
};

static inline struct winrt_cert *cert_from_ICertificate( ICertificate *iface )
{
    return CONTAINING_RECORD( iface, struct winrt_cert, ICertificate_iface );
}

static HRESULT WINAPI cert_QueryInterface( ICertificate *iface, REFIID iid, void **out )
{
    struct winrt_cert *impl = cert_from_ICertificate( iface );

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_ICertificate ))
        *out = &impl->ICertificate_iface;
    else if (IsEqualGUID( iid, &IID_ICertificate2 ))
        *out = &impl->ICertificate2_iface;
    else if (IsEqualGUID( iid, &IID_ICertificate3 ))
    {
        FIXME( "ICertificate3 not implemented.\n" );
        return E_NOINTERFACE;
    }
    else
        return E_NOINTERFACE;

    IInspectable_AddRef( (IInspectable *)*out );
    return S_OK;
}

static ULONG WINAPI cert_AddRef( ICertificate *iface )
{
    return InterlockedIncrement( &cert_from_ICertificate( iface )->ref );
}

static ULONG WINAPI cert_Release( ICertificate *iface )
{
    struct winrt_cert *impl = cert_from_ICertificate( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        WindowsDeleteString( impl->friendly_name );
        if (impl->ctx) CertFreeCertificateContext( impl->ctx );
        DeleteCriticalSection( &impl->cs );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI cert_GetIids( ICertificate *iface, ULONG *count, IID **iids )
{
    IID *list;

    if (!count || !iids) return E_POINTER;
    if (!(list = CoTaskMemAlloc( 2 * sizeof(*list) ))) return E_OUTOFMEMORY;
    list[0] = IID_ICertificate;
    list[1] = IID_ICertificate2;
    *count = 2;
    *iids = list;
    return S_OK;
}

static HRESULT WINAPI cert_GetRuntimeClassName( ICertificate *iface, HSTRING *name )
{
    if (!name) return E_POINTER;
    return create_hstring_literal( RuntimeClass_Windows_Security_Cryptography_Certificates_Certificate, name );
}

static HRESULT WINAPI cert_GetTrustLevel( ICertificate *iface, TrustLevel *level )
{
    if (!level) return E_POINTER;
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI cert_BuildChainAsync( ICertificate *iface,
        IIterable_Certificate *certificates, IInspectable **value )
{
    FIXME( "ICertificate.BuildChainAsync not implemented.\n" );
    if (value) *value = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI cert_BuildChainWithParametersAsync( ICertificate *iface,
        IIterable_Certificate *certificates, IInspectable *parameters, IInspectable **value )
{
    FIXME( "ICertificate.BuildChainWithParametersAsync not implemented.\n" );
    if (value) *value = NULL;
    return E_NOTIMPL;
}

/* Measured on Windows 11 (26300): SerialNumber bytes are in CERT_INFO.SerialNumber
 * order (least significant byte first), e.g. cert made with 01 02 03 04 05 gives
 * 05 04 03 02 01. Returned buffer is CoTaskMemAlloc'ed. */
static HRESULT WINAPI cert_get_SerialNumber( ICertificate *iface, UINT32 *value_size, BYTE **value )
{
    struct winrt_cert *impl = cert_from_ICertificate( iface );
    DWORD cb;
    BYTE *buf;

    if (!value_size || !value) return E_POINTER;
    *value_size = 0;
    *value = NULL;
    if (!impl->ctx || !impl->ctx->pCertInfo) return E_UNEXPECTED;

    cb = impl->ctx->pCertInfo->SerialNumber.cbData;
    if (cb)
    {
        if (!(buf = CoTaskMemAlloc( cb ))) return E_OUTOFMEMORY;
        memcpy( buf, impl->ctx->pCertInfo->SerialNumber.pbData, cb );
        *value = buf;
        *value_size = cb;
    }
    return S_OK;
}

static HRESULT hash_cert_cng( const CERT_CONTEXT *ctx, LPCWSTR alg_name, UINT32 *value_size, BYTE **value )
{
    DWORD size = 0;
    BYTE *buf;

    if (!CryptHashCertificate2( alg_name, 0, NULL, ctx->pbCertEncoded, ctx->cbCertEncoded, NULL, &size ) || !size)
        return HRESULT_FROM_WIN32( GetLastError() );
    if (!(buf = CoTaskMemAlloc( size )))
        return E_OUTOFMEMORY;
    if (!CryptHashCertificate2( alg_name, 0, NULL, ctx->pbCertEncoded, ctx->cbCertEncoded, buf, &size ))
    {
        HRESULT hr = HRESULT_FROM_WIN32( GetLastError() );
        CoTaskMemFree( buf );
        return hr;
    }
    *value = buf;
    *value_size = size;
    return S_OK;
}

/* Measured on Windows 11 (26300): GetHashValue() returns the SHA-1 hash of the
 * encoded certificate in a CoTaskMemAlloc'ed buffer. */
static HRESULT WINAPI cert_GetHashValue( ICertificate *iface, UINT32 *value_size, BYTE **value )
{
    struct winrt_cert *impl = cert_from_ICertificate( iface );

    if (!value_size || !value) return E_POINTER;
    *value_size = 0;
    *value = NULL;
    if (!impl->ctx) return E_UNEXPECTED;

    return hash_cert_cng( impl->ctx, BCRYPT_SHA1_ALGORITHM, value_size, value );
}

/* Measured on Windows 11 (26300): accepts "SHA256" and "sha256" and rejects
 * "SHA1", "SHA384", "SHA512", "MD5", "SHA-256", and "" with 0x80090029
 * (NTE_NOT_SUPPORTED). Returned buffer is CoTaskMemAlloc'ed. */
static HRESULT WINAPI cert_GetHashValueWithAlgorithm( ICertificate *iface, HSTRING hash_algorithm_name,
        UINT32 *value_size, BYTE **value )
{
    struct winrt_cert *impl = cert_from_ICertificate( iface );
    const WCHAR *alg;

    if (!value_size || !value) return E_POINTER;
    *value_size = 0;
    *value = NULL;
    if (!impl->ctx) return E_UNEXPECTED;

    alg = WindowsGetStringRawBuffer( hash_algorithm_name, NULL );
    if (!alg || wcsicmp( alg, L"SHA256" ))
        return NTE_NOT_SUPPORTED;

    return hash_cert_cng( impl->ctx, BCRYPT_SHA256_ALGORITHM, value_size, value );
}

static HRESULT WINAPI cert_GetCertificateBlob( ICertificate *iface, IBuffer **value )
{
    struct winrt_cert *impl = cert_from_ICertificate( iface );

    if (!value) return E_POINTER;
    *value = NULL;
    if (!impl->ctx) return E_UNEXPECTED;
    return create_buffer_from_bytes( impl->ctx->pbCertEncoded, impl->ctx->cbCertEncoded, value );
}

/* Measured on Windows 11 (26300): Subject and Issuer return the simple display
 * name as CertGetNameStringW(CERT_NAME_SIMPLE_DISPLAY_TYPE), e.g.
 * "CN=probe.example,OU=Unit,O=Org,C=DE" -> "probe.example",
 * "O=Only Org,C=DE" -> "Only Org". */
static HRESULT get_cert_simple_name( const CERT_CONTEXT *ctx, DWORD flags, HSTRING *value )
{
    DWORD len;
    WCHAR *buf;
    HRESULT hr;

    *value = NULL;
    len = CertGetNameStringW( ctx, CERT_NAME_SIMPLE_DISPLAY_TYPE, flags, NULL, NULL, 0 );
    if (len <= 1) return WindowsCreateString( L"", 0, value );
    if (!(buf = malloc( len * sizeof(WCHAR) ))) return E_OUTOFMEMORY;
    len = CertGetNameStringW( ctx, CERT_NAME_SIMPLE_DISPLAY_TYPE, flags, NULL, buf, len );
    hr = WindowsCreateString( buf, len > 1 ? len - 1 : 0, value );
    free( buf );
    return hr;
}

static HRESULT WINAPI cert_get_Subject( ICertificate *iface, HSTRING *value )
{
    struct winrt_cert *impl = cert_from_ICertificate( iface );
    if (!value) return E_POINTER;
    if (!impl->ctx) { *value = NULL; return E_UNEXPECTED; }
    return get_cert_simple_name( impl->ctx, 0, value );
}

static HRESULT WINAPI cert_get_Issuer( ICertificate *iface, HSTRING *value )
{
    struct winrt_cert *impl = cert_from_ICertificate( iface );
    if (!value) return E_POINTER;
    if (!impl->ctx) { *value = NULL; return E_UNEXPECTED; }
    return get_cert_simple_name( impl->ctx, CERT_NAME_ISSUER_FLAG, value );
}

static HRESULT WINAPI cert_get_HasPrivateKey( ICertificate *iface, boolean *value )
{
    if (!value) return E_POINTER;
    *value = FALSE;
    return S_OK;
}

static HRESULT WINAPI cert_get_IsStronglyProtected( ICertificate *iface, boolean *value )
{
    FIXME( "ICertificate.get_IsStronglyProtected not implemented.\n" );
    if (value) *value = FALSE;
    return E_NOTIMPL;
}

/* Measured on Windows 11 (26300): ValidFrom and ValidTo are the certificate's
 * validity times in UTC (FILETIME 100-ns intervals since 1601-01-01). */
static HRESULT WINAPI cert_get_ValidFrom( ICertificate *iface, DateTime *value )
{
    struct winrt_cert *impl = cert_from_ICertificate( iface );
    FILETIME ft;

    if (!value) return E_POINTER;
    value->UniversalTime = 0;
    if (!impl->ctx || !impl->ctx->pCertInfo) return E_UNEXPECTED;
    ft = impl->ctx->pCertInfo->NotBefore;
    value->UniversalTime = ((INT64)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    return S_OK;
}

static HRESULT WINAPI cert_get_ValidTo( ICertificate *iface, DateTime *value )
{
    struct winrt_cert *impl = cert_from_ICertificate( iface );
    FILETIME ft;

    if (!value) return E_POINTER;
    value->UniversalTime = 0;
    if (!impl->ctx || !impl->ctx->pCertInfo) return E_UNEXPECTED;
    ft = impl->ctx->pCertInfo->NotAfter;
    value->UniversalTime = ((INT64)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    return S_OK;
}

static HRESULT WINAPI cert_get_EnhancedKeyUsages( ICertificate *iface, IVectorView_HSTRING **value )
{
    FIXME( "ICertificate.get_EnhancedKeyUsages not implemented.\n" );
    if (value) *value = NULL;
    return E_NOTIMPL;
}

/* Measured on Windows 11 (26300): FriendlyName is "" at first. Stored in this
 * object rather than as a CERT_CONTEXT property because
 * CertDuplicateCertificateContext shares the underlying context property store. */
static HRESULT WINAPI cert_put_FriendlyName( ICertificate *iface, HSTRING value )
{
    struct winrt_cert *impl = cert_from_ICertificate( iface );
    HSTRING copy = NULL, old;
    HRESULT hr;

    if (value && FAILED(hr = WindowsDuplicateString( value, &copy )))
        return hr;
    EnterCriticalSection( &impl->cs );
    old = impl->friendly_name;
    impl->friendly_name = copy;
    impl->has_friendly_name = TRUE;
    LeaveCriticalSection( &impl->cs );
    WindowsDeleteString( old );
    return S_OK;
}

static HRESULT WINAPI cert_get_FriendlyName( ICertificate *iface, HSTRING *value )
{
    struct winrt_cert *impl = cert_from_ICertificate( iface );
    DWORD size = 0;
    WCHAR *buf;
    UINT32 wlen;
    HRESULT hr;

    if (!value) return E_POINTER;
    *value = NULL;
    EnterCriticalSection( &impl->cs );
    if (impl->has_friendly_name)
    {
        hr = impl->friendly_name
            ? WindowsDuplicateString( impl->friendly_name, value )
            : WindowsCreateString( L"", 0, value );
        LeaveCriticalSection( &impl->cs );
        return hr;
    }
    LeaveCriticalSection( &impl->cs );

    if (!impl->ctx) return E_UNEXPECTED;
    if (!CertGetCertificateContextProperty( impl->ctx, CERT_FRIENDLY_NAME_PROP_ID, NULL, &size ) || !size)
        return WindowsCreateString( L"", 0, value );
    if (!(buf = malloc( size + sizeof(WCHAR) ))) return E_OUTOFMEMORY;
    if (!CertGetCertificateContextProperty( impl->ctx, CERT_FRIENDLY_NAME_PROP_ID, buf, &size ))
    {
        free( buf );
        return WindowsCreateString( L"", 0, value );
    }
    wlen = size / sizeof(WCHAR);
    if (wlen && !buf[wlen - 1]) wlen--;
    hr = WindowsCreateString( buf, wlen, value );
    free( buf );
    return hr;
}

static const ICertificateVtbl cert_vtbl =
{
    cert_QueryInterface,
    cert_AddRef,
    cert_Release,
    cert_GetIids,
    cert_GetRuntimeClassName,
    cert_GetTrustLevel,
    cert_BuildChainAsync,
    cert_BuildChainWithParametersAsync,
    cert_get_SerialNumber,
    cert_GetHashValue,
    cert_GetHashValueWithAlgorithm,
    cert_GetCertificateBlob,
    cert_get_Subject,
    cert_get_Issuer,
    cert_get_HasPrivateKey,
    cert_get_IsStronglyProtected,
    cert_get_ValidFrom,
    cert_get_ValidTo,
    cert_get_EnhancedKeyUsages,
    cert_put_FriendlyName,
    cert_get_FriendlyName,
};

/* ---- ICertificate2 ---- */

DEFINE_IINSPECTABLE( cert2, ICertificate2, struct winrt_cert, ICertificate_iface )

static HRESULT WINAPI cert2_get_IsSecurityDeviceBound( ICertificate2 *iface, boolean *value )
{
    FIXME( "ICertificate2.get_IsSecurityDeviceBound not implemented.\n" );
    if (value) *value = FALSE;
    return E_NOTIMPL;
}

static HRESULT WINAPI cert2_get_KeyUsages( ICertificate2 *iface, IInspectable **value )
{
    FIXME( "ICertificate2.get_KeyUsages not implemented.\n" );
    if (value) *value = NULL;
    return E_NOTIMPL;
}

/* Measured on Windows 11 (26300) for an RSA cert signed with SHA-256:
 * KeyAlgorithmName="RSA", SignatureAlgorithmName="sha256RSA",
 * SignatureHashAlgorithmName="SHA256". */
static HRESULT WINAPI cert2_get_KeyAlgorithmName( ICertificate2 *iface, HSTRING *value )
{
    struct winrt_cert *impl = impl_from_ICertificate2( iface );
    const char *oid;

    if (!value) return E_POINTER;
    *value = NULL;
    if (!impl->ctx || !impl->ctx->pCertInfo) return E_UNEXPECTED;
    oid = impl->ctx->pCertInfo->SubjectPublicKeyInfo.Algorithm.pszObjId;
    if (oid && !strcmp( oid, szOID_RSA_RSA ))
        return create_hstring_literal( L"RSA", value );
    if (oid && !strcmp( oid, szOID_ECC_PUBLIC_KEY ))
        return create_hstring_literal( L"ECC", value );
    FIXME( "ICertificate2.get_KeyAlgorithmName: unmapped OID %s.\n", debugstr_a( oid ) );
    return E_NOTIMPL;
}

static HRESULT WINAPI cert2_get_SignatureAlgorithmName( ICertificate2 *iface, HSTRING *value )
{
    struct winrt_cert *impl = impl_from_ICertificate2( iface );
    const char *oid;

    if (!value) return E_POINTER;
    *value = NULL;
    if (!impl->ctx || !impl->ctx->pCertInfo) return E_UNEXPECTED;
    oid = impl->ctx->pCertInfo->SignatureAlgorithm.pszObjId;
    if (oid)
    {
        if (!strcmp( oid, szOID_RSA_SHA256RSA )) return create_hstring_literal( L"sha256RSA", value );
        if (!strcmp( oid, szOID_RSA_SHA384RSA )) return create_hstring_literal( L"sha384RSA", value );
        if (!strcmp( oid, szOID_RSA_SHA512RSA )) return create_hstring_literal( L"sha512RSA", value );
        if (!strcmp( oid, szOID_RSA_SHA1RSA ))   return create_hstring_literal( L"sha1RSA", value );
        if (!strcmp( oid, szOID_RSA_MD5RSA ))    return create_hstring_literal( L"md5RSA", value );
        if (!strcmp( oid, szOID_ECDSA_SHA256 ))  return create_hstring_literal( L"sha256ECDSA", value );
        if (!strcmp( oid, szOID_ECDSA_SHA384 ))  return create_hstring_literal( L"sha384ECDSA", value );
        if (!strcmp( oid, szOID_ECDSA_SHA512 ))  return create_hstring_literal( L"sha512ECDSA", value );
    }
    /* Note: RSA-PSS (RSASSA-PSS) is not mapped because PKCS_RSA_SSA_PSS_PARAMETERS
     * / CRYPT_RSA_SSA_PSS_PARAMETERS is not present in Wine's wincrypt.h/crypt32. */
    FIXME( "ICertificate2.get_SignatureAlgorithmName: unmapped OID %s.\n", debugstr_a( oid ) );
    return E_NOTIMPL;
}

static HRESULT WINAPI cert2_get_SignatureHashAlgorithmName( ICertificate2 *iface, HSTRING *value )
{
    struct winrt_cert *impl = impl_from_ICertificate2( iface );
    const char *oid;

    if (!value) return E_POINTER;
    *value = NULL;
    if (!impl->ctx || !impl->ctx->pCertInfo) return E_UNEXPECTED;
    oid = impl->ctx->pCertInfo->SignatureAlgorithm.pszObjId;
    if (oid)
    {
        if (!strcmp( oid, szOID_RSA_SHA256RSA ) || !strcmp( oid, szOID_ECDSA_SHA256 ))
            return create_hstring_literal( L"SHA256", value );
        if (!strcmp( oid, szOID_RSA_SHA384RSA ) || !strcmp( oid, szOID_ECDSA_SHA384 ))
            return create_hstring_literal( L"SHA384", value );
        if (!strcmp( oid, szOID_RSA_SHA512RSA ) || !strcmp( oid, szOID_ECDSA_SHA512 ))
            return create_hstring_literal( L"SHA512", value );
        if (!strcmp( oid, szOID_RSA_SHA1RSA ))
            return create_hstring_literal( L"SHA1", value );
        if (!strcmp( oid, szOID_RSA_MD5RSA ))
            return create_hstring_literal( L"MD5", value );
    }
    /* Note: RSA-PSS (RSASSA-PSS) is not mapped because PKCS_RSA_SSA_PSS_PARAMETERS
     * / CRYPT_RSA_SSA_PSS_PARAMETERS is not present in Wine's wincrypt.h/crypt32. */
    FIXME( "ICertificate2.get_SignatureHashAlgorithmName: unmapped OID %s.\n", debugstr_a( oid ) );
    return E_NOTIMPL;
}

static HRESULT WINAPI cert2_get_SubjectAlternativeName( ICertificate2 *iface, IInspectable **value )
{
    FIXME( "ICertificate2.get_SubjectAlternativeName not implemented.\n" );
    if (value) *value = NULL;
    return E_NOTIMPL;
}

static const ICertificate2Vtbl cert2_vtbl =
{
    cert2_QueryInterface,
    cert2_AddRef,
    cert2_Release,
    cert2_GetIids,
    cert2_GetRuntimeClassName,
    cert2_GetTrustLevel,
    cert2_get_IsSecurityDeviceBound,
    cert2_get_KeyUsages,
    cert2_get_KeyAlgorithmName,
    cert2_get_SignatureAlgorithmName,
    cert2_get_SignatureHashAlgorithmName,
    cert2_get_SubjectAlternativeName,
};

HRESULT winrt_cert_create( const CERT_CONTEXT *ctx, ICertificate **out )
{
    struct winrt_cert *impl;
    const CERT_CONTEXT *dup;

    *out = NULL;
    if (!ctx) return E_INVALIDARG;
    if (!(dup = CertDuplicateCertificateContext( ctx )))
        return HRESULT_FROM_WIN32( GetLastError() );
    if (!(impl = calloc( 1, sizeof(*impl) )))
    {
        CertFreeCertificateContext( dup );
        return E_OUTOFMEMORY;
    }
    impl->ICertificate_iface.lpVtbl = &cert_vtbl;
    impl->ICertificate2_iface.lpVtbl = &cert2_vtbl;
    impl->ref = 1;
    impl->ctx = dup;
    InitializeCriticalSectionEx( &impl->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    *out = &impl->ICertificate_iface;
    return S_OK;
}

/* CryptXML Tests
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

#include "windef.h"
#include "winbase.h"
#include "winnls.h"
#include "cryptxml.h"

#include "wine/test.h"

#define check_status( handle, expected_size, expected_error, expected_info, todo ) check_status_( __LINE__, handle, expected_size, expected_error, expected_info, todo )
static void check_status_( unsigned int line, HCRYPTXML handle, ULONG expected_size, DWORD expected_error, DWORD expected_info, BOOL todo )
{
    CRYPT_XML_STATUS status;
    HRESULT hr;

    status.cbSize = 0xdeadbeef;
    status.dwErrorStatus = 0xdeadbeef;
    status.dwInfoStatus = 0xdeadbeef;

    hr = CryptXmlGetStatus( handle, &status );
    ok_(__FILE__, line)( hr == S_OK, "got CryptXmlGetStatus hr %#lx\n", hr );
    ok_(__FILE__, line)( status.cbSize == expected_size, "got status.cbSize %lu\n", status.cbSize );
    todo_wine_if( todo ) ok_(__FILE__, line)( status.dwErrorStatus == expected_error, "got status.dwErrorStatus %ld\n", status.dwErrorStatus );
    ok_(__FILE__, line)( status.dwInfoStatus == expected_info, "got status.dwInfoStatus %ld\n", status.dwInfoStatus );
}

/* Synthetic signed documents: the signatures were made for these tests with a throwaway 1024-bit
 * RSA key (its public half is in KeyInfo) and the HMAC secret "secret". */
static const char doc_valid[] =
    "<Envelope xmlns=\"urn:envelope\"><Data Id=\"d1\">hello</Data><Data Id=\"d2\">world</Data><ds:Signature xml"
    "ns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><ds:CanonicalizationMethod Algorithm=\"http"
    "://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:CanonicalizationMethod><ds:SignatureMethod Algorit"
    "hm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-sha256\"></ds:SignatureMethod><ds:Reference URI=\"\"><ds"
    ":Transforms><ds:Transform Algorithm=\"http://www.w3.org/2000/09/xmldsig#enveloped-signature\"></ds:Tra"
    "nsform><ds:Transform Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Transform></ds"
    ":Transforms><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><"
    "ds:DigestValue>9mXS9GX5YW415Af/wr25qBHyLQUy5PoMOMUh9fO6WPU=</ds:DigestValue></ds:Reference></ds:Sign"
    "edInfo><ds:SignatureValue>LCPhM7ejDphjgE+kmMpm4m62HAMJhU/aWMjhKa0HJzE+tpGqjKYzcKaWkrm+7LnLtd3aeMmi9+"
    "MMUusL/Vfqy5WEI03gArAFVWtEyWaYjDjQSLK0ysNMzJgw41nnGIEXP4Un9glO4tT1MLQ8Muy1fN/F5GfRGCw9lyZe4NBFxPg=</"
    "ds:SignatureValue><ds:KeyInfo><ds:KeyValue><ds:RSAKeyValue><ds:Modulus>1Sc4xCE2IIE+v+P85HQv6NgkeFn2c"
    "cmw3vBK86kLuUDC6xoA80mUBQwzllkozlctEG8Ka80BPfMNrdnWr5FwHcYRbgzkCJJXngWIfWmsfXclgmC3YtHTebEQ+hhljlJF3"
    "cCrBz1PT+tN7LD8cHcIU2zrM4vElwBJrvpC8vEEdA0=</ds:Modulus><ds:Exponent>AQAB</ds:Exponent></ds:RSAKeyVa"
    "lue></ds:KeyValue></ds:KeyInfo></ds:Signature></Envelope>"
    ;

static const char doc_multi[] =
    "<Envelope xmlns=\"urn:envelope\"><Data Id=\"d1\">hello</Data><Data Id=\"d2\">world</Data><ds:Signature xml"
    "ns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><ds:CanonicalizationMethod Algorithm=\"http"
    "://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:CanonicalizationMethod><ds:SignatureMethod Algorit"
    "hm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-sha256\"></ds:SignatureMethod><ds:Reference URI=\"\"><ds"
    ":Transforms><ds:Transform Algorithm=\"http://www.w3.org/2000/09/xmldsig#enveloped-signature\"></ds:Tra"
    "nsform><ds:Transform Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Transform></ds"
    ":Transforms><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><"
    "ds:DigestValue>9mXS9GX5YW415Af/wr25qBHyLQUy5PoMOMUh9fO6WPU=</ds:DigestValue></ds:Reference><ds:Refer"
    "ence URI=\"#d1\"><ds:Transforms><ds:Transform Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-200103"
    "15\"></ds:Transform></ds:Transforms><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha2"
    "56\"></ds:DigestMethod><ds:DigestValue>qGPud76rDU4vpA5xlOKn0vjnu/a52tiTG3YgrDxWipM=</ds:DigestValue><"
    "/ds:Reference><ds:Reference URI=\"#d2\"><ds:DigestMethod Algorithm=\"http://www.w3.org/2000/09/xmldsig#"
    "sha1\"></ds:DigestMethod><ds:DigestValue>ktG9PAYES4vS2IDmGDh+atkUGxw=</ds:DigestValue></ds:Reference>"
    "</ds:SignedInfo><ds:SignatureValue>QYudr8P6a0aB3JAnwD2TvTGiCXetq77pRnGteN6zO4ix8FeF0u5kM7BWlvK1dzkHX"
    "lfW+H32UFR5LxbcMKnY1capsJOiZw6uPxIAirV6aMNRuRneISe6i3xjgJQy2uc/6OPAFBhxs147fbcsUy0EvNLWoxKH1sU7IS8s0"
    "U58kak=</ds:SignatureValue><ds:KeyInfo><ds:KeyValue><ds:RSAKeyValue><ds:Modulus>1Sc4xCE2IIE+v+P85HQv"
    "6NgkeFn2ccmw3vBK86kLuUDC6xoA80mUBQwzllkozlctEG8Ka80BPfMNrdnWr5FwHcYRbgzkCJJXngWIfWmsfXclgmC3YtHTebEQ"
    "+hhljlJF3cCrBz1PT+tN7LD8cHcIU2zrM4vElwBJrvpC8vEEdA0=</ds:Modulus><ds:Exponent>AQAB</ds:Exponent></ds"
    ":RSAKeyValue></ds:KeyValue></ds:KeyInfo></ds:Signature></Envelope>"
    ;

static const char doc_altered[] =
    "<Envelope xmlns=\"urn:envelope\"><Data Id=\"d1\">HELLO</Data><Data Id=\"d2\">world</Data><ds:Signature xml"
    "ns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><ds:CanonicalizationMethod Algorithm=\"http"
    "://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:CanonicalizationMethod><ds:SignatureMethod Algorit"
    "hm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-sha256\"></ds:SignatureMethod><ds:Reference URI=\"\"><ds"
    ":Transforms><ds:Transform Algorithm=\"http://www.w3.org/2000/09/xmldsig#enveloped-signature\"></ds:Tra"
    "nsform><ds:Transform Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Transform></ds"
    ":Transforms><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><"
    "ds:DigestValue>9mXS9GX5YW415Af/wr25qBHyLQUy5PoMOMUh9fO6WPU=</ds:DigestValue></ds:Reference><ds:Refer"
    "ence URI=\"#d1\"><ds:Transforms><ds:Transform Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-200103"
    "15\"></ds:Transform></ds:Transforms><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha2"
    "56\"></ds:DigestMethod><ds:DigestValue>qGPud76rDU4vpA5xlOKn0vjnu/a52tiTG3YgrDxWipM=</ds:DigestValue><"
    "/ds:Reference></ds:SignedInfo><ds:SignatureValue>KIArtWkzGYY9tdTtVxyX9NxQzNcmvNKwEFGNA1s5M8h+KLWqGW0"
    "P6ds8i4LmKONCQ50fe6imcJY9Ibh/nhjz+Q1DEhEar8m/d6GB8YzqeMtFuRicEaZ6XCDQSqkm/BYZB5z9voroZEA2QlrfseBfM1k"
    "QGX4xHLgRzORMQz9djUo=</ds:SignatureValue><ds:KeyInfo><ds:KeyValue><ds:RSAKeyValue><ds:Modulus>1Sc4xC"
    "E2IIE+v+P85HQv6NgkeFn2ccmw3vBK86kLuUDC6xoA80mUBQwzllkozlctEG8Ka80BPfMNrdnWr5FwHcYRbgzkCJJXngWIfWmsfX"
    "clgmC3YtHTebEQ+hhljlJF3cCrBz1PT+tN7LD8cHcIU2zrM4vElwBJrvpC8vEEdA0=</ds:Modulus><ds:Exponent>AQAB</ds"
    ":Exponent></ds:RSAKeyValue></ds:KeyValue></ds:KeyInfo></ds:Signature></Envelope>"
    ;

static const char doc_badsig[] =
    "<Envelope xmlns=\"urn:envelope\"><Data Id=\"d1\">hello</Data><Data Id=\"d2\">world</Data><ds:Signature xml"
    "ns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><ds:CanonicalizationMethod Algorithm=\"http"
    "://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:CanonicalizationMethod><ds:SignatureMethod Algorit"
    "hm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-sha256\"></ds:SignatureMethod><ds:Reference URI=\"\"><ds"
    ":Transforms><ds:Transform Algorithm=\"http://www.w3.org/2000/09/xmldsig#enveloped-signature\"></ds:Tra"
    "nsform><ds:Transform Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Transform></ds"
    ":Transforms><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><"
    "ds:DigestValue>9mXS9GX5YW415Af/wr25qBHyLQUy5PoMOMUh9fO6WPU=</ds:DigestValue></ds:Reference></ds:Sign"
    "edInfo><ds:SignatureValue>0yPhM7ejDphjgE+kmMpm4m62HAMJhU/aWMjhKa0HJzE+tpGqjKYzcKaWkrm+7LnLtd3aeMmi9+"
    "MMUusL/Vfqy5WEI03gArAFVWtEyWaYjDjQSLK0ysNMzJgw41nnGIEXP4Un9glO4tT1MLQ8Muy1fN/F5GfRGCw9lyZe4NBFxPg=</"
    "ds:SignatureValue><ds:KeyInfo><ds:KeyValue><ds:RSAKeyValue><ds:Modulus>1Sc4xCE2IIE+v+P85HQv6NgkeFn2c"
    "cmw3vBK86kLuUDC6xoA80mUBQwzllkozlctEG8Ka80BPfMNrdnWr5FwHcYRbgzkCJJXngWIfWmsfXclgmC3YtHTebEQ+hhljlJF3"
    "cCrBz1PT+tN7LD8cHcIU2zrM4vElwBJrvpC8vEEdA0=</ds:Modulus><ds:Exponent>AQAB</ds:Exponent></ds:RSAKeyVa"
    "lue></ds:KeyValue></ds:KeyInfo></ds:Signature></Envelope>"
    ;

static const char doc_unresolved[] =
    "<Envelope xmlns=\"urn:envelope\"><Data Id=\"d1\">hello</Data><Data Id=\"d2\">world</Data><ds:Signature xml"
    "ns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><ds:CanonicalizationMethod Algorithm=\"http"
    "://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:CanonicalizationMethod><ds:SignatureMethod Algorit"
    "hm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-sha256\"></ds:SignatureMethod><ds:Reference URI=\"\"><ds"
    ":Transforms><ds:Transform Algorithm=\"http://www.w3.org/2000/09/xmldsig#enveloped-signature\"></ds:Tra"
    "nsform><ds:Transform Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Transform></ds"
    ":Transforms><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><"
    "ds:DigestValue>9mXS9GX5YW415Af/wr25qBHyLQUy5PoMOMUh9fO6WPU=</ds:DigestValue></ds:Reference><ds:Refer"
    "ence URI=\"#missing\"><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:Digest"
    "Method><ds:DigestValue>taL70vbixNtjwdz9JORTpiORHcNf0byOVggYHFMS2vQ=</ds:DigestValue></ds:Reference><"
    "/ds:SignedInfo><ds:SignatureValue>iz0EXUvId3p9oP1/m+M7kxvSWiPJe2WmhLWWztoikzy9yiKxtAwLCKYE6BVVN+TzXV"
    "/1hJnNK9+ki8nDCM63De/XdozI8NAX+NOIcXsYWmzFLxDhI0jwYLG+/M+qn/A+6w/oJY1igLh7glT/FyPKoGhJD0NhooJFpjNPyD"
    "AmNuY=</ds:SignatureValue><ds:KeyInfo><ds:KeyValue><ds:RSAKeyValue><ds:Modulus>1Sc4xCE2IIE+v+P85HQv6"
    "NgkeFn2ccmw3vBK86kLuUDC6xoA80mUBQwzllkozlctEG8Ka80BPfMNrdnWr5FwHcYRbgzkCJJXngWIfWmsfXclgmC3YtHTebEQ+"
    "hhljlJF3cCrBz1PT+tN7LD8cHcIU2zrM4vElwBJrvpC8vEEdA0=</ds:Modulus><ds:Exponent>AQAB</ds:Exponent></ds:"
    "RSAKeyValue></ds:KeyValue></ds:KeyInfo></ds:Signature></Envelope>"
    ;

static const char doc_unsup_transform[] =
    "<Envelope xmlns=\"urn:envelope\"><Data Id=\"d1\">hello</Data><Data Id=\"d2\">world</Data><ds:Signature xml"
    "ns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><ds:CanonicalizationMethod Algorithm=\"http"
    "://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:CanonicalizationMethod><ds:SignatureMethod Algorit"
    "hm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-sha256\"></ds:SignatureMethod><ds:Reference URI=\"#d1\">"
    "<ds:Transforms><ds:Transform Algorithm=\"urn:example:unsupported-transform\"></ds:Transform></ds:Trans"
    "forms><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:Dig"
    "estValue>qGPud76rDU4vpA5xlOKn0vjnu/a52tiTG3YgrDxWipM=</ds:DigestValue></ds:Reference></ds:SignedInfo"
    "><ds:SignatureValue>feLg/1GHv2D+QDN43w3mTWCQ752Y6dI5QtsMoT73ilrLjczoe5ZekX2XabEJwFT/OKsImqe0uWjgP/iC"
    "Pyn3FrNBg4Uvs9uYAGcR4I9Z8uAtCvqZSyARaMxMQuVSPqlqnTyE6veWuQo3TaxtV1TmMZmDRzqu0dp/2Lbz8LzXAsk=</ds:Sig"
    "natureValue><ds:KeyInfo><ds:KeyValue><ds:RSAKeyValue><ds:Modulus>1Sc4xCE2IIE+v+P85HQv6NgkeFn2ccmw3vB"
    "K86kLuUDC6xoA80mUBQwzllkozlctEG8Ka80BPfMNrdnWr5FwHcYRbgzkCJJXngWIfWmsfXclgmC3YtHTebEQ+hhljlJF3cCrBz1"
    "PT+tN7LD8cHcIU2zrM4vElwBJrvpC8vEEdA0=</ds:Modulus><ds:Exponent>AQAB</ds:Exponent></ds:RSAKeyValue></"
    "ds:KeyValue></ds:KeyInfo></ds:Signature></Envelope>"
    ;

static const char doc_unsup_sigalg[] =
    "<Envelope xmlns=\"urn:envelope\"><Data Id=\"d1\">hello</Data><Data Id=\"d2\">world</Data><ds:Signature xml"
    "ns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><ds:CanonicalizationMethod Algorithm=\"http"
    "://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:CanonicalizationMethod><ds:SignatureMethod Algorit"
    "hm=\"urn:example:unsupported-signature\"></ds:SignatureMethod><ds:Reference URI=\"\"><ds:Transforms><ds:"
    "Transform Algorithm=\"http://www.w3.org/2000/09/xmldsig#enveloped-signature\"></ds:Transform><ds:Trans"
    "form Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Transform></ds:Transforms><ds:"
    "DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>9"
    "mXS9GX5YW415Af/wr25qBHyLQUy5PoMOMUh9fO6WPU=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:Signa"
    "tureValue>AQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQE=</ds:SignatureValue><ds:KeyInfo><ds:KeyValue><"
    "ds:RSAKeyValue><ds:Modulus>1Sc4xCE2IIE+v+P85HQv6NgkeFn2ccmw3vBK86kLuUDC6xoA80mUBQwzllkozlctEG8Ka80BP"
    "fMNrdnWr5FwHcYRbgzkCJJXngWIfWmsfXclgmC3YtHTebEQ+hhljlJF3cCrBz1PT+tN7LD8cHcIU2zrM4vElwBJrvpC8vEEdA0=<"
    "/ds:Modulus><ds:Exponent>AQAB</ds:Exponent></ds:RSAKeyValue></ds:KeyValue></ds:KeyInfo></ds:Signatur"
    "e></Envelope>"
    ;

static const char doc_hmac[] =
    "<Envelope xmlns=\"urn:envelope\"><Data Id=\"d1\">hello</Data><Data Id=\"d2\">world</Data><ds:Signature xml"
    "ns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><ds:CanonicalizationMethod Algorithm=\"http"
    "://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:CanonicalizationMethod><ds:SignatureMethod Algorit"
    "hm=\"http://www.w3.org/2001/04/xmldsig-more#hmac-sha256\"></ds:SignatureMethod><ds:Reference URI=\"\"><d"
    "s:Transforms><ds:Transform Algorithm=\"http://www.w3.org/2000/09/xmldsig#enveloped-signature\"></ds:Tr"
    "ansform><ds:Transform Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Transform></d"
    "s:Transforms><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod>"
    "<ds:DigestValue>9mXS9GX5YW415Af/wr25qBHyLQUy5PoMOMUh9fO6WPU=</ds:DigestValue></ds:Reference></ds:Sig"
    "nedInfo><ds:SignatureValue>KZCmcLHYTl8o7yUxB76PXqVMDfxF5Y35I9kk3FkW/HI=</ds:SignatureValue></ds:Sign"
    "ature></Envelope>"
    ;

static const char doc_unresolved_first[] =
    "<Envelope xmlns=\"urn:envelope\"><Data Id=\"d1\">hello</Data><Data Id=\"d2\">world</Data><ds:Signature xml"
    "ns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><ds:CanonicalizationMethod Algorithm=\"http"
    "://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:CanonicalizationMethod><ds:SignatureMethod Algorit"
    "hm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-sha256\"></ds:SignatureMethod><ds:Reference URI=\"#miss"
    "ing\"><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:Dige"
    "stValue>taL70vbixNtjwdz9JORTpiORHcNf0byOVggYHFMS2vQ=</ds:DigestValue></ds:Reference><ds:Reference UR"
    "I=\"\"><ds:Transforms><ds:Transform Algorithm=\"http://www.w3.org/2000/09/xmldsig#enveloped-signature\">"
    "</ds:Transform><ds:Transform Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Transf"
    "orm></ds:Transforms><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:Digest"
    "Method><ds:DigestValue>9mXS9GX5YW415Af/wr25qBHyLQUy5PoMOMUh9fO6WPU=</ds:DigestValue></ds:Reference><"
    "/ds:SignedInfo><ds:SignatureValue>rx4FdZstOcxQ5jnf4roW1qToeYqth+F+O33vYzZ0qnHS7nqJCYG/ZwoWxSvqh0LFgt"
    "8AOpI6G4eq5VyHXk+sZRM0mRxbC52gVWdHs6RUXXOhYYmchPvFgz/3dXKaOiNYDCHED9fbhbERBhll/oIai3TN7fyikI0YTjpWUf"
    "dL278=</ds:SignatureValue><ds:KeyInfo><ds:KeyValue><ds:RSAKeyValue><ds:Modulus>1Sc4xCE2IIE+v+P85HQv6"
    "NgkeFn2ccmw3vBK86kLuUDC6xoA80mUBQwzllkozlctEG8Ka80BPfMNrdnWr5FwHcYRbgzkCJJXngWIfWmsfXclgmC3YtHTebEQ+"
    "hhljlJF3cCrBz1PT+tN7LD8cHcIU2zrM4vElwBJrvpC8vEEdA0=</ds:Modulus><ds:Exponent>AQAB</ds:Exponent></ds:"
    "RSAKeyValue></ds:KeyValue></ds:KeyInfo></ds:Signature></Envelope>"
    ;

static const char doc_unsup_digest[] =
    "<Envelope xmlns=\"urn:envelope\"><Data Id=\"d1\">hello</Data><Data Id=\"d2\">world</Data><ds:Signature xml"
    "ns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><ds:CanonicalizationMethod Algorithm=\"http"
    "://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:CanonicalizationMethod><ds:SignatureMethod Algorit"
    "hm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-sha256\"></ds:SignatureMethod><ds:Reference URI=\"#d1\">"
    "<ds:DigestMethod Algorithm=\"urn:example:unsupported-digest\"></ds:DigestMethod><ds:DigestValue>DtxPFN"
    "PNOAHnfB+Sk2Xb3q+ftGI=</ds:DigestValue></ds:Reference><ds:Reference URI=\"\"><ds:Transforms><ds:Transf"
    "orm Algorithm=\"http://www.w3.org/2000/09/xmldsig#enveloped-signature\"></ds:Transform><ds:Transform A"
    "lgorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Transform></ds:Transforms><ds:Digest"
    "Method Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>9mXS9GX"
    "5YW415Af/wr25qBHyLQUy5PoMOMUh9fO6WPU=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureVa"
    "lue>XAG3FJ1h1XRxzmhcx+rnYpJmmk4sVvKTZBOFNUpKgXbuXtSdHyvDSx3tb/RsCVcfuHLMpXF7uTKJeiyxFk7pgwzWOoxiw4Xd"
    "uKabHWD43VgzKuvFDpF5f2kC12+k9ftrTb2L1f7VRoP5RZKdneIjWEEt8LQddcpjyPx/u87wkKc=</ds:SignatureValue><ds:"
    "KeyInfo><ds:KeyValue><ds:RSAKeyValue><ds:Modulus>1Sc4xCE2IIE+v+P85HQv6NgkeFn2ccmw3vBK86kLuUDC6xoA80m"
    "UBQwzllkozlctEG8Ka80BPfMNrdnWr5FwHcYRbgzkCJJXngWIfWmsfXclgmC3YtHTebEQ+hhljlJF3cCrBz1PT+tN7LD8cHcIU2z"
    "rM4vElwBJrvpC8vEEdA0=</ds:Modulus><ds:Exponent>AQAB</ds:Exponent></ds:RSAKeyValue></ds:KeyValue></ds"
    ":KeyInfo></ds:Signature></Envelope>"
    ;

static const char doc_unsup_c14n[] =
    "<Envelope xmlns=\"urn:envelope\"><Data Id=\"d1\">hello</Data><Data Id=\"d2\">world</Data><ds:Signature xml"
    "ns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><ds:CanonicalizationMethod Algorithm=\"urn:"
    "example:unsupported-c14n\"></ds:CanonicalizationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.o"
    "rg/2001/04/xmldsig-more#rsa-sha256\"></ds:SignatureMethod><ds:Reference URI=\"\"><ds:Transforms><ds:Tra"
    "nsform Algorithm=\"http://www.w3.org/2000/09/xmldsig#enveloped-signature\"></ds:Transform><ds:Transfor"
    "m Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Transform></ds:Transforms><ds:Dig"
    "estMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>9mXS"
    "9GX5YW415Af/wr25qBHyLQUy5PoMOMUh9fO6WPU=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:Signatur"
    "eValue>I+DNJIuLyaqOLgvnWpiMRepCv3om7KxMHZsWoOHLGbrLFM+ZW7tmff0jUlf3ytneD/DzsR3it3eAbcT6vBeTazaWjk/Fi"
    "DnpdG3sA0rYFXR3vRBwgya5mqxBR/SdwJy3QbC5sTjeKEQri6TNyzlm5IFjApCO1TmKJF4QJAbNUUU=</ds:SignatureValue><"
    "ds:KeyInfo><ds:KeyValue><ds:RSAKeyValue><ds:Modulus>1Sc4xCE2IIE+v+P85HQv6NgkeFn2ccmw3vBK86kLuUDC6xoA"
    "80mUBQwzllkozlctEG8Ka80BPfMNrdnWr5FwHcYRbgzkCJJXngWIfWmsfXclgmC3YtHTebEQ+hhljlJF3cCrBz1PT+tN7LD8cHcI"
    "U2zrM4vElwBJrvpC8vEEdA0=</ds:Modulus><ds:Exponent>AQAB</ds:Exponent></ds:RSAKeyValue></ds:KeyValue><"
    "/ds:KeyInfo></ds:Signature></Envelope>"
    ;

static const char doc_exclusive[] =
    "<Envelope xmlns=\"urn:envelope\"><Data Id=\"d1\">hello</Data><Data Id=\"d2\">world</Data><ds:Signature xml"
    "ns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><ds:CanonicalizationMethod Algorithm=\"http"
    "://www.w3.org/2001/10/xml-exc-c14n#\"></ds:CanonicalizationMethod><ds:SignatureMethod Algorithm=\"http"
    "://www.w3.org/2001/04/xmldsig-more#rsa-sha256\"></ds:SignatureMethod><ds:Reference URI=\"\"><ds:Transfo"
    "rms><ds:Transform Algorithm=\"http://www.w3.org/2000/09/xmldsig#enveloped-signature\"></ds:Transform><"
    "ds:Transform Algorithm=\"http://www.w3.org/2001/10/xml-exc-c14n#\"></ds:Transform></ds:Transforms><ds:"
    "DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>9"
    "mXS9GX5YW415Af/wr25qBHyLQUy5PoMOMUh9fO6WPU=</ds:DigestValue></ds:Reference><ds:Reference URI=\"#d1\"><"
    "ds:Transforms><ds:Transform Algorithm=\"http://www.w3.org/2001/10/xml-exc-c14n#\"></ds:Transform></ds:"
    "Transforms><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><d"
    "s:DigestValue>qGPud76rDU4vpA5xlOKn0vjnu/a52tiTG3YgrDxWipM=</ds:DigestValue></ds:Reference></ds:Signe"
    "dInfo><ds:SignatureValue>PLSD0ohv/9cFmalicrUFQR861FiqfoauppkA2Fh2Hi5w+yqry6/nhqwjCdOaZS+pHOHlwv0UO/g"
    "IHS9WS3yEwroe6U3pd62fu19aSw+6KECvZxpgBKsBWdTshgSciAfyNADZxtcg/vusWgk7yXL3W3pUOzMPLxuVPh5SxyDMraw=</d"
    "s:SignatureValue><ds:KeyInfo><ds:KeyValue><ds:RSAKeyValue><ds:Modulus>1Sc4xCE2IIE+v+P85HQv6NgkeFn2cc"
    "mw3vBK86kLuUDC6xoA80mUBQwzllkozlctEG8Ka80BPfMNrdnWr5FwHcYRbgzkCJJXngWIfWmsfXclgmC3YtHTebEQ+hhljlJF3c"
    "CrBz1PT+tN7LD8cHcIU2zrM4vElwBJrvpC8vEEdA0=</ds:Modulus><ds:Exponent>AQAB</ds:Exponent></ds:RSAKeyVal"
    "ue></ds:KeyValue></ds:KeyInfo></ds:Signature></Envelope>"
    ;

static const char doc_comment[] =
    "<Envelope xmlns=\"urn:envelope\"><Data Id=\"d1\">hello</Data><Data Id=\"d2\">wor<!--note-->ld</Data><ds:Si"
    "gnature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><ds:CanonicalizationMethod Algo"
    "rithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:CanonicalizationMethod><ds:SignatureMet"
    "hod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-sha256\"></ds:SignatureMethod><ds:Reference"
    " URI=\"\"><ds:Transforms><ds:Transform Algorithm=\"http://www.w3.org/2000/09/xmldsig#enveloped-signatur"
    "e\"></ds:Transform><ds:Transform Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Tra"
    "nsform></ds:Transforms><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:Dig"
    "estMethod><ds:DigestValue>9mXS9GX5YW415Af/wr25qBHyLQUy5PoMOMUh9fO6WPU=</ds:DigestValue></ds:Referenc"
    "e></ds:SignedInfo><ds:SignatureValue>LCPhM7ejDphjgE+kmMpm4m62HAMJhU/aWMjhKa0HJzE+tpGqjKYzcKaWkrm+7Ln"
    "Ltd3aeMmi9+MMUusL/Vfqy5WEI03gArAFVWtEyWaYjDjQSLK0ysNMzJgw41nnGIEXP4Un9glO4tT1MLQ8Muy1fN/F5GfRGCw9lyZ"
    "e4NBFxPg=</ds:SignatureValue><ds:KeyInfo><ds:KeyValue><ds:RSAKeyValue><ds:Modulus>1Sc4xCE2IIE+v+P85H"
    "Qv6NgkeFn2ccmw3vBK86kLuUDC6xoA80mUBQwzllkozlctEG8Ka80BPfMNrdnWr5FwHcYRbgzkCJJXngWIfWmsfXclgmC3YtHTeb"
    "EQ+hhljlJF3cCrBz1PT+tN7LD8cHcIU2zrM4vElwBJrvpC8vEEdA0=</ds:Modulus><ds:Exponent>AQAB</ds:Exponent></"
    "ds:RSAKeyValue></ds:KeyValue></ds:KeyInfo></ds:Signature></Envelope>"
    ;

static const char rv_id_dup_first[] =
    "<r><x Id=\"p\">signed</x><x Id=\"p\">evil</x><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\""
    "><ds:SignedInfo><ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-2001031"
    "5\"></ds:CanonicalizationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more"
    "#rsa-sha256\"></ds:SignatureMethod><ds:Reference URI=\"#p\"><ds:DigestMethod Algorithm=\"http://www.w3.o"
    "rg/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>YAzL51D9RvyX/986SJ8wpTBB7QtQ+fgqEtjr8ZeV"
    "xV8=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>YX6XY3bycEcNtC+qq+9sEpbF2pKPv"
    "QYemfmNWAB/YPQrPYDKQr0dQWde5mM+sr7ribCjW1V5m3d2HO0X6bmT7SfWFSgPH1foQrK3S5Sz8IqNY/kCtycNUehClAIoXfS37"
    "7dP3X9ntm1/e7m/Y6fLnnlduP0BgUiBxJcmjXlETd0=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_id_dup_second[] =
    "<r><x Id=\"p\">evil</x><x Id=\"p\">signed</x><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\""
    "><ds:SignedInfo><ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-2001031"
    "5\"></ds:CanonicalizationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more"
    "#rsa-sha256\"></ds:SignatureMethod><ds:Reference URI=\"#p\"><ds:DigestMethod Algorithm=\"http://www.w3.o"
    "rg/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>YAzL51D9RvyX/986SJ8wpTBB7QtQ+fgqEtjr8ZeV"
    "xV8=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>YX6XY3bycEcNtC+qq+9sEpbF2pKPv"
    "QYemfmNWAB/YPQrPYDKQr0dQWde5mM+sr7ribCjW1V5m3d2HO0X6bmT7SfWFSgPH1foQrK3S5Sz8IqNY/kCtycNUehClAIoXfS37"
    "7dP3X9ntm1/e7m/Y6fLnnlduP0BgUiBxJcmjXlETd0=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_id_upper[] =
    "<r><x ID=\"p\">v</x><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><ds:Can"
    "onicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Canonicalizatio"
    "nMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-sha256\"></ds:Signa"
    "tureMethod><ds:Reference URI=\"#p\"><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha25"
    "6\"></ds:DigestMethod><ds:DigestValue>gYVWLLTNcF7hIHEn0mQ1czlQSOAxUN6qq8HxSw9eCdc=</ds:DigestValue></"
    "ds:Reference></ds:SignedInfo><ds:SignatureValue>keNda41Pjn5nQLrQKv+zOOdM6A/Z+NGuYK0vvWxUm2DKs2YMtnC2"
    "N/Ef06C+7QEKrAnnnIqG7vWH+muO0hBv5lqPyBVfE/r9YBGWul7f7Xg7+2TnlREXBUzJx4PskW82czkTCe5Qm52EV5fWqf43kYJU"
    "yI/dO+gc4YhSmdt18M0=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_id_lower[] =
    "<r><x id=\"p\">v</x><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><ds:Can"
    "onicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Canonicalizatio"
    "nMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-sha256\"></ds:Signa"
    "tureMethod><ds:Reference URI=\"#p\"><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha25"
    "6\"></ds:DigestMethod><ds:DigestValue>ld6ZfjY/adrOj+NN+aVEnDQy9bdNUzhX3mNzBuDxom8=</ds:DigestValue></"
    "ds:Reference></ds:SignedInfo><ds:SignatureValue>YuYetu4Puf39tvq5oYw+ZQ2aMmmgHHwMaoKKOVW19EGM1S/dtQwT"
    "GYs9XUklD85mi2QezJQu7vn7Qv4uwRYpG2P2yQLPB1SK57zPqWvNVznH7cOpLOZXM7C47A0PFxLKA06BxQ7cXg11s2I9svstJLNS"
    "gZ26XCrK33GU+HquDdg=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_id_xml[] =
    "<r><x xml:id=\"p\">v</x><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><ds"
    ":CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Canonicaliz"
    "ationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-sha256\"></ds:S"
    "ignatureMethod><ds:Reference URI=\"#p\"><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#s"
    "ha256\"></ds:DigestMethod><ds:DigestValue>9Rhsj36aUy8m9L31svImXeb+BUITDAI6Mpe31q3bjRY=</ds:DigestValu"
    "e></ds:Reference></ds:SignedInfo><ds:SignatureValue>An531cPNPkvc+yt8wOXJywnUYO7Na5HAtxkzV0suUh0FwdAi"
    "3yORwaNTjVQE0dUYVZu90z4Pd0vkoWrca3iOUmYwLfwdry7LjaXj5AuDUxr2jtagiVrj5jK9hZG1LQkONqt65w2ba6G3Ev/nCVSo"
    "jEySw5Ejx6QeKnglXqWiIAs=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_id_foreign[] =
    "<r><x xmlns:f=\"urn:f\" f:Id=\"p\">v</x><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:"
    "SignedInfo><ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></"
    "ds:CanonicalizationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-"
    "sha256\"></ds:SignatureMethod><ds:Reference URI=\"#p\"><ds:DigestMethod Algorithm=\"http://www.w3.org/20"
    "01/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>halTSEZsBViDjMKvrkLWFsKUS7tKSBapWCIL9dCH6Yo=<"
    "/ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>Bi6CmLcbihG+heGU0U1Sbezc4lbQwbsfqO"
    "GHtWZo6lvPKkKEOyqTTbxkm1QzVO9LS1ntUaNgi0nkCiyt6HNGOoFrutZ6opbGZdAlnR99A9JEQH8aNmi++GYwfO/sjxTYP6qc/v"
    "P0tu/De0Vz5kXwjPBH8Ovb0+91QERNeW9TV0o=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_id_two_attrs[] =
    "<r><x Id=\"p\" ID=\"p\">v</x><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo>"
    "<ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Canonica"
    "lizationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-sha256\"></d"
    "s:SignatureMethod><ds:Reference URI=\"#p\"><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlen"
    "c#sha256\"></ds:DigestMethod><ds:DigestValue>/Vo42PvIy7OODLRimQCUsdrXkGJtLbd19Qo+uhpZJno=</ds:DigestV"
    "alue></ds:Reference></ds:SignedInfo><ds:SignatureValue>uqOB3rA7xjbQQsfwKkMBu6iQbh9RW38S9Ha5gh4G5Cpwt"
    "kvE/qVYX20DmWtF6T2L3qUqBTmeLUZGDizZ3jp2oF7nhxzK4/pS/DRFRGZXpgotUXM106BgprZ9FGsmybj2mQeFSj3iL/iY6QvsH"
    "2RM0XsTnfxOK7BkLl5j7krIXVA=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_id_mixed_dup[] =
    "<r><x Id=\"p\">signed</x><y ID=\"p\">evil</y><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\""
    "><ds:SignedInfo><ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-2001031"
    "5\"></ds:CanonicalizationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more"
    "#rsa-sha256\"></ds:SignatureMethod><ds:Reference URI=\"#p\"><ds:DigestMethod Algorithm=\"http://www.w3.o"
    "rg/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>YAzL51D9RvyX/986SJ8wpTBB7QtQ+fgqEtjr8ZeV"
    "xV8=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>YX6XY3bycEcNtC+qq+9sEpbF2pKPv"
    "QYemfmNWAB/YPQrPYDKQr0dQWde5mM+sr7ribCjW1V5m3d2HO0X6bmT7SfWFSgPH1foQrK3S5Sz8IqNY/kCtycNUehClAIoXfS37"
    "7dP3X9ntm1/e7m/Y6fLnnlduP0BgUiBxJcmjXlETd0=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_id_mixed_dup_rev[] =
    "<r><y ID=\"p\">evil</y><x Id=\"p\">signed</x><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\""
    "><ds:SignedInfo><ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-2001031"
    "5\"></ds:CanonicalizationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more"
    "#rsa-sha256\"></ds:SignatureMethod><ds:Reference URI=\"#p\"><ds:DigestMethod Algorithm=\"http://www.w3.o"
    "rg/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>YAzL51D9RvyX/986SJ8wpTBB7QtQ+fgqEtjr8ZeV"
    "xV8=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>YX6XY3bycEcNtC+qq+9sEpbF2pKPv"
    "QYemfmNWAB/YPQrPYDKQr0dQWde5mM+sr7ribCjW1V5m3d2HO0X6bmT7SfWFSgPH1foQrK3S5Sz8IqNY/kCtycNUehClAIoXfS37"
    "7dP3X9ntm1/e7m/Y6fLnnlduP0BgUiBxJcmjXlETd0=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_id_dup_in_sig[] =
    "<r><x Id=\"p\">signed</x><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><d"
    "s:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Canonicali"
    "zationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-sha256\"></ds:"
    "SignatureMethod><ds:Reference URI=\"#p\"><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#"
    "sha256\"></ds:DigestMethod><ds:DigestValue>YAzL51D9RvyX/986SJ8wpTBB7QtQ+fgqEtjr8ZeVxV8=</ds:DigestVal"
    "ue></ds:Reference></ds:SignedInfo><ds:SignatureValue>YX6XY3bycEcNtC+qq+9sEpbF2pKPvQYemfmNWAB/YPQrPYD"
    "KQr0dQWde5mM+sr7ribCjW1V5m3d2HO0X6bmT7SfWFSgPH1foQrK3S5Sz8IqNY/kCtycNUehClAIoXfS377dP3X9ntm1/e7m/Y6f"
    "LnnlduP0BgUiBxJcmjXlETd0=</ds:SignatureValue><ds:Object Id=\"p\">evil</ds:Object></ds:Signature></r>"
    ;

static const char rv_xmlid_dup[] =
    "<r><x Id=\"p\">v</x><y xml:id=\"p\">w</y><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds"
    ":SignedInfo><ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"><"
    "/ds:CanonicalizationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#rsa"
    "-sha256\"></ds:SignatureMethod><ds:Reference URI=\"#p\"><ds:DigestMethod Algorithm=\"http://www.w3.org/2"
    "001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>HKzWjYSfW6Q4W8DL+Oy33kfvJ1hjbflg/mtToVtUuqc="
    "</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>aMXa6rYZ6Q7YbbiMSfvunrBi9AMWAhgqd"
    "vMXI4p1LVGQVxuOP7z7axViSvkhAlHSnibFEU53uQrlEViOswtvLDW/LwGEDuzikyBdqmwog28tY2d5QqTEzXt/u8GPxr80KBw1h"
    "WtOb2pX6hDSZHKmExW0WVIV14YnoW1g5iDIJtU=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_dup_unref[] =
    "<r><Data Id=\"d\">x</Data><q Id=\"z\">1</q><q Id=\"z\">2</q><ds:Signature xmlns:ds=\"http://www.w3.org/2000"
    "/09/xmldsig#\"><ds:SignedInfo><ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml"
    "-c14n-20010315\"></ds:CanonicalizationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04"
    "/xmldsig-more#rsa-sha256\"></ds:SignatureMethod><ds:Reference URI=\"#d\"><ds:DigestMethod Algorithm=\"ht"
    "tp://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>hhgSxCt1fus03rcIcdax/Wtikc+"
    "3WeT5slcDxTLG+94=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>ya4IIcP0gT3qDLBp"
    "ai3FvtxmtbA3acsUZi4DYTYr3rY03FFH5Te61Zvi2T8jl9OBZWCMY5h8Jazgez5oZuCn4FSVJMW7KcxW3UlcmkZ6jL02v77ou8At"
    "ghXJXCkVYCoI4fA5JQwYuPOPSrRZ9b3mH96ge8lA6UZtsEg2D+9nmec=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_dup_nosig[] =
    "<r><q Id=\"z\">1</q><q Id=\"z\">2</q></r>"
    ;

static const char rv_dup_wsu[] =
    "<r xmlns:wsu=\"urn:wsu\"><Data Id=\"d\">x</Data><q wsu:Id=\"d\">1</q><ds:Signature xmlns:ds=\"http://www.w3"
    ".org/2000/09/xmldsig#\"><ds:SignedInfo><ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/200"
    "1/REC-xml-c14n-20010315\"></ds:CanonicalizationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.or"
    "g/2001/04/xmldsig-more#rsa-sha256\"></ds:SignatureMethod><ds:Reference URI=\"#d\"><ds:DigestMethod Algo"
    "rithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>hhgSxCt1fus03rcIcd"
    "ax/Wtikc+3WeT5slcDxTLG+94=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>ya4IIcP"
    "0gT3qDLBpai3FvtxmtbA3acsUZi4DYTYr3rY03FFH5Te61Zvi2T8jl9OBZWCMY5h8Jazgez5oZuCn4FSVJMW7KcxW3UlcmkZ6jL0"
    "2v77ou8AtghXJXCkVYCoI4fA5JQwYuPOPSrRZ9b3mH96ge8lA6UZtsEg2D+9nmec=</ds:SignatureValue></ds:Signature>"
    "</r>"
    ;

static const char rv_dup_ID_case[] =
    "<r><Data Id=\"d\">x</Data><q iD=\"d\">1</q><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><"
    "ds:SignedInfo><ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\""
    "></ds:CanonicalizationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#r"
    "sa-sha256\"></ds:SignatureMethod><ds:Reference URI=\"#d\"><ds:DigestMethod Algorithm=\"http://www.w3.org"
    "/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>hhgSxCt1fus03rcIcdax/Wtikc+3WeT5slcDxTLG+9"
    "4=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>ya4IIcP0gT3qDLBpai3FvtxmtbA3acs"
    "UZi4DYTYr3rY03FFH5Te61Zvi2T8jl9OBZWCMY5h8Jazgez5oZuCn4FSVJMW7KcxW3UlcmkZ6jL02v77ou8AtghXJXCkVYCoI4fA"
    "5JQwYuPOPSrRZ9b3mH96ge8lA6UZtsEg2D+9nmec=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_dup_other_attr[] =
    "<r><Data Id=\"d\">x</Data><q Name=\"d\">1</q><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\""
    "><ds:SignedInfo><ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-2001031"
    "5\"></ds:CanonicalizationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more"
    "#rsa-sha256\"></ds:SignatureMethod><ds:Reference URI=\"#d\"><ds:DigestMethod Algorithm=\"http://www.w3.o"
    "rg/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>hhgSxCt1fus03rcIcdax/Wtikc+3WeT5slcDxTLG"
    "+94=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>ya4IIcP0gT3qDLBpai3FvtxmtbA3a"
    "csUZi4DYTYr3rY03FFH5Te61Zvi2T8jl9OBZWCMY5h8Jazgez5oZuCn4FSVJMW7KcxW3UlcmkZ6jL02v77ou8AtghXJXCkVYCoI4"
    "fA5JQwYuPOPSrRZ9b3mH96ge8lA6UZtsEg2D+9nmec=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_c14n11_signedinfo[] =
    "<r><Data Id=\"d\">x</Data><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><"
    "ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/2006/12/xml-c14n11\"></ds:CanonicalizationMeth"
    "od><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-sha256\"></ds:SignatureM"
    "ethod><ds:Reference URI=\"#d\"><ds:Transforms><ds:Transform Algorithm=\"http://www.w3.org/TR/2001/REC-x"
    "ml-c14n-20010315\"></ds:Transform></ds:Transforms><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/"
    "04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>hhgSxCt1fus03rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds"
    ":DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>DI2VNbg+pqpNdWlg/O5sL18sUWRQij9LhuOPI"
    "t+ayuTwtHn0wNxLOSV1Q2kiTKhKoTH+zvsyBWeq9ji3C/qwUUv0/ZsUXiJE8THGa6LuZeJfBCwc2E6cdQSRNHMaORwu0c9//+4XC"
    "/zdgcJ31NsQendNU9boWtQFq2cWMN0eMCg=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_c14n11_transform[] =
    "<r><Data Id=\"d\">x</Data><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><"
    "ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Canonical"
    "izationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-sha256\"></ds"
    ":SignatureMethod><ds:Reference URI=\"#d\"><ds:Transforms><ds:Transform Algorithm=\"http://www.w3.org/20"
    "06/12/xml-c14n11\"></ds:Transform></ds:Transforms><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/"
    "04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>hhgSxCt1fus03rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds"
    ":DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>NXARTyPZ4Jvsc8xzfTuzrJu1hyWGTQJbkNcsx"
    "EYgQNch8lxk3zN3hmanVWe3Ly9hyJNMkYxzxxlo0D46cxq3dtwUf5G4EV3LywZQox6tBHLvWuYE5vgXkikVUZNzi7tTmIC1qbMOp"
    "z7esgVUmDJu7a2LI7AylsJxbY+2t7slQf8=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_c14n11_base[] =
    "<r><w><Data Id=\"d\" xml:base=\"relative/\"><Link href=\"policy\"></Link></Data></w><ds:Signature xmlns:ds"
    "=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><ds:CanonicalizationMethod Algorithm=\"http://ww"
    "w.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:CanonicalizationMethod><ds:SignatureMethod Algorithm=\"h"
    "ttp://www.w3.org/2001/04/xmldsig-more#rsa-sha256\"></ds:SignatureMethod><ds:Reference URI=\"#d\"><ds:Tr"
    "ansforms><ds:Transform Algorithm=\"http://www.w3.org/2006/12/xml-c14n11\"></ds:Transform></ds:Transfor"
    "ms><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:Digest"
    "Value>9DBNki9n2FZQLqkmTIRqiFkOthObw7RWmEOqrafhwxw=</ds:DigestValue></ds:Reference></ds:SignedInfo><d"
    "s:SignatureValue>UTqCOEa7kOtlkMw+ZAK5C77jL6sLh9P/+BPRZioRQKlCuYWpOroR00pWDG2r03tTvDZ8MukIiC5K3XJxodg"
    "STMd0ethezBtDVQJvOv1fMD6zh2+ycGqqMlDtGeWqSW4ixW1yddvhWLnKzOL8HQw+iyDdzGq1vvKghwxhGh2nHsk=</ds:Signat"
    "ureValue></ds:Signature></r>"
    ;

static const char rv_c14n11_base_tamper[] =
    "<r><w xml:base=\"https://attacker.example/\"><Data Id=\"d\" xml:base=\"relative/\"><Link href=\"policy\"></L"
    "ink></Data></w><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><ds:Canoni"
    "calizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:CanonicalizationMe"
    "thod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-sha256\"></ds:Signatur"
    "eMethod><ds:Reference URI=\"#d\"><ds:Transforms><ds:Transform Algorithm=\"http://www.w3.org/2006/12/xml"
    "-c14n11\"></ds:Transform></ds:Transforms><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc"
    "#sha256\"></ds:DigestMethod><ds:DigestValue>9DBNki9n2FZQLqkmTIRqiFkOthObw7RWmEOqrafhwxw=</ds:DigestVa"
    "lue></ds:Reference></ds:SignedInfo><ds:SignatureValue>UTqCOEa7kOtlkMw+ZAK5C77jL6sLh9P/+BPRZioRQKlCuY"
    "WpOroR00pWDG2r03tTvDZ8MukIiC5K3XJxodgSTMd0ethezBtDVQJvOv1fMD6zh2+ycGqqMlDtGeWqSW4ixW1yddvhWLnKzOL8HQ"
    "w+iyDdzGq1vvKghwxhGh2nHsk=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_c14n10_base[] =
    "<r><w><Data Id=\"d\" xml:base=\"relative/\"><Link href=\"policy\"></Link></Data></w><ds:Signature xmlns:ds"
    "=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><ds:CanonicalizationMethod Algorithm=\"http://ww"
    "w.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:CanonicalizationMethod><ds:SignatureMethod Algorithm=\"h"
    "ttp://www.w3.org/2001/04/xmldsig-more#rsa-sha256\"></ds:SignatureMethod><ds:Reference URI=\"#d\"><ds:Tr"
    "ansforms><ds:Transform Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Transform></"
    "ds:Transforms><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod"
    "><ds:DigestValue>9DBNki9n2FZQLqkmTIRqiFkOthObw7RWmEOqrafhwxw=</ds:DigestValue></ds:Reference></ds:Si"
    "gnedInfo><ds:SignatureValue>EFB7YuSG1lkkMHp+moRGa/XsiqjtEcBCUllgYqncBUOmwVZSA06YFONT107nebAqJtDpmMdb"
    "cgOtkDFyAYwptfCbvI4fh686MYle3qXFsNKI8QHdcEGixSpfwzx19C4pYXQ9BfjsoZSIVSjYyOhC24Dy2Cxy9sFBke0XD47pp8M="
    "</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_c14n10_base_tamper[] =
    "<r><w xml:base=\"https://attacker.example/\"><Data Id=\"d\" xml:base=\"relative/\"><Link href=\"policy\"></L"
    "ink></Data></w><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><ds:Canoni"
    "calizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:CanonicalizationMe"
    "thod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-sha256\"></ds:Signatur"
    "eMethod><ds:Reference URI=\"#d\"><ds:Transforms><ds:Transform Algorithm=\"http://www.w3.org/TR/2001/REC"
    "-xml-c14n-20010315\"></ds:Transform></ds:Transforms><ds:DigestMethod Algorithm=\"http://www.w3.org/200"
    "1/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>9DBNki9n2FZQLqkmTIRqiFkOthObw7RWmEOqrafhwxw=</"
    "ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>EFB7YuSG1lkkMHp+moRGa/XsiqjtEcBCUll"
    "gYqncBUOmwVZSA06YFONT107nebAqJtDpmMdbcgOtkDFyAYwptfCbvI4fh686MYle3qXFsNKI8QHdcEGixSpfwzx19C4pYXQ9Bfj"
    "soZSIVSjYyOhC24Dy2Cxy9sFBke0XD47pp8M=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_exc_default[] =
    "<r><a xmlns=\"urn:good\" Id=\"a\"><p:b xmlns:p=\"urn:p\" type=\"Thing\"></p:b></a><ds:Signature xmlns:ds=\"ht"
    "tp://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><ds:CanonicalizationMethod Algorithm=\"http://www.w3"
    ".org/TR/2001/REC-xml-c14n-20010315\"></ds:CanonicalizationMethod><ds:SignatureMethod Algorithm=\"http:"
    "//www.w3.org/2001/04/xmldsig-more#rsa-sha256\"></ds:SignatureMethod><ds:Reference URI=\"#a\"><ds:Transf"
    "orms><ds:Transform Algorithm=\"http://www.w3.org/2001/10/xml-exc-c14n#\"><ec:InclusiveNamespaces xmlns"
    ":ec=\"http://www.w3.org/2001/10/xml-exc-c14n#\" PrefixList=\"#default\"></ec:InclusiveNamespaces></ds:Tr"
    "ansform></ds:Transforms><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:Di"
    "gestMethod><ds:DigestValue>PH4xytIRPrtvkFEsEWi3PELSVF7jVYIlkR4FRVpGvmA=</ds:DigestValue></ds:Referen"
    "ce></ds:SignedInfo><ds:SignatureValue>URCud5xLWaUGVurSweG2pQ4axRqYlUdtmVx/nHJ1OQAVzJb2TKzwrElihOZIKo"
    "lbf6Sho1OsfRZYVhyA8tvlMU8JWNTd2GCF7AU3Ff70Qi/c0k5hSbdJJGIhNkLZC4+uhQ/5t8YwpCZMOTZf5r3XtHLTnRRLqsCHsF"
    "JbMFDjQlc=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_exc_default_tamper[] =
    "<r><a xmlns=\"urn:good\" Id=\"a\"><p:b xmlns=\"\" xmlns:p=\"urn:p\" type=\"Thing\"></p:b></a><ds:Signature xml"
    "ns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><ds:CanonicalizationMethod Algorithm=\"http"
    "://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:CanonicalizationMethod><ds:SignatureMethod Algorit"
    "hm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-sha256\"></ds:SignatureMethod><ds:Reference URI=\"#a\"><"
    "ds:Transforms><ds:Transform Algorithm=\"http://www.w3.org/2001/10/xml-exc-c14n#\"><ec:InclusiveNamespa"
    "ces xmlns:ec=\"http://www.w3.org/2001/10/xml-exc-c14n#\" PrefixList=\"#default\"></ec:InclusiveNamespace"
    "s></ds:Transform></ds:Transforms><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256"
    "\"></ds:DigestMethod><ds:DigestValue>PH4xytIRPrtvkFEsEWi3PELSVF7jVYIlkR4FRVpGvmA=</ds:DigestValue></d"
    "s:Reference></ds:SignedInfo><ds:SignatureValue>URCud5xLWaUGVurSweG2pQ4axRqYlUdtmVx/nHJ1OQAVzJb2TKzwr"
    "ElihOZIKolbf6Sho1OsfRZYVhyA8tvlMU8JWNTd2GCF7AU3Ff70Qi/c0k5hSbdJJGIhNkLZC4+uhQ/5t8YwpCZMOTZf5r3XtHLTn"
    "RRLqsCHsFJbMFDjQlc=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_exc_prefix_p[] =
    "<r><a xmlns:p=\"urn:p\" Id=\"a\">t</a><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:Si"
    "gnedInfo><ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds"
    ":CanonicalizationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-sh"
    "a256\"></ds:SignatureMethod><ds:Reference URI=\"#a\"><ds:Transforms><ds:Transform Algorithm=\"http://www"
    ".w3.org/2001/10/xml-exc-c14n#\"><ec:InclusiveNamespaces xmlns:ec=\"http://www.w3.org/2001/10/xml-exc-c"
    "14n#\" PrefixList=\"p\"></ec:InclusiveNamespaces></ds:Transform></ds:Transforms><ds:DigestMethod Algori"
    "thm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>qwhw2JOyG50iqKntP4jT"
    "NUXRKktlh/HgUf2rIXI28tU=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>CL+aCig8U"
    "JksoBWbM/POUYaAJYFyjKqXguG4qXuv3MBsXemu7pKe7oAGp214ncYjNFpI4VGohM1cRkSrnGV/9mA5Yr6H6GV6emyBbG1YIDbfH"
    "He5ee7Qt8WMa9ZtWKvufocICo53U/G2g2vKNb0gp/ofVXGnUuawwpR4zTXfT/w=</ds:SignatureValue></ds:Signature></"
    "r>"
    ;

static const char rv_exc_child_other[] =
    "<r><a xmlns:p=\"urn:p\" Id=\"a\">t</a><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:Si"
    "gnedInfo><ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds"
    ":CanonicalizationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-sh"
    "a256\"></ds:SignatureMethod><ds:Reference URI=\"#a\"><ds:Transforms><ds:Transform Algorithm=\"http://www"
    ".w3.org/2001/10/xml-exc-c14n#\"><foo></foo></ds:Transform></ds:Transforms><ds:DigestMethod Algorithm="
    "\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>5coJg6l6u7vDuYmvRnxKPI89"
    "tZ+h3/nB9hYVSMLFwIQ=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>xV0AIuFfIWneq"
    "nYLmIYwTyX05LIdU5KV/uZaPDDw0JVvpL6EpYJfwsPFupLvSy2XDPvUl+TO9G68/o9nUB+bDDwjogi1WPCruUETO3xp/yrUxnqG1"
    "C0GKYCR1mS81/T42QfJk813TyYD8zarAaMslqDJJsWB9jkYnKDfy97HsHU=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_si_default_ignored[] =
    "<r xmlns=\"urn:good\"><Data Id=\"d\">x</Data><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\""
    "><ds:SignedInfo><ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/2001/10/xml-exc-c14n#\"><ec:I"
    "nclusiveNamespaces xmlns:ec=\"http://www.w3.org/2001/10/xml-exc-c14n#\" PrefixList=\"#default\"></ec:Inc"
    "lusiveNamespaces></ds:CanonicalizationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/0"
    "4/xmldsig-more#rsa-sha256\"></ds:SignatureMethod><ds:Reference URI=\"#d\"><ds:Transforms><ds:Transform "
    "Algorithm=\"http://www.w3.org/2001/10/xml-exc-c14n#\"></ds:Transform></ds:Transforms><ds:DigestMethod "
    "Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>TOu44lKFB5L5VI"
    "HQk2Gs+FfUmyPSHW9XaqRExC8KRWw=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>woY"
    "nL8vFhdwQhzcCi4zWfATjQ9DZHl5HTGxW9NenyWvX3x1BuDBr/lX5wBQNgWqfiFlnwVvjU8askh1Cw/fD6A+bwRWV6bEyrFZ+nGS"
    "4jg00oDle/q8KXj8k6oScnD4g+KW5ksVzkrfbThXODMGSoDVfK6RnQL2zEMbQev0FNNA=</ds:SignatureValue></ds:Signat"
    "ure></r>"
    ;

static const char rv_si_default_honoured[] =
    "<r xmlns=\"urn:good\"><Data Id=\"d\">x</Data><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\""
    "><ds:SignedInfo><ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/2001/10/xml-exc-c14n#\"><ec:I"
    "nclusiveNamespaces xmlns:ec=\"http://www.w3.org/2001/10/xml-exc-c14n#\" PrefixList=\"#default\"></ec:Inc"
    "lusiveNamespaces></ds:CanonicalizationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/0"
    "4/xmldsig-more#rsa-sha256\"></ds:SignatureMethod><ds:Reference URI=\"#d\"><ds:Transforms><ds:Transform "
    "Algorithm=\"http://www.w3.org/2001/10/xml-exc-c14n#\"></ds:Transform></ds:Transforms><ds:DigestMethod "
    "Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>TOu44lKFB5L5VI"
    "HQk2Gs+FfUmyPSHW9XaqRExC8KRWw=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>AwC"
    "IjRibKEKOlmLnBsme2dx/TlaAK3wlzg99b87tdOSCyCSd+y0Nxu93tonYuJzoqZQTmLsfccSuL8Gq9EG7I04t0lp+ALGTfaDn4l4"
    "ajnjuV4atdAC/i0ICFwGQH2MUIcET26hHJR/ZURfuWrS6yB9CiuZY7GBQEXfN6zom1BE=</ds:SignatureValue></ds:Signat"
    "ure></r>"
    ;

static const BYTE ec_x[] =
{
    0x45, 0x07, 0x26, 0xdc, 0xaf, 0x15, 0x64, 0xbb, 0xd3, 0x49, 0x06, 0x14, 0x55, 0x15, 0x98, 0xdd,
    0xf3, 0x93, 0xf6, 0xf6, 0xa9, 0x51, 0xb5, 0x37, 0xcc, 0x66, 0xf9, 0xbe, 0xea, 0x46, 0xc1, 0x03,
};

static const BYTE ec_y[] =
{
    0x1b, 0x4d, 0x0e, 0x7a, 0xf0, 0x8e, 0x00, 0x84, 0x6e, 0xa2, 0x78, 0x04, 0xfc, 0xf7, 0x60, 0x6e,
    0x76, 0xac, 0xe9, 0x24, 0x4c, 0xa8, 0xa2, 0xc6, 0x5e, 0x6e, 0x88, 0x39, 0x17, 0x51, 0x79, 0xb8,
};

static const char rv_ecdsa[] =
    "<r><Data Id=\"d\">x</Data><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><"
    "ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Canonical"
    "izationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#ecdsa-sha256\"></"
    "ds:SignatureMethod><ds:Reference URI=\"#d\"><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmle"
    "nc#sha256\"></ds:DigestMethod><ds:DigestValue>hhgSxCt1fus03rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds:Digest"
    "Value></ds:Reference></ds:SignedInfo><ds:SignatureValue>SpwUFSKhpuDL3joR6s00iJArMRBywqOGWAUhPifj9z1i"
    "TTtLQNOeo5fsz7YciD8SWWcb6QToplQR7h78vr/ayA==</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_rsa[] =
    "<r><Data Id=\"d\">x</Data><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><"
    "ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Canonical"
    "izationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-sha256\"></ds"
    ":SignatureMethod><ds:Reference URI=\"#d\"><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc"
    "#sha256\"></ds:DigestMethod><ds:DigestValue>hhgSxCt1fus03rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds:DigestVa"
    "lue></ds:Reference></ds:SignedInfo><ds:SignatureValue>ya4IIcP0gT3qDLBpai3FvtxmtbA3acsUZi4DYTYr3rY03F"
    "FH5Te61Zvi2T8jl9OBZWCMY5h8Jazgez5oZuCn4FSVJMW7KcxW3UlcmkZ6jL02v77ou8AtghXJXCkVYCoI4fA5JQwYuPOPSrRZ9b"
    "3mH96ge8lA6UZtsEg2D+9nmec=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_rsa_uri_ecdsa_sig[] =
    "<r><Data Id=\"d\">x</Data><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><"
    "ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Canonical"
    "izationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-sha256\"></ds"
    ":SignatureMethod><ds:Reference URI=\"#d\"><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc"
    "#sha256\"></ds:DigestMethod><ds:DigestValue>hhgSxCt1fus03rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds:DigestVa"
    "lue></ds:Reference></ds:SignedInfo><ds:SignatureValue>T51d3CIxAGv5o+fvOTLqfMazi+1pXvtxk+MC0HE2f2/QZA"
    "K95T6vMQxwpIEAtqUIlj3K85jxxP9lv8ix6OPz9g==</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_hmac[] =
    "<r><Data Id=\"d\">x</Data><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><"
    "ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Canonical"
    "izationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#hmac-sha256\"></d"
    "s:SignatureMethod><ds:Reference URI=\"#d\"><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlen"
    "c#sha256\"></ds:DigestMethod><ds:DigestValue>hhgSxCt1fus03rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds:DigestV"
    "alue></ds:Reference></ds:SignedInfo><ds:SignatureValue>Hy+/x+LBClaMUzxe7yidaIM3OkK35EO0NFn8UGD6gyI=<"
    "/ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_cdata_split[] =
    "<r><Data Id=\"d\">a<![CDATA[&b]]>&lt;<![CDATA[c]]></Data><ds:Signature xmlns:ds=\"http://www.w3.org/200"
    "0/09/xmldsig#\"><ds:SignedInfo><ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xm"
    "l-c14n-20010315\"></ds:CanonicalizationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/0"
    "4/xmldsig-more#rsa-sha256\"></ds:SignatureMethod><ds:Reference URI=\"#d\"><ds:DigestMethod Algorithm=\"h"
    "ttp://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>VF5gT6f0QKj17EppeySR7zlcgV"
    "cel5wV/OlACRdMBRs=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>BdvQuyDgDBpVkbe"
    "yFBAJRLj3VLQiWleeR6yN85VCij5lGbjIvczTpiVtAVp9zuOuTQUgwHwbp8lzRg0BKDwbaCuQk/yvubxDjo4B3UXFmbEAO1mojpb"
    "iKkN7Dfk8jrA8yutgppRkxEkB1IJTeE9TdvvVbEzopLqHsDyMp4kyaoE=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_two_sigs[] =
    "<r><Data Id=\"d\">x</Data><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><"
    "ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Canonical"
    "izationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-sha256\"></ds"
    ":SignatureMethod><ds:Reference URI=\"#d\"><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc"
    "#sha256\"></ds:DigestMethod><ds:DigestValue>hhgSxCt1fus03rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds:DigestVa"
    "lue></ds:Reference></ds:SignedInfo><ds:SignatureValue>ya4IIcP0gT3qDLBpai3FvtxmtbA3acsUZi4DYTYr3rY03F"
    "FH5Te61Zvi2T8jl9OBZWCMY5h8Jazgez5oZuCn4FSVJMW7KcxW3UlcmkZ6jL02v77ou8AtghXJXCkVYCoI4fA5JQwYuPOPSrRZ9b"
    "3mH96ge8lA6UZtsEg2D+9nmec=</ds:SignatureValue></ds:Signature><ds:Signature xmlns:ds=\"http://www.w3.o"
    "rg/2000/09/xmldsig#\"><ds:SignedInfo><ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/"
    "REC-xml-c14n-20010315\"></ds:CanonicalizationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/"
    "2001/04/xmldsig-more#rsa-sha256\"></ds:SignatureMethod><ds:Reference URI=\"#d\"><ds:DigestMethod Algori"
    "thm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>hhgSxCt1fus03rcIcdax"
    "/Wtikc+3WeT5slcDxTLG+94=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>ya4IIcP0g"
    "T3qDLBpai3FvtxmtbA3acsUZi4DYTYr3rY03FFH5Te61Zvi2T8jl9OBZWCMY5h8Jazgez5oZuCn4FSVJMW7KcxW3UlcmkZ6jL02v"
    "77ou8AtghXJXCkVYCoI4fA5JQwYuPOPSrRZ9b3mH96ge8lA6UZtsEg2D+9nmec=</ds:SignatureValue></ds:Signature></"
    "r>"
    ;

static const char rv_sigs_17[] =
    "<r><Data Id=\"d\">x</Data><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><"
    "ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Canonical"
    "izationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-sha256\"></ds"
    ":SignatureMethod><ds:Reference URI=\"#d\"><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc"
    "#sha256\"></ds:DigestMethod><ds:DigestValue>hhgSxCt1fus03rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds:DigestVa"
    "lue></ds:Reference></ds:SignedInfo><ds:SignatureValue>ya4IIcP0gT3qDLBpai3FvtxmtbA3acsUZi4DYTYr3rY03F"
    "FH5Te61Zvi2T8jl9OBZWCMY5h8Jazgez5oZuCn4FSVJMW7KcxW3UlcmkZ6jL02v77ou8AtghXJXCkVYCoI4fA5JQwYuPOPSrRZ9b"
    "3mH96ge8lA6UZtsEg2D+9nmec=</ds:SignatureValue></ds:Signature><ds:Signature xmlns:ds=\"http://www.w3.o"
    "rg/2000/09/xmldsig#\"><ds:SignedInfo><ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/"
    "REC-xml-c14n-20010315\"></ds:CanonicalizationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/"
    "2001/04/xmldsig-more#rsa-sha256\"></ds:SignatureMethod><ds:Reference URI=\"#d\"><ds:DigestMethod Algori"
    "thm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>hhgSxCt1fus03rcIcdax"
    "/Wtikc+3WeT5slcDxTLG+94=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>ya4IIcP0g"
    "T3qDLBpai3FvtxmtbA3acsUZi4DYTYr3rY03FFH5Te61Zvi2T8jl9OBZWCMY5h8Jazgez5oZuCn4FSVJMW7KcxW3UlcmkZ6jL02v"
    "77ou8AtghXJXCkVYCoI4fA5JQwYuPOPSrRZ9b3mH96ge8lA6UZtsEg2D+9nmec=</ds:SignatureValue></ds:Signature><d"
    "s:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><ds:CanonicalizationMethod "
    "Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:CanonicalizationMethod><ds:Signatur"
    "eMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-sha256\"></ds:SignatureMethod><ds:Refer"
    "ence URI=\"#d\"><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod"
    "><ds:DigestValue>hhgSxCt1fus03rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds:DigestValue></ds:Reference></ds:Si"
    "gnedInfo><ds:SignatureValue>ya4IIcP0gT3qDLBpai3FvtxmtbA3acsUZi4DYTYr3rY03FFH5Te61Zvi2T8jl9OBZWCMY5h8"
    "Jazgez5oZuCn4FSVJMW7KcxW3UlcmkZ6jL02v77ou8AtghXJXCkVYCoI4fA5JQwYuPOPSrRZ9b3mH96ge8lA6UZtsEg2D+9nmec="
    "</ds:SignatureValue></ds:Signature><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:S"
    "ignedInfo><ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></d"
    "s:CanonicalizationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-s"
    "ha256\"></ds:SignatureMethod><ds:Reference URI=\"#d\"><ds:DigestMethod Algorithm=\"http://www.w3.org/200"
    "1/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>hhgSxCt1fus03rcIcdax/Wtikc+3WeT5slcDxTLG+94=</"
    "ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>ya4IIcP0gT3qDLBpai3FvtxmtbA3acsUZi4"
    "DYTYr3rY03FFH5Te61Zvi2T8jl9OBZWCMY5h8Jazgez5oZuCn4FSVJMW7KcxW3UlcmkZ6jL02v77ou8AtghXJXCkVYCoI4fA5JQw"
    "YuPOPSrRZ9b3mH96ge8lA6UZtsEg2D+9nmec=</ds:SignatureValue></ds:Signature><ds:Signature xmlns:ds=\"http"
    "://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><ds:CanonicalizationMethod Algorithm=\"http://www.w3.o"
    "rg/TR/2001/REC-xml-c14n-20010315\"></ds:CanonicalizationMethod><ds:SignatureMethod Algorithm=\"http://"
    "www.w3.org/2001/04/xmldsig-more#rsa-sha256\"></ds:SignatureMethod><ds:Reference URI=\"#d\"><ds:DigestMe"
    "thod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>hhgSxCt1f"
    "us03rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValu"
    "e>ya4IIcP0gT3qDLBpai3FvtxmtbA3acsUZi4DYTYr3rY03FFH5Te61Zvi2T8jl9OBZWCMY5h8Jazgez5oZuCn4FSVJMW7KcxW3U"
    "lcmkZ6jL02v77ou8AtghXJXCkVYCoI4fA5JQwYuPOPSrRZ9b3mH96ge8lA6UZtsEg2D+9nmec=</ds:SignatureValue></ds:S"
    "ignature><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><ds:Canonicaliza"
    "tionMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:CanonicalizationMethod><"
    "ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-sha256\"></ds:SignatureMetho"
    "d><ds:Reference URI=\"#d\"><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:D"
    "igestMethod><ds:DigestValue>hhgSxCt1fus03rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds:DigestValue></ds:Refere"
    "nce></ds:SignedInfo><ds:SignatureValue>ya4IIcP0gT3qDLBpai3FvtxmtbA3acsUZi4DYTYr3rY03FFH5Te61Zvi2T8jl"
    "9OBZWCMY5h8Jazgez5oZuCn4FSVJMW7KcxW3UlcmkZ6jL02v77ou8AtghXJXCkVYCoI4fA5JQwYuPOPSrRZ9b3mH96ge8lA6UZts"
    "Eg2D+9nmec=</ds:SignatureValue></ds:Signature><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmld"
    "sig#\"><ds:SignedInfo><ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20"
    "010315\"></ds:CanonicalizationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig"
    "-more#rsa-sha256\"></ds:SignatureMethod><ds:Reference URI=\"#d\"><ds:DigestMethod Algorithm=\"http://www"
    ".w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>hhgSxCt1fus03rcIcdax/Wtikc+3WeT5slc"
    "DxTLG+94=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>ya4IIcP0gT3qDLBpai3Fvtxm"
    "tbA3acsUZi4DYTYr3rY03FFH5Te61Zvi2T8jl9OBZWCMY5h8Jazgez5oZuCn4FSVJMW7KcxW3UlcmkZ6jL02v77ou8AtghXJXCkV"
    "YCoI4fA5JQwYuPOPSrRZ9b3mH96ge8lA6UZtsEg2D+9nmec=</ds:SignatureValue></ds:Signature><ds:Signature xml"
    "ns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><ds:CanonicalizationMethod Algorithm=\"http"
    "://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:CanonicalizationMethod><ds:SignatureMethod Algorit"
    "hm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-sha256\"></ds:SignatureMethod><ds:Reference URI=\"#d\"><"
    "ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValu"
    "e>hhgSxCt1fus03rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:Si"
    "gnatureValue>ya4IIcP0gT3qDLBpai3FvtxmtbA3acsUZi4DYTYr3rY03FFH5Te61Zvi2T8jl9OBZWCMY5h8Jazgez5oZuCn4FS"
    "VJMW7KcxW3UlcmkZ6jL02v77ou8AtghXJXCkVYCoI4fA5JQwYuPOPSrRZ9b3mH96ge8lA6UZtsEg2D+9nmec=</ds:SignatureV"
    "alue></ds:Signature><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><ds:C"
    "anonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Canonicalizat"
    "ionMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-sha256\"></ds:Sig"
    "natureMethod><ds:Reference URI=\"#d\"><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha"
    "256\"></ds:DigestMethod><ds:DigestValue>hhgSxCt1fus03rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds:DigestValue>"
    "</ds:Reference></ds:SignedInfo><ds:SignatureValue>ya4IIcP0gT3qDLBpai3FvtxmtbA3acsUZi4DYTYr3rY03FFH5T"
    "e61Zvi2T8jl9OBZWCMY5h8Jazgez5oZuCn4FSVJMW7KcxW3UlcmkZ6jL02v77ou8AtghXJXCkVYCoI4fA5JQwYuPOPSrRZ9b3mH9"
    "6ge8lA6UZtsEg2D+9nmec=</ds:SignatureValue></ds:Signature><ds:Signature xmlns:ds=\"http://www.w3.org/2"
    "000/09/xmldsig#\"><ds:SignedInfo><ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-"
    "xml-c14n-20010315\"></ds:CanonicalizationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001"
    "/04/xmldsig-more#rsa-sha256\"></ds:SignatureMethod><ds:Reference URI=\"#d\"><ds:DigestMethod Algorithm="
    "\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>hhgSxCt1fus03rcIcdax/Wti"
    "kc+3WeT5slcDxTLG+94=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>ya4IIcP0gT3qD"
    "LBpai3FvtxmtbA3acsUZi4DYTYr3rY03FFH5Te61Zvi2T8jl9OBZWCMY5h8Jazgez5oZuCn4FSVJMW7KcxW3UlcmkZ6jL02v77ou"
    "8AtghXJXCkVYCoI4fA5JQwYuPOPSrRZ9b3mH96ge8lA6UZtsEg2D+9nmec=</ds:SignatureValue></ds:Signature><ds:Si"
    "gnature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><ds:CanonicalizationMethod Algo"
    "rithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:CanonicalizationMethod><ds:SignatureMet"
    "hod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-sha256\"></ds:SignatureMethod><ds:Reference"
    " URI=\"#d\"><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds"
    ":DigestValue>hhgSxCt1fus03rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds:DigestValue></ds:Reference></ds:Signed"
    "Info><ds:SignatureValue>ya4IIcP0gT3qDLBpai3FvtxmtbA3acsUZi4DYTYr3rY03FFH5Te61Zvi2T8jl9OBZWCMY5h8Jazg"
    "ez5oZuCn4FSVJMW7KcxW3UlcmkZ6jL02v77ou8AtghXJXCkVYCoI4fA5JQwYuPOPSrRZ9b3mH96ge8lA6UZtsEg2D+9nmec=</ds"
    ":SignatureValue></ds:Signature><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:Signe"
    "dInfo><ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Ca"
    "nonicalizationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-sha25"
    "6\"></ds:SignatureMethod><ds:Reference URI=\"#d\"><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04"
    "/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>hhgSxCt1fus03rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds:D"
    "igestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>ya4IIcP0gT3qDLBpai3FvtxmtbA3acsUZi4DYTY"
    "r3rY03FFH5Te61Zvi2T8jl9OBZWCMY5h8Jazgez5oZuCn4FSVJMW7KcxW3UlcmkZ6jL02v77ou8AtghXJXCkVYCoI4fA5JQwYuPO"
    "PSrRZ9b3mH96ge8lA6UZtsEg2D+9nmec=</ds:SignatureValue></ds:Signature><ds:Signature xmlns:ds=\"http://w"
    "ww.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/T"
    "R/2001/REC-xml-c14n-20010315\"></ds:CanonicalizationMethod><ds:SignatureMethod Algorithm=\"http://www."
    "w3.org/2001/04/xmldsig-more#rsa-sha256\"></ds:SignatureMethod><ds:Reference URI=\"#d\"><ds:DigestMethod"
    " Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>hhgSxCt1fus03"
    "rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>ya"
    "4IIcP0gT3qDLBpai3FvtxmtbA3acsUZi4DYTYr3rY03FFH5Te61Zvi2T8jl9OBZWCMY5h8Jazgez5oZuCn4FSVJMW7KcxW3Ulcmk"
    "Z6jL02v77ou8AtghXJXCkVYCoI4fA5JQwYuPOPSrRZ9b3mH96ge8lA6UZtsEg2D+9nmec=</ds:SignatureValue></ds:Signa"
    "ture><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><ds:Canonicalization"
    "Method Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:CanonicalizationMethod><ds:S"
    "ignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-sha256\"></ds:SignatureMethod><d"
    "s:Reference URI=\"#d\"><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:Diges"
    "tMethod><ds:DigestValue>hhgSxCt1fus03rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds:DigestValue></ds:Reference>"
    "</ds:SignedInfo><ds:SignatureValue>ya4IIcP0gT3qDLBpai3FvtxmtbA3acsUZi4DYTYr3rY03FFH5Te61Zvi2T8jl9OBZ"
    "WCMY5h8Jazgez5oZuCn4FSVJMW7KcxW3UlcmkZ6jL02v77ou8AtghXJXCkVYCoI4fA5JQwYuPOPSrRZ9b3mH96ge8lA6UZtsEg2D"
    "+9nmec=</ds:SignatureValue></ds:Signature><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#"
    "\"><ds:SignedInfo><ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-200103"
    "15\"></ds:CanonicalizationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-mor"
    "e#rsa-sha256\"></ds:SignatureMethod><ds:Reference URI=\"#d\"><ds:DigestMethod Algorithm=\"http://www.w3."
    "org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>hhgSxCt1fus03rcIcdax/Wtikc+3WeT5slcDxTL"
    "G+94=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>ya4IIcP0gT3qDLBpai3FvtxmtbA3"
    "acsUZi4DYTYr3rY03FFH5Te61Zvi2T8jl9OBZWCMY5h8Jazgez5oZuCn4FSVJMW7KcxW3UlcmkZ6jL02v77ou8AtghXJXCkVYCoI"
    "4fA5JQwYuPOPSrRZ9b3mH96ge8lA6UZtsEg2D+9nmec=</ds:SignatureValue></ds:Signature><ds:Signature xmlns:d"
    "s=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><ds:CanonicalizationMethod Algorithm=\"http://w"
    "ww.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:CanonicalizationMethod><ds:SignatureMethod Algorithm=\""
    "http://www.w3.org/2001/04/xmldsig-more#rsa-sha256\"></ds:SignatureMethod><ds:Reference URI=\"#d\"><ds:D"
    "igestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>hh"
    "gSxCt1fus03rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:Signat"
    "ureValue>ya4IIcP0gT3qDLBpai3FvtxmtbA3acsUZi4DYTYr3rY03FFH5Te61Zvi2T8jl9OBZWCMY5h8Jazgez5oZuCn4FSVJMW"
    "7KcxW3UlcmkZ6jL02v77ou8AtghXJXCkVYCoI4fA5JQwYuPOPSrRZ9b3mH96ge8lA6UZtsEg2D+9nmec=</ds:SignatureValue"
    "></ds:Signature><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><ds:Canon"
    "icalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:CanonicalizationM"
    "ethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-sha256\"></ds:Signatu"
    "reMethod><ds:Reference URI=\"#d\"><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\""
    "></ds:DigestMethod><ds:DigestValue>hhgSxCt1fus03rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds:DigestValue></ds"
    ":Reference></ds:SignedInfo><ds:SignatureValue>ya4IIcP0gT3qDLBpai3FvtxmtbA3acsUZi4DYTYr3rY03FFH5Te61Z"
    "vi2T8jl9OBZWCMY5h8Jazgez5oZuCn4FSVJMW7KcxW3UlcmkZ6jL02v77ou8AtghXJXCkVYCoI4fA5JQwYuPOPSrRZ9b3mH96ge8"
    "lA6UZtsEg2D+9nmec=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_hmac_len_256[] =
    "<r><Data Id=\"d\">x</Data><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><"
    "ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Canonical"
    "izationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#hmac-sha256\"><ds"
    ":HMACOutputLength>256</ds:HMACOutputLength></ds:SignatureMethod><ds:Reference URI=\"#d\"><ds:DigestMet"
    "hod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>hhgSxCt1fu"
    "s03rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue"
    ">ZIDDyrJ/PmU/Lj6/nARSshc7RIUqmB6obgfj6ncczt8=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_hmac_len_128_trunc[] =
    "<r><Data Id=\"d\">x</Data><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><"
    "ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Canonical"
    "izationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#hmac-sha256\"><ds"
    ":HMACOutputLength>128</ds:HMACOutputLength></ds:SignatureMethod><ds:Reference URI=\"#d\"><ds:DigestMet"
    "hod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>hhgSxCt1fu"
    "s03rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue"
    ">nxLATqf0BPu2xscQwk2msw==</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_hmac_len_128_full[] =
    "<r><Data Id=\"d\">x</Data><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><"
    "ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Canonical"
    "izationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#hmac-sha256\"><ds"
    ":HMACOutputLength>128</ds:HMACOutputLength></ds:SignatureMethod><ds:Reference URI=\"#d\"><ds:DigestMet"
    "hod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>hhgSxCt1fu"
    "s03rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue"
    ">nxLATqf0BPu2xscQwk2ms35OsJzRgHJ8VDzDLWHFDUw=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_hmac_len_160_trunc[] =
    "<r><Data Id=\"d\">x</Data><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><"
    "ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Canonical"
    "izationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#hmac-sha256\"><ds"
    ":HMACOutputLength>160</ds:HMACOutputLength></ds:SignatureMethod><ds:Reference URI=\"#d\"><ds:DigestMet"
    "hod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>hhgSxCt1fu"
    "s03rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue"
    ">4ngVzYmGg5KWa7ENiYs7O+xtIXk=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_hmac_len_80_trunc[] =
    "<r><Data Id=\"d\">x</Data><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><"
    "ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Canonical"
    "izationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#hmac-sha256\"><ds"
    ":HMACOutputLength>80</ds:HMACOutputLength></ds:SignatureMethod><ds:Reference URI=\"#d\"><ds:DigestMeth"
    "od Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>hhgSxCt1fus"
    "03rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>"
    "cujx2P09anAcSQ==</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_hmac_len_8_full[] =
    "<r><Data Id=\"d\">x</Data><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><"
    "ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Canonical"
    "izationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#hmac-sha256\"><ds"
    ":HMACOutputLength>8</ds:HMACOutputLength></ds:SignatureMethod><ds:Reference URI=\"#d\"><ds:DigestMetho"
    "d Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>hhgSxCt1fus0"
    "3rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>S"
    "fuMW8LmueWmRFtPtvZeBLnMSMpMa1TRBqUgXuOuRJY=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_hmac_len_0_full[] =
    "<r><Data Id=\"d\">x</Data><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><"
    "ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Canonical"
    "izationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#hmac-sha256\"><ds"
    ":HMACOutputLength>0</ds:HMACOutputLength></ds:SignatureMethod><ds:Reference URI=\"#d\"><ds:DigestMetho"
    "d Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>hhgSxCt1fus0"
    "3rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>0"
    "HfrsX0E5RtY9BZ5AeKMTigK3UnrNDNSY7lp5NKq688=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_xmllang_on[] =
    "<r><x Id=\"p\" xml:lang=\"en\">v</x><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:Sign"
    "edInfo><ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:C"
    "anonicalizationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-sha2"
    "56\"></ds:SignatureMethod><ds:Reference URI=\"#p\"><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/0"
    "4/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>22CiL6Pb9GZVF1OEgf6Ef0AMGcujWTuhkMtEgddHsIw=</ds:"
    "DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>nc7GCj6I6XLoU1n4WI8v8LFMrW/x94rOu7SHTI"
    "GmzxixEo9/VmA22JJiSNZiobZPrqeezajeDr+jZq8gVFXE2diW/6BeTsnAlE3qgMnso7HicEr5cearlD0pi8/0RCbTGCuuwtbBDN"
    "ad6JJ2RO9k2OF216pLQb4Xc0ivQIcupCc=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_xmlspace_child[] =
    "<r><x Id=\"p\"><c xml:space=\"preserve\">v</c></x><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmld"
    "sig#\"><ds:SignedInfo><ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20"
    "010315\"></ds:CanonicalizationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig"
    "-more#rsa-sha256\"></ds:SignatureMethod><ds:Reference URI=\"#p\"><ds:DigestMethod Algorithm=\"http://www"
    ".w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>KXfesPgbV22dseU3pUMl+K48qL0mVMdiQJU"
    "Aozs1KIQ=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>ooFK82czPeUCNPN/kjU459A2"
    "l0Do9HOeCC2TmEyEhxtvZ/8lT/PEuUoZIPW7Xq7Gw8cMG1ZeJYqQxkMGQS7fshPqQ2ETijf0Gwvk9UDb6Lqy8o9P+40g/FKCUBrk"
    "AHDafSFsZVHfvqzPYMfPC8sIhDRtmHdwp6P7aQN+GidXZt4=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_inherit_yes[] =
    "<r><w xml:lang=\"en\"><x Id=\"p\">v</x></w><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><"
    "ds:SignedInfo><ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\""
    "></ds:CanonicalizationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#r"
    "sa-sha256\"></ds:SignatureMethod><ds:Reference URI=\"#p\"><ds:DigestMethod Algorithm=\"http://www.w3.org"
    "/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>22CiL6Pb9GZVF1OEgf6Ef0AMGcujWTuhkMtEgddHsI"
    "w=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>nc7GCj6I6XLoU1n4WI8v8LFMrW/x94r"
    "Ou7SHTIGmzxixEo9/VmA22JJiSNZiobZPrqeezajeDr+jZq8gVFXE2diW/6BeTsnAlE3qgMnso7HicEr5cearlD0pi8/0RCbTGCu"
    "uwtbBDNad6JJ2RO9k2OF216pLQb4Xc0ivQIcupCc=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_id_xml_and_Id[] =
    "<r><x Id=\"p\" xml:id=\"p\">v</x><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedI"
    "nfo><ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Cano"
    "nicalizationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-sha256\""
    "></ds:SignatureMethod><ds:Reference URI=\"#p\"><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/x"
    "mlenc#sha256\"></ds:DigestMethod><ds:DigestValue>ai+NdSDWGjKSM6ev6qYZybl2s1VI2rH/273bMF4EbQA=</ds:Dig"
    "estValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>fVFk0vPJxiM+dqfN2h1TuVzUP1pvz4kUEDJ0r7d7Z"
    "YLeL6yRbwA1cD/gf9ueyheTFhx/tfYDH25SS49WvAPtpN9Sl93Q6F6Rr1HVgzNTqkMYfQw6y3zdc5qOtjgBesIq0RSTXaWP+6w7n"
    "KGqCI2Gcb+1RpnxJzwAT+iCbsGMArc=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_empty_digest[] =
    "<r><Data Id=\"d\">x</Data><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><"
    "ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Canonical"
    "izationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-sha256\"></ds"
    ":SignatureMethod><ds:Reference URI=\"#d\"><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc"
    "#sha256\"></ds:DigestMethod><ds:DigestValue></ds:DigestValue></ds:Reference></ds:SignedInfo><ds:Signa"
    "tureValue>ya4IIcP0gT3qDLBpai3FvtxmtbA3acsUZi4DYTYr3rY03FFH5Te61Zvi2T8jl9OBZWCMY5h8Jazgez5oZuCn4FSVJM"
    "W7KcxW3UlcmkZ6jL02v77ou8AtghXJXCkVYCoI4fA5JQwYuPOPSrRZ9b3mH96ge8lA6UZtsEg2D+9nmec=</ds:SignatureValu"
    "e></ds:Signature></r>"
    ;

static const char rv_hmac_empty_tag[] =
    "<r><Data Id=\"d\">x</Data><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><"
    "ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Canonical"
    "izationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#hmac-sha256\"></d"
    "s:SignatureMethod><ds:Reference URI=\"#d\"><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlen"
    "c#sha256\"></ds:DigestMethod><ds:DigestValue>hhgSxCt1fus03rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds:DigestV"
    "alue></ds:Reference></ds:SignedInfo><ds:SignatureValue></ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_hmac_len_neg[] =
    "<r><Data Id=\"d\">x</Data><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><"
    "ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Canonical"
    "izationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#hmac-sha256\"><ds"
    ":HMACOutputLength>-1</ds:HMACOutputLength></ds:SignatureMethod><ds:Reference URI=\"#d\"><ds:DigestMeth"
    "od Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>hhgSxCt1fus"
    "03rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>"
    "7yCTX5CLVUenXhmY6VXvsraDUXsWqaooUuzB7H4nzpo=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_hmac_len_text[] =
    "<r><Data Id=\"d\">x</Data><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><"
    "ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Canonical"
    "izationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#hmac-sha256\"><ds"
    ":HMACOutputLength>abc</ds:HMACOutputLength></ds:SignatureMethod><ds:Reference URI=\"#d\"><ds:DigestMet"
    "hod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>hhgSxCt1fu"
    "s03rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue"
    ">Uesd3faFHOl47vK/aeJlTR5CquIfjAZ3w5rkWy0KFbE=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_hmac_len_huge[] =
    "<r><Data Id=\"d\">x</Data><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><"
    "ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Canonical"
    "izationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#hmac-sha256\"><ds"
    ":HMACOutputLength>99999</ds:HMACOutputLength></ds:SignatureMethod><ds:Reference URI=\"#d\"><ds:DigestM"
    "ethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>hhgSxCt1"
    "fus03rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureVal"
    "ue>9MVSq/hQe9bFKAsBYUMutL8ccoGVwp5WIjdCnrpJzw4=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_hmac_len_max[] =
    "<r><Data Id=\"d\">x</Data><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><"
    "ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Canonical"
    "izationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#hmac-sha256\"><ds"
    ":HMACOutputLength>4294967295</ds:HMACOutputLength></ds:SignatureMethod><ds:Reference URI=\"#d\"><ds:Di"
    "gestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>hhg"
    "SxCt1fus03rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:Signatu"
    "reValue>FyngYGTbtU4gQTZt7XCPams5CvpIOgVsgSJPJfQXyR0=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_hmac_len_over[] =
    "<r><Data Id=\"d\">x</Data><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><"
    "ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Canonical"
    "izationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#hmac-sha256\"><ds"
    ":HMACOutputLength>4294967296</ds:HMACOutputLength></ds:SignatureMethod><ds:Reference URI=\"#d\"><ds:Di"
    "gestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>hhg"
    "SxCt1fus03rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:Signatu"
    "reValue>FemgPAdq62sYkcfmv+jlprZfrrqc4jcENZPbqSP7B8k=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_hmac_len_space[] =
    "<r><Data Id=\"d\">x</Data><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><"
    "ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Canonical"
    "izationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#hmac-sha256\"><ds"
    ":HMACOutputLength> 128 </ds:HMACOutputLength></ds:SignatureMethod><ds:Reference URI=\"#d\"><ds:DigestM"
    "ethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>hhgSxCt1"
    "fus03rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureVal"
    "ue>o017g6NSn+7AldC8kSWPwGTlvdnwidPY55SzgL7H24Y=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_hmac_len_plus[] =
    "<r><Data Id=\"d\">x</Data><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><"
    "ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Canonical"
    "izationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#hmac-sha256\"><ds"
    ":HMACOutputLength>+128</ds:HMACOutputLength></ds:SignatureMethod><ds:Reference URI=\"#d\"><ds:DigestMe"
    "thod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>hhgSxCt1f"
    "us03rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValu"
    "e>Hu8eOTFvL3M1s7FIMRnfJvrBzAejVlQ5o6UQcBq65RA=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_hmac_len_empty[] =
    "<r><Data Id=\"d\">x</Data><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><"
    "ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Canonical"
    "izationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#hmac-sha256\"><ds"
    ":HMACOutputLength></ds:HMACOutputLength></ds:SignatureMethod><ds:Reference URI=\"#d\"><ds:DigestMethod"
    " Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>hhgSxCt1fus03"
    "rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>bt"
    "UdKPu4JdUsUodOOWmzRwJavx+vWA/i2cdUVUMpZu0=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_hmac_len_zero_lead[] =
    "<r><Data Id=\"d\">x</Data><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><"
    "ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Canonical"
    "izationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#hmac-sha256\"><ds"
    ":HMACOutputLength>0128</ds:HMACOutputLength></ds:SignatureMethod><ds:Reference URI=\"#d\"><ds:DigestMe"
    "thod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>hhgSxCt1f"
    "us03rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValu"
    "e>IpTmmAZARaF0wzV0NC6T5rdS2jkg08Cg03uozICPCi4=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_hmac_len_big64[] =
    "<r><Data Id=\"d\">x</Data><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><"
    "ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Canonical"
    "izationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#hmac-sha256\"><ds"
    ":HMACOutputLength>18446744073709551616</ds:HMACOutputLength></ds:SignatureMethod><ds:Reference URI=\""
    "#d\"><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:Diges"
    "tValue>hhgSxCt1fus03rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds:DigestValue></ds:Reference></ds:SignedInfo><"
    "ds:SignatureValue>bf2ZnQNbE5Jf1lIvAhxMXEO3h/p1vRw9KOFVIRCL5ds=</ds:SignatureValue></ds:Signature></r"
    ">"
    ;

static const char rv_hmac_len_i64max1[] =
    "<r><Data Id=\"d\">x</Data><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><"
    "ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Canonical"
    "izationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#hmac-sha256\"><ds"
    ":HMACOutputLength>9223372036854775808</ds:HMACOutputLength></ds:SignatureMethod><ds:Reference URI=\"#"
    "d\"><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:Digest"
    "Value>hhgSxCt1fus03rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds:DigestValue></ds:Reference></ds:SignedInfo><d"
    "s:SignatureValue>meV7TImlz6J9JlD75eJEEDbMi38KFd3jqdVI/efHBl8=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_hmac_len_neg0[] =
    "<r><Data Id=\"d\">x</Data><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><"
    "ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Canonical"
    "izationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#hmac-sha256\"><ds"
    ":HMACOutputLength>-0</ds:HMACOutputLength></ds:SignatureMethod><ds:Reference URI=\"#d\"><ds:DigestMeth"
    "od Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>hhgSxCt1fus"
    "03rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>"
    "a+5ZHXE4zn0BZLU7s9mu6knO2SNWcewb01IeSAZnc+k=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_hmac_len_u64max[] =
    "<r><Data Id=\"d\">x</Data><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><"
    "ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Canonical"
    "izationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#hmac-sha256\"><ds"
    ":HMACOutputLength>18446744073709551615</ds:HMACOutputLength></ds:SignatureMethod><ds:Reference URI=\""
    "#d\"><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:Diges"
    "tValue>hhgSxCt1fus03rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds:DigestValue></ds:Reference></ds:SignedInfo><"
    "ds:SignatureValue>4QHvLwKvO+YUfw7JSJ267Cehr+ib0eCBtQjANBMjds8=</ds:SignatureValue></ds:Signature></r"
    ">"
    ;

static const char rv_hmac_len_tab[] =
    "<r><Data Id=\"d\">x</Data><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><"
    "ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Canonical"
    "izationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#hmac-sha256\"><ds"
    ":HMACOutputLength>&#9;64&#10;</ds:HMACOutputLength></ds:SignatureMethod><ds:Reference URI=\"#d\"><ds:D"
    "igestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>hh"
    "gSxCt1fus03rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:Signat"
    "ureValue>4CcZ5u+oab8dAcTHNiHkORHNjDXJ8w6Iah2aeuZV6+4=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_c14n11c_signedinfo[] =
    "<r><Data Id=\"d\">x</Data><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><"
    "ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/2006/12/xml-c14n11#WithComments\"></ds:Canonic"
    "alizationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-sha256\"></"
    "ds:SignatureMethod><ds:Reference URI=\"#d\"><ds:Transforms><ds:Transform Algorithm=\"http://www.w3.org/"
    "TR/2001/REC-xml-c14n-20010315\"></ds:Transform></ds:Transforms><ds:DigestMethod Algorithm=\"http://www"
    ".w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>hhgSxCt1fus03rcIcdax/Wtikc+3WeT5slc"
    "DxTLG+94=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>PEoOPgSBP1QIrNF+INArr0a3"
    "+6vlyw11dJLqiOzJ4UdcIcLrB4eAy1FBl89DiZunRyT4BvBRos1ePNuzJ+xRQSJr/aMvQbZipLOWVmNC3pSqX+wK0ReIn5PJnOxB"
    "Du0DhAEq2LwAyLu4MbaPX/BaTGeYs6Q4nuYeG+DflhuDl64=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_c14n11c_transform[] =
    "<r><Data Id=\"d\">x</Data><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><"
    "ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Canonical"
    "izationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-sha256\"></ds"
    ":SignatureMethod><ds:Reference URI=\"#d\"><ds:Transforms><ds:Transform Algorithm=\"http://www.w3.org/20"
    "06/12/xml-c14n11#WithComments\"></ds:Transform></ds:Transforms><ds:DigestMethod Algorithm=\"http://www"
    ".w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>hhgSxCt1fus03rcIcdax/Wtikc+3WeT5slc"
    "DxTLG+94=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>lbylwEvseNPAt2lf7IS03xWw"
    "bqtMT7I5UzD4CX78s4R9727Oaoix4go6goRDFnTX5Zrt8sW5btLOMe6u/yYX5Tf9QlMUKJ0CZbC4RNjPjk2NYZzqIcI+r//79/VY"
    "IxT8zW3U9+iXJrBDhMYHzIe7fvHLjHB8ZrlzFEAlDqYM4ps=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_id_value_case[] =
    "<r><x Id=\"p\">v</x><y Id=\"P\">w</y><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:Sig"
    "nedInfo><ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:"
    "CanonicalizationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-sha"
    "256\"></ds:SignatureMethod><ds:Reference URI=\"#p\"><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/"
    "04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>HKzWjYSfW6Q4W8DL+Oy33kfvJ1hjbflg/mtToVtUuqc=</ds"
    ":DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>aMXa6rYZ6Q7YbbiMSfvunrBi9AMWAhgqdvMXI"
    "4p1LVGQVxuOP7z7axViSvkhAlHSnibFEU53uQrlEViOswtvLDW/LwGEDuzikyBdqmwog28tY2d5QqTEzXt/u8GPxr80KBw1hWtOb"
    "2pX6hDSZHKmExW0WVIV14YnoW1g5iDIJtU=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_id_same_then_third[] =
    "<r><x Id=\"p\" ID=\"p\">v</x><y id=\"p\">w</y><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\">"
    "<ds:SignedInfo><ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315"
    "\"></ds:CanonicalizationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#"
    "rsa-sha256\"></ds:SignatureMethod><ds:Reference URI=\"#p\"><ds:DigestMethod Algorithm=\"http://www.w3.or"
    "g/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>/Vo42PvIy7OODLRimQCUsdrXkGJtLbd19Qo+uhpZJ"
    "no=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>uqOB3rA7xjbQQsfwKkMBu6iQbh9RW3"
    "8S9Ha5gh4G5CpwtkvE/qVYX20DmWtF6T2L3qUqBTmeLUZGDizZ3jp2oF7nhxzK4/pS/DRFRGZXpgotUXM106BgprZ9FGsmybj2mQ"
    "eFSj3iL/iY6QvsH2RM0XsTnfxOK7BkLl5j7krIXVA=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_hmac_first_byte[] =
    "<r><Data Id=\"d\">x</Data><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><"
    "ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Canonical"
    "izationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#hmac-sha256\"></d"
    "s:SignatureMethod><ds:Reference URI=\"#d\"><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlen"
    "c#sha256\"></ds:DigestMethod><ds:DigestValue>hhgSxCt1fus03rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds:DigestV"
    "alue></ds:Reference></ds:SignedInfo><ds:SignatureValue>Hi+/x+LBClaMUzxe7yidaIM3OkK35EO0NFn8UGD6gyI=<"
    "/ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_hmac_last_byte[] =
    "<r><Data Id=\"d\">x</Data><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><"
    "ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Canonical"
    "izationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#hmac-sha256\"></d"
    "s:SignatureMethod><ds:Reference URI=\"#d\"><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlen"
    "c#sha256\"></ds:DigestMethod><ds:DigestValue>hhgSxCt1fus03rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds:DigestV"
    "alue></ds:Reference></ds:SignedInfo><ds:SignatureValue>Hy+/x+LBClaMUzxe7yidaIM3OkK35EO0NFn8UGD6gyM=<"
    "/ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_hmac_one_byte_tag[] =
    "<r><Data Id=\"d\">x</Data><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><"
    "ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Canonical"
    "izationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#hmac-sha256\"></d"
    "s:SignatureMethod><ds:Reference URI=\"#d\"><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlen"
    "c#sha256\"></ds:DigestMethod><ds:DigestValue>hhgSxCt1fus03rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds:DigestV"
    "alue></ds:Reference></ds:SignedInfo><ds:SignatureValue>Hw==</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_sigs_16[] =
    "<r><Data Id=\"d\">x</Data><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><"
    "ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Canonical"
    "izationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-sha256\"></ds"
    ":SignatureMethod><ds:Reference URI=\"#d\"><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc"
    "#sha256\"></ds:DigestMethod><ds:DigestValue>hhgSxCt1fus03rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds:DigestVa"
    "lue></ds:Reference></ds:SignedInfo><ds:SignatureValue>ya4IIcP0gT3qDLBpai3FvtxmtbA3acsUZi4DYTYr3rY03F"
    "FH5Te61Zvi2T8jl9OBZWCMY5h8Jazgez5oZuCn4FSVJMW7KcxW3UlcmkZ6jL02v77ou8AtghXJXCkVYCoI4fA5JQwYuPOPSrRZ9b"
    "3mH96ge8lA6UZtsEg2D+9nmec=</ds:SignatureValue></ds:Signature><ds:Signature xmlns:ds=\"http://www.w3.o"
    "rg/2000/09/xmldsig#\"><ds:SignedInfo><ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/"
    "REC-xml-c14n-20010315\"></ds:CanonicalizationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/"
    "2001/04/xmldsig-more#rsa-sha256\"></ds:SignatureMethod><ds:Reference URI=\"#d\"><ds:DigestMethod Algori"
    "thm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>hhgSxCt1fus03rcIcdax"
    "/Wtikc+3WeT5slcDxTLG+94=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>ya4IIcP0g"
    "T3qDLBpai3FvtxmtbA3acsUZi4DYTYr3rY03FFH5Te61Zvi2T8jl9OBZWCMY5h8Jazgez5oZuCn4FSVJMW7KcxW3UlcmkZ6jL02v"
    "77ou8AtghXJXCkVYCoI4fA5JQwYuPOPSrRZ9b3mH96ge8lA6UZtsEg2D+9nmec=</ds:SignatureValue></ds:Signature><d"
    "s:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><ds:CanonicalizationMethod "
    "Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:CanonicalizationMethod><ds:Signatur"
    "eMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-sha256\"></ds:SignatureMethod><ds:Refer"
    "ence URI=\"#d\"><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod"
    "><ds:DigestValue>hhgSxCt1fus03rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds:DigestValue></ds:Reference></ds:Si"
    "gnedInfo><ds:SignatureValue>ya4IIcP0gT3qDLBpai3FvtxmtbA3acsUZi4DYTYr3rY03FFH5Te61Zvi2T8jl9OBZWCMY5h8"
    "Jazgez5oZuCn4FSVJMW7KcxW3UlcmkZ6jL02v77ou8AtghXJXCkVYCoI4fA5JQwYuPOPSrRZ9b3mH96ge8lA6UZtsEg2D+9nmec="
    "</ds:SignatureValue></ds:Signature><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:S"
    "ignedInfo><ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></d"
    "s:CanonicalizationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-s"
    "ha256\"></ds:SignatureMethod><ds:Reference URI=\"#d\"><ds:DigestMethod Algorithm=\"http://www.w3.org/200"
    "1/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>hhgSxCt1fus03rcIcdax/Wtikc+3WeT5slcDxTLG+94=</"
    "ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>ya4IIcP0gT3qDLBpai3FvtxmtbA3acsUZi4"
    "DYTYr3rY03FFH5Te61Zvi2T8jl9OBZWCMY5h8Jazgez5oZuCn4FSVJMW7KcxW3UlcmkZ6jL02v77ou8AtghXJXCkVYCoI4fA5JQw"
    "YuPOPSrRZ9b3mH96ge8lA6UZtsEg2D+9nmec=</ds:SignatureValue></ds:Signature><ds:Signature xmlns:ds=\"http"
    "://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><ds:CanonicalizationMethod Algorithm=\"http://www.w3.o"
    "rg/TR/2001/REC-xml-c14n-20010315\"></ds:CanonicalizationMethod><ds:SignatureMethod Algorithm=\"http://"
    "www.w3.org/2001/04/xmldsig-more#rsa-sha256\"></ds:SignatureMethod><ds:Reference URI=\"#d\"><ds:DigestMe"
    "thod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>hhgSxCt1f"
    "us03rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValu"
    "e>ya4IIcP0gT3qDLBpai3FvtxmtbA3acsUZi4DYTYr3rY03FFH5Te61Zvi2T8jl9OBZWCMY5h8Jazgez5oZuCn4FSVJMW7KcxW3U"
    "lcmkZ6jL02v77ou8AtghXJXCkVYCoI4fA5JQwYuPOPSrRZ9b3mH96ge8lA6UZtsEg2D+9nmec=</ds:SignatureValue></ds:S"
    "ignature><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><ds:Canonicaliza"
    "tionMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:CanonicalizationMethod><"
    "ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-sha256\"></ds:SignatureMetho"
    "d><ds:Reference URI=\"#d\"><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:D"
    "igestMethod><ds:DigestValue>hhgSxCt1fus03rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds:DigestValue></ds:Refere"
    "nce></ds:SignedInfo><ds:SignatureValue>ya4IIcP0gT3qDLBpai3FvtxmtbA3acsUZi4DYTYr3rY03FFH5Te61Zvi2T8jl"
    "9OBZWCMY5h8Jazgez5oZuCn4FSVJMW7KcxW3UlcmkZ6jL02v77ou8AtghXJXCkVYCoI4fA5JQwYuPOPSrRZ9b3mH96ge8lA6UZts"
    "Eg2D+9nmec=</ds:SignatureValue></ds:Signature><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmld"
    "sig#\"><ds:SignedInfo><ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20"
    "010315\"></ds:CanonicalizationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig"
    "-more#rsa-sha256\"></ds:SignatureMethod><ds:Reference URI=\"#d\"><ds:DigestMethod Algorithm=\"http://www"
    ".w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>hhgSxCt1fus03rcIcdax/Wtikc+3WeT5slc"
    "DxTLG+94=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>ya4IIcP0gT3qDLBpai3Fvtxm"
    "tbA3acsUZi4DYTYr3rY03FFH5Te61Zvi2T8jl9OBZWCMY5h8Jazgez5oZuCn4FSVJMW7KcxW3UlcmkZ6jL02v77ou8AtghXJXCkV"
    "YCoI4fA5JQwYuPOPSrRZ9b3mH96ge8lA6UZtsEg2D+9nmec=</ds:SignatureValue></ds:Signature><ds:Signature xml"
    "ns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><ds:CanonicalizationMethod Algorithm=\"http"
    "://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:CanonicalizationMethod><ds:SignatureMethod Algorit"
    "hm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-sha256\"></ds:SignatureMethod><ds:Reference URI=\"#d\"><"
    "ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValu"
    "e>hhgSxCt1fus03rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:Si"
    "gnatureValue>ya4IIcP0gT3qDLBpai3FvtxmtbA3acsUZi4DYTYr3rY03FFH5Te61Zvi2T8jl9OBZWCMY5h8Jazgez5oZuCn4FS"
    "VJMW7KcxW3UlcmkZ6jL02v77ou8AtghXJXCkVYCoI4fA5JQwYuPOPSrRZ9b3mH96ge8lA6UZtsEg2D+9nmec=</ds:SignatureV"
    "alue></ds:Signature><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><ds:C"
    "anonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Canonicalizat"
    "ionMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-sha256\"></ds:Sig"
    "natureMethod><ds:Reference URI=\"#d\"><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha"
    "256\"></ds:DigestMethod><ds:DigestValue>hhgSxCt1fus03rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds:DigestValue>"
    "</ds:Reference></ds:SignedInfo><ds:SignatureValue>ya4IIcP0gT3qDLBpai3FvtxmtbA3acsUZi4DYTYr3rY03FFH5T"
    "e61Zvi2T8jl9OBZWCMY5h8Jazgez5oZuCn4FSVJMW7KcxW3UlcmkZ6jL02v77ou8AtghXJXCkVYCoI4fA5JQwYuPOPSrRZ9b3mH9"
    "6ge8lA6UZtsEg2D+9nmec=</ds:SignatureValue></ds:Signature><ds:Signature xmlns:ds=\"http://www.w3.org/2"
    "000/09/xmldsig#\"><ds:SignedInfo><ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-"
    "xml-c14n-20010315\"></ds:CanonicalizationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001"
    "/04/xmldsig-more#rsa-sha256\"></ds:SignatureMethod><ds:Reference URI=\"#d\"><ds:DigestMethod Algorithm="
    "\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>hhgSxCt1fus03rcIcdax/Wti"
    "kc+3WeT5slcDxTLG+94=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>ya4IIcP0gT3qD"
    "LBpai3FvtxmtbA3acsUZi4DYTYr3rY03FFH5Te61Zvi2T8jl9OBZWCMY5h8Jazgez5oZuCn4FSVJMW7KcxW3UlcmkZ6jL02v77ou"
    "8AtghXJXCkVYCoI4fA5JQwYuPOPSrRZ9b3mH96ge8lA6UZtsEg2D+9nmec=</ds:SignatureValue></ds:Signature><ds:Si"
    "gnature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><ds:CanonicalizationMethod Algo"
    "rithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:CanonicalizationMethod><ds:SignatureMet"
    "hod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-sha256\"></ds:SignatureMethod><ds:Reference"
    " URI=\"#d\"><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds"
    ":DigestValue>hhgSxCt1fus03rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds:DigestValue></ds:Reference></ds:Signed"
    "Info><ds:SignatureValue>ya4IIcP0gT3qDLBpai3FvtxmtbA3acsUZi4DYTYr3rY03FFH5Te61Zvi2T8jl9OBZWCMY5h8Jazg"
    "ez5oZuCn4FSVJMW7KcxW3UlcmkZ6jL02v77ou8AtghXJXCkVYCoI4fA5JQwYuPOPSrRZ9b3mH96ge8lA6UZtsEg2D+9nmec=</ds"
    ":SignatureValue></ds:Signature><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:Signe"
    "dInfo><ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Ca"
    "nonicalizationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-sha25"
    "6\"></ds:SignatureMethod><ds:Reference URI=\"#d\"><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04"
    "/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>hhgSxCt1fus03rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds:D"
    "igestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>ya4IIcP0gT3qDLBpai3FvtxmtbA3acsUZi4DYTY"
    "r3rY03FFH5Te61Zvi2T8jl9OBZWCMY5h8Jazgez5oZuCn4FSVJMW7KcxW3UlcmkZ6jL02v77ou8AtghXJXCkVYCoI4fA5JQwYuPO"
    "PSrRZ9b3mH96ge8lA6UZtsEg2D+9nmec=</ds:SignatureValue></ds:Signature><ds:Signature xmlns:ds=\"http://w"
    "ww.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/T"
    "R/2001/REC-xml-c14n-20010315\"></ds:CanonicalizationMethod><ds:SignatureMethod Algorithm=\"http://www."
    "w3.org/2001/04/xmldsig-more#rsa-sha256\"></ds:SignatureMethod><ds:Reference URI=\"#d\"><ds:DigestMethod"
    " Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>hhgSxCt1fus03"
    "rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>ya"
    "4IIcP0gT3qDLBpai3FvtxmtbA3acsUZi4DYTYr3rY03FFH5Te61Zvi2T8jl9OBZWCMY5h8Jazgez5oZuCn4FSVJMW7KcxW3Ulcmk"
    "Z6jL02v77ou8AtghXJXCkVYCoI4fA5JQwYuPOPSrRZ9b3mH96ge8lA6UZtsEg2D+9nmec=</ds:SignatureValue></ds:Signa"
    "ture><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><ds:Canonicalization"
    "Method Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:CanonicalizationMethod><ds:S"
    "ignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-sha256\"></ds:SignatureMethod><d"
    "s:Reference URI=\"#d\"><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:Diges"
    "tMethod><ds:DigestValue>hhgSxCt1fus03rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds:DigestValue></ds:Reference>"
    "</ds:SignedInfo><ds:SignatureValue>ya4IIcP0gT3qDLBpai3FvtxmtbA3acsUZi4DYTYr3rY03FFH5Te61Zvi2T8jl9OBZ"
    "WCMY5h8Jazgez5oZuCn4FSVJMW7KcxW3UlcmkZ6jL02v77ou8AtghXJXCkVYCoI4fA5JQwYuPOPSrRZ9b3mH96ge8lA6UZtsEg2D"
    "+9nmec=</ds:SignatureValue></ds:Signature><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#"
    "\"><ds:SignedInfo><ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-200103"
    "15\"></ds:CanonicalizationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-mor"
    "e#rsa-sha256\"></ds:SignatureMethod><ds:Reference URI=\"#d\"><ds:DigestMethod Algorithm=\"http://www.w3."
    "org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>hhgSxCt1fus03rcIcdax/Wtikc+3WeT5slcDxTL"
    "G+94=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>ya4IIcP0gT3qDLBpai3FvtxmtbA3"
    "acsUZi4DYTYr3rY03FFH5Te61Zvi2T8jl9OBZWCMY5h8Jazgez5oZuCn4FSVJMW7KcxW3UlcmkZ6jL02v77ou8AtghXJXCkVYCoI"
    "4fA5JQwYuPOPSrRZ9b3mH96ge8lA6UZtsEg2D+9nmec=</ds:SignatureValue></ds:Signature><ds:Signature xmlns:d"
    "s=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo><ds:CanonicalizationMethod Algorithm=\"http://w"
    "ww.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:CanonicalizationMethod><ds:SignatureMethod Algorithm=\""
    "http://www.w3.org/2001/04/xmldsig-more#rsa-sha256\"></ds:SignatureMethod><ds:Reference URI=\"#d\"><ds:D"
    "igestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>hh"
    "gSxCt1fus03rcIcdax/Wtikc+3WeT5slcDxTLG+94=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:Signat"
    "ureValue>ya4IIcP0gT3qDLBpai3FvtxmtbA3acsUZi4DYTYr3rY03FFH5Te61Zvi2T8jl9OBZWCMY5h8Jazgez5oZuCn4FSVJMW"
    "7KcxW3UlcmkZ6jL02v77ou8AtghXJXCkVYCoI4fA5JQwYuPOPSrRZ9b3mH96ge8lA6UZtsEg2D+9nmec=</ds:SignatureValue"
    "></ds:Signature></r>"
    ;

static const char rv_attr_crlf_native[] =
    "<r><x Id=\"p\" c=\"a\r\nb\">v</x><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInf"
    "o><ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Canoni"
    "calizationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-sha256\"><"
    "/ds:SignatureMethod><ds:Reference URI=\"#p\"><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xml"
    "enc#sha256\"></ds:DigestMethod><ds:DigestValue>fmsPOSLqVUAUXVxWqnXHW1qA8VlHUcgi0elDT4/tDUc=</ds:Diges"
    "tValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>l61tJ0giNCdB2ZFeT/mXYSu6rAanU87tl3dEOttX0mA"
    "7a5w3F7MUtwuPTLqZeULusYsAqsWZBvUcceAZBj+U85aQNNDLUGAtNIDq+zZHWGaN6wcX5VgBgdX1iVvzNDIE7sTIPIRk0W6Ty+T"
    "KfirllqHgkfCtH6J4tmvAhUT/Obo=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_attr_crlf_one_space[] =
    "<r><x Id=\"p\" c=\"a\r\nb\">v</x><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInf"
    "o><ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Canoni"
    "calizationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-sha256\"><"
    "/ds:SignatureMethod><ds:Reference URI=\"#p\"><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xml"
    "enc#sha256\"></ds:DigestMethod><ds:DigestValue>xs2a/AS/9B67XMa8v6BCihRNUI73SXMRck784Dr1rJk=</ds:Diges"
    "tValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>ETCPPOcVDVZ4m1pZmkefY9dxdGPMNuEdCdDf8NL99v+"
    "9rA2TGQI2aJpEC2oU/VANsSZNinU8hZ3wU2P5hTZvCw5CDnzOHkUvHCorhHB7qwFQZQItEoef5TB4NhQMCTNBeJEiinvXd4KFedP"
    "3uBeKi80sJUpCBfiRkNqXB46z4n8=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_text_crlf[] =
    "<r><x Id=\"p\">say \"a\r\nb\" and 'c\r\nd'</x><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><d"
    "s:SignedInfo><ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\">"
    "</ds:CanonicalizationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#rs"
    "a-sha256\"></ds:SignatureMethod><ds:Reference URI=\"#p\"><ds:DigestMethod Algorithm=\"http://www.w3.org/"
    "2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>RfaN5B0OmeLzTIJZqLajkikis7QsKMQ4+PbfdbGHpR4"
    "=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>u2InTFuc61OkY71szdx8+FdZBy0dUZ2v"
    "JcWMajiHExNiMO9qM04+F2+GJFxJK23BZ3hIkBJR9RBtzrej9Q/rIQ/tV8WFbVypIQ6CXzgdMjSEJREPD+ISzRAV6zyspFNqogHG"
    "yQzpIEzfHhAkBjhCuVXLq4esx58e0s5qqe0+eYw=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_mixed_refs[] =
    "<r><x Id=\"p\" c=\"a&#13;&#10;b\r\nc\">v</x><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><d"
    "s:SignedInfo><ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\">"
    "</ds:CanonicalizationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#rs"
    "a-sha256\"></ds:SignatureMethod><ds:Reference URI=\"#p\"><ds:DigestMethod Algorithm=\"http://www.w3.org/"
    "2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>/oUiiyY4jWDrcyMtTrK3pw6Ei+I0I+8mckWYc2bMAEY"
    "=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>gITt/docW8SNeduhQfPcum58+LEn4dNE"
    "JpI4eq/UJeVdYqgLzJ33a667AANN1HUwpT6C7dIVggaeeUqpMWx36FjBcnEt1M5spGEWwUL5JlrCMbnIbOBNlR7ijwmPw3QyS9Cp"
    "jGtiXY2KlsTXMhslgpSbAG5jUrQKAiPWtIIn4Bo=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_hex_cr[] =
    "<r><x Id=\"p\" c=\"a&#xD;b\">v</x><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:Signed"
    "Info><ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Can"
    "onicalizationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-sha256"
    "\"></ds:SignatureMethod><ds:Reference URI=\"#p\"><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/"
    "xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>3ivFxYvmI3PGfZ8nSAGTa+zdAFGEuhjOEFgb3RCNEpw=</ds:Di"
    "gestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>FxynvRbWjEZ9Ak94KmzMPVBX2LQ1NiFBD44QOXqt"
    "oMA7cRCosJyur3b1NlUllgmmGixswyenTnDQ92LAw1t+DHX2GXPIdb2d/LdSrgVrsfLBGBDN4RXaclgCNWi/HVzqQfa+NdzdndC/"
    "+OYN2PMUoed7yelILOOqd+qlGkCqiyo=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_adjacent_refs[] =
    "<r><x Id=\"p\" c=\"&#13;&#13;&#10;\">v</x><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><d"
    "s:SignedInfo><ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\">"
    "</ds:CanonicalizationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#rs"
    "a-sha256\"></ds:SignatureMethod><ds:Reference URI=\"#p\"><ds:DigestMethod Algorithm=\"http://www.w3.org/"
    "2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>MF9VLe0LMU3W8lFJo6d+kPUV1FMPLzRYtP07BPcRtV4"
    "=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>sTJesfcAFXAA3m2y+twPLSijT3L9GSVO"
    "d54NiT3+6rXJuVGQCytlxRN8lRafvNT/Ap+GYSLPqg9A6Y/UW4OZ6eNSTa3/xmA3ICppsjxTBweClqK0BAGiNzXBJvdd4qBRgyx/"
    "kjj52UjnnHl4JaFc3cOqwvrqSse6EkvkXo2mH0w=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_cr_only[] =
    "<r><x Id=\"p\" c=\"a\rb\">v</x><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo"
    "><ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"></ds:Canonic"
    "alizationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-sha256\"></"
    "ds:SignatureMethod><ds:Reference URI=\"#p\"><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmle"
    "nc#sha256\"></ds:DigestMethod><ds:DigestValue>xs2a/AS/9B67XMa8v6BCihRNUI73SXMRck784Dr1rJk=</ds:Digest"
    "Value></ds:Reference></ds:SignedInfo><ds:SignatureValue>ETCPPOcVDVZ4m1pZmkefY9dxdGPMNuEdCdDf8NL99v+9"
    "rA2TGQI2aJpEC2oU/VANsSZNinU8hZ3wU2P5hTZvCw5CDnzOHkUvHCorhHB7qwFQZQItEoef5TB4NhQMCTNBeJEiinvXd4KFedP3"
    "uBeKi80sJUpCBfiRkNqXB46z4n8=</ds:SignatureValue></ds:Signature></r>"
    ;

static const char rv_decl_utf8[] =
    "<?xml version=\"1.0\" encoding=\"UTF-8\"?><r><x Id=\"p\" c=\"a\r\nb\">v</x><ds:Signature xmlns:ds=\"http://www."
    "w3.org/2000/09/xmldsig#\"><ds:SignedInfo><ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2"
    "001/REC-xml-c14n-20010315\"></ds:CanonicalizationMethod><ds:SignatureMethod Algorithm=\"http://www.w3."
    "org/2001/04/xmldsig-more#rsa-sha256\"></ds:SignatureMethod><ds:Reference URI=\"#p\"><ds:DigestMethod Al"
    "gorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>fmsPOSLqVUAUXVxW"
    "qnXHW1qA8VlHUcgi0elDT4/tDUc=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>l61tJ"
    "0giNCdB2ZFeT/mXYSu6rAanU87tl3dEOttX0mA7a5w3F7MUtwuPTLqZeULusYsAqsWZBvUcceAZBj+U85aQNNDLUGAtNIDq+zZHW"
    "GaN6wcX5VgBgdX1iVvzNDIE7sTIPIRk0W6Ty+TKfirllqHgkfCtH6J4tmvAhUT/Obo=</ds:SignatureValue></ds:Signatur"
    "e></r>"
    ;

static const char rv_doctype[] =
    "<!DOCTYPE r><r><x Id=\"p\" c=\"a\r\nb\">v</x><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><"
    "ds:SignedInfo><ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\""
    "></ds:CanonicalizationMethod><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#r"
    "sa-sha256\"></ds:SignatureMethod><ds:Reference URI=\"#p\"><ds:DigestMethod Algorithm=\"http://www.w3.org"
    "/2001/04/xmlenc#sha256\"></ds:DigestMethod><ds:DigestValue>fmsPOSLqVUAUXVxWqnXHW1qA8VlHUcgi0elDT4/tDU"
    "c=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>l61tJ0giNCdB2ZFeT/mXYSu6rAanU87"
    "tl3dEOttX0mA7a5w3F7MUtwuPTLqZeULusYsAqsWZBvUcceAZBj+U85aQNNDLUGAtNIDq+zZHWGaN6wcX5VgBgdX1iVvzNDIE7sT"
    "IPIRk0W6Ty+TKfirllqHgkfCtH6J4tmvAhUT/Obo=</ds:SignatureValue></ds:Signature></r>"
    ;

static void test_verify_signature(void)
{
    static const BYTE signature[] =
    "<?xml version='1.0' encoding='UTF-8'?>"
    "<Envelope xmlns=\"urn:envelope\">"
    "<ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\">"
    "<ds:SignedInfo>"
    "<ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"/>"
    "<ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-sha256\"/>"
    "<ds:Reference URI=\"\">"
    "<ds:Transforms>"
    "<ds:Transform Algorithm=\"http://www.w3.org/2000/09/xmldsig#enveloped-signature\"/>"
    "<ds:Transform Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"/>"
    "</ds:Transforms>"
    "<ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"/>"
    "<ds:DigestValue>/juoQ4bDxElf1M+KJauO20euW+QAvvPP0nDCruCQooM=</ds:DigestValue>"
    "</ds:Reference>"
    "</ds:SignedInfo>"
    "<ds:SignatureValue>N0e0G9nH8CKLZPoUii3W2/lZWnu/eFl1mX5kVMLb1VCBdkcDlbIldw44HbHSY9WQruLjsm7YNyR4RjSYJSwk6RqcbaPt5LfzBJCgh3K+Hd/2TLlnN/xRpHzpnP86+11owwz6i475dRARDGRBUBWFcDkXXjdmWQ1nXbz1Pu4fIdBmpUtkPWnKtYitcq+YANnJez55PxShaZMQUZGnBipMJDajfyXTQr106TBrGic39+UJ+wfni6AE2GSeALsliiop9loBa0yekUcMSIUM8fjhBYRqfdg8vls26pacyEpBjDYUool0YA76o2iGHOXchFzndlm5KbQQyekea4ohmtVq2w==</ds:SignatureValue>"
    "<ds:KeyInfo>"
    "<ds:KeyValue>"
    "<ds:RSAKeyValue>"
    "<ds:Modulus>smBoZK3x0L164lUyh0iM8tTfHbR6Mk9yuoHryzryfe1bplF/Vj+mKCKPVXyCPrUvvHMZsDvdoE50EbILeSA3CGDSghDscKMJnWJZv19qNBZSzCi7UlE3PfmivL6NX8VwYuixHR7YbUJDq/gGnMW687gC8+b4JWPEgiBB71tw8OFluMa5hlIMuAfYMXYjr2QqTKuu4rgwRo3uei83HF3np2mglqFwRCVr6vADX+tRsA5YR6cDtVYqMOahF6YOhHbfYl9x2r+aFv82oBo+SussqdE2lthqowrWLTjHMy3htQoVhEJ0jiJULr/Da5isXDWzXENXH6F5jGIb7v86ZsgMQQ==</ds:Modulus>"
    "<ds:Exponent>AQAB</ds:Exponent>"
    "</ds:RSAKeyValue>"
    "</ds:KeyValue>"
    "</ds:KeyInfo>"
    "</ds:Signature>"
    "</Envelope>";
    const CRYPT_XML_SIGNATURE *sig;
    const CRYPT_XML_DOC_CTXT *ctx;
    HCRYPTXML handle = NULL;
    CRYPT_XML_STATUS status;
    CRYPT_XML_BLOB blob;
    HRESULT hr;

    hr = CryptXmlOpenToDecode( NULL, 0, NULL, 0, NULL, NULL );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );

    handle = (HCRYPTXML)0xdeadbeef;
    hr = CryptXmlOpenToDecode( NULL, 0, NULL, 0, NULL, &handle );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    ok( handle == (HCRYPTXML)0xdeadbeef, "got handle %p.\n", handle );

    blob.dwCharset = CRYPT_XML_CHARSET_UTF8;
    blob.cbData = strlen((const char *)signature) - 1;
    blob.pbData = (BYTE *)signature;
    hr = CryptXmlOpenToDecode( NULL, 0, NULL, 0, &blob, &handle );
    ok( hr == WS_E_INVALID_FORMAT, "got hr %#lx.\n", hr );
    ok( handle == NULL, "got handle %p.\n", handle );

    hr = CryptXmlClose( NULL );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );

    blob.dwCharset = CRYPT_XML_CHARSET_UTF8;
    blob.cbData = strlen( (const char *)signature );
    blob.pbData = (BYTE *)signature;
    hr = CryptXmlOpenToDecode( NULL, 0, NULL, 0, &blob, &handle );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    hr = CryptXmlGetStatus( handle, NULL );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    hr = CryptXmlGetStatus( NULL, &status );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );

    ctx = (CRYPT_XML_DOC_CTXT *)0xdeadbeef;
    hr = CryptXmlGetDocContext( NULL, &ctx );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    ok( ctx == (CRYPT_XML_DOC_CTXT *)0xdeadbeef, "got ctx %p\n", ctx );
    hr = CryptXmlGetDocContext( handle, NULL );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );

    hr = CryptXmlGetDocContext( handle, &ctx );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( ctx->cSignature == 1, "got signature count %lu\n", ctx->cSignature );
    ok( ctx->rgpSignature != NULL, "got NULL rgpSignature\n" );

    sig = (CRYPT_XML_SIGNATURE *)0xdeadbeef;
    hr = CryptXmlGetSignature( NULL, &sig );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    ok( sig == (CRYPT_XML_SIGNATURE *)0xdeadbeef, "got sig %p\n", sig );
    hr = CryptXmlGetSignature( handle, NULL );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    hr = CryptXmlGetSignature( handle, &sig );
    ok( hr == CRYPT_XML_E_HANDLE, "got hr %#lx.\n", hr );
    ok( sig == NULL, "got sig %p\n", sig );

    hr = CryptXmlGetSignature( ctx->rgpSignature[0]->hSignature, &sig );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( sig != NULL, "failed to get signature\n" );
    ok( sig->cbSize == sizeof( CRYPT_XML_SIGNATURE ), "got sig->cbSize %lu\n", sig->cbSize );

    check_status( handle, sizeof( CRYPT_XML_STATUS ), CRYPT_XML_STATUS_ERROR_NOT_RESOLVED, 0, FALSE );

    hr = CryptXmlVerifySignature( NULL, NULL, 0 );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    hr = CryptXmlVerifySignature( handle, NULL, 0 );
    ok( hr == CRYPT_XML_E_HANDLE, "got hr %#lx.\n", hr );
    hr = CryptXmlVerifySignature( handle, sig->pKeyInfo->hVerifyKey, 0 );
    ok( hr == CRYPT_XML_E_HANDLE, "got hr %#lx.\n", hr );

    hr = CryptXmlVerifySignature( sig->hSignature, sig->pKeyInfo->hVerifyKey, 0 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    check_status( handle,          sizeof( CRYPT_XML_STATUS ), CRYPT_XML_STATUS_ERROR_DIGEST_INVALID, CRYPT_XML_STATUS_SIGNATURE_VALID, FALSE );
    check_status( sig->hSignature, sizeof( CRYPT_XML_STATUS ), CRYPT_XML_STATUS_ERROR_DIGEST_INVALID, CRYPT_XML_STATUS_SIGNATURE_VALID, FALSE );

    ctx = (CRYPT_XML_DOC_CTXT *)0xdeadbeef;
    hr = CryptXmlGetDocContext( sig->hSignature, &ctx );
    ok( hr == CRYPT_XML_E_HANDLE, "got hr %#lx.\n", hr );
    ok( ctx == NULL, "got ctx %p\n", ctx );

    hr = CryptXmlClose( sig->hSignature );
    ok( hr == S_FALSE, "got hr %#lx.\n", hr );
    hr = CryptXmlClose( handle );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
}

#define check_status2( handle, expected_error, expected_info ) check_status2_( __LINE__, handle, expected_error, expected_info )
static void check_status2_( unsigned int line, HCRYPTXML handle, DWORD expected_error, DWORD expected_info )
{
    CRYPT_XML_STATUS status;
    HRESULT hr;

    memset( &status, 0xcc, sizeof(status) );
    hr = CryptXmlGetStatus( handle, &status );
    ok_(__FILE__, line)( hr == S_OK, "got CryptXmlGetStatus hr %#lx\n", hr );
    ok_(__FILE__, line)( status.cbSize == sizeof(status), "got status.cbSize %lu\n", status.cbSize );
    ok_(__FILE__, line)( status.dwErrorStatus == expected_error, "got status.dwErrorStatus %#lx, expected %#lx\n",
                         status.dwErrorStatus, expected_error );
    ok_(__FILE__, line)( status.dwInfoStatus == expected_info, "got status.dwInfoStatus %#lx, expected %#lx\n",
                         status.dwInfoStatus, expected_info );
}

#define SIG_VALID      CRYPT_XML_STATUS_SIGNATURE_VALID
#define DIGEST_VALID   CRYPT_XML_STATUS_DIGEST_VALID
#define INTERNAL       CRYPT_XML_STATUS_INTERNAL_REFERENCE
#define NOT_RESOLVED   CRYPT_XML_STATUS_ERROR_NOT_RESOLVED
#define SIG_INVALID    CRYPT_XML_STATUS_ERROR_SIGNATURE_INVALID
#define DIGEST_INVALID CRYPT_XML_STATUS_ERROR_DIGEST_INVALID
#define ALG_UNSUP      CRYPT_XML_STATUS_ERROR_NOT_SUPPORTED_ALGORITHM

struct verify_test
{
    const char *name;
    const char *xml;
    const char *secret;   /* HMAC secret; otherwise the KeyInfo key is passed */
    BOOL        no_key;   /* pass no key */
    ULONG       ref_count;
    HRESULT     verify_hr;
    DWORD       sig_error;
    DWORD       sig_info;
    DWORD       ref_error[3];
    DWORD       ref_info[3];
};

static const struct verify_test verify_tests[] =
{
    /* a valid document and signature */
    { "valid", doc_valid, NULL, FALSE, 1, S_OK, 0, SIG_VALID | DIGEST_VALID,
      { 0 }, { INTERNAL | DIGEST_VALID } },
    /* several references, with and without transforms, SHA-256 and SHA-1 */
    { "multi", doc_multi, NULL, FALSE, 3, S_OK, 0, SIG_VALID | DIGEST_VALID,
      { 0, 0, 0 }, { INTERNAL | DIGEST_VALID, INTERNAL | DIGEST_VALID, INTERNAL | DIGEST_VALID } },
    /* Exclusive XML Canonicalization for SignedInfo and the references */
    { "exclusive", doc_exclusive, NULL, FALSE, 2, S_OK, 0, SIG_VALID | DIGEST_VALID,
      { 0, 0 }, { INTERNAL | DIGEST_VALID, INTERNAL | DIGEST_VALID } },
    /* a comment added after signing is not part of a same-document reference */
    { "comment", doc_comment, NULL, FALSE, 1, S_OK, 0, SIG_VALID | DIGEST_VALID,
      { 0 }, { INTERNAL | DIGEST_VALID } },
    /* a valid signature over references whose data was altered */
    { "altered", doc_altered, NULL, FALSE, 2, S_OK, DIGEST_INVALID, SIG_VALID,
      { DIGEST_INVALID, DIGEST_INVALID }, { INTERNAL, INTERNAL } },
    /* an invalid signature value: the references are not digested */
    { "badsig", doc_badsig, NULL, FALSE, 1, CRYPT_XML_E_VERIFY_FAILED, SIG_INVALID | NOT_RESOLVED, 0,
      { NOT_RESOLVED }, { INTERNAL } },
    /* no key: the KeyInfo key is not used on its own */
    { "nullkey", doc_valid, NULL, TRUE, 1, CRYPT_XML_E_VERIFY_FAILED, SIG_INVALID | NOT_RESOLVED, 0,
      { NOT_RESOLVED }, { INTERNAL } },
    /* an unresolved reference stops the digesting */
    { "unresolved", doc_unresolved, NULL, FALSE, 2, CRYPT_XML_E_UNRESOLVED_REFERENCE, NOT_RESOLVED, SIG_VALID,
      { 0, NOT_RESOLVED }, { INTERNAL | DIGEST_VALID, INTERNAL } },
    { "unresolved_first", doc_unresolved_first, NULL, FALSE, 2, CRYPT_XML_E_UNRESOLVED_REFERENCE, NOT_RESOLVED, SIG_VALID,
      { NOT_RESOLVED, NOT_RESOLVED }, { INTERNAL, INTERNAL } },
    /* an unsupported transform or digest method is never reported valid */
    { "unsup_transform", doc_unsup_transform, NULL, FALSE, 1, CRYPT_XML_E_TRANSFORM, 0, SIG_VALID,
      { 0 }, { INTERNAL } },
    { "unsup_digest", doc_unsup_digest, NULL, FALSE, 2, CRYPT_XML_E_ALGORITHM, ALG_UNSUP | NOT_RESOLVED, SIG_VALID,
      { ALG_UNSUP, NOT_RESOLVED }, { INTERNAL, INTERNAL } },
    { "unsup_sigalg", doc_unsup_sigalg, NULL, FALSE, 1, CRYPT_XML_E_ALGORITHM, SIG_INVALID | NOT_RESOLVED, 0,
      { NOT_RESOLVED }, { INTERNAL } },
    /* HMAC signatures take no key, only the secret */
    { "hmac", doc_hmac, "secret", TRUE, 1, S_OK, 0, SIG_VALID | DIGEST_VALID,
      { 0 }, { INTERNAL | DIGEST_VALID } },
    { "hmac_wrong", doc_hmac, "wrong", TRUE, 1, CRYPT_XML_E_VERIFY_FAILED, SIG_INVALID | NOT_RESOLVED, 0,
      { NOT_RESOLVED }, { INTERNAL } },
    { "hmac_nosecret", doc_hmac, NULL, TRUE, 1, CRYPT_XML_E_VERIFY_FAILED, SIG_INVALID | NOT_RESOLVED, 0,
      { NOT_RESOLVED }, { INTERNAL } },
};

static void test_verify_fixtures(void)
{
    static const char signed_info_start[] =
        "<ds:SignedInfo xmlns=\"urn:envelope\" xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\">";
    const CRYPT_XML_REFERENCE *ref;
    const CRYPT_XML_SIGNATURE *sig;
    const CRYPT_XML_DOC_CTXT *ctx;
    BCRYPT_KEY_HANDLE key;
    CRYPT_XML_BLOB blob;
    HCRYPTXML doc;
    unsigned int i, j, pass;
    HRESULT hr;

    for (i = 0; i < ARRAY_SIZE(verify_tests); i++)
    {
        const struct verify_test *test = &verify_tests[i];

        winetest_push_context( "%s", test->name );

        blob.dwCharset = CRYPT_XML_CHARSET_AUTO;
        blob.cbData = strlen( test->xml );
        blob.pbData = (BYTE *)test->xml;
        doc = NULL;
        hr = CryptXmlOpenToDecode( NULL, 0, NULL, 0, &blob, &doc );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        if (FAILED(hr))
        {
            winetest_pop_context();
            continue;
        }

        hr = CryptXmlGetDocContext( doc, &ctx );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ok( ctx->cbSize == sizeof(*ctx), "got cbSize %lu.\n", ctx->cbSize );
        ok( ctx->hDocCtxt == doc, "got hDocCtxt %p.\n", ctx->hDocCtxt );
        ok( ctx->cSignature == 1, "got cSignature %lu.\n", ctx->cSignature );
        sig = ctx->rgpSignature[0];
        ok( sig->cbSize == sizeof(*sig), "got cbSize %lu.\n", sig->cbSize );
        ok( sig->SignedInfo.cReference == test->ref_count, "got cReference %lu.\n", sig->SignedInfo.cReference );
        ok( sig->SignedInfo.Encoded.dwCharset == CRYPT_XML_CHARSET_UTF8, "got charset %u.\n",
            sig->SignedInfo.Encoded.dwCharset );
        if (test->xml != doc_exclusive)
            ok( sig->SignedInfo.Encoded.cbData > sizeof(signed_info_start) &&
                !memcmp( sig->SignedInfo.Encoded.pbData, signed_info_start, sizeof(signed_info_start) - 1 ),
                "got Encoded %s.\n", debugstr_an( (const char *)sig->SignedInfo.Encoded.pbData,
                                                  sig->SignedInfo.Encoded.cbData ) );
        if (test->secret || (test->no_key && !sig->pKeyInfo))
            ok( !sig->pKeyInfo, "got pKeyInfo %p.\n", sig->pKeyInfo );
        else
        {
            ok( sig->pKeyInfo != NULL, "got no pKeyInfo.\n" );
            ok( sig->pKeyInfo->hVerifyKey != NULL, "got no hVerifyKey.\n" );
        }

        /* nothing is resolved or verified on decode */
        check_status2( doc, NOT_RESOLVED, 0 );
        check_status2( sig->hSignature, NOT_RESOLVED, 0 );
        for (j = 0; j < sig->SignedInfo.cReference; j++)
        {
            winetest_push_context( "ref %u", j );
            ref = NULL;
            hr = CryptXmlGetReference( sig->SignedInfo.rgpReference[j]->hReference, &ref );
            ok( hr == S_OK, "got hr %#lx.\n", hr );
            ok( ref == sig->SignedInfo.rgpReference[j], "got ref %p.\n", ref );
            ok( ref->cbSize == sizeof(*ref), "got cbSize %lu.\n", ref->cbSize );
            ok( ref->DigestMethod.wszAlgorithm != NULL, "got no DigestMethod.\n" );
            check_status2( ref->hReference, NOT_RESOLVED, INTERNAL );
            winetest_pop_context();
        }

        if (test->secret)
        {
            hr = CryptXmlSetHMACSecret( sig->hSignature, (const BYTE *)test->secret, strlen( test->secret ) );
            ok( hr == S_OK, "got hr %#lx.\n", hr );
        }
        key = (!test->no_key && sig->pKeyInfo) ? sig->pKeyInfo->hVerifyKey : NULL;

        /* verifying twice gives the same results */
        for (pass = 0; pass < 2; pass++)
        {
            winetest_push_context( "pass %u", pass );
            hr = CryptXmlVerifySignature( sig->hSignature, key, 0 );
            ok( hr == test->verify_hr, "got hr %#lx.\n", hr );
            check_status2( sig->hSignature, test->sig_error, test->sig_info );
            check_status2( doc, test->sig_error, test->sig_info & ~DIGEST_VALID );
            for (j = 0; j < sig->SignedInfo.cReference; j++)
            {
                winetest_push_context( "ref %u", j );
                check_status2( sig->SignedInfo.rgpReference[j]->hReference, test->ref_error[j], test->ref_info[j] );
                winetest_pop_context();
            }
            winetest_pop_context();
        }

        /* the document owns the signature and reference objects */
        hr = CryptXmlClose( sig->SignedInfo.rgpReference[0]->hReference );
        ok( hr == S_FALSE, "got hr %#lx.\n", hr );
        hr = CryptXmlClose( sig->hSignature );
        ok( hr == S_FALSE, "got hr %#lx.\n", hr );
        hr = CryptXmlClose( doc );
        ok( hr == S_OK, "got hr %#lx.\n", hr );

        winetest_pop_context();
    }
}

static void test_decode_errors(void)
{
    static const char no_signature[] = "<a><b>x</b></a>";
    static const char two_roots[] = "<a></a><b></b>";
    static const char mismatch[] = "<a><b></a></b>";
    static const char not_xml[] = "<not-xml";
    static const char text[] = "hello";
    static const char no_signed_info[] =
        "<r><s:Signature xmlns:s=\"http://www.w3.org/2000/09/xmldsig#\"><s:SignatureValue>AAAA</s:SignatureValue>"
        "</s:Signature></r>";
    static const char bad_base64[] =
        "<r><s:Signature xmlns:s=\"http://www.w3.org/2000/09/xmldsig#\"><s:SignedInfo>"
        "<s:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\"/>"
        "<s:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#rsa-sha256\"/>"
        "<s:Reference URI=\"#x\"><s:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"/>"
        "<s:DigestValue>!!!</s:DigestValue></s:Reference></s:SignedInfo><s:SignatureValue>AAAA</s:SignatureValue>"
        "</s:Signature><x Id=\"x\"/></r>";
    static const struct
    {
        const char *name;
        const char *xml;
        int         len;
        HRESULT     hr;
    }
    tests[] =
    {
        { "not_xml",        not_xml,        -1, WS_E_INVALID_FORMAT },
        { "text",           text,           -1, WS_E_INVALID_FORMAT },
        { "truncated",      doc_valid,      -2, WS_E_INVALID_FORMAT },
        { "two_roots",      two_roots,      -1, WS_E_INVALID_FORMAT },
        { "mismatch",       mismatch,       -1, WS_E_INVALID_FORMAT },
        { "no_signed_info", no_signed_info, -1, WS_E_INVALID_FORMAT },
        { "bad_base64",     bad_base64,     -1, WS_E_INVALID_FORMAT },
        { "unsup_c14n",     doc_unsup_c14n, -1, CRYPT_XML_E_TRANSFORM },
    };
    const CRYPT_XML_DOC_CTXT *ctx;
    CRYPT_XML_BLOB blob;
    HCRYPTXML doc;
    unsigned int i;
    HRESULT hr;

    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        winetest_push_context( "%s", tests[i].name );
        blob.dwCharset = CRYPT_XML_CHARSET_UTF8;
        blob.cbData = strlen( tests[i].xml ) - (tests[i].len == -2 ? 1 : 0);
        blob.pbData = (BYTE *)tests[i].xml;
        doc = (HCRYPTXML)0xdeadbeef;
        hr = CryptXmlOpenToDecode( NULL, 0, NULL, 0, &blob, &doc );
        ok( hr == tests[i].hr, "got hr %#lx.\n", hr );
        ok( doc == NULL, "got handle %p.\n", doc );
        winetest_pop_context();
    }

    /* an empty blob is an invalid argument and leaves the handle alone */
    blob.dwCharset = CRYPT_XML_CHARSET_UTF8;
    blob.cbData = 0;
    blob.pbData = (BYTE *)not_xml;
    doc = (HCRYPTXML)0xdeadbeef;
    hr = CryptXmlOpenToDecode( NULL, 0, NULL, 0, &blob, &doc );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    ok( doc == (HCRYPTXML)0xdeadbeef, "got handle %p.\n", doc );

    /* well-formed XML without a signature decodes to an empty context */
    blob.cbData = strlen( no_signature );
    blob.pbData = (BYTE *)no_signature;
    doc = NULL;
    hr = CryptXmlOpenToDecode( NULL, 0, NULL, 0, &blob, &doc );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = CryptXmlGetDocContext( doc, &ctx );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( ctx->cSignature == 0, "got cSignature %lu.\n", ctx->cSignature );
    hr = CryptXmlClose( doc );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
}

static void test_handles(void)
{
    const CRYPT_XML_REFERENCE *ref;
    const CRYPT_XML_SIGNATURE *sig;
    const CRYPT_XML_DOC_CTXT *ctx;
    HCRYPTXML doc, ref_handle;
    CRYPT_XML_BLOB blob;
    HRESULT hr;

    blob.dwCharset = CRYPT_XML_CHARSET_UTF8;
    blob.cbData = strlen( doc_multi );
    blob.pbData = (BYTE *)doc_multi;
    hr = CryptXmlOpenToDecode( NULL, 0, NULL, 0, &blob, &doc );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = CryptXmlGetDocContext( doc, &ctx );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    sig = ctx->rgpSignature[0];
    ref_handle = sig->SignedInfo.rgpReference[1]->hReference;

    ref = (const CRYPT_XML_REFERENCE *)0xdeadbeef;
    hr = CryptXmlGetReference( NULL, &ref );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    ok( ref == (const CRYPT_XML_REFERENCE *)0xdeadbeef, "got ref %p.\n", ref );
    hr = CryptXmlGetReference( ref_handle, NULL );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );

    ref = (const CRYPT_XML_REFERENCE *)0xdeadbeef;
    hr = CryptXmlGetReference( doc, &ref );
    ok( hr == CRYPT_XML_E_HANDLE, "got hr %#lx.\n", hr );
    ok( ref == NULL, "got ref %p.\n", ref );
    ref = (const CRYPT_XML_REFERENCE *)0xdeadbeef;
    hr = CryptXmlGetReference( sig->hSignature, &ref );
    ok( hr == CRYPT_XML_E_HANDLE, "got hr %#lx.\n", hr );
    ok( ref == NULL, "got ref %p.\n", ref );

    hr = CryptXmlGetReference( ref_handle, &ref );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( ref == sig->SignedInfo.rgpReference[1], "got ref %p.\n", ref );
    ok( ref->wszUri && !wcscmp( ref->wszUri, L"#d1" ), "got URI %s.\n", debugstr_w( ref->wszUri ) );
    ok( ref->cTransform == 1, "got cTransform %lu.\n", ref->cTransform );
    ok( ref->DigestValue.cbData == 32, "got DigestValue size %lu.\n", ref->DigestValue.cbData );

    /* signature and reference handles are not documents or signatures */
    ctx = (const CRYPT_XML_DOC_CTXT *)0xdeadbeef;
    hr = CryptXmlGetDocContext( ref_handle, &ctx );
    ok( hr == CRYPT_XML_E_HANDLE, "got hr %#lx.\n", hr );
    ok( ctx == NULL, "got ctx %p.\n", ctx );
    sig = (const CRYPT_XML_SIGNATURE *)0xdeadbeef;
    hr = CryptXmlGetSignature( ref_handle, &sig );
    ok( hr == CRYPT_XML_E_HANDLE, "got hr %#lx.\n", hr );
    ok( sig == NULL, "got sig %p.\n", sig );
    hr = CryptXmlVerifySignature( ref_handle, NULL, 0 );
    ok( hr == CRYPT_XML_E_HANDLE, "got hr %#lx.\n", hr );
    hr = CryptXmlSetHMACSecret( doc, (const BYTE *)"secret", 6 );
    ok( hr == CRYPT_XML_E_HANDLE, "got hr %#lx.\n", hr );

    hr = CryptXmlClose( ref_handle );
    ok( hr == S_FALSE, "got hr %#lx.\n", hr );
    hr = CryptXmlClose( doc );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
}

/* opens doc_valid, whose KeyInfo holds the public key of the RSA fixtures; the key lives until the document closes */
static HCRYPTXML open_rsa_key( BCRYPT_KEY_HANDLE *key )
{
    const CRYPT_XML_DOC_CTXT *ctx;
    CRYPT_XML_BLOB blob;
    HCRYPTXML doc = NULL;
    HRESULT hr;

    blob.dwCharset = CRYPT_XML_CHARSET_UTF8;
    blob.cbData = strlen( doc_valid );
    blob.pbData = (BYTE *)doc_valid;
    hr = CryptXmlOpenToDecode( NULL, 0, NULL, 0, &blob, &doc );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = CryptXmlGetDocContext( doc, &ctx );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    *key = ctx->rgpSignature[0]->pKeyInfo->hVerifyKey;
    return doc;
}

/* decodes a document with one signature and one reference and checks the result of verifying it */
#define check_single( a, b, c, d, e, f, g, h, i, j ) check_single_( __LINE__, a, b, c, d, e, f, g, h, i, j )
static void check_single_( unsigned int line, const char *xml, HRESULT open_hr, BCRYPT_KEY_HANDLE key,
                           const char *secret, HRESULT verify_hr, DWORD sig_error, DWORD sig_info, DWORD ref_error,
                           DWORD ref_info, DWORD flags )
{
    const CRYPT_XML_SIGNATURE *sig;
    const CRYPT_XML_DOC_CTXT *ctx;
    CRYPT_XML_BLOB blob;
    HCRYPTXML doc;
    HRESULT hr;

    blob.dwCharset = CRYPT_XML_CHARSET_UTF8;
    blob.cbData = strlen( xml );
    blob.pbData = (BYTE *)xml;
    doc = (HCRYPTXML)0xdeadbeef;
    hr = CryptXmlOpenToDecode( NULL, flags, NULL, 0, &blob, &doc );
    ok_(__FILE__, line)( hr == open_hr, "got open hr %#lx.\n", hr );
    if (FAILED(hr))
    {
        ok_(__FILE__, line)( doc == NULL, "got handle %p.\n", doc );
        return;
    }

    hr = CryptXmlGetDocContext( doc, &ctx );
    ok_(__FILE__, line)( hr == S_OK, "got hr %#lx.\n", hr );
    ok_(__FILE__, line)( ctx->cSignature == 1, "got cSignature %lu.\n", ctx->cSignature );
    sig = ctx->rgpSignature[0];
    ok_(__FILE__, line)( sig->SignedInfo.cReference == 1, "got cReference %lu.\n", sig->SignedInfo.cReference );
    if (secret)
    {
        hr = CryptXmlSetHMACSecret( sig->hSignature, (const BYTE *)secret, strlen( secret ) );
        ok_(__FILE__, line)( hr == S_OK, "got hr %#lx.\n", hr );
    }
    hr = CryptXmlVerifySignature( sig->hSignature, key, 0 );
    ok_(__FILE__, line)( hr == verify_hr, "got verify hr %#lx.\n", hr );
    check_status2_( line, sig->hSignature, sig_error, sig_info );
    check_status2_( line, sig->SignedInfo.rgpReference[0]->hReference, ref_error, ref_info );
    check_status2_( line, doc, sig_error, sig_info & ~DIGEST_VALID );
    hr = CryptXmlClose( doc );
    ok_(__FILE__, line)( hr == S_OK, "got hr %#lx.\n", hr );
}

static void test_identifiers(void)
{
    BCRYPT_KEY_HANDLE key;
    HCRYPTXML keydoc;

    keydoc = open_rsa_key( &key );

    /* two elements of the same name fail the decode, in either order, whatever the attribute's case or namespace,
     * also inside the signature and when no reference uses the name */
    check_single( rv_id_dup_first, CRYPT_XML_E_NON_UNIQUE_ID, key, NULL, 0, 0, 0, 0, 0, 0 );
    check_single( rv_id_dup_second, CRYPT_XML_E_NON_UNIQUE_ID, key, NULL, 0, 0, 0, 0, 0, 0 );
    check_single( rv_id_mixed_dup, CRYPT_XML_E_NON_UNIQUE_ID, key, NULL, 0, 0, 0, 0, 0, 0 );
    check_single( rv_id_mixed_dup_rev, CRYPT_XML_E_NON_UNIQUE_ID, key, NULL, 0, 0, 0, 0, 0, 0 );
    check_single( rv_id_dup_in_sig, CRYPT_XML_E_NON_UNIQUE_ID, key, NULL, 0, 0, 0, 0, 0, 0 );
    check_single( rv_xmlid_dup, CRYPT_XML_E_NON_UNIQUE_ID, key, NULL, 0, 0, 0, 0, 0, 0 );
    check_single( rv_dup_unref, CRYPT_XML_E_NON_UNIQUE_ID, key, NULL, 0, 0, 0, 0, 0, 0 );
    check_single( rv_dup_nosig, CRYPT_XML_E_NON_UNIQUE_ID, key, NULL, 0, 0, 0, 0, 0, 0 );
    check_single( rv_dup_wsu, CRYPT_XML_E_NON_UNIQUE_ID, key, NULL, 0, 0, 0, 0, 0, 0 );
    check_single( rv_dup_ID_case, CRYPT_XML_E_NON_UNIQUE_ID, key, NULL, 0, 0, 0, 0, 0, 0 );

    /* the attributes that name an element; two names of one element are no duplicate; other attributes are no name */
    check_single( rv_id_upper, S_OK, key, NULL, S_OK, 0, SIG_VALID | DIGEST_VALID, 0, INTERNAL | DIGEST_VALID, 0 );
    check_single( rv_id_lower, S_OK, key, NULL, S_OK, 0, SIG_VALID | DIGEST_VALID, 0, INTERNAL | DIGEST_VALID, 0 );
    check_single( rv_id_foreign, S_OK, key, NULL, S_OK, 0, SIG_VALID | DIGEST_VALID, 0, INTERNAL | DIGEST_VALID, 0 );
    check_single( rv_id_two_attrs, S_OK, key, NULL, S_OK, 0, SIG_VALID | DIGEST_VALID, 0, INTERNAL | DIGEST_VALID, 0 );
    check_single( rv_dup_other_attr, S_OK, key, NULL, S_OK, 0, SIG_VALID | DIGEST_VALID, 0, INTERNAL | DIGEST_VALID, 0 );

    /* an element named by xml:id is found but its digest never matches; 32-bit Windows 11 crashes here */
    if (sizeof(void *) == 8 || !strcmp( winetest_platform, "wine" ))
        check_single( rv_id_xml, S_OK, key, NULL, S_OK, DIGEST_INVALID, SIG_VALID, DIGEST_INVALID, INTERNAL, 0 );

    CryptXmlClose( keydoc );
}

static void test_c14n11(void)
{
    BCRYPT_KEY_HANDLE key;
    HCRYPTXML keydoc;

    keydoc = open_rsa_key( &key );

    /* Canonical XML 1.1 is not supported: for SignedInfo the decode fails, as a transform the verification */
    check_single( rv_c14n11_signedinfo, CRYPT_XML_E_TRANSFORM, key, NULL, 0, 0, 0, 0, 0, 0 );
    check_single( rv_c14n11_transform, S_OK, key, NULL, CRYPT_XML_E_TRANSFORM, 0, SIG_VALID, 0, INTERNAL, 0 );
    /* so an xml:base added to an ancestor after signing (c14n11_ancestor_base_tamper) is never reported valid */
    check_single( rv_c14n11_base, S_OK, key, NULL, CRYPT_XML_E_TRANSFORM, 0, SIG_VALID, 0, INTERNAL, 0 );
    check_single( rv_c14n11_base_tamper, S_OK, key, NULL, CRYPT_XML_E_TRANSFORM, 0, SIG_VALID, 0, INTERNAL, 0 );
    /* Canonical XML 1.0 inherits no xml:base into an element that has its own: by its definition the change
     * is outside the signed bytes */
    check_single( rv_c14n10_base, S_OK, key, NULL, S_OK, 0, SIG_VALID | DIGEST_VALID, 0, INTERNAL | DIGEST_VALID, 0 );
    check_single( rv_c14n10_base_tamper, S_OK, key, NULL, S_OK, 0, SIG_VALID | DIGEST_VALID, 0,
                  INTERNAL | DIGEST_VALID, 0 );

    CryptXmlClose( keydoc );
}

static void test_exclusive_prefix_list(void)
{
    BCRYPT_KEY_HANDLE key;
    HCRYPTXML keydoc;

    keydoc = open_rsa_key( &key );

    /* a reference's exclusive canonicalization with parameters is refused, so PrefixList="#default" and a reset of
     * the default namespace added after signing (exclusive_default_namespace_reset_tamper) are never valid */
    check_single( rv_exc_default, S_OK, key, NULL, CRYPT_XML_E_TRANSFORM, 0, SIG_VALID, 0,
                  INTERNAL | CRYPT_XML_STATUS_DIGESTING, 0 );
    check_single( rv_exc_default_tamper, S_OK, key, NULL, CRYPT_XML_E_TRANSFORM, 0, SIG_VALID, 0,
                  INTERNAL | CRYPT_XML_STATUS_DIGESTING, 0 );
    check_single( rv_exc_prefix_p, S_OK, key, NULL, CRYPT_XML_E_TRANSFORM, 0, SIG_VALID, 0,
                  INTERNAL | CRYPT_XML_STATUS_DIGESTING, 0 );
    check_single( rv_exc_child_other, S_OK, key, NULL, CRYPT_XML_E_TRANSFORM, 0, SIG_VALID, 0,
                  INTERNAL | CRYPT_XML_STATUS_DIGESTING, 0 );

    /* SignedInfo's own method ignores a PrefixList: signed without the #default declaration it is valid,
     * signed with it not */
    check_single( rv_si_default_ignored, S_OK, key, NULL, S_OK, 0, SIG_VALID | DIGEST_VALID, 0,
                  INTERNAL | DIGEST_VALID, 0 );
    check_single( rv_si_default_honoured, S_OK, key, NULL, CRYPT_XML_E_VERIFY_FAILED, SIG_INVALID | NOT_RESOLVED, 0,
                  NOT_RESOLVED, INTERNAL, 0 );

    CryptXmlClose( keydoc );
}

static void test_key_algorithm(void)
{
    BYTE buffer[sizeof(BCRYPT_ECCKEY_BLOB) + sizeof(ec_x) + sizeof(ec_y)];
    BCRYPT_ECCKEY_BLOB *blob = (BCRYPT_ECCKEY_BLOB *)buffer;
    BCRYPT_KEY_HANDLE rsa, ec = NULL;
    BCRYPT_ALG_HANDLE alg;
    HCRYPTXML keydoc;
    WCHAR name[32];
    NTSTATUS status;
    ULONG size;

    keydoc = open_rsa_key( &rsa );
    blob->dwMagic = BCRYPT_ECDSA_PUBLIC_P256_MAGIC;
    blob->cbKey = sizeof(ec_x);
    memcpy( blob + 1, ec_x, sizeof(ec_x) );
    memcpy( (BYTE *)(blob + 1) + sizeof(ec_x), ec_y, sizeof(ec_y) );
    status = BCryptOpenAlgorithmProvider( &alg, BCRYPT_ECDSA_P256_ALGORITHM, NULL, 0 );
    ok( !status, "got %#lx.\n", status );
    status = BCryptImportKeyPair( alg, NULL, BCRYPT_ECCPUBLIC_BLOB, &ec, buffer, sizeof(buffer), 0 );
    ok( !status, "got %#lx.\n", status );

    /* the key's algorithm, which binds it to a signature method */
    status = BCryptGetProperty( rsa, BCRYPT_ALGORITHM_NAME, (UCHAR *)name, sizeof(name), &size, 0 );
    ok( !status, "got %#lx.\n", status );
    ok( !wcscmp( name, L"RSA" ), "got %s.\n", debugstr_w( name ) );
    size = 0;
    status = BCryptGetProperty( rsa, BCRYPT_ALGORITHM_NAME, NULL, 0, &size, 0 );
    ok( !status, "got %#lx.\n", status );
    ok( size == sizeof(L"RSA"), "got %lu.\n", size );
    status = BCryptGetProperty( rsa, BCRYPT_ALGORITHM_NAME, (UCHAR *)name, sizeof(L"RSA") - 2, &size, 0 );
    ok( status == 0xc0000023 /* STATUS_BUFFER_TOO_SMALL */, "got %#lx.\n", status );
    status = BCryptGetProperty( ec, BCRYPT_ALGORITHM_NAME, (UCHAR *)name, sizeof(name), &size, 0 );
    ok( !status, "got %#lx.\n", status );
    ok( !wcscmp( name, L"ECDSA_P256" ), "got %s.\n", debugstr_w( name ) );

    check_single( rv_ecdsa, S_OK, ec, NULL, S_OK, 0, SIG_VALID | DIGEST_VALID, 0, INTERNAL | DIGEST_VALID, 0 );
    check_single( rv_rsa, S_OK, rsa, NULL, S_OK, 0, SIG_VALID | DIGEST_VALID, 0, INTERNAL | DIGEST_VALID, 0 );

    /* a key of another algorithm fails, in both directions, also with a signature value the key does verify */
    check_single( rv_ecdsa, S_OK, rsa, NULL, CRYPT_XML_E_VERIFY_FAILED, SIG_INVALID | NOT_RESOLVED, 0,
                  NOT_RESOLVED, INTERNAL, 0 );
    check_single( rv_rsa, S_OK, ec, NULL, CRYPT_XML_E_VERIFY_FAILED, SIG_INVALID | NOT_RESOLVED, 0,
                  NOT_RESOLVED, INTERNAL, 0 );
    check_single( rv_rsa_uri_ecdsa_sig, S_OK, ec, NULL, CRYPT_XML_E_VERIFY_FAILED, SIG_INVALID | NOT_RESOLVED, 0,
                  NOT_RESOLVED, INTERNAL, 0 );

    /* HMAC takes no key */
    check_single( rv_hmac, S_OK, rsa, "secret", CRYPT_XML_E_VERIFY_FAILED, SIG_INVALID | NOT_RESOLVED, 0,
                  NOT_RESOLVED, INTERNAL, 0 );
    check_single( rv_hmac, S_OK, ec, "secret", CRYPT_XML_E_VERIFY_FAILED, SIG_INVALID | NOT_RESOLVED, 0,
                  NOT_RESOLVED, INTERNAL, 0 );
    check_single( rv_hmac, S_OK, NULL, "secret", S_OK, 0, SIG_VALID | DIGEST_VALID, 0, INTERNAL | DIGEST_VALID, 0 );

    BCryptDestroyKey( ec );
    BCryptCloseAlgorithmProvider( alg, 0 );
    CryptXmlClose( keydoc );
}

static void test_adjacent_text(void)
{
    static const char unit[] = "<![CDATA[x]]>";
    const CRYPT_XML_DOC_CTXT *ctx;
    BCRYPT_KEY_HANDLE key;
    HCRYPTXML keydoc, doc;
    CRYPT_XML_BLOB blob;
    unsigned int i, count = 200000;
    char *buf, *p;
    HRESULT hr;

    keydoc = open_rsa_key( &key );

    /* text and CDATA sections form one text node */
    check_single( rv_cdata_split, S_OK, key, NULL, S_OK, 0, SIG_VALID | DIGEST_VALID, 0, INTERNAL | DIGEST_VALID, 0 );

    /* many adjacent sections cost linear time and memory (adjacent_cdata_memory_bound) */
    buf = malloc( 3 + count * (sizeof(unit) - 1) + 5 );
    strcpy( buf, "<r>" );
    for (i = 0, p = buf + 3; i < count; i++, p += sizeof(unit) - 1) memcpy( p, unit, sizeof(unit) - 1 );
    strcpy( p, "</r>" );
    blob.dwCharset = CRYPT_XML_CHARSET_UTF8;
    blob.cbData = strlen( buf );
    blob.pbData = (BYTE *)buf;
    doc = NULL;
    hr = CryptXmlOpenToDecode( NULL, 0, NULL, 0, &blob, &doc );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = CryptXmlGetDocContext( doc, &ctx );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !ctx->cSignature, "got cSignature %lu.\n", ctx->cSignature );
    CryptXmlClose( doc );
    free( buf );

    CryptXmlClose( keydoc );
}

static HRESULT open_doc( const char *xml, SIZE_T len, const CRYPT_XML_PROPERTY *props, ULONG count, ULONG *sigs )
{
    const CRYPT_XML_DOC_CTXT *ctx;
    CRYPT_XML_BLOB blob;
    HCRYPTXML doc = (HCRYPTXML)0xdeadbeef;
    HRESULT hr;

    blob.dwCharset = CRYPT_XML_CHARSET_UTF8;
    blob.cbData = len;
    blob.pbData = (BYTE *)xml;
    hr = CryptXmlOpenToDecode( NULL, 0, props, count, &blob, &doc );
    if (FAILED(hr))
    {
        ok( doc == NULL, "got handle %p.\n", doc );
        return hr;
    }
    CryptXmlGetDocContext( doc, &ctx );
    if (sigs) *sigs = ctx->cSignature;
    CryptXmlClose( doc );
    return hr;
}

/* "<e>" repeated, then the text, then "</e>" repeated */
static char *nested( unsigned int depth, const char *inner )
{
    char *buf = malloc( depth * 7 + strlen( inner ) + 1 ), *p = buf;
    unsigned int i;

    for (i = 0; i < depth; i++, p += 3) memcpy( p, "<e>", 3 );
    strcpy( p, inner );
    p += strlen( inner );
    for (i = 0; i < depth; i++, p += 4) memcpy( p, "</e>", 4 );
    *p = 0;
    return buf;
}

static void test_limits(void)
{
    CRYPT_XML_PROPERTY props[2];
    ULONG value, other, sigs;
    unsigned int i;
    char *buf, *p;
    HRESULT hr;

    /* at most 16 signatures by default */
    sigs = 0;
    hr = open_doc( rv_two_sigs, strlen( rv_two_sigs ), NULL, 0, &sigs );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( sigs == 2, "got %lu signatures.\n", sigs );
    hr = open_doc( rv_sigs_17, strlen( rv_sigs_17 ), NULL, 0, NULL );
    ok( hr == CRYPT_XML_E_TOO_MANY_SIGNATURES, "got hr %#lx.\n", hr );

    /* CRYPT_XML_PROPERTY_MAX_SIGNATURES (max_signatures_exceeded) */
    props[0].dwPropId = CRYPT_XML_PROPERTY_MAX_SIGNATURES;
    props[0].pvValue = &value;
    props[0].cbValue = sizeof(value);
    value = 1;
    hr = open_doc( rv_two_sigs, strlen( rv_two_sigs ), props, 1, NULL );
    ok( hr == CRYPT_XML_E_TOO_MANY_SIGNATURES, "got hr %#lx.\n", hr );
    value = 0;
    hr = open_doc( rv_two_sigs, strlen( rv_two_sigs ), props, 1, NULL );
    ok( hr == CRYPT_XML_E_TOO_MANY_SIGNATURES, "got hr %#lx.\n", hr );
    value = 2;
    hr = open_doc( rv_two_sigs, strlen( rv_two_sigs ), props, 1, NULL );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    /* a value of another size is ignored, and so is an unknown property */
    value = 1;
    props[0].cbValue = 2;
    hr = open_doc( rv_two_sigs, strlen( rv_two_sigs ), props, 1, NULL );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    props[0].dwPropId = 99;
    props[0].cbValue = sizeof(value);
    hr = open_doc( rv_two_sigs, strlen( rv_two_sigs ), props, 1, NULL );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    /* CRYPT_XML_PROPERTY_MAX_HEAP_SIZE (max_heap_exceeded); the document's text does not count */
    props[0].dwPropId = CRYPT_XML_PROPERTY_MAX_HEAP_SIZE;
    value = 100;
    hr = open_doc( doc_valid, strlen( doc_valid ), props, 1, NULL );
    ok( hr == WS_E_QUOTA_EXCEEDED, "got hr %#lx.\n", hr );
    value = 1 << 20;
    props[1].dwPropId = CRYPT_XML_PROPERTY_MAX_SIGNATURES;
    props[1].pvValue = &other;
    props[1].cbValue = sizeof(other);
    other = 1;
    hr = open_doc( doc_valid, strlen( doc_valid ), props, 2, &sigs );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( sigs == 1, "got %lu signatures.\n", sigs );
    value = 1 << 24;
    buf = malloc( (8 << 20) + 8 );
    strcpy( buf, "<r>" );
    memset( buf + 3, 'a', 8 << 20 );
    strcpy( buf + 3 + (8 << 20), "</r>" );
    hr = open_doc( buf, strlen( buf ), props, 1, NULL );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    free( buf );

    /* elements nest 31 deep at most */
    buf = nested( 31, "x" );
    hr = open_doc( buf, strlen( buf ), NULL, 0, NULL );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    free( buf );
    buf = nested( 32, "x" );
    hr = open_doc( buf, strlen( buf ), NULL, 0, NULL );
    ok( hr == WS_E_QUOTA_EXCEEDED, "got hr %#lx.\n", hr );
    free( buf );

    /* and have 128 attributes at most */
    buf = malloc( 3 + 129 * 10 + 8 );
    for (i = 128; i <= 129; i++)
    {
        unsigned int j;

        p = buf + sprintf( buf, "<e" );
        for (j = 0; j < i; j++) p += sprintf( p, " a%u=\"1\"", j );
        strcpy( p, "></e>" );
        hr = open_doc( buf, strlen( buf ), NULL, 0, NULL );
        ok( hr == (i == 128 ? S_OK : WS_E_QUOTA_EXCEEDED), "%u attributes: got hr %#lx.\n", i, hr );
    }
    free( buf );
}

struct verify_thread
{
    HCRYPTXML sig;
    LONG      bad;
};

static DWORD WINAPI verify_thread( void *arg )
{
    struct verify_thread *data = arg;
    CRYPT_XML_STATUS status;
    unsigned int i;
    HRESULT hr;

    for (i = 0; i < 500; i++)
    {
        hr = CryptXmlVerifySignature( data->sig, NULL, 0 );
        if (hr != S_OK && hr != CRYPT_XML_E_VERIFY_FAILED) InterlockedIncrement( &data->bad );
        status.cbSize = sizeof(status);
        hr = CryptXmlGetStatus( data->sig, &status );
        if (hr != S_OK) InterlockedIncrement( &data->bad );
    }
    return 0;
}

static void test_concurrency(void)
{
    const CRYPT_XML_DOC_CTXT *ctx;
    struct verify_thread data;
    CRYPT_XML_BLOB blob;
    HCRYPTXML doc;
    HANDLE thread;
    unsigned int i;
    HRESULT hr;

    /* verifying on one thread while another one replaces the HMAC secret (concurrent_verify_set_hmac_secret) */
    blob.dwCharset = CRYPT_XML_CHARSET_UTF8;
    blob.cbData = strlen( rv_hmac );
    blob.pbData = (BYTE *)rv_hmac;
    hr = CryptXmlOpenToDecode( NULL, 0, NULL, 0, &blob, &doc );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = CryptXmlGetDocContext( doc, &ctx );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    data.sig = ctx->rgpSignature[0]->hSignature;
    data.bad = 0;
    hr = CryptXmlSetHMACSecret( data.sig, (const BYTE *)"secret", 6 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    thread = CreateThread( NULL, 0, verify_thread, &data, 0, NULL );
    for (i = 0; i < 2000; i++)
    {
        hr = CryptXmlSetHMACSecret( data.sig, (const BYTE *)(i & 1 ? "wrong" : "secret"), i & 1 ? 5 : 6 );
        if (hr != S_OK) break;
    }
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WaitForSingleObject( thread, INFINITE );
    CloseHandle( thread );
    ok( !data.bad, "%ld unexpected results.\n", data.bad );

    /* the last secret is the right one */
    hr = CryptXmlSetHMACSecret( data.sig, (const BYTE *)"secret", 6 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = CryptXmlVerifySignature( data.sig, NULL, 0 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = CryptXmlClose( doc );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    /* CRYPT_XML_FLAG_NO_SERIALIZE leaves the serialization to the caller */
    check_single( rv_hmac, S_OK, NULL, "secret", S_OK, 0, SIG_VALID | DIGEST_VALID, 0, INTERNAL | DIGEST_VALID,
                  CRYPT_XML_FLAG_NO_SERIALIZE );
}

static void test_hmac_output_length(void)
{
    /* HMACOutputLength is not read: the whole HMAC must match, so truncated values fail whatever is declared,
     * and full values pass whatever is declared (zero, below the minimum, shorter than the HMAC) */
    check_single( rv_hmac_len_256, S_OK, NULL, "secret", S_OK, 0, SIG_VALID | DIGEST_VALID, 0,
                  INTERNAL | DIGEST_VALID, 0 );
    check_single( rv_hmac_len_128_full, S_OK, NULL, "secret", S_OK, 0, SIG_VALID | DIGEST_VALID, 0,
                  INTERNAL | DIGEST_VALID, 0 );
    check_single( rv_hmac_len_8_full, S_OK, NULL, "secret", S_OK, 0, SIG_VALID | DIGEST_VALID, 0,
                  INTERNAL | DIGEST_VALID, 0 );
    check_single( rv_hmac_len_0_full, S_OK, NULL, "secret", S_OK, 0, SIG_VALID | DIGEST_VALID, 0,
                  INTERNAL | DIGEST_VALID, 0 );
    check_single( rv_hmac_len_160_trunc, S_OK, NULL, "secret", CRYPT_XML_E_VERIFY_FAILED, SIG_INVALID | NOT_RESOLVED,
                  0, NOT_RESOLVED, INTERNAL, 0 );
    check_single( rv_hmac_len_128_trunc, S_OK, NULL, "secret", CRYPT_XML_E_VERIFY_FAILED, SIG_INVALID | NOT_RESOLVED,
                  0, NOT_RESOLVED, INTERNAL, 0 );
    check_single( rv_hmac_len_80_trunc, S_OK, NULL, "secret", CRYPT_XML_E_VERIFY_FAILED, SIG_INVALID | NOT_RESOLVED,
                  0, NOT_RESOLVED, INTERNAL, 0 );
}

static void hash_data( const WCHAR *alg_id, const char *secret, const void *data, ULONG len, BYTE *hash )
{
    BCRYPT_ALG_HANDLE alg;
    BCRYPT_HASH_HANDLE handle;
    NTSTATUS status;

    status = BCryptOpenAlgorithmProvider( &alg, alg_id, NULL, secret ? BCRYPT_ALG_HANDLE_HMAC_FLAG : 0 );
    ok( !status, "got %#lx.\n", status );
    status = BCryptCreateHash( alg, &handle, NULL, 0, (UCHAR *)secret, secret ? strlen( secret ) : 0, 0 );
    ok( !status, "got %#lx.\n", status );
    status = BCryptHashData( handle, (UCHAR *)data, len, 0 );
    ok( !status, "got %#lx.\n", status );
    status = BCryptFinishHash( handle, hash, 32, 0 );
    ok( !status, "got %#lx.\n", status );
    BCryptDestroyHash( handle );
    BCryptCloseAlgorithmProvider( alg, 0 );
}

static char *base64( const BYTE *data, ULONG len, char *out )
{
    static const char table[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    char *p = out;
    ULONG i;

    for (i = 0; i < len; i += 3)
    {
        DWORD v = data[i] << 16 | (i + 1 < len ? data[i + 1] << 8 : 0) | (i + 2 < len ? data[i + 2] : 0);
        *p++ = table[v >> 18];
        *p++ = table[(v >> 12) & 63];
        *p++ = i + 1 < len ? table[(v >> 6) & 63] : '=';
        *p++ = i + 2 < len ? table[v & 63] : '=';
    }
    *p = 0;
    return out;
}

/* Builds <r>DATA<Signature/></r>, signed with HMAC-SHA256 ("secret") over a reference to #d, whose canonical
 * form is CANONICAL. The test makes large documents this way. */
static char *make_hmac_doc( const char *data, const char *canonical )
{
    static const char si_start[] = "<ds:SignedInfo xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\">";
    static const char si_body[] =
        "<ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/TR/2001/REC-xml-c14n-20010315\">"
        "</ds:CanonicalizationMethod>"
        "<ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#hmac-sha256\"></ds:SignatureMethod>"
        "<ds:Reference URI=\"#d\"><ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\">"
        "</ds:DigestMethod><ds:DigestValue>%s</ds:DigestValue></ds:Reference></ds:SignedInfo>";
    char digest64[64], value64[64], body[1024], signed_info[1024], *doc;
    BYTE hash[32];

    hash_data( BCRYPT_SHA256_ALGORITHM, NULL, canonical, strlen( canonical ), hash );
    sprintf( body, si_body, base64( hash, 32, digest64 ) );
    sprintf( signed_info, "%s%s", si_start, body );
    hash_data( BCRYPT_SHA256_ALGORITHM, "secret", signed_info, strlen( signed_info ), hash );
    base64( hash, 32, value64 );

    doc = malloc( strlen( data ) + 1024 );
    sprintf( doc, "<r>%s<ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo>%s"
             "<ds:SignatureValue>%s</ds:SignatureValue></ds:Signature></r>", data, body, value64 );
    return doc;
}

static void test_large_canonical_forms(void)
{
    unsigned int count = 4 << 20;
    char *data, *canonical, *doc, *p;
    unsigned int i;

    /* each '>' becomes "&gt;" in the canonical form: 4 Mi characters grow to 16 Mi, through many buffer
     * growths and one UTF-8 conversion, and the digest covers all of it */
    data = malloc( count + 32 );
    canonical = malloc( count * 4 + 32 );
    p = data + sprintf( data, "<Data Id=\"d\">" );
    memset( p, '>', count );
    strcpy( p + count, "</Data>" );
    p = canonical + sprintf( canonical, "<Data Id=\"d\">" );
    for (i = 0; i < count; i++, p += 4) memcpy( p, "&gt;", 4 );
    strcpy( p, "</Data>" );

    doc = make_hmac_doc( data, canonical );
    check_single( doc, S_OK, NULL, "secret", S_OK, 0, SIG_VALID | DIGEST_VALID, 0, INTERNAL | DIGEST_VALID, 0 );
    /* the last character counts as much as the first */
    p = strstr( doc, "</Data>" );
    p[-1] = 'x';
    check_single( doc, S_OK, NULL, "secret", S_OK, DIGEST_INVALID, SIG_VALID, DIGEST_INVALID, INTERNAL, 0 );
    free( doc );

    free( canonical );
    free( data );
}

struct close_thread
{
    HCRYPTXML sig;
    HANDLE    started;
    LONG      calls;
    LONG      closed;   /* calls answered CRYPT_XML_E_HANDLE */
    LONG      bad;
};

static DWORD WINAPI close_thread( void *arg )
{
    struct close_thread *data = arg;
    CRYPT_XML_STATUS status;
    HRESULT hr;

    for (;;)
    {
        hr = CryptXmlVerifySignature( data->sig, NULL, 0 );
        if (InterlockedIncrement( &data->calls ) == 4) SetEvent( data->started );
        if (hr == CRYPT_XML_E_HANDLE) break;
        if (hr != S_OK) InterlockedIncrement( &data->bad );
        status.cbSize = sizeof(status);
        hr = CryptXmlGetStatus( data->sig, &status );
        if (hr == CRYPT_XML_E_HANDLE) break;
        if (hr != S_OK) InterlockedIncrement( &data->bad );
    }
    InterlockedIncrement( &data->closed );
    return 0;
}

static void test_concurrent_close(void)
{
    const CRYPT_XML_DOC_CTXT *ctx;
    struct close_thread data;
    CRYPT_XML_BLOB blob;
    HANDLE threads[3];
    HCRYPTXML doc;
    char *xml, *data_xml, *canonical;
    unsigned int i, count = 1 << 18;
    HRESULT hr;

    /* On Windows a handle of a closed document points to freed memory, so only Wine can be asked whether calls
     * racing with CryptXmlClose (one running, others waiting for the lookup or the document's lock) are safe. */
    if (strcmp( winetest_platform, "wine" ))
    {
        skip( "calls racing with CryptXmlClose are undefined on Windows\n" );
        return;
    }

    /* a document that takes a while to verify, so that calls overlap the close */
    data_xml = malloc( count + 32 );
    canonical = malloc( count * 4 + 32 );
    strcpy( data_xml, "<Data Id=\"d\">" );
    memset( data_xml + 13, '>', count );
    strcpy( data_xml + 13 + count, "</Data>" );
    strcpy( canonical, "<Data Id=\"d\">" );
    for (i = 0; i < count; i++) memcpy( canonical + 13 + i * 4, "&gt;", 4 );
    strcpy( canonical + 13 + count * 4, "</Data>" );
    xml = make_hmac_doc( data_xml, canonical );

    blob.dwCharset = CRYPT_XML_CHARSET_UTF8;
    blob.cbData = strlen( xml );
    blob.pbData = (BYTE *)xml;
    hr = CryptXmlOpenToDecode( NULL, 0, NULL, 0, &blob, &doc );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = CryptXmlGetDocContext( doc, &ctx );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    data.sig = ctx->rgpSignature[0]->hSignature;
    hr = CryptXmlSetHMACSecret( data.sig, (const BYTE *)"secret", 6 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    data.started = CreateEventW( NULL, TRUE, FALSE, NULL );
    data.calls = data.closed = data.bad = 0;

    for (i = 0; i < ARRAY_SIZE(threads); i++) threads[i] = CreateThread( NULL, 0, close_thread, &data, 0, NULL );
    WaitForSingleObject( data.started, INFINITE );
    hr = CryptXmlClose( doc );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WaitForMultipleObjects( ARRAY_SIZE(threads), threads, TRUE, INFINITE );
    for (i = 0; i < ARRAY_SIZE(threads); i++) CloseHandle( threads[i] );
    CloseHandle( data.started );

    ok( !data.bad, "%ld unexpected results.\n", data.bad );
    ok( data.closed == ARRAY_SIZE(threads), "%ld threads saw the close.\n", data.closed );
    /* the handles are gone */
    hr = CryptXmlClose( doc );
    ok( hr == CRYPT_XML_E_HANDLE, "got hr %#lx.\n", hr );
    hr = CryptXmlVerifySignature( data.sig, NULL, 0 );
    ok( hr == CRYPT_XML_E_HANDLE, "got hr %#lx.\n", hr );

    free( xml );
    free( canonical );
    free( data_xml );
}

static void test_xml_attributes(void)
{
    BCRYPT_KEY_HANDLE key;
    HCRYPTXML keydoc;

    /* An element that has or inherits xml:* attributes other than xml:base never matches its digest; 32-bit
     * Windows 11 crashes here. (xml:base itself is covered by test_c14n11.) */
    if (sizeof(void *) != 8 && strcmp( winetest_platform, "wine" ))
    {
        skip( "32-bit Windows crashes on references to elements with xml:* attributes\n" );
        return;
    }
    keydoc = open_rsa_key( &key );
    check_single( rv_xmllang_on, S_OK, key, NULL, S_OK, DIGEST_INVALID, SIG_VALID, DIGEST_INVALID, INTERNAL, 0 );
    check_single( rv_inherit_yes, S_OK, key, NULL, S_OK, DIGEST_INVALID, SIG_VALID, DIGEST_INVALID, INTERNAL, 0 );
    check_single( rv_id_xml_and_Id, S_OK, key, NULL, S_OK, DIGEST_INVALID, SIG_VALID, DIGEST_INVALID, INTERNAL, 0 );
    /* on a descendant they are canonicalized normally */
    check_single( rv_xmlspace_child, S_OK, key, NULL, S_OK, 0, SIG_VALID | DIGEST_VALID, 0, INTERNAL | DIGEST_VALID, 0 );
    CryptXmlClose( keydoc );
}

static void test_empty_values(void)
{
    /* an empty DigestValue or SignatureValue fails the decode */
    check_single( rv_empty_digest, CRYPT_XML_E_UNEXPECTED_XML, NULL, NULL, 0, 0, 0, 0, 0, 0 );
    check_single( rv_hmac_empty_tag, CRYPT_XML_E_UNEXPECTED_XML, NULL, NULL, 0, 0, 0, 0, 0, 0 );
}

static void test_hmac_output_length_format(void)
{
    /* HMACOutputLength must be a 32-bit unsigned number, surrounding white space and leading zeros allowed */
    check_single( rv_hmac_len_huge, S_OK, NULL, "secret", S_OK, 0, SIG_VALID | DIGEST_VALID, 0, INTERNAL | DIGEST_VALID, 0 );
    check_single( rv_hmac_len_max, S_OK, NULL, "secret", S_OK, 0, SIG_VALID | DIGEST_VALID, 0, INTERNAL | DIGEST_VALID, 0 );
    check_single( rv_hmac_len_space, S_OK, NULL, "secret", S_OK, 0, SIG_VALID | DIGEST_VALID, 0, INTERNAL | DIGEST_VALID, 0 );
    check_single( rv_hmac_len_tab, S_OK, NULL, "secret", S_OK, 0, SIG_VALID | DIGEST_VALID, 0, INTERNAL | DIGEST_VALID, 0 );
    check_single( rv_hmac_len_zero_lead, S_OK, NULL, "secret", S_OK, 0, SIG_VALID | DIGEST_VALID, 0,
                  INTERNAL | DIGEST_VALID, 0 );
    check_single( rv_hmac_len_neg0, S_OK, NULL, "secret", S_OK, 0, SIG_VALID | DIGEST_VALID, 0, INTERNAL | DIGEST_VALID, 0 );
    /* out of range */
    check_single( rv_hmac_len_neg, WS_E_NUMERIC_OVERFLOW, NULL, NULL, 0, 0, 0, 0, 0, 0 );
    check_single( rv_hmac_len_over, WS_E_NUMERIC_OVERFLOW, NULL, NULL, 0, 0, 0, 0, 0, 0 );
    /* not a number */
    check_single( rv_hmac_len_text, WS_E_INVALID_FORMAT, NULL, NULL, 0, 0, 0, 0, 0, 0 );
    check_single( rv_hmac_len_plus, WS_E_INVALID_FORMAT, NULL, NULL, 0, 0, 0, 0, 0, 0 );
    check_single( rv_hmac_len_empty, WS_E_INVALID_FORMAT, NULL, NULL, 0, 0, 0, 0, 0, 0 );
    check_single( rv_hmac_len_i64max1, WS_E_INVALID_FORMAT, NULL, NULL, 0, 0, 0, 0, 0, 0 );
    check_single( rv_hmac_len_u64max, WS_E_INVALID_FORMAT, NULL, NULL, 0, 0, 0, 0, 0, 0 );
    check_single( rv_hmac_len_big64, WS_E_INVALID_FORMAT, NULL, NULL, 0, 0, 0, 0, 0, 0 );
}

static void test_more_negatives(void)
{
    BCRYPT_KEY_HANDLE rsa, dsa = NULL, aes = NULL, rsa_sign = NULL;
    BCRYPT_ALG_HANDLE dsa_alg, aes_alg, rsa_sign_alg;
    BYTE blob[1024];
    HCRYPTXML keydoc;
    NTSTATUS status;
    ULONG size, sigs;
    unsigned int i;
    char *buf, *p;
    HRESULT hr;

    keydoc = open_rsa_key( &rsa );

    /* Canonical XML 1.1 with comments, for SignedInfo and as a transform */
    check_single( rv_c14n11c_signedinfo, CRYPT_XML_E_TRANSFORM, rsa, NULL, 0, 0, 0, 0, 0, 0 );
    check_single( rv_c14n11c_transform, S_OK, rsa, NULL, CRYPT_XML_E_TRANSFORM, 0, SIG_VALID, 0, INTERNAL, 0 );

    /* identifier values are compared case-sensitively; one element's two names and a third element */
    check_single( rv_id_value_case, S_OK, rsa, NULL, S_OK, 0, SIG_VALID | DIGEST_VALID, 0, INTERNAL | DIGEST_VALID, 0 );
    check_single( rv_id_same_then_third, CRYPT_XML_E_NON_UNIQUE_ID, rsa, NULL, 0, 0, 0, 0, 0, 0 );

    /* HMAC values changed in the first or last byte, or cut to one byte */
    check_single( rv_hmac_first_byte, S_OK, NULL, "secret", CRYPT_XML_E_VERIFY_FAILED, SIG_INVALID | NOT_RESOLVED, 0,
                  NOT_RESOLVED, INTERNAL, 0 );
    check_single( rv_hmac_last_byte, S_OK, NULL, "secret", CRYPT_XML_E_VERIFY_FAILED, SIG_INVALID | NOT_RESOLVED, 0,
                  NOT_RESOLVED, INTERNAL, 0 );
    check_single( rv_hmac_one_byte_tag, S_OK, NULL, "secret", CRYPT_XML_E_VERIFY_FAILED, SIG_INVALID | NOT_RESOLVED,
                  0, NOT_RESOLVED, INTERNAL, 0 );

    /* DSA and symmetric keys never verify an RSA or HMAC method; an RSA_SIGN key does verify an RSA one */
    status = BCryptOpenAlgorithmProvider( &dsa_alg, BCRYPT_DSA_ALGORITHM, NULL, 0 );
    ok( !status, "got %#lx.\n", status );
    status = BCryptGenerateKeyPair( dsa_alg, &dsa, 1024, 0 );
    ok( !status, "got %#lx.\n", status );
    status = BCryptFinalizeKeyPair( dsa, 0 );
    ok( !status, "got %#lx.\n", status );
    status = BCryptOpenAlgorithmProvider( &aes_alg, BCRYPT_AES_ALGORITHM, NULL, 0 );
    ok( !status, "got %#lx.\n", status );
    status = BCryptGenerateSymmetricKey( aes_alg, &aes, NULL, 0, (UCHAR *)"0123456789abcdef", 16, 0 );
    ok( !status, "got %#lx.\n", status );
    status = BCryptExportKey( rsa, NULL, BCRYPT_RSAPUBLIC_BLOB, blob, sizeof(blob), &size, 0 );
    ok( !status, "got %#lx.\n", status );
    status = BCryptOpenAlgorithmProvider( &rsa_sign_alg, BCRYPT_RSA_SIGN_ALGORITHM, NULL, 0 );
    ok( !status, "got %#lx.\n", status );
    status = BCryptImportKeyPair( rsa_sign_alg, NULL, BCRYPT_RSAPUBLIC_BLOB, &rsa_sign, blob, size, 0 );
    ok( !status, "got %#lx.\n", status );

    check_single( rv_rsa, S_OK, dsa, NULL, CRYPT_XML_E_VERIFY_FAILED, SIG_INVALID | NOT_RESOLVED, 0,
                  NOT_RESOLVED, INTERNAL, 0 );
    check_single( rv_rsa, S_OK, aes, NULL, CRYPT_XML_E_VERIFY_FAILED, SIG_INVALID | NOT_RESOLVED, 0,
                  NOT_RESOLVED, INTERNAL, 0 );
    check_single( rv_hmac, S_OK, aes, "secret", CRYPT_XML_E_VERIFY_FAILED, SIG_INVALID | NOT_RESOLVED, 0,
                  NOT_RESOLVED, INTERNAL, 0 );
    check_single( rv_rsa, S_OK, rsa_sign, NULL, S_OK, 0, SIG_VALID | DIGEST_VALID, 0, INTERNAL | DIGEST_VALID, 0 );

    BCryptDestroyKey( rsa_sign );
    BCryptDestroyKey( aes );
    BCryptDestroyKey( dsa );
    BCryptCloseAlgorithmProvider( rsa_sign_alg, 0 );
    BCryptCloseAlgorithmProvider( aes_alg, 0 );
    BCryptCloseAlgorithmProvider( dsa_alg, 0 );
    CryptXmlClose( keydoc );

    /* exactly the default number of signatures */
    sigs = 0;
    hr = open_doc( rv_sigs_16, strlen( rv_sigs_16 ), NULL, 0, &sigs );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( sigs == 16, "got %lu signatures.\n", sigs );

    /* an empty element counts at the depth limit too */
    buf = malloc( 4096 );
    for (i = 30; i <= 31; i++)
    {
        unsigned int j;

        p = buf;
        for (j = 0; j < i; j++) p += sprintf( p, "<e>" );
        p += sprintf( p, "<e/>" );
        for (j = 0; j < i; j++) p += sprintf( p, "</e>" );
        hr = open_doc( buf, strlen( buf ), NULL, 0, NULL );
        ok( hr == (i == 30 ? S_OK : WS_E_QUOTA_EXCEEDED), "depth %u: got hr %#lx.\n", i + 1, hr );
    }
    /* namespace declarations count as attributes */
    for (i = 126; i <= 127; i++)
    {
        unsigned int j;

        p = buf + sprintf( buf, "<e xmlns:n=\"urn:n\" xmlns=\"urn:d\"" );
        for (j = 0; j < i; j++) p += sprintf( p, " a%u=\"1\"", j );
        strcpy( p, "></e>" );
        hr = open_doc( buf, strlen( buf ), NULL, 0, NULL );
        ok( hr == (i == 126 ? S_OK : WS_E_QUOTA_EXCEEDED), "%u attributes: got hr %#lx.\n", i + 2, hr );
    }
    free( buf );
}

static void test_attribute_line_ends(void)
{
    const CRYPT_XML_DOC_CTXT *ctx;
    BCRYPT_KEY_HANDLE key;
    CRYPT_XML_BLOB blob;
    HCRYPTXML keydoc, doc;
    WCHAR *xml16;
    int len;
    HRESULT hr;

    keydoc = open_rsa_key( &key );

    /* native cryptxml makes a literal CR LF in an attribute value two spaces (XML, and xmllite, make one) */
    check_single( rv_attr_crlf_native, S_OK, key, NULL, S_OK, 0, SIG_VALID | DIGEST_VALID, 0, INTERNAL | DIGEST_VALID, 0 );
    check_single( rv_attr_crlf_one_space, S_OK, key, NULL, S_OK, DIGEST_INVALID, SIG_VALID, DIGEST_INVALID, INTERNAL, 0 );
    /* in text it is one line feed, quote characters in text aside */
    check_single( rv_text_crlf, S_OK, key, NULL, S_OK, 0, SIG_VALID | DIGEST_VALID, 0, INTERNAL | DIGEST_VALID, 0 );

    /* the same in UTF-16 */
    len = MultiByteToWideChar( CP_UTF8, 0, rv_attr_crlf_native, -1, NULL, 0 );
    xml16 = malloc( len * sizeof(WCHAR) );
    MultiByteToWideChar( CP_UTF8, 0, rv_attr_crlf_native, -1, xml16, len );
    blob.dwCharset = CRYPT_XML_CHARSET_UTF16LE;
    blob.cbData = (len - 1) * sizeof(WCHAR);
    blob.pbData = (BYTE *)xml16;
    hr = CryptXmlOpenToDecode( NULL, 0, NULL, 0, &blob, &doc );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        hr = CryptXmlGetDocContext( doc, &ctx );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = CryptXmlVerifySignature( ctx->rgpSignature[0]->hSignature, key, 0 );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        check_status2( ctx->rgpSignature[0]->hSignature, 0, SIG_VALID | DIGEST_VALID );
        CryptXmlClose( doc );
    }
    free( xml16 );

    CryptXmlClose( keydoc );
}

/* opens a document given as bytes, verifies its signature with key and returns the verification's HRESULT, or the
 * open's when it fails */
static HRESULT open_and_verify( const BYTE *data, ULONG size, CRYPT_XML_CHARSET charset, BCRYPT_KEY_HANDLE key,
                                DWORD *sig_error )
{
    const CRYPT_XML_DOC_CTXT *ctx;
    CRYPT_XML_STATUS status;
    CRYPT_XML_BLOB blob;
    HCRYPTXML doc = (HCRYPTXML)0xdeadbeef;
    HRESULT hr;

    blob.dwCharset = charset;
    blob.cbData = size;
    blob.pbData = (BYTE *)data;
    *sig_error = 0xdeadbeef;
    hr = CryptXmlOpenToDecode( NULL, 0, NULL, 0, &blob, &doc );
    if (FAILED(hr))
    {
        ok( doc == NULL, "got handle %p.\n", doc );
        return hr;
    }
    CryptXmlGetDocContext( doc, &ctx );
    hr = CryptXmlVerifySignature( ctx->rgpSignature[0]->hSignature, key, 0 );
    status.cbSize = sizeof(status);
    CryptXmlGetStatus( ctx->rgpSignature[0]->hSignature, &status );
    *sig_error = status.dwErrorStatus;
    CryptXmlClose( doc );
    return hr;
}

/* the document as UTF-16 bytes, with a byte order mark when bom is set, plus extra bytes of zero */
static BYTE *to_utf16( const char *xml, BOOL big_endian, BOOL bom, ULONG extra, ULONG *size )
{
    int len = MultiByteToWideChar( CP_UTF8, 0, xml, -1, NULL, 0 ) - 1, i;
    WCHAR *str = malloc( (len + 1) * sizeof(WCHAR) );
    BYTE *ret, *p;

    MultiByteToWideChar( CP_UTF8, 0, xml, -1, str, len + 1 );
    *size = (len + (bom ? 1 : 0)) * 2 + extra;
    p = ret = calloc( 1, *size + 1 );
    if (bom)
    {
        *p++ = big_endian ? 0xfe : 0xff;
        *p++ = big_endian ? 0xff : 0xfe;
    }
    for (i = 0; i < len; i++, p += 2)
    {
        p[big_endian ? 1 : 0] = str[i] & 0xff;
        p[big_endian ? 0 : 1] = str[i] >> 8;
    }
    free( str );
    return ret;
}

static void test_attribute_line_ends_more(void)
{
    BCRYPT_KEY_HANDLE key;
    HCRYPTXML keydoc;
    DWORD error;
    ULONG size;
    BYTE *data;
    char *buf;
    HRESULT hr;

    keydoc = open_rsa_key( &key );

    /* references stay as written, literal pairs become two spaces, a lone CR one */
    check_single( rv_mixed_refs, S_OK, key, NULL, S_OK, 0, SIG_VALID | DIGEST_VALID, 0, INTERNAL | DIGEST_VALID, 0 );
    check_single( rv_hex_cr, S_OK, key, NULL, S_OK, 0, SIG_VALID | DIGEST_VALID, 0, INTERNAL | DIGEST_VALID, 0 );
    check_single( rv_adjacent_refs, S_OK, key, NULL, S_OK, 0, SIG_VALID | DIGEST_VALID, 0, INTERNAL | DIGEST_VALID, 0 );
    check_single( rv_cr_only, S_OK, key, NULL, S_OK, 0, SIG_VALID | DIGEST_VALID, 0, INTERNAL | DIGEST_VALID, 0 );
    check_single( rv_decl_utf8, S_OK, key, NULL, S_OK, 0, SIG_VALID | DIGEST_VALID, 0, INTERNAL | DIGEST_VALID, 0 );
    /* a document type declaration is refused */
    check_single( rv_doctype, WS_E_INVALID_FORMAT, key, NULL, 0, 0, 0, 0, 0, 0 );

    /* a UTF-8 byte order mark */
    buf = malloc( strlen( rv_attr_crlf_native ) + 4 );
    strcpy( buf, "\xef\xbb\xbf" );
    strcat( buf, rv_attr_crlf_native );
    hr = open_and_verify( (BYTE *)buf, strlen( buf ), CRYPT_XML_CHARSET_AUTO, key, &error );
    ok( hr == S_OK && !error, "UTF-8 BOM: got hr %#lx, error %#lx.\n", hr, error );

    /* truncated inside the attribute, after the CR */
    *strchr( strchr( buf, '\r' ), '\r' ) = 0;
    hr = open_and_verify( (BYTE *)buf, strlen( buf ) + 1, CRYPT_XML_CHARSET_AUTO, key, &error );
    ok( hr == WS_E_INVALID_FORMAT, "truncated: got hr %#lx.\n", hr );
    hr = open_and_verify( (BYTE *)buf, strlen( buf ), CRYPT_XML_CHARSET_AUTO, key, &error );
    ok( hr == WS_E_INVALID_FORMAT, "truncated: got hr %#lx.\n", hr );
    free( buf );

    /* UTF-16 little-endian with a byte order mark */
    data = to_utf16( rv_attr_crlf_native, FALSE, TRUE, 0, &size );
    hr = open_and_verify( data, size, CRYPT_XML_CHARSET_AUTO, key, &error );
    ok( hr == S_OK && !error, "UTF-16LE BOM: got hr %#lx, error %#lx.\n", hr, error );
    free( data );

    /* UTF-16 of an odd length, with and without a CR LF to change: the last byte is not read past */
    data = to_utf16( rv_attr_crlf_native, FALSE, TRUE, 1, &size );
    hr = open_and_verify( data, size, CRYPT_XML_CHARSET_AUTO, key, &error );
    ok( hr == WS_E_INVALID_FORMAT, "UTF-16LE odd: got hr %#lx, error %#lx.\n", hr, error );
    free( data );
    data = to_utf16( rv_text_crlf, FALSE, TRUE, 1, &size );
    hr = open_and_verify( data, size, CRYPT_XML_CHARSET_AUTO, key, &error );
    ok( hr == WS_E_INVALID_FORMAT, "UTF-16LE odd, nothing to change: got hr %#lx, error %#lx.\n", hr, error );
    free( data );
    data = to_utf16( rv_attr_crlf_native, TRUE, TRUE, 1, &size );
    hr = open_and_verify( data, size, CRYPT_XML_CHARSET_AUTO, key, &error );
    ok( FAILED(hr), "UTF-16BE odd: got hr %#lx, error %#lx.\n", hr, error );
    free( data );

    CryptXmlClose( keydoc );
}

START_TEST(cryptxml)
{
    test_verify_signature();
    test_verify_fixtures();
    test_decode_errors();
    test_handles();
    test_identifiers();
    test_c14n11();
    test_exclusive_prefix_list();
    test_key_algorithm();
    test_adjacent_text();
    test_limits();
    test_concurrency();
    test_hmac_output_length();
    test_large_canonical_forms();
    test_concurrent_close();
    test_xml_attributes();
    test_empty_values();
    test_hmac_output_length_format();
    test_more_negatives();
    test_attribute_line_ends();
    test_attribute_line_ends_more();
}

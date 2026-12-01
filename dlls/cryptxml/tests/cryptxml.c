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

START_TEST(cryptxml)
{
    test_verify_signature();
    test_verify_fixtures();
    test_decode_errors();
    test_handles();
}

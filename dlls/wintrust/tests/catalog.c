/*
 * Tests for the members of catalogs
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

#include <stdarg.h>
#include <stdio.h>

#include "windef.h"
#include "winbase.h"
#include "winerror.h"
#include "wincrypt.h"
#include "wintrust.h"
#include "softpub.h"
#include "mscat.h"

#include "wine/test.h"

/* The catalogs of these tests are written here, element by element: a list of members signed with a key of this process and a
 * certificate that nobody trusts. A member that is verified therefore ends in CERT_E_UNTRUSTEDROOT, or in 0 when only the hash
 * is asked for. */

struct blob
{
    BYTE data[8192];
    DWORD len;
};

struct member
{
    const WCHAR *tag;    /* of a version 1 catalog; in version 2 it is the digest */
    BOOL pe;             /* an image, or a flat file */
    BYTE digest[32];
    DWORD digest_len;
    DWORD flags;
};

#define NO_DIGEST       0x01  /* the entry has a tag only */
#define ATTRIBUTES      0x02  /* two attributes before the digest and one behind it */
#define DOUBLE_VALUE    0x04  /* an attribute with two values */

static HCRYPTPROV prov;
static PCCERT_CONTEXT cert;
static WCHAR temp_dir[MAX_PATH];

static BOOL (WINAPI *pCryptCATAdminAcquireContext2)(HCATADMIN *, const GUID *, const WCHAR *, const CERT_STRONG_SIGN_PARA *, DWORD);

static void blob_add(struct blob *blob, const void *data, DWORD len)
{
    if (blob->len + len > sizeof(blob->data))
    {
        ok(0, "blob is too small\n");
        ExitProcess(1);
    }
    memcpy(blob->data + blob->len, data, len);
    blob->len += len;
}

static void der_add(struct blob *blob, BYTE tag, const void *data, DWORD len)
{
    BYTE head[4] = { tag, len };
    DWORD size = 2;

    if (len >= 0x100)
    {
        head[1] = 0x82;
        head[2] = len >> 8;
        head[3] = len;
        size = 4;
    }
    else if (len >= 0x80)
    {
        head[1] = 0x81;
        head[2] = len;
        size = 3;
    }
    blob_add(blob, head, size);
    if (len) blob_add(blob, data, len);
}

static void der_oid(struct blob *blob, const char *oid)
{
    unsigned int first, second, value;
    BYTE out[64], *p = out;
    int len, shift;

    sscanf(oid, "%u.%u%n", &first, &second, &len);
    *p++ = first * 40 + second;
    for (oid += len; *oid; oid += len)
    {
        sscanf(oid, ".%u%n", &value, &len);
        for (shift = 28; shift; shift -= 7)
            if (value >> shift) *p++ = 0x80 | ((value >> shift) & 0x7f);
        *p++ = value & 0x7f;
    }
    der_add(blob, 0x06, out, p - out);
}

static void der_algorithm(struct blob *blob, const char *oid)
{
    struct blob seq = {{ 0 }};

    der_oid(&seq, oid);
    der_add(&seq, 0x05, NULL, 0);
    der_add(blob, 0x30, seq.data, seq.len);
}

static void der_bmp_string(struct blob *blob, BYTE tag, const WCHAR *str)
{
    BYTE out[256];
    DWORD i;

    for (i = 0; str[i]; i++)
    {
        out[2 * i] = str[i] >> 8;
        out[2 * i + 1] = str[i];
    }
    der_add(blob, tag, out, 2 * i);
}

static void der_attribute(struct blob *blob, const char *oid, const struct blob *value, unsigned int count)
{
    struct blob seq = {{ 0 }}, set = {{ 0 }};

    while (count--) blob_add(&set, value->data, value->len);
    der_oid(&seq, oid);
    der_add(&seq, 0x31, set.data, set.len);
    der_add(blob, 0x30, seq.data, seq.len);
}

static void der_name_value(struct blob *blob, const WCHAR *name, const WCHAR *value, unsigned int count)
{
    static const BYTE flags[] = { 0x10, 0x01, 0x00, 0x01 };
    struct blob seq = {{ 0 }}, out = {{ 0 }};

    der_bmp_string(&seq, 0x1e, name);
    der_add(&seq, 0x02, flags, sizeof(flags));
    der_add(&seq, 0x04, value, (lstrlenW(value) + 1) * sizeof(WCHAR));
    der_add(&out, 0x30, seq.data, seq.len);
    der_attribute(blob, CAT_NAMEVALUE_OBJID, &out, count);
}

static void der_digest(struct blob *blob, const struct member *member)
{
    static const BYTE pe_data[] = { 0x03, 0x01, 0x00, 0xa0, 0x04, 0xa2, 0x02, 0x80, 0x00 };
    struct blob type = {{ 0 }}, digest = {{ 0 }}, seq = {{ 0 }}, out = {{ 0 }}, link = {{ 0 }};

    if (member->pe)
    {
        der_oid(&type, SPC_PE_IMAGE_DATA_OBJID);
        der_add(&type, 0x30, pe_data, sizeof(pe_data));
    }
    else
    {
        der_bmp_string(&link, 0x80, L"<<<Obsolete>>>");
        der_oid(&type, SPC_CAB_DATA_OBJID);
        der_add(&type, 0xa2, link.data, link.len);
    }
    der_add(&seq, 0x30, type.data, type.len);
    der_algorithm(&digest, member->digest_len == 32 ? szOID_NIST_sha256 : szOID_OIWSEC_sha1);
    der_add(&digest, 0x04, member->digest, member->digest_len);
    der_add(&seq, 0x30, digest.data, digest.len);
    der_add(&out, 0x30, seq.data, seq.len);
    der_attribute(blob, SPC_INDIRECT_DATA_OBJID, &out, 1);
}

static void der_member(struct blob *blob, const struct member *member, DWORD version)
{
    static const BYTE cert_version[] = { 0x02, 0x00 };
    struct blob entry = {{ 0 }}, attrs = {{ 0 }}, info = {{ 0 }}, seq = {{ 0 }};

    if (member->flags & ATTRIBUTES)
    {
        der_name_value(&attrs, L"first", L"one", 1);
        der_name_value(&attrs, L"second", L"two", 1);
    }
    if (!(member->flags & NO_DIGEST)) der_digest(&attrs, member);
    if (version == 2)
    {
        der_add(&info, member->pe ? 0x80 : 0x82, NULL, 0);
        der_attribute(&attrs, CAT_MEMBERINFO2_OBJID, &info, 1);
        der_add(&entry, 0x04, member->digest, member->digest_len);
    }
    else
    {
        der_bmp_string(&seq, 0x1e, member->pe ? L"{C689AAB8-8E78-11D0-8C47-00C04FC295EE}" :
                                                L"{DE351A42-8E59-11D0-8C47-00C04FC295EE}");
        der_add(&seq, 0x02, cert_version, sizeof(cert_version));
        der_add(&info, 0x30, seq.data, seq.len);
        der_attribute(&attrs, CAT_MEMBERINFO_OBJID, &info, 1);
        der_add(&entry, 0x04, member->tag, (lstrlenW(member->tag) + 1) * sizeof(WCHAR));
    }
    if (member->flags & ATTRIBUTES) der_name_value(&attrs, L"third", L"three", 1);
    if (member->flags & DOUBLE_VALUE) der_name_value(&attrs, L"twice", L"four", 2);
    der_add(&entry, 0x31, attrs.data, attrs.len);
    der_add(blob, 0x30, entry.data, entry.len);
}

static void write_file(const WCHAR *path, const void *data, DWORD len)
{
    DWORD written;
    HANDLE file;
    BOOL ret;

    file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    ok(file != INVALID_HANDLE_VALUE, "failed to create %s, error %lu\n", debugstr_w(path), GetLastError());
    ret = WriteFile(file, data, len, &written, NULL);
    ok(ret && written == len, "WriteFile failed, error %lu\n", GetLastError());
    CloseHandle(file);
}

static void create_catalog(const WCHAR *path, const struct member *members, unsigned int count, DWORD version)
{
    CERT_BLOB cert_blob = { cert->cbCertEncoded, cert->pbCertEncoded };
    struct blob ctl = {{ 0 }}, seq = {{ 0 }}, list = {{ 0 }}, out = {{ 0 }};
    CMSG_SIGNER_ENCODE_INFO signer = { sizeof(signer) };
    CMSG_SIGNED_ENCODE_INFO info = { sizeof(info) };
    unsigned int i;
    HCRYPTMSG msg;
    BYTE *data;
    DWORD size;
    BOOL ret;

    der_oid(&seq, szOID_CATALOG_LIST);
    der_add(&ctl, 0x30, seq.data, seq.len);
    der_add(&ctl, 0x04, "0123456789abcdef", 16);
    der_add(&ctl, 0x17, "261226120000Z", 13);
    der_algorithm(&ctl, version == 2 ? szOID_CATALOG_LIST_MEMBER2 : szOID_CATALOG_LIST_MEMBER);
    for (i = 0; i < count; i++) der_member(&list, &members[i], version);
    der_add(&ctl, 0x30, list.data, list.len);
    der_add(&out, 0x30, ctl.data, ctl.len);

    signer.pCertInfo = cert->pCertInfo;
    signer.hCryptProv = prov;
    signer.dwKeySpec = AT_SIGNATURE;
    signer.HashAlgorithm.pszObjId = (char *)szOID_OIWSEC_sha1;
    info.cSigners = 1;
    info.rgSigners = &signer;
    info.cCertEncoded = 1;
    info.rgCertEncoded = &cert_blob;
    msg = CryptMsgOpenToEncode(X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, 0, CMSG_SIGNED, &info, (char *)szOID_CTL, NULL);
    ok(!!msg, "CryptMsgOpenToEncode failed, error %#lx\n", GetLastError());
    ret = CryptMsgUpdate(msg, out.data, out.len, TRUE);
    ok(ret, "CryptMsgUpdate failed, error %#lx\n", GetLastError());
    size = 0;
    ret = CryptMsgGetParam(msg, CMSG_CONTENT_PARAM, 0, NULL, &size);
    ok(ret, "CryptMsgGetParam failed, error %#lx\n", GetLastError());
    data = malloc(size);
    ret = CryptMsgGetParam(msg, CMSG_CONTENT_PARAM, 0, data, &size);
    ok(ret, "CryptMsgGetParam failed, error %#lx\n", GetLastError());
    CryptMsgClose(msg);
    write_file(path, data, size);
    free(data);
}

static BOOL create_certificate(void)
{
    BYTE name[64], serial[] = { 1, 2, 3, 4 }, public_key[1024], out[2048];
    CERT_INFO info = { CERT_V3 };
    SYSTEMTIME time;
    HCRYPTKEY key;
    DWORD size;
    BOOL ret;

    ret = CryptAcquireContextW(&prov, NULL, MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_VERIFYCONTEXT);
    ok(ret, "CryptAcquireContextW failed, error %#lx\n", GetLastError());
    ret = CryptGenKey(prov, AT_SIGNATURE, 2048 << 16, &key);
    ok(ret, "CryptGenKey failed, error %#lx\n", GetLastError());
    CryptDestroyKey(key);

    info.SerialNumber.cbData = sizeof(serial);
    info.SerialNumber.pbData = serial;
    info.SignatureAlgorithm.pszObjId = (char *)szOID_RSA_SHA1RSA;
    info.Issuer.cbData = sizeof(name);
    info.Issuer.pbData = name;
    ret = CertStrToNameW(X509_ASN_ENCODING, L"CN=winetest catalog", CERT_X500_NAME_STR, NULL, name, &info.Issuer.cbData, NULL);
    ok(ret, "CertStrToNameW failed, error %#lx\n", GetLastError());
    info.Subject = info.Issuer;
    size = sizeof(public_key);
    ret = CryptExportPublicKeyInfo(prov, AT_SIGNATURE, X509_ASN_ENCODING, (CERT_PUBLIC_KEY_INFO *)public_key, &size);
    ok(ret, "CryptExportPublicKeyInfo failed, error %#lx\n", GetLastError());
    info.SubjectPublicKeyInfo = *(CERT_PUBLIC_KEY_INFO *)public_key;
    GetSystemTime(&time);
    time.wDay = 1;
    time.wYear--;
    SystemTimeToFileTime(&time, &info.NotBefore);
    time.wYear += 3;
    SystemTimeToFileTime(&time, &info.NotAfter);

    size = sizeof(out);
    ret = CryptSignAndEncodeCertificate(prov, AT_SIGNATURE, X509_ASN_ENCODING, X509_CERT_TO_BE_SIGNED, &info,
                                        &info.SignatureAlgorithm, NULL, out, &size);
    ok(ret, "CryptSignAndEncodeCertificate failed, error %#lx\n", GetLastError());
    cert = CertCreateCertificateContext(X509_ASN_ENCODING, out, size);
    ok(!!cert, "CertCreateCertificateContext failed, error %#lx\n", GetLastError());
    return !!cert;
}

/* the hash of all bytes; an image without gaps is hashed as three pieces */
static void hash_data(const BYTE *data, DWORD size, const IMAGE_NT_HEADERS *nt, struct member *member)
{
    DWORD checksum, security, len = member->digest_len;
    HCRYPTHASH hash;
    BOOL ret;

    ret = CryptCreateHash(prov, len == 32 ? CALG_SHA_256 : CALG_SHA1, 0, 0, &hash);
    ok(ret, "CryptCreateHash failed, error %#lx\n", GetLastError());
    if (nt)
    {
        checksum = (BYTE *)&nt->OptionalHeader.CheckSum - data;
        security = (BYTE *)&nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_SECURITY] - data;
        CryptHashData(hash, data, checksum, 0);
        CryptHashData(hash, data + checksum + 4, security - checksum - 4, 0);
        CryptHashData(hash, data + security + 8, size - security - 8, 0);
    }
    else CryptHashData(hash, data, size, 0);
    ret = CryptGetHashParam(hash, HP_HASHVAL, member->digest, &len, 0);
    ok(ret, "CryptGetHashParam failed, error %#lx\n", GetLastError());
    CryptDestroyHash(hash);
}

static void get_hex(WCHAR *str, const BYTE *data, DWORD len)
{
    DWORD i;

    for (i = 0; i < len; i++) swprintf(str + 2 * i, 3, L"%02X", data[i]);
}

static LONG verify_member(WINTRUST_CATALOG_INFO *info, DWORD flags)
{
    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    WINTRUST_DATA data = { sizeof(data) };
    LONG status, ret;

    data.dwUIChoice = WTD_UI_NONE;
    data.fdwRevocationChecks = WTD_REVOKE_NONE;
    data.dwUnionChoice = WTD_CHOICE_CATALOG;
    data.pCatalog = info;
    data.dwStateAction = WTD_STATEACTION_VERIFY;
    data.dwProvFlags = WTD_CACHE_ONLY_URL_RETRIEVAL | flags;
    status = WinVerifyTrust(INVALID_HANDLE_VALUE, &action, &data);
    data.dwStateAction = WTD_STATEACTION_CLOSE;
    ret = WinVerifyTrust(INVALID_HANDLE_VALUE, &action, &data);
    ok(!ret, "WinVerifyTrust failed %#lx\n", ret);
    return status;
}

#define check_member(info, expect) check_member_(__LINE__, info, expect)
static void check_member_(int line, WINTRUST_CATALOG_INFO *info, LONG expect)
{
    LONG status;

    status = verify_member(info, 0);
    ok_(__FILE__, line)(status == expect, "got %#lx, expected %#lx\n", status, expect);
    status = verify_member(info, WTD_HASH_ONLY_FLAG);
    expect = expect == CERT_E_UNTRUSTEDROOT ? ERROR_SUCCESS : TRUST_E_NOSIGNATURE;
    /* Wine still looks at the certificate then */
    todo_wine_if(!expect)
    ok_(__FILE__, line)(status == expect, "hash only: got %#lx, expected %#lx\n", status, expect);
}

static void test_verify_member(DWORD version)
{
    static const char good[] = "the right content", bad[] = "the wrong content";
    BYTE image[1024 + 5 + 3 + 64 + 16] = { 0 }, plain[32];
    WCHAR flat[MAX_PATH], pe[MAX_PATH], catalog[MAX_PATH], tag[5][80], lower[80];
    IMAGE_DOS_HEADER *dos = (IMAGE_DOS_HEADER *)image;
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(dos + 1);
    WINTRUST_CATALOG_INFO info = { sizeof(info) };
    struct member members[5] = {{ 0 }};
    WIN_CERTIFICATE *signature;
    HCATADMIN admin = NULL;
    unsigned int i, len = version == 2 ? 32 : 20;
    DWORD size;
    BOOL ret;

    winetest_push_context("version %lu", version);

    if (pCryptCATAdminAcquireContext2)
    {
        ret = pCryptCATAdminAcquireContext2(&admin, NULL, version == 2 ? L"SHA256" : L"SHA1", NULL, 0);
        ok(ret, "CryptCATAdminAcquireContext2 failed, error %lu\n", GetLastError());
    }
    swprintf(flat, MAX_PATH, L"%s\\flat.txt", temp_dir);
    swprintf(pe, MAX_PATH, L"%s\\image.dll", temp_dir);
    swprintf(catalog, MAX_PATH, L"%s\\test.cat", temp_dir);

    dos->e_magic = IMAGE_DOS_SIGNATURE;
    dos->e_lfanew = sizeof(*dos);
    nt->Signature = IMAGE_NT_SIGNATURE;
    nt->FileHeader.SizeOfOptionalHeader = sizeof(nt->OptionalHeader);
    nt->FileHeader.Characteristics = IMAGE_FILE_EXECUTABLE_IMAGE | IMAGE_FILE_DLL;
#ifdef _WIN64
    nt->FileHeader.Machine = IMAGE_FILE_MACHINE_AMD64;
#else
    nt->FileHeader.Machine = IMAGE_FILE_MACHINE_I386;
#endif
    nt->OptionalHeader.Magic = IMAGE_NT_OPTIONAL_HDR_MAGIC;
    nt->OptionalHeader.SectionAlignment = 0x1000;
    nt->OptionalHeader.FileAlignment = 0x200;
    nt->OptionalHeader.SizeOfImage = 0x1000;
    nt->OptionalHeader.SizeOfHeaders = 0x400;
    nt->OptionalHeader.CheckSum = 0x12345678;
    nt->OptionalHeader.NumberOfRvaAndSizes = IMAGE_NUMBEROF_DIRECTORY_ENTRIES;
    for (i = 1024; i < 1024 + 5; i++) image[i] = i;

    for (i = 0; i < ARRAY_SIZE(members); i++) members[i].digest_len = len;
    members[0].tag = L"flat.txt";
    hash_data((const BYTE *)good, sizeof(good), NULL, &members[0]);
    members[1].tag = L"image.dll";
    members[1].pe = TRUE;
    /* the size of an image is not a multiple of 8: the digest is that of the image and of as many zeros as there are missing */
    hash_data(image, 1024 + 8, nt, &members[1]);
    members[2].tag = L"another";
    memset(members[2].digest, 0x42, len);
    members[3].tag = L"plain image";
    hash_data(image, 1024 + 5, NULL, &members[3]);
    members[4].tag = L"tag only";
    memset(members[4].digest, 0x43, len);
    /* a version 1 entry without a digest is a broken one */
    if (version == 2)
    {
        hash_data((const BYTE *)bad, sizeof(bad), NULL, &members[4]);
        members[4].flags = NO_DIGEST;
    }
    for (i = 0; i < ARRAY_SIZE(members); i++)
    {
        if (version == 2) get_hex(tag[i], members[i].digest, len);
        else lstrcpyW(tag[i], members[i].tag);
    }
    create_catalog(catalog, members, ARRAY_SIZE(members), version);
    write_file(flat, good, sizeof(good));
    write_file(pe, image, 1024 + 5);

    /* the right files, by path and by handle */
    info.pcwszCatalogFilePath = catalog;
    info.pcwszMemberTag = tag[0];
    info.pcwszMemberFilePath = flat;
    check_member(&info, CERT_E_UNTRUSTEDROOT);
    info.cbStruct = FIELD_OFFSET(WINTRUST_CATALOG_INFO, hCatAdmin);
    check_member(&info, CERT_E_UNTRUSTEDROOT);
    info.cbStruct = sizeof(info);
    info.hCatAdmin = admin;
    check_member(&info, CERT_E_UNTRUSTEDROOT);
    info.pcwszMemberFilePath = NULL;
    info.hMemberFile = CreateFileW(flat, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    check_member(&info, CERT_E_UNTRUSTEDROOT);
    SetFilePointer(info.hMemberFile, 3, NULL, FILE_BEGIN);
    check_member(&info, CERT_E_UNTRUSTEDROOT);
    ret = CloseHandle(info.hMemberFile);
    ok(ret, "the caller's handle was closed\n");
    info.hMemberFile = NULL;
    info.pcwszMemberFilePath = pe;
    info.pcwszMemberTag = tag[1];
    check_member(&info, CERT_E_UNTRUSTEDROOT);
    /* what the catalog calls a flat file is hashed as one */
    info.pcwszMemberTag = tag[3];
    check_member(&info, CERT_E_UNTRUSTEDROOT);

    /* the tag of version 2 is a number */
    info.pcwszMemberFilePath = flat;
    lstrcpyW(lower, tag[0]);
    if (version == 2) _wcslwr(lower);
    else _wcsupr(lower);
    info.pcwszMemberTag = lower;
    check_member(&info, version == 2 ? CERT_E_UNTRUSTEDROOT : TRUST_E_NOSIGNATURE);

    /* not a member */
    info.pcwszMemberTag = L"0000";
    check_member(&info, TRUST_E_NOSIGNATURE);
    info.pcwszMemberTag = NULL;
    check_member(&info, TRUST_E_NOSIGNATURE);
    /* another member */
    info.pcwszMemberTag = tag[2];
    check_member(&info, TRUST_E_BAD_DIGEST);
    info.pcwszMemberTag = tag[1];
    check_member(&info, TRUST_E_BAD_DIGEST);
    /* no file */
    info.pcwszMemberTag = tag[0];
    info.pcwszMemberFilePath = NULL;
    check_member(&info, TRUST_E_BAD_DIGEST);
    info.pcwszMemberFilePath = L"C:\\no\\such\\file";
    check_member(&info, CRYPT_E_FILE_ERROR);

    /* a hash that the caller has computed stands for the file */
    memcpy(plain, members[0].digest, len);
    info.pbCalculatedFileHash = plain;
    info.cbCalculatedFileHash = len;
    if (admin) check_member(&info, CRYPT_E_FILE_ERROR);
    info.pcwszMemberFilePath = pe;
    if (admin) check_member(&info, CERT_E_UNTRUSTEDROOT);
    info.pcwszMemberFilePath = NULL;
    if (admin) check_member(&info, CERT_E_UNTRUSTEDROOT);
    info.hCatAdmin = NULL;
    check_member(&info, version == 2 ? TRUST_E_NOSIGNATURE : CERT_E_UNTRUSTEDROOT);
    info.hCatAdmin = admin;
    plain[3] ^= 0x55;
    if (admin) check_member(&info, TRUST_E_BAD_DIGEST);
    info.pbCalculatedFileHash = NULL;
    info.cbCalculatedFileHash = 0;

    /* changed files */
    info.pcwszMemberFilePath = flat;
    write_file(flat, bad, sizeof(bad));
    check_member(&info, TRUST_E_BAD_DIGEST);
    write_file(flat, good, sizeof(good) - 1);
    check_member(&info, TRUST_E_BAD_DIGEST);
    write_file(flat, good, 0);
    check_member(&info, TRUST_E_BAD_DIGEST);
    if (version == 2)
    {
        /* the tag is the right hash, but nothing says of what */
        write_file(flat, bad, sizeof(bad));
        info.pcwszMemberTag = tag[4];
        check_member(&info, TRUST_E_BAD_DIGEST);
    }
    info.pcwszMemberTag = tag[1];
    info.pcwszMemberFilePath = pe;
    nt->OptionalHeader.CheckSum ^= 0x55;
    write_file(pe, image, 1024 + 5);
    check_member(&info, CERT_E_UNTRUSTEDROOT);
    image[1024] ^= 0x55;
    write_file(pe, image, 1024 + 5);
    check_member(&info, TRUST_E_BAD_DIGEST);
    image[1024] ^= 0x55;

    /* a signature of the image's own is not a part of its digest, what is behind it is not allowed */
    size = 1024 + 8;
    nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_SECURITY].VirtualAddress = size;
    nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_SECURITY].Size = 64;
    signature = (WIN_CERTIFICATE *)(image + size);
    signature->dwLength = 64;
    signature->wRevision = WIN_CERT_REVISION_2_0;
    signature->wCertificateType = WIN_CERT_TYPE_PKCS_SIGNED_DATA;
    write_file(pe, image, size + 64);
    check_member(&info, CERT_E_UNTRUSTEDROOT);
    write_file(pe, image, size + 64 + 16);
    check_member(&info, TRUST_E_BAD_DIGEST);
    write_file(pe, image, size + 32);
    check_member(&info, TRUST_E_BAD_DIGEST);

    if (admin) CryptCATAdminReleaseContext(admin, 0);
    DeleteFileW(flat);
    DeleteFileW(pe);
    DeleteFileW(catalog);
    winetest_pop_context();
}

#define check_attr(attr, index, tag, value) check_attr_(__LINE__, attr, index, tag, value)
static void check_attr_(int line, const CRYPTCATATTRIBUTE *attr, DWORD index, const WCHAR *tag, const WCHAR *value)
{
    ok_(__FILE__, line)(!!attr, "no attribute, error %#lx\n", GetLastError());
    if (!attr) return;
    ok_(__FILE__, line)(attr->cbStruct == sizeof(*attr), "got size %lu\n", attr->cbStruct);
    ok_(__FILE__, line)(!lstrcmpW(attr->pwszReferenceTag, tag), "got tag %s\n", debugstr_w(attr->pwszReferenceTag));
    ok_(__FILE__, line)(attr->dwAttrTypeAndAction == 0x10010001, "got flags %#lx\n", attr->dwAttrTypeAndAction);
    ok_(__FILE__, line)(attr->cbValue == (lstrlenW(value) + 1) * sizeof(WCHAR), "got %lu bytes\n", attr->cbValue);
    ok_(__FILE__, line)(!memcmp(attr->pbValue, value, attr->cbValue), "got value %s\n", debugstr_w((WCHAR *)attr->pbValue));
    ok_(__FILE__, line)(attr->dwReserved == index, "got index %lu\n", attr->dwReserved);
}

static void test_member_attributes(DWORD version)
{
    static const WCHAR *tags[] = { L"one", L"two", L"three" };
    CRYPTCATATTRIBUTE *attr, *first = NULL, *other;
    CRYPTCATMEMBER *member, *found, *members[3];
    struct member infos[3] = {{ 0 }};
    WCHAR catalog[MAX_PATH], tag[80];
    unsigned int i;
    HANDLE cat;

    winetest_push_context("version %lu", version);

    for (i = 0; i < ARRAY_SIZE(infos); i++)
    {
        infos[i].tag = tags[i];
        infos[i].digest_len = version == 2 ? 32 : 20;
        memset(infos[i].digest, 0x11 * (i + 1), sizeof(infos[i].digest));
    }
    infos[0].flags = ATTRIBUTES;
    infos[2].flags = ATTRIBUTES | DOUBLE_VALUE;
    swprintf(catalog, MAX_PATH, L"%s\\test.cat", temp_dir);
    create_catalog(catalog, infos, ARRAY_SIZE(infos), version);
    cat = CryptCATOpen(catalog, CRYPTCAT_OPEN_EXISTING, 0, 0, 0);
    ok(cat != INVALID_HANDLE_VALUE, "CryptCATOpen failed, error %#lx\n", GetLastError());

    /* members and attributes are listed backwards */
    member = NULL;
    for (i = 0; i < ARRAY_SIZE(members); i++)
    {
        member = members[i] = CryptCATEnumerateMember(cat, member);
        ok(!!member, "%u: no member, error %#lx\n", i, GetLastError());
        if (!member)
        {
            CryptCATClose(cat);
            DeleteFileW(catalog);
            winetest_pop_context();
            return;
        }
        SetLastError(0xdeadbeef);
        attr = CryptCATEnumerateAttr(cat, member, NULL);
        if (i == 0)
        {
            first = attr;
            check_attr(attr, 0, L"twice", L"four");
            attr = attr ? CryptCATEnumerateAttr(cat, member, attr) : NULL;
        }
        if (i != 1)
        {
            check_attr(attr, i ? 0 : 1, L"third", L"three");
            attr = attr ? CryptCATEnumerateAttr(cat, member, attr) : NULL;
            check_attr(attr, i ? 1 : 2, L"second", L"two");
            attr = attr ? CryptCATEnumerateAttr(cat, member, attr) : NULL;
            check_attr(attr, i ? 2 : 3, L"first", L"one");
            attr = attr ? CryptCATEnumerateAttr(cat, member, attr) : NULL;
        }
        ok(!attr, "%u: got another attribute\n", i);
        /* unlike at the end of the catalog's own attributes */
        ok(GetLastError() == 0xdeadbeef, "%u: got error %#lx\n", i, GetLastError());
    }
    SetLastError(0xdeadbeef);
    ok(!CryptCATEnumerateMember(cat, member), "got another member\n");
    ok(GetLastError() == 0xdeadbeef, "got error %#lx\n", GetLastError());

    /* everything stays until the catalog is closed */
    for (i = 0; i < ARRAY_SIZE(members); i++)
    {
        ok(members[i] != members[(i + 1) % 3], "%u: the same member\n", i);
        if (version == 2) get_hex(tag, infos[2 - i].digest, infos[2 - i].digest_len);
        else lstrcpyW(tag, tags[2 - i]);
        ok(!lstrcmpW(members[i]->pwszReferenceTag, tag), "%u: got tag %s\n", i, debugstr_w(members[i]->pwszReferenceTag));
        ok(members[i]->dwReserved == i, "%u: got index %lu\n", i, members[i]->dwReserved);
        /* on Windows this misses some members of a list that is not sorted by its tags, as this one */
        found = CryptCATGetMemberInfo(cat, tag);
        ok(found == members[i] || broken(!found), "%u: got member %p, expected %p\n", i, found, members[i]);
    }
    check_attr(first, 0, L"twice", L"four");
    attr = CryptCATEnumerateAttr(cat, members[0], NULL);
    ok(attr == first, "got attribute %p, expected %p\n", attr, first);

    /* by name */
    attr = CryptCATGetAttrInfo(cat, members[2], (WCHAR *)L"second");
    check_attr(attr, 1, L"second", L"two");
    other = CryptCATGetAttrInfo(cat, members[2], (WCHAR *)L"SECOND");
    ok(other == attr, "got attribute %p, expected %p\n", other, attr);
    SetLastError(0xdeadbeef);
    ok(!CryptCATGetAttrInfo(cat, members[2], (WCHAR *)L"twice"), "got an attribute of another member\n");
    ok(GetLastError() == CRYPT_E_NOT_FOUND, "got error %#lx\n", GetLastError());
    SetLastError(0xdeadbeef);
    ok(!CryptCATGetMemberInfo(cat, (WCHAR *)L"nothing"), "got a member\n");
    ok(GetLastError() == 0xdeadbeef, "got error %#lx\n", GetLastError());
    SetLastError(0xdeadbeef);
    ok(!CryptCATEnumerateAttr(cat, NULL, NULL), "got an attribute of no member\n");
    ok(GetLastError() == ERROR_INVALID_PARAMETER, "got error %#lx\n", GetLastError());
    SetLastError(0xdeadbeef);
    ok(!CryptCATEnumerateAttr(NULL, NULL, NULL), "got an attribute of no catalog\n");
    ok(GetLastError() == ERROR_INVALID_PARAMETER, "got error %#lx\n", GetLastError());

    CryptCATClose(cat);
    DeleteFileW(catalog);
    winetest_pop_context();
}

START_TEST(catalog)
{
    BOOL ret;

    pCryptCATAdminAcquireContext2 = (void *)GetProcAddress(GetModuleHandleA("wintrust.dll"), "CryptCATAdminAcquireContext2");

    GetTempPathW(MAX_PATH, temp_dir);
    swprintf(temp_dir + lstrlenW(temp_dir), 32, L"winetest-cat-%lu", GetCurrentProcessId());
    ret = CreateDirectoryW(temp_dir, NULL);
    ok(ret, "failed to create %s, error %lu\n", debugstr_w(temp_dir), GetLastError());

    if (create_certificate())
    {
        test_verify_member(1);
        test_verify_member(2);
        test_member_attributes(1);
        test_member_attributes(2);
        CertFreeCertificateContext(cert);
    }
    CryptReleaseContext(prov, 0);
    RemoveDirectoryW(temp_dir);
}

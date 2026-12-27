/*
 * Unit test suite for crypt32.dll's CryptProtectData/CryptUnprotectData
 *
 * Copyright 2005 Kees Cook <kees@outflux.net>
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

#include <stdio.h>
#include <stdarg.h>
#include <windef.h>
#include <winbase.h>
#include <winerror.h>
#include <wincrypt.h>

#include "wine/test.h"

static char  secret[]     = "I am a super secret string that no one can see!";
static char  secret2[]    = "I am a super secret string indescribable string";
static char  key[]        = "Wibble wibble wibble";
static BOOL protected = FALSE; /* if true, the unprotect tests can run */
static DATA_BLOB cipher;
static DATA_BLOB cipher_entropy;
static DATA_BLOB cipher_no_desc;

static void test_cryptprotectdata(void)
{
    LONG r;
    DATA_BLOB plain;
    DATA_BLOB entropy;

    plain.pbData=(void*)secret;
    plain.cbData=strlen(secret)+1;

    entropy.pbData=(void*)key;
    entropy.cbData=strlen(key)+1;

    SetLastError(0xDEADBEEF);
    protected = CryptProtectData(NULL, L"Ultra secret test message", NULL, NULL, NULL, 0, &cipher);
    ok(!protected, "Encrypting without plain data source.\n");
    r = GetLastError();
    ok(r == ERROR_INVALID_PARAMETER, "Wrong (%lu) GetLastError seen\n",r);

    SetLastError(0xDEADBEEF);
    protected = CryptProtectData(&plain, L"Ultra secret test message", NULL, NULL, NULL, 0, NULL);
    ok(!protected, "Encrypting without cipher destination.\n");
    r = GetLastError();
    ok(r == ERROR_INVALID_PARAMETER, "Wrong (%lu) GetLastError seen\n",r);

    cipher.pbData=NULL;
    cipher.cbData=0;

    /* without entropy */
    SetLastError(0xDEADBEEF);
    protected = CryptProtectData(&plain, L"Ultra secret test message", NULL, NULL, NULL, 0, &cipher);
    ok(protected, "Encrypting without entropy.\n");
    if (protected)
    {
        r = GetLastError();
        ok(r == ERROR_SUCCESS, "Expected ERROR_SUCCESS, got %ld\n",r);
    }

    cipher_entropy.pbData=NULL;
    cipher_entropy.cbData=0;

    /* with entropy */
    SetLastError(0xDEADBEEF);
    protected = CryptProtectData(&plain, L"Ultra secret test message", &entropy, NULL, NULL, 0, &cipher_entropy);
    ok(protected, "Encrypting with entropy.\n");

    cipher_no_desc.pbData=NULL;
    cipher_no_desc.cbData=0;

    /* with entropy but no description */
    plain.pbData=(void*)secret2;
    plain.cbData=strlen(secret2)+1;
    SetLastError(0xDEADBEEF);
    protected = CryptProtectData(&plain,NULL,&entropy,NULL,NULL,0,&cipher_no_desc);
    ok(protected, "Encrypting with entropy.\n");
}

static void test_cryptunprotectdata(void)
{
    LONG r;
    DATA_BLOB plain;
    DATA_BLOB entropy;
    BOOL okay;
    WCHAR * data_desc;

    entropy.pbData=(void*)key;
    entropy.cbData=strlen(key)+1;

    plain.pbData=NULL;
    plain.cbData=0;

    SetLastError(0xDEADBEEF);
    okay = CryptUnprotectData(&cipher,NULL,NULL,NULL,NULL,0,NULL);
    ok(!okay,"Decrypting without destination\n");
    r = GetLastError();
    ok(r == ERROR_INVALID_PARAMETER, "Wrong (%lu) GetLastError seen\n",r);

    SetLastError(0xDEADBEEF);
    okay = CryptUnprotectData(NULL,NULL,NULL,NULL,NULL,0,&plain);
    ok(!okay,"Decrypting without source\n");
    r = GetLastError();
    ok(r == ERROR_INVALID_PARAMETER, "Wrong (%lu) GetLastError seen\n",r);

    plain.pbData=NULL;
    plain.cbData=0;

    /* a blob with no data but a size */
    {
        DATA_BLOB empty = { 16, NULL };

        SetLastError(0xDEADBEEF);
        okay = CryptUnprotectData(&empty,NULL,NULL,NULL,NULL,0,&plain);
        ok(!okay,"Decrypting a blob without data\n");
        r = GetLastError();
        ok(r == ERROR_INVALID_DATA, "Wrong (%lu) GetLastError seen\n", r);
    }

    SetLastError(0xDEADBEEF);
    okay = CryptUnprotectData(&cipher_entropy,NULL,NULL,NULL,NULL,0,&plain);
    ok(!okay,"Decrypting without needed entropy\n");
    r = GetLastError();
    ok(r == ERROR_INVALID_DATA, "Wrong (%lu) GetLastError seen\n", r);

    plain.pbData=NULL;
    plain.cbData=0;
    data_desc=NULL;

    /* without entropy */
    SetLastError(0xDEADBEEF);
    okay = CryptUnprotectData(&cipher,&data_desc,NULL,NULL,NULL,0,&plain);
    ok(okay,"Decrypting without entropy\n");

    ok(plain.pbData!=NULL,"Plain DATA_BLOB missing data\n");
    ok(plain.cbData==strlen(secret)+1,"Plain DATA_BLOB wrong length\n");
    ok(!strcmp((const char*)plain.pbData,secret),"Plain does not match secret\n");
    ok(data_desc!=NULL,"Description not allocated\n");
    ok(!lstrcmpW(data_desc, L"Ultra secret test message"),"Description does not match\n");

    LocalFree(plain.pbData);
    LocalFree(data_desc);

    plain.pbData=NULL;
    plain.cbData=0;
    data_desc=NULL;

    /* with wrong entropy */
    SetLastError(0xDEADBEEF);
    okay = CryptUnprotectData(&cipher_entropy,&data_desc,&cipher_entropy,NULL,NULL,0,&plain);
    ok(!okay,"Decrypting with wrong entropy\n");
    r = GetLastError();
    ok(r == ERROR_INVALID_DATA, "Wrong (%lu) GetLastError seen\n",r);

    /* with entropy */
    SetLastError(0xDEADBEEF);
    okay = CryptUnprotectData(&cipher_entropy,&data_desc,&entropy,NULL,NULL,0,&plain);
    ok(okay,"Decrypting with entropy\n");

    ok(plain.pbData!=NULL,"Plain DATA_BLOB missing data\n");
    ok(plain.cbData==strlen(secret)+1,"Plain DATA_BLOB wrong length\n");
    ok(!strcmp((const char*)plain.pbData,secret),"Plain does not match secret\n");
    ok(data_desc!=NULL,"Description not allocated\n");
    ok(!lstrcmpW(data_desc, L"Ultra secret test message"),"Description does not match\n");

    LocalFree(plain.pbData);
    LocalFree(data_desc);

    plain.pbData=NULL;
    plain.cbData=0;
    data_desc=NULL;

    /* with entropy but no description */
    SetLastError(0xDEADBEEF);
    okay = CryptUnprotectData(&cipher_no_desc,&data_desc,&entropy,NULL,NULL,0,&plain);
    ok(okay,"Decrypting with entropy and no description\n");

    ok(plain.pbData!=NULL,"Plain DATA_BLOB missing data\n");
    ok(plain.cbData==strlen(secret2)+1,"Plain DATA_BLOB wrong length\n");
    ok(!strcmp((const char*)plain.pbData,secret2),"Plain does not match secret\n");
    ok(data_desc!=NULL,"Description not allocated\n");
    ok(data_desc[0]=='\0',"Description not empty\n");

    LocalFree(data_desc);
    LocalFree(plain.pbData);

    plain.pbData=NULL;
    plain.cbData=0;
}

static void test_simpleroundtrip(const char *plaintext)
{
    DATA_BLOB input;
    DATA_BLOB encrypted;
    DATA_BLOB output;
    int res;
    WCHAR emptyW[1];

    emptyW[0] = 0;
    input.pbData = (unsigned char *)plaintext;
    input.cbData = strlen(plaintext);
    res = CryptProtectData(&input, emptyW, NULL, NULL, NULL, 0, &encrypted);
    ok(res != 0, "can't protect\n");

    res = CryptUnprotectData(&encrypted, NULL, NULL, NULL, NULL, 0, &output);
    ok(res != 0, "can't unprotect; last error %lu\n", GetLastError());
    ok(output.cbData == strlen(plaintext), "output wrong length %ld for input '%s', wanted %d\n", output.cbData, plaintext, lstrlenA(plaintext));
    ok(!memcmp(plaintext, (char *)output.pbData, output.cbData), "output wrong contents for input '%s'\n", plaintext);
    LocalFree(output.pbData);
    LocalFree(encrypted.pbData);
}

/* Wine's v2 blob: "Wine Crypt32 v2" in info0 (after count0), the secret id in info1 (after count1) */
static BOOL is_wine_v2(const DATA_BLOB *blob)
{
    return blob->cbData > 40 && !memcmp(blob->pbData + 4, "Wine Crypt32 v2", 16);
}

static void test_scopes_and_changes(void)
{
    static const char text[] = "protected in both scopes";
    DATA_BLOB plain, user1, user2, machine, out;
    BOOL ret;
    DWORD i;

    plain.pbData = (BYTE *)text;
    plain.cbData = sizeof(text);

    ret = CryptProtectData(&plain, L"one", NULL, NULL, NULL, 0, &user1);
    ok(ret, "CryptProtectData failed, error %lu\n", GetLastError());
    ret = CryptProtectData(&plain, L"one", NULL, NULL, NULL, 0, &user2);
    ok(ret, "CryptProtectData failed, error %lu\n", GetLastError());
    /* a new salt, so a new key, every time */
    ok(user1.cbData != user2.cbData || memcmp(user1.pbData, user2.pbData, user1.cbData),
       "two blobs of the same data are the same\n");

    SetLastError(0xdeadbeef);
    ret = CryptProtectData(&plain, L"machine", NULL, NULL, NULL, CRYPTPROTECT_LOCAL_MACHINE, &machine);
    ok(ret, "CryptProtectData (machine) failed, error %lu\n", GetLastError());
    out.pbData = NULL;
    ret = CryptUnprotectData(&machine, NULL, NULL, NULL, NULL, 0, &out);
    ok(ret, "CryptUnprotectData (machine) failed, error %lu\n", GetLastError());
    ok(ret && out.cbData == sizeof(text) && !memcmp(out.pbData, text, sizeof(text)), "machine round trip\n");
    LocalFree(out.pbData);

    /* a fresh blob needs no new protection */
    SetLastError(0xdeadbeef);
    out.pbData = NULL;
    ret = CryptUnprotectData(&user1, NULL, NULL, NULL, NULL, CRYPTPROTECT_VERIFY_PROTECTION, &out);
    ok(ret, "CryptUnprotectData (verify) failed, error %lu\n", GetLastError());
    ok(GetLastError() == ERROR_SUCCESS, "verify: last error %#lx\n", GetLastError());
    LocalFree(out.pbData);

    /* any changed byte of the encrypted part or the MAC fails as a wrong entropy does */
    for (i = user1.cbData - 70; i < user1.cbData; i += 23)
    {
        user1.pbData[i] ^= 0x40;
        SetLastError(0xdeadbeef);
        out.pbData = NULL;
        ret = CryptUnprotectData(&user1, NULL, NULL, NULL, NULL, 0, &out);
        ok(!ret, "a blob changed at %lu was decrypted\n", i);
        ok(GetLastError() == ERROR_INVALID_DATA, "changed at %lu: error %lu\n", i, GetLastError());
        if (ret) LocalFree(out.pbData);
        user1.pbData[i] ^= 0x40;
    }

    if (is_wine_v2(&user2))
    {
        /* the scope is covered by the MAC: a machine blob relabelled as a user blob fails */
        DWORD scope_off = 4 + 16 + 4 + 16 + 4, desc_len;

        /* a blob whose secret id is not among the caller's: "no such key" (DPAPI_SECRETS.md 4.4) */
        user2.pbData[4 + 16 + 4] ^= 0x01;
        SetLastError(0xdeadbeef);
        out.pbData = NULL;
        ret = CryptUnprotectData(&user2, NULL, NULL, NULL, NULL, 0, &out);
        ok(!ret, "a blob of an unknown secret id was decrypted\n");
        ok(GetLastError() == NTE_BAD_KEY_STATE, "unknown secret id: error %#lx\n", GetLastError());
        user2.pbData[4 + 16 + 4] ^= 0x01;

        memcpy(&desc_len, machine.pbData + scope_off, sizeof(desc_len));
        scope_off = 4 + 16 + 4 + 16 + 4 + 4 + desc_len + 4 + 4 + 4;  /* the scope inside data0 */
        ok(machine.pbData[scope_off] == 1, "machine scope not found at %lu\n", scope_off);
        machine.pbData[scope_off] = 0;
        SetLastError(0xdeadbeef);
        ret = CryptUnprotectData(&machine, NULL, NULL, NULL, NULL, 0, &out);
        ok(!ret, "a relabelled machine blob was decrypted\n");
        ok(GetLastError() == NTE_BAD_KEY_STATE || GetLastError() == ERROR_INVALID_DATA,
           "relabelled: error %lu\n", GetLastError());
        machine.pbData[scope_off] = 1;

        /* the description and the salt are covered too; a description that is not a string is refused before use */
        memcpy(&desc_len, user2.pbData + 44, sizeof(desc_len));
        ok(desc_len == sizeof(L"one"), "description length %lu\n", desc_len);
        {
            static const struct { DWORD off; BYTE mask; DWORD len_delta; const char *what; } changes[] =
            {
                { 48, 0x01, 0, "a description character" },
                { 0 /* the salt */, 0x01, 0, "the salt" },
                { 0 /* the terminator */, 'x', 0, "the description's terminator" },
                { 44, 0, 1, "an odd description length" },
            };
            unsigned int c;

            for (c = 0; c < ARRAY_SIZE(changes); c++)
            {
                BYTE save[4];
                DWORD off = changes[c].off;

                if (c == 1) off = 48 + desc_len + 32;
                if (c == 2) off = 48 + desc_len - 2;
                memcpy(save, user2.pbData + off, 4);
                if (changes[c].len_delta)
                {
                    DWORD odd = desc_len - changes[c].len_delta;
                    memcpy(user2.pbData + off, &odd, sizeof(odd));
                }
                else if (c == 2) user2.pbData[off] = changes[c].mask;
                else user2.pbData[off] ^= changes[c].mask;
                SetLastError(0xdeadbeef);
                out.pbData = NULL;
                ret = CryptUnprotectData(&user2, NULL, NULL, NULL, NULL, 0, &out);
                ok(!ret, "a blob with %s changed was decrypted\n", changes[c].what);
                ok(GetLastError() == ERROR_INVALID_DATA, "%s changed: error %lu\n", changes[c].what, GetLastError());
                if (ret) LocalFree(out.pbData);
                memcpy(user2.pbData + off, save, 4);
            }
            out.pbData = NULL;
            ret = CryptUnprotectData(&user2, NULL, NULL, NULL, NULL, 0, &out);
            ok(ret, "the restored blob failed, error %lu\n", GetLastError());
            if (ret) LocalFree(out.pbData);
        }
    }
    LocalFree(user1.pbData);
    LocalFree(user2.pbData);
    LocalFree(machine.pbData);
}

/* a caller that holds only an identification or anonymous token gets no keys (measured on Windows) */
static void test_impersonation_level(void)
{
    static const char text[] = "level";
    DATA_BLOB plain, blob, out;
    BOOL ret;

    plain.pbData = (BYTE *)text;
    plain.cbData = sizeof(text);
    ret = CryptProtectData(&plain, NULL, NULL, NULL, NULL, 0, &blob);
    ok(ret, "CryptProtectData failed, error %lu\n", GetLastError());
    if (!ret) return;

    ret = ImpersonateSelf(SecurityIdentification);
    ok(ret, "ImpersonateSelf failed, error %lu\n", GetLastError());
    SetLastError(0xdeadbeef);
    out.pbData = NULL;
    ret = CryptProtectData(&plain, NULL, NULL, NULL, NULL, 0, &out);
    ok(!ret, "protected at the identification level\n");
    ok(GetLastError() == ERROR_ENCRYPTION_FAILED, "identification, protect: error %lu\n", GetLastError());
    if (ret) LocalFree(out.pbData);
    SetLastError(0xdeadbeef);
    ret = CryptUnprotectData(&blob, NULL, NULL, NULL, NULL, 0, &out);
    ok(!ret, "unprotected at the identification level\n");
    ok(GetLastError() == ERROR_ACCESS_DENIED, "identification, unprotect: error %lu\n", GetLastError());
    if (ret) LocalFree(out.pbData);
    RevertToSelf();

    ret = CryptUnprotectData(&blob, NULL, NULL, NULL, NULL, 0, &out);
    ok(ret, "CryptUnprotectData after RevertToSelf failed, error %lu\n", GetLastError());
    if (ret) LocalFree(out.pbData);
    LocalFree(blob.pbData);
}

static void put_data(DATA_BLOB *blob, const void *data, DWORD size)
{
    memcpy(blob->pbData + blob->cbData, data, size);
    blob->cbData += size;
}

static void put_dword(DATA_BLOB *blob, DWORD value)
{
    put_data(blob, &value, sizeof(value));
}

/* Wine's old format was keyed by the user name and a constant only, so anyone could make such a blob: it is made here
 * exactly as an old Wine did, and must not open (DPAPI_SECRETS.md 4.6) */
static void test_old_wine_format(void)
{
    static const char magic[16] = "Wine Crypt32 ok", constant[] = "I'm hunting wabbits", text[] = "old format";
    static const WCHAR descr[] = L"old";
    static const BYTE zero[16];
    BYTE buffer[512], salt[16], hash[20], data[32];
    DATA_BLOB plain, blob, out;
    HCRYPTPROV prov;
    HCRYPTHASH key_hash, text_hash;
    HCRYPTKEY hkey;
    char user[256];
    DWORD size, data_len, i;
    BOOL ret;

    plain.pbData = (BYTE *)text;
    plain.cbData = sizeof(text);
    ret = CryptProtectData(&plain, NULL, NULL, NULL, NULL, 0, &blob);
    ok(ret, "CryptProtectData failed, error %lu\n", GetLastError());
    if (!ret) return;
    ret = is_wine_v2(&blob);
    LocalFree(blob.pbData);
    if (!ret)
    {
        skip("not Wine's blobs\n");
        return;
    }

    for (i = 0; i < sizeof(salt); i++) salt[i] = i;
    size = sizeof(user);
    ret = GetUserNameA(user, &size);
    ok(ret, "GetUserNameA failed, error %lu\n", GetLastError());
    ret = CryptAcquireContextW(&prov, NULL, MS_ENHANCED_PROV_W, PROV_RSA_FULL, CRYPT_VERIFYCONTEXT);
    ok(ret, "CryptAcquireContextW failed, error %lu\n", GetLastError());
    if (!ret) return;
    ret = CryptCreateHash(prov, CALG_SHA1, 0, 0, &key_hash) &&
          CryptHashData(key_hash, (BYTE *)user, size, 0) &&
          CryptHashData(key_hash, (const BYTE *)constant, sizeof(constant) - 1, 0) &&
          CryptHashData(key_hash, salt, sizeof(salt), 0) &&
          CryptDeriveKey(prov, CALG_3DES, key_hash, 168 << 16 | CRYPT_EXPORTABLE, &hkey) &&
          CryptCreateHash(prov, CALG_SHA1, 0, 0, &text_hash);
    ok(ret, "making the old key failed, error %lu\n", GetLastError());
    memcpy(data, text, sizeof(text));
    data_len = sizeof(text);
    ret = CryptEncrypt(hkey, text_hash, TRUE, 0, data, &data_len, sizeof(data));
    ok(ret, "CryptEncrypt failed, error %lu\n", GetLastError());
    size = sizeof(hash);
    ret = CryptGetHashParam(text_hash, HP_HASHVAL, hash, &size, 0);
    ok(ret, "CryptGetHashParam failed, error %lu\n", GetLastError());
    CryptDestroyHash(text_hash);
    CryptDestroyKey(hkey);
    CryptDestroyHash(key_hash);
    CryptReleaseContext(prov, 0);

    blob.pbData = buffer;
    blob.cbData = 0;
    put_dword(&blob, 1);
    put_data(&blob, magic, sizeof(magic));
    put_dword(&blob, 1);
    put_data(&blob, zero, sizeof(zero));
    put_dword(&blob, 0);
    put_dword(&blob, sizeof(descr));
    put_data(&blob, descr, sizeof(descr));
    put_dword(&blob, CALG_3DES);
    put_dword(&blob, 168);
    put_dword(&blob, sizeof(zero));
    put_data(&blob, zero, sizeof(zero));
    put_dword(&blob, 0);
    put_dword(&blob, CALG_SHA1);
    put_dword(&blob, 160);
    put_dword(&blob, sizeof(salt));
    put_data(&blob, salt, sizeof(salt));
    put_dword(&blob, data_len);
    put_data(&blob, data, data_len);
    put_dword(&blob, sizeof(hash));
    put_data(&blob, hash, sizeof(hash));

    SetLastError(0xdeadbeef);
    out.pbData = NULL;
    ret = CryptUnprotectData(&blob, NULL, NULL, NULL, NULL, 0, &out);
    ok(!ret, "an old-format blob was opened\n");
    ok(GetLastError() == ERROR_INVALID_DATA, "old format: error %lu\n", GetLastError());
    if (ret) LocalFree(out.pbData);
}

START_TEST(protectdata)
{
    protected = FALSE;
    test_cryptprotectdata();
    test_cryptunprotectdata();
    test_simpleroundtrip("");
    test_simpleroundtrip("hello");
    test_scopes_and_changes();
    test_impersonation_level();
    test_old_wine_format();

    /* deinit globals here */
    if (cipher.pbData) LocalFree(cipher.pbData);
    if (cipher_entropy.pbData) LocalFree(cipher_entropy.pbData);
    if (cipher_no_desc.pbData) LocalFree(cipher_no_desc.pbData);
}

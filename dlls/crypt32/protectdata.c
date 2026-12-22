/*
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


/*
 * The Win32 CryptProtectData and CryptUnprotectData functions are meant
 * to provide a mechanism for encrypting data on a machine where other users
 * of the system can't be trusted.  It is used in many examples as a way
 * to store username and password information to the registry, but store
 * it not in the clear.
 *
 * The encryption is symmetric, but the method is unknown.  However, since
 * it is keyed to the machine and the user, it is unlikely that the values
 * would be portable.  Since programs must first call CryptProtectData to
 * get a cipher text, the underlying system doesn't have to exactly
 * match the real Windows version.  However, attempts have been made to
 * at least try to look like the Windows version, including guesses at the
 * purpose of various portions of the "opaque data blob" that is used.
 *
 */

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "ntstatus.h"
#define WIN32_NO_STATUS
#include "windef.h"
#include "winbase.h"
#include "winreg.h"
#include "wincrypt.h"
#include "winternl.h"
#include "bcrypt.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(crypt);

#define CRYPT32_PROTECTDATA_PROV      PROV_RSA_FULL
#define CRYPT32_PROTECTDATA_HASH_CALG CALG_SHA1
#define CRYPT32_PROTECTDATA_HASH_LEN  160
#define CRYPT32_PROTECTDATA_KEY_CALG  CALG_3DES
#define CRYPT32_PROTECTDATA_KEY_LEN   168
#define CRYPT32_PROTECTDATA_SALT_LEN  16

static const BYTE crypt32_protectdata_secret[] = {
    'I','\'','m',' ','h','u','n','t','i','n','g',' ',
    'w','a','b','b','i','t','s',0
};

/*
 * The data format returned by the real Windows CryptProtectData seems
 * to be something like this:

 DWORD  count0;         - how many "info0_*[16]" blocks follow (was always 1)
 BYTE   info0_0[16];    - unknown information - persistent across invocations,
 ...                      reboots, password changes, and users
 DWORD  count1;         - how many "info1_*[16]" blocks follow (was always 1)
 BYTE   info1_0[16];    - unknown information - unique to each user, but
 ...                      persistent across reboots and password changes
 DWORD  null0;          - NULL "end of records"?
 DWORD  str_len;        - byte length of WCHAR string including term
 BYTE   str[str_len];   - The "dataDescription" value as a NULL-terminated
                          little-endian WCHAR string
 ALG_ID cipher_alg;     - cipher algo - was CALG_3DES
 DWORD  cipher_key_len; - cipher key bit length - was 0xa8==168
 DWORD  data_len;       - length of data (was 16 in samples)
 BYTE   data[data_len]; - unknown data (fingerprint?)
 DWORD  null1;          - NULL ?
 ALG_ID hash_alg;       - hash algo - was CALG_SHA1
 DWORD  hash_len;       - bit length of hash - was 0xa0==160
 DWORD  salt_len;       - length of salt(?) data
 BYTE   salt[salt_len]; - salt(?) for symmetric encryption
 DWORD  cipher_len;     - length of cipher(?) data - was close to plain len
 BYTE   cipher[cipher_len]; - cipher text?
 DWORD  crc_len;        - length of fingerprint(?) data - was 20 byte==160b SHA1
 BYTE   crc[crc_len];   - fingerprint of record?

 * The data structures used in Wine are modelled after this guess.
 */

struct protect_data_t
{
    DWORD       count0;
    DATA_BLOB   info0;        /* using this to hold crypt_magic_str */
    DWORD       count1;
    DATA_BLOB   info1;
    DWORD       null0;
    WCHAR *     szDataDescr;  /* serialized differently than the DATA_BLOBs */
    ALG_ID      cipher_alg;
    DWORD       cipher_key_len;
    DATA_BLOB   data0;
    DWORD       null1;
    ALG_ID      hash_alg;
    DWORD       hash_len;
    DATA_BLOB   salt;
    DATA_BLOB   cipher;
    DATA_BLOB   fingerprint;
};

/* this is used to check if an incoming structure was built by Wine */
static const char crypt_magic_str[] = "Wine Crypt32 ok";

/* debugging tool to print strings of hex chars */
static const char *
hex_str(const unsigned char *p, int n)
{
    const char * ptr;
    char report[80];
    int r=-1;
    report[0]='\0';
    ptr = wine_dbg_sprintf("%s","");
    while (--n >= 0)
    {
        if (r++ % 20 == 19)
        {
            ptr = wine_dbg_sprintf("%s%s",ptr,report);
            report[0]='\0';
        }
        sprintf(report+strlen(report),"%s%02x", r ? "," : "", *p++);
    }
    return wine_dbg_sprintf("%s%s",ptr,report);
}

#define TRACE_DATA_BLOB(blob) do { \
    TRACE("%s cbData: %u\n", #blob ,(unsigned int)((blob)->cbData)); \
    TRACE("%s pbData @ %p:%s\n", #blob ,(blob)->pbData, \
          hex_str((blob)->pbData, (blob)->cbData)); \
} while (0)

static
void serialize_dword(DWORD value,BYTE ** ptr)
{
    /*TRACE("called\n");*/

    memcpy(*ptr,&value,sizeof(DWORD));
    *ptr+=sizeof(DWORD);
}

static
void serialize_string(const BYTE *str, BYTE **ptr, DWORD len, DWORD width,
                      BOOL prepend_len)
{
    /*TRACE("called %ux%u\n",(unsigned int)len,(unsigned int)width);*/

    if (prepend_len)
    {
        serialize_dword(len,ptr);
    }
    memcpy(*ptr,str,len*width);
    *ptr+=len*width;
}

static
BOOL unserialize_dword(const BYTE *ptr, DWORD *index, DWORD size, DWORD *value)
{
    /*TRACE("called\n");*/

    if (!ptr || !index || !value) return FALSE;

    if (*index+sizeof(DWORD)>size)
    {
        return FALSE;
    }

    memcpy(value,&(ptr[*index]),sizeof(DWORD));
    *index+=sizeof(DWORD);

    return TRUE;
}

static
BOOL unserialize_string(const BYTE *ptr, DWORD *index, DWORD size,
                        DWORD len, DWORD width, BOOL inline_len,
                        BYTE ** data, DWORD * stored)
{
    /*TRACE("called\n");*/

    if (!ptr || !data) return FALSE;

    if (inline_len) {
        if (!unserialize_dword(ptr,index,size,&len))
            return FALSE;
    }

    /* WineExplorer (BXSRV-12): a stated length near 4 GB wrapped the sum */
    if (*index > size || len > (size - *index) / width)
    {
        return FALSE;
    }

    if (!(*data = CryptMemAlloc( len*width)))
    {
        return FALSE;
    }

    memcpy(*data,&(ptr[*index]),len*width);
    if (stored)
    {
        *stored = len;
    }
    *index+=len*width;

    return TRUE;
}

static
BOOL serialize(const struct protect_data_t *pInfo, DATA_BLOB *pSerial)
{
    BYTE * ptr;
    DWORD dwStrLen;
    DWORD dwStruct;

    TRACE("called\n");

    if (!pInfo || !pInfo->szDataDescr || !pSerial ||
        !pInfo->info0.pbData || !pInfo->info1.pbData ||
        !pInfo->data0.pbData || !pInfo->salt.pbData ||
        !pInfo->cipher.pbData || !pInfo->fingerprint.pbData)
    {
        return FALSE;
    }

    if (pInfo->info0.cbData!=16)
    {
        ERR("protect_data_t info0 not 16 bytes long\n");
    }

    if (pInfo->info1.cbData!=16)
    {
        ERR("protect_data_t info1 not 16 bytes long\n");
    }

    dwStrLen=lstrlenW(pInfo->szDataDescr);

    pSerial->cbData=0;
    pSerial->cbData+=sizeof(DWORD)*8; /* 8 raw DWORDs */
    pSerial->cbData+=sizeof(DWORD)*4; /* 4 BLOBs with size */
    pSerial->cbData+=pInfo->info0.cbData;
    pSerial->cbData+=pInfo->info1.cbData;
    pSerial->cbData+=(dwStrLen+1)*sizeof(WCHAR) + 4; /* str, null, size */
    pSerial->cbData+=pInfo->data0.cbData;
    pSerial->cbData+=pInfo->salt.cbData;
    pSerial->cbData+=pInfo->cipher.cbData;
    pSerial->cbData+=pInfo->fingerprint.cbData;

    /* save the actual structure size */
    dwStruct = pSerial->cbData;
    /* There may be a 256 byte minimum, but I can't prove it. */
    /*if (pSerial->cbData<256) pSerial->cbData=256;*/

    pSerial->pbData=LocalAlloc(LPTR,pSerial->cbData);
    if (!pSerial->pbData) return FALSE;

    ptr=pSerial->pbData;

    /* count0 */
    serialize_dword(pInfo->count0,&ptr);
    /*TRACE("used %u\n",ptr-pSerial->pbData);*/
    
    /* info0 */
    serialize_string(pInfo->info0.pbData,&ptr,
                     pInfo->info0.cbData,sizeof(BYTE),FALSE);
    /*TRACE("used %u\n",ptr-pSerial->pbData);*/

    /* count1 */
    serialize_dword(pInfo->count1,&ptr);
    /*TRACE("used %u\n",ptr-pSerial->pbData);*/

    /* info1 */
    serialize_string(pInfo->info1.pbData,&ptr,
                     pInfo->info1.cbData,sizeof(BYTE),FALSE);
    /*TRACE("used %u\n",ptr-pSerial->pbData);*/

    /* null0 */
    serialize_dword(pInfo->null0,&ptr);
    /*TRACE("used %u\n",ptr-pSerial->pbData);*/
    
    /* szDataDescr */
    serialize_string((BYTE*)pInfo->szDataDescr,&ptr,
                     (dwStrLen+1)*sizeof(WCHAR),sizeof(BYTE),TRUE);
    /*TRACE("used %u\n",ptr-pSerial->pbData);*/

    /* cipher_alg */
    serialize_dword(pInfo->cipher_alg,&ptr);
    /*TRACE("used %u\n",ptr-pSerial->pbData);*/
    /* cipher_key_len */
    serialize_dword(pInfo->cipher_key_len,&ptr);
    /*TRACE("used %u\n",ptr-pSerial->pbData);*/
    
    /* data0 */
    serialize_string(pInfo->data0.pbData,&ptr,
                     pInfo->data0.cbData,sizeof(BYTE),TRUE);
    /*TRACE("used %u\n",ptr-pSerial->pbData);*/

    /* null1 */
    serialize_dword(pInfo->null1,&ptr);
    /*TRACE("used %u\n",ptr-pSerial->pbData);*/
    
    /* hash_alg */
    serialize_dword(pInfo->hash_alg,&ptr);
    /*TRACE("used %u\n",ptr-pSerial->pbData);*/
    /* hash_len */
    serialize_dword(pInfo->hash_len,&ptr);
    /*TRACE("used %u\n",ptr-pSerial->pbData);*/
    
    /* salt */
    serialize_string(pInfo->salt.pbData,&ptr,
                     pInfo->salt.cbData,sizeof(BYTE),TRUE);
    /*TRACE("used %u\n",ptr-pSerial->pbData);*/

    /* cipher */
    serialize_string(pInfo->cipher.pbData,&ptr,
                     pInfo->cipher.cbData,sizeof(BYTE),TRUE);
    /*TRACE("used %u\n",ptr-pSerial->pbData);*/

    /* fingerprint */
    serialize_string(pInfo->fingerprint.pbData,&ptr,
                     pInfo->fingerprint.cbData,sizeof(BYTE),TRUE);
    /*TRACE("used %u\n",ptr-pSerial->pbData);*/

    if (ptr - pSerial->pbData != dwStruct)
    {
        ERR("struct size changed!? expected %lu\n", dwStruct);
        LocalFree(pSerial->pbData);
        pSerial->pbData=NULL;
        pSerial->cbData=0;
        return FALSE;
    }

    return TRUE;
}

static
BOOL unserialize(const DATA_BLOB *pSerial, struct protect_data_t *pInfo)
{
    BYTE * ptr;
    DWORD index;
    DWORD size;
    DWORD dwStrLen;
    BOOL status=TRUE;

    TRACE("called\n");

    if (!pInfo || !pSerial || !pSerial->pbData)
        return FALSE;

    /* WineExplorer: zeroed, so that the caller can free what a failed read allocated */
    memset(pInfo, 0, sizeof(*pInfo));
    index=0;
    ptr=pSerial->pbData;
    size=pSerial->cbData;

    /* count0 */
    if (!unserialize_dword(ptr,&index,size,&pInfo->count0))
    {
        ERR("reading count0 failed!\n");
        return FALSE;
    }
    
    /* info0 */
    if (!unserialize_string(ptr,&index,size,16,sizeof(BYTE),FALSE,
                            &pInfo->info0.pbData, &pInfo->info0.cbData))
    {
        ERR("reading info0 failed!\n");
        return FALSE;
    }

    /* count1 */
    if (!unserialize_dword(ptr,&index,size,&pInfo->count1))
    {
        ERR("reading count1 failed!\n");
        return FALSE;
    }

    /* info1 */
    if (!unserialize_string(ptr,&index,size,16,sizeof(BYTE),FALSE,
                            &pInfo->info1.pbData, &pInfo->info1.cbData))
    {
        ERR("reading info1 failed!\n");
        return FALSE;
    }

    /* null0 */
    if (!unserialize_dword(ptr,&index,size,&pInfo->null0))
    {
        ERR("reading null0 failed!\n");
        return FALSE;
    }
    
    /* szDataDescr */
    if (!unserialize_string(ptr,&index,size,0,sizeof(BYTE),TRUE,
                            (BYTE**)&pInfo->szDataDescr, &dwStrLen))
    {
        ERR("reading szDataDescr failed!\n");
        return FALSE;
    }
    /* WineExplorer (BXSRV-12): the description is read as a string (lstrlenW) before the MAC is checked: one null
     * character, at its end, in whole characters */
    {
        const WCHAR *descr = pInfo->szDataDescr;
        DWORD chars = dwStrLen / sizeof(WCHAR), i;

        if (dwStrLen < sizeof(WCHAR) || dwStrLen % sizeof(WCHAR) || descr[chars - 1])
        {
            ERR("szDataDescr is not a string\n");
            return FALSE;
        }
        for (i = 0; i < chars - 1; i++)
            if (!descr[i])
            {
                ERR("szDataDescr is not a string\n");
                return FALSE;
            }
    }

    /* cipher_alg */
    if (!unserialize_dword(ptr,&index,size,(DWORD*)&pInfo->cipher_alg))
    {
        ERR("reading cipher_alg failed!\n");
        return FALSE;
    }
    
    /* cipher_key_len */
    if (!unserialize_dword(ptr,&index,size,&pInfo->cipher_key_len))
    {
        ERR("reading cipher_key_len failed!\n");
        return FALSE;
    }
    
    /* data0 */
    if (!unserialize_string(ptr,&index,size,0,sizeof(BYTE),TRUE,
                            &pInfo->data0.pbData, &pInfo->data0.cbData))
    {
        ERR("reading data0 failed!\n");
        return FALSE;
    }

    /* null1 */
    if (!unserialize_dword(ptr,&index,size,&pInfo->null1))
    {
        ERR("reading null1 failed!\n");
        return FALSE;
    }
    
    /* hash_alg */
    if (!unserialize_dword(ptr,&index,size,(DWORD*)&pInfo->hash_alg))
    {
        ERR("reading hash_alg failed!\n");
        return FALSE;
    }
    
    /* hash_len */
    if (!unserialize_dword(ptr,&index,size,&pInfo->hash_len))
    {
        ERR("reading hash_len failed!\n");
        return FALSE;
    }
    
    /* salt */
    if (!unserialize_string(ptr,&index,size,0,sizeof(BYTE),TRUE,
                            &pInfo->salt.pbData, &pInfo->salt.cbData))
    {
        ERR("reading salt failed!\n");
        return FALSE;
    }

    /* cipher */
    if (!unserialize_string(ptr,&index,size,0,sizeof(BYTE),TRUE,
                            &pInfo->cipher.pbData, &pInfo->cipher.cbData))
    {
        ERR("reading cipher failed!\n");
        return FALSE;
    }

    /* fingerprint */
    if (!unserialize_string(ptr,&index,size,0,sizeof(BYTE),TRUE,
                            &pInfo->fingerprint.pbData, &pInfo->fingerprint.cbData))
    {
        ERR("reading fingerprint failed!\n");
        return FALSE;
    }

    /* allow structure size to be too big (since some applications
     * will pad this up to 256 bytes, it seems) */
    if (index>size)
    {
        /* this is an impossible-to-reach test, but if the padding
         * issue is ever understood, this may become more useful */
        ERR("loaded corrupt structure! (used %lu expected %lu)\n", index, size);
        status=FALSE;
    }

    return status;
}

/* perform sanity checks */
static
BOOL valid_protect_data(const struct protect_data_t *pInfo)
{
    BOOL status=TRUE;

    TRACE("called\n");

    if (pInfo->count0 != 0x0001)
    {
        ERR("count0 != 0x0001 !\n");
        status=FALSE;
    }
    if (pInfo->count1 != 0x0001)
    {
        ERR("count0 != 0x0001 !\n");
        status=FALSE;
    }
    if (pInfo->null0 != 0x0000)
    {
        ERR("null0 != 0x0000 !\n");
        status=FALSE;
    }
    if (pInfo->null1 != 0x0000)
    {
        ERR("null1 != 0x0000 !\n");
        status=FALSE;
    }
    /* since we have no idea what info0 is used for, and it seems
     * rather constant, we can test for a Wine-specific magic string
     * there to be reasonably sure we're using data created by the Wine
     * implementation of CryptProtectData.
     */
    if (pInfo->info0.cbData!=strlen(crypt_magic_str)+1 ||
        strcmp( (LPCSTR)pInfo->info0.pbData,crypt_magic_str) != 0)
    {
        ERR("info0 magic value not matched !\n");
        status=FALSE;
    }

    if (!status)
    {
        ERR("unrecognized CryptProtectData block\n");
    }

    return status;
}

static
void free_protect_data(struct protect_data_t * pInfo)
{
    TRACE("called\n");

    if (!pInfo) return;

    CryptMemFree(pInfo->info0.pbData);
    CryptMemFree(pInfo->info1.pbData);
    CryptMemFree(pInfo->szDataDescr);
    CryptMemFree(pInfo->data0.pbData);
    CryptMemFree(pInfo->salt.pbData);
    CryptMemFree(pInfo->cipher.pbData);
    CryptMemFree(pInfo->fingerprint.pbData);
}

/* copies a string into a data blob */
static
BYTE *convert_str_to_blob(LPCSTR str, DATA_BLOB *blob)
{
    if (!str || !blob) return NULL;

    blob->cbData=strlen(str)+1;
    if (!(blob->pbData=CryptMemAlloc(blob->cbData)))
    {
        blob->cbData=0;
    }
    else {
        strcpy((LPSTR)blob->pbData, str);
    }

    return blob->pbData;
}

static
BOOL convert_hash_to_blob(HCRYPTHASH hHash, DATA_BLOB * blob)
{
    DWORD dwSize;

    TRACE("called\n");

    if (!blob) return FALSE;

    dwSize=sizeof(DWORD);
    if (!CryptGetHashParam(hHash, HP_HASHSIZE, (BYTE*)&blob->cbData,
                           &dwSize, 0))
    {
        ERR("failed to get hash size\n");
        return FALSE;
    }

    if (!(blob->pbData=CryptMemAlloc(blob->cbData)))
    {
        ERR("failed to allocate blob memory\n");
        return FALSE;
    }

    dwSize=blob->cbData;
    if (!CryptGetHashParam(hHash, HP_HASHVAL, blob->pbData, &dwSize, 0))
    {
        ERR("failed to get hash value\n");
        CryptMemFree(blob->pbData);
        blob->pbData=NULL;
        blob->cbData=0;
        return FALSE;
    }

    return TRUE;
}

/* test that a given hash matches an exported-to-blob hash value */
static
BOOL hash_matches_blob(HCRYPTHASH hHash, const DATA_BLOB *two)
{
    BOOL rc = FALSE;
    DATA_BLOB one;

    if (!two || !two->pbData) return FALSE;

    if (!convert_hash_to_blob(hHash,&one)) {
        return FALSE;
    }

    if ( one.cbData == two->cbData &&
         memcmp( one.pbData, two->pbData, one.cbData ) == 0 )
    {
        rc = TRUE;
    }

    CryptMemFree(one.pbData);
    return rc;
}

/* create an encryption key from a given salt and optional entropy */
static
BOOL load_encryption_key(HCRYPTPROV hProv, DWORD key_len, const DATA_BLOB *salt,
                         const DATA_BLOB *pOptionalEntropy, HCRYPTKEY *phKey)
{
    BOOL rc = TRUE;
    HCRYPTHASH hSaltHash;
    char * szUsername = NULL;
    DWORD dwUsernameLen;
    DWORD dwError;

    /* create hash for salt */
    if (!salt || !phKey ||
        !CryptCreateHash(hProv,CRYPT32_PROTECTDATA_HASH_CALG,0,0,&hSaltHash))
    {
        ERR("CryptCreateHash\n");
        return FALSE;
    }

    /* This should be the "logon credentials" instead of username */
    dwError=GetLastError();
    dwUsernameLen = 0;
    if (!GetUserNameA(NULL, &dwUsernameLen) &&
        GetLastError() == ERROR_INSUFFICIENT_BUFFER && dwUsernameLen &&
        (szUsername = CryptMemAlloc(dwUsernameLen)))
    {
        szUsername[0]='\0';
        GetUserNameA( szUsername, &dwUsernameLen );
    }
    SetLastError(dwError);

    /* salt the hash with:
     * - the user id
     * - an "internal secret"
     * - randomness (from the salt)
     * - user-supplied entropy
     */
    if ((szUsername && !CryptHashData(hSaltHash,(LPBYTE)szUsername,dwUsernameLen,0)) ||
        !CryptHashData(hSaltHash,crypt32_protectdata_secret,
                                 sizeof(crypt32_protectdata_secret)-1,0) ||
        !CryptHashData(hSaltHash,salt->pbData,salt->cbData,0) ||
        (pOptionalEntropy && !CryptHashData(hSaltHash,
                                            pOptionalEntropy->pbData,
                                            pOptionalEntropy->cbData,0)))
    {
        ERR("CryptHashData\n");
        rc = FALSE;
    }

    /* produce a symmetric key */
    if (rc && !CryptDeriveKey(hProv,CRYPT32_PROTECTDATA_KEY_CALG,
                              hSaltHash,key_len << 16 | CRYPT_EXPORTABLE,phKey))
    {
        ERR("CryptDeriveKey\n");
        rc = FALSE;
    }

    /* clean up */
    CryptDestroyHash(hSaltHash);
    CryptMemFree(szUsername);

    return rc;
}

/*
 * WineExplorer (docs/DPAPI_SECRETS.md 4.4): the v2 format. The key comes from the server, from a secret of the
 * caller's effective SID (user scope) or of the machine (CRYPTPROTECT_LOCAL_MACHINE), so a blob opens only for that
 * user, or on that machine. The fields keep the layout above:
 *   info0  "Wine Crypt32 v2"
 *   info1  the secret id (16 bytes)
 *   data0  the scope (32-bit little endian)
 *   cipher_alg CALG_AES_256 (256), hash_alg CALG_SHA_512 (512): labels
 *   salt   16 bytes, drawn by the server
 *   cipher AES-256-CBC, zero IV, PKCS#7 padding, with K_enc = HMAC-SHA-512(K, "enc" || entropy)[0..32]
 *   fingerprint  HMAC-SHA-512(K_mac, every serialized byte before the fingerprint's length),
 *                K_mac = HMAC-SHA-512(K, "mac" || entropy); checked before decrypting
 * The zero IV is safe because K_enc encrypts one message only: the server draws a new salt for every blob.
 */
static const char crypt_magic_v2[] = "Wine Crypt32 v2";
#define V2_MAC_LEN 64
/* the errors when the caller's keys cannot be opened in this logon (the secret is password-bound and not loaded),
 * measured on Windows (DPAPI_SECRETS.md 8): a protect fails with ERROR_ACCESS_DENIED (an S4U token, measurement 4);
 * an unprotect of a blob whose key is not open fails with NTE_BAD_KEY_STATE (after a reset, measurements 8-10) */
#define V2_KEYS_CLOSED_PROTECT   ERROR_ACCESS_DENIED
#define V2_KEYS_CLOSED_UNPROTECT NTE_BAD_KEY_STATE

static NTSTATUS (WINAPI *pNtWexGetProtectKey)( ULONG, ULONG, const UCHAR *, UCHAR * );

static DWORD v2_error( NTSTATUS status, BOOL protect )
{
    switch (status)
    {
    case STATUS_BAD_IMPERSONATION_LEVEL: return protect ? ERROR_ENCRYPTION_FAILED : ERROR_ACCESS_DENIED;
    case STATUS_NOT_FOUND:               return NTE_BAD_KEY_STATE;      /* no such key among the caller's */
    case STATUS_OBJECT_PATH_NOT_FOUND:   return ERROR_PATH_NOT_FOUND;   /* the caller has no key store at all */
    case STATUS_NO_SUCH_LOGON_SESSION:   return protect ? V2_KEYS_CLOSED_PROTECT : V2_KEYS_CLOSED_UNPROTECT;
    case STATUS_ACCESS_DENIED:           return ERROR_ACCESS_DENIED;
    case STATUS_NOT_IMPLEMENTED:         return ERROR_CALL_NOT_IMPLEMENTED;
    case STATUS_CONNECTION_DISCONNECTED: return ERROR_SERVICE_NOT_ACTIVE;  /* session 0 does not answer */
    /* passing conditions keep errors of their own, never "the keys are gone" or "the blob is bad": a program that
     * takes a failed unprotect for a lost key makes a new one and drops what the old one protected */
    case STATUS_IO_TIMEOUT:              return ERROR_TIMEOUT;             /* a linked server did not answer in time */
    case STATUS_RETRY:                   return ERROR_BUSY;                /* the keys stayed busy through the retries */
    case STATUS_NO_MEMORY:
    case STATUS_INSUFFICIENT_RESOURCES:  return ERROR_NOT_ENOUGH_MEMORY;   /* also the link's in-flight limit */
    default:                             return RtlNtStatusToDosError( status );
    }
}

static NTSTATUS v2_get_key( DWORD scope, BOOL new_blob, const BYTE id[16], const BYTE salt[16], BYTE out[64] )
{
    BYTE in[32];

    if (!pNtWexGetProtectKey)
    {
        pNtWexGetProtectKey = (void *)GetProcAddress( GetModuleHandleW( L"ntdll.dll" ), "NtWexGetProtectKey" );
        if (!pNtWexGetProtectKey) return STATUS_NOT_IMPLEMENTED;
    }
    if (new_blob) return pNtWexGetProtectKey( scope, 1 /* WEX_PROTECT_NEW */, NULL, out );
    memcpy( in, id, 16 );
    memcpy( in + 16, salt, 16 );
    return pNtWexGetProtectKey( scope, 0, in, out );
}

/* HMAC-SHA-512(key, a || b) */
static BOOL v2_hmac( const BYTE *key, ULONG key_len, const BYTE *a, ULONG a_len, const BYTE *b, ULONG b_len,
                     BYTE out[64] )
{
    BCRYPT_HASH_HANDLE hash;
    BOOL ret;

    if (BCryptCreateHash( BCRYPT_HMAC_SHA512_ALG_HANDLE, &hash, NULL, 0, (UCHAR *)key, key_len, 0 )) return FALSE;
    ret = !BCryptHashData( hash, (UCHAR *)a, a_len, 0 ) && (!b_len || !BCryptHashData( hash, (UCHAR *)b, b_len, 0 )) &&
          !BCryptFinishHash( hash, out, 64, 0 );
    BCryptDestroyHash( hash );
    return ret;
}

/* K_enc (32 bytes) and K_mac (64) from the server's key and the entropy (C1) */
static BOOL v2_keys( const BYTE key[32], const DATA_BLOB *entropy, BYTE enc[32], BYTE mac[64] )
{
    const BYTE *e = entropy && entropy->cbData ? entropy->pbData : NULL;
    ULONG e_len = e ? entropy->cbData : 0;
    BYTE full[64];

    if (!v2_hmac( key, 32, (const BYTE *)"enc", 3, e, e_len, full )) return FALSE;
    memcpy( enc, full, 32 );
    SecureZeroMemory( full, sizeof(full) );
    return v2_hmac( key, 32, (const BYTE *)"mac", 3, e, e_len, mac );
}

/* AES-256-CBC with a zero IV and PKCS#7 padding; *out is LocalAlloc'ed */
static BOOL v2_crypt( BOOL encrypt, const BYTE key[32], const BYTE *in, DWORD in_len, BYTE **out, DWORD *out_len )
{
    BCRYPT_KEY_HANDLE handle;
    BYTE iv[16];
    ULONG size = 0;
    NTSTATUS status;

    *out = NULL;
    if (BCryptGenerateSymmetricKey( BCRYPT_AES_CBC_ALG_HANDLE, &handle, NULL, 0, (UCHAR *)key, 32, 0 )) return FALSE;
    memset( iv, 0, sizeof(iv) );
    if (encrypt) status = BCryptEncrypt( handle, (UCHAR *)in, in_len, NULL, iv, sizeof(iv), NULL, 0, &size, BCRYPT_BLOCK_PADDING );
    else status = BCryptDecrypt( handle, (UCHAR *)in, in_len, NULL, iv, sizeof(iv), NULL, 0, &size, BCRYPT_BLOCK_PADDING );
    if (!status && !(*out = LocalAlloc( LPTR, size ? size : 1 ))) status = STATUS_NO_MEMORY;
    if (!status)
    {
        memset( iv, 0, sizeof(iv) );
        if (encrypt) status = BCryptEncrypt( handle, (UCHAR *)in, in_len, NULL, iv, sizeof(iv), *out, size, &size, BCRYPT_BLOCK_PADDING );
        else status = BCryptDecrypt( handle, (UCHAR *)in, in_len, NULL, iv, sizeof(iv), *out, size, &size, BCRYPT_BLOCK_PADDING );
    }
    BCryptDestroyKey( handle );
    if (status)
    {
        if (*out) { SecureZeroMemory( *out, LocalSize( *out ) ); LocalFree( *out ); }
        *out = NULL;
        return FALSE;
    }
    *out_len = size;
    return TRUE;
}

/* the MAC over a serialized v2 blob (all of it but the fingerprint's length and the fingerprint) */
static BOOL v2_mac( const BYTE mac_key[64], const DATA_BLOB *serial, BYTE mac[V2_MAC_LEN] )
{
    if (serial->cbData < sizeof(DWORD) + V2_MAC_LEN) return FALSE;
    return v2_hmac( mac_key, 64, serial->pbData, serial->cbData - sizeof(DWORD) - V2_MAC_LEN, NULL, 0, mac );
}

static BOOL v2_mac_equal( const BYTE *a, const BYTE *b )
{
    BYTE diff = 0;
    unsigned int i;

    for (i = 0; i < V2_MAC_LEN; i++) diff |= a[i] ^ b[i];
    return !diff;
}

static BOOL is_v2( const struct protect_data_t *info )
{
    return info->info0.cbData == sizeof(crypt_magic_v2) && !memcmp( info->info0.pbData, crypt_magic_v2, sizeof(crypt_magic_v2) );
}

/* 4.6: the old format can be forged by anyone; an administrator (or a later release) may stop reading it */
static BOOL read_legacy_allowed(void)
{
    DWORD value = 1, size = sizeof(value);

    if (RegGetValueW( HKEY_LOCAL_MACHINE, L"Software\\Wine\\Crypt32", L"ReadLegacyProtectedData",
                      RRF_RT_REG_DWORD, NULL, &value, &size ))
        value = 1;
    return value != 0;
}

static BOOL protect_v2( const DATA_BLOB *in, LPCWSTR descr, const DATA_BLOB *entropy, DWORD flags, DATA_BLOB *out )
{
    DWORD scope = (flags & CRYPTPROTECT_LOCAL_MACHINE) ? 1 : 0, len = lstrlenW( descr ) + 1;
    struct protect_data_t info;
    BYTE key[64], enc[32], mac_key[64], mac[V2_MAC_LEN];
    NTSTATUS status;
    BOOL ret = FALSE;

    memset( &info, 0, sizeof(info) );
    if ((status = v2_get_key( scope, TRUE, NULL, NULL, key )))
    {
        SetLastError( v2_error( status, TRUE ) );
        return FALSE;
    }
    info.count0 = info.count1 = 1;
    info.cipher_alg = CALG_AES_256;
    info.cipher_key_len = 256;
    info.hash_alg = CALG_SHA_512;
    info.hash_len = 512;
    if (!convert_str_to_blob( crypt_magic_v2, &info.info0 ) ||
        !(info.info1.pbData = CryptMemAlloc( 16 )) ||
        !(info.data0.pbData = CryptMemAlloc( sizeof(DWORD) )) ||
        !(info.salt.pbData = CryptMemAlloc( 16 )) ||
        !(info.fingerprint.pbData = CryptMemAlloc( V2_MAC_LEN )) ||
        !(info.szDataDescr = CryptMemAlloc( len * sizeof(WCHAR) )))
    {
        SetLastError( ERROR_NOT_ENOUGH_MEMORY );
        goto done;
    }
    memcpy( info.info1.pbData, key + 32, 16 );
    info.info1.cbData = 16;
    memcpy( info.data0.pbData, &scope, sizeof(scope) );
    info.data0.cbData = sizeof(scope);
    memcpy( info.salt.pbData, key + 48, 16 );
    info.salt.cbData = 16;
    memset( info.fingerprint.pbData, 0, V2_MAC_LEN );
    info.fingerprint.cbData = V2_MAC_LEN;
    memcpy( info.szDataDescr, descr, len * sizeof(WCHAR) );

    if (!v2_keys( key, entropy, enc, mac_key )) goto done;
    {
        BYTE *cipher;
        DWORD cipher_len;

        if (!v2_crypt( TRUE, enc, in->pbData, in->cbData, &cipher, &cipher_len )) goto done;
        /* the structure's blobs are CryptMemAlloc'ed */
        if (!(info.cipher.pbData = CryptMemAlloc( cipher_len )))
        {
            LocalFree( cipher );
            goto done;
        }
        memcpy( info.cipher.pbData, cipher, cipher_len );
        info.cipher.cbData = cipher_len;
        LocalFree( cipher );
    }
    if (!serialize( &info, out )) goto done;
    if (!v2_mac( mac_key, out, mac ))
    {
        LocalFree( out->pbData );
        out->pbData = NULL;
        out->cbData = 0;
        goto done;
    }
    memcpy( out->pbData + out->cbData - V2_MAC_LEN, mac, V2_MAC_LEN );
    ret = TRUE;

done:
    if (!ret && GetLastError() == ERROR_SUCCESS) SetLastError( ERROR_ENCRYPTION_FAILED );
    SecureZeroMemory( key, sizeof(key) );
    SecureZeroMemory( enc, sizeof(enc) );
    SecureZeroMemory( mac_key, sizeof(mac_key) );
    free_protect_data( &info );
    return ret;
}

static BOOL unprotect_v2( const struct protect_data_t *info, const DATA_BLOB *entropy, DATA_BLOB *out )
{
    BYTE key[64], enc[32], mac_key[64], mac[V2_MAC_LEN];
    DATA_BLOB serial = { 0, NULL };
    DWORD scope;
    NTSTATUS status;
    BOOL ret = FALSE;

    if (info->count0 != 1 || info->count1 != 1 || info->null0 || info->null1 || info->info1.cbData != 16 ||
        info->data0.cbData != sizeof(DWORD) || info->salt.cbData != 16 || info->fingerprint.cbData != V2_MAC_LEN ||
        info->cipher_alg != CALG_AES_256 || info->hash_alg != CALG_SHA_512 || !info->cipher.cbData ||
        info->cipher.cbData % 16)
    {
        SetLastError( ERROR_INVALID_DATA );
        return FALSE;
    }
    memcpy( &scope, info->data0.pbData, sizeof(scope) );
    if (scope > 1)
    {
        SetLastError( ERROR_INVALID_DATA );
        return FALSE;
    }
    if ((status = v2_get_key( scope, FALSE, info->info1.pbData, info->salt.pbData, key )))
    {
        SetLastError( v2_error( status, FALSE ) );
        return FALSE;
    }
    /* the MAC first, over the structure as written (C1) */
    if (!v2_keys( key, entropy, enc, mac_key ) || !serialize( info, &serial ) || !v2_mac( mac_key, &serial, mac ) ||
        !v2_mac_equal( mac, info->fingerprint.pbData ))
    {
        SetLastError( ERROR_INVALID_DATA );  /* a wrong entropy or a changed blob, as Windows */
        goto done;
    }
    if (!v2_crypt( FALSE, enc, info->cipher.pbData, info->cipher.cbData, &out->pbData, &out->cbData ))
    {
        SetLastError( ERROR_INVALID_DATA );  /* a wrong entropy or a changed blob, as Windows */
        goto done;
    }
    ret = TRUE;

done:
    if (serial.pbData) LocalFree( serial.pbData );
    SecureZeroMemory( key, sizeof(key) );
    SecureZeroMemory( enc, sizeof(enc) );
    SecureZeroMemory( mac_key, sizeof(mac_key) );
    return ret;
}

/* debugging tool to print the structures of a ProtectData call */
static void
report(const DATA_BLOB* pDataIn, const DATA_BLOB* pOptionalEntropy,
       CRYPTPROTECT_PROMPTSTRUCT* pPromptStruct, DWORD dwFlags)
{
    TRACE("pPromptStruct: %p\n", pPromptStruct);
    if (pPromptStruct)
    {
        TRACE("  cbSize: 0x%lx\n", pPromptStruct->cbSize);
        TRACE("  dwPromptFlags: 0x%lx\n", pPromptStruct->dwPromptFlags);
        TRACE("  hwndApp: %p\n", pPromptStruct->hwndApp);
        TRACE("  szPrompt: %p %s\n",
              pPromptStruct->szPrompt,
              pPromptStruct->szPrompt ? debugstr_w(pPromptStruct->szPrompt)
              : "");
    }
    TRACE("dwFlags: 0x%04lx\n", dwFlags);
    TRACE_DATA_BLOB(pDataIn);
    if (pOptionalEntropy)
    {
        TRACE_DATA_BLOB(pOptionalEntropy);
        TRACE("  %s\n",debugstr_an((LPCSTR)pOptionalEntropy->pbData,pOptionalEntropy->cbData));
    }

}


/***************************************************************************
 * CryptProtectData     [CRYPT32.@]
 *
 * Generate Cipher data from given Plain and Entropy data.
 *
 * PARAMS
 *  pDataIn          [I] Plain data to be enciphered
 *  szDataDescr      [I] Optional Unicode string describing the Plain data
 *  pOptionalEntropy [I] Optional entropy data to adjust cipher, can be NULL
 *  pvReserved       [I] Reserved, must be NULL
 *  pPromptStruct    [I] Structure describing if/how to prompt during ciphering
 *  dwFlags          [I] Flags describing options to the ciphering
 *  pDataOut         [O] Resulting Cipher data, for calls to CryptUnprotectData
 *
 * RETURNS
 *  TRUE  If a Cipher was generated.
 *  FALSE If something failed and no Cipher is available.
 *
 * FIXME
 *  The true Windows encryption and keying mechanisms are unknown.
 *
 *  dwFlags and pPromptStruct are currently ignored.
 *
 * NOTES
 *  Memory allocated in pDataOut must be freed with LocalFree.
 *
 */
BOOL WINAPI CryptProtectData(DATA_BLOB* pDataIn,
                             LPCWSTR szDataDescr,
                             DATA_BLOB* pOptionalEntropy,
                             PVOID pvReserved,
                             CRYPTPROTECT_PROMPTSTRUCT* pPromptStruct,
                             DWORD dwFlags,
                             DATA_BLOB* pDataOut)
{
    BOOL rc = FALSE;

    TRACE("called\n");

    SetLastError(ERROR_SUCCESS);

    if (!pDataIn || !pDataOut)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        goto finished;
    }

    /* debug: show our arguments */
    report(pDataIn,pOptionalEntropy,pPromptStruct,dwFlags);
    TRACE("\tszDataDescr: %p %s\n", szDataDescr,
          szDataDescr ? debugstr_w(szDataDescr) : "");

    /* Windows appears to create an empty szDataDescr instead of maintaining
     * a NULL */
    if (!szDataDescr)
        szDataDescr = L"";

    /* WineExplorer: the v2 format, keyed by the server (DPAPI_SECRETS.md 4.4) */
    rc = protect_v2(pDataIn, szDataDescr, pOptionalEntropy, dwFlags, pDataOut);

finished:
    /* If some error occurred, and no error code was set, force one. */
    if (!rc && GetLastError()==ERROR_SUCCESS)
    {
        SetLastError(ERROR_INVALID_DATA);
    }

    if (rc)
    {
        SetLastError(ERROR_SUCCESS);

        TRACE_DATA_BLOB(pDataOut);
    }

    TRACE("returning %s\n", rc ? "ok" : "FAIL");

    return rc;
}


/***************************************************************************
 * CryptUnprotectData   [CRYPT32.@]
 *
 * Generate Plain data and Description from given Cipher and Entropy data.
 *
 * PARAMS
 *  pDataIn          [I] Cipher data to be decoded
 *  ppszDataDescr    [O] Optional Unicode string describing the Plain data
 *  pOptionalEntropy [I] Optional entropy data to adjust cipher, can be NULL
 *  pvReserved       [I] Reserved, must be NULL
 *  pPromptStruct    [I] Structure describing if/how to prompt during decoding
 *  dwFlags          [I] Flags describing options to the decoding
 *  pDataOut         [O] Resulting Plain data, from calls to CryptProtectData
 *
 * RETURNS
 *  TRUE  If a Plain was generated.
 *  FALSE If something failed and no Plain is available.
 *
 * FIXME
 *  The true Windows encryption and keying mechanisms are unknown.
 *
 *  dwFlags and pPromptStruct are currently ignored.
 *
 * NOTES
 *  Memory allocated in pDataOut and non-NULL ppszDataDescr must be freed
 *  with LocalFree.
 *
 */
BOOL WINAPI CryptUnprotectData(DATA_BLOB* pDataIn,
                               LPWSTR * ppszDataDescr,
                               DATA_BLOB* pOptionalEntropy,
                               PVOID pvReserved,
                               CRYPTPROTECT_PROMPTSTRUCT* pPromptStruct,
                               DWORD dwFlags,
                               DATA_BLOB* pDataOut)
{
    BOOL rc = FALSE, legacy = FALSE;

    HCRYPTPROV hProv;
    struct protect_data_t protect_data;
    HCRYPTHASH hHash;
    HCRYPTKEY hKey;
    DWORD dwLength;

    const char * announce_bad_opaque_data = "CryptUnprotectData received a DATA_BLOB that seems to have NOT been generated by Wine.  Please enable tracing ('export WINEDEBUG=crypt') to see details.";

    TRACE("called\n");

    SetLastError(ERROR_SUCCESS);

    if (!pDataIn || !pDataOut)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        goto finished;
    }
    if (!pDataIn->cbData)
    {
        SetLastError(ERROR_INVALID_DATA);
        goto finished;
    }

    /* debug: show our arguments */
    report(pDataIn,pOptionalEntropy,pPromptStruct,dwFlags);
    TRACE("\tppszDataDescr: %p\n", ppszDataDescr);

    /* take apart the opaque blob; WineExplorer: zeroed first, since a failed read is freed (the caller owns it) */
    memset(&protect_data, 0, sizeof(protect_data));
    if (!unserialize(pDataIn, &protect_data))
    {
        SetLastError(ERROR_INVALID_DATA);
        FIXME("%s\n",announce_bad_opaque_data);
        goto free_protect_data;  /* WineExplorer: the fields read before the failure (stock leaked them) */
    }

    /* WineExplorer: the v2 format (DPAPI_SECRETS.md 4.4) */
    if (is_v2(&protect_data))
    {
        if (!unprotect_v2(&protect_data, pOptionalEntropy, pDataOut))
            goto free_protect_data;
        dwLength = (lstrlenW(protect_data.szDataDescr)+1) * sizeof(WCHAR);
        if (ppszDataDescr && !(*ppszDataDescr = LocalAlloc(LPTR,dwLength)))
        {
            SecureZeroMemory(pDataOut->pbData, pDataOut->cbData);
            LocalFree(pDataOut->pbData);
            pDataOut->pbData = NULL;
            pDataOut->cbData = 0;
            SetLastError(ERROR_NOT_ENOUGH_MEMORY);
            goto free_protect_data;
        }
        if (ppszDataDescr) memcpy(*ppszDataDescr,protect_data.szDataDescr,dwLength);
        rc = TRUE;
        goto free_protect_data;
    }

    /* perform basic validation on the resulting structure */
    if (!valid_protect_data(&protect_data))
    {
        SetLastError(ERROR_INVALID_DATA);
        FIXME("%s\n",announce_bad_opaque_data);
        goto free_protect_data;
    }

    /* the old format (4.6): keyed by the user name only, so anyone can forge it; read while allowed */
    if (!read_legacy_allowed())
    {
        WARN("an old-format blob was refused (ReadLegacyProtectedData is 0)\n");
        SetLastError(ERROR_INVALID_DATA);
        goto free_protect_data;
    }

    /* get a crypt context */
    if (!CryptAcquireContextW(&hProv,NULL,MS_ENHANCED_PROV_W,CRYPT32_PROTECTDATA_PROV,CRYPT_VERIFYCONTEXT))
    {
        ERR("CryptAcquireContextW failed\n");
        goto free_protect_data;
    }

    /* load key */
    if (!load_encryption_key(hProv,protect_data.cipher_key_len,&protect_data.salt,pOptionalEntropy,&hKey))
    {
        goto free_context;
    }

    /* create a hash for the decryption validation */
    if (!CryptCreateHash(hProv,CRYPT32_PROTECTDATA_HASH_CALG,0,0,&hHash))
    {
        ERR("CryptCreateHash\n");
        goto free_key;
    }

    /* prepare for plaintext */
    pDataOut->cbData=protect_data.cipher.cbData;
    if (!(pDataOut->pbData=LocalAlloc( LPTR, pDataOut->cbData)))
    {
        ERR("CryptMemAlloc\n");
        goto free_hash;
    }
    memcpy(pDataOut->pbData,protect_data.cipher.pbData,protect_data.cipher.cbData);

    /* decrypt! */
    if (!CryptDecrypt(hKey, hHash, TRUE, 0, pDataOut->pbData,
                      &pDataOut->cbData) ||
        /* check the hash fingerprint */
        pDataOut->cbData > protect_data.cipher.cbData ||
        !hash_matches_blob(hHash, &protect_data.fingerprint))
    {
        SetLastError(ERROR_INVALID_DATA);

        LocalFree( pDataOut->pbData );
        pDataOut->pbData = NULL;
        pDataOut->cbData = 0;

        goto free_hash;
    }

    /* Copy out the description */
    dwLength = (lstrlenW(protect_data.szDataDescr)+1) * sizeof(WCHAR);
    if (ppszDataDescr)
    {
        if (!(*ppszDataDescr = LocalAlloc(LPTR,dwLength)))
        {
            ERR("LocalAlloc (ppszDataDescr)\n");
            goto free_hash;
        }
        else {
            memcpy(*ppszDataDescr,protect_data.szDataDescr,dwLength);
        }
    }

    /* success! */
    rc = TRUE;
    legacy = TRUE;

free_hash:
    CryptDestroyHash(hHash);
free_key:
    CryptDestroyKey(hKey);
free_context:
    CryptReleaseContext(hProv,0);
free_protect_data:
    free_protect_data(&protect_data);
finished:
    /* If some error occurred, and no error code was set, force one. */
    if (!rc && GetLastError()==ERROR_SUCCESS)
    {
        SetLastError(ERROR_INVALID_DATA);
    }

    if (rc) {
        SetLastError(ERROR_SUCCESS);
        if (legacy)
        {
            static BOOL warned;
            if (!warned++) WARN("old-format CryptProtectData blobs are read; saving them again protects them\n");
            if (dwFlags & CRYPTPROTECT_VERIFY_PROTECTION) SetLastError(CRYPT_I_NEW_PROTECTION_REQUIRED);
        }

        if (ppszDataDescr)
        {
            TRACE("szDataDescr: %s\n",debugstr_w(*ppszDataDescr));
        }
        TRACE_DATA_BLOB(pDataOut);
    }

    TRACE("returning %s\n", rc ? "ok" : "FAIL");

    return rc;
}

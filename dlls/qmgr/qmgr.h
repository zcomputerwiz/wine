/*
 * Queue Manager definitions
 *
 * Copyright 2007 Google (Roy Shea)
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

#ifndef __QMGR_H__
#define __QMGR_H__

#include "windef.h"
#define COBJMACROS
#include "bits.h"
#include "bits1_5.h"
#include "bits2_0.h"
#include "bits2_5.h"
#include "bits3_0.h"

#include <string.h>
#include "wine/list.h"

#define VALID_SECURITY_FLAGS (BG_SSL_ENABLE_CRL_CHECK | BG_SSL_IGNORE_CERT_CN_INVALID | BG_SSL_IGNORE_CERT_DATE_INVALID | \
                              BG_SSL_IGNORE_UNKNOWN_CA | BG_SSL_IGNORE_CERT_WRONG_USAGE | BG_HTTP_REDIRECT_POLICY_ALLOW_REPORT | \
                              BG_HTTP_REDIRECT_POLICY_DISALLOW | BG_HTTP_REDIRECT_POLICY_ALLOW_HTTPS_TO_HTTP)
#define VALID_NOTIFY_FLAGS (BG_NOTIFY_JOB_TRANSFERRED | BG_NOTIFY_JOB_ERROR | BG_NOTIFY_DISABLE | \
                            BG_NOTIFY_JOB_MODIFICATION | BG_NOTIFY_FILE_TRANSFERRED)
#define MAX_DESCRIPTION_LEN 1024
#define MIN_RETRY_DELAY     5       /* seconds */

/* Background copy job vtbl and related data */
typedef struct
{
    IBackgroundCopyJob4 IBackgroundCopyJob4_iface;
    IBackgroundCopyJobHttpOptions IBackgroundCopyJobHttpOptions_iface;
    LONG ref;
    LPWSTR displayName;
    LPWSTR description;
    BG_JOB_TYPE type;
    GUID jobId;
    struct list files;
    BG_JOB_PROGRESS jobProgress;
    BG_JOB_STATE state;
    ULONG notify_flags;
    IBackgroundCopyCallback2 *callback;
    BOOL callback2; /* IBackgroundCopyCallback2 is supported in addition to IBackgroundCopyCallback */
    /* Protects file list, and progress */
    CRITICAL_SECTION cs;
    struct list entryFromQmgr;
    struct
    {
        WCHAR              *headers;
        ULONG               flags;
        BG_AUTH_CREDENTIALS creds[BG_AUTH_TARGET_PROXY][BG_AUTH_SCHEME_PASSPORT];
    } http_options;
    struct
    {
        BG_ERROR_CONTEXT      context;
        HRESULT               code;
        IBackgroundCopyFile2 *file;     /* one of the job's, without a reference */
    } error;
    ULONG error_count;
    ULONG retry_delay;              /* in seconds, both */
    ULONG no_progress_timeout;
    ULONGLONG failed_time;          /* of the last transient error, both as GetTickCount64() */
    ULONGLONG progress_time;        /* of the last content, or of Resume */
    unsigned int attempts;          /* since Resume that brought nothing */
    BOOL progress;                  /* the present attempt brought content; the worker's own */
    BG_JOB_TIMES times;             /* with the lock of the manager */
    BOOL completing;                /* Complete has begun to rename */
    BOOL removed;                   /* from the store, for good */
    ULONGLONG saved_time;
    HANDLE cancel;
    BOOL active;    /* the worker has this job; it takes one only with the lock */
    HANDLE done;    /* set when it has not */
} BackgroundCopyJobImpl;

struct file_id
{
    DWORD volume;
    DWORD index_high;
    DWORD index_low;
};

/* Background copy file vtbl and related data */
typedef struct
{
    IBackgroundCopyFile2 IBackgroundCopyFile2_iface;
    LONG ref;
    BG_FILE_INFO info;
    BG_FILE_PROGRESS fileProgress;
    WCHAR *target;              /* full path of the local name */
    WCHAR *folder;              /* its folder, with the last backslash */
    struct file_id folder_id;
    WCHAR temp_name[14];        /* the temporary file in the folder, empty when there is none */
    struct file_id temp_id;
    UINT64 temp_pos;            /* where open_temp_file goes on */
    UINT64 safe_pos;            /* of BytesTransferred, what is on the disk */
    BOOL transferred;           /* the temporary file is complete */
    BOOL renamed;               /* Complete is done with it */
    DWORD attributes;           /* of a local source, for the target */
    FILETIME modified;          /* of the source, zero when not known */
    BOOL no_size;               /* the server's answer to HEAD didn't tell it, the one to GET has to */
    struct list entryFromJob;
    BackgroundCopyJobImpl *owner;
} BackgroundCopyFileImpl;

/* Background copy manager vtbl and related data */
typedef struct
{
    IBackgroundCopyManager IBackgroundCopyManager_iface;
    /* Protects job list, job states, and jobEvent  */
    CRITICAL_SECTION cs;
    HANDLE jobEvent;
    struct list jobs;
} BackgroundCopyManagerImpl;

typedef struct
{
    IClassFactory IClassFactory_iface;
} ClassFactoryImpl;

extern HANDLE stop_event;
extern ClassFactoryImpl BITS_ClassFactory;
extern BackgroundCopyManagerImpl globalMgr;

HRESULT BackgroundCopyManagerConstructor(LPVOID *ppObj);
HRESULT BackgroundCopyJobConstructor(LPCWSTR displayName, BG_JOB_TYPE type,
                                     GUID *pJobId, BackgroundCopyJobImpl **job);
HRESULT enum_copy_job_create(BackgroundCopyManagerImpl *qmgr,
        IEnumBackgroundCopyJobs **enumjob);
HRESULT BackgroundCopyFileConstructor(BackgroundCopyJobImpl *owner,
                                      LPCWSTR remoteName, LPCWSTR localName,
                                      BackgroundCopyFileImpl **file);
HRESULT EnumBackgroundCopyFilesConstructor(BackgroundCopyJobImpl*, IEnumBackgroundCopyFiles**);
HRESULT create_empty_job(const GUID *id, BackgroundCopyJobImpl **job);
void restore_job(BackgroundCopyJobImpl *job);
DWORD WINAPI fileTransfer(void *param);
void open_store(void);
BOOL is_store_open(void);
void close_store(void);
void save_job(BackgroundCopyJobImpl *job);
void remove_job(BackgroundCopyJobImpl *job);
void set_start_type(BOOL have_jobs);
void processJob(BackgroundCopyJobImpl *job);
void retryJob(BackgroundCopyJobImpl *job);
BOOL get_retry_time(BackgroundCopyJobImpl *job, DWORD *wait);
void update_total_size(BackgroundCopyJobImpl *job);
HRESULT query_file(BackgroundCopyFileImpl *file);
HRESULT transfer_file(BackgroundCopyFileImpl *file);
BOOL is_transient_error(const BackgroundCopyJobImpl *job, HRESULT code);
BOOL is_http_url(const WCHAR *url);
HRESULT check_remote_name(const WCHAR *name);
HRESULT check_file_names(const BG_FILE_INFO *info);
HRESULT set_target_name(BackgroundCopyFileImpl *file);
HRESULT prepare_target(BackgroundCopyFileImpl *file);
HRESULT check_temp_file(BackgroundCopyFileImpl *file);
HRESULT flush_temp_file(BackgroundCopyFileImpl *file);
HRESULT open_temp_file(BackgroundCopyFileImpl *file, HANDLE *handle);
HRESULT set_temp_file_size(HANDLE handle, UINT64 size);
HRESULT finish_temp_file(BackgroundCopyFileImpl *file, HANDLE handle);
HRESULT open_source_file(BackgroundCopyFileImpl *file, HANDLE *handle);
HRESULT rename_temp_file(BackgroundCopyFileImpl *file);
HRESULT delete_temp_file(BackgroundCopyFileImpl *file);
BOOL transitionJobState(BackgroundCopyJobImpl *job, BG_JOB_STATE from, BG_JOB_STATE to);

/* Little helper functions */
static inline WCHAR *co_strdupW(const WCHAR *src)
{
    WCHAR *dst = CoTaskMemAlloc((lstrlenW(src) + 1) * sizeof(WCHAR));
    if (dst) lstrcpyW(dst, src);
    return dst;
}

static inline HRESULT return_strval(const WCHAR *str, WCHAR **ret)
{
    int len;

    if (!ret) return E_INVALIDARG;

    len = lstrlenW(str);
    *ret = CoTaskMemAlloc((len+1)*sizeof(WCHAR));
    if (!*ret) return E_OUTOFMEMORY;
    lstrcpyW(*ret, str);
    return S_OK;
}

#endif /* __QMGR_H__ */

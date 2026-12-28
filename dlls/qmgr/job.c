/*
 * Background Copy Job Interface for BITS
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

#include <stdarg.h>

#include "windef.h"
#include "winbase.h"
#include "qmgr.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(qmgr);

/* in seconds, as on Windows */
#define DEFAULT_RETRY_DELAY         600
#define DEFAULT_NO_PROGRESS_TIMEOUT 1209600

BOOL transitionJobState(BackgroundCopyJobImpl *job, BG_JOB_STATE from, BG_JOB_STATE to)
{
    BOOL ret = FALSE;

    EnterCriticalSection(&globalMgr.cs);
    if (job->state == from)
    {
        job->state = to;
        ret = TRUE;
    }
    LeaveCriticalSection(&globalMgr.cs);
    return ret;
}

/* with the lock of the manager, like all of the error */
static void clear_error(BackgroundCopyJobImpl *job)
{
    job->error.context = 0;
    job->error.code = S_OK;
    job->error.file = NULL;
}

/* The client has changed the job. Not with the lock of the manager. */
static void save_change(BackgroundCopyJobImpl *job)
{
    EnterCriticalSection(&globalMgr.cs);
    GetSystemTimeAsFileTime(&job->times.ModificationTime);
    LeaveCriticalSection(&globalMgr.cs);
    save_job(job);
}

static void set_job_state(BackgroundCopyJobImpl *job, BG_JOB_STATE state)
{
    EnterCriticalSection(&globalMgr.cs);
    job->state = state;
    LeaveCriticalSection(&globalMgr.cs);
}

struct copy_error
{
    IBackgroundCopyError  IBackgroundCopyError_iface;
    LONG                  refs;
    BG_ERROR_CONTEXT      context;
    HRESULT               code;
    IBackgroundCopyFile2 *file;
};

static inline struct copy_error *impl_from_IBackgroundCopyError(IBackgroundCopyError *iface)
{
    return CONTAINING_RECORD(iface, struct copy_error, IBackgroundCopyError_iface);
}

static HRESULT WINAPI copy_error_QueryInterface(
    IBackgroundCopyError *iface,
    REFIID riid,
    void **obj)
{
    struct copy_error *error = impl_from_IBackgroundCopyError(iface);

    TRACE("(%p)->(%s %p)\n", error, debugstr_guid(riid), obj);

    if (IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IBackgroundCopyError))
    {
        *obj = &error->IBackgroundCopyError_iface;
    }
    else
    {
        *obj = NULL;
        WARN("interface %s not supported\n", debugstr_guid(riid));
        return E_NOINTERFACE;
    }

    IBackgroundCopyError_AddRef(iface);
    return S_OK;
}

static ULONG WINAPI copy_error_AddRef(
    IBackgroundCopyError *iface)
{
    struct copy_error *error = impl_from_IBackgroundCopyError(iface);
    LONG refs = InterlockedIncrement(&error->refs);
    TRACE("(%p)->(%ld)\n", error, refs);
    return refs;
}

static ULONG WINAPI copy_error_Release(
    IBackgroundCopyError *iface)
{
    struct copy_error *error = impl_from_IBackgroundCopyError(iface);
    LONG refs = InterlockedDecrement(&error->refs);

    TRACE("(%p)->(%ld)\n", error, refs);

    if (!refs)
    {
        if (error->file) IBackgroundCopyFile2_Release(error->file);
        free(error);
    }
    return refs;
}

static HRESULT WINAPI copy_error_GetError(
    IBackgroundCopyError *iface,
    BG_ERROR_CONTEXT *pContext,
    HRESULT *pCode)
{
    struct copy_error *error = impl_from_IBackgroundCopyError(iface);

    TRACE("(%p)->(%p %p)\n", error, pContext, pCode);

    *pContext = error->context;
    *pCode = error->code;

    TRACE("returning context %u error code 0x%08lx\n", error->context, error->code);
    return S_OK;
}

static HRESULT WINAPI copy_error_GetFile(
    IBackgroundCopyError *iface,
    IBackgroundCopyFile **pVal)
{
    struct copy_error *error = impl_from_IBackgroundCopyError(iface);

    TRACE("(%p)->(%p)\n", error, pVal);

    if (error->file)
    {
        IBackgroundCopyFile2_AddRef(error->file);
        *pVal = (IBackgroundCopyFile *)error->file;
        return S_OK;
    }
    *pVal = NULL;
    return BG_E_FILE_NOT_AVAILABLE;
}

static HRESULT WINAPI copy_error_GetErrorDescription(
    IBackgroundCopyError *iface,
    DWORD LanguageId,
    LPWSTR *pErrorDescription)
{
    struct copy_error *error = impl_from_IBackgroundCopyError(iface);
    FIXME("(%p)->(%p)\n", error, pErrorDescription);
    return E_NOTIMPL;
}

static HRESULT WINAPI copy_error_GetErrorContextDescription(
    IBackgroundCopyError *iface,
    DWORD LanguageId,
    LPWSTR *pContextDescription)
{
    struct copy_error *error = impl_from_IBackgroundCopyError(iface);
    FIXME("(%p)->(%p)\n", error, pContextDescription);
    return E_NOTIMPL;
}

static HRESULT WINAPI copy_error_GetProtocol(
    IBackgroundCopyError *iface,
    LPWSTR *pProtocol)
{
    struct copy_error *error = impl_from_IBackgroundCopyError(iface);
    FIXME("(%p)->(%p)\n", error, pProtocol);
    return E_NOTIMPL;
}

static const IBackgroundCopyErrorVtbl copy_error_vtbl =
{
    copy_error_QueryInterface,
    copy_error_AddRef,
    copy_error_Release,
    copy_error_GetError,
    copy_error_GetFile,
    copy_error_GetErrorDescription,
    copy_error_GetErrorContextDescription,
    copy_error_GetProtocol
};

static HRESULT create_copy_error(
    BG_ERROR_CONTEXT context,
    HRESULT code,
    IBackgroundCopyFile2 *file,
    IBackgroundCopyError **obj)
{
    struct copy_error *error;

    TRACE("context %u code %08lx file %p\n", context, code, file);

    if (!(error = malloc(sizeof(*error) ))) return E_OUTOFMEMORY;
    error->IBackgroundCopyError_iface.lpVtbl = &copy_error_vtbl;
    error->refs    = 1;
    error->context = context;
    error->code    = code;
    error->file    = file;
    if (error->file) IBackgroundCopyFile2_AddRef(error->file);

    *obj = &error->IBackgroundCopyError_iface;
    TRACE("returning iface %p\n", *obj);
    return S_OK;
}

static inline BOOL is_job_done(const BackgroundCopyJobImpl *job)
{
    return job->state == BG_JOB_STATE_CANCELLED || job->state == BG_JOB_STATE_ACKNOWLEDGED;
}

static inline BackgroundCopyJobImpl *impl_from_IBackgroundCopyJob4(IBackgroundCopyJob4 *iface)
{
    return CONTAINING_RECORD(iface, BackgroundCopyJobImpl, IBackgroundCopyJob4_iface);
}

static HRESULT WINAPI BackgroundCopyJob_QueryInterface(IBackgroundCopyJob4 *iface, REFIID riid, void **obj)
{
    BackgroundCopyJobImpl *job = impl_from_IBackgroundCopyJob4(iface);

    TRACE("%p, %s, %p.\n", iface, debugstr_guid(riid), obj);

    if (IsEqualGUID(riid, &IID_IUnknown) ||
        IsEqualGUID(riid, &IID_IBackgroundCopyJob) ||
        IsEqualGUID(riid, &IID_IBackgroundCopyJob2) ||
        IsEqualGUID(riid, &IID_IBackgroundCopyJob3) ||
        IsEqualGUID(riid, &IID_IBackgroundCopyJob4))
    {
        *obj = &job->IBackgroundCopyJob4_iface;
    }
    else if (IsEqualGUID(riid, &IID_IBackgroundCopyJobHttpOptions))
    {
        *obj = &job->IBackgroundCopyJobHttpOptions_iface;
    }
    else
    {
        WARN("Unsupported interface %s.\n", debugstr_guid(riid));
        *obj = NULL;
        return E_NOINTERFACE;
    }

    IBackgroundCopyJob4_AddRef(iface);
    return S_OK;
}

static ULONG WINAPI BackgroundCopyJob_AddRef(IBackgroundCopyJob4 *iface)
{
    BackgroundCopyJobImpl *job = impl_from_IBackgroundCopyJob4(iface);
    ULONG refcount = InterlockedIncrement(&job->ref);
    TRACE("%p, refcount %ld.\n", iface, refcount);
    return refcount;
}

static ULONG WINAPI BackgroundCopyJob_Release(IBackgroundCopyJob4 *iface)
{
    BackgroundCopyJobImpl *job = impl_from_IBackgroundCopyJob4(iface);
    ULONG i, j, ref = InterlockedDecrement(&job->ref);

    TRACE("%p, refcount %ld.\n", iface, ref);

    if (!ref)
    {
        BackgroundCopyFileImpl *file, *next;

        LIST_FOR_EACH_ENTRY_SAFE(file, next, &job->files, BackgroundCopyFileImpl, entryFromJob)
            IBackgroundCopyFile2_Release(&file->IBackgroundCopyFile2_iface);
        job->cs.DebugInfo->Spare[0] = 0;
        DeleteCriticalSection(&job->cs);
        if (job->callback)
            IBackgroundCopyCallback2_Release(job->callback);
        free(job->displayName);
        free(job->description);
        free(job->http_options.headers);
        for (i = 0; i < BG_AUTH_TARGET_PROXY; i++)
        {
            for (j = 0; j < BG_AUTH_SCHEME_PASSPORT; j++)
            {
                BG_AUTH_CREDENTIALS *cred = &job->http_options.creds[i][j];
                free(cred->Credentials.Basic.UserName);
                free(cred->Credentials.Basic.Password);
            }
        }
        CloseHandle(job->cancel);
        CloseHandle(job->done);
        free(job);
    }

    return ref;
}

/*** IBackgroundCopyJob methods ***/

/* All files or none. */
static HRESULT WINAPI BackgroundCopyJob_AddFileSet(IBackgroundCopyJob4 *iface, ULONG cFileCount, BG_FILE_INFO *pFileSet)
{
    BackgroundCopyJobImpl *job = impl_from_IBackgroundCopyJob4(iface);
    BackgroundCopyFileImpl *file, *next;
    struct list files = LIST_INIT(files);
    HRESULT hr = S_OK;
    ULONG i;

    TRACE("%p, %lu, %p.\n", iface, cFileCount, pFileSet);

    if (is_job_done(job)) return BG_E_INVALID_STATE;
    for (i = 0; i < cFileCount; ++i)
        if (FAILED(hr = check_file_names(&pFileSet[i]))) return hr;

    for (i = 0; i < cFileCount; ++i)
    {
        if (FAILED(hr = BackgroundCopyFileConstructor(job, pFileSet[i].RemoteName, pFileSet[i].LocalName, &file))) break;
        list_add_tail(&files, &file->entryFromJob);
        if (FAILED(hr = prepare_target(file))) break;
    }

    if (SUCCEEDED(hr))
    {
        EnterCriticalSection(&job->cs);
        if (is_job_done(job)) hr = BG_E_INVALID_STATE;
        else if (cFileCount)
        {
            list_move_tail(&job->files, &files);
            job->jobProgress.BytesTotal = BG_SIZE_UNKNOWN;
            job->jobProgress.FilesTotal += cFileCount;
            /* a job that was ready goes on with the new files */
            if (transitionJobState(job, BG_JOB_STATE_TRANSFERRED, BG_JOB_STATE_QUEUED)) SetEvent(globalMgr.jobEvent);
            save_change(job);
        }
        LeaveCriticalSection(&job->cs);
    }

    LIST_FOR_EACH_ENTRY_SAFE(file, next, &files, BackgroundCopyFileImpl, entryFromJob)
    {
        list_remove(&file->entryFromJob);
        delete_temp_file(file);
        IBackgroundCopyFile2_Release(&file->IBackgroundCopyFile2_iface);
    }
    return hr;
}

static HRESULT WINAPI BackgroundCopyJob_AddFile(IBackgroundCopyJob4 *iface, LPCWSTR RemoteUrl, LPCWSTR LocalName)
{
    BG_FILE_INFO file;

    TRACE("%p, %s, %s.\n", iface, debugstr_w(RemoteUrl), debugstr_w(LocalName));

    file.RemoteName = (LPWSTR)RemoteUrl;
    file.LocalName = (LPWSTR)LocalName;
    return IBackgroundCopyJob4_AddFileSet(iface, 1, &file);
}

static HRESULT WINAPI BackgroundCopyJob_EnumFiles(IBackgroundCopyJob4 *iface, IEnumBackgroundCopyFiles **enum_files)
{
    BackgroundCopyJobImpl *job = impl_from_IBackgroundCopyJob4(iface);
    TRACE("%p, %p.\n", iface, enum_files);
    return EnumBackgroundCopyFilesConstructor(job, enum_files);
}

static HRESULT WINAPI BackgroundCopyJob_Resume(IBackgroundCopyJob4 *iface)
{
    BackgroundCopyJobImpl *job = impl_from_IBackgroundCopyJob4(iface);
    BOOL changed = FALSE;
    HRESULT hr = S_OK;

    TRACE("%p.\n", iface);

    EnterCriticalSection(&globalMgr.cs);
    if (is_job_done(job))
    {
        hr = BG_E_INVALID_STATE;
    }
    else if (!job->jobProgress.FilesTotal)
    {
        hr = BG_E_EMPTY;
    }
    else if (job->state == BG_JOB_STATE_SUSPENDED || job->state == BG_JOB_STATE_ERROR ||
             job->state == BG_JOB_STATE_TRANSIENT_ERROR)
    {
        /* the last error can be asked for until there is something better to tell */
        job->state = BG_JOB_STATE_QUEUED;
        job->progress_time = GetTickCount64();
        job->attempts = 0;
        SetEvent(globalMgr.jobEvent);
        changed = TRUE;
    }
    LeaveCriticalSection(&globalMgr.cs);

    if (changed) save_change(job);
    return hr;
}

/* Takes the job away from the worker, with the lock of the job, which is free while this waits. Afterwards the worker does not
 * begin a file as long as the lock is held. */
static void stop_transfer(BackgroundCopyJobImpl *job)
{
    while (job->active)
    {
        if (transitionJobState(job, BG_JOB_STATE_CONNECTING, BG_JOB_STATE_SUSPENDED) ||
            transitionJobState(job, BG_JOB_STATE_TRANSFERRING, BG_JOB_STATE_SUSPENDED)) SetEvent(job->cancel);
        LeaveCriticalSection(&job->cs);
        WaitForSingleObject(job->done, INFINITE);
        EnterCriticalSection(&job->cs);
    }
}

/* Also a job that has all its files: Resume makes it ready again. */
static HRESULT WINAPI BackgroundCopyJob_Suspend(IBackgroundCopyJob4 *iface)
{
    BackgroundCopyJobImpl *job = impl_from_IBackgroundCopyJob4(iface);
    BackgroundCopyFileImpl *file;
    HRESULT hr = S_OK;

    TRACE("%p.\n", iface);

    EnterCriticalSection(&job->cs);
    stop_transfer(job);

    EnterCriticalSection(&globalMgr.cs);
    if (is_job_done(job)) hr = BG_E_INVALID_STATE;
    else
    {
        job->state = BG_JOB_STATE_SUSPENDED;
        clear_error(job);
    }
    LeaveCriticalSection(&globalMgr.cs);

    if (hr == S_OK)
    {
        LIST_FOR_EACH_ENTRY(file, &job->files, BackgroundCopyFileImpl, entryFromJob)
            if (file->safe_pos != file->fileProgress.BytesTransferred && SUCCEEDED(flush_temp_file(file)))
                file->safe_pos = file->fileProgress.BytesTransferred;
        save_change(job);
    }

    LeaveCriticalSection(&job->cs);
    return hr;
}

/* With the lock. The store knows the end of the job before anything is deleted, so that a crash in between does not leave files that
 * nobody deletes. */
static HRESULT cancel_job(BackgroundCopyJobImpl *job)
{
    BackgroundCopyFileImpl *file;
    HRESULT hr = S_OK;

    set_job_state(job, BG_JOB_STATE_CANCELLED);
    save_job(job);
    /* Only what the job made. A file with the local name is the user's: the job writes there in Complete. */
    LIST_FOR_EACH_ENTRY(file, &job->files, BackgroundCopyFileImpl, entryFromJob)
        if (FAILED(delete_temp_file(file))) hr = BG_S_UNABLE_TO_DELETE_FILES;
    remove_job(job);
    SetEvent(globalMgr.jobEvent);
    return hr;
}

/* With the lock. The store knows the beginning, so that a crash between two files does not leave the user with the half of them:
 * restore_job() goes on. */
static HRESULT complete_job(BackgroundCopyJobImpl *job)
{
    BackgroundCopyFileImpl *file;
    HRESULT hr = S_OK, res;

    job->completing = TRUE;
    save_job(job);
    LIST_FOR_EACH_ENTRY(file, &job->files, BackgroundCopyFileImpl, entryFromJob)
    {
        if (file->renamed) continue;
        if (!file->transferred) hr = BG_S_PARTIAL_COMPLETE;
        else if (SUCCEEDED(res = rename_temp_file(file))) file->renamed = file->fileProgress.Completed = TRUE;
        else
        {
            job->completing = FALSE;
            save_job(job);
            return res;
        }
    }
    LIST_FOR_EACH_ENTRY(file, &job->files, BackgroundCopyFileImpl, entryFromJob)
        if (!file->renamed) delete_temp_file(file);
    set_job_state(job, BG_JOB_STATE_ACKNOWLEDGED);
    remove_job(job);
    SetEvent(globalMgr.jobEvent);
    return hr;
}

static HRESULT WINAPI BackgroundCopyJob_Cancel(IBackgroundCopyJob4 *iface)
{
    BackgroundCopyJobImpl *job = impl_from_IBackgroundCopyJob4(iface);
    HRESULT hr;

    TRACE("%p.\n", iface);

    EnterCriticalSection(&job->cs);
    stop_transfer(job);
    /* now, and not before: another Complete or Cancel may have finished the job while this one waited */
    hr = is_job_done(job) ? BG_E_INVALID_STATE : cancel_job(job);
    LeaveCriticalSection(&job->cs);
    return hr;
}

/* When a file cannot be renamed, the job stays as it is, and Complete can be called again: it goes on with the files that are left. */
static HRESULT WINAPI BackgroundCopyJob_Complete(IBackgroundCopyJob4 *iface)
{
    BackgroundCopyJobImpl *job = impl_from_IBackgroundCopyJob4(iface);
    HRESULT hr;

    TRACE("%p.\n", iface);

    EnterCriticalSection(&job->cs);
    stop_transfer(job);
    hr = is_job_done(job) ? BG_E_INVALID_STATE : complete_job(job);
    LeaveCriticalSection(&job->cs);
    return hr;
}

/* A job of the store, before anybody can call the service. */
void restore_job(BackgroundCopyJobImpl *job)
{
    BackgroundCopyFileImpl *file;

    EnterCriticalSection(&job->cs);
    job->progress_time = GetTickCount64();

    if (is_job_done(job))
    {
        cancel_job(job);
        LeaveCriticalSection(&job->cs);
        return;
    }
    if (job->completing && SUCCEEDED(complete_job(job)))
    {
        TRACE("%p is completed\n", job);
        LeaveCriticalSection(&job->cs);
        return;
    }

    LIST_FOR_EACH_ENTRY(file, &job->files, BackgroundCopyFileImpl, entryFromJob)
    {
        if (!file->renamed && check_temp_file(file) == S_FALSE)
        {
            file->fileProgress.BytesTransferred = file->safe_pos = 0;
            file->transferred = FALSE;
        }
        job->jobProgress.BytesTransferred += file->fileProgress.BytesTransferred;
        if (file->transferred) job->jobProgress.FilesTransferred++;
    }
    if (job->jobProgress.FilesTotal) update_total_size(job);

    if (job->state == BG_JOB_STATE_CONNECTING || job->state == BG_JOB_STATE_TRANSFERRING ||
        job->state == BG_JOB_STATE_TRANSIENT_ERROR ||
        (job->state == BG_JOB_STATE_TRANSFERRED && job->jobProgress.FilesTransferred != job->jobProgress.FilesTotal))
        job->state = BG_JOB_STATE_QUEUED;
    LeaveCriticalSection(&job->cs);
}

static HRESULT WINAPI BackgroundCopyJob_GetId(IBackgroundCopyJob4 *iface, GUID *id)
{
    BackgroundCopyJobImpl *job = impl_from_IBackgroundCopyJob4(iface);

    TRACE("%p, %p.\n", iface, id);

    *id = job->jobId;

    return S_OK;
}

static HRESULT WINAPI BackgroundCopyJob_GetType(IBackgroundCopyJob4 *iface, BG_JOB_TYPE *job_type)
{
    BackgroundCopyJobImpl *job = impl_from_IBackgroundCopyJob4(iface);

    TRACE("%p, %p.\n", iface, job_type);

    if (!job_type)
        return E_INVALIDARG;

    *job_type = job->type;
    return S_OK;
}

static HRESULT WINAPI BackgroundCopyJob_GetProgress(IBackgroundCopyJob4 *iface, BG_JOB_PROGRESS *progress)
{
    BackgroundCopyJobImpl *job = impl_from_IBackgroundCopyJob4(iface);

    TRACE("%p, %p.\n", iface, progress);

    if (!progress)
        return E_INVALIDARG;

    EnterCriticalSection(&job->cs);
    *progress = job->jobProgress;
    LeaveCriticalSection(&job->cs);

    return S_OK;
}

static HRESULT WINAPI BackgroundCopyJob_GetTimes(IBackgroundCopyJob4 *iface, BG_JOB_TIMES *pVal)
{
    BackgroundCopyJobImpl *job = impl_from_IBackgroundCopyJob4(iface);

    TRACE("%p, %p.\n", iface, pVal);

    if (!pVal) return E_INVALIDARG;
    EnterCriticalSection(&globalMgr.cs);
    *pVal = job->times;
    LeaveCriticalSection(&globalMgr.cs);
    return S_OK;
}

static HRESULT WINAPI BackgroundCopyJob_GetState(IBackgroundCopyJob4 *iface, BG_JOB_STATE *state)
{
    BackgroundCopyJobImpl *job = impl_from_IBackgroundCopyJob4(iface);

    TRACE("%p, %p.\n", iface, state);

    if (!state)
        return E_INVALIDARG;

    /* Don't think we need a critical section for this */
    *state = job->state;
    return S_OK;
}

static HRESULT WINAPI BackgroundCopyJob_GetError(IBackgroundCopyJob4 *iface, IBackgroundCopyError **ppError)
{
    BackgroundCopyJobImpl *job = impl_from_IBackgroundCopyJob4(iface);
    HRESULT hr;

    TRACE("%p, %p.\n", iface, ppError);

    EnterCriticalSection(&globalMgr.cs);
    if (!job->error.context) hr = BG_E_ERROR_INFORMATION_UNAVAILABLE;
    else hr = create_copy_error(job->error.context, job->error.code, job->error.file, ppError);
    LeaveCriticalSection(&globalMgr.cs);
    return hr;
}

static HRESULT WINAPI BackgroundCopyJob_GetOwner(IBackgroundCopyJob4 *iface, LPWSTR *owner)
{
    FIXME("%p, %p: stub\n", iface, owner);
    return E_NOTIMPL;
}

static HRESULT WINAPI BackgroundCopyJob_SetDisplayName(IBackgroundCopyJob4 *iface, LPCWSTR name)
{
    FIXME("%p, %s: stub\n", iface, debugstr_w(name));
    return E_NOTIMPL;
}

static HRESULT WINAPI BackgroundCopyJob_GetDisplayName(IBackgroundCopyJob4 *iface, LPWSTR *name)
{
    BackgroundCopyJobImpl *job = impl_from_IBackgroundCopyJob4(iface);

    TRACE("%p, %p.\n", iface, name);

    return return_strval(job->displayName, name);
}

static HRESULT WINAPI BackgroundCopyJob_SetDescription(IBackgroundCopyJob4 *iface, LPCWSTR desc)
{
    BackgroundCopyJobImpl *job = impl_from_IBackgroundCopyJob4(iface);
    HRESULT hr = S_OK;
    int len;

    TRACE("%p, %s.\n", iface, debugstr_w(desc));

    if (!desc)
        return E_INVALIDARG;

    len = lstrlenW(desc);
    if (len > MAX_DESCRIPTION_LEN) return BG_E_STRING_TOO_LONG;

    EnterCriticalSection(&job->cs);

    if (is_job_done(job))
    {
        hr = BG_E_INVALID_STATE;
    }
    else
    {
        free(job->description);
        if (!(job->description = wcsdup(desc)))
            hr = E_OUTOFMEMORY;
        save_change(job);
    }

    LeaveCriticalSection(&job->cs);

    return hr;
}

static HRESULT WINAPI BackgroundCopyJob_GetDescription(IBackgroundCopyJob4 *iface, LPWSTR *desc)
{
    BackgroundCopyJobImpl *job = impl_from_IBackgroundCopyJob4(iface);

    TRACE("%p, %p.\n", iface, desc);

    return return_strval(job->description, desc);
}

static HRESULT WINAPI BackgroundCopyJob_SetPriority(IBackgroundCopyJob4 *iface, BG_JOB_PRIORITY priority)
{
    FIXME("%p, %d: stub\n", iface, priority);
    return S_OK;
}

static HRESULT WINAPI BackgroundCopyJob_GetPriority(IBackgroundCopyJob4 *iface, BG_JOB_PRIORITY *priority)
{
    FIXME("%p, %p: stub\n", iface, priority);
    return E_NOTIMPL;
}

static HRESULT WINAPI BackgroundCopyJob_SetNotifyFlags(IBackgroundCopyJob4 *iface, ULONG flags)
{
    BackgroundCopyJobImpl *job = impl_from_IBackgroundCopyJob4(iface);

    TRACE("%p, %#lx.\n", iface, flags);

    if (is_job_done(job)) return BG_E_INVALID_STATE;
    if (flags & ~VALID_NOTIFY_FLAGS) return E_NOTIMPL;
    job->notify_flags = flags;
    save_change(job);
    return S_OK;
}

static HRESULT WINAPI BackgroundCopyJob_GetNotifyFlags(IBackgroundCopyJob4 *iface, ULONG *flags)
{
    BackgroundCopyJobImpl *job = impl_from_IBackgroundCopyJob4(iface);

    TRACE("%p, %p.\n", iface, flags);

    if (!flags) return E_INVALIDARG;

    *flags = job->notify_flags;

    return S_OK;
}

static HRESULT WINAPI BackgroundCopyJob_SetNotifyInterface(IBackgroundCopyJob4 *iface, IUnknown *callback)
{
    BackgroundCopyJobImpl *job = impl_from_IBackgroundCopyJob4(iface);
    IBackgroundCopyCallback2 *new = NULL, *old;
    BOOL callback2 = FALSE;
    HRESULT hr = S_OK;

    TRACE("%p, %p.\n", iface, callback);

    if (is_job_done(job)) return BG_E_INVALID_STATE;

    if (callback)
    {
        hr = IUnknown_QueryInterface(callback, &IID_IBackgroundCopyCallback2, (void **)&new);
        if (FAILED(hr))
            hr = IUnknown_QueryInterface(callback, &IID_IBackgroundCopyCallback, (void**)&new);
        else
            callback2 = TRUE;
        if (FAILED(hr)) new = NULL;
    }

    EnterCriticalSection(&job->cs);
    old = job->callback;
    job->callback = new;
    job->callback2 = callback2;
    LeaveCriticalSection(&job->cs);

    /* a call to the client, like the queries above: not with the lock */
    if (old) IBackgroundCopyCallback2_Release(old);

    return hr;
}

static HRESULT WINAPI BackgroundCopyJob_GetNotifyInterface(IBackgroundCopyJob4 *iface, IUnknown **callback)
{
    BackgroundCopyJobImpl *job = impl_from_IBackgroundCopyJob4(iface);

    TRACE("%p, %p.\n", iface, callback);

    if (!callback) return E_INVALIDARG;

    EnterCriticalSection(&job->cs);
    *callback = (IUnknown *)job->callback;
    if (*callback)
        IUnknown_AddRef(*callback);
    LeaveCriticalSection(&job->cs);

    return S_OK;
}

static HRESULT WINAPI BackgroundCopyJob_SetMinimumRetryDelay(IBackgroundCopyJob4 *iface, ULONG delay)
{
    BackgroundCopyJobImpl *job = impl_from_IBackgroundCopyJob4(iface);
    HRESULT hr = S_OK;

    TRACE("%p, %lu.\n", iface, delay);

    EnterCriticalSection(&globalMgr.cs);
    if (is_job_done(job)) hr = BG_E_INVALID_STATE;
    else
    {
        /* also for the delay that runs now */
        job->retry_delay = max(delay, MIN_RETRY_DELAY);
        SetEvent(globalMgr.jobEvent);
    }
    LeaveCriticalSection(&globalMgr.cs);
    if (hr == S_OK) save_change(job);
    return hr;
}

static HRESULT WINAPI BackgroundCopyJob_GetMinimumRetryDelay(IBackgroundCopyJob4 *iface, ULONG *delay)
{
    BackgroundCopyJobImpl *job = impl_from_IBackgroundCopyJob4(iface);

    TRACE("%p, %p.\n", iface, delay);

    if (!delay) return E_INVALIDARG;
    *delay = job->retry_delay;
    return S_OK;
}

static HRESULT WINAPI BackgroundCopyJob_SetNoProgressTimeout(IBackgroundCopyJob4 *iface, ULONG timeout)
{
    BackgroundCopyJobImpl *job = impl_from_IBackgroundCopyJob4(iface);
    HRESULT hr = S_OK;

    TRACE("%p, %lu.\n", iface, timeout);

    EnterCriticalSection(&globalMgr.cs);
    if (is_job_done(job)) hr = BG_E_INVALID_STATE;
    else
    {
        job->no_progress_timeout = timeout;
        SetEvent(globalMgr.jobEvent);
    }
    LeaveCriticalSection(&globalMgr.cs);
    if (hr == S_OK) save_change(job);
    return hr;
}

static HRESULT WINAPI BackgroundCopyJob_GetNoProgressTimeout(IBackgroundCopyJob4 *iface, ULONG *timeout)
{
    BackgroundCopyJobImpl *job = impl_from_IBackgroundCopyJob4(iface);

    TRACE("%p, %p.\n", iface, timeout);

    if (!timeout) return E_INVALIDARG;
    *timeout = job->no_progress_timeout;
    return S_OK;
}

static HRESULT WINAPI BackgroundCopyJob_GetErrorCount(IBackgroundCopyJob4 *iface, ULONG *count)
{
    BackgroundCopyJobImpl *job = impl_from_IBackgroundCopyJob4(iface);

    TRACE("%p, %p.\n", iface, count);

    if (!count) return E_INVALIDARG;
    *count = job->error_count;
    return S_OK;
}

static HRESULT WINAPI BackgroundCopyJob_SetProxySettings(IBackgroundCopyJob4 *iface, BG_JOB_PROXY_USAGE proxy_usage,
        const WCHAR *proxy_list, const WCHAR *proxy_bypass_list)
{
    FIXME("%p, %d, %s, %s: stub\n", iface, proxy_usage, debugstr_w(proxy_list), debugstr_w(proxy_bypass_list));
    return E_NOTIMPL;
}

static HRESULT WINAPI BackgroundCopyJob_GetProxySettings(IBackgroundCopyJob4 *iface, BG_JOB_PROXY_USAGE *proxy_usage,
        LPWSTR *proxy_list, LPWSTR *proxy_bypass_list)
{
    FIXME("%p, %p, %p, %p: stub\n", iface, proxy_usage, proxy_list, proxy_bypass_list);
    return E_NOTIMPL;
}

static HRESULT WINAPI BackgroundCopyJob_TakeOwnership(IBackgroundCopyJob4 *iface)
{
    FIXME("%p: stub\n", iface);
    return E_NOTIMPL;
}

static HRESULT WINAPI BackgroundCopyJob_SetNotifyCmdLine(IBackgroundCopyJob4 *iface, LPCWSTR prog, LPCWSTR params)
{
    FIXME("%p, %s, %s: stub\n", iface, debugstr_w(prog), debugstr_w(params));
    return E_NOTIMPL;
}

static HRESULT WINAPI BackgroundCopyJob_GetNotifyCmdLine(IBackgroundCopyJob4 *iface, LPWSTR *prog, LPWSTR *params)
{
    FIXME("%p, %p, %p: stub\n", iface, prog, params);
    return E_NOTIMPL;
}

static HRESULT WINAPI BackgroundCopyJob_GetReplyProgress(IBackgroundCopyJob4 *iface, BG_JOB_REPLY_PROGRESS *progress)
{
    FIXME("%p, %p: stub\n", iface, progress);
    return E_NOTIMPL;
}

static HRESULT WINAPI BackgroundCopyJob_GetReplyData(IBackgroundCopyJob4 *iface, byte **buffer, UINT64 *length)
{
    FIXME("%p, %p, %p: stub\n", iface, buffer, length);
    return E_NOTIMPL;
}

static HRESULT WINAPI BackgroundCopyJob_SetReplyFileName(IBackgroundCopyJob4 *iface, LPCWSTR filename)
{
    FIXME("%p, %s: stub\n", iface, debugstr_w(filename));
    return E_NOTIMPL;
}

static HRESULT WINAPI BackgroundCopyJob_GetReplyFileName(IBackgroundCopyJob4 *iface, LPWSTR *filename)
{
    FIXME("%p, %p: stub\n", iface, filename);
    return E_NOTIMPL;
}

static int index_from_target(BG_AUTH_TARGET target)
{
    if (!target || target > BG_AUTH_TARGET_PROXY) return -1;
    return target - 1;
}

static int index_from_scheme(BG_AUTH_SCHEME scheme)
{
    if (!scheme || scheme > BG_AUTH_SCHEME_PASSPORT) return -1;
    return scheme - 1;
}

static HRESULT WINAPI BackgroundCopyJob_SetCredentials(IBackgroundCopyJob4 *iface, BG_AUTH_CREDENTIALS *cred)
{
    BackgroundCopyJobImpl *job = impl_from_IBackgroundCopyJob4(iface);
    BG_AUTH_CREDENTIALS *new_cred;
    int idx_target, idx_scheme;

    TRACE("%p, %p.\n", iface, cred);

    if ((idx_target = index_from_target(cred->Target)) < 0) return BG_E_INVALID_AUTH_TARGET;
    if ((idx_scheme = index_from_scheme(cred->Scheme)) < 0) return BG_E_INVALID_AUTH_SCHEME;
    new_cred = &job->http_options.creds[idx_target][idx_scheme];

    EnterCriticalSection(&job->cs);

    new_cred->Target = cred->Target;
    new_cred->Scheme = cred->Scheme;

    if (cred->Credentials.Basic.UserName)
    {
        free(new_cred->Credentials.Basic.UserName);
        new_cred->Credentials.Basic.UserName = wcsdup(cred->Credentials.Basic.UserName);
    }
    if (cred->Credentials.Basic.Password)
    {
        free(new_cred->Credentials.Basic.Password);
        new_cred->Credentials.Basic.Password = wcsdup(cred->Credentials.Basic.Password);
    }

    save_change(job);
    LeaveCriticalSection(&job->cs);
    return S_OK;
}

static HRESULT WINAPI BackgroundCopyJob_RemoveCredentials(
    IBackgroundCopyJob4 *iface,
    BG_AUTH_TARGET target,
    BG_AUTH_SCHEME scheme)
{
    BackgroundCopyJobImpl *job = impl_from_IBackgroundCopyJob4(iface);
    BG_AUTH_CREDENTIALS *new_cred;
    int idx_target, idx_scheme;

    TRACE("%p, %u, %u.\n", iface, target, scheme);

    if ((idx_target = index_from_target(target)) < 0) return BG_E_INVALID_AUTH_TARGET;
    if ((idx_scheme = index_from_scheme(scheme)) < 0) return BG_E_INVALID_AUTH_SCHEME;
    new_cred = &job->http_options.creds[idx_target][idx_scheme];

    EnterCriticalSection(&job->cs);

    new_cred->Target = 0;
    new_cred->Scheme = 0;
    free(new_cred->Credentials.Basic.UserName);
    new_cred->Credentials.Basic.UserName = NULL;
    free(new_cred->Credentials.Basic.Password);
    new_cred->Credentials.Basic.Password = NULL;

    save_change(job);
    LeaveCriticalSection(&job->cs);
    return S_OK;
}

static HRESULT WINAPI BackgroundCopyJob_ReplaceRemotePrefix(
    IBackgroundCopyJob4 *iface,
    LPCWSTR OldPrefix,
    LPCWSTR NewPrefix)
{
    FIXME("%p, %s, %s: stub\n", iface, debugstr_w(OldPrefix), debugstr_w(NewPrefix));
    return S_OK;
}

static HRESULT WINAPI BackgroundCopyJob_AddFileWithRanges(
    IBackgroundCopyJob4 *iface,
    LPCWSTR RemoteUrl,
    LPCWSTR LocalName,
    DWORD RangeCount,
    BG_FILE_RANGE Ranges[])
{
    FIXME("%p, %s, %s, %lu, %p: stub\n", iface, debugstr_w(RemoteUrl), debugstr_w(LocalName), RangeCount, Ranges);
    return S_OK;
}

static HRESULT WINAPI BackgroundCopyJob_SetFileACLFlags(IBackgroundCopyJob4 *iface, DWORD flags)
{
    FIXME("%p, %#lx: stub\n", iface, flags);
    return S_OK;
}

static HRESULT WINAPI BackgroundCopyJob_GetFileACLFlags(IBackgroundCopyJob4 *iface, DWORD *flags)
{
    FIXME("%p, %p: stub\n", iface, flags);
    return S_OK;
}

static HRESULT WINAPI BackgroundCopyJob_SetPeerCachingFlags(IBackgroundCopyJob4 *iface, DWORD flags)
{
    FIXME("%p, %#lx.\n", iface, flags);
    return S_OK;
}

static HRESULT WINAPI BackgroundCopyJob_GetPeerCachingFlags(IBackgroundCopyJob4 *iface, DWORD *flags)
{
    FIXME("%p, %p.\n", iface, flags);
    return E_NOTIMPL;
}

static HRESULT WINAPI BackgroundCopyJob_GetOwnerIntegrityLevel(IBackgroundCopyJob4 *iface, ULONG *level)
{
    FIXME("%p, %p.\n", iface, level);
    return E_NOTIMPL;
}

static HRESULT WINAPI BackgroundCopyJob_GetOwnerElevationState(IBackgroundCopyJob4 *iface, BOOL *elevated)
{
    FIXME("%p, %p.\n", iface, elevated);
    return E_NOTIMPL;
}

static HRESULT WINAPI BackgroundCopyJob_SetMaximumDownloadTime(IBackgroundCopyJob4 *iface, ULONG timeout)
{
    FIXME("%p, %lu.\n", iface, timeout);
    return S_OK;
}

static HRESULT WINAPI BackgroundCopyJob_GetMaximumDownloadTime(IBackgroundCopyJob4 *iface, ULONG *timeout)
{
    FIXME("%p, %p.\n", iface, timeout);
    return E_NOTIMPL;
}

static const IBackgroundCopyJob4Vtbl BackgroundCopyJobVtbl =
{
    BackgroundCopyJob_QueryInterface,
    BackgroundCopyJob_AddRef,
    BackgroundCopyJob_Release,
    BackgroundCopyJob_AddFileSet,
    BackgroundCopyJob_AddFile,
    BackgroundCopyJob_EnumFiles,
    BackgroundCopyJob_Suspend,
    BackgroundCopyJob_Resume,
    BackgroundCopyJob_Cancel,
    BackgroundCopyJob_Complete,
    BackgroundCopyJob_GetId,
    BackgroundCopyJob_GetType,
    BackgroundCopyJob_GetProgress,
    BackgroundCopyJob_GetTimes,
    BackgroundCopyJob_GetState,
    BackgroundCopyJob_GetError,
    BackgroundCopyJob_GetOwner,
    BackgroundCopyJob_SetDisplayName,
    BackgroundCopyJob_GetDisplayName,
    BackgroundCopyJob_SetDescription,
    BackgroundCopyJob_GetDescription,
    BackgroundCopyJob_SetPriority,
    BackgroundCopyJob_GetPriority,
    BackgroundCopyJob_SetNotifyFlags,
    BackgroundCopyJob_GetNotifyFlags,
    BackgroundCopyJob_SetNotifyInterface,
    BackgroundCopyJob_GetNotifyInterface,
    BackgroundCopyJob_SetMinimumRetryDelay,
    BackgroundCopyJob_GetMinimumRetryDelay,
    BackgroundCopyJob_SetNoProgressTimeout,
    BackgroundCopyJob_GetNoProgressTimeout,
    BackgroundCopyJob_GetErrorCount,
    BackgroundCopyJob_SetProxySettings,
    BackgroundCopyJob_GetProxySettings,
    BackgroundCopyJob_TakeOwnership,
    BackgroundCopyJob_SetNotifyCmdLine,
    BackgroundCopyJob_GetNotifyCmdLine,
    BackgroundCopyJob_GetReplyProgress,
    BackgroundCopyJob_GetReplyData,
    BackgroundCopyJob_SetReplyFileName,
    BackgroundCopyJob_GetReplyFileName,
    BackgroundCopyJob_SetCredentials,
    BackgroundCopyJob_RemoveCredentials,
    BackgroundCopyJob_ReplaceRemotePrefix,
    BackgroundCopyJob_AddFileWithRanges,
    BackgroundCopyJob_SetFileACLFlags,
    BackgroundCopyJob_GetFileACLFlags,
    BackgroundCopyJob_SetPeerCachingFlags,
    BackgroundCopyJob_GetPeerCachingFlags,
    BackgroundCopyJob_GetOwnerIntegrityLevel,
    BackgroundCopyJob_GetOwnerElevationState,
    BackgroundCopyJob_SetMaximumDownloadTime,
    BackgroundCopyJob_GetMaximumDownloadTime,
};

static inline BackgroundCopyJobImpl *impl_from_IBackgroundCopyJobHttpOptions(
    IBackgroundCopyJobHttpOptions *iface)
{
    return CONTAINING_RECORD(iface, BackgroundCopyJobImpl, IBackgroundCopyJobHttpOptions_iface);
}

static HRESULT WINAPI http_options_QueryInterface(
    IBackgroundCopyJobHttpOptions *iface,
    REFIID riid,
    void **ppvObject)
{
    BackgroundCopyJobImpl *job = impl_from_IBackgroundCopyJobHttpOptions(iface);
    return IBackgroundCopyJob4_QueryInterface(&job->IBackgroundCopyJob4_iface, riid, ppvObject);
}

static ULONG WINAPI http_options_AddRef(
    IBackgroundCopyJobHttpOptions *iface)
{
    BackgroundCopyJobImpl *job = impl_from_IBackgroundCopyJobHttpOptions(iface);
    return IBackgroundCopyJob4_AddRef(&job->IBackgroundCopyJob4_iface);
}

static ULONG WINAPI http_options_Release(
    IBackgroundCopyJobHttpOptions *iface)
{
    BackgroundCopyJobImpl *job = impl_from_IBackgroundCopyJobHttpOptions(iface);
    return IBackgroundCopyJob4_Release(&job->IBackgroundCopyJob4_iface);
}

static HRESULT WINAPI http_options_SetClientCertificateByID(
    IBackgroundCopyJobHttpOptions *iface,
    BG_CERT_STORE_LOCATION StoreLocation,
    LPCWSTR StoreName,
    BYTE *pCertHashBlob)
{
    FIXME("\n");
    return E_NOTIMPL;
}

static HRESULT WINAPI http_options_SetClientCertificateByName(
    IBackgroundCopyJobHttpOptions *iface,
    BG_CERT_STORE_LOCATION StoreLocation,
    LPCWSTR StoreName,
    LPCWSTR SubjectName)
{
    FIXME("\n");
    return E_NOTIMPL;
}

static HRESULT WINAPI http_options_RemoveClientCertificate(
    IBackgroundCopyJobHttpOptions *iface)
{
    FIXME("\n");
    return E_NOTIMPL;
}

static HRESULT WINAPI http_options_GetClientCertificate(
    IBackgroundCopyJobHttpOptions *iface,
    BG_CERT_STORE_LOCATION *pStoreLocation,
    LPWSTR *pStoreName,
    BYTE **ppCertHashBlob,
    LPWSTR *pSubjectName)
{
    FIXME("\n");
    return E_NOTIMPL;
}

static HRESULT WINAPI http_options_SetCustomHeaders(
    IBackgroundCopyJobHttpOptions *iface,
    LPCWSTR RequestHeaders)
{
    BackgroundCopyJobImpl *job = impl_from_IBackgroundCopyJobHttpOptions(iface);

    TRACE("(%p)->(%s)\n", iface, debugstr_w(RequestHeaders));

    EnterCriticalSection(&job->cs);

    if (RequestHeaders)
    {
        WCHAR *headers = wcsdup(RequestHeaders);
        if (!headers)
        {
            LeaveCriticalSection(&job->cs);
            return E_OUTOFMEMORY;
        }
        free(job->http_options.headers);
        job->http_options.headers = headers;
    }
    else
    {
        free(job->http_options.headers);
        job->http_options.headers = NULL;
    }

    save_change(job);
    LeaveCriticalSection(&job->cs);
    return S_OK;
}

static HRESULT WINAPI http_options_GetCustomHeaders(
    IBackgroundCopyJobHttpOptions *iface,
    LPWSTR *pRequestHeaders)
{
    BackgroundCopyJobImpl *job = impl_from_IBackgroundCopyJobHttpOptions(iface);

    TRACE("(%p)->(%p)\n", iface, pRequestHeaders);

    EnterCriticalSection(&job->cs);

    if (job->http_options.headers)
    {
        WCHAR *headers = co_strdupW(job->http_options.headers);
        if (!headers)
        {
            LeaveCriticalSection(&job->cs);
            return E_OUTOFMEMORY;
        }
        *pRequestHeaders = headers;
        LeaveCriticalSection(&job->cs);
        return S_OK;
    }

    *pRequestHeaders = NULL;
    LeaveCriticalSection(&job->cs);
    return S_FALSE;
}

static HRESULT WINAPI http_options_SetSecurityFlags(
    IBackgroundCopyJobHttpOptions *iface,
    ULONG Flags)
{
    static const ULONG ssl_flags = BG_SSL_ENABLE_CRL_CHECK | BG_SSL_IGNORE_CERT_CN_INVALID | BG_SSL_IGNORE_CERT_DATE_INVALID |
                                   BG_SSL_IGNORE_UNKNOWN_CA | BG_SSL_IGNORE_CERT_WRONG_USAGE;
    BackgroundCopyJobImpl *job = impl_from_IBackgroundCopyJobHttpOptions(iface);
    HRESULT hr = S_OK;

    TRACE("(%p)->(0x%08lx)\n", iface, Flags);

    /* there are three policies, of which only one can be meant */
    if ((Flags & ~(ssl_flags | BG_HTTP_REDIRECT_POLICY_ALLOW_REPORT | BG_HTTP_REDIRECT_POLICY_DISALLOW |
                   BG_HTTP_REDIRECT_POLICY_ALLOW_HTTPS_TO_HTTP)) ||
        (Flags & BG_HTTP_REDIRECT_POLICY_MASK) == (BG_HTTP_REDIRECT_POLICY_ALLOW_REPORT | BG_HTTP_REDIRECT_POLICY_DISALLOW))
        return E_NOTIMPL;

    EnterCriticalSection(&job->cs);
    if (is_job_done(job)) hr = BG_E_INVALID_STATE;
    else
    {
        job->http_options.flags = Flags;
        save_change(job);
    }
    LeaveCriticalSection(&job->cs);
    return hr;
}

static HRESULT WINAPI http_options_GetSecurityFlags(
    IBackgroundCopyJobHttpOptions *iface,
    ULONG *pFlags)
{
    BackgroundCopyJobImpl *job = impl_from_IBackgroundCopyJobHttpOptions(iface);

    TRACE("(%p)->(%p)\n", iface, pFlags);

    *pFlags = job->http_options.flags;
    return S_OK;
}

static const IBackgroundCopyJobHttpOptionsVtbl http_options_vtbl =
{
    http_options_QueryInterface,
    http_options_AddRef,
    http_options_Release,
    http_options_SetClientCertificateByID,
    http_options_SetClientCertificateByName,
    http_options_RemoveClientCertificate,
    http_options_GetClientCertificate,
    http_options_SetCustomHeaders,
    http_options_GetCustomHeaders,
    http_options_SetSecurityFlags,
    http_options_GetSecurityFlags
};

HRESULT create_empty_job(const GUID *id, BackgroundCopyJobImpl **ret)
{
    BackgroundCopyJobImpl *job;

    if (!(job = calloc(1, sizeof(*job)))) return E_OUTOFMEMORY;

    job->IBackgroundCopyJob4_iface.lpVtbl = &BackgroundCopyJobVtbl;
    job->IBackgroundCopyJobHttpOptions_iface.lpVtbl = &http_options_vtbl;
    InitializeCriticalSectionEx(&job->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO);
    job->cs.DebugInfo->Spare[0] = (DWORD_PTR)(__FILE__ ": BackgroundCopyJobImpl.cs");

    job->ref = 1;
    job->jobId = *id;
    list_init(&job->files);
    job->state = BG_JOB_STATE_SUSPENDED;
    job->notify_flags = BG_NOTIFY_JOB_ERROR | BG_NOTIFY_JOB_TRANSFERRED;
    job->retry_delay = DEFAULT_RETRY_DELAY;
    job->no_progress_timeout = DEFAULT_NO_PROGRESS_TIMEOUT;
    job->cancel = CreateEventW(NULL, FALSE, FALSE, NULL);
    job->done   = CreateEventW(NULL, TRUE, TRUE, NULL);

    *ret = job;
    return S_OK;
}

HRESULT BackgroundCopyJobConstructor(LPCWSTR displayName, BG_JOB_TYPE type, GUID *job_id, BackgroundCopyJobImpl **job)
{
    HRESULT hr;

    TRACE("(%s,%d,%p)\n", debugstr_w(displayName), type, job);

    if (FAILED(hr = CoCreateGuid(job_id))) return hr;
    if (FAILED(hr = create_empty_job(job_id, job))) return hr;
    (*job)->type = type;
    GetSystemTimeAsFileTime(&(*job)->times.CreationTime);
    (*job)->times.ModificationTime = (*job)->times.CreationTime;
    if (!((*job)->displayName = wcsdup(displayName)))
    {
        IBackgroundCopyJob4_Release(&(*job)->IBackgroundCopyJob4_iface);
        return E_OUTOFMEMORY;
    }

    TRACE("created job %s:%p\n", debugstr_guid(&(*job)->jobId), *job);

    return S_OK;
}

/* The callback, with a reference, when the client wants to hear of the event and the job is still in that state. The client may
 * set another callback at any time. */
static IBackgroundCopyCallback2 *get_callback(BackgroundCopyJobImpl *job, ULONG event, BG_JOB_STATE state)
{
    IBackgroundCopyCallback2 *callback = NULL;

    EnterCriticalSection(&job->cs);
    if (job->callback && job->state == state && (job->notify_flags & event) && !(job->notify_flags & BG_NOTIFY_DISABLE))
    {
        callback = job->callback;
        IBackgroundCopyCallback2_AddRef(callback);
    }
    LeaveCriticalSection(&job->cs);
    return callback;
}

/* These are called without a lock: the client may do anything with the job, also from inside the callback. */
static void notify_transferred(BackgroundCopyJobImpl *job)
{
    IBackgroundCopyCallback2 *callback;

    if (!(callback = get_callback(job, BG_NOTIFY_JOB_TRANSFERRED, BG_JOB_STATE_TRANSFERRED))) return;

    TRACE("Calling JobTransferred -->\n");
    IBackgroundCopyCallback2_JobTransferred(callback, (IBackgroundCopyJob *)&job->IBackgroundCopyJob4_iface);
    TRACE("Called JobTransferred <--\n");
    IBackgroundCopyCallback2_Release(callback);
}

static void notify_error(BackgroundCopyJobImpl *job)
{
    IBackgroundCopyCallback2 *callback;
    IBackgroundCopyError *error;

    if (!(callback = get_callback(job, BG_NOTIFY_JOB_ERROR, BG_JOB_STATE_ERROR))) return;

    /* no error when the client has resumed the job meanwhile: then there is nothing to tell any more */
    if (SUCCEEDED(IBackgroundCopyJob4_GetError(&job->IBackgroundCopyJob4_iface, &error)))
    {
        TRACE("Calling JobError -->\n");
        IBackgroundCopyCallback2_JobError(callback, (IBackgroundCopyJob *)&job->IBackgroundCopyJob4_iface, error);
        TRACE("Called JobError <--\n");
        IBackgroundCopyError_Release(error);
    }
    IBackgroundCopyCallback2_Release(callback);
}

/* The sum, when all are known. */
void update_total_size(BackgroundCopyJobImpl *job)
{
    BackgroundCopyFileImpl *file;
    UINT64 total = 0;

    LIST_FOR_EACH_ENTRY(file, &job->files, BackgroundCopyFileImpl, entryFromJob)
    {
        if (file->fileProgress.BytesTotal == BG_SIZE_UNKNOWN)
        {
            total = BG_SIZE_UNKNOWN;
            break;
        }
        total += file->fileProgress.BytesTotal;
    }
    job->jobProgress.BytesTotal = total;
}

/* Is it time for another attempt, or how long is it until then? With the manager's lock. */
BOOL get_retry_time(BackgroundCopyJobImpl *job, DWORD *wait)
{
    ULONGLONG now = GetTickCount64(), retry = job->failed_time + (ULONGLONG)job->retry_delay * 1000;
    ULONGLONG give_up = job->progress_time + (ULONGLONG)job->no_progress_timeout * 1000, next = min(retry, give_up);

    if (now >= next) return TRUE;
    *wait = min(*wait, next - now);
    return FALSE;
}

static BackgroundCopyFileImpl *next_file(BackgroundCopyJobImpl *job, BOOL unknown_size)
{
    BackgroundCopyFileImpl *file, *ret = NULL;

    EnterCriticalSection(&job->cs);
    LIST_FOR_EACH_ENTRY(file, &job->files, BackgroundCopyFileImpl, entryFromJob)
    {
        if (file->transferred || (unknown_size && file->fileProgress.BytesTotal != BG_SIZE_UNKNOWN)) continue;
        ret = file;
        break;
    }
    LeaveCriticalSection(&job->cs);
    return ret;
}

/* S_OK: the file is there or there is another attempt to make now. S_FALSE: the job was taken away. */
static HRESULT process_file(BackgroundCopyJobImpl *job, BackgroundCopyFileImpl *file)
{
    HRESULT hr = S_OK;

    job->progress = FALSE;
    if (file->fileProgress.BytesTotal == BG_SIZE_UNKNOWN && (hr = query_file(file)) != S_OK) return hr;
    hr = transfer_file(file);
    if (job->progress)
    {
        EnterCriticalSection(&globalMgr.cs);
        job->progress_time = GetTickCount64();
        GetSystemTimeAsFileTime(&job->times.ModificationTime);
        LeaveCriticalSection(&globalMgr.cs);
    }
    if (hr == S_OK)
    {
        EnterCriticalSection(&job->cs);
        file->transferred = TRUE;
        job->jobProgress.FilesTransferred++;
        LeaveCriticalSection(&job->cs);
        /* not for each of a thousand small ones */
        if (GetTickCount64() - job->saved_time > 1000) save_job(job);
        return S_OK;
    }
    /* A short trouble does not cost the whole delay. As on Windows only for a transfer that did not begin, and not again after the
     * delay. */
    if (FAILED(hr) && is_transient_error(job, hr) && !job->progress && ++job->attempts < 4) return S_OK;
    return hr;
}

/* The job is the worker's until this returns, unless the client takes it away. */
void processJob(BackgroundCopyJobImpl *job)
{
    BackgroundCopyFileImpl *file, *first;
    BG_JOB_STATE state = BG_JOB_STATE_TRANSFERRED;
    ULONGLONG now;
    HRESULT hr = S_OK;

    /* Suspend, Cancel and Complete hold the lock while they work on the job, so it is not begun meanwhile. */
    EnterCriticalSection(&job->cs);
    if (!transitionJobState(job, BG_JOB_STATE_QUEUED, BG_JOB_STATE_CONNECTING))
    {
        LeaveCriticalSection(&job->cs);
        return;
    }
    job->active = TRUE;
    ResetEvent(job->done);
    ResetEvent(job->cancel);
    LeaveCriticalSection(&job->cs);

    /* the sizes of all files first: when one can never be had, the others are not transferred for nothing */
    first = next_file(job, FALSE);
    while (hr == S_OK && (file = next_file(job, TRUE))) hr = query_file(file);
    if (FAILED(hr) && file != first && is_transient_error(job, hr)) hr = S_OK;

    for (;;)
    {
        while (hr == S_OK && (file = next_file(job, FALSE))) hr = process_file(job, file);

        /* with the lock, so that no file is added in between */
        EnterCriticalSection(&job->cs);
        if (hr != S_OK || !next_file(job, FALSE)) break;
        LeaveCriticalSection(&job->cs);
    }

    EnterCriticalSection(&globalMgr.cs);
    now = GetTickCount64();
    if (FAILED(hr))
    {
        state = is_transient_error(job, hr) && now - job->progress_time < (ULONGLONG)job->no_progress_timeout * 1000 ?
                BG_JOB_STATE_TRANSIENT_ERROR : BG_JOB_STATE_ERROR;
        job->failed_time = now;
        job->attempts = 4;
    }
    if (hr == S_FALSE || (!transitionJobState(job, BG_JOB_STATE_CONNECTING, state) &&
                          !transitionJobState(job, BG_JOB_STATE_TRANSFERRING, state))) state = BG_JOB_STATE_SUSPENDED;
    else if (state == BG_JOB_STATE_TRANSFERRED)
    {
        clear_error(job);
        GetSystemTimeAsFileTime(&job->times.TransferCompletionTime);
    }
    LeaveCriticalSection(&globalMgr.cs);
    save_job(job);

    job->active = FALSE;
    SetEvent(job->done);
    LeaveCriticalSection(&job->cs);

    if (state == BG_JOB_STATE_TRANSFERRED) notify_transferred(job);
    if (state == BG_JOB_STATE_ERROR) notify_error(job);
}

/* A job that waits for another attempt: the attempt, or no more of them when nothing has come for too long. */
void retryJob(BackgroundCopyJobImpl *job)
{
    BOOL give_up;

    EnterCriticalSection(&globalMgr.cs);
    give_up = GetTickCount64() - job->progress_time >= (ULONGLONG)job->no_progress_timeout * 1000;
    give_up = transitionJobState(job, BG_JOB_STATE_TRANSIENT_ERROR, give_up ? BG_JOB_STATE_ERROR : BG_JOB_STATE_QUEUED) && give_up;
    LeaveCriticalSection(&globalMgr.cs);
    if (!give_up) return;
    save_job(job);
    notify_error(job);
}

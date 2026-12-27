/*
 * Queue Manager (BITS) File
 *
 * Copyright 2007, 2008 Google (Roy Shea, Dan Hipschman)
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
#include "winuser.h"
#include "winreg.h"
#include "winhttp.h"
#define COBJMACROS
#include "qmgr.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(qmgr);

/* What an asynchronous request writes to. When a job is cancelled, the request may still be at work after the worker has left it,
 * so this lives until WinHTTP says that the request is closed. */
struct request
{
    LONG    ref;
    HANDLE  wait;
    HRESULT error;
    DWORD   read_size;
    char    buf[4096];
};

static void release_request(struct request *request)
{
    if (InterlockedDecrement(&request->ref)) return;
    CloseHandle(request->wait);
    free(request);
}

static inline BackgroundCopyFileImpl *impl_from_IBackgroundCopyFile2(
    IBackgroundCopyFile2 *iface)
{
    return CONTAINING_RECORD(iface, BackgroundCopyFileImpl, IBackgroundCopyFile2_iface);
}

static HRESULT WINAPI BackgroundCopyFile_QueryInterface(
    IBackgroundCopyFile2 *iface,
    REFIID riid,
    void **obj)
{
    BackgroundCopyFileImpl *file = impl_from_IBackgroundCopyFile2(iface);

    TRACE("(%p)->(%s %p)\n", file, debugstr_guid(riid), obj);

    if (IsEqualGUID(riid, &IID_IUnknown) ||
        IsEqualGUID(riid, &IID_IBackgroundCopyFile) ||
        IsEqualGUID(riid, &IID_IBackgroundCopyFile2))
    {
        *obj = iface;
    }
    else
    {
        *obj = NULL;
        return E_NOINTERFACE;
    }

    IBackgroundCopyFile2_AddRef(iface);
    return S_OK;
}

static ULONG WINAPI BackgroundCopyFile_AddRef(
    IBackgroundCopyFile2 *iface)
{
    BackgroundCopyFileImpl *file = impl_from_IBackgroundCopyFile2(iface);
    ULONG ref = InterlockedIncrement(&file->ref);
    TRACE("(%p)->(%ld)\n", file, ref);
    return ref;
}

static ULONG WINAPI BackgroundCopyFile_Release(
    IBackgroundCopyFile2 *iface)
{
    BackgroundCopyFileImpl *file = impl_from_IBackgroundCopyFile2(iface);
    ULONG ref = InterlockedDecrement(&file->ref);

    TRACE("(%p)->(%ld)\n", file, ref);

    if (ref == 0)
    {
        IBackgroundCopyJob4_Release(&file->owner->IBackgroundCopyJob4_iface);
        free(file->info.LocalName);
        free(file->info.RemoteName);
        free(file);
    }

    return ref;
}

/* Get the remote name of a background copy file */
static HRESULT WINAPI BackgroundCopyFile_GetRemoteName(
    IBackgroundCopyFile2 *iface,
    LPWSTR *pVal)
{
    BackgroundCopyFileImpl *file = impl_from_IBackgroundCopyFile2(iface);

    TRACE("(%p)->(%p)\n", file, pVal);

    return return_strval(file->info.RemoteName, pVal);
}

static HRESULT WINAPI BackgroundCopyFile_GetLocalName(
    IBackgroundCopyFile2 *iface,
    LPWSTR *pVal)
{
    BackgroundCopyFileImpl *file = impl_from_IBackgroundCopyFile2(iface);

    TRACE("(%p)->(%p)\n", file, pVal);

    return return_strval(file->info.LocalName, pVal);
}

static HRESULT WINAPI BackgroundCopyFile_GetProgress(
    IBackgroundCopyFile2 *iface,
    BG_FILE_PROGRESS *pVal)
{
    BackgroundCopyFileImpl *file = impl_from_IBackgroundCopyFile2(iface);

    TRACE("(%p)->(%p)\n", file, pVal);

    EnterCriticalSection(&file->owner->cs);
    *pVal = file->fileProgress;
    LeaveCriticalSection(&file->owner->cs);

    return S_OK;
}

static HRESULT WINAPI BackgroundCopyFile_GetFileRanges(
    IBackgroundCopyFile2 *iface,
    DWORD *RangeCount,
    BG_FILE_RANGE **Ranges)
{
    BackgroundCopyFileImpl *file = impl_from_IBackgroundCopyFile2(iface);
    FIXME("(%p)->(%p %p)\n", file, RangeCount, Ranges);
    return E_NOTIMPL;
}

static HRESULT WINAPI BackgroundCopyFile_SetRemoteName(
    IBackgroundCopyFile2 *iface,
    LPCWSTR Val)
{
    BackgroundCopyFileImpl *file = impl_from_IBackgroundCopyFile2(iface);
    FIXME("(%p)->(%s)\n", file, debugstr_w(Val));
    return E_NOTIMPL;
}

static const IBackgroundCopyFile2Vtbl BackgroundCopyFile2Vtbl =
{
    BackgroundCopyFile_QueryInterface,
    BackgroundCopyFile_AddRef,
    BackgroundCopyFile_Release,
    BackgroundCopyFile_GetRemoteName,
    BackgroundCopyFile_GetLocalName,
    BackgroundCopyFile_GetProgress,
    BackgroundCopyFile_GetFileRanges,
    BackgroundCopyFile_SetRemoteName
};

HRESULT BackgroundCopyFileConstructor(BackgroundCopyJobImpl *owner,
                                      LPCWSTR remoteName, LPCWSTR localName,
                                      BackgroundCopyFileImpl **file)
{
    BackgroundCopyFileImpl *This;

    TRACE("(%s, %s, %p)\n", debugstr_w(remoteName), debugstr_w(localName), file);

    This = calloc(1, sizeof(*This));
    if (!This)
        return E_OUTOFMEMORY;

    This->info.RemoteName = wcsdup(remoteName);
    if (!This->info.RemoteName)
    {
        free(This);
        return E_OUTOFMEMORY;
    }

    This->info.LocalName = wcsdup(localName);
    if (!This->info.LocalName)
    {
        free(This->info.RemoteName);
        free(This);
        return E_OUTOFMEMORY;
    }

    This->IBackgroundCopyFile2_iface.lpVtbl = &BackgroundCopyFile2Vtbl;
    This->ref = 1;
    This->fileProgress.BytesTotal = BG_SIZE_UNKNOWN;
    This->owner = owner;
    IBackgroundCopyJob4_AddRef(&owner->IBackgroundCopyJob4_iface);

    *file = This;
    return S_OK;
}

/* What went wrong with the file. The worker sets it before the job goes to BG_JOB_STATE_ERROR, so that whoever sees the state
 * finds the error. */
static void set_error(BackgroundCopyFileImpl *file, BG_ERROR_CONTEXT context, HRESULT code)
{
    BackgroundCopyJobImpl *job = file->owner;
    IBackgroundCopyFile2 *old;

    WARN("file %s, context %u, code %#lx\n", debugstr_w(file->info.RemoteName), context, code);

    IBackgroundCopyFile2_AddRef(&file->IBackgroundCopyFile2_iface);
    EnterCriticalSection(&globalMgr.cs);
    old = job->error.file;
    job->error.context = context;
    job->error.code = code;
    job->error.file = &file->IBackgroundCopyFile2_iface;
    LeaveCriticalSection(&globalMgr.cs);
    if (old) IBackgroundCopyFile2_Release(old);
}

static void set_last_error(BackgroundCopyFileImpl *file, BG_ERROR_CONTEXT context)
{
    DWORD error = GetLastError();
    BG_JOB_STATE state = file->owner->state;

    /* the end of a job that the client has finished is no error */
    if (state == BG_JOB_STATE_CANCELLED || state == BG_JOB_STATE_ACKNOWLEDGED) return;
    set_error(file, context, error ? HRESULT_FROM_WIN32(error) : E_FAIL);
}

/* An answer with a part of a file is good only when the part is the whole file: no range was asked for. */
static HRESULT check_partial_content(HINTERNET req, UINT64 *size_ret)
{
    UINT64 first, last, total;
    WCHAR range[80];
    DWORD size = sizeof(range);

    if (!WinHttpQueryHeaders(req, WINHTTP_QUERY_CONTENT_RANGE, NULL, range, &size, NULL))
        return BG_E_INSUFFICIENT_RANGE_SUPPORT;
    if (swscanf(range, L"bytes %I64u-%I64u/%I64u", &first, &last, &total) != 3 || first || last + 1 != total)
        return BG_E_INVALID_SERVER_RESPONSE;
    *size_ret = total;
    return S_OK;
}

/* The size is set only when a range tells it. */
static HRESULT hresult_from_http_response(HINTERNET req, DWORD code, UINT64 *size)
{
    switch (code)
    {
    case 200: return S_OK;
    case 206: return check_partial_content(req, size);
    case 400: return BG_E_HTTP_ERROR_400;
    case 401: return BG_E_HTTP_ERROR_401;
    case 404: return BG_E_HTTP_ERROR_404;
    case 407: return BG_E_HTTP_ERROR_407;
    case 414: return BG_E_HTTP_ERROR_414;
    case 501: return BG_E_HTTP_ERROR_501;
    case 503: return BG_E_HTTP_ERROR_503;
    case 504: return BG_E_HTTP_ERROR_504;
    case 505: return BG_E_HTTP_ERROR_505;
    default:
        /* whatever else the server sends, it is not the file */
        WARN("response code %lu\n", code);
        return MAKE_HRESULT(SEVERITY_ERROR, FACILITY_HTTP, code);
    }
}

/* This is not called with the job, which may be gone or at another request by then. */
static void CALLBACK progress_callback_http(HINTERNET handle, DWORD_PTR context, DWORD status,
                                            LPVOID buf, DWORD buflen)
{
    struct request *request = (struct request *)context;

    TRACE("%p, %p, %lx, %p, %lu\n", handle, request, status, buf, buflen);

    if (!request) return; /* the session or the connection */

    switch (status)
    {
    case WINHTTP_CALLBACK_STATUS_READ_COMPLETE:
        request->read_size = buflen;
        break;

    case WINHTTP_CALLBACK_STATUS_REQUEST_ERROR:
        request->error = HRESULT_FROM_WIN32(((WINHTTP_ASYNC_RESULT *)buf)->dwError);
        break;

    case WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE:
    case WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE:
        break;

    case WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING:
        release_request(request);
        return;

    default:
        return;
    }

    SetEvent(request->wait);
}

/* Returns FALSE when the request has failed, with the error set, or when the job was taken away. */
static BOOL wait_for_completion(BackgroundCopyFileImpl *file, struct request *request)
{
    BackgroundCopyJobImpl *job = file->owner;
    HANDLE handles[2] = {request->wait, job->cancel};

    switch (WaitForMultipleObjects(2, handles, FALSE, INFINITE))
    {
    case WAIT_OBJECT_0:
        if (SUCCEEDED(request->error)) return TRUE;
        set_error(file, BG_ERROR_CONTEXT_REMOTE_FILE, request->error);
        return FALSE;

    case WAIT_OBJECT_0 + 1:
        transitionJobState(job, BG_JOB_STATE_TRANSFERRING, BG_JOB_STATE_CANCELLED);
        SetLastError(ERROR_CANCELLED);
        return FALSE;

    default:
        return FALSE;
    }
}

/* Is the answer the file, and how large is it? */
static BOOL check_response(BackgroundCopyFileImpl *file, HINTERNET req)
{
    DWORD code, size = sizeof(code);
    UINT64 len = BG_SIZE_UNKNOWN;
    HRESULT hr;

    if (!WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER, NULL, &code, &size, NULL))
        hr = HRESULT_FROM_WIN32(GetLastError());
    else
        hr = hresult_from_http_response(req, code, &len);
    if (FAILED(hr))
    {
        set_error(file, BG_ERROR_CONTEXT_REMOTE_FILE, hr);
        return FALSE;
    }

    size = sizeof(len);
    if (len != BG_SIZE_UNKNOWN ||
        WinHttpQueryHeaders(req, WINHTTP_QUERY_CONTENT_LENGTH|WINHTTP_QUERY_FLAG_NUMBER64, NULL, &len, &size, NULL))
        file->fileProgress.BytesTotal = len;
    return TRUE;
}

static UINT target_from_index(UINT index)
{
    switch (index)
    {
    case 0: return WINHTTP_AUTH_TARGET_SERVER;
    case 1: return WINHTTP_AUTH_TARGET_PROXY;
    default:
        ERR("unhandled index %u\n", index);
        break;
    }
    return 0;
}

static UINT scheme_from_index(UINT index)
{
    switch (index)
    {
    case 0: return WINHTTP_AUTH_SCHEME_BASIC;
    case 1: return WINHTTP_AUTH_SCHEME_NTLM;
    case 2: return WINHTTP_AUTH_SCHEME_PASSPORT;
    case 3: return WINHTTP_AUTH_SCHEME_DIGEST;
    case 4: return WINHTTP_AUTH_SCHEME_NEGOTIATE;
    default:
        ERR("unhandled index %u\n", index);
        break;
    }
    return 0;
}

static BOOL set_request_credentials(HINTERNET req, BackgroundCopyJobImpl *job)
{
    UINT i, j;

    for (i = 0; i < BG_AUTH_TARGET_PROXY; i++)
    {
        UINT target = target_from_index(i);
        for (j = 0; j < BG_AUTH_SCHEME_PASSPORT; j++)
        {
            UINT scheme = scheme_from_index(j);
            const WCHAR *username = job->http_options.creds[i][j].Credentials.Basic.UserName;
            const WCHAR *password = job->http_options.creds[i][j].Credentials.Basic.Password;

            if (!username) continue;
            if (!WinHttpSetCredentials(req, target, scheme, username, password, NULL)) return FALSE;
        }
    }
    return TRUE;
}

static BOOL transfer_file_http(BackgroundCopyFileImpl *file, URL_COMPONENTSW *uc,
                               const WCHAR *tmpfile)
{
    BackgroundCopyJobImpl *job = file->owner;
    HANDLE handle;
    HINTERNET ses, con = NULL, req = NULL;
    DWORD flags = (uc->nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    struct request *request;
    BOOL ret = FALSE;
    DWORD written;

    transitionJobState(job, BG_JOB_STATE_QUEUED, BG_JOB_STATE_CONNECTING);

    if (!(request = calloc(1, sizeof(*request))) || !(request->wait = CreateEventW(NULL, FALSE, FALSE, NULL)))
    {
        free(request);
        set_error(file, BG_ERROR_CONTEXT_GENERAL_TRANSPORT, E_OUTOFMEMORY);
        SetEvent(job->done);
        return FALSE;
    }
    request->ref = 1;

    if (!(ses = WinHttpOpen(NULL, 0, NULL, NULL, WINHTTP_FLAG_ASYNC))) goto done;
    WinHttpSetStatusCallback(ses, progress_callback_http, WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS | WINHTTP_CALLBACK_FLAG_HANDLES, 0);

    if (!(con = WinHttpConnect(ses, uc->lpszHostName, uc->nPort, 0))) goto done;
    if (!(req = WinHttpOpenRequest(con, NULL, uc->lpszUrlPath, NULL, NULL, NULL, flags))) goto done;
    /* a second reference, which goes when the request is closed */
    if (!WinHttpSetOption(req, WINHTTP_OPTION_CONTEXT_VALUE, &request, sizeof(request))) goto done;
    InterlockedIncrement(&request->ref);
    if (!set_request_credentials(req, job)) goto done;

    if (!(WinHttpSendRequest(req, job->http_options.headers, ~0u, NULL, 0, 0, (DWORD_PTR)request))) goto done;
    if (!wait_for_completion(file, request)) goto done;

    if (!(WinHttpReceiveResponse(req, NULL))) goto done;
    if (!wait_for_completion(file, request) || !check_response(file, req)) goto done;

    transitionJobState(job, BG_JOB_STATE_CONNECTING, BG_JOB_STATE_TRANSFERRING);

    handle = CreateFileW(tmpfile, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (handle == INVALID_HANDLE_VALUE)
    {
        set_last_error(file, BG_ERROR_CONTEXT_LOCAL_FILE);
        goto done;
    }

    for (;;)
    {
        request->read_size = 0;
        if (!(ret = WinHttpReadData(req, request->buf, sizeof(request->buf), NULL))) break;
        if (!(ret = wait_for_completion(file, request))) break;
        if (!request->read_size) break;
        if (!(ret = WriteFile(handle, request->buf, request->read_size, &written, NULL)))
        {
            set_last_error(file, BG_ERROR_CONTEXT_LOCAL_FILE);
            break;
        }

        EnterCriticalSection(&job->cs);
        file->fileProgress.BytesTransferred += request->read_size;
        job->jobProgress.BytesTransferred += request->read_size;
        LeaveCriticalSection(&job->cs);
    }

    CloseHandle(handle);

    if (ret && file->fileProgress.BytesTotal != BG_SIZE_UNKNOWN &&
        file->fileProgress.BytesTransferred < file->fileProgress.BytesTotal)
    {
        WARN("connection closed after %I64u of %I64u bytes\n", file->fileProgress.BytesTransferred,
             file->fileProgress.BytesTotal);
        set_error(file, BG_ERROR_CONTEXT_REMOTE_FILE, BG_E_CONNECTION_CLOSED);
        ret = FALSE;
    }

done:
    if (!ret && SUCCEEDED(job->error.code)) set_last_error(file, BG_ERROR_CONTEXT_GENERAL_TRANSPORT);
    WinHttpCloseHandle(req);
    WinHttpCloseHandle(con);
    WinHttpCloseHandle(ses);
    release_request(request);

    SetEvent(job->done);
    return ret;
}

static DWORD CALLBACK progress_callback_local(LARGE_INTEGER totalSize, LARGE_INTEGER totalTransferred,
                                              LARGE_INTEGER streamSize, LARGE_INTEGER streamTransferred,
                                              DWORD streamNum, DWORD reason, HANDLE srcFile,
                                              HANDLE dstFile, LPVOID obj)
{
    BackgroundCopyFileImpl *file = obj;
    BackgroundCopyJobImpl *job = file->owner;
    ULONG64 diff;

    EnterCriticalSection(&job->cs);
    diff = (file->fileProgress.BytesTotal == BG_SIZE_UNKNOWN
            ? totalTransferred.QuadPart
            : totalTransferred.QuadPart - file->fileProgress.BytesTransferred);
    file->fileProgress.BytesTotal = totalSize.QuadPart;
    file->fileProgress.BytesTransferred = totalTransferred.QuadPart;
    job->jobProgress.BytesTransferred += diff;
    LeaveCriticalSection(&job->cs);

    return (job->state == BG_JOB_STATE_TRANSFERRING
            ? PROGRESS_CONTINUE
            : PROGRESS_CANCEL);
}

static BOOL transfer_file_local(BackgroundCopyFileImpl *file, const WCHAR *tmpname)
{
    BackgroundCopyJobImpl *job = file->owner;
    const WCHAR *ptr;
    BOOL ret;

    transitionJobState(job, BG_JOB_STATE_QUEUED, BG_JOB_STATE_TRANSFERRING);

    if (lstrlenW(file->info.RemoteName) > 7 && !wcsnicmp(file->info.RemoteName, L"file://", 7))
        ptr = file->info.RemoteName + 7;
    else
        ptr = file->info.RemoteName;

    if (!(ret = CopyFileExW(ptr, tmpname, progress_callback_local, file, NULL, 0)))
    {
        set_last_error(file, BG_ERROR_CONTEXT_LOCAL_FILE);
    }

    SetEvent(job->done);
    return ret;
}

/* Returns FALSE when the file did not arrive: the error is set then, and the state is the caller's to change. */
BOOL processFile(BackgroundCopyFileImpl *file, BackgroundCopyJobImpl *job)
{
    WCHAR tmpDir[MAX_PATH], tmpName[MAX_PATH];
    WCHAR host[MAX_PATH];
    URL_COMPONENTSW uc;
    BOOL ret;

    if (!GetTempPathW(MAX_PATH, tmpDir) || !GetTempFileNameW(tmpDir, L"BIT", 0, tmpName))
    {
        ERR("Couldn't create temp file: %ld\n", GetLastError());
        set_last_error(file, BG_ERROR_CONTEXT_LOCAL_FILE);
        return FALSE;
    }

    EnterCriticalSection(&job->cs);
    file->fileProgress.BytesTotal = BG_SIZE_UNKNOWN;
    job->jobProgress.BytesTransferred -= file->fileProgress.BytesTransferred; /* of an earlier attempt */
    file->fileProgress.BytesTransferred = 0;
    file->fileProgress.Completed = FALSE;
    LeaveCriticalSection(&job->cs);

    TRACE("Transferring: %s -> %s -> %s\n",
          debugstr_w(file->info.RemoteName),
          debugstr_w(tmpName),
          debugstr_w(file->info.LocalName));

    uc.dwStructSize      = sizeof(uc);
    uc.nScheme           = 0;
    uc.lpszScheme        = NULL;
    uc.dwSchemeLength    = 0;
    uc.lpszUserName      = NULL;
    uc.dwUserNameLength  = 0;
    uc.lpszPassword      = NULL;
    uc.dwPasswordLength  = 0;
    uc.lpszHostName      = host;
    uc.dwHostNameLength  = ARRAY_SIZE(host);
    uc.nPort             = 0;
    uc.lpszUrlPath       = NULL;
    uc.dwUrlPathLength   = ~0u;
    uc.lpszExtraInfo     = NULL;
    uc.dwExtraInfoLength = 0;
    ret = WinHttpCrackUrl(file->info.RemoteName, 0, 0, &uc);
    if (!ret)
    {
        TRACE("WinHttpCrackUrl failed, trying local file copy\n");
        ret = transfer_file_local(file, tmpName);
    }
    else ret = transfer_file_http(file, &uc, tmpName);

    if (ret && (transitionJobState(job, BG_JOB_STATE_CONNECTING, BG_JOB_STATE_QUEUED) ||
                transitionJobState(job, BG_JOB_STATE_TRANSFERRING, BG_JOB_STATE_QUEUED)))
    {
        lstrcpyW(file->tempFileName, tmpName);

        EnterCriticalSection(&job->cs);
        file->fileProgress.Completed = TRUE;
        job->jobProgress.FilesTransferred++;
        LeaveCriticalSection(&job->cs);

        return TRUE;
    }
    else
    {
        DeleteFileW(tmpName);
        return FALSE;
    }
}

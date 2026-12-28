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
    DWORD   secure_failure;
    DWORD   read_size;
    BOOL    redirected;
    char    buf[4096];
};

static void release_request(struct request *request)
{
    if (InterlockedDecrement(&request->ref)) return;
    CloseHandle(request->wait);
    free(request);
}

#define LOCAL_BUFFER_SIZE 0x10000

/* so much of the transfer can be lost with the power, in milliseconds */
#define SAVE_INTERVAL 10000

#define HTTP_STATUS_BAD_RANGE 416

/* a damaged certificate on Windows; WinINet has a name for it, WinHTTP has none */
#define ERROR_CERTIFICATE_ERRORS 12055

/* what Windows says when a file changes at each attempt; the documentation has no name for it */
#define E_SOURCE_CHANGED ((HRESULT)0x80200024)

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
    /* The first reference is the job's own. A client that has a file keeps the job. */
    if (ref == 2) IBackgroundCopyJob4_AddRef(&file->owner->IBackgroundCopyJob4_iface);
    return ref;
}

static ULONG WINAPI BackgroundCopyFile_Release(
    IBackgroundCopyFile2 *iface)
{
    BackgroundCopyFileImpl *file = impl_from_IBackgroundCopyFile2(iface);
    ULONG ref = InterlockedDecrement(&file->ref);

    TRACE("(%p)->(%ld)\n", file, ref);

    if (ref == 1) IBackgroundCopyJob4_Release(&file->owner->IBackgroundCopyJob4_iface);
    if (ref == 0)
    {
        free(file->info.LocalName);
        free(file->info.RemoteName);
        free(file->target);
        free(file->folder);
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
    HRESULT hr;

    TRACE("(%p)->(%p)\n", file, pVal);

    EnterCriticalSection(&file->owner->cs);
    hr = return_strval(file->info.RemoteName, pVal);
    LeaveCriticalSection(&file->owner->cs);
    return hr;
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

    *file = This;
    return S_OK;
}

/* What went wrong with the file. The worker sets it before the state of the job changes, so that whoever sees the state finds the
 * error. It is no error when the client has taken the job away from the worker. */
static HRESULT set_error(BackgroundCopyFileImpl *file, BG_ERROR_CONTEXT context, HRESULT code)
{
    BackgroundCopyJobImpl *job = file->owner;

    WARN("file %s, context %u, code %#lx\n", debugstr_w(file->info.RemoteName), context, code);

    EnterCriticalSection(&globalMgr.cs);
    if (job->state == BG_JOB_STATE_CONNECTING || job->state == BG_JOB_STATE_TRANSFERRING)
    {
        job->error.context = context;
        job->error.code = code;
        job->error.file = &file->IBackgroundCopyFile2_iface;
        job->error_count++;
    }
    LeaveCriticalSection(&globalMgr.cs);
    return code;
}

static HRESULT set_last_error(BackgroundCopyFileImpl *file, BG_ERROR_CONTEXT context)
{
    DWORD error = GetLastError();
    return set_error(file, context, error ? HRESULT_FROM_WIN32(error) : E_FAIL);
}

/* Is it worth another attempt later? As on Windows. */
BOOL is_transient_error(const BackgroundCopyJobImpl *job, HRESULT code)
{
    unsigned int status = HRESULT_CODE(code);

    /* the job doesn't want to go there, now or later */
    if (HRESULT_FACILITY(code) == FACILITY_HTTP && status >= 300 && status < 400 && status != 304 &&
        (job->http_options.flags & BG_HTTP_REDIRECT_POLICY_DISALLOW)) return FALSE;

    if (HRESULT_FACILITY(code) == FACILITY_HTTP)
        return status < 400 || status == 408 || status == 409 || (status >= 500 && status != 505);

    switch (code)
    {
    case BG_E_CONNECTION_CLOSED:
    case E_SOURCE_CHANGED:
        return TRUE;
    }
    if (HRESULT_FACILITY(code) != FACILITY_WIN32) return FALSE;

    switch (status)
    {
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
    case ERROR_SHARING_VIOLATION:
    case ERROR_NOT_READY:
    case ERROR_REM_NOT_LIST:
    case ERROR_BAD_NETPATH:
    case ERROR_NETWORK_BUSY:
    case ERROR_UNEXP_NET_ERR:
    case ERROR_NETNAME_DELETED:
    case ERROR_BAD_NET_NAME:
    case ERROR_SEM_TIMEOUT:
    case ERROR_NETWORK_UNREACHABLE:
    case ERROR_HOST_UNREACHABLE:
    case ERROR_CONNECTION_ABORTED:
    case ERROR_WINHTTP_TIMEOUT:
    case ERROR_WINHTTP_NAME_NOT_RESOLVED:
    case ERROR_CERTIFICATE_ERRORS:
    case ERROR_WINHTTP_CANNOT_CONNECT:
    case ERROR_WINHTTP_CONNECTION_ERROR:
    case ERROR_WINHTTP_RESEND_REQUEST:
    case ERROR_WINHTTP_INVALID_SERVER_RESPONSE:
    case ERROR_WINHTTP_REDIRECT_FAILED:
        return TRUE;
    }
    return FALSE;
}

/* Not while there is a position in another file: the store must never have the two together. */
static void set_file_size(BackgroundCopyFileImpl *file, UINT64 size, const FILETIME *modified)
{
    BackgroundCopyJobImpl *job = file->owner;

    EnterCriticalSection(&job->cs);
    file->fileProgress.BytesTotal = size;
    file->modified = *modified;
    update_total_size(job);
    LeaveCriticalSection(&job->cs);
}

/* how much of the temporary file is good */
static void set_file_position(BackgroundCopyFileImpl *file, UINT64 pos)
{
    BackgroundCopyJobImpl *job = file->owner;

    EnterCriticalSection(&job->cs);
    job->jobProgress.BytesTransferred += pos - file->fileProgress.BytesTransferred;
    file->fileProgress.BytesTransferred = pos;
    if (file->safe_pos > pos) file->safe_pos = pos;
    LeaveCriticalSection(&job->cs);
}

/* What the store says to be there must be on the disk before. */
static void flush_content(BackgroundCopyFileImpl *file, HANDLE handle)
{
    BackgroundCopyJobImpl *job = file->owner;

    if (file->safe_pos == file->fileProgress.BytesTransferred) return;
    if (!FlushFileBuffers(handle))
    {
        WARN("error %lu\n", GetLastError());
        return;
    }
    EnterCriticalSection(&job->cs);
    file->safe_pos = file->fileProgress.BytesTransferred;
    LeaveCriticalSection(&job->cs);
}

/* Writes what has arrived, never more than the size that was told. */
static HRESULT write_content(BackgroundCopyFileImpl *file, HANDLE handle, const void *buf, DWORD size)
{
    DWORD written;

    if (size > file->fileProgress.BytesTotal - file->fileProgress.BytesTransferred)
        return set_error(file, BG_ERROR_CONTEXT_REMOTE_FILE, BG_E_INVALID_SERVER_RESPONSE);
    if (!WriteFile(handle, buf, size, &written, NULL)) return set_last_error(file, BG_ERROR_CONTEXT_LOCAL_FILE);
    set_file_position(file, file->fileProgress.BytesTransferred + size);
    file->owner->progress = TRUE;
    if (GetTickCount64() - file->owner->saved_time > SAVE_INTERVAL)
    {
        flush_content(file, handle);
        save_job(file->owner);
    }
    return S_OK;
}

/* At the end of an attempt, however it went. The client that has taken the job away waits: Suspend does it itself, and Cancel needs no
 * content. */
static void keep_content(BackgroundCopyFileImpl *file, HANDLE handle)
{
    if (file->owner->state != BG_JOB_STATE_SUSPENDED) flush_content(file, handle);
}

static HRESULT finish_content(BackgroundCopyFileImpl *file, HANDLE handle)
{
    HRESULT hr;

    if (file->fileProgress.BytesTransferred < file->fileProgress.BytesTotal)
    {
        WARN("%I64u of %I64u bytes\n", file->fileProgress.BytesTransferred, file->fileProgress.BytesTotal);
        return set_error(file, BG_ERROR_CONTEXT_REMOTE_FILE, BG_E_CONNECTION_CLOSED);
    }
    if (FAILED(hr = finish_temp_file(file, handle))) return set_error(file, BG_ERROR_CONTEXT_LOCAL_FILE, hr);
    return S_OK;
}

/* The error of the job for the reasons to refuse a certificate, in the order of Windows. */
static DWORD error_from_secure_failure(DWORD failure)
{
    if (failure & WINHTTP_CALLBACK_STATUS_FLAG_SECURITY_CHANNEL_ERROR) return ERROR_WINHTTP_SECURE_CHANNEL_ERROR;
    if (failure & WINHTTP_CALLBACK_STATUS_FLAG_INVALID_CERT) return ERROR_CERTIFICATE_ERRORS;
    if (failure & WINHTTP_CALLBACK_STATUS_FLAG_INVALID_CA) return ERROR_WINHTTP_SECURE_INVALID_CA;
    if (failure & WINHTTP_CALLBACK_STATUS_FLAG_CERT_CN_INVALID) return ERROR_WINHTTP_SECURE_CERT_CN_INVALID;
    if (failure & WINHTTP_CALLBACK_STATUS_FLAG_CERT_DATE_INVALID) return ERROR_WINHTTP_SECURE_CERT_DATE_INVALID;
    if (failure & WINHTTP_CALLBACK_STATUS_FLAG_CERT_REVOKED) return ERROR_WINHTTP_SECURE_CERT_REVOKED;
    if (failure & WINHTTP_CALLBACK_STATUS_FLAG_CERT_REV_FAILED) return ERROR_WINHTTP_SECURE_CERT_REV_FAILED;
    if (failure & WINHTTP_CALLBACK_STATUS_FLAG_CERT_WRONG_USAGE) return ERROR_WINHTTP_SECURE_CERT_WRONG_USAGE;
    return ERROR_WINHTTP_SECURE_FAILURE;
}

/* where the request is now, after the redirects */
static WCHAR *get_request_url(HINTERNET req)
{
    WCHAR *url;
    DWORD size = 0;

    if (WinHttpQueryOption(req, WINHTTP_OPTION_URL, NULL, &size) || GetLastError() != ERROR_INSUFFICIENT_BUFFER) return NULL;
    if (!(url = malloc(size))) return NULL;
    if (WinHttpQueryOption(req, WINHTTP_OPTION_URL, url, &size)) return url;
    free(url);
    return NULL;
}

/* WinHTTP has one error for a redirect from https: to http: and for too many redirects. For the first one the error of the job is
 * the status of the answer, as on Windows. */
static HRESULT error_from_redirect(HINTERNET req)
{
    HRESULT hr = HRESULT_FROM_WIN32(ERROR_WINHTTP_REDIRECT_FAILED);
    WCHAR *url, *location;
    DWORD status, size = 0;

    if (WinHttpQueryHeaders(req, WINHTTP_QUERY_LOCATION, NULL, NULL, &size, NULL) ||
        GetLastError() != ERROR_INSUFFICIENT_BUFFER || !(location = malloc(size))) return hr;
    if (WinHttpQueryHeaders(req, WINHTTP_QUERY_LOCATION, NULL, location, &size, NULL) &&
        !wcsnicmp(location, L"http:", 5) && (url = get_request_url(req)))
    {
        size = sizeof(status);
        if (!wcsnicmp(url, L"https:", 6) &&
            WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER, NULL, &status, &size, NULL))
            hr = MAKE_HRESULT(SEVERITY_ERROR, FACILITY_HTTP, status);
        free(url);
    }
    free(location);
    return hr;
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

    case WINHTTP_CALLBACK_STATUS_SECURE_FAILURE:
        request->secure_failure = *(DWORD *)buf;
        return; /* WINHTTP_CALLBACK_STATUS_REQUEST_ERROR follows */

    case WINHTTP_CALLBACK_STATUS_REDIRECT:
        request->redirected = TRUE;
        return;

    case WINHTTP_CALLBACK_STATUS_REQUEST_ERROR:
    {
        DWORD error = ((WINHTTP_ASYNC_RESULT *)buf)->dwError;

        if (error == ERROR_WINHTTP_SECURE_FAILURE) error = error_from_secure_failure(request->secure_failure);
        if (error == ERROR_WINHTTP_REDIRECT_FAILED) request->error = error_from_redirect(handle);
        else request->error = HRESULT_FROM_WIN32(error);
        break;
    }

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

/* The service stops: no error of the job, and nobody is to be told of one. */
static void leave_job(BackgroundCopyJobImpl *job)
{
    if (!transitionJobState(job, BG_JOB_STATE_CONNECTING, BG_JOB_STATE_QUEUED))
        transitionJobState(job, BG_JOB_STATE_TRANSFERRING, BG_JOB_STATE_QUEUED);
}

/* S_FALSE, here and in all the functions that transfer: the job was taken away, which is no error. */
static HRESULT wait_for_completion(BackgroundCopyFileImpl *file, struct request *request)
{
    BackgroundCopyJobImpl *job = file->owner;
    /* in this order: with a fast server there is always a finished read, too */
    HANDLE handles[3] = {job->cancel, stop_event, request->wait};

    switch (WaitForMultipleObjects(3, handles, FALSE, INFINITE))
    {
    case WAIT_OBJECT_0:
        return S_FALSE;

    case WAIT_OBJECT_0 + 1:
        leave_job(job);
        return S_FALSE;

    case WAIT_OBJECT_0 + 2:
        if (SUCCEEDED(request->error)) return S_OK;
        return set_error(file, BG_ERROR_CONTEXT_REMOTE_FILE, request->error);

    default:
        return set_last_error(file, BG_ERROR_CONTEXT_GENERAL_TRANSPORT);
    }
}

/* The best of the job's credentials that the server or the proxy takes. As on Windows they are sent only to one that has asked.
 * WinHTTP has no Digest and no Passport yet; another scheme that the server offers too must get its turn. */
static BOOL add_credentials(HINTERNET req, BackgroundCopyJobImpl *job, DWORD status)
{
    static const struct { BG_AUTH_SCHEME job; DWORD http; } schemes[] =
    {
        { BG_AUTH_SCHEME_NEGOTIATE, WINHTTP_AUTH_SCHEME_NEGOTIATE },
        { BG_AUTH_SCHEME_NTLM, WINHTTP_AUTH_SCHEME_NTLM },
        { BG_AUTH_SCHEME_BASIC, WINHTTP_AUTH_SCHEME_BASIC },
    };
    BG_AUTH_TARGET job_target = status == HTTP_STATUS_PROXY_AUTH_REQ ? BG_AUTH_TARGET_PROXY : BG_AUTH_TARGET_SERVER;
    DWORD supported, first, target;
    BOOL ret = FALSE;
    unsigned int i;

    if (!WinHttpQueryAuthSchemes(req, &supported, &first, &target)) return FALSE;
    target = job_target == BG_AUTH_TARGET_PROXY ? WINHTTP_AUTH_TARGET_PROXY : WINHTTP_AUTH_TARGET_SERVER;

    /* the program can change them at any time */
    EnterCriticalSection(&job->cs);
    for (i = 0; i < ARRAY_SIZE(schemes); i++)
    {
        const BG_AUTH_CREDENTIALS *creds = &job->http_options.creds[job_target - 1][schemes[i].job - 1];

        if (!(supported & schemes[i].http) || !creds->Credentials.Basic.UserName) continue;
        ret = WinHttpSetCredentials(req, target, schemes[i].http, creds->Credentials.Basic.UserName,
                                    creds->Credentials.Basic.Password, NULL);
        break;
    }
    LeaveCriticalSection(&job->cs);
    return ret;
}

/* The headers of the program. They go with the request, which has copied them when it returns. */
static BOOL send_request_headers(HINTERNET req, BackgroundCopyJobImpl *job, struct request *request)
{
    WCHAR *headers = NULL;
    BOOL ret;

    EnterCriticalSection(&job->cs);
    if (job->http_options.headers && !(headers = wcsdup(job->http_options.headers)))
    {
        LeaveCriticalSection(&job->cs);
        SetLastError(ERROR_OUTOFMEMORY);
        return FALSE;
    }
    LeaveCriticalSection(&job->cs);

    ret = WinHttpSendRequest(req, headers, ~0u, NULL, 0, 0, (DWORD_PTR)request);
    free(headers);
    return ret;
}

struct connection
{
    HINTERNET ses, con, req;
    struct request *request;
};

static void close_connection(struct connection *conn)
{
    WinHttpCloseHandle(conn->req);
    WinHttpCloseHandle(conn->con);
    WinHttpCloseHandle(conn->ses);
    if (conn->request) release_request(conn->request);
}

#define MAX_FIRST_RANGE 0x7fffffff

/* Only when the file has not changed since the server told its size, and only what is not there yet. */
static BOOL add_conditions(BackgroundCopyFileImpl *file, HINTERNET req)
{
    WCHAR time[WINHTTP_TIME_FORMAT_BUFSIZE / sizeof(WCHAR)], header[128];
    SYSTEMTIME st;

    /* as on Windows, for the size in the answer */
    if (file->fileProgress.BytesTotal == BG_SIZE_UNKNOWN)
    {
        swprintf(header, ARRAY_SIZE(header), L"Range: bytes=0-%u\r\n", MAX_FIRST_RANGE - 1);
        if (!WinHttpAddRequestHeaders(req, header, ~0u, WINHTTP_ADDREQ_FLAG_ADD)) return FALSE;
    }
    if (!file->modified.dwLowDateTime && !file->modified.dwHighDateTime) return TRUE;
    if (!FileTimeToSystemTime(&file->modified, &st) || !WinHttpTimeFromSystemTime(&st, time)) return FALSE;
    swprintf(header, ARRAY_SIZE(header), L"If-Unmodified-Since: %s\r\n", time);
    if (!WinHttpAddRequestHeaders(req, header, ~0u, WINHTTP_ADDREQ_FLAG_ADD)) return FALSE;
    if (!file->fileProgress.BytesTransferred) return TRUE;
    swprintf(header, ARRAY_SIZE(header), L"Range: bytes=%I64u-%I64u\r\n", file->fileProgress.BytesTransferred,
             file->fileProgress.BytesTotal - 1);
    return WinHttpAddRequestHeaders(req, header, ~0u, WINHTTP_ADDREQ_FLAG_ADD);
}

static BOOL set_security_options(HINTERNET req, ULONG flags)
{
    static const struct { ULONG flag; DWORD ignore; } map[] =
    {
        { BG_SSL_IGNORE_CERT_CN_INVALID, SECURITY_FLAG_IGNORE_CERT_CN_INVALID },
        { BG_SSL_IGNORE_CERT_DATE_INVALID, SECURITY_FLAG_IGNORE_CERT_DATE_INVALID },
        { BG_SSL_IGNORE_UNKNOWN_CA, SECURITY_FLAG_IGNORE_UNKNOWN_CA },
        { BG_SSL_IGNORE_CERT_WRONG_USAGE, SECURITY_FLAG_IGNORE_CERT_WRONG_USAGE },
    };
    DWORD ignore = 0, feature = WINHTTP_ENABLE_SSL_REVOCATION, policy;
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(map); i++) if (flags & map[i].flag) ignore |= map[i].ignore;
    if (ignore && !WinHttpSetOption(req, WINHTTP_OPTION_SECURITY_FLAGS, &ignore, sizeof(ignore))) return FALSE;
    if ((flags & BG_SSL_ENABLE_CRL_CHECK) &&
        !WinHttpSetOption(req, WINHTTP_OPTION_ENABLE_FEATURE, &feature, sizeof(feature))) return FALSE;

    if (flags & BG_HTTP_REDIRECT_POLICY_DISALLOW) policy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    else if (flags & BG_HTTP_REDIRECT_POLICY_ALLOW_HTTPS_TO_HTTP) policy = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    else policy = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    return WinHttpSetOption(req, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy));
}

/* The job asked to be told where the file really is. The next request goes there at once. */
static void set_remote_name(BackgroundCopyFileImpl *file, HINTERNET req)
{
    BackgroundCopyJobImpl *job = file->owner;
    WCHAR *url;

    if (!(url = get_request_url(req))) return;
    if (FAILED(check_remote_name(url)))
    {
        WARN("%s is no name for a file\n", debugstr_w(url));
        free(url);
        return;
    }
    TRACE("%s -> %s\n", debugstr_w(file->info.RemoteName), debugstr_w(url));
    EnterCriticalSection(&job->cs);
    free(file->info.RemoteName);
    file->info.RemoteName = url;
    save_job(job);
    LeaveCriticalSection(&job->cs);
}

#define MAX_CREDENTIALS 10 /* for a server that asks at every address it sends us to */

/* Until the answer is there. The caller closes the connection, also after an error. */
static HRESULT send_request(BackgroundCopyFileImpl *file, const WCHAR *verb, struct connection *conn, DWORD *status)
{
    BackgroundCopyJobImpl *job = file->owner;
    ULONG flags = job->http_options.flags;
    BOOL tried[2] = {FALSE};
    unsigned int i;
    struct request *request;
    WCHAR host[MAX_PATH];
    URL_COMPONENTSW uc;
    DWORD size;
    HRESULT hr;

    memset(conn, 0, sizeof(*conn));
    memset(&uc, 0, sizeof(uc));
    uc.dwStructSize      = sizeof(uc);
    uc.lpszHostName      = host;
    uc.dwHostNameLength  = ARRAY_SIZE(host);
    uc.dwUrlPathLength   = ~0u;
    if (!WinHttpCrackUrl(file->info.RemoteName, 0, 0, &uc)) return set_last_error(file, BG_ERROR_CONTEXT_REMOTE_FILE);

    if (!(request = calloc(1, sizeof(*request))) || !(request->wait = CreateEventW(NULL, FALSE, FALSE, NULL)))
    {
        free(request);
        return set_error(file, BG_ERROR_CONTEXT_GENERAL_TRANSPORT, E_OUTOFMEMORY);
    }
    request->ref = 1;
    conn->request = request;

    if (!(conn->ses = WinHttpOpen(NULL, 0, NULL, NULL, WINHTTP_FLAG_ASYNC))) goto failed;
    WinHttpSetStatusCallback(conn->ses, progress_callback_http,
                             WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS | WINHTTP_CALLBACK_FLAG_SECURE_FAILURE |
                             WINHTTP_CALLBACK_FLAG_REDIRECT | WINHTTP_CALLBACK_FLAG_HANDLES, 0);
    if (!(conn->con = WinHttpConnect(conn->ses, uc.lpszHostName, uc.nPort, 0))) goto failed;
    if (!(conn->req = WinHttpOpenRequest(conn->con, verb, uc.lpszUrlPath, NULL, NULL, NULL,
                                         uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0))) goto failed;
    /* a second reference, which goes when the request is closed */
    if (!WinHttpSetOption(conn->req, WINHTTP_OPTION_CONTEXT_VALUE, &request, sizeof(request))) goto failed;
    InterlockedIncrement(&request->ref);
    if (!set_security_options(conn->req, flags)) goto failed;
    /* the bytes of the file, which are counted */
    if (!WinHttpAddRequestHeaders(conn->req, L"Accept-Encoding: identity\r\n", ~0u, WINHTTP_ADDREQ_FLAG_ADD)) goto failed;
    if (!wcscmp(verb, L"GET") && !add_conditions(file, conn->req)) goto failed;

    for (i = 0;; i++)
    {
        BOOL proxy;

        request->redirected = FALSE;
        if (!send_request_headers(conn->req, job, request)) goto failed;
        if ((hr = wait_for_completion(file, request)) != S_OK) return hr;
        if (!WinHttpReceiveResponse(conn->req, NULL)) goto failed;
        hr = wait_for_completion(file, request);
        if (hr != S_FALSE && request->redirected && (flags & BG_HTTP_REDIRECT_POLICY_ALLOW_REPORT)) set_remote_name(file, conn->req);
        if (hr != S_OK) return hr;

        size = sizeof(*status);
        if (!WinHttpQueryHeaders(conn->req, WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER, NULL, status, &size, NULL))
            goto failed;
        if (*status != HTTP_STATUS_DENIED && *status != HTTP_STATUS_PROXY_AUTH_REQ) return S_OK;

        /* the same ones are no better the second time, but may be good for the server of a redirect */
        proxy = *status == HTTP_STATUS_PROXY_AUTH_REQ;
        if (request->redirected) tried[0] = FALSE;
        if (tried[proxy] || i == MAX_CREDENTIALS || !add_credentials(conn->req, job, *status)) return S_OK;
        tried[proxy] = TRUE;
    }
failed:
    return set_last_error(file, BG_ERROR_CONTEXT_GENERAL_TRANSPORT);
}

/* whatever else than the file the server sends */
static HRESULT set_status_error(BackgroundCopyFileImpl *file, DWORD status)
{
    return set_error(file, BG_ERROR_CONTEXT_REMOTE_FILE, status == HTTP_STATUS_BAD_RANGE ?
                     BG_E_INVALID_SERVER_RESPONSE : MAKE_HRESULT(SEVERITY_ERROR, FACILITY_HTTP, status));
}

/* A server can't name the size that stands for an unknown one here. */
static BOOL get_content_length(HINTERNET req, UINT64 *len)
{
    DWORD size = sizeof(*len);
    return WinHttpQueryHeaders(req, WINHTTP_QUERY_CONTENT_LENGTH|WINHTTP_QUERY_FLAG_NUMBER64, NULL, len, &size, NULL) &&
           *len != BG_SIZE_UNKNOWN;
}

static BOOL get_last_modified(HINTERNET req, FILETIME *time)
{
    SYSTEMTIME st;
    DWORD size = sizeof(st);

    memset(time, 0, sizeof(*time));
    return WinHttpQueryHeaders(req, WINHTTP_QUERY_LAST_MODIFIED|WINHTTP_QUERY_FLAG_SYSTEMTIME, NULL, &st, &size, NULL) &&
           SystemTimeToFileTime(&st, time);
}

/* The size and the time of the file. Windows wants the size of a file before it gets it, and programs know its errors. */
static HRESULT query_file_http(BackgroundCopyFileImpl *file)
{
    struct connection conn;
    FILETIME modified;
    DWORD status;
    UINT64 size;
    HRESULT hr;

    if ((hr = send_request(file, L"HEAD", &conn, &status)) == S_OK)
    {
        if (status != HTTP_STATUS_OK) hr = set_status_error(file, status);
        else
        {
            file->no_size = !get_content_length(conn.req, &size);
            get_last_modified(conn.req, &modified);
            set_file_size(file, file->no_size ? BG_SIZE_UNKNOWN : size, &modified);
        }
    }
    close_connection(&conn);
    return hr;
}

enum answer
{
    ANSWER_FILE,        /* the whole file follows */
    ANSWER_REST,        /* what was asked for follows */
    ANSWER_RESTART,     /* this server cannot go on */
    ANSWER_CHANGED,     /* another file than the one whose size we have */
    ANSWER_ERROR,
};

/* The next attempt begins with HEAD again. */
static enum answer set_no_size_error(BackgroundCopyFileImpl *file, HRESULT *hr)
{
    file->no_size = FALSE;
    *hr = set_error(file, BG_ERROR_CONTEXT_REMOTE_FILE, BG_E_MISSING_FILE_SIZE);
    return ANSWER_ERROR;
}

/* A part of a file is good only when it is the one that was asked for, or, when none was, the whole file. */
static enum answer check_answer(BackgroundCopyFileImpl *file, HINTERNET req, DWORD status, HRESULT *hr)
{
    UINT64 pos = file->fileProgress.BytesTransferred, first, last, total;
    WCHAR range[80];
    FILETIME time;
    DWORD size = sizeof(range);

    if (status == HTTP_STATUS_PRECOND_FAILED) return ANSWER_CHANGED;
    if (status == HTTP_STATUS_OK)
    {
        set_file_position(file, 0);
        /* the size and the time of now, if they are others */
        if (!get_content_length(req, &total)) total = file->fileProgress.BytesTotal;
        if (total == BG_SIZE_UNKNOWN) return set_no_size_error(file, hr);
        if (!get_last_modified(req, &time)) time = file->modified;
        set_file_size(file, total, &time);
        return ANSWER_FILE;
    }
    if (status == HTTP_STATUS_BAD_RANGE && pos) return ANSWER_CHANGED;
    if (status == HTTP_STATUS_BAD_RANGE && file->fileProgress.BytesTotal == BG_SIZE_UNKNOWN) return set_no_size_error(file, hr);
    if (status != HTTP_STATUS_PARTIAL_CONTENT)
    {
        *hr = set_status_error(file, status);
        return ANSWER_ERROR;
    }

    if (!WinHttpQueryHeaders(req, WINHTTP_QUERY_CONTENT_RANGE, NULL, range, &size, NULL))
    {
        if (pos) return ANSWER_RESTART;
        *hr = set_error(file, BG_ERROR_CONTEXT_REMOTE_FILE, BG_E_INSUFFICIENT_RANGE_SUPPORT);
        return ANSWER_ERROR;
    }
    if (swscanf(range, L"bytes %I64u-%I64u/%I64u", &first, &last, &total) != 3 || total == BG_SIZE_UNKNOWN)
        first = last = total = 0;
    else if (file->fileProgress.BytesTotal == BG_SIZE_UNKNOWN && !first && last + 1 == MAX_FIRST_RANGE && total > MAX_FIRST_RANGE)
    {
        /* the file is larger than what was asked for, but now the size is known */
        set_file_size(file, total, &file->modified);
        return ANSWER_RESTART;
    }
    if (total && first == pos && last + 1 == total)
    {
        /* a server that does not know the condition */
        if (pos && get_last_modified(req, &time) && CompareFileTime(&time, &file->modified)) return ANSWER_CHANGED;
        if (total == file->fileProgress.BytesTotal) return pos ? ANSWER_REST : ANSWER_FILE;
        if (pos) return ANSWER_CHANGED;
        set_file_size(file, total, &file->modified);
        return ANSWER_FILE;
    }
    if (pos) return ANSWER_RESTART;
    *hr = set_error(file, BG_ERROR_CONTEXT_REMOTE_FILE, BG_E_INVALID_SERVER_RESPONSE);
    return ANSWER_ERROR;
}

static HRESULT read_content(BackgroundCopyFileImpl *file, struct connection *conn, HANDLE handle)
{
    struct request *request = conn->request;
    HRESULT hr;

    for (;;)
    {
        request->read_size = 0;
        if (!WinHttpReadData(conn->req, request->buf, sizeof(request->buf), NULL))
            return set_last_error(file, BG_ERROR_CONTEXT_REMOTE_FILE);
        if ((hr = wait_for_completion(file, request)) != S_OK) return hr;
        if (!request->read_size) return S_OK;
        if (FAILED(hr = write_content(file, handle, request->buf, request->read_size))) return hr;
    }
}

static HRESULT transfer_file_http(BackgroundCopyFileImpl *file)
{
    unsigned int changes = 0;
    BOOL restarted = FALSE;
    struct connection conn;
    enum answer answer;
    HANDLE handle;
    DWORD status;
    HRESULT hr;

    for (;;)
    {
        /* nothing tells whether the file is still the same */
        if (!file->modified.dwLowDateTime && !file->modified.dwHighDateTime) set_file_position(file, 0);

        if (FAILED(hr = open_temp_file(file, &handle))) return set_error(file, BG_ERROR_CONTEXT_LOCAL_FILE, hr);
        set_file_position(file, file->temp_pos);
        if (file->temp_pos && file->temp_pos == file->fileProgress.BytesTotal)
        {
            hr = finish_content(file, handle);
            keep_content(file, handle);
            CloseHandle(handle);
            return hr;
        }

        answer = ANSWER_ERROR;
        if ((hr = send_request(file, L"GET", &conn, &status)) == S_OK) answer = check_answer(file, conn.req, status, &hr);
        if (answer == ANSWER_FILE || answer == ANSWER_REST)
        {
            transitionJobState(file->owner, BG_JOB_STATE_CONNECTING, BG_JOB_STATE_TRANSFERRING);
            if (answer == ANSWER_FILE)
            {
                set_file_position(file, 0);
                if (FAILED(hr = set_temp_file_size(handle, file->fileProgress.BytesTotal)))
                    set_error(file, BG_ERROR_CONTEXT_LOCAL_FILE, hr);
            }
            if (hr == S_OK) hr = read_content(file, &conn, handle);
            if (hr == S_OK) hr = finish_content(file, handle);
            keep_content(file, handle);
        }
        close_connection(&conn);
        CloseHandle(handle);

        switch (answer)
        {
        case ANSWER_RESTART:
            set_file_position(file, 0);
            if (restarted) return set_error(file, BG_ERROR_CONTEXT_REMOTE_FILE, BG_E_INVALID_SERVER_RESPONSE);
            restarted = TRUE;
            break;

        case ANSWER_CHANGED:
            set_file_position(file, 0);
            if (++changes == 6)
            {
                file->owner->attempts = 4; /* these were enough */
                return set_error(file, BG_ERROR_CONTEXT_LOCAL_FILE, E_SOURCE_CHANGED);
            }
            if ((hr = query_file_http(file)) != S_OK) return hr;
            restarted = FALSE; /* it's another file */
            break;

        default:
            return hr;
        }
    }
}

static HRESULT open_source(BackgroundCopyFileImpl *file, HANDLE *source, BY_HANDLE_FILE_INFORMATION *info)
{
    HRESULT hr;

    if (FAILED(hr = open_source_file(file, source))) return set_error(file, BG_ERROR_CONTEXT_LOCAL_FILE, hr);
    if (GetFileInformationByHandle(*source, info)) return S_OK;
    hr = set_last_error(file, BG_ERROR_CONTEXT_LOCAL_FILE);
    CloseHandle(*source);
    return hr;
}

static void set_source_info(BackgroundCopyFileImpl *file, const BY_HANDLE_FILE_INFORMATION *info)
{
    file->attributes = info->dwFileAttributes & (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM);
    set_file_size(file, ((UINT64)info->nFileSizeHigh << 32) | info->nFileSizeLow, &info->ftLastWriteTime);
}

static HRESULT query_file_local(BackgroundCopyFileImpl *file)
{
    BY_HANDLE_FILE_INFORMATION info;
    HANDLE source;
    HRESULT hr;

    if (FAILED(hr = open_source(file, &source, &info))) return hr;
    set_source_info(file, &info);
    CloseHandle(source);
    return S_OK;
}

static HRESULT copy_content(BackgroundCopyFileImpl *file, HANDLE source, HANDLE handle)
{
    BackgroundCopyJobImpl *job = file->owner;
    LARGE_INTEGER pos;
    HRESULT hr = S_OK;
    DWORD size;
    char *buf;

    if (!(buf = malloc(LOCAL_BUFFER_SIZE))) return set_error(file, BG_ERROR_CONTEXT_LOCAL_FILE, E_OUTOFMEMORY);
    pos.QuadPart = file->fileProgress.BytesTransferred;
    if (!SetFilePointerEx(source, pos, NULL, FILE_BEGIN)) hr = set_last_error(file, BG_ERROR_CONTEXT_LOCAL_FILE);
    while (hr == S_OK)
    {
        if (job->state != BG_JOB_STATE_TRANSFERRING) hr = S_FALSE;
        else if (!WaitForSingleObject(stop_event, 0))
        {
            leave_job(job);
            hr = S_FALSE;
        }
        else if (!ReadFile(source, buf, LOCAL_BUFFER_SIZE, &size, NULL)) hr = set_last_error(file, BG_ERROR_CONTEXT_LOCAL_FILE);
        else if (!size) break;
        else hr = write_content(file, handle, buf, size);
    }
    free(buf);
    return hr;
}

static HRESULT transfer_file_local(BackgroundCopyFileImpl *file)
{
    BY_HANDLE_FILE_INFORMATION info;
    HANDLE source, handle;
    HRESULT hr;

    transitionJobState(file->owner, BG_JOB_STATE_CONNECTING, BG_JOB_STATE_TRANSFERRING);

    if (FAILED(hr = open_source(file, &source, &info))) return hr;
    if (CompareFileTime(&info.ftLastWriteTime, &file->modified) ||
        (((UINT64)info.nFileSizeHigh << 32) | info.nFileSizeLow) != file->fileProgress.BytesTotal) set_file_position(file, 0);
    set_source_info(file, &info);

    if (FAILED(hr = open_temp_file(file, &handle))) set_error(file, BG_ERROR_CONTEXT_LOCAL_FILE, hr);
    else
    {
        set_file_position(file, file->temp_pos);
        if (!file->temp_pos && FAILED(hr = set_temp_file_size(handle, file->fileProgress.BytesTotal)))
            set_error(file, BG_ERROR_CONTEXT_LOCAL_FILE, hr);
        if (hr == S_OK) hr = copy_content(file, source, handle);
        if (hr == S_OK) hr = finish_content(file, handle);
        keep_content(file, handle);
        CloseHandle(handle);
    }
    CloseHandle(source);
    return hr;
}

/* The size of the source. The job must be the worker's, here and below. */
HRESULT query_file(BackgroundCopyFileImpl *file)
{
    TRACE("%s\n", debugstr_w(file->info.RemoteName));

    return is_http_url(file->info.RemoteName) ? query_file_http(file) : query_file_local(file);
}

/* When the file does not arrive, the error is set, and the state is the caller's to change. The temporary file stays, and the next
 * attempt goes on where this one has ended; Cancel and Complete delete it. */
HRESULT transfer_file(BackgroundCopyFileImpl *file)
{
    TRACE("%s -> %s -> %s, from %I64u of %I64u\n", debugstr_w(file->info.RemoteName), debugstr_w(file->temp_name),
          debugstr_w(file->target), file->fileProgress.BytesTransferred, file->fileProgress.BytesTotal);

    return is_http_url(file->info.RemoteName) ? transfer_file_http(file) : transfer_file_local(file);
}

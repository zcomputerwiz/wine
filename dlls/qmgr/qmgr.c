/*
 * Queue Manager (BITS) core functions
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

#include "qmgr.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(qmgr);

BackgroundCopyManagerImpl globalMgr;

static HRESULT WINAPI BackgroundCopyManager_QueryInterface(IBackgroundCopyManager *iface,
        REFIID riid, void **ppv)
{
    TRACE("(%s, %p)\n", debugstr_guid(riid), ppv);

    if (IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IBackgroundCopyManager))
    {
        *ppv = iface;
        IBackgroundCopyManager_AddRef(iface);
        return S_OK;
    }

    *ppv = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI BackgroundCopyManager_AddRef(IBackgroundCopyManager *iface)
{
    return 2;
}

static ULONG WINAPI BackgroundCopyManager_Release(IBackgroundCopyManager *iface)
{
    return 1;
}

/*** IBackgroundCopyManager interface methods ***/

static HRESULT WINAPI BackgroundCopyManager_CreateJob(IBackgroundCopyManager *iface,
        LPCWSTR DisplayName, BG_JOB_TYPE Type, GUID *pJobId, IBackgroundCopyJob **ppJob)
{
    BackgroundCopyJobImpl *job;
    HRESULT hres;

    TRACE("(%s %d %p %p)\n", debugstr_w(DisplayName), Type, pJobId, ppJob);

    /* Uploads are not implemented. The same error as for a type that does not exist. */
    if (Type != BG_JOB_TYPE_DOWNLOAD)
    {
        FIXME("type %d is not supported\n", Type);
        return E_NOTIMPL;
    }

    hres = BackgroundCopyJobConstructor(DisplayName, Type, pJobId, &job);
    if (FAILED(hres))
        return hres;

    /* Add a reference to the job to job list */
    *ppJob = (IBackgroundCopyJob *)&job->IBackgroundCopyJob4_iface;
    IBackgroundCopyJob_AddRef(*ppJob);
    EnterCriticalSection(&globalMgr.cs);
    list_add_head(&globalMgr.jobs, &job->entryFromQmgr);
    LeaveCriticalSection(&globalMgr.cs);
    save_job(job);
    SetEvent(globalMgr.jobEvent);
    return S_OK;
}

static HRESULT WINAPI BackgroundCopyManager_GetJob(IBackgroundCopyManager *iface,
        REFGUID jobID, IBackgroundCopyJob **job)
{
    BackgroundCopyManagerImpl *qmgr = &globalMgr;
    HRESULT hr = BG_E_NOT_FOUND;
    BackgroundCopyJobImpl *cur;

    TRACE("(%s %p)\n", debugstr_guid(jobID), job);

    if (!job || !jobID) return E_INVALIDARG;

    *job = NULL;

    EnterCriticalSection(&qmgr->cs);

    LIST_FOR_EACH_ENTRY(cur, &qmgr->jobs, BackgroundCopyJobImpl, entryFromQmgr)
    {
        if (IsEqualGUID(&cur->jobId, jobID))
        {
            *job = (IBackgroundCopyJob *)&cur->IBackgroundCopyJob4_iface;
            IBackgroundCopyJob_AddRef(*job);
            hr = S_OK;
            break;
        }
    }

    LeaveCriticalSection(&qmgr->cs);

    return hr;
}

static HRESULT WINAPI BackgroundCopyManager_EnumJobs(IBackgroundCopyManager *iface,
        DWORD flags, IEnumBackgroundCopyJobs **ppEnum)
{
    TRACE("(0x%lx %p)\n", flags, ppEnum);
    return enum_copy_job_create(&globalMgr, ppEnum);
}

static HRESULT WINAPI BackgroundCopyManager_GetErrorDescription(IBackgroundCopyManager *iface,
        HRESULT hr, DWORD langid, LPWSTR *error_description)
{
    FIXME("(0x%08lx 0x%lx %p): stub\n", hr, langid, error_description);
    return E_NOTIMPL;
}

static const IBackgroundCopyManagerVtbl BackgroundCopyManagerVtbl =
{
    BackgroundCopyManager_QueryInterface,
    BackgroundCopyManager_AddRef,
    BackgroundCopyManager_Release,
    BackgroundCopyManager_CreateJob,
    BackgroundCopyManager_GetJob,
    BackgroundCopyManager_EnumJobs,
    BackgroundCopyManager_GetErrorDescription
};

BackgroundCopyManagerImpl globalMgr = {
    { &BackgroundCopyManagerVtbl },
    { NULL, -1, 0, 0, 0, 0 },
    NULL,
    LIST_INIT(globalMgr.jobs)
};

/* Constructor for instances of background copy manager */
HRESULT BackgroundCopyManagerConstructor(LPVOID *ppObj)
{
    TRACE("(%p)\n", ppObj);
    *ppObj = &globalMgr;
    return S_OK;
}

/* Seconds without a change, after which a job is given up. */
static DWORD get_inactivity_timeout(void)
{
    DWORD timeout, size = sizeof(timeout);

    if (!RegGetValueW(HKEY_LOCAL_MACHINE, L"Software\\Policies\\Microsoft\\Windows\\BITS", L"JobInactivityTimeout",
                      RRF_RT_REG_DWORD, NULL, &timeout, &size)) return timeout;
    return 90 * 24 * 60 * 60;
}

static BOOL is_inactive(const BackgroundCopyJobImpl *job, DWORD timeout)
{
    ULARGE_INTEGER now, modified;
    FILETIME time;

    GetSystemTimeAsFileTime(&time);
    now.u.LowPart = time.dwLowDateTime;
    now.u.HighPart = time.dwHighDateTime;
    modified.u.LowPart = job->times.ModificationTime.dwLowDateTime;
    modified.u.HighPart = job->times.ModificationTime.dwHighDateTime;
    return now.QuadPart > modified.QuadPart && (now.QuadPart - modified.QuadPart) / 10000000 >= timeout;
}

enum work
{
    WORK_NONE,
    WORK_TRANSFER,
    WORK_RETRY,
    WORK_GIVE_UP,
};

/* What is to do for the job, when nobody else is at it? With the lock of the manager. */
static enum work get_work(BackgroundCopyJobImpl *job, DWORD timeout, DWORD *wait)
{
    if (is_inactive(job, timeout)) return WORK_GIVE_UP;
    *wait = min(*wait, 60 * 60 * 1000); /* to look for these again */

    switch (job->state)
    {
    case BG_JOB_STATE_QUEUED:
        return WORK_TRANSFER;

    case BG_JOB_STATE_TRANSIENT_ERROR:
        return get_retry_time(job, wait) ? WORK_RETRY : WORK_NONE;

    case BG_JOB_STATE_CONNECTING:
    case BG_JOB_STATE_TRANSFERRING:
        ERR("Invalid state for job %p: %d\n", job, job->state);
        return WORK_NONE;

    default:
        return WORK_NONE;
    }
}

/* The service ends. Jobs of the store go on when it starts again. The files of others would stay for ever. */
static void leave_jobs(void)
{
    BackgroundCopyJobImpl *job, *next;

    if (is_store_open())
    {
        if (list_empty(&globalMgr.jobs)) set_start_type(FALSE);
        return;
    }
    LIST_FOR_EACH_ENTRY_SAFE(job, next, &globalMgr.jobs, BackgroundCopyJobImpl, entryFromQmgr)
    {
        IBackgroundCopyJob4_Cancel(&job->IBackgroundCopyJob4_iface);
        list_remove(&job->entryFromQmgr);
        IBackgroundCopyJob4_Release(&job->IBackgroundCopyJob4_iface);
    }
}

/* Only this thread takes jobs from the list, so the one that it works on stays there. */
DWORD WINAPI fileTransfer(void *param)
{
    HANDLE events[2] = {stop_event, globalMgr.jobEvent};
    DWORD wait = 0, timeout = get_inactivity_timeout(), ret;
    BOOL starts_with_system = FALSE, first = TRUE, have_jobs;
    BackgroundCopyJobImpl *job, *next, *current;
    struct list finished;
    enum work work;

    for (;;)
    {
        if ((ret = WaitForMultipleObjects(2, events, FALSE, wait)) == WAIT_OBJECT_0)
        {
            leave_jobs();
            return 0;
        }

        list_init(&finished);
        current = NULL;
        work = WORK_NONE;
        wait = INFINITE;

        EnterCriticalSection(&globalMgr.cs);
        LIST_FOR_EACH_ENTRY_SAFE(job, next, &globalMgr.jobs, BackgroundCopyJobImpl, entryFromQmgr)
        {
            if (job->state == BG_JOB_STATE_ACKNOWLEDGED || job->state == BG_JOB_STATE_CANCELLED)
            {
                list_remove(&job->entryFromQmgr);
                list_add_tail(&finished, &job->entryFromQmgr);
            }
            else if (!current && (work = get_work(job, timeout, &wait)) != WORK_NONE) current = job;
        }
        have_jobs = !list_empty(&globalMgr.jobs);
        if (!current) ResetEvent(globalMgr.jobEvent);
        LeaveCriticalSection(&globalMgr.cs);

        /* without the lock: the last reference takes that of the client's callback along, which is a call to the client */
        LIST_FOR_EACH_ENTRY_SAFE(job, next, &finished, BackgroundCopyJobImpl, entryFromQmgr)
        {
            list_remove(&job->entryFromQmgr);
            IBackgroundCopyJob4_Release(&job->IBackgroundCopyJob4_iface);
        }

        /* Back only after a minute without jobs, for the programs that make one after the other. */
        if (have_jobs != starts_with_system || first)
        {
            if (have_jobs || first || ret == WAIT_TIMEOUT)
            {
                set_start_type(have_jobs);
                starts_with_system = have_jobs;
                first = FALSE;
            }
            else wait = 60 * 1000;
        }

        switch (work)
        {
        case WORK_TRANSFER:
            processJob(current);
            break;
        case WORK_RETRY:
            retryJob(current);
            break;
        case WORK_GIVE_UP:
            WARN("job %s had no activity for too long\n", debugstr_guid(&current->jobId));
            IBackgroundCopyJob4_Cancel(&current->IBackgroundCopyJob4_iface);
            break;
        case WORK_NONE:
            continue;
        }
        wait = 0; /* there may be more to do */
    }
}

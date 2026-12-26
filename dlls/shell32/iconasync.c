/*
 * Asynchronous shell icon queue for folder views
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
#include <stdlib.h>
#include <string.h>

#define COBJMACROS

#include "windef.h"
#include "winbase.h"
#include "winreg.h"
#include "wingdi.h"
#include "winuser.h"
#include "objbase.h"
#include "shlobj.h"
#include "shlwapi.h"
#include "commoncontrols.h"
#include "wine/debug.h"
#include "wine/list.h"

#include "pidl.h"
#include "shell32_main.h"
#include "shresdef.h"

WINE_DEFAULT_DEBUG_CHANNEL(shell);

#define ICON_ASYNC_MAX_WORKERS 4
#define ICON_ASYNC_IDLE_MS     30000
#define ICON_PLACE_LATE_MS     2000
#define ICON_VIEW_BUCKETS      256
#define ICON_LIST_COUNT        (SHIL_LAST + 1)

struct icon_async_result
{
    struct list entry;
    UINT64 gen;
    UINT64 item_id;
    LPITEMIDLIST item_pidl;
    WCHAR icon_file[MAX_PATH];
    INT icon_idx;
    DWORD made_flags;
    HICON hicons[ICON_LIST_COUNT];
    BOOL ok;
};

struct icon_async_client
{
    LONG ref;
    UINT64 view_id;
    UINT64 gen;              /* guarded by pool_cs */
    HWND hwnd;
    UINT msg;
    BOOL active;             /* guarded by pool_cs */
    BOOL msg_pending;        /* guarded by pool_cs: notify message posted, not yet drained */
    struct list results;     /* guarded by pool_cs: queued icon_async_result entries */
};

struct icon_async_job
{
    struct list entry;
    struct icon_async_client *client;
    UINT64 gen;
    UINT64 item_id;
    LPITEMIDLIST item_pidl;
    LPITEMIDLIST abs_pidl;
    UINT gil_flags;
    WCHAR place[MAX_PATH];
    BOOL is_shortcut;
    BOOL extract_only;       /* icon location already known (or shortcut phase 2) */
    WCHAR icon_file[MAX_PATH];
    INT icon_idx;
    LPITEMIDLIST target_pidl;
    WCHAR *target_path;      /* of a shortcut without an item list */
};

struct place_state
{
    struct list entry;
    WCHAR key[MAX_PATH];
    int running;
    int in_flight_slots;
    ULONGLONG start_times[ICON_ASYNC_MAX_WORKERS];
    BOOL ever_answered;
    BOOL is_late;
};

/* Process-wide fixed worker pool */
static CRITICAL_SECTION pool_cs;
static CRITICAL_SECTION_DEBUG pool_cs_debug =
{
    0, 0, &pool_cs,
    { &pool_cs_debug.ProcessLocksList, &pool_cs_debug.ProcessLocksList },
      0, 0, { (DWORD_PTR)(__FILE__ ": icon_async_pool_cs") }
};
static CRITICAL_SECTION pool_cs = { &pool_cs_debug, -1, 0, 0, 0, 0 };
static CONDITION_VARIABLE pool_cv = CONDITION_VARIABLE_INIT;
static struct list job_queue = LIST_INIT(job_queue);
static struct list places = LIST_INIT(places);
static int worker_count;
static int idle_workers;
static LONG64 next_view_id;

/* Per-view item icon state (UI thread only) */
struct icon_view_entry
{
    struct icon_view_entry *next_pidl;
    struct icon_view_entry *next_id;
    LPCITEMIDLIST pidl_ptr;
    LPITEMIDLIST pidl_copy;
    UINT64 item_id;
    int icon_index;
    int general_index;       /* when the answer is that the item has no picture of its own */
    BOOL pending;
    BOOL ask_again;          /* the item has changed: icon_index stays until the new answer is there */
};

struct icon_async_view
{
    struct icon_async_client *client;
    LPITEMIDLIST folder_pidl;
    UINT64 next_item_id;
    struct icon_view_entry *by_pidl[ICON_VIEW_BUCKETS];
    struct icon_view_entry *by_id[ICON_VIEW_BUCKETS];
};

static inline unsigned int hash_ptr(const void *p)
{
    ULONG_PTR v = (ULONG_PTR)p;
    return (unsigned int)(((v >> 4) ^ (v >> 12)) & (ICON_VIEW_BUCKETS - 1));
}

static inline unsigned int hash_u64(UINT64 v)
{
    return (unsigned int)((v ^ (v >> 8) ^ (v >> 16)) & (ICON_VIEW_BUCKETS - 1));
}

static void client_addref(struct icon_async_client *c)
{
    InterlockedIncrement(&c->ref);
}

static void client_release(struct icon_async_client *c)
{
    if (!InterlockedDecrement(&c->ref))
        free(c);
}

static void free_job(struct icon_async_job *job)
{
    if (!job) return;
    if (job->client) client_release(job->client);
    ILFree(job->item_pidl);
    ILFree(job->abs_pidl);
    ILFree(job->target_pidl);
    free(job->target_path);
    free(job);
}

static void free_result(struct icon_async_result *res)
{
    unsigned int i;
    if (!res) return;
    for (i = 0; i < ARRAY_SIZE(res->hicons); i++)
        if (res->hicons[i]) DestroyIcon(res->hicons[i]);
    ILFree(res->item_pidl);
    free(res);
}

static void drain_result_list(struct list *head)
{
    struct icon_async_result *res, *next;
    LIST_FOR_EACH_ENTRY_SAFE(res, next, head, struct icon_async_result, entry)
    {
        list_remove(&res->entry);
        free_result(res);
    }
}

/* Place key matching the desktop queue:
 * - \\server\share (or \\?\UNC\server\share) -> \\server: a server that is gone is gone with all its shares
 * - C:\ or Z:\ -> drive + first two directory components (lowercased)
 * - any other drive X:\ -> "x:"
 * - fallback -> "local" */
static void get_place(const WCHAR *path, WCHAR *out, size_t cch)
{
    const WCHAR *p = path;
    size_t i = 0;

    if (!cch) return;
    out[0] = 0;
    if (!path || !path[0])
    {
        lstrcpynW(out, L"local", cch);
        return;
    }

    if (p[0] == '\\' && p[1] == '\\' && p[2] == '?' && p[3] == '\\')
    {
        p += 4;
        if (!wcsnicmp(p, L"UNC\\", 4))
        {
            const WCHAR *srv = p + 4;
            if (cch < 3) return;
            out[i++] = '\\';
            out[i++] = '\\';
            while (*srv && *srv != '\\' && i + 1 < cch)
                out[i++] = towlower(*srv++);
            out[i] = 0;
            return;
        }
    }

    if (p[0] == '\\' && p[1] == '\\')
    {
        out[i++] = '\\';
        out[i++] = '\\';
        p += 2;
        while (*p && *p != '\\' && i + 1 < cch)
            out[i++] = towlower(*p++);
        out[i] = 0;
        return;
    }

    if (p[0] && p[1] == ':')
    {
        WCHAR drive = towlower(p[0]);
        if (cch < 3) return;
        out[i++] = drive;
        out[i++] = ':';
        if ((drive == 'c' || drive == 'z') && (p[2] == '\\' || p[2] == '/'))
        {
            const WCHAR *q = p + 3;
            int comps = 0;
            while (*q && comps < 2 && i + 1 < cch)
            {
                const WCHAR *start = q, *sep = q;
                while (*sep && *sep != '\\' && *sep != '/') sep++;
                if (sep == start) { q = sep + (*sep ? 1 : 0); continue; }
                /* Only include directory components (skip trailing file name). */
                if (!*sep) break;
                out[i++] = '\\';
                while (start < sep && i + 1 < cch)
                    out[i++] = towlower(*start++);
                comps++;
                q = sep + 1;
            }
        }
        out[i] = 0;
        return;
    }

    lstrcpynW(out, L"local", cch);
}

static struct place_state *find_place_locked(const WCHAR *key)
{
    struct place_state *p;
    LIST_FOR_EACH_ENTRY(p, &places, struct place_state, entry)
        if (!wcscmp(p->key, key)) return p;
    return NULL;
}

static BOOL place_can_run_locked(struct place_state *p, ULONGLONG now)
{
    int i, max_allowed;

    if (!p || p->running == 0) return TRUE;
    if (p->is_late) return FALSE;
    for (i = 0; i < p->in_flight_slots; i++)
    {
        if (p->start_times[i] && now - p->start_times[i] > ICON_PLACE_LATE_MS)
        {
            p->is_late = TRUE;
            return FALSE;
        }
    }
    max_allowed = p->ever_answered ? 2 : 1;
    return p->running < max_allowed;
}

static struct place_state *place_try_acquire_locked(const WCHAR *key, int *slot_out)
{
    struct place_state *p = find_place_locked(key);
    ULONGLONG now = GetTickCount64();
    int i;

    if (!p)
    {
        if (!(p = calloc(1, sizeof(*p)))) return NULL;
        lstrcpynW(p->key, key, ARRAY_SIZE(p->key));
        p->in_flight_slots = ICON_ASYNC_MAX_WORKERS;
        list_add_tail(&places, &p->entry);
    }
    else if (!place_can_run_locked(p, now))
    {
        return NULL;
    }

    for (i = 0; i < p->in_flight_slots; i++)
    {
        if (!p->start_times[i])
        {
            p->start_times[i] = now ? now : 1;
            p->running++;
            *slot_out = i;
            return p;
        }
    }
    return NULL;
}

static void place_release_locked(struct place_state *p, int slot)
{
    ULONGLONG elapsed;
    if (!p) return;
    elapsed = GetTickCount64() - p->start_times[slot];
    p->start_times[slot] = 0;
    p->running--;

    if (elapsed > ICON_PLACE_LATE_MS)
    {
        p->is_late = TRUE;
    }
    else
    {
        p->ever_answered = TRUE;
        if (p->running == 0) p->is_late = FALSE;
    }

    /* Keep state while active, late, or known-healthy (ever_answered). */
    if (p->running == 0 && !p->is_late && !p->ever_answered)
    {
        list_remove(&p->entry);
        free(p);
    }
}

static BOOL is_local_system_module(const WCHAR *sourcefile)
{
    const WCHAR *file;
    WCHAR dir[MAX_PATH], sysdir[MAX_PATH];

    if (!sourcefile || !sourcefile[0]) return FALSE;
    file = PathFindFileNameW(sourcefile);
    if (file == sourcefile) return TRUE;
    if (!wcsicmp(file, PathFindFileNameW(swShell32Name))) return TRUE;
    if (file - sourcefile <= 1) return FALSE;
    lstrcpynW(dir, sourcefile, min(ARRAY_SIZE(dir), (size_t)(file - sourcefile)));
    if (GetSystemDirectoryW(sysdir, ARRAY_SIZE(sysdir)) && !wcsicmp(dir, sysdir)) return TRUE;
    if (GetSystemWow64DirectoryW(sysdir, ARRAY_SIZE(sysdir)) && !wcsicmp(dir, sysdir)) return TRUE;
    return FALSE;
}

static BOOL has_extracticon_shellex(LPCITEMIDLIST pidl)
{
    char extA[32];
    WCHAR extW[32], subkey[128];
    DWORD size = 0;

    if (!_ILGetExtension(pidl, extA, ARRAY_SIZE(extA)) || !extA[0]) return FALSE;
    MultiByteToWideChar(CP_ACP, 0, extA, -1, extW, ARRAY_SIZE(extW));
    extW[ARRAY_SIZE(extW) - 1] = 0;

    swprintf(subkey, ARRAY_SIZE(subkey), L".%s\\ShellEx\\{000214eb-0000-0000-c000-000000000046}", extW);
    if (RegGetValueW(HKEY_CLASSES_ROOT, subkey, NULL, RRF_RT_REG_SZ, NULL, NULL, &size) == ERROR_SUCCESS)
        return TRUE;
    swprintf(subkey, ARRAY_SIZE(subkey), L".%s\\ShellEx\\{000214fa-0000-0000-c000-000000000046}", extW);
    if (RegGetValueW(HKEY_CLASSES_ROOT, subkey, NULL, RRF_RT_REG_SZ, NULL, NULL, &size) == ERROR_SUCCESS)
        return TRUE;
    return FALSE;
}

static int get_stock_icon_index(int res_id, DWORD gil_flags)
{
    int idx = SIC_GetIconIndex(swShell32Name, -res_id, gil_flags);
    return idx == INVALID_INDEX ? 0 : idx;
}

static void expand_path(const WCHAR *in, WCHAR *out, DWORD cch)
{
    if (!in || !in[0]) { out[0] = 0; return; }
    if (!ExpandEnvironmentStringsW(in, out, cch))
        lstrcpynW(out, in, cch);
}

static BOOL extract_location_to_result(const WCHAR *icon_file, INT icon_idx, UINT gil_flags,
                                       struct icon_async_result *res)
{
    WCHAR expanded[MAX_PATH];
    INT made;

    expand_path(icon_file, expanded, ARRAY_SIZE(expanded));
    if (!expanded[0]) return FALSE;

    TRACE("extract %s,%d flags=%#x\n", debugstr_w(expanded), icon_idx, gil_flags);
    if (SIC_LookupIconIndex(expanded, icon_idx, gil_flags) != INVALID_INDEX)
    {
        lstrcpynW(res->icon_file, expanded, ARRAY_SIZE(res->icon_file));
        res->icon_idx = icon_idx;
        res->made_flags = gil_flags;
        res->ok = TRUE;
        return TRUE;
    }

    made = SIC_ExtractIcons(expanded, icon_idx, gil_flags, res->hicons);
    if (made == -1) return FALSE;
    lstrcpynW(res->icon_file, expanded, ARRAY_SIZE(res->icon_file));
    res->icon_idx = icon_idx;
    res->made_flags = made;
    res->ok = TRUE;
    return TRUE;
}

static BOOL resolve_pidl_extract_icon(LPCITEMIDLIST abs_pidl, UINT gil_flags, struct icon_async_result *res)
{
    IShellFolder *parent = NULL;
    LPCITEMIDLIST child = NULL;
    IExtractIconW *ei = NULL;
    WCHAR icon_file[MAX_PATH] = {0};
    INT icon_idx = 0;
    UINT ei_flags = 0;
    BOOL ok = FALSE;

    if (!abs_pidl) return FALSE;
    if (SUCCEEDED(SHBindToParent(abs_pidl, &IID_IShellFolder, (void **)&parent, &child)))
    {
        if (SUCCEEDED(IShellFolder_GetUIObjectOf(parent, NULL, 1, &child, &IID_IExtractIconW, NULL, (void **)&ei)))
        {
            if (IExtractIconW_GetIconLocation(ei, 0, icon_file, ARRAY_SIZE(icon_file), &icon_idx, &ei_flags) == S_OK &&
                icon_file[0])
            {
                ok = extract_location_to_result(icon_file, icon_idx, gil_flags, res);
            }
            IExtractIconW_Release(ei);
        }
        IShellFolder_Release(parent);
    }
    return ok;
}

static void queue_result_to_client(struct icon_async_client *client, struct icon_async_result *res)
{
    BOOL keep = FALSE;

    EnterCriticalSection(&pool_cs);
    if (client->active && client->gen == res->gen)
    {
        list_add_tail(&client->results, &res->entry);
        keep = TRUE;
        /* if the window's message queue is full, they wait in the list for the message of the next one */
        if (!client->msg_pending && PostMessageW(client->hwnd, client->msg, 0, 0))
            client->msg_pending = TRUE;
    }
    LeaveCriticalSection(&pool_cs);

    if (!keep) free_result(res);
}

static struct icon_async_job *pick_next_job_locked(struct place_state **place_out, int *slot_out)
{
    struct icon_async_job *job;

    LIST_FOR_EACH_ENTRY(job, &job_queue, struct icon_async_job, entry)
    {
        struct place_state *p;
        int slot = 0;
        if ((p = place_try_acquire_locked(job->place, &slot)))
        {
            list_remove(&job->entry);
            *place_out = p;
            *slot_out = slot;
            return job;
        }
    }
    return NULL;
}

static void serve_queue_locked(void);

static DWORD WINAPI icon_async_worker(void *arg)
{
    HMODULE self = arg;
    HRESULT co_hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    MSG msg;

    for (;;)
    {
        struct icon_async_job *job = NULL;
        struct place_state *place = NULL;
        int slot = 0;
        struct icon_async_result *res = NULL;
        BOOL timed_out = FALSE;

        EnterCriticalSection(&pool_cs);
        for (;;)
        {
            job = pick_next_job_locked(&place, &slot);
            if (job)
            {
                /* idle_workers counted this thread while the window filled the queue: now that this job may
                 * hang, somebody else has to look at the rest */
                serve_queue_locked();
                break;
            }
            if (timed_out)
            {
                /* No runnable job after idle wait: exit atomically under pool_cs. */
                worker_count--;
                LeaveCriticalSection(&pool_cs);
                goto exit_thread;
            }
            idle_workers++;
            if (!SleepConditionVariableCS(&pool_cv, &pool_cs, ICON_ASYNC_IDLE_MS))
                timed_out = (GetLastError() == ERROR_TIMEOUT);
            idle_workers--;
        }
        LeaveCriticalSection(&pool_cs);

        /* Phase 1 for shortcuts: read only the .lnk under its source place gate,
         * release the source gate, then try-acquire the target/icon place gate. */
        if (job->is_shortcut && !job->extract_only)
        {
            IShellFolder *desktop = NULL;
            IShellLinkW *psl = NULL;
            WCHAR icon_file[MAX_PATH] = {0}, target_path[MAX_PATH] = {0}, target_place[MAX_PATH] = {0};
            INT icon_idx = 0;
            LPITEMIDLIST target_pidl = NULL;
            BOOL loaded = FALSE;

            if (SUCCEEDED(SHGetDesktopFolder(&desktop)))
            {
                if (SUCCEEDED(IShellFolder_GetUIObjectOf(desktop, NULL, 1, (LPCITEMIDLIST *)&job->abs_pidl,
                                                         &IID_IShellLinkW, NULL, (void **)&psl)))
                {
                    loaded = TRUE;
                    IShellLinkW_GetIconLocation(psl, icon_file, ARRAY_SIZE(icon_file), &icon_idx);
                    if (!icon_file[0])
                    {
                        char extension[MAX_PATH];

                        /* the path as the link has it: SHGetPathFromIDListW() would read the desktop.ini of the
                         * target's folder, while this thread still holds the place of the link */
                        IShellLinkW_GetIDList(psl, &target_pidl);
                        IShellLinkW_GetPath(psl, target_path, ARRAY_SIZE(target_path), NULL, SLGP_RAWPATH);
                        /* a shortcut to a shortcut is not followed, as in IExtractIconW::GetIconLocation */
                        if (target_pidl ? _ILGetExtension(target_pidl, extension, ARRAY_SIZE(extension)) &&
                                          !lstrcmpiA(extension, "lnk")
                                        : !wcsicmp(PathFindExtensionW(target_path), L".lnk"))
                        {
                            ILFree(target_pidl);
                            target_pidl = NULL;
                            target_path[0] = 0;
                        }
                    }
                    IShellLinkW_Release(psl);
                }
                IShellFolder_Release(desktop);
            }

            if (loaded && (icon_file[0] || target_path[0]))
            {
                WCHAR expanded[MAX_PATH];
                const WCHAR *key_path = icon_file[0] ? icon_file : target_path;
                expand_path(key_path, expanded, ARRAY_SIZE(expanded));
                if (!icon_file[0] && target_pidl && _ILIsFolder(ILFindLastID(target_pidl)))
                    PathAddBackslashW(expanded);
                get_place(expanded, target_place, ARRAY_SIZE(target_place));
                if (!icon_file[0] && !target_pidl) job->target_path = wcsdup(expanded);
            }
            else if (target_pidl) lstrcpyW(target_place, L"no path");

            if (loaded && target_place[0] && wcscmp(target_place, job->place) != 0)
            {
                struct place_state *tplace;
                int tslot = 0;

                lstrcpynW(job->icon_file, icon_file, ARRAY_SIZE(job->icon_file));
                job->icon_idx = icon_idx;
                job->target_pidl = target_pidl;
                target_pidl = NULL;
                lstrcpynW(job->place, target_place, ARRAY_SIZE(job->place));
                job->extract_only = TRUE;

                EnterCriticalSection(&pool_cs);
                place_release_locked(place, slot);
                place = NULL;
                tplace = place_try_acquire_locked(job->place, &tslot);
                if (!tplace)
                {
                    if (job->client->active && job->client->gen == job->gen)
                        list_add_tail(&job_queue, &job->entry);
                    else
                        free_job(job);
                    serve_queue_locked();
                    LeaveCriticalSection(&pool_cs);
                    goto drain_msgs;
                }
                place = tplace;
                slot = tslot;
                serve_queue_locked();
                LeaveCriticalSection(&pool_cs);
            }
            else if (loaded)
            {
                lstrcpynW(job->icon_file, icon_file, ARRAY_SIZE(job->icon_file));
                job->icon_idx = icon_idx;
                job->target_pidl = target_pidl;
                target_pidl = NULL;
                job->extract_only = TRUE;
            }
            ILFree(target_pidl);
        }

        res = calloc(1, sizeof(*res));
        if (res)
        {
            res->gen = job->gen;
            res->item_id = job->item_id;
            res->item_pidl = ILClone(job->item_pidl);

            if (job->extract_only)
            {
                if (job->icon_file[0])
                    extract_location_to_result(job->icon_file, job->icon_idx, job->gil_flags, res);
                else if (job->target_pidl)
                    resolve_pidl_extract_icon(job->target_pidl, job->gil_flags, res);
                else if (job->target_path && !PathIsRelativeW(job->target_path))
                {
                    LPITEMIDLIST pidl = ILCreateFromPathW(job->target_path);
                    resolve_pidl_extract_icon(pidl, job->gil_flags, res);
                    ILFree(pidl);
                }
            }
            else
            {
                resolve_pidl_extract_icon(job->abs_pidl, job->gil_flags, res);
            }
        }

        EnterCriticalSection(&pool_cs);
        place_release_locked(place, slot);
        serve_queue_locked();
        LeaveCriticalSection(&pool_cs);

        if (res) queue_result_to_client(job->client, res);
        free_job(job);

    drain_msgs:
        /* Drain any messages left by shell extensions on this STA thread. */
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

exit_thread:
    if (SUCCEEDED(co_hr)) CoUninitialize();
    if (self) FreeLibraryAndExitThread(self, 0);
    return 0;
}

static void maybe_spawn_worker_locked(void)
{
    HMODULE self = NULL;
    HANDLE th;

    if (worker_count >= ICON_ASYNC_MAX_WORKERS) return;
    if (idle_workers > 0) return;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (LPCWSTR)icon_async_worker, &self))
        return;
    th = CreateThread(NULL, 0, icon_async_worker, self, 0, NULL);
    if (th)
    {
        worker_count++;
        CloseHandle(th);
    }
    else
    {
        FreeLibrary(self);
    }
}

/* see to it that a worker looks at the jobs that wait */
static void serve_queue_locked(void)
{
    if (list_empty(&job_queue)) return;
    maybe_spawn_worker_locked();
    WakeConditionVariable(&pool_cv);
}

/* the waiting jobs of one item, or of the whole view (0) */
static void cancel_view_jobs_locked(UINT64 view_id, UINT64 item_id)
{
    struct icon_async_job *job, *next;
    LIST_FOR_EACH_ENTRY_SAFE(job, next, &job_queue, struct icon_async_job, entry)
    {
        if (job->client->view_id == view_id && (!item_id || job->item_id == item_id))
        {
            list_remove(&job->entry);
            free_job(job);
        }
    }
}

static void enqueue_job(struct icon_async_view *view, UINT64 item_id, LPCITEMIDLIST item_pidl,
                        UINT gil_flags, BOOL is_shortcut, BOOL extract_only,
                        const WCHAR *icon_file, INT icon_idx)
{
    struct icon_async_job *job;
    WCHAR path[MAX_PATH] = {0};

    if (!view || !view->folder_pidl) return;
    job = calloc(1, sizeof(*job));
    if (!job) return;
    job->client = view->client;
    client_addref(job->client);
    job->gen = view->client->gen;
    job->item_id = item_id;
    job->item_pidl = ILClone(item_pidl);
    job->abs_pidl = ILCombine(view->folder_pidl, item_pidl);
    job->gil_flags = gil_flags;
    job->is_shortcut = is_shortcut;
    job->extract_only = extract_only;
    if (extract_only && icon_file && icon_file[0])
    {
        lstrcpynW(job->icon_file, icon_file, ARRAY_SIZE(job->icon_file));
        job->icon_idx = icon_idx;
        get_place(icon_file, job->place, ARRAY_SIZE(job->place));
    }
    else
    {
        if (job->abs_pidl)
        {
            SHGetPathFromIDListW(job->abs_pidl, path);
            if (_ILIsFolder(ILFindLastID(job->abs_pidl)))
                PathAddBackslashW(path);
        }
        get_place(path, job->place, ARRAY_SIZE(job->place));
    }

    if (!job->item_pidl || !job->abs_pidl)
    {
        free_job(job);
        return;
    }

    EnterCriticalSection(&pool_cs);
    if (view->client->active)
    {
        list_add_tail(&job_queue, &job->entry);
        serve_queue_locked();
        job = NULL;
    }
    LeaveCriticalSection(&pool_cs);
    free_job(job);
}

static void clear_view_entries(struct icon_async_view *view)
{
    unsigned int i;
    for (i = 0; i < ICON_VIEW_BUCKETS; i++)
    {
        struct icon_view_entry *e = view->by_pidl[i];
        while (e)
        {
            struct icon_view_entry *next = e->next_pidl;
            ILFree(e->pidl_copy);
            free(e);
            e = next;
        }
        view->by_pidl[i] = NULL;
        view->by_id[i] = NULL;
    }
}

static struct icon_view_entry *find_entry_by_pidl(struct icon_async_view *view, LPCITEMIDLIST pidl)
{
    struct icon_view_entry *e = view->by_pidl[hash_ptr(pidl)];
    while (e)
    {
        if (e->pidl_ptr == pidl) return e;
        e = e->next_pidl;
    }
    return NULL;
}

static struct icon_view_entry *find_entry_by_id(struct icon_async_view *view, UINT64 item_id)
{
    struct icon_view_entry *e = view->by_id[hash_u64(item_id)];
    while (e)
    {
        if (e->item_id == item_id) return e;
        e = e->next_id;
    }
    return NULL;
}

static struct icon_view_entry *add_entry(struct icon_async_view *view, LPCITEMIDLIST pidl,
                                         int icon_index, BOOL pending)
{
    struct icon_view_entry *e = calloc(1, sizeof(*e));
    unsigned int bp = hash_ptr(pidl), bi;

    if (!e) return NULL;
    e->pidl_ptr = pidl;
    e->pidl_copy = ILClone(pidl);
    e->item_id = ++view->next_item_id;
    e->icon_index = e->general_index = icon_index;
    e->pending = pending;

    bi = hash_u64(e->item_id);
    e->next_pidl = view->by_pidl[bp];
    view->by_pidl[bp] = e;
    e->next_id = view->by_id[bi];
    view->by_id[bi] = e;
    return e;
}

struct icon_async_view *icon_async_create_view(HWND hwnd, UINT msg)
{
    struct icon_async_view *view;
    struct icon_async_client *client;

    view = calloc(1, sizeof(*view));
    client = calloc(1, sizeof(*client));
    if (!view || !client)
    {
        free(view);
        free(client);
        return NULL;
    }
    client->ref = 1;
    client->view_id = (UINT64)InterlockedIncrement64(&next_view_id);
    client->gen = 1;
    client->hwnd = hwnd;
    client->msg = msg;
    client->active = TRUE;
    list_init(&client->results);
    view->client = client;
    return view;
}

void icon_async_destroy_view(struct icon_async_view *view)
{
    if (!view) return;
    EnterCriticalSection(&pool_cs);
    view->client->active = FALSE;
    view->client->msg_pending = FALSE;
    cancel_view_jobs_locked(view->client->view_id, 0);
    drain_result_list(&view->client->results);
    LeaveCriticalSection(&pool_cs);

    clear_view_entries(view);
    ILFree(view->folder_pidl);
    client_release(view->client);
    free(view);
}

void icon_async_reset_view(struct icon_async_view *view, LPCITEMIDLIST folder_pidl)
{
    if (!view) return;
    EnterCriticalSection(&pool_cs);
    view->client->gen++;
    view->client->msg_pending = FALSE;
    cancel_view_jobs_locked(view->client->view_id, 0);
    drain_result_list(&view->client->results);
    LeaveCriticalSection(&pool_cs);

    clear_view_entries(view);
    ILFree(view->folder_pidl);
    view->folder_pidl = folder_pidl ? ILClone(folder_pidl) : NULL;
}

void icon_async_clear_cache(struct icon_async_view *view)
{
    if (!view) return;
    EnterCriticalSection(&pool_cs);
    view->client->gen++;
    view->client->msg_pending = FALSE;
    cancel_view_jobs_locked(view->client->view_id, 0);
    drain_result_list(&view->client->results);
    LeaveCriticalSection(&pool_cs);

    clear_view_entries(view);
}

/* The item whose data was old_pidl has new_pidl now, or is gone (NULL).  With the same contents only the key
 * changes, and an answer that is under way still counts.  With other contents the picture stays until the new
 * one is there: the next icon_async_get_icon() asks for it. */
void icon_async_replace_item(struct icon_async_view *view, LPCITEMIDLIST old_pidl, LPCITEMIDLIST new_pidl,
                             BOOL same_contents)
{
    struct icon_view_entry **pp, *e = NULL;
    unsigned int bp, bi;

    if (!view || !old_pidl) return;
    bp = hash_ptr(old_pidl);
    for (pp = &view->by_pidl[bp]; *pp; pp = &(*pp)->next_pidl)
    {
        if ((*pp)->pidl_ptr == old_pidl)
        {
            e = *pp;
            *pp = e->next_pidl;
            break;
        }
    }
    if (!e) return;

    if (new_pidl)
    {
        if (!same_contents)
        {
            ILFree(e->pidl_copy);
            e->pidl_copy = ILClone(new_pidl);
            e->ask_again = TRUE;
            EnterCriticalSection(&pool_cs);
            cancel_view_jobs_locked(view->client->view_id, e->item_id);
            LeaveCriticalSection(&pool_cs);
        }
        bp = hash_ptr(new_pidl);
        e->pidl_ptr = new_pidl;
        e->next_pidl = view->by_pidl[bp];
        view->by_pidl[bp] = e;
        return;
    }

    bi = hash_u64(e->item_id);
    for (pp = &view->by_id[bi]; *pp; pp = &(*pp)->next_id)
    {
        if (*pp == e)
        {
            *pp = e->next_id;
            break;
        }
    }
    ILFree(e->pidl_copy);
    free(e);
}

static int resolve_location_fast(const WCHAR *file, int idx, UINT gil_flags, BOOL *need_extract)
{
    WCHAR expanded[MAX_PATH];
    int cached;

    *need_extract = FALSE;
    expand_path(file, expanded, ARRAY_SIZE(expanded));
    if (!expanded[0]) return 0;

    cached = SIC_LookupIconIndex(expanded, idx, gil_flags);
    if (cached != INVALID_INDEX) return cached;

    if (is_local_system_module(expanded))
    {
        cached = SIC_GetIconIndex(expanded, idx, gil_flags);
        if (cached != INVALID_INDEX) return cached;
    }

    *need_extract = TRUE;
    return INVALID_INDEX;
}

static int fallback_index_for_pidl(IExtractIconW *ei, LPCITEMIDLIST pidl, UINT gil_flags)
{
    WCHAR file[MAX_PATH] = {0};
    int idx = 0;
    UINT flags = 0;

    if (ei && IExtractIconW_GetIconLocation(ei, gil_flags | GIL_DEFAULTICON, file, ARRAY_SIZE(file), &idx, &flags) == S_OK &&
        file[0])
    {
        BOOL need_extract = FALSE;
        int cached = resolve_location_fast(file, idx, gil_flags, &need_extract);
        if (cached != INVALID_INDEX) return cached;
    }
    if (_ILIsDrive(pidl)) return get_stock_icon_index(IDI_SHELL_DRIVE, 0);
    if (_ILIsFolder(pidl)) return get_stock_icon_index(IDI_SHELL_FOLDER, 0);
    if (gil_flags & GIL_FORSHORTCUT) return get_stock_icon_index(IDI_SHELL_FILE, GIL_FORSHORTCUT);
    return 0;
}

/* let a worker find the picture; returns what is shown until then: the general one, or the one the item had */
static int ask_worker(struct icon_async_view *view, struct icon_view_entry *entry, LPCITEMIDLIST pidl, int general,
                      UINT gil_flags, BOOL is_shortcut, const WCHAR *icon_file, INT icon_idx)
{
    if (!view) return general;
    if (entry)
    {
        entry->general_index = general;
        entry->pending = TRUE;
        entry->ask_again = FALSE;
    }
    else if (!(entry = add_entry(view, pidl, general, TRUE))) return general;
    enqueue_job(view, entry->item_id, pidl, gil_flags, is_shortcut, !!icon_file, icon_file, icon_idx);
    return entry->icon_index;
}

int icon_async_get_icon(struct icon_async_view *view, IShellFolder *parent, LPCITEMIDLIST pidl)
{
    struct icon_view_entry *entry;
    IExtractIconW *ei = NULL;
    WCHAR icon_file[MAX_PATH] = {0};
    INT icon_idx = 0;
    UINT ei_flags = 0, gil_flags;
    BOOL is_shortcut, need_extract = FALSE;
    HRESULT hr;
    int idx;

    if (!pidl) return 0;
    entry = view ? find_entry_by_pidl(view, pidl) : NULL;
    if (entry && !entry->ask_again) return entry->icon_index;

    is_shortcut = SHELL_IsShortcut(pidl);
    gil_flags = is_shortcut ? GIL_FORSHORTCUT : 0;

    /* Never instantiate a registered ShellEx icon handler on the UI thread. */
    if (has_extracticon_shellex(pidl))
    {
        idx = is_shortcut ? get_stock_icon_index(IDI_SHELL_FILE, GIL_FORSHORTCUT)
            : _ILIsFolder(pidl) ? get_stock_icon_index(IDI_SHELL_FOLDER, 0) : 0;
        return ask_worker(view, entry, pidl, idx, gil_flags, is_shortcut, NULL, 0);
    }

    if (!parent || FAILED(IShellFolder_GetUIObjectOf(parent, NULL, 1, &pidl, &IID_IExtractIconW, NULL, (void **)&ei)))
    {
        idx = fallback_index_for_pidl(NULL, pidl, gil_flags);
        goto known;
    }

    hr = IExtractIconW_GetIconLocation(ei, gil_flags | GIL_ASYNC, icon_file, ARRAY_SIZE(icon_file), &icon_idx, &ei_flags);
    if (hr == S_OK && icon_file[0])
    {
        WCHAR expanded[MAX_PATH];

        expand_path(icon_file, expanded, ARRAY_SIZE(expanded));
        idx = resolve_location_fast(expanded, icon_idx, gil_flags, &need_extract);
        if (!need_extract)
        {
            IExtractIconW_Release(ei);
            if (!view || is_local_system_module(expanded)) goto known;
            /* from the cache, as the program's own: an entry, so that it stays when the item is renamed */
            if (!entry) add_entry(view, pidl, idx, FALSE);
            else
            {
                entry->icon_index = idx;
                entry->pending = entry->ask_again = FALSE;
            }
            return idx;
        }

        idx = fallback_index_for_pidl(ei, pidl, gil_flags);
        IExtractIconW_Release(ei);
        return ask_worker(view, entry, pidl, idx, gil_flags, FALSE, expanded, icon_idx);
    }

    if (hr == E_PENDING)
    {
        idx = fallback_index_for_pidl(ei, pidl, gil_flags);
        IExtractIconW_Release(ei);
        return ask_worker(view, entry, pidl, idx, gil_flags, is_shortcut, NULL, 0);
    }

    idx = fallback_index_for_pidl(ei, pidl, gil_flags);
    IExtractIconW_Release(ei);

known:
    /* Resolved immediately: no job, and no table entry (any more). */
    if (entry) icon_async_replace_item(view, pidl, NULL, FALSE);
    return idx;
}

void icon_async_handle_ready(struct icon_async_view *view, HWND list_hwnd,
                             icon_async_redraw_fn on_redraw, void *redraw_ctx)
{
    struct list batch = LIST_INIT(batch);
    struct icon_async_result *res, *next;

    if (!view) return;
    EnterCriticalSection(&pool_cs);
    view->client->msg_pending = FALSE;
    list_move_tail(&batch, &view->client->results);
    LeaveCriticalSection(&pool_cs);

    LIST_FOR_EACH_ENTRY_SAFE(res, next, &batch, struct icon_async_result, entry)
    {
        struct icon_view_entry *entry;
        int new_idx;

        list_remove(&res->entry);
        if (!list_hwnd || res->gen != view->client->gen)
        {
            free_result(res);
            continue;
        }

        entry = find_entry_by_id(view, res->item_id);
        if (!entry || !entry->pidl_copy || !res->item_pidl ||
            ILGetSize(entry->pidl_copy) != ILGetSize(res->item_pidl) ||
            memcmp(entry->pidl_copy, res->item_pidl, ILGetSize(entry->pidl_copy)) != 0)
        {
            free_result(res);
            continue;
        }

        if (!res->ok)
        {
            new_idx = entry->general_index;   /* not the picture of what the item was before */
        }
        else if (res->hicons[0])
        {
            new_idx = SIC_CommitIcons(res->icon_file, res->icon_idx, res->made_flags, res->hicons);
            memset(res->hicons, 0, sizeof(res->hicons));
        }
        else
        {
            new_idx = SIC_LookupIconIndex(res->icon_file, res->icon_idx, res->made_flags);
        }

        entry->pending = FALSE;
        if (new_idx != INVALID_INDEX && new_idx != entry->icon_index)
        {
            LVFINDINFOW fi = { .flags = LVFI_PARAM, .lParam = (LPARAM)entry->pidl_ptr };
            int row = (int)SendMessageW(list_hwnd, LVM_FINDITEMW, -1, (LPARAM)&fi);
            entry->icon_index = new_idx;
            if (row >= 0)
            {
                if (on_redraw) on_redraw(redraw_ctx, entry->pidl_ptr, row);
                SendMessageW(list_hwnd, LVM_REDRAWITEMS, row, row);
            }
        }
        free_result(res);
    }
}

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
#define ICON_VIEW_BUCKETS      256

/* Matches SHIL_LAST + 1 in iconcache.c */
#define ICON_LIST_COUNT (SHIL_LAST + 1)

struct icon_async_client
{
    LONG ref;
    UINT64 view_id;
    UINT64 gen;       /* guarded by pool_cs */
    HWND hwnd;
    UINT msg;
    BOOL active;      /* guarded by pool_cs */
};

struct icon_async_result
{
    UINT64 view_id;
    UINT64 gen;
    UINT64 item_id;
    LPITEMIDLIST item_pidl;       /* relative child pidl for identity verification */
    WCHAR icon_file[MAX_PATH];
    INT icon_idx;
    DWORD made_flags;
    HICON hicons[ICON_LIST_COUNT];
    BOOL ok;
};

struct icon_async_job
{
    struct list entry;
    struct icon_async_client *client;
    UINT64 gen;
    UINT64 item_id;
    LPITEMIDLIST item_pidl;       /* relative child pidl */
    LPITEMIDLIST abs_pidl;        /* absolute pidl */
    UINT gil_flags;
    int priority;                 /* 1 = visible, 0 = offscreen */
    WCHAR mount_key[MAX_PATH];
    BOOL is_shortcut;
    BOOL phase2;                  /* shortcut already read; resolving target/icon */
    WCHAR target_icon_file[MAX_PATH];
    INT target_icon_idx;
    LPITEMIDLIST target_pidl;
};

struct busy_mount
{
    struct list entry;
    WCHAR key[MAX_PATH];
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
static struct list busy_mounts = LIST_INIT(busy_mounts);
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
    BOOL pending;
    BOOL promoted;
    BOOL has_real;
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

static void get_mount_key(const WCHAR *path, WCHAR *out, size_t cch)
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
            int slashes = 0;
            if (cch < 3) return;
            out[i++] = '\\';
            out[i++] = '\\';
            while (*srv && i + 1 < cch)
            {
                if (*srv == '\\' && ++slashes == 2) break;
                out[i++] = towlower(*srv++);
            }
            out[i] = 0;
            return;
        }
    }

    if (p[0] == '\\' && p[1] == '\\')
    {
        int slashes = 0;
        out[i++] = '\\';
        out[i++] = '\\';
        p += 2;
        while (*p && i + 1 < cch)
        {
            if (*p == '\\' && ++slashes == 2) break;
            out[i++] = towlower(*p++);
        }
        out[i] = 0;
        return;
    }

    if (p[0] && p[1] == ':')
    {
        if (cch >= 3)
        {
            out[0] = towlower(p[0]);
            out[1] = ':';
            out[2] = 0;
        }
        return;
    }

    lstrcpynW(out, L"local", cch);
}

static BOOL mount_is_busy_locked(const WCHAR *key)
{
    struct busy_mount *m;
    LIST_FOR_EACH_ENTRY(m, &busy_mounts, struct busy_mount, entry)
        if (!wcscmp(m->key, key)) return TRUE;
    return FALSE;
}

static struct busy_mount *mount_try_lock_locked(const WCHAR *key)
{
    struct busy_mount *m;
    if (mount_is_busy_locked(key)) return NULL;
    if (!(m = malloc(sizeof(*m)))) return NULL;
    lstrcpynW(m->key, key, ARRAY_SIZE(m->key));
    list_add_tail(&busy_mounts, &m->entry);
    return m;
}

static void mount_unlock_locked(struct busy_mount *m)
{
    if (!m) return;
    list_remove(&m->entry);
    free(m);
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

static BOOL has_extracticon_shellex(const char *extA)
{
    WCHAR extW[32], subkey[128];
    DWORD size = 0;

    if (!extA || !extA[0]) return FALSE;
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

static BOOL is_executable_ext(const char *ext)
{
    return ext && (!lstrcmpiA(ext, "exe") || !lstrcmpiA(ext, "com") ||
                   !lstrcmpiA(ext, "scr") || !lstrcmpiA(ext, "bat") ||
                   !lstrcmpiA(ext, "cmd") || !lstrcmpiA(ext, "pif"));
}

static void post_result(struct icon_async_client *client, struct icon_async_result *res)
{
    BOOL posted = FALSE;

    EnterCriticalSection(&pool_cs);
    if (client->active && client->gen == res->gen && IsWindow(client->hwnd))
        posted = PostMessageW(client->hwnd, client->msg, 0, (LPARAM)res);
    LeaveCriticalSection(&pool_cs);

    if (!posted) free_result(res);
}

static BOOL extract_location_to_result(const WCHAR *icon_file, INT icon_idx, UINT gil_flags,
                                       struct icon_async_result *res)
{
    WCHAR expanded[MAX_PATH];
    INT made;

    if (icon_file && icon_file[0])
        TRACE("extract %s,%d flags=%#x\n", debugstr_w(icon_file), icon_idx, gil_flags);
    if (!icon_file || !icon_file[0]) return FALSE;
    if (!ExpandEnvironmentStringsW(icon_file, expanded, ARRAY_SIZE(expanded)))
        lstrcpynW(expanded, icon_file, ARRAY_SIZE(expanded));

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

static struct icon_async_job *pick_next_job_locked(struct busy_mount **mount_out)
{
    struct icon_async_job *job;
    int prio;

    for (prio = 1; prio >= 0; prio--)
    {
        LIST_FOR_EACH_ENTRY(job, &job_queue, struct icon_async_job, entry)
        {
            struct busy_mount *m;
            if (job->priority != prio) continue;
            if (!job->client->active || job->client->gen != job->gen)
            {
                list_remove(&job->entry);
                free_job(job);
                return NULL; /* let caller loop cleanly */
            }
            if ((m = mount_try_lock_locked(job->mount_key)))
            {
                list_remove(&job->entry);
                *mount_out = m;
                return job;
            }
        }
    }
    return NULL;
}

static DWORD WINAPI icon_async_worker(void *arg)
{
    HMODULE self = arg;
    HRESULT co_hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

    for (;;)
    {
        struct icon_async_job *job = NULL;
        struct busy_mount *mount = NULL;
        struct icon_async_result *res = NULL;

        EnterCriticalSection(&pool_cs);
        for (;;)
        {
            job = pick_next_job_locked(&mount);
            if (job) break;
            if (list_empty(&job_queue))
            {
                idle_workers++;
                SleepConditionVariableCS(&pool_cv, &pool_cs, INFINITE);
                idle_workers--;
            }
            else
            {
                /* Re-check if we just pruned a stale job; otherwise wait until a mount unlocks. */
                struct icon_async_job *it;
                BOOL has_stale = FALSE;
                LIST_FOR_EACH_ENTRY(it, &job_queue, struct icon_async_job, entry)
                {
                    if (!it->client->active || it->client->gen != it->gen)
                    {
                        has_stale = TRUE;
                        break;
                    }
                }
                if (!has_stale)
                {
                    idle_workers++;
                    SleepConditionVariableCS(&pool_cv, &pool_cs, INFINITE);
                    idle_workers--;
                }
            }
        }
        LeaveCriticalSection(&pool_cs);

        /* Phase 1 for shortcuts: read only the .lnk under its source mount gate,
         * release the source gate, then try-lock the target/icon mount gate. */
        if (job->is_shortcut && !job->phase2)
        {
            IShellFolder *desktop = NULL;
            IShellLinkW *psl = NULL;
            WCHAR icon_file[MAX_PATH] = {0}, target_path[MAX_PATH] = {0}, target_mount[MAX_PATH] = {0};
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
                        if (IShellLinkW_GetIDList(psl, &target_pidl) == S_OK && target_pidl)
                            SHGetPathFromIDListW(target_pidl, target_path);
                        if (!target_path[0])
                            IShellLinkW_GetPath(psl, target_path, ARRAY_SIZE(target_path), NULL, SLGP_RAWPATH);
                    }
                    IShellLinkW_Release(psl);
                }
                IShellFolder_Release(desktop);
            }

            if (loaded && (icon_file[0] || target_path[0]))
            {
                WCHAR expanded[MAX_PATH];
                const WCHAR *key_path = icon_file[0] ? icon_file : target_path;
                if (ExpandEnvironmentStringsW(key_path, expanded, ARRAY_SIZE(expanded)))
                    key_path = expanded;
                get_mount_key(key_path, target_mount, ARRAY_SIZE(target_mount));
            }

            if (loaded && target_mount[0] && wcscmp(target_mount, job->mount_key) != 0)
            {
                /* Release source mount before attempting target mount. */
                struct busy_mount *tmount;
                lstrcpynW(job->target_icon_file, icon_file, ARRAY_SIZE(job->target_icon_file));
                job->target_icon_idx = icon_idx;
                job->target_pidl = target_pidl;
                target_pidl = NULL;
                lstrcpynW(job->mount_key, target_mount, ARRAY_SIZE(job->mount_key));
                job->phase2 = TRUE;

                EnterCriticalSection(&pool_cs);
                mount_unlock_locked(mount);
                mount = NULL;
                tmount = mount_try_lock_locked(job->mount_key);
                if (!tmount)
                {
                    /* Target mount is busy: re-queue without tying up this worker. */
                    if (job->client->active && job->client->gen == job->gen)
                        list_add_tail(&job_queue, &job->entry);
                    else
                        free_job(job);
                    WakeConditionVariable(&pool_cv);
                    LeaveCriticalSection(&pool_cs);
                    continue;
                }
                mount = tmount;
                WakeConditionVariable(&pool_cv);
                LeaveCriticalSection(&pool_cs);
            }
            else if (loaded)
            {
                lstrcpynW(job->target_icon_file, icon_file, ARRAY_SIZE(job->target_icon_file));
                job->target_icon_idx = icon_idx;
                job->target_pidl = target_pidl;
                target_pidl = NULL;
                job->phase2 = TRUE;
            }
            ILFree(target_pidl);
        }

        res = calloc(1, sizeof(*res));
        if (res)
        {
            res->view_id = job->client->view_id;
            res->gen = job->gen;
            res->item_id = job->item_id;
            res->item_pidl = ILClone(job->item_pidl);

            if (job->is_shortcut && job->phase2)
            {
                if (job->target_icon_file[0])
                    extract_location_to_result(job->target_icon_file, job->target_icon_idx, job->gil_flags, res);
                else if (job->target_pidl)
                    resolve_pidl_extract_icon(job->target_pidl, job->gil_flags, res);
            }
            else
            {
                resolve_pidl_extract_icon(job->abs_pidl, job->gil_flags, res);
            }
        }

        EnterCriticalSection(&pool_cs);
        mount_unlock_locked(mount);
        WakeConditionVariable(&pool_cv);
        LeaveCriticalSection(&pool_cs);

        if (res)
        {
            if (res->ok) post_result(job->client, res);
            else free_result(res);
        }
        free_job(job);
    }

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
        self = NULL;
    th = CreateThread(NULL, 0, icon_async_worker, self, 0, NULL);
    if (th)
    {
        worker_count++;
        CloseHandle(th);
    }
    else if (self)
    {
        FreeLibrary(self);
    }
}

static void cancel_view_jobs_locked(UINT64 view_id)
{
    struct icon_async_job *job, *next;
    LIST_FOR_EACH_ENTRY_SAFE(job, next, &job_queue, struct icon_async_job, entry)
    {
        if (job->client->view_id == view_id)
        {
            list_remove(&job->entry);
            free_job(job);
        }
    }
}

static void enqueue_job(struct icon_async_view *view, UINT64 item_id, LPCITEMIDLIST item_pidl,
                        UINT gil_flags, BOOL is_shortcut, BOOL visible)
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
    job->priority = visible ? 1 : 0;

    if (!job->item_pidl || !job->abs_pidl)
    {
        free_job(job);
        return;
    }

    SHGetPathFromIDListW(job->abs_pidl, path);
    get_mount_key(path, job->mount_key, ARRAY_SIZE(job->mount_key));

    EnterCriticalSection(&pool_cs);
    if (view->client->active)
    {
        if (visible) list_add_head(&job_queue, &job->entry);
        else list_add_tail(&job_queue, &job->entry);
        maybe_spawn_worker_locked();
        WakeAllConditionVariable(&pool_cv);
        job = NULL;
    }
    LeaveCriticalSection(&pool_cs);
    free_job(job);
}

static void promote_job_if_queued(struct icon_async_view *view, UINT64 item_id)
{
    struct icon_async_job *job;
    EnterCriticalSection(&pool_cs);
    LIST_FOR_EACH_ENTRY(job, &job_queue, struct icon_async_job, entry)
    {
        if (job->client->view_id == view->client->view_id && job->gen == view->client->gen && job->item_id == item_id)
        {
            if (job->priority == 0)
            {
                job->priority = 1;
                list_remove(&job->entry);
                list_add_head(&job_queue, &job->entry);
            }
            break;
        }
    }
    LeaveCriticalSection(&pool_cs);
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
    e->icon_index = icon_index;
    e->pending = pending;
    e->has_real = !pending;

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
    view->client = client;
    return view;
}

void icon_async_destroy_view(struct icon_async_view *view)
{
    if (!view) return;
    EnterCriticalSection(&pool_cs);
    view->client->active = FALSE;
    cancel_view_jobs_locked(view->client->view_id);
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
    cancel_view_jobs_locked(view->client->view_id);
    LeaveCriticalSection(&pool_cs);

    clear_view_entries(view);
    ILFree(view->folder_pidl);
    view->folder_pidl = folder_pidl ? ILClone(folder_pidl) : NULL;
}

void icon_async_remove_item(struct icon_async_view *view, LPCITEMIDLIST pidl)
{
    struct icon_view_entry **pp, *e = NULL;
    unsigned int bp, bi;

    if (!view || !pidl) return;
    bp = hash_ptr(pidl);
    for (pp = &view->by_pidl[bp]; *pp; pp = &(*pp)->next_pidl)
    {
        if ((*pp)->pidl_ptr == pidl)
        {
            e = *pp;
            *pp = e->next_pidl;
            break;
        }
    }
    if (!e) return;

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

static int get_generic_index(int res_id, DWORD gil_flags)
{
    int idx = SIC_GetIconIndex(swShell32Name, -res_id, gil_flags);
    return idx == INVALID_INDEX ? 0 : idx;
}

/* Zero-disk-I/O classification on the UI thread.
 * Returns the icon index to display immediately and sets *need_async if a background job is needed. */
static int classify_item_fast(LPCITEMIDLIST pidl, BOOL *need_async, UINT *gil_flags_out, BOOL *is_shortcut_out)
{
    LPCITEMIDLIST simple = ILFindLastID(pidl);
    GUID const *guid;
    char ext[MAX_PATH];
    int icon_idx = 0;

    *need_async = FALSE;
    *gil_flags_out = 0;
    *is_shortcut_out = FALSE;

    if (_ILIsDesktop(simple))
        return get_generic_index(IDI_SHELL_DESKTOP, 0);

    if ((guid = _ILGetGUIDPointer(simple)))
    {
        WCHAR xriid[64], file[MAX_PATH];
        swprintf(xriid, ARRAY_SIZE(xriid),
                 L"CLSID\\{%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}",
                 guid->Data1, guid->Data2, guid->Data3,
                 guid->Data4[0], guid->Data4[1], guid->Data4[2], guid->Data4[3],
                 guid->Data4[4], guid->Data4[5], guid->Data4[6], guid->Data4[7]);
        if (HCR_GetDefaultIconW(xriid, file, ARRAY_SIZE(file), &icon_idx) && is_local_system_module(file))
        {
            int idx = SIC_GetIconIndex(file, icon_idx, 0);
            if (idx != INVALID_INDEX) return idx;
        }
        if (IsEqualGUID(guid, &CLSID_MyComputer)) return get_generic_index(IDI_SHELL_MY_COMPUTER, 0);
        if (IsEqualGUID(guid, &CLSID_MyDocuments)) return get_generic_index(IDI_SHELL_MY_DOCUMENTS, 0);
        if (IsEqualGUID(guid, &CLSID_NetworkPlaces)) return get_generic_index(IDI_SHELL_MY_NETWORK_PLACES, 0);
        if (IsEqualGUID(guid, &CLSID_UnixFolder) || IsEqualGUID(guid, &CLSID_UnixDosFolder))
            return get_generic_index(IDI_SHELL_DRIVE, 0);
        return get_generic_index(IDI_SHELL_FOLDER, 0);
    }

    if (_ILIsDrive(simple))
    {
        char root[MAX_PATH];
        if (_ILGetDrive(simple, root, ARRAY_SIZE(root)))
        {
            switch (GetDriveTypeA(root))
            {
            case DRIVE_REMOVABLE: return get_generic_index(IDI_SHELL_FLOPPY, 0);
            case DRIVE_CDROM:     return get_generic_index(IDI_SHELL_OPTICAL_DRIVE, 0);
            case DRIVE_REMOTE:    return get_generic_index(IDI_SHELL_NETDRIVE, 0);
            case DRIVE_RAMDISK:   return get_generic_index(IDI_SHELL_RAMDISK, 0);
            }
        }
        return get_generic_index(IDI_SHELL_DRIVE, 0);
    }

    if (_ILIsFolder(simple))
    {
        /* Show generic folder immediately; check desktop.ini asynchronously. */
        *need_async = TRUE;
        return get_generic_index(IDI_SHELL_FOLDER, 0);
    }

    if (_ILIsCPanelStruct(simple))
    {
        *need_async = TRUE;
        return get_generic_index(IDI_SHELL_CONTROL_PANEL, 0);
    }

    if (_ILGetExtension(simple, ext, ARRAY_SIZE(ext)))
    {
        char progid[MAX_PATH], iconA[MAX_PATH];

        if (!lstrcmpiA(ext, "lnk"))
        {
            *need_async = TRUE;
            *gil_flags_out = GIL_FORSHORTCUT;
            *is_shortcut_out = TRUE;
            return get_generic_index(IDI_SHELL_FILE, GIL_FORSHORTCUT);
        }

        if (has_extracticon_shellex(ext))
        {
            *need_async = TRUE;
            return is_executable_ext(ext) ? get_generic_index(IDI_SHELL_WINDOW, 0) : 0;
        }

        lstrcpynA(progid, ext, ARRAY_SIZE(progid));
        if (HCR_MapTypeToValueA(progid, progid, ARRAY_SIZE(progid), TRUE) &&
            HCR_GetDefaultIconA(progid, iconA, ARRAY_SIZE(iconA), &icon_idx))
        {
            if (!lstrcmpA("%1", iconA))
            {
                *need_async = TRUE;
                return is_executable_ext(ext) ? get_generic_index(IDI_SHELL_WINDOW, 0) : 0;
            }
            else
            {
                WCHAR iconW[MAX_PATH], expanded[MAX_PATH];
                int cached;

                MultiByteToWideChar(CP_ACP, 0, iconA, -1, iconW, ARRAY_SIZE(iconW));
                iconW[ARRAY_SIZE(iconW) - 1] = 0;
                if (!ExpandEnvironmentStringsW(iconW, expanded, ARRAY_SIZE(expanded)))
                    lstrcpynW(expanded, iconW, ARRAY_SIZE(expanded));

                cached = SIC_LookupIconIndex(expanded, icon_idx, 0);
                if (cached != INVALID_INDEX) return cached;
                if (is_local_system_module(expanded))
                {
                    cached = SIC_GetIconIndex(expanded, icon_idx, 0);
                    if (cached != INVALID_INDEX) return cached;
                }
                else
                {
                    *need_async = TRUE;
                    return 0;
                }
            }
        }
        if (is_executable_ext(ext))
        {
            *need_async = TRUE;
            return get_generic_index(IDI_SHELL_WINDOW, 0);
        }
    }

    return 0; /* generic file icon (IDI_SHELL_FILE) */
}

int icon_async_get_icon(struct icon_async_view *view, IShellFolder *parent, LPCITEMIDLIST pidl, BOOL visible)
{
    struct icon_view_entry *entry;
    BOOL need_async = FALSE, is_shortcut = FALSE;
    UINT gil_flags = 0;
    int idx;

    if (!pidl) return 0;
    if (!view || !view->folder_pidl)
        return classify_item_fast(pidl, &need_async, &gil_flags, &is_shortcut);

    if ((entry = find_entry_by_pidl(view, pidl)))
    {
        if (entry->pending && visible && !entry->promoted)
        {
            entry->promoted = TRUE;
            promote_job_if_queued(view, entry->item_id);
        }
        return entry->icon_index;
    }

    idx = classify_item_fast(pidl, &need_async, &gil_flags, &is_shortcut);
    entry = add_entry(view, pidl, idx, need_async);
    if (entry)
    {
        entry->promoted = visible;
        if (need_async)
            enqueue_job(view, entry->item_id, pidl, gil_flags, is_shortcut, visible);
    }
    return idx;
}

void icon_async_handle_ready(struct icon_async_view *view, HWND list_hwnd, void *result_ptr)
{
    struct icon_async_result *res = result_ptr;
    struct icon_view_entry *entry;
    int new_idx;
    LVFINDINFOW fi;
    int row;

    if (!res) return;
    if (!view || !list_hwnd || res->view_id != view->client->view_id || res->gen != view->client->gen)
    {
        free_result(res);
        return;
    }

    entry = find_entry_by_id(view, res->item_id);
    if (!entry || !entry->pidl_copy || !res->item_pidl ||
        ILGetSize(entry->pidl_copy) != ILGetSize(res->item_pidl) ||
        memcmp(entry->pidl_copy, res->item_pidl, ILGetSize(entry->pidl_copy)) != 0)
    {
        free_result(res);
        return;
    }

    if (res->hicons[0])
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
        entry->icon_index = new_idx;
        entry->has_real = TRUE;
        fi.flags = LVFI_PARAM;
        fi.lParam = (LPARAM)entry->pidl_ptr;
        row = (int)SendMessageW(list_hwnd, LVM_FINDITEMW, -1, (LPARAM)&fi);
        if (row >= 0)
            SendMessageW(list_hwnd, LVM_REDRAWITEMS, row, row);
    }
    else if (new_idx != INVALID_INDEX)
    {
        entry->has_real = TRUE;
    }

    free_result(res);
}

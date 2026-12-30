/*
 * Undo of the shell's file operations, as Windows XP's Edit > Undo (rename, move, copy and delete to the
 * Recycle Bin).
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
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
#include "shlobj.h"
#include "shellapi.h"
#include "shlwapi.h"

#include "shell32_main.h"
#include "shresdef.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(shell);

/* One operation: the items as (where it was, where it is now) pairs; for a delete, where it is now is the
 * Recycle Bin and only the first is kept.  Of a folder that was copied or moved, everything in it is an item too, and a folder
 * that was there before is none.  The process keeps the last operations, the newest on top. */
struct undo_op
{
    enum undo_kind kind;
    WCHAR **from, **to;
    UINT count, size;
};

#define MAX_UNDO 10

static struct undo_op stack[MAX_UNDO];
static UINT depth;

/* What a thread is doing: a drop copies on a thread of its own, and other operations go on beside it */
struct undo_thread
{
    struct undo_thread *next;
    DWORD id;
    struct undo_op recording;
    int level;       /* SHFileOperation calls itself for directories */
    BOOL undoing;    /* the undo's own operations are not recorded */
};

static struct undo_thread *threads;

static CRITICAL_SECTION undo_cs;
static CRITICAL_SECTION_DEBUG undo_cs_debug =
{
    0, 0, &undo_cs,
    { &undo_cs_debug.ProcessLocksList, &undo_cs_debug.ProcessLocksList },
      0, 0, { (DWORD_PTR)(__FILE__ ": undo_cs") }
};
static CRITICAL_SECTION undo_cs = { &undo_cs_debug, -1, 0, 0, 0, 0 };

static void free_op(struct undo_op *op)
{
    UINT i;

    for (i = 0; i < op->count; i++)
    {
        free(op->from[i]);
        free(op->to[i]);
    }
    free(op->from);
    free(op->to);
    memset(op, 0, sizeof(*op));
}

/* The entry of the current thread, with undo_cs held */
static struct undo_thread *get_thread(BOOL create)
{
    struct undo_thread *thread;
    DWORD id = GetCurrentThreadId();

    for (thread = threads; thread; thread = thread->next) if (thread->id == id) return thread;
    if (!create || !(thread = calloc(1, sizeof(*thread)))) return NULL;
    thread->id = id;
    thread->next = threads;
    threads = thread;
    return thread;
}

static void remove_thread(struct undo_thread *thread)
{
    struct undo_thread **ptr = &threads;

    while (*ptr != thread) ptr = &(*ptr)->next;
    *ptr = thread->next;
    free_op(&thread->recording);
    free(thread);
}

void undo_begin(enum undo_kind kind)
{
    struct undo_thread *thread;

    EnterCriticalSection(&undo_cs);
    if ((thread = get_thread(TRUE)) && !thread->undoing && !thread->level++) thread->recording.kind = kind;
    LeaveCriticalSection(&undo_cs);
}

void undo_add(const WCHAR *from, const WCHAR *to)
{
    struct undo_thread *thread;
    struct undo_op *op;
    WCHAR **list;

    EnterCriticalSection(&undo_cs);
    if ((thread = get_thread(FALSE)) && !thread->undoing && thread->level == 1 && (op = &thread->recording)->kind != UNDO_NONE)
    {
        /* an item that finds no memory is not undone, and stays where it is */
        if (op->count == op->size)
        {
            UINT size = max(16, op->size * 2);

            if (!(list = realloc(op->from, size * sizeof(*list)))) goto done;
            op->from = list;
            if (!(list = realloc(op->to, size * sizeof(*list)))) goto done;
            op->to = list;
            op->size = size;
        }
        if (!(op->from[op->count] = wcsdup(from))) goto done;
        op->to[op->count] = NULL;
        if (to && !(op->to[op->count] = wcsdup(to))) free(op->from[op->count]);
        else
        {
            /* a program can give the folder with a backslash at the end; what is in it is found by the name without */
            PathRemoveBackslashW(op->from[op->count]);
            if (to) PathRemoveBackslashW(op->to[op->count]);
            op->count++;
        }
    }
done:
    LeaveCriticalSection(&undo_cs);
}

/* Takes over what op holds. */
void undo_push(struct undo_op *op)
{
    struct undo_thread *thread;

    EnterCriticalSection(&undo_cs);
    if ((thread = get_thread(FALSE)) && !thread->undoing && thread->level && !--thread->level)
    {
        if (thread->recording.count)
        {
            if (depth == MAX_UNDO)
            {
                free_op(&stack[0]);
                memmove(stack, stack + 1, (MAX_UNDO - 1) * sizeof(*stack));
                memset(&stack[MAX_UNDO - 1], 0, sizeof(*stack));
                depth--;
            }
            stack[depth++] = thread->recording;
            memset(&thread->recording, 0, sizeof(thread->recording));
        }
        remove_thread(thread);
    }
    EnterCriticalSection(&undo_cs);
    if (depth == MAX_UNDO)
    {
        free_op(&stack[0]);
        memmove(stack, stack + 1, (MAX_UNDO - 1) * sizeof(*stack));
        depth--;
    }
    stack[depth++] = *op;
    LeaveCriticalSection(&undo_cs);
    memset(op, 0, sizeof(*op));
}

/* the kind of the operation an undo would revert, UNDO_NONE when there is none */
enum undo_kind undo_top(void)
{
    enum undo_kind kind;

    EnterCriticalSection(&undo_cs);
    kind = depth ? stack[depth - 1].kind : UNDO_NONE;
    LeaveCriticalSection(&undo_cs);
    return kind;
}

/* "&Undo Rename" and so on, for the menus */
void undo_menu_text(WCHAR *text, UINT size)
{
    static const UINT ids[] = { IDS_UNDO, IDS_UNDO_RENAME, IDS_UNDO_MOVE, IDS_UNDO_COPY, IDS_UNDO_DELETE };

    LoadStringW(shell32_hInstance, ids[undo_top()], text, size);
}

/* Returns FALSE when the user has stopped it */
static BOOL move_back(const WCHAR *from, const WCHAR *to, HWND hwnd)
{
    WCHAR src[MAX_PATH + 1] = {0}, dst[MAX_PATH + 1] = {0};
    SHFILEOPSTRUCTW op = { hwnd, FO_MOVE, src, dst, FOF_NOCONFIRMMKDIR | FOF_SILENT };

    lstrcpynW(src, to, MAX_PATH);
    lstrcpynW(dst, from, MAX_PATH);
    return file_operation_on_items(&op) != ERROR_CANCELLED;
}

struct undo_item
{
    const WCHAR *from, *to;
    UINT index;                          /* in the order of the operation */
    enum { ITEM_NEW, ITEM_WHOLE, ITEM_LEFT } state;
};

/* What undo has to do: whole is what is taken back as one, left are folders of ours that something else is in or is to stay */
struct undo_work
{
    enum undo_kind kind;
    struct undo_item *made;   /* everything the operation made, sorted by where it is */
    UINT made_count;
    struct undo_item *whole;
    UINT whole_count;
    struct undo_item *left;
    UINT left_count;
};

static int __cdecl compare_items(const void *a, const void *b)
{
    return wcscmp(((const struct undo_item *)a)->to, ((const struct undo_item *)b)->to);
}

/* the last of the same name first */
static int __cdecl sort_items(const void *a, const void *b)
{
    const struct undo_item *item1 = a, *item2 = b;
    int ret = compare_items(a, b);

    return ret ? ret : item1->index < item2->index ? 1 : -1;
}

static struct undo_item *find_made(const struct undo_work *work, const WCHAR *path)
{
    struct undo_item key = { NULL, path };

    return bsearch(&key, work->made, work->made_count, sizeof(key), compare_items);
}

/* Something that the operation made. A folder goes as a whole when all in it was made by the operation and is taken back as well;
 * else its parts go one by one, and what somebody has put there since stays where it is. Returns whether it goes as a whole. */
static BOOL add_item(struct undo_work *work, struct undo_item *item)
{
    DWORD attributes = GetFileAttributesW(item->to);
    UINT count = work->whole_count;
    WCHAR path[MAX_PATH];
    WIN32_FIND_DATAW data;
    BOOL whole = TRUE;
    HANDLE find;

    /* once each, also when a folder that is being changed lists a name twice: the arrays have no room for more */
    if (item->state != ITEM_NEW) return item->state == ITEM_WHOLE;
    item->state = ITEM_LEFT;
    if (attributes == INVALID_FILE_ATTRIBUTES) return FALSE;
    if (attributes & FILE_ATTRIBUTE_DIRECTORY)
    {
        /* a link to a folder: what is behind it is elsewhere */
        if (attributes & FILE_ATTRIBUTE_REPARSE_POINT) return FALSE;
        if (!PathCombineW(path, item->to, L"*")) return FALSE;
        if ((find = FindFirstFileW(path, &data)) == INVALID_HANDLE_VALUE) return FALSE;
        do
        {
            struct undo_item *child = NULL;

            if (!wcscmp(data.cFileName, L".") || !wcscmp(data.cFileName, L"..")) continue;
            if (PathCombineW(path, item->to, data.cFileName)) child = find_made(work, path);
            if (!child || !add_item(work, child)) whole = FALSE;
        } while (FindNextFileW(find, &data));
        if (GetLastError() != ERROR_NO_MORE_FILES) whole = FALSE;
        FindClose(find);
        /* moved back to where there is such a folder again it would go into that one */
        if (work->kind == UNDO_MOVE && PathFileExistsW(item->from)) whole = FALSE;
        if (!whole)
        {
            work->left[work->left_count++] = *item;
            return FALSE;
        }
        work->whole_count = count;
    }
    work->whole[work->whole_count++] = *item;
    item->state = ITEM_WHOLE;
    return TRUE;
}

static BOOL get_work(const struct undo_op *op, struct undo_work *work)
{
    WCHAR parent[MAX_PATH];
    UINT i;

    memset(work, 0, sizeof(*work));
    work->kind = op->kind;
    work->made = calloc(op->count, sizeof(*work->made));
    work->whole = calloc(op->count, sizeof(*work->whole));
    work->left = calloc(op->count, sizeof(*work->left));
    if (!work->made || !work->whole || !work->left) return FALSE;
    for (i = 0; i < op->count; i++)
    {
        work->made[i].from = op->from[i];
        work->made[i].to = op->to[i];
        work->made[i].index = i;
    }
    qsort(work->made, op->count, sizeof(*work->made), sort_items);
    /* the same file can be there twice, when a later one of the operation replaced it: it came from the last then */
    for (i = 0; i < op->count; i++)
        if (!i || wcscmp(work->made[i].to, work->made[work->made_count - 1].to)) work->made[work->made_count++] = work->made[i];
    for (i = 0; i < work->made_count; i++)
    {
        lstrcpynW(parent, work->made[i].to, MAX_PATH);
        PathRemoveFileSpecW(parent);
        if (!find_made(work, parent)) add_item(work, &work->made[i]);
    }
    return TRUE;
}

static void free_work(struct undo_work *work)
{
    free(work->made);
    free(work->whole);
    free(work->left);
}

/* Revert the newest operation.  Windows asks before it deletes the copies of an undone copy. */
BOOL undo_run(HWND hwnd)
{
    struct undo_thread *thread;
    struct undo_work work;
    struct undo_op op;
    WCHAR *list, *p;
    UINT i, len = 1;
    BOOL ret = TRUE;

    EnterCriticalSection(&undo_cs);
    if (!depth || !(thread = get_thread(TRUE)) || thread->undoing || thread->level)
    {
        LeaveCriticalSection(&undo_cs);
        return FALSE;
    }
    op = stack[--depth];
    memset(&stack[depth], 0, sizeof(stack[depth]));
    thread->undoing = TRUE;
    LeaveCriticalSection(&undo_cs);

    TRACE("undoing kind %u, %u items\n", op.kind, op.count);
    switch (op.kind)
    {
    case UNDO_RENAME:
        for (i = op.count; i-- > 0;) move_back(op.from[i], op.to[i], hwnd);
        break;
    case UNDO_MOVE:
        if ((ret = get_work(&op, &work)))
        {
            for (i = work.whole_count; ret && i-- > 0;) ret = move_back(work.whole[i].from, work.whole[i].to, hwnd);
            /* the inner folders come first; one that is not empty stays */
            for (i = 0; i < work.left_count; i++)
                if (RemoveDirectoryW(work.left[i].to)) SHChangeNotify(SHCNE_RMDIR, SHCNF_PATHW, work.left[i].to, NULL);
        }
        free_work(&work);
        break;
    case UNDO_COPY:
        ret = get_work(&op, &work);
        for (i = 0; i < work.whole_count; i++) len += wcslen(work.whole[i].to) + 1;
        if (ret && work.whole_count && (p = list = calloc(len, sizeof(WCHAR))))
        {
            /* to the Recycle Bin: a copy may have been changed since */
            SHFILEOPSTRUCTW del = { hwnd, FO_DELETE, list, NULL, FOF_ALLOWUNDO };

            for (i = 0; i < work.whole_count; i++) { wcscpy(p, work.whole[i].to); p += wcslen(p) + 1; }
            ret = !file_operation_on_items(&del) && !del.fAnyOperationsAborted;
            free(list);
        }
        free_work(&work);
        break;
    case UNDO_DELETE:
        for (i = 0; i < op.count; i++)
            if (restore_trashed_file(op.from[i]))
                SHChangeNotify(PathIsDirectoryW(op.from[i]) ? SHCNE_MKDIR : SHCNE_CREATE, SHCNF_PATHW, op.from[i], NULL);
        break;
    default:
        break;
    }

    EnterCriticalSection(&undo_cs);
    remove_thread(thread);
    LeaveCriticalSection(&undo_cs);
    free_op(&op);
    return ret;
}

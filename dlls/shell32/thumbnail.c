/*
 * The pictures of the Thumbnails and Filmstrip views
 *
 * Copyright 2026 WineExplorer contributors
 *
 * They are made on threads of their own, and kept in the cache that Linux' file managers share: the freedesktop.org "Thumbnail Managing
 * Standard", ~/.cache/thumbnails/normal, a PNG file of at most 128 x 128 for each picture, named by the MD5 of its URI.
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
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define COBJMACROS
#include "windef.h"
#include "winbase.h"
#include "wingdi.h"
#include "winreg.h"
#include "winternl.h"
#include "winuser.h"
#include "winioctl.h"
#include "sddl.h"
#include "objbase.h"
#include "gdiplus.h"
#include "shlobj.h"
#include "shlwapi.h"
#define WINE_MOUNTMGR_EXTENSIONS
#include "ddk/mountmgr.h"
#include "wine/debug.h"
#include "wine/list.h"

#include "shell32_main.h"
#include "shresdef.h"

WINE_DEFAULT_DEBUG_CHANNEL(shell);

#define CACHE_SIZE  128
#define MAX_WORKERS 4

typedef struct
{
    ULONG i[2];
    ULONG buf[4];
    unsigned char in[64];
    unsigned char digest[16];
} MD5_CTX;
void WINAPI MD5Init(MD5_CTX *);
void WINAPI MD5Update(MD5_CTX *, const unsigned char *, unsigned int);
void WINAPI MD5Final(MD5_CTX *);

/* ---- the cache */

/* where a drive really is: file managers do not go by Wine's links; the caller frees it with HeapFree */
char *get_real_unix_name(const WCHAR *path)
{
    ULONGLONG buffer[128];
    struct mountmgr_unix_drive *drive = (struct mountmgr_unix_drive *)buffer;
    char *name = wine_get_unix_file_name(path), *link, *ret = NULL;
    const char *mount;
    HANDLE mountmgr;
    DWORD size;

    if (!name || !(link = strstr(name, "/dosdevices/")) || link[13] != ':' || !link[12]) return name;
    memset(buffer, 0, sizeof(buffer));
    drive->letter = link[12];
    if ((mountmgr = CreateFileW(MOUNTMGR_DOS_DEVICE_NAME, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL))
        == INVALID_HANDLE_VALUE) return name;
    if (DeviceIoControl(mountmgr, IOCTL_MOUNTMGR_QUERY_UNIX_DRIVE, drive, sizeof(*drive), drive, sizeof(buffer) - 1, &size, NULL) &&
        drive->mount_point_offset && (ret = HeapAlloc(GetProcessHeap(), 0, strlen(name) + sizeof(buffer) + 1)))
    {
        mount = (const char *)drive + drive->mount_point_offset;
        if (mount[0] == '/') sprintf(ret, "%s%s", strcmp(mount, "/") ? mount : "", link + 14);
        else if (!strncmp(mount, "../", 3)) sprintf(ret, "%.*s/%s%s", (int)(link - name), name, mount + 3, link + 14);
        else
        {
            HeapFree(GetProcessHeap(), 0, ret);
            ret = NULL;
        }
    }
    CloseHandle(mountmgr);
    if (!ret) return name;
    HeapFree(GetProcessHeap(), 0, name);
    return ret;
}

/* The URI as GLib writes it, which is what the names in the cache come from. */
static char *get_uri(const WCHAR *path)
{
    static const char as_they_are[] = "!$&'()*+,-./:=@_~";
    static const char hex[] = "0123456789ABCDEF";
    char *name = get_real_unix_name(path), *ret, *p;
    const unsigned char *src;

    if (!name) return NULL;
    if ((ret = malloc(3 * strlen(name) + 8)))
    {
        strcpy(ret, "file://");
        for (p = ret + 7, src = (unsigned char *)name; *src; src++)
        {
            if ((*src >= 'a' && *src <= 'z') || (*src >= 'A' && *src <= 'Z') || (*src >= '0' && *src <= '9') || strchr(as_they_are, *src)) *p++ = *src;
            else
            {
                *p++ = '%';
                *p++ = hex[*src >> 4];
                *p++ = hex[*src & 15];
            }
        }
        *p = 0;
    }
    HeapFree(GetProcessHeap(), 0, name);
    return ret;
}

static BOOL get_cache_folder(WCHAR *folder, UINT size)
{
    const WCHAR *home = _wgetenv(L"WINEHOMEDIR"), *cache = _wgetenv(L"WINE_HOST_XDG_CACHE_HOME");
    WCHAR *p;
    int len;

    if (cache && cache[0] == '/') len = swprintf(folder, size, L"\\\\?\\unix%s/thumbnails/normal", cache);
    else if (home) len = swprintf(folder, size, L"%s/.cache/thumbnails/normal", home);
    else return FALSE;
    if (len < 0 || len + 48 > size) return FALSE;
    folder[1] = '\\';   /* \??\ is \\?\ */
    for (p = folder; *p; p++) if (*p == '/') *p = '\\';
    return TRUE;
}

static BOOL get_cache_file(const char *uri, WCHAR *file, UINT size)
{
    MD5_CTX md5;
    UINT i, len;

    if (!get_cache_folder(file, size)) return FALSE;
    MD5Init(&md5);
    MD5Update(&md5, (const unsigned char *)uri, strlen(uri));
    MD5Final(&md5);
    len = wcslen(file);
    file[len++] = '\\';
    for (i = 0; i < 16; i++) len += swprintf(file + len, size - len, L"%02x", md5.digest[i]);
    wcscpy(file + len, L".png");
    return TRUE;
}

static BYTE *read_file(const WCHAR *path, DWORD *size)
{
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    BYTE *data = NULL;

    if (file == INVALID_HANDLE_VALUE) return NULL;
    *size = GetFileSize(file, NULL);
    if (*size && *size < 1 << 20 && (data = malloc(*size)) && (!ReadFile(file, data, *size, size, NULL) || !*size))
    {
        free(data);
        data = NULL;
    }
    CloseHandle(file);
    return data;
}

static ULONG get_big_endian(const BYTE *p) { return (p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3]; }
static void put_big_endian(BYTE *p, ULONG value) { p[0] = value >> 24; p[1] = value >> 16; p[2] = value >> 8; p[3] = value; }

/* whether a text of a PNG file has this value */
static BOOL png_has_text(const BYTE *png, DWORD size, const char *key, const char *value)
{
    DWORD pos = 8, len, key_len = strlen(key) + 1;

    while (pos + 12 <= size && (len = get_big_endian(png + pos)) <= size - pos - 12)
    {
        const char *text = (const char *)png + pos + 8;

        if (!memcmp(png + pos + 4, "tEXt", 4) && len >= key_len && !memcmp(text, key, key_len))
            return len - key_len == strlen(value) && !memcmp(text + key_len, value, len - key_len);
        pos += len + 12;
    }
    return FALSE;
}

static UINT add_png_text(BYTE *dst, const char *key, const char *value)
{
    UINT key_len = strlen(key) + 1, len = key_len + strlen(value);

    put_big_endian(dst, len);
    memcpy(dst + 4, "tEXt", 4);
    memcpy(dst + 8, key, key_len);
    memcpy(dst + 8 + key_len, value, len - key_len);
    put_big_endian(dst + 8 + len, RtlComputeCrc32(0, dst + 4, len + 4));
    return len + 12;
}

static GpImage *load_from_memory(const BYTE *data, DWORD size)
{
    GpImage *image = NULL;
    IStream *stream;

    if ((stream = SHCreateMemStream(data, size)))
    {
        if (GdipLoadImageFromStream(stream, &image)) image = NULL;
        IStream_Release(stream);
    }
    return image;
}

/* For what is only the user's, as pictures of private files are and what is in the Recycle Bin; the caller frees it with LocalFree */
PSECURITY_DESCRIPTOR get_private_descriptor(void)
{
    PSECURITY_DESCRIPTOR sd = NULL;
    BYTE buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    WCHAR sddl[2 * SECURITY_MAX_SID_SIZE + 32], *sid;
    DWORD size;

    if (!GetTokenInformation(GetCurrentProcessToken(), TokenUser, buffer, sizeof(buffer), &size) ||
        !ConvertSidToStringSidW(((TOKEN_USER *)buffer)->User.Sid, &sid)) return NULL;
    swprintf(sddl, ARRAY_SIZE(sddl), L"D:P(A;OICI;FA;;;%s)", sid);
    LocalFree(sid);
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &sd, NULL)) return NULL;
    return sd;
}

/* A program that reads it meanwhile sees the old file or the whole new one. */
static void write_cache(const WCHAR *file, GpImage *image, const char *uri, const char *mtime)
{
    static const CLSID png_encoder = { 0x557cf406, 0x1a04, 0x11d3, { 0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e } };
    SECURITY_ATTRIBUTES sa = { sizeof(sa) };
    WCHAR folder[MAX_PATH], temp[MAX_PATH];
    LARGE_INTEGER zero = {{0}};
    IStream *stream;
    STATSTG stat;
    BYTE *data;
    ULONG size, pos;
    HANDLE handle;

    if (CreateStreamOnHGlobal(NULL, TRUE, &stream)) return;
    if (!GdipSaveImageToStream(image, stream, &png_encoder, NULL) && !IStream_Stat(stream, &stat, STATFLAG_NONAME) &&
        (size = stat.cbSize.LowPart) > 33 && (data = malloc(size + strlen(uri) + 128)))
    {
        IStream_Seek(stream, zero, STREAM_SEEK_SET, NULL);
        /* the texts go after the header, which is always 25 bytes behind the signature */
        IStream_Read(stream, data, 33, NULL);
        pos = 33;
        pos += add_png_text(data + pos, "Thumb::URI", uri);
        pos += add_png_text(data + pos, "Thumb::MTime", mtime);
        pos += add_png_text(data + pos, "Software", "WineExplorer");
        IStream_Read(stream, data + pos, size - 33, &size);
        pos += size;

        lstrcpynW(folder, file, ARRAY_SIZE(folder));
        PathRemoveFileSpecW(folder);
        if ((sa.lpSecurityDescriptor = get_private_descriptor()))
        {
            SHCreateDirectoryExW(NULL, folder, &sa);
            swprintf(temp, ARRAY_SIZE(temp), L"%s\\wex%08x.tmp", folder, GetCurrentThreadId());
            handle = CreateFileW(temp, GENERIC_WRITE, 0, &sa, CREATE_ALWAYS, 0, NULL);
            if (handle != INVALID_HANDLE_VALUE)
            {
                BOOL ok = WriteFile(handle, data, pos, &size, NULL) && size == pos;
                CloseHandle(handle);
                if (!ok || !MoveFileExW(temp, file, MOVEFILE_REPLACE_EXISTING)) DeleteFileW(temp);
            }
            LocalFree(sa.lpSecurityDescriptor);
        }
        free(data);
    }
    IStream_Release(stream);
}

static void fit(UINT cx, UINT cy, UINT max_w, UINT max_h, UINT *w, UINT *h)
{
    if (cx <= max_w && cy <= max_h) { *w = cx; *h = cy; }
    else if ((ULONGLONG)cx * max_h >= (ULONGLONG)cy * max_w) { *w = max_w; *h = max(1, (UINT)((ULONGLONG)cy * max_w / cx)); }
    else { *h = max_h; *w = max(1, (UINT)((ULONGLONG)cx * max_h / cy)); }
}

/* a picture in the size of the cache: from there, or from the file and put there */
static GpImage *load_small_image(const WCHAR *path)
{
    GpImage *image = NULL, *reduced = NULL;
    WIN32_FILE_ATTRIBUTE_DATA info;
    WCHAR file[MAX_PATH] = L"";
    GpGraphics *graphics;
    ULONGLONG time;
    char mtime[24], *uri;
    UINT cx, cy, w, h;
    BYTE *data;
    DWORD size;

    if (!GetFileAttributesExW(path, GetFileExInfoStandard, &info)) return NULL;
    time = ((ULONGLONG)info.ftLastWriteTime.dwHighDateTime << 32) | info.ftLastWriteTime.dwLowDateTime;
    sprintf(mtime, "%I64d", (LONGLONG)(time - 116444736000000000) / 10000000);
    uri = get_uri(path);
    if (uri && !strstr(uri, "/.cache/thumbnails/") && get_cache_file(uri, file, ARRAY_SIZE(file)) && (data = read_file(file, &size)))
    {
        if (png_has_text(data, size, "Thumb::MTime", mtime) && png_has_text(data, size, "Thumb::URI", uri)) image = load_from_memory(data, size);
        free(data);
        if (image)
        {
            free(uri);
            return image;
        }
    }

    if (GdipLoadImageFromFile(path, &image)) image = NULL;
    if (image && !GdipGetImageWidth(image, &cx) && !GdipGetImageHeight(image, &cy) && (cx > CACHE_SIZE || cy > CACHE_SIZE))
    {
        fit(cx, cy, CACHE_SIZE, CACHE_SIZE, &w, &h);
        if (!GdipCreateBitmapFromScan0(w, h, 0, PixelFormat32bppARGB, NULL, (GpBitmap **)&reduced) && !GdipGetImageGraphicsContext(reduced, &graphics))
        {
            GdipSetInterpolationMode(graphics, InterpolationModeHighQualityBicubic);
            if (!GdipDrawImageRectI(graphics, image, 0, 0, w, h))
            {
                GdipDisposeImage(image);
                image = reduced;
                reduced = NULL;
            }
            GdipDeleteGraphics(graphics);
        }
        if (reduced) GdipDisposeImage(reduced);
        else if (uri && file[0]) write_cache(file, image, uri, mtime);
    }
    free(uri);
    return image;
}

/* ---- drawing */

BOOL is_thumbnail_picture(const WCHAR *path)
{
    static const WCHAR *const exts[] = { L".bmp", L".dib", L".jpg", L".jpeg", L".jpe", L".jfif", L".gif", L".png", L".tif", L".tiff",
                                         L".ico", L".emf", L".wmf" };
    const WCHAR *ext = PathFindExtensionW(path);
    UINT i;

    for (i = 0; i < ARRAY_SIZE(exts); i++) if (!wcsicmp(ext, exts[i])) return TRUE;
    return FALSE;
}

/* a picture scaled into rc, smaller ones keeping their size */
BOOL draw_picture(HDC hdc, const WCHAR *path, const RECT *rc)
{
    UINT cx, cy, w, h, maxw = rc->right - rc->left, maxh = rc->bottom - rc->top;
    GpImage *image = NULL;
    GpGraphics *graphics;
    BOOL drawn = FALSE;

    if (maxw <= CACHE_SIZE && maxh <= CACHE_SIZE) image = load_small_image(path);
    else if (GdipLoadImageFromFile(path, &image)) image = NULL;
    if (!image) return FALSE;
    if (!GdipGetImageWidth(image, &cx) && !GdipGetImageHeight(image, &cy) && cx && cy && !GdipCreateFromHDC(hdc, &graphics))
    {
        fit(cx, cy, maxw, maxh, &w, &h);
        GdipSetInterpolationMode(graphics, InterpolationModeHighQualityBicubic);
        drawn = !GdipDrawImageRectI(graphics, image, rc->left + (maxw - w) / 2, rc->top + (maxh - h) / 2, w, h);
        GdipDeleteGraphics(graphics);
    }
    GdipDisposeImage(image);
    return drawn;
}

/* the folder icon as the shell shows folders: the one of Shell Icons (the genuine XP pack), else shell32's */
static HICON folder_icon(int size)
{
    WCHAR value[MAX_PATH + 16] = {0}, *comma;
    DWORD len = sizeof(value);
    HICON icon = NULL;

    /* value 3: the index of the closed folder */
    if (!RegGetValueW(HKEY_LOCAL_MACHINE, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Shell Icons", L"3",
                      RRF_RT_REG_SZ, NULL, value, &len) && (comma = wcsrchr(value, ',')))
    {
        WCHAR file[MAX_PATH];
        HMODULE module;
        int id = _wtoi(comma + 1);

        *comma = 0;
        ExpandEnvironmentStringsW(value, file, ARRAY_SIZE(file));
        if ((module = LoadLibraryExW(file, NULL, LOAD_LIBRARY_AS_DATAFILE)))
        {
            if (id < 0) icon = LoadImageW(module, MAKEINTRESOURCEW(-id), IMAGE_ICON, size, size, 0);
            else PrivateExtractIconsW(file, id, size, size, &icon, NULL, 1, 0);
            FreeLibrary(module);
        }
    }
    TRACE("Shell Icons folder: %s -> %p\n", debugstr_w(value), icon);
    if (!icon) icon = LoadImageW(shell32_hInstance, MAKEINTRESOURCEW(IDI_SHELL_FOLDER), IMAGE_ICON, size, size, 0);
    return icon;
}

/* Windows XP shows a folder in Thumbnails as a large folder holding small pictures of up to four of its pictures */
static BOOL draw_folder_thumbnail(HDC hdc, const WCHAR *dir)
{
    WCHAR pattern[MAX_PATH], file[MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE find;
    HICON icon;
    int count = 0;

    swprintf(pattern, ARRAY_SIZE(pattern), L"%s\\*", dir);
    if ((find = FindFirstFileW(pattern, &fd)) == INVALID_HANDLE_VALUE) return FALSE;
    /* the folder, as large as the thumbnail */
    if ((icon = folder_icon(THUMBNAIL_SIZE - 8)))
    {
        DrawIconEx(hdc, 4, 4, icon, THUMBNAIL_SIZE - 8, THUMBNAIL_SIZE - 8, 0, NULL, DI_NORMAL);
        DestroyIcon(icon);
    }
    do
    {
        RECT cell;
        int col = count % 2, row = count / 2;

        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || !is_thumbnail_picture(fd.cFileName)) continue;
        swprintf(file, ARRAY_SIZE(file), L"%s\\%s", dir, fd.cFileName);
        /* two by two in the body of the folder */
        SetRect(&cell, 18 + col * 31, 30 + row * 26, 18 + col * 31 + 29, 30 + row * 26 + 24);
        if (draw_picture(hdc, file, &cell)) count++;
    } while (count < 4 && FindNextFileW(find, &fd));
    FindClose(find);
    return TRUE;
}

/* The picture of an item as Windows XP shows it in Thumbnails: an image scaled into a white square with a gray frame, or a 48 pixel icon in
 * that square. */
HBITMAP make_thumbnail(const WCHAR *path, BOOL folder, HICON icon)
{
    HDC screen = GetDC(NULL), hdc = CreateCompatibleDC(screen);
    HBITMAP bitmap = CreateCompatibleBitmap(screen, THUMBNAIL_SIZE, THUMBNAIL_SIZE), old;
    RECT rc = { 0, 0, THUMBNAIL_SIZE, THUMBNAIL_SIZE }, inside = { 3, 3, THUMBNAIL_SIZE - 3, THUMBNAIL_SIZE - 3 };
    HBRUSH frame = CreateSolidBrush(RGB(0xd0, 0xd0, 0xbf));
    BOOL drawn = TRUE;

    old = SelectObject(hdc, bitmap);
    FillRect(hdc, &rc, GetStockObject(WHITE_BRUSH));
    FrameRect(hdc, &rc, frame);
    DeleteObject(frame);
    if (icon) DrawIconEx(hdc, (THUMBNAIL_SIZE - 48) / 2, (THUMBNAIL_SIZE - 48) / 2, icon, 48, 48, 0, NULL, DI_NORMAL);
    else if (path) drawn = folder ? draw_folder_thumbnail(hdc, path) : draw_picture(hdc, path, &inside);
    SelectObject(hdc, old);
    DeleteDC(hdc);
    ReleaseDC(NULL, screen);
    if (drawn) return bitmap;
    DeleteObject(bitmap);
    return NULL;
}

/* ---- the threads */

struct thumbnail_client
{
    LONG refs;
    LONG generation;   /* of the folder that is shown: what was asked before is not wanted any more */
    HWND hwnd;
    UINT msg;
};

struct thumbnail_job
{
    struct list entry;
    struct thumbnail_client *client;
    LONG generation;
    int index;
    BOOL folder;
    HBITMAP bitmap;
    WCHAR path[MAX_PATH];
};

static struct list jobs = LIST_INIT(jobs);
static SRWLOCK jobs_lock = SRWLOCK_INIT;
static CONDITION_VARIABLE jobs_wake = CONDITION_VARIABLE_INIT;
static unsigned int workers, idle_workers;

static void release_client(struct thumbnail_client *client)
{
    if (!InterlockedDecrement(&client->refs)) free(client);
}

static void free_job(struct thumbnail_job *job)
{
    if (job->bitmap) DeleteObject(job->bitmap);
    release_client(job->client);
    free(job);
}

static void do_job(struct thumbnail_job *job)
{
    WCHAR target[MAX_PATH];
    const WCHAR *path = job->path;

    if (job->generation == job->client->generation)
    {
        /* a folder shortcut such as My Pictures shows its target */
        if (job->folder && get_folder_shortcut_target(path, target)) path = target;
        job->bitmap = make_thumbnail(path, job->folder, NULL);
    }
    if (!job->bitmap || job->generation != job->client->generation || !PostMessageW(job->client->hwnd, job->client->msg, 0, (LPARAM)job)) free_job(job);
}

static DWORD CALLBACK worker_thread(void *module)
{
    struct GdiplusStartupInput input = { 1 };
    struct thumbnail_job *job;
    ULONG_PTR token;
    BOOL ok = TRUE;

    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    if (GdiplusStartup(&token, &input, NULL)) token = 0;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    AcquireSRWLockExclusive(&jobs_lock);
    for (;;)
    {
        idle_workers++;
        while (list_empty(&jobs) && ok) ok = SleepConditionVariableSRW(&jobs_wake, &jobs_lock, 10000, 0);
        idle_workers--;
        if (list_empty(&jobs)) break;
        ok = TRUE;
        job = LIST_ENTRY(list_head(&jobs), struct thumbnail_job, entry);
        list_remove(&job->entry);
        ReleaseSRWLockExclusive(&jobs_lock);
        do_job(job);
        AcquireSRWLockExclusive(&jobs_lock);
    }
    workers--;
    ReleaseSRWLockExclusive(&jobs_lock);
    if (token) GdiplusShutdown(token);
    CoUninitialize();
    FreeLibraryAndExitThread(module, 0);
}

struct thumbnail_client *create_thumbnail_client(HWND hwnd, UINT msg)
{
    struct thumbnail_client *client;

    if (!(client = calloc(1, sizeof(*client)))) return NULL;
    client->refs = 1;
    client->hwnd = hwnd;
    client->msg = msg;
    return client;
}

/* Another folder, or the view goes. */
void reset_thumbnail_client(struct thumbnail_client *client, BOOL destroy)
{
    if (!client) return;
    InterlockedIncrement(&client->generation);
    if (destroy) release_client(client);
}

/* The message with the picture for index comes when it is made: get_thumbnail_result. */
void request_thumbnail(struct thumbnail_client *client, int index, const WCHAR *path, BOOL folder)
{
    struct thumbnail_job *job;
    HMODULE module;
    HANDLE thread;
    SYSTEM_INFO info;

    if (!client || !(job = calloc(1, sizeof(*job)))) return;
    InterlockedIncrement(&client->refs);
    job->client = client;
    job->generation = client->generation;
    job->index = index;
    job->folder = folder;
    lstrcpynW(job->path, path, ARRAY_SIZE(job->path));

    AcquireSRWLockExclusive(&jobs_lock);
    list_add_head(&jobs, &job->entry);   /* what was scrolled to last is looked at now */
    if (idle_workers) WakeConditionVariable(&jobs_wake);
    else
    {
        GetSystemInfo(&info);
        if (workers < min(info.dwNumberOfProcessors, MAX_WORKERS) &&
            GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (const WCHAR *)worker_thread, &module))
        {
            if ((thread = CreateThread(NULL, 0, worker_thread, module, 0, NULL)))
            {
                workers++;
                CloseHandle(thread);
            }
            else FreeLibrary(module);
        }
    }
    ReleaseSRWLockExclusive(&jobs_lock);
}

/* The caller frees the bitmap. NULL: it is for a folder that is not shown any more. */
HBITMAP get_thumbnail_result(struct thumbnail_client *client, LPARAM lparam, int *index)
{
    struct thumbnail_job *job = (struct thumbnail_job *)lparam;
    HBITMAP bitmap = NULL;

    if (job->client == client && job->generation == client->generation)
    {
        bitmap = job->bitmap;
        job->bitmap = NULL;
        *index = job->index;
    }
    free_job(job);
    return bitmap;
}

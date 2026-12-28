/*
 * Queue Manager (BITS) files on the disk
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

/* A file is transferred into a hidden temporary file in the folder of the target, and Complete renames it. The folder is known by
 * its identity from AddFile on: when there is another one under its name later, nothing in that one is touched. */

#include <stdarg.h>

#include "ntstatus.h"
#define WIN32_NO_STATUS
#include "windef.h"
#include "winbase.h"
#include "winternl.h"
#include "winioctl.h"
#define COBJMACROS
#include "qmgr.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(qmgr);

#define MAX_REMOTE_NAME 2200

typedef HRESULT (*file_operation)(BackgroundCopyFileImpl *file, HANDLE *handle);

/* Every access to the files of a job goes through here. They belong to the owner of the job, whose rights should count; for now the
 * service does it as itself. */
static HRESULT as_owner(BackgroundCopyFileImpl *file, file_operation operation, HANDLE *handle)
{
    return operation(file, handle);
}

static HRESULT last_error(void)
{
    DWORD error = GetLastError();
    return error ? HRESULT_FROM_WIN32(error) : E_FAIL;
}

static HRESULT hresult_from_status(NTSTATUS status)
{
    return status ? HRESULT_FROM_WIN32(RtlNtStatusToDosError(status)) : S_OK;
}

static BOOL is_drive_letter(WCHAR c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

/* \\server\share\file */
static BOOL is_share_path(const WCHAR *path)
{
    const WCHAR *share;

    if (path[0] != '\\' || path[1] != '\\' || !path[2] || path[2] == '\\') return FALSE;
    if (!(share = wcschr(path + 2, '\\')) || share[1] == '\\') return FALSE;
    return (share = wcschr(share + 1, '\\')) && share[1];
}

BOOL is_http_url(const WCHAR *url)
{
    return !wcsnicmp(url, L"http:", 5) || !wcsnicmp(url, L"https:", 6);
}

/* The path in the name of a local source, which may be a file: address. Windows takes a %20 in it as it is. */
static const WCHAR *get_source_path(const WCHAR *name)
{
    if (wcsnicmp(name, L"file:", 5)) return name;
    name += 5;
    if (name[0] == '/' && name[1] == '/')
    {
        name += 2;
        if (name[0] == '/' && is_drive_letter(name[1]) && name[2] == ':') name++;
        else if (name[0] != '\\' && !(is_drive_letter(name[0]) && name[1] == ':')) name -= 2; /* a server */
    }
    return name;
}

/* The same names are refused as on Windows. */
static HRESULT check_remote_name(const WCHAR *name)
{
    WCHAR *path, *p;
    HRESULT hr = E_INVALIDARG;

    if (!name || !name[0] || lstrlenW(name) > MAX_REMOTE_NAME) return E_INVALIDARG;
    if (is_http_url(name)) return S_OK;

    if (!(path = wcsdup(get_source_path(name)))) return E_OUTOFMEMORY;
    for (p = path; *p; p++) if (*p == '/') *p = '\\';
    if (is_drive_letter(path[0]) && path[1] == ':' && path[2] == '\\') hr = S_OK;
    else if (wcsncmp(path, L"\\\\.\\", 4) && is_share_path(path)) hr = S_OK;
    free(path);
    return hr;
}

static HRESULT check_local_name(const WCHAR *name)
{
    int len;

    if (!name || !(len = lstrlenW(name)) || len >= MAX_PATH || name[len - 1] == '\\' || name[len - 1] == '/')
        return E_INVALIDARG;
    if (is_drive_letter(name[0]) && name[1] == ':' && name[2] == '\\') return S_OK;
    if (!wcsncmp(name, L"\\\\?\\", 4))
    {
        if (is_drive_letter(name[4]) && name[5] == ':' && name[6] == '\\') return S_OK;
        if (!wcsnicmp(name + 4, L"UNC\\", 4)) return S_OK;
        return HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
    }
    if (!wcsncmp(name, L"\\\\.\\", 4)) return E_ACCESSDENIED;
    return is_share_path(name) ? S_OK : E_INVALIDARG;
}

static HRESULT get_file_id(HANDLE handle, struct file_id *id)
{
    BY_HANDLE_FILE_INFORMATION info;

    if (!GetFileInformationByHandle(handle, &info)) return last_error();
    id->volume = info.dwVolumeSerialNumber;
    id->index_high = info.nFileIndexHigh;
    id->index_low = info.nFileIndexLow;
    return S_OK;
}

static BOOL is_same_file(const struct file_id *a, const struct file_id *b)
{
    return a->volume == b->volume && a->index_high == b->index_high && a->index_low == b->index_low;
}

/* While the folder is open, no other one can take its place. */
static HRESULT open_folder(const BackgroundCopyFileImpl *file, struct file_id *id, HANDLE *folder)
{
    HRESULT hr;

    *folder = CreateFileW(file->folder, FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
                          NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (*folder == INVALID_HANDLE_VALUE) return last_error();
    if (FAILED(hr = get_file_id(*folder, id))) CloseHandle(*folder);
    return hr;
}

static HRESULT open_same_folder(const BackgroundCopyFileImpl *file, HANDLE *folder)
{
    struct file_id id;
    HRESULT hr;

    if (FAILED(hr = open_folder(file, &id, folder))) return hr;
    if (is_same_file(&id, &file->folder_id)) return S_OK;

    WARN("%s is another folder now\n", debugstr_w(file->folder));
    CloseHandle(*folder);
    return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
}

/* with a handle of the folder, not by the path */
static HRESULT open_temp_name(const BackgroundCopyFileImpl *file, HANDLE folder, ACCESS_MASK access, HANDLE *handle)
{
    OBJECT_ATTRIBUTES attr;
    UNICODE_STRING name;
    IO_STATUS_BLOCK io;

    if (!file->temp_name[0]) return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    RtlInitUnicodeString(&name, file->temp_name);
    InitializeObjectAttributes(&attr, &name, OBJ_CASE_INSENSITIVE, folder, NULL);
    return hresult_from_status(NtOpenFile(handle, access | FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES | SYNCHRONIZE,
                                          &attr, &io, FILE_SHARE_READ,
                                          FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE | FILE_OPEN_REPARSE_POINT));
}

/* A file of somebody else that has the name now is not ours. */
static HRESULT open_temp(const BackgroundCopyFileImpl *file, HANDLE folder, ACCESS_MASK access, HANDLE *handle)
{
    struct file_id id;
    HRESULT hr;

    if (FAILED(hr = open_temp_name(file, folder, access, handle))) return hr;
    if (SUCCEEDED(hr = get_file_id(*handle, &id)))
    {
        if (is_same_file(&id, &file->temp_id)) return S_OK;
        WARN("%s is another file now\n", debugstr_w(file->temp_name));
        hr = HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    }
    CloseHandle(*handle);
    return hr;
}

static BOOL set_attributes(HANDLE handle, DWORD attributes)
{
    FILE_BASIC_INFO info = {{{0}}};

    info.FileAttributes = attributes;
    return SetFileInformationByHandle(handle, FileBasicInfo, &info, sizeof(info));
}

static BOOL delete_by_handle(HANDLE handle)
{
    FILE_DISPOSITION_INFO info = {TRUE};

    return SetFileInformationByHandle(handle, FileDispositionInfo, &info, sizeof(info));
}

/* The folder must be the open one. */
static HRESULT make_temp(BackgroundCopyFileImpl *file, HANDLE folder)
{
    HANDLE handle;
    HRESULT hr;

    if (SUCCEEDED(hr = open_temp_name(file, folder, 0, &handle)) && FAILED(hr = get_file_id(handle, &file->temp_id)))
        CloseHandle(handle);
    if (FAILED(hr))
    {
        file->temp_name[0] = 0;
        return hr;
    }
    /* a file system without this attribute shows it, which does no harm */
    if (!set_attributes(handle, FILE_ATTRIBUTE_HIDDEN)) WARN("%s: not hidden, error %lu\n", debugstr_w(file->temp_name), GetLastError());
    CloseHandle(handle);
    return S_OK;
}

static HRESULT get_temp_name(BackgroundCopyFileImpl *file)
{
    WCHAR name[MAX_PATH];
    DWORD error;

    /* room for BITxxxx.tmp */
    if (lstrlenW(file->folder) > MAX_PATH - 14) return HRESULT_FROM_WIN32(ERROR_BUFFER_OVERFLOW);
    SetLastError(ERROR_SUCCESS);
    if (!GetTempFileNameW(file->folder, L"BIT", 0, name)) return last_error();
    /* our GetTempFileNameW gives a name also when it could not make the file */
    error = GetLastError();
    if (error && error != ERROR_FILE_EXISTS && error != ERROR_ALREADY_EXISTS && error != ERROR_SHARING_VIOLATION)
        return HRESULT_FROM_WIN32(error);
    lstrcpynW(file->temp_name, wcsrchr(name, '\\') + 1, ARRAY_SIZE(file->temp_name));
    return S_OK;
}

/* AddFile: check the target, and make the temporary file beside it */
static HRESULT do_prepare(BackgroundCopyFileImpl *file, HANDLE *unused)
{
    DWORD attributes;
    HANDLE handle;
    HRESULT hr;

    /* the rights of the folder count in Complete, so this one would be replaced */
    attributes = GetFileAttributesW(file->target);
    if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_DIRECTORY)))
        return E_ACCESSDENIED;

    /* Windows, too, refuses a target that anybody has open */
    handle = CreateFileW(file->target, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
    else if (GetLastError() != ERROR_FILE_NOT_FOUND && GetLastError() != ERROR_PATH_NOT_FOUND) return last_error();

    if (FAILED(hr = get_temp_name(file))) return hr;
    if (FAILED(hr = open_folder(file, &file->folder_id, &handle))) return hr;
    hr = make_temp(file, handle);
    CloseHandle(handle);
    return hr;
}

/* For writing on after the bytes that were transferred. Somebody may have deleted the file that AddFile has made: then from the
 * start. Its size tells nothing, that is the whole one from the beginning. */
static HRESULT do_open_temp(BackgroundCopyFileImpl *file, HANDLE *handle)
{
    LARGE_INTEGER size, pos;
    HANDLE folder;
    HRESULT hr;

    file->temp_pos = file->fileProgress.BytesTransferred;

    if (FAILED(hr = open_same_folder(file, &folder))) return hr;
    hr = open_temp(file, folder, GENERIC_WRITE, handle);
    if (hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND))
    {
        if (SUCCEEDED(hr = get_temp_name(file)) && SUCCEEDED(hr = make_temp(file, folder)))
            hr = open_temp(file, folder, GENERIC_WRITE, handle);
        file->temp_pos = 0;
    }
    if (SUCCEEDED(hr))
    {
        if (!GetFileSizeEx(*handle, &size) || size.QuadPart < file->temp_pos) file->temp_pos = 0;
        pos.QuadPart = file->temp_pos;
        if (!SetFilePointerEx(*handle, pos, NULL, FILE_BEGIN) || (!file->temp_pos && !SetEndOfFile(*handle)))
        {
            hr = last_error();
            CloseHandle(*handle);
        }
    }
    CloseHandle(folder);
    return hr;
}

/* After a start of the service: is what the job had transferred still there? */
static HRESULT do_check_temp(BackgroundCopyFileImpl *file, HANDLE *unused)
{
    HANDLE folder, handle;
    LARGE_INTEGER size;
    struct file_id id;
    BOOL good = FALSE;
    HRESULT hr;

    /* a drive that is not there now may come back */
    if (FAILED(hr = open_folder(file, &id, &folder))) return hr;
    /* the folder of this name, from now on; not every file system has the same numbers after a restart */
    if (!is_same_file(&id, &file->folder_id)) WARN("%s is another folder\n", debugstr_w(file->folder));
    file->folder_id = id;
    if (SUCCEEDED(open_temp(file, folder, 0, &handle)))
    {
        good = GetFileSizeEx(handle, &size) && size.QuadPart >= file->safe_pos &&
               (!file->transferred || size.QuadPart == file->fileProgress.BytesTotal);
        CloseHandle(handle);
    }
    else file->temp_name[0] = 0;
    CloseHandle(folder);
    return good ? S_OK : S_FALSE;
}

static HRESULT do_flush(BackgroundCopyFileImpl *file, HANDLE *unused)
{
    HANDLE folder, handle;
    HRESULT hr;

    if (FAILED(hr = open_same_folder(file, &folder))) return hr;
    if (SUCCEEDED(hr = open_temp(file, folder, GENERIC_WRITE, &handle)))
    {
        if (!FlushFileBuffers(handle)) hr = last_error();
        CloseHandle(handle);
    }
    CloseHandle(folder);
    return hr;
}

static HRESULT do_open_source(BackgroundCopyFileImpl *file, HANDLE *handle)
{
    /* whoever is behind the name may see who we are, not act as us */
    *handle = CreateFileW(get_source_path(file->info.RemoteName), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL,
                          OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, NULL);
    if (*handle == INVALID_HANDLE_VALUE) return last_error();
    if (GetFileType(*handle) == FILE_TYPE_DISK) return S_OK;
    CloseHandle(*handle);
    return E_ACCESSDENIED;
}

/* After a crash in Complete: the temporary file may have its new name already. */
static BOOL is_target_ours(const BackgroundCopyFileImpl *file, HANDLE folder)
{
    const WCHAR *name = file->target + lstrlenW(file->folder);
    OBJECT_ATTRIBUTES attr;
    UNICODE_STRING str;
    IO_STATUS_BLOCK io;
    struct file_id id;
    HANDLE handle;
    BOOL ret;

    RtlInitUnicodeString(&str, name);
    InitializeObjectAttributes(&attr, &str, OBJ_CASE_INSENSITIVE, folder, NULL);
    if (NtOpenFile(&handle, FILE_READ_ATTRIBUTES | SYNCHRONIZE, &attr, &io, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                   FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE | FILE_OPEN_REPARSE_POINT)) return FALSE;
    ret = SUCCEEDED(get_file_id(handle, &id)) && is_same_file(&id, &file->temp_id);
    CloseHandle(handle);
    return ret;
}

/* The target is the old file or the new one at any time, also when this fails. */
static HRESULT do_rename(BackgroundCopyFileImpl *file, HANDLE *unused)
{
    const WCHAR *name = file->target + lstrlenW(file->folder);
    ULONG len = lstrlenW(name) * sizeof(WCHAR), size = offsetof(FILE_RENAME_INFORMATION, FileName) + len;
    FILE_RENAME_INFORMATION *rename;
    HANDLE folder, handle;
    IO_STATUS_BLOCK io;
    HRESULT hr;

    if (!(rename = calloc(1, max(size, sizeof(*rename))))) return E_OUTOFMEMORY;
    if (FAILED(hr = open_same_folder(file, &folder)))
    {
        free(rename);
        return hr;
    }
    if (SUCCEEDED(hr = open_temp(file, folder, DELETE, &handle)))
    {
        /* first, so that a crash does not leave a target that nobody sees */
        set_attributes(handle, FILE_ATTRIBUTE_ARCHIVE);
        rename->ReplaceIfExists = TRUE;
        rename->RootDirectory = folder;
        rename->FileNameLength = len;
        memcpy(rename->FileName, name, len);
        hr = hresult_from_status(NtSetInformationFile(handle, &io, rename, max(size, sizeof(*rename)), FileRenameInformation));
        if (FAILED(hr)) set_attributes(handle, FILE_ATTRIBUTE_HIDDEN);
        else if (file->attributes) set_attributes(handle, FILE_ATTRIBUTE_ARCHIVE | file->attributes);
        CloseHandle(handle);
    }
    else if (hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) && is_target_ours(file, folder)) hr = S_OK;
    CloseHandle(folder);
    free(rename);
    if (FAILED(hr)) WARN("%s -> %s: %#lx\n", debugstr_w(file->temp_name), debugstr_w(file->target), hr);
    else file->temp_name[0] = 0;
    return hr;
}

static HRESULT do_delete(BackgroundCopyFileImpl *file, HANDLE *unused)
{
    HANDLE folder, handle;
    HRESULT hr;

    if (!file->temp_name[0]) return S_OK;
    if (SUCCEEDED(hr = open_same_folder(file, &folder)))
    {
        if (SUCCEEDED(hr = open_temp(file, folder, DELETE, &handle)))
        {
            if (!delete_by_handle(handle)) hr = last_error();
            CloseHandle(handle);
        }
        CloseHandle(folder);
    }
    if (hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) || hr == HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND)) hr = S_OK;
    if (FAILED(hr)) WARN("%s in %s: %#lx\n", debugstr_w(file->temp_name), debugstr_w(file->folder), hr);
    else file->temp_name[0] = 0;
    return hr;
}

HRESULT check_file_names(const BG_FILE_INFO *info)
{
    HRESULT hr = check_remote_name(info->RemoteName);
    return FAILED(hr) ? hr : check_local_name(info->LocalName);
}

HRESULT set_target_name(BackgroundCopyFileImpl *file)
{
    WCHAR *name;
    DWORD len;

    if (!(len = GetFullPathNameW(file->info.LocalName, 0, NULL, NULL))) return last_error();
    if (!(file->target = malloc(len * sizeof(WCHAR)))) return E_OUTOFMEMORY;
    if (!GetFullPathNameW(file->info.LocalName, len, file->target, &name)) return last_error();
    if (!wcsncmp(file->target, L"\\\\.\\", 4)) return E_ACCESSDENIED; /* a device */
    if (!name || name == file->target) return E_ACCESSDENIED; /* a folder, by way of ".." */
    if (!(file->folder = wcsdup(file->target))) return E_OUTOFMEMORY;
    file->folder[name - file->target] = 0;
    return S_OK;
}

HRESULT prepare_target(BackgroundCopyFileImpl *file)
{
    HRESULT hr;

    if (FAILED(hr = set_target_name(file))) return hr;

    /* a file that is made and then given up does not stay */
    if (FAILED(hr = as_owner(file, do_prepare, NULL))) as_owner(file, do_delete, NULL);
    return hr;
}

HRESULT open_temp_file(BackgroundCopyFileImpl *file, HANDLE *handle)
{
    return as_owner(file, do_open_temp, handle);
}

HRESULT open_source_file(BackgroundCopyFileImpl *file, HANDLE *handle)
{
    return as_owner(file, do_open_source, handle);
}

/* S_FALSE when there is nothing to go on with */
HRESULT check_temp_file(BackgroundCopyFileImpl *file)
{
    return as_owner(file, do_check_temp, NULL);
}

HRESULT flush_temp_file(BackgroundCopyFileImpl *file)
{
    return as_owner(file, do_flush, NULL);
}

HRESULT rename_temp_file(BackgroundCopyFileImpl *file)
{
    return as_owner(file, do_rename, NULL);
}

HRESULT delete_temp_file(BackgroundCopyFileImpl *file)
{
    return as_owner(file, do_delete, NULL);
}

/* The file has all its content: exactly that, and the time of the source. */
HRESULT finish_temp_file(BackgroundCopyFileImpl *file, HANDLE handle)
{
    FILE_BASIC_INFO info = {{{0}}};

    if (!SetEndOfFile(handle)) return last_error();
    /* both together: our SetFileTime() takes the attributes away */
    info.LastWriteTime.LowPart = file->modified.dwLowDateTime;
    info.LastWriteTime.HighPart = file->modified.dwHighDateTime;
    info.FileAttributes = FILE_ATTRIBUTE_HIDDEN;
    if (!SetFileInformationByHandle(handle, FileBasicInfo, &info, sizeof(info))) WARN("no time, error %lu\n", GetLastError());
    return S_OK;
}

/* For a file from the start, with its whole size: a disk that is too small is found before the transfer. */
HRESULT set_temp_file_size(HANDLE handle, UINT64 size)
{
    LARGE_INTEGER pos = {{0}}, end;
    FILE_FS_FULL_SIZE_INFORMATION info;
    IO_STATUS_BLOCK io;

    if (!SetFilePointerEx(handle, pos, NULL, FILE_BEGIN) || !SetEndOfFile(handle)) return last_error();
    /* the size alone takes no room on the disk */
    if (!NtQueryVolumeInformationFile(handle, &io, &info, sizeof(info), FileFsFullSizeInformation) &&
        (UINT64)info.CallerAvailableAllocationUnits.QuadPart * info.SectorsPerAllocationUnit * info.BytesPerSector < size)
        return HRESULT_FROM_WIN32(ERROR_DISK_FULL);
    end.QuadPart = size;
    if (!SetFilePointerEx(handle, end, NULL, FILE_BEGIN) || !SetEndOfFile(handle) ||
        !SetFilePointerEx(handle, pos, NULL, FILE_BEGIN)) return last_error();
    return S_OK;
}

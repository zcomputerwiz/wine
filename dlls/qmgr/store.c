/*
 * Queue Manager (BITS) jobs on the disk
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

/* One file for each job, {id}.job, in a folder that one instance of the service has for itself. The format is ours: a header, then
 * records of a type, a length and that many bytes, not aligned. A reader skips the types that it does not know, and takes from a
 * structure what it knows of it. */

#include <stdarg.h>
#include <stdio.h>

#include "ntstatus.h"
#define WIN32_NO_STATUS
#include "windef.h"
#include "winbase.h"
#include "winsvc.h"
#include "sddl.h"
#include "wincrypt.h"
#include "winternl.h"
#define COBJMACROS
#include "qmgr.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(qmgr);

#define STORE_MAGIC     0x534a4257 /* "WBJS" */
#define STORE_VERSION   1
#define MAX_STORE_FILE  0x10000000
#define MAX_PATH_LEN    32767

struct header
{
    DWORD magic;
    DWORD version;      /* another one is not for us */
    DWORD size;         /* of the records */
    DWORD checksum;     /* of the records */
};

enum record_type
{
    RECORD_JOB = 1,
    RECORD_OWNER,       /* struct stored_owner, then the SID */
    RECORD_NAME,
    RECORD_DESCRIPTION,
    RECORD_SECRETS,     /* encrypted: SECRET_* records */
    RECORD_FILE,        /* the names after it are this file's */
    RECORD_REMOTE_NAME,
    RECORD_LOCAL_NAME,
    RECORD_TEMP_NAME,
};

enum secret_type
{
    SECRET_HEADERS = 1,
    SECRET_CREDENTIALS, /* struct stored_credentials, then the user name and the password */
};

struct stored_job
{
    GUID  id;
    DWORD type;
    DWORD state;
    DWORD completing;       /* Complete has begun to rename */
    DWORD notify_flags;
    DWORD retry_delay;
    DWORD no_progress_timeout;
    DWORD http_flags;
    DWORD error_context;
    DWORD error_code;
    DWORD error_file;       /* index, or ~0 */
    DWORD error_count;
    FILETIME created;
    FILETIME modified;
    FILETIME completed;
};

/* Who the job runs as. The service acts as itself for now, so these are its own. */
struct stored_owner
{
    DWORD integrity;
    DWORD elevated;
};

struct stored_file
{
    UINT64 total;
    UINT64 position;        /* This many bytes are good. The size of the temporary file tells nothing: it is the whole one from the start. */
    FILETIME modified;
    DWORD attributes;
    DWORD transferred;
    DWORD renamed;
    struct file_id folder_id;
    struct file_id temp_id;
};

struct stored_credentials
{
    DWORD target;
    DWORD scheme;
    DWORD user_len;         /* in characters, ~0 when there is none */
    DWORD password_len;
};

struct buffer
{
    BYTE *data;
    size_t size, capacity;
    BOOL failed;
};

struct reader
{
    const BYTE *pos, *end;
};

static CRITICAL_SECTION store_cs;
static CRITICAL_SECTION_DEBUG store_cs_debug =
{
    0, 0, &store_cs,
    { &store_cs_debug.ProcessLocksList, &store_cs_debug.ProcessLocksList },
    0, 0, { (DWORD_PTR)(__FILE__ ": store_cs") }
};
static CRITICAL_SECTION store_cs = { &store_cs_debug, -1, 0, 0, 0, 0 };

static WCHAR *store_folder;     /* NULL when jobs are not kept */
static HANDLE store_lock;
static SECURITY_ATTRIBUTES store_sa = { sizeof(store_sa) };
static struct buffer own_owner;

static void append(struct buffer *buffer, const void *data, size_t size)
{
    if (buffer->failed) return;
    if (size > buffer->capacity - buffer->size)
    {
        size_t capacity = max(buffer->capacity * 2, buffer->size + size + 1024);
        BYTE *new = realloc(buffer->data, capacity);

        if (!new)
        {
            buffer->failed = TRUE;
            return;
        }
        buffer->data = new;
        buffer->capacity = capacity;
    }
    if (size) memcpy(buffer->data + buffer->size, data, size);
    buffer->size += size;
}

static void append_record(struct buffer *buffer, DWORD type, const void *data, DWORD size)
{
    append(buffer, &type, sizeof(type));
    append(buffer, &size, sizeof(size));
    append(buffer, data, size);
}

static void append_string(struct buffer *buffer, DWORD type, const WCHAR *str)
{
    if (str) append_record(buffer, type, str, lstrlenW(str) * sizeof(WCHAR));
}

static void free_buffer(struct buffer *buffer)
{
    if (buffer->data) SecureZeroMemory(buffer->data, buffer->size);
    free(buffer->data);
    memset(buffer, 0, sizeof(*buffer));
}

static BOOL read_bytes(struct reader *reader, void *data, size_t size)
{
    if (size > reader->end - reader->pos) return FALSE;
    memcpy(data, reader->pos, size);
    reader->pos += size;
    return TRUE;
}

/* FALSE at the end, and when the length is wrong: then reader->pos is not at the end */
static BOOL read_record(struct reader *reader, DWORD *type, struct reader *data)
{
    struct reader start = *reader;
    DWORD size;

    if (!read_bytes(reader, type, sizeof(*type)) || !read_bytes(reader, &size, sizeof(size)) || size > reader->end - reader->pos)
    {
        *reader = start;
        return FALSE;
    }
    data->pos = reader->pos;
    data->end = reader->pos + size;
    reader->pos = data->end;
    return TRUE;
}

/* The rest of the data as a string, or NULL. */
static WCHAR *read_string(struct reader *data, size_t max_len)
{
    size_t size = data->end - data->pos, i, len = size / sizeof(WCHAR);
    WCHAR *str;

    if (size % sizeof(WCHAR) || len > max_len || !(str = malloc(size + sizeof(WCHAR)))) return NULL;
    read_bytes(data, str, size);
    str[len] = 0;
    for (i = 0; i < len; i++)
    {
        if (str[i]) continue;
        free(str);
        return NULL;
    }
    return str;
}

static BOOL get_own_owner(void)
{
    char buf[sizeof(TOKEN_MANDATORY_LABEL) + SECURITY_MAX_SID_SIZE];
    char user_buf[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    TOKEN_MANDATORY_LABEL *label = (TOKEN_MANDATORY_LABEL *)buf;
    TOKEN_USER *user = (TOKEN_USER *)user_buf;
    struct stored_owner owner = {0};
    TOKEN_ELEVATION elevation;
    HANDLE token;
    DWORD size;
    BOOL ret;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return FALSE;
    ret = GetTokenInformation(token, TokenUser, user, sizeof(user_buf), &size) &&
          GetTokenInformation(token, TokenIntegrityLevel, label, sizeof(buf), &size) &&
          GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &size);
    CloseHandle(token);
    if (!ret) return FALSE;

    owner.integrity = *GetSidSubAuthority(label->Label.Sid, *GetSidSubAuthorityCount(label->Label.Sid) - 1);
    owner.elevated = !!elevation.TokenIsElevated;
    append(&own_owner, &owner, sizeof(owner));
    append(&own_owner, user->User.Sid, GetLengthSid(user->User.Sid));
    return !own_owner.failed;
}

/* A folder that somebody else has made may have jobs of theirs in it, which would run with the rights of this service. */
static BOOL is_own_folder(const WCHAR *path)
{
    char buffer[sizeof(SECURITY_DESCRIPTOR) + 2 * SECURITY_MAX_SID_SIZE];
    SECURITY_DESCRIPTOR *sd = (SECURITY_DESCRIPTOR *)buffer;
    BY_HANDLE_FILE_INFORMATION info;
    BOOL ret, defaulted;
    HANDLE handle;
    DWORD size;
    SID *owner;

    handle = CreateFileW(path, READ_CONTROL | FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                         OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (handle == INVALID_HANDLE_VALUE) return FALSE;
    ret = GetFileInformationByHandle(handle, &info) && (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
          !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
          GetKernelObjectSecurity(handle, OWNER_SECURITY_INFORMATION, sd, sizeof(buffer), &size) &&
          GetSecurityDescriptorOwner(sd, (PSID *)&owner, &defaulted) && owner &&
          (EqualSid(owner, own_owner.data + sizeof(struct stored_owner)) || IsWellKnownSid(owner, WinLocalSystemSid) ||
           IsWellKnownSid(owner, WinBuiltinAdministratorsSid));
    CloseHandle(handle);
    if (!ret) ERR("%s is not a folder of this service or of the system\n", debugstr_w(path));
    return ret;
}

/* Only the system and the user of this service. Both are named: the Unix permissions come from what is said here about the user.
 * All folders below the common one are checked, since the owner of any of them could put another store there. */
static BOOL create_store_folder(const WCHAR *path, size_t common_len)
{
    WCHAR sddl[300], *sid, *part, *copy;
    BOOL ret = TRUE;

    if (!ConvertSidToStringSidW(own_owner.data + sizeof(struct stored_owner), &sid)) return FALSE;
    swprintf(sddl, ARRAY_SIZE(sddl), L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;%s)", sid);
    LocalFree(sid);
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &store_sa.lpSecurityDescriptor,
                                                              NULL)) return FALSE;

    if ((copy = wcsdup(path)))
    {
        part = copy + common_len;
        while (ret && (part = wcschr(part + 1, '\\')))
        {
            *part = 0;
            CreateDirectoryW(copy, NULL); /* with what it inherits */
            ret = is_own_folder(copy);
            *part = '\\';
        }
        if (ret)
        {
            CreateDirectoryW(path, &store_sa);
            ret = is_own_folder(path);
        }
        free(copy);
    }
    else ret = FALSE;
    return ret;
}

/* The only place that knows where the store is. When there will be an instance of the service for each session, it needs one of its own. */
static WCHAR *get_store_folder(size_t *common_len)
{
    static const WCHAR name[] = L"\\Microsoft\\Network\\Downloader\\wine-jobs";
    WCHAR common[MAX_PATH], *path;
    DWORD len;

    len = GetEnvironmentVariableW(L"ALLUSERSPROFILE", common, ARRAY_SIZE(common));
    if (!len || len >= ARRAY_SIZE(common) || !(path = malloc(len * sizeof(WCHAR) + sizeof(name)))) return NULL;
    lstrcpyW(path, common);
    lstrcatW(path, name);
    *common_len = len;
    return path;
}

static WCHAR *get_path(const WCHAR *name)
{
    size_t len = lstrlenW(store_folder) + lstrlenW(name) + 2;
    WCHAR *path = malloc(len * sizeof(WCHAR));

    if (path) swprintf(path, len, L"%s\\%s", store_folder, name);
    return path;
}

static WCHAR *get_job_path(const GUID *id, const WCHAR *extension)
{
    WCHAR name[60];

    StringFromGUID2(id, name, ARRAY_SIZE(name));
    lstrcatW(name, extension);
    return get_path(name);
}

/* A lock of the range is one of Unix, too, so this also holds between two servers that have the folder in common. The share mode does
 * not. The instance before this one may be about to end. */
static HANDLE lock_store(void)
{
    WCHAR *path = get_path(L"lock");
    OVERLAPPED overlapped = {0};
    HANDLE handle;
    unsigned int i;

    if (!path) return NULL;
    handle = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &store_sa, OPEN_ALWAYS, 0, NULL);
    free(path);
    if (handle == INVALID_HANDLE_VALUE) return NULL;
    for (i = 0; i < 20; i++)
    {
        if (LockFileEx(handle, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &overlapped)) return handle;
        Sleep(100);
    }
    CloseHandle(handle);
    return NULL;
}

static void append_secret_credentials(struct buffer *buffer, const BG_AUTH_CREDENTIALS *cred)
{
    const WCHAR *user = cred->Credentials.Basic.UserName, *password = cred->Credentials.Basic.Password;
    struct stored_credentials stored = { cred->Target, cred->Scheme, user ? lstrlenW(user) : ~0u, password ? lstrlenW(password) : ~0u };
    struct buffer data = {0};

    append(&data, &stored, sizeof(stored));
    if (user) append(&data, user, stored.user_len * sizeof(WCHAR));
    if (password) append(&data, password, stored.password_len * sizeof(WCHAR));
    append_record(buffer, SECRET_CREDENTIALS, data.data, data.size);
    if (data.failed) buffer->failed = TRUE;
    free_buffer(&data);
}

/* Never in plain: when they cannot be encrypted, the job is stored without them. */
static void append_secrets(struct buffer *buffer, BackgroundCopyJobImpl *job)
{
    struct buffer secrets = {0};
    DATA_BLOB plain, blob;
    unsigned int i, j;

    append_string(&secrets, SECRET_HEADERS, job->http_options.headers);
    for (i = 0; i < ARRAY_SIZE(job->http_options.creds); i++)
        for (j = 0; j < ARRAY_SIZE(job->http_options.creds[i]); j++)
            if (job->http_options.creds[i][j].Target) append_secret_credentials(&secrets, &job->http_options.creds[i][j]);

    if (secrets.size && !secrets.failed)
    {
        plain.pbData = secrets.data;
        plain.cbData = secrets.size;
        if (CryptProtectData(&plain, NULL, NULL, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &blob))
        {
            append_record(buffer, RECORD_SECRETS, blob.pbData, blob.cbData);
            LocalFree(blob.pbData);
        }
        else ERR("job %s is stored without its headers and credentials, error %lu\n", debugstr_guid(&job->jobId), GetLastError());
    }
    free_buffer(&secrets);
}

/* with the lock of the job */
static void append_job(struct buffer *buffer, BackgroundCopyJobImpl *job)
{
    struct stored_job stored = {0};
    BackgroundCopyFileImpl *file;
    unsigned int i = 0;

    stored.id = job->jobId;
    stored.type = job->type;
    stored.completing = job->completing;
    stored.notify_flags = job->notify_flags;
    stored.http_flags = job->http_options.flags;
    stored.error_file = ~0u;
    stored.created = job->times.CreationTime;
    stored.modified = job->times.ModificationTime;
    stored.completed = job->times.TransferCompletionTime;

    EnterCriticalSection(&globalMgr.cs);
    stored.state = job->state;
    stored.retry_delay = job->retry_delay;
    stored.no_progress_timeout = job->no_progress_timeout;
    stored.error_count = job->error_count;
    stored.error_context = job->error.context;
    stored.error_code = job->error.code;
    LIST_FOR_EACH_ENTRY(file, &job->files, BackgroundCopyFileImpl, entryFromJob)
    {
        if (job->error.file == &file->IBackgroundCopyFile2_iface) stored.error_file = i;
        i++;
    }
    LeaveCriticalSection(&globalMgr.cs);

    append_record(buffer, RECORD_JOB, &stored, sizeof(stored));
    append_record(buffer, RECORD_OWNER, own_owner.data, own_owner.size);
    append_string(buffer, RECORD_NAME, job->displayName);
    append_string(buffer, RECORD_DESCRIPTION, job->description);
    append_secrets(buffer, job);

    LIST_FOR_EACH_ENTRY(file, &job->files, BackgroundCopyFileImpl, entryFromJob)
    {
        struct stored_file data = {0};

        data.total = file->fileProgress.BytesTotal;
        data.position = file->safe_pos;
        data.modified = file->modified;
        data.attributes = file->attributes;
        /* not when the content may be lost with the power */
        data.transferred = file->renamed || (file->transferred && file->safe_pos == file->fileProgress.BytesTransferred);
        data.renamed = file->renamed;
        data.folder_id = file->folder_id;
        data.temp_id = file->temp_id;
        append_record(buffer, RECORD_FILE, &data, sizeof(data));
        append_string(buffer, RECORD_REMOTE_NAME, file->info.RemoteName);
        append_string(buffer, RECORD_LOCAL_NAME, file->info.LocalName);
        append_string(buffer, RECORD_TEMP_NAME, file->temp_name);
    }
}

/* The old content or the new one is there at any time. */
static BOOL write_store_file(const WCHAR *path, const WCHAR *new_path, const struct buffer *buffer)
{
    HANDLE handle;
    DWORD written;
    BOOL ret;

    handle = CreateFileW(new_path, GENERIC_WRITE, 0, &store_sa, CREATE_ALWAYS, 0, NULL);
    if (handle == INVALID_HANDLE_VALUE) return FALSE;
    ret = WriteFile(handle, buffer->data, buffer->size, &written, NULL) && FlushFileBuffers(handle);
    CloseHandle(handle);
    if (ret) ret = MoveFileExW(new_path, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    if (!ret)
    {
        DWORD error = GetLastError();
        DeleteFileW(new_path);
        SetLastError(error);
    }
    return ret;
}

/* Writes the job as it is now, or deletes its file when it is done. The job goes on also when that fails: what is lost then is what a
 * restart would need. Not to be called with the lock of the manager. */
void save_job(BackgroundCopyJobImpl *job)
{
    struct header header = { STORE_MAGIC, STORE_VERSION };
    WCHAR *path = NULL, *new_path = NULL;
    struct buffer buffer = {0};

    EnterCriticalSection(&job->cs);
    EnterCriticalSection(&store_cs);
    if (!store_folder || job->removed) goto done;

    append(&buffer, &header, sizeof(header));
    append_job(&buffer, job);
    if (!buffer.failed)
    {
        header.size = buffer.size - sizeof(header);
        header.checksum = RtlComputeCrc32(0, buffer.data + sizeof(header), header.size);
        memcpy(buffer.data, &header, sizeof(header));
        path = get_job_path(&job->jobId, L".job");
        new_path = get_job_path(&job->jobId, L".new");
    }
    if (!path || !new_path || !write_store_file(path, new_path, &buffer))
        ERR("job %s is not stored, error %lu\n", debugstr_guid(&job->jobId), GetLastError());
    job->saved_time = GetTickCount64();

done:
    LeaveCriticalSection(&store_cs);
    LeaveCriticalSection(&job->cs);
    free(path);
    free(new_path);
    free_buffer(&buffer);
}

/* The job has nothing left that a restart would have to do. */
void remove_job(BackgroundCopyJobImpl *job)
{
    WCHAR *path;

    EnterCriticalSection(&job->cs);
    EnterCriticalSection(&store_cs);
    job->removed = TRUE;
    if (store_folder && (path = get_job_path(&job->jobId, L".job")))
    {
        if (!DeleteFileW(path) && GetLastError() != ERROR_FILE_NOT_FOUND) ERR("%s: error %lu\n", debugstr_w(path), GetLastError());
        free(path);
    }
    LeaveCriticalSection(&store_cs);
    LeaveCriticalSection(&job->cs);
}

static BOOL load_credentials(BackgroundCopyJobImpl *job, struct reader *data)
{
    struct stored_credentials stored;
    BG_AUTH_CREDENTIALS *cred;
    struct reader part;

    if (!read_bytes(data, &stored, sizeof(stored))) return FALSE;
    if (!stored.target || stored.target > ARRAY_SIZE(job->http_options.creds)) return FALSE;
    if (!stored.scheme || stored.scheme > ARRAY_SIZE(job->http_options.creds[0])) return FALSE;
    cred = &job->http_options.creds[stored.target - 1][stored.scheme - 1];
    if (cred->Target) return FALSE;

    if (stored.user_len != ~0u)
    {
        if (stored.user_len > (data->end - data->pos) / sizeof(WCHAR)) return FALSE;
        part.pos = data->pos;
        part.end = data->pos + stored.user_len * sizeof(WCHAR);
        if (!(cred->Credentials.Basic.UserName = read_string(&part, stored.user_len))) return FALSE;
        data->pos = part.end;
    }
    if (stored.password_len != ~0u)
    {
        if (stored.password_len > (data->end - data->pos) / sizeof(WCHAR)) return FALSE;
        part.pos = data->pos;
        part.end = data->pos + stored.password_len * sizeof(WCHAR);
        if (!(cred->Credentials.Basic.Password = read_string(&part, stored.password_len))) return FALSE;
    }
    cred->Target = stored.target;
    cred->Scheme = stored.scheme;
    return TRUE;
}

/* A job whose secrets cannot be read runs without them, and the server says what it thinks of that. */
static BOOL load_secrets(BackgroundCopyJobImpl *job, struct reader *data)
{
    DATA_BLOB blob = { data->end - data->pos, (BYTE *)data->pos }, plain;
    struct reader reader, record;
    BOOL ret = TRUE;
    DWORD type;

    if (!CryptUnprotectData(&blob, NULL, NULL, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &plain))
    {
        ERR("job %s has lost its headers and credentials, error %lu\n", debugstr_guid(&job->jobId), GetLastError());
        return TRUE;
    }
    reader.pos = plain.pbData;
    reader.end = plain.pbData + plain.cbData;
    while (ret && read_record(&reader, &type, &record))
    {
        if (type == SECRET_HEADERS && !job->http_options.headers)
            ret = (job->http_options.headers = read_string(&record, record.end - record.pos)) != NULL;
        else if (type == SECRET_CREDENTIALS) ret = load_credentials(job, &record);
    }
    SecureZeroMemory(plain.pbData, plain.cbData);
    LocalFree(plain.pbData);
    return ret && reader.pos == reader.end;
}

static BOOL is_temp_name(const WCHAR *name)
{
    size_t len = lstrlenW(name);

    return len < ARRAY_SIZE(((BackgroundCopyFileImpl *)0)->temp_name) && len > 7 && !wcsnicmp(name, L"BIT", 3) &&
           !wcsicmp(name + len - 4, L".tmp") && !wcspbrk(name, L"\\/:*?\"<>|");
}

/* The file whose records have been read. */
static BOOL load_file(BackgroundCopyJobImpl *job, const struct stored_file *stored, const WCHAR *remote, const WCHAR *local,
                      const WCHAR *temp)
{
    BG_FILE_INFO info = { (WCHAR *)remote, (WCHAR *)local };
    BackgroundCopyFileImpl *file;

    if (!remote || !local || FAILED(check_file_names(&info))) return FALSE;
    if (temp && *temp && !is_temp_name(temp)) return FALSE;
    if (stored->position > stored->total) return FALSE; /* the unknown size is the largest number */
    if (FAILED(BackgroundCopyFileConstructor(job, remote, local, &file))) return FALSE;
    list_add_tail(&job->files, &file->entryFromJob);
    if (FAILED(set_target_name(file))) return FALSE;

    file->fileProgress.BytesTotal = stored->total;
    file->fileProgress.BytesTransferred = file->safe_pos = stored->position;
    file->modified = stored->modified;
    file->attributes = stored->attributes & (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM);
    file->transferred = !!stored->transferred;
    file->renamed = file->fileProgress.Completed = !!stored->renamed;
    file->folder_id = stored->folder_id;
    file->temp_id = stored->temp_id;
    if (temp) lstrcpyW(file->temp_name, temp);
    if (file->renamed && !file->transferred) return FALSE;

    job->jobProgress.FilesTotal++;
    return TRUE;
}

enum load_result
{
    LOAD_OK,
    LOAD_DAMAGED,
    LOAD_NOT_OURS,      /* stays where it is */
};

static enum load_result load_records(BackgroundCopyJobImpl *job, struct reader *reader)
{
    WCHAR *remote = NULL, *local = NULL, *temp = NULL, **str;
    enum load_result ret = LOAD_DAMAGED;
    BOOL have_job = FALSE, have_owner = FALSE, have_file = FALSE;
    BackgroundCopyFileImpl *file;
    struct stored_job stored;
    struct stored_file stored_file;
    struct reader data;
    DWORD type;

    memset(&stored, 0, sizeof(stored));
    while (read_record(reader, &type, &data))
    {
        if ((type == RECORD_JOB) == have_job) goto done; /* one, and the first */

        switch (type)
        {
        case RECORD_JOB:
            if (!read_bytes(&data, &stored, sizeof(stored)) || !IsEqualGUID(&stored.id, &job->jobId)) goto done;
            if (stored.type != BG_JOB_TYPE_DOWNLOAD || stored.state > BG_JOB_STATE_CANCELLED) goto done;
            have_job = TRUE;
            break;

        case RECORD_OWNER:
            if (have_owner || data.end - data.pos < sizeof(struct stored_owner)) goto done;
            /* It must not run with other rights than those it was made with. */
            if (data.end - data.pos != own_owner.size || memcmp(data.pos, own_owner.data, own_owner.size))
            {
                ret = LOAD_NOT_OURS;
                goto done;
            }
            have_owner = TRUE;
            break;

        case RECORD_NAME:
            if (job->displayName || !(job->displayName = read_string(&data, MAX_PATH_LEN))) goto done;
            break;

        case RECORD_DESCRIPTION:
            if (job->description || !(job->description = read_string(&data, MAX_DESCRIPTION_LEN))) goto done;
            break;

        case RECORD_SECRETS:
            if (!load_secrets(job, &data)) goto done;
            break;

        case RECORD_FILE:
            if (have_file && !load_file(job, &stored_file, remote, local, temp)) goto done;
            free(remote);
            free(local);
            free(temp);
            remote = local = temp = NULL;
            if (!read_bytes(&data, &stored_file, sizeof(stored_file))) goto done;
            have_file = TRUE;
            break;

        case RECORD_REMOTE_NAME:
        case RECORD_LOCAL_NAME:
        case RECORD_TEMP_NAME:
            str = type == RECORD_REMOTE_NAME ? &remote : type == RECORD_LOCAL_NAME ? &local : &temp;
            if (!have_file || *str || !(*str = read_string(&data, MAX_PATH_LEN))) goto done;
            break;

        default:
            WARN("record of type %lu\n", type);
            break;
        }
    }
    if (reader->pos != reader->end || !have_job || !have_owner || !job->displayName) goto done;
    if (have_file && !load_file(job, &stored_file, remote, local, temp)) goto done;

    job->type = stored.type;
    job->state = stored.state;
    job->completing = !!stored.completing;
    job->notify_flags = stored.notify_flags & VALID_NOTIFY_FLAGS;
    job->retry_delay = max(stored.retry_delay, MIN_RETRY_DELAY);
    job->no_progress_timeout = stored.no_progress_timeout;
    job->http_options.flags = stored.http_flags;
    job->error_count = stored.error_count;
    job->times.CreationTime = stored.created;
    job->times.ModificationTime = stored.modified;
    job->times.TransferCompletionTime = stored.completed;
    if (stored.error_context && stored.error_context <= BG_ERROR_CONTEXT_REMOTE_APPLICATION && FAILED(stored.error_code))
    {
        DWORD i = 0;

        job->error.context = stored.error_context;
        job->error.code = stored.error_code;
        LIST_FOR_EACH_ENTRY(file, &job->files, BackgroundCopyFileImpl, entryFromJob)
            if (i++ == stored.error_file) job->error.file = &file->IBackgroundCopyFile2_iface;
    }
    ret = LOAD_OK;

done:
    free(remote);
    free(local);
    free(temp);
    return ret;
}

static BYTE *read_store_file(const WCHAR *path, DWORD *size)
{
    LARGE_INTEGER file_size;
    BYTE *data = NULL;
    HANDLE handle;

    handle = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (handle == INVALID_HANDLE_VALUE) return NULL;
    if (GetFileSizeEx(handle, &file_size) && file_size.QuadPart >= sizeof(struct header) && file_size.QuadPart <= MAX_STORE_FILE &&
        (data = malloc(file_size.QuadPart)) && (!ReadFile(handle, data, file_size.QuadPart, size, NULL) || *size != file_size.QuadPart))
    {
        free(data);
        data = NULL;
    }
    CloseHandle(handle);
    return data;
}

static enum load_result load_job(const WCHAR *path, const GUID *id, BackgroundCopyJobImpl **ret)
{
    enum load_result result = LOAD_DAMAGED;
    BackgroundCopyJobImpl *job;
    struct header header;
    struct reader reader;
    DWORD size;
    BYTE *data;

    if (!(data = read_store_file(path, &size))) return LOAD_DAMAGED;
    memcpy(&header, data, sizeof(header));
    if (header.magic == STORE_MAGIC && header.version != STORE_VERSION) result = LOAD_NOT_OURS;
    else if (header.magic == STORE_MAGIC && header.size == size - sizeof(header) &&
             header.checksum == RtlComputeCrc32(0, data + sizeof(header), header.size) &&
             SUCCEEDED(create_empty_job(id, &job)))
    {
        reader.pos = data + sizeof(header);
        reader.end = data + size;
        if ((result = load_records(job, &reader)) == LOAD_OK) *ret = job;
        else IBackgroundCopyJob4_Release(&job->IBackgroundCopyJob4_iface);
    }
    SecureZeroMemory(data, size);
    free(data);
    return result;
}

/* newest first, as CreateJob does it */
static void add_loaded_job(BackgroundCopyJobImpl *job)
{
    BackgroundCopyJobImpl *other;
    struct list *next = &globalMgr.jobs;

    LIST_FOR_EACH_ENTRY(other, &globalMgr.jobs, BackgroundCopyJobImpl, entryFromQmgr)
    {
        if (CompareFileTime(&other->times.CreationTime, &job->times.CreationTime) > 0) continue;
        next = &other->entryFromQmgr;
        break;
    }
    list_add_before(next, &job->entryFromQmgr);
}

static void load_jobs(void)
{
    BackgroundCopyJobImpl *job = NULL;
    WIN32_FIND_DATAW find;
    WCHAR *path, *bad;
    HANDLE handle;
    size_t len;
    GUID id;

    if (!(path = get_path(L"*"))) return;
    handle = FindFirstFileW(path, &find);
    free(path);
    if (handle == INVALID_HANDLE_VALUE) return;
    do
    {
        if (find.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        len = lstrlenW(find.cFileName);
        if (len != 42 || !(path = get_path(find.cFileName))) continue; /* {id}.job */
        find.cFileName[38] = 0;
        if (SUCCEEDED(CLSIDFromString(find.cFileName, &id)))
        {
            if (!wcsicmp(find.cFileName + 39, L"new")) DeleteFileW(path); /* was never finished */
            else if (!wcsicmp(find.cFileName + 39, L"job"))
            {
                switch (load_job(path, &id, &job))
                {
                case LOAD_OK:
                    TRACE("job %s, state %d\n", debugstr_guid(&id), job->state);
                    add_loaded_job(job);
                    restore_job(job);
                    break;
                case LOAD_NOT_OURS:
                    ERR("%s is from another version or another owner and stays where it is\n", debugstr_w(path));
                    break;
                case LOAD_DAMAGED:
                    ERR("%s is damaged and is set aside\n", debugstr_w(path));
                    if ((bad = get_job_path(&id, L".bad")))
                    {
                        MoveFileExW(path, bad, MOVEFILE_REPLACE_EXISTING);
                        free(bad);
                    }
                    break;
                }
            }
        }
        free(path);
    } while (FindNextFileW(handle, &find));
    FindClose(handle);
}

/* Before anybody can call the service. Without a store the jobs work, and are lost when the service ends. */
void open_store(void)
{
    size_t common_len;

    if (!get_own_owner() || !(store_folder = get_store_folder(&common_len)) || !create_store_folder(store_folder, common_len) ||
        !(store_lock = lock_store()))
    {
        ERR("no access to %s, or another instance has it: jobs are not kept, error %lu\n", debugstr_w(store_folder), GetLastError());
        free(store_folder);
        store_folder = NULL;
        return;
    }
    load_jobs();
}

BOOL is_store_open(void)
{
    BOOL ret;

    EnterCriticalSection(&store_cs);
    ret = store_folder != NULL;
    LeaveCriticalSection(&store_cs);
    return ret;
}

/* Another instance may have the jobs from now on. */
void close_store(void)
{
    EnterCriticalSection(&store_cs);
    if (store_folder)
    {
        CloseHandle(store_lock);
        free(store_folder);
        store_folder = NULL;
    }
    LeaveCriticalSection(&store_cs);
}

/* With jobs the service starts with the system, without them when somebody needs it. */
void set_start_type(BOOL have_jobs)
{
    SERVICE_DELAYED_AUTO_START_INFO info = { have_jobs };
    SC_HANDLE manager, service = NULL;

    if (!is_store_open()) return;
    if ((manager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT)) &&
        (service = OpenServiceW(manager, L"BITS", SERVICE_CHANGE_CONFIG)) &&
        ChangeServiceConfigW(service, SERVICE_NO_CHANGE, have_jobs ? SERVICE_AUTO_START : SERVICE_DEMAND_START, SERVICE_NO_CHANGE,
                             NULL, NULL, NULL, NULL, NULL, NULL, NULL))
        ChangeServiceConfig2W(service, SERVICE_CONFIG_DELAYED_AUTO_START_INFO, &info);
    else WARN("the start type stays, error %lu\n", GetLastError());
    if (service) CloseServiceHandle(service);
    if (manager) CloseServiceHandle(manager);
}

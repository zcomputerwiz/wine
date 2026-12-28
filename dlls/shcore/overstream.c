/*
 * CreateRandomAccessStreamOverStream: a Windows.Storage.Streams.IRandomAccessStream over an IStream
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

/* What Windows 11 did with streams over memory, over global memory and over files:
 *   - the wrapper has a position of its own, starting at 0 wherever the stream is, and moves the stream there before
 *     each read or write; clones and the streams of GetInputStreamAt and GetOutputStreamAt share the stream, have
 *     their own positions (0 for a clone) and go on after the wrapper they come from is closed;
 *   - CanRead is always TRUE; CanWrite is TRUE for a stream of mode STGM_READWRITE only. Neither is enforced: the
 *     stream itself answers;
 *   - Seek takes any position, and a smaller size leaves the position where it is;
 *   - after Close everything but CanRead, CanWrite and Close is RO_E_CLOSED.
 * Windows reads a file on another thread; here an operation is finished when it is returned. */

#include <stdarg.h>

#define COBJMACROS

#include "windef.h"
#include "winbase.h"
#include "objbase.h"
#include "winstring.h"
#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Storage_Streams
#include "windows.storage.streams.h"
#include "robuffer.h"
#include "shcore.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(shcore);

#define WINRT_ASYNC_VALUE
#define WINRT_ASYNC_PROGRESS
#include "wine/winrt_async.h"

/* the wrapped stream; its position belongs to whoever holds the lock */
struct shared_stream
{
    LONG ref;
    SRWLOCK lock;
    IStream *stream;
};

enum wrapper_kind
{
    WRAPPER_RANDOM_ACCESS,
    WRAPPER_INPUT,
    WRAPPER_OUTPUT,
};

struct wrapper
{
    IRandomAccessStream IRandomAccessStream_iface; /* WRAPPER_RANDOM_ACCESS only */
    IInputStream IInputStream_iface;               /* not for WRAPPER_OUTPUT */
    IOutputStream IOutputStream_iface;             /* not for WRAPPER_INPUT */
    IClosable IClosable_iface;
    LONG ref;
    enum wrapper_kind kind;
    BOOL can_write;

    SRWLOCK lock;
    struct shared_stream *shared; /* NULL when closed */
    UINT64 position;
};

static HRESULT wrapper_create(struct shared_stream *shared, enum wrapper_kind kind, BOOL can_write, UINT64 position,
                              struct wrapper **out);

static void shared_stream_release(struct shared_stream *shared)
{
    if (InterlockedDecrement(&shared->ref)) return;
    IStream_Release(shared->stream);
    free(shared);
}

/* the shared stream with a reference, or NULL when the wrapper is closed */
static struct shared_stream *wrapper_get_shared(struct wrapper *impl)
{
    struct shared_stream *shared;

    AcquireSRWLockShared(&impl->lock);
    if ((shared = impl->shared)) InterlockedIncrement(&shared->ref);
    ReleaseSRWLockShared(&impl->lock);
    return shared;
}

static HRESULT wrapper_QueryInterface(struct wrapper *impl, REFIID iid, void **out)
{
    TRACE("wrapper %p, iid %s, out %p.\n", impl, debugstr_guid(iid), out);

    *out = NULL;
    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IInspectable) || IsEqualGUID(iid, &IID_IAgileObject))
    {
        if (impl->kind == WRAPPER_RANDOM_ACCESS) *out = &impl->IRandomAccessStream_iface;
        else if (impl->kind == WRAPPER_INPUT) *out = &impl->IInputStream_iface;
        else *out = &impl->IOutputStream_iface;
    }
    else if (IsEqualGUID(iid, &IID_IRandomAccessStream) && impl->kind == WRAPPER_RANDOM_ACCESS)
        *out = &impl->IRandomAccessStream_iface;
    else if (IsEqualGUID(iid, &IID_IInputStream) && impl->kind != WRAPPER_OUTPUT)
        *out = &impl->IInputStream_iface;
    else if (IsEqualGUID(iid, &IID_IOutputStream) && impl->kind != WRAPPER_INPUT)
        *out = &impl->IOutputStream_iface;
    else if (IsEqualGUID(iid, &IID_IClosable))
        *out = &impl->IClosable_iface;

    if (!*out) return E_NOINTERFACE;
    InterlockedIncrement(&impl->ref);
    return S_OK;
}

static ULONG wrapper_Release(struct wrapper *impl)
{
    ULONG ref = InterlockedDecrement(&impl->ref);

    if (!ref)
    {
        if (impl->shared) shared_stream_release(impl->shared);
        free(impl);
    }
    return ref;
}

static HRESULT wrapper_GetIids(struct wrapper *impl, ULONG *iid_count, IID **iids)
{
    ULONG count = 0;
    IID *list;

    if (!(list = CoTaskMemAlloc(4 * sizeof(*list)))) return E_OUTOFMEMORY;
    if (impl->kind == WRAPPER_RANDOM_ACCESS) list[count++] = IID_IRandomAccessStream;
    if (impl->kind != WRAPPER_INPUT) list[count++] = IID_IOutputStream;
    if (impl->kind != WRAPPER_OUTPUT) list[count++] = IID_IInputStream;
    list[count++] = IID_IClosable;
    *iid_count = count;
    *iids = list;
    return S_OK;
}

static HRESULT wrapper_GetRuntimeClassName(struct wrapper *impl, HSTRING *class_name)
{
    static const WCHAR *const names[] =
    {
        L"Windows.Storage.Streams.RandomAccessStreamOverStream",
        L"Windows.Storage.Streams.InputStreamOverStream",
        L"Windows.Storage.Streams.OutputStreamOverStream",
    };
    return WindowsCreateString(names[impl->kind], wcslen(names[impl->kind]), class_name);
}

#define DEFINE_WRAPPER_IINSPECTABLE(pfx, type)                                                      \
    static inline struct wrapper *impl_from_##type(type *iface)                                     \
    {                                                                                               \
        return CONTAINING_RECORD(iface, struct wrapper, type##_iface);                              \
    }                                                                                               \
    static HRESULT WINAPI pfx##_QueryInterface(type *iface, REFIID iid, void **out)                 \
    {                                                                                               \
        return wrapper_QueryInterface(impl_from_##type(iface), iid, out);                           \
    }                                                                                               \
    static ULONG WINAPI pfx##_AddRef(type *iface)                                                   \
    {                                                                                               \
        return InterlockedIncrement(&impl_from_##type(iface)->ref);                                 \
    }                                                                                               \
    static ULONG WINAPI pfx##_Release(type *iface)                                                  \
    {                                                                                               \
        return wrapper_Release(impl_from_##type(iface));                                            \
    }                                                                                               \
    static HRESULT WINAPI pfx##_GetIids(type *iface, ULONG *iid_count, IID **iids)                  \
    {                                                                                               \
        return wrapper_GetIids(impl_from_##type(iface), iid_count, iids);                           \
    }                                                                                               \
    static HRESULT WINAPI pfx##_GetRuntimeClassName(type *iface, HSTRING *class_name)               \
    {                                                                                               \
        return wrapper_GetRuntimeClassName(impl_from_##type(iface), class_name);                    \
    }                                                                                               \
    static HRESULT WINAPI pfx##_GetTrustLevel(type *iface, TrustLevel *trust_level)                 \
    {                                                                                               \
        *trust_level = BaseTrust;                                                                   \
        return S_OK;                                                                                \
    }

/* ---- IRandomAccessStream ---- */

DEFINE_WRAPPER_IINSPECTABLE(random_access, IRandomAccessStream)

static HRESULT WINAPI random_access_get_Size(IRandomAccessStream *iface, UINT64 *value)
{
    struct shared_stream *shared = wrapper_get_shared(impl_from_IRandomAccessStream(iface));
    STATSTG stat;
    HRESULT hr;

    TRACE("iface %p, value %p.\n", iface, value);

    if (!shared) return RO_E_CLOSED;
    AcquireSRWLockExclusive(&shared->lock);
    if (SUCCEEDED(hr = IStream_Stat(shared->stream, &stat, STATFLAG_NONAME))) *value = stat.cbSize.QuadPart;
    ReleaseSRWLockExclusive(&shared->lock);
    shared_stream_release(shared);
    return hr;
}

static HRESULT WINAPI random_access_put_Size(IRandomAccessStream *iface, UINT64 value)
{
    struct shared_stream *shared = wrapper_get_shared(impl_from_IRandomAccessStream(iface));
    ULARGE_INTEGER size;
    HRESULT hr;

    TRACE("iface %p, value %I64u.\n", iface, value);

    if (!shared) return RO_E_CLOSED;
    size.QuadPart = value;
    AcquireSRWLockExclusive(&shared->lock);
    hr = IStream_SetSize(shared->stream, size);
    ReleaseSRWLockExclusive(&shared->lock);
    shared_stream_release(shared);
    return hr;
}

static HRESULT wrapper_create_at(struct wrapper *impl, enum wrapper_kind kind, UINT64 position, struct wrapper **out)
{
    struct shared_stream *shared = wrapper_get_shared(impl);
    HRESULT hr;

    if (!shared) return RO_E_CLOSED;
    hr = wrapper_create(shared, kind, impl->can_write, position, out);
    shared_stream_release(shared);
    return hr;
}

static HRESULT WINAPI random_access_GetInputStreamAt(IRandomAccessStream *iface, UINT64 position, IInputStream **stream)
{
    struct wrapper *wrapper;
    HRESULT hr;

    TRACE("iface %p, position %I64u, stream %p.\n", iface, position, stream);

    *stream = NULL;
    if (SUCCEEDED(hr = wrapper_create_at(impl_from_IRandomAccessStream(iface), WRAPPER_INPUT, position, &wrapper)))
        *stream = &wrapper->IInputStream_iface;
    return hr;
}

static HRESULT WINAPI random_access_GetOutputStreamAt(IRandomAccessStream *iface, UINT64 position, IOutputStream **stream)
{
    struct wrapper *wrapper;
    HRESULT hr;

    TRACE("iface %p, position %I64u, stream %p.\n", iface, position, stream);

    *stream = NULL;
    if (SUCCEEDED(hr = wrapper_create_at(impl_from_IRandomAccessStream(iface), WRAPPER_OUTPUT, position, &wrapper)))
        *stream = &wrapper->IOutputStream_iface;
    return hr;
}

static HRESULT WINAPI random_access_get_Position(IRandomAccessStream *iface, UINT64 *value)
{
    struct wrapper *impl = impl_from_IRandomAccessStream(iface);
    HRESULT hr;

    TRACE("iface %p, value %p.\n", iface, value);

    AcquireSRWLockShared(&impl->lock);
    *value = impl->position;
    hr = impl->shared ? S_OK : RO_E_CLOSED;
    ReleaseSRWLockShared(&impl->lock);
    return hr;
}

static HRESULT WINAPI random_access_Seek(IRandomAccessStream *iface, UINT64 position)
{
    struct wrapper *impl = impl_from_IRandomAccessStream(iface);
    HRESULT hr = RO_E_CLOSED;

    TRACE("iface %p, position %I64u.\n", iface, position);

    AcquireSRWLockExclusive(&impl->lock);
    if (impl->shared)
    {
        impl->position = position;
        hr = S_OK;
    }
    ReleaseSRWLockExclusive(&impl->lock);
    return hr;
}

static HRESULT WINAPI random_access_CloneStream(IRandomAccessStream *iface, IRandomAccessStream **stream)
{
    struct wrapper *wrapper;
    HRESULT hr;

    TRACE("iface %p, stream %p.\n", iface, stream);

    *stream = NULL;
    if (SUCCEEDED(hr = wrapper_create_at(impl_from_IRandomAccessStream(iface), WRAPPER_RANDOM_ACCESS, 0, &wrapper)))
        *stream = &wrapper->IRandomAccessStream_iface;
    return hr;
}

static HRESULT WINAPI random_access_get_CanRead(IRandomAccessStream *iface, boolean *value)
{
    TRACE("iface %p, value %p.\n", iface, value);
    *value = TRUE;
    return S_OK;
}

static HRESULT WINAPI random_access_get_CanWrite(IRandomAccessStream *iface, boolean *value)
{
    TRACE("iface %p, value %p.\n", iface, value);
    *value = !!impl_from_IRandomAccessStream(iface)->can_write;
    return S_OK;
}

static const IRandomAccessStreamVtbl random_access_vtbl =
{
    random_access_QueryInterface,
    random_access_AddRef,
    random_access_Release,
    random_access_GetIids,
    random_access_GetRuntimeClassName,
    random_access_GetTrustLevel,
    random_access_get_Size,
    random_access_put_Size,
    random_access_GetInputStreamAt,
    random_access_GetOutputStreamAt,
    random_access_get_Position,
    random_access_Seek,
    random_access_CloneStream,
    random_access_get_CanRead,
    random_access_get_CanWrite,
};

/* ---- IInputStream and IOutputStream ---- */

static HRESULT buffer_get_bytes(IBuffer *buffer, BYTE **bytes)
{
    IBufferByteAccess *access;
    HRESULT hr;

    if (FAILED(hr = IBuffer_QueryInterface(buffer, &IID_IBufferByteAccess, (void **)&access))) return hr;
    hr = IBufferByteAccess_Buffer(access, bytes);
    IBufferByteAccess_Release(access);
    return hr;
}

/* reads or writes at the wrapper's position; both locks are held, so a second operation waits for the first */
static HRESULT wrapper_transfer(struct wrapper *impl, BYTE *bytes, UINT32 count, BOOL write, BOOL partial, UINT32 *done)
{
    IStream *stream = impl->shared->stream;
    LARGE_INTEGER move;
    HRESULT hr;
    ULONG size;

    *done = 0;
    if (!count) return S_OK;
    AcquireSRWLockExclusive(&impl->shared->lock);
    move.QuadPart = impl->position;
    hr = IStream_Seek(stream, move, STREAM_SEEK_SET, NULL);
    while (SUCCEEDED(hr) && *done < count)
    {
        size = 0;
        if (write) hr = IStream_Write(stream, bytes + *done, count - *done, &size);
        else hr = IStream_Read(stream, bytes + *done, count - *done, &size);
        if (FAILED(hr) || !size) break;
        *done += size;
        if (partial) break;
    }
    ReleaseSRWLockExclusive(&impl->shared->lock);
    impl->position += *done;
    /* what was read before an error is still a result */
    return FAILED(hr) && (write || !*done) ? hr : S_OK;
}

DEFINE_WRAPPER_IINSPECTABLE(input, IInputStream)

static HRESULT WINAPI input_ReadAsync(IInputStream *iface, IBuffer *buffer, UINT32 count, InputStreamOptions options,
                                      IAsyncOperationWithProgress_IBuffer_UINT32 **operation)
{
    struct wrapper *impl = impl_from_IInputStream(iface);
    UINT32 capacity, done;
    BYTE *bytes;
    HRESULT hr;

    TRACE("iface %p, buffer %p, count %u, options %#x, operation %p.\n", iface, buffer, count, options, operation);

    *operation = NULL;
    if (!buffer) return E_POINTER;

    AcquireSRWLockExclusive(&impl->lock);
    if (!impl->shared)
    {
        ReleaseSRWLockExclusive(&impl->lock);
        return RO_E_CLOSED;
    }
    if (SUCCEEDED(hr = IBuffer_get_Capacity(buffer, &capacity)) && count > capacity) hr = E_INVALIDARG;
    if (SUCCEEDED(hr) && SUCCEEDED(hr = buffer_get_bytes(buffer, &bytes)) &&
        SUCCEEDED(hr = wrapper_transfer(impl, bytes, count, FALSE, !!(options & InputStreamOptions_Partial), &done)))
        hr = IBuffer_put_Length(buffer, done);
    ReleaseSRWLockExclusive(&impl->lock);

    return winrt_completed_op_progress_create(&IID_IAsyncOperationWithProgress_IBuffer_UINT32,
            L"Windows.Foundation.IAsyncOperationWithProgress`2<Windows.Storage.Streams.IBuffer, UInt32>",
            (IUnknown *)buffer, 0, hr, (void **)operation);
}

static const IInputStreamVtbl input_vtbl =
{
    input_QueryInterface,
    input_AddRef,
    input_Release,
    input_GetIids,
    input_GetRuntimeClassName,
    input_GetTrustLevel,
    input_ReadAsync,
};

DEFINE_WRAPPER_IINSPECTABLE(output, IOutputStream)

static HRESULT WINAPI output_WriteAsync(IOutputStream *iface, IBuffer *buffer,
                                        IAsyncOperationWithProgress_UINT32_UINT32 **operation)
{
    struct wrapper *impl = impl_from_IOutputStream(iface);
    UINT32 length, done = 0;
    BYTE *bytes;
    HRESULT hr;

    TRACE("iface %p, buffer %p, operation %p.\n", iface, buffer, operation);

    *operation = NULL;
    if (!buffer) return E_POINTER;

    AcquireSRWLockExclusive(&impl->lock);
    if (!impl->shared)
    {
        ReleaseSRWLockExclusive(&impl->lock);
        return RO_E_CLOSED;
    }
    if (SUCCEEDED(hr = IBuffer_get_Length(buffer, &length)) && SUCCEEDED(hr = buffer_get_bytes(buffer, &bytes)))
        hr = wrapper_transfer(impl, bytes, length, TRUE, FALSE, &done);
    ReleaseSRWLockExclusive(&impl->lock);

    return winrt_completed_op_progress_create(&IID_IAsyncOperationWithProgress_UINT32_UINT32,
            L"Windows.Foundation.IAsyncOperationWithProgress`2<UInt32, UInt32>", NULL, done, hr, (void **)operation);
}

static HRESULT WINAPI output_FlushAsync(IOutputStream *iface, IAsyncOperation_boolean **operation)
{
    struct shared_stream *shared = wrapper_get_shared(impl_from_IOutputStream(iface));
    HRESULT hr;

    TRACE("iface %p, operation %p.\n", iface, operation);

    *operation = NULL;
    if (!shared) return RO_E_CLOSED;
    AcquireSRWLockExclusive(&shared->lock);
    hr = IStream_Commit(shared->stream, STGC_DEFAULT);
    if (hr == E_NOTIMPL) hr = S_OK; /* a stream with nothing to commit, such as one over memory */
    ReleaseSRWLockExclusive(&shared->lock);
    shared_stream_release(shared);
    return winrt_completed_op_boolean_create(SUCCEEDED(hr), hr, operation);
}

static const IOutputStreamVtbl output_vtbl =
{
    output_QueryInterface,
    output_AddRef,
    output_Release,
    output_GetIids,
    output_GetRuntimeClassName,
    output_GetTrustLevel,
    output_WriteAsync,
    output_FlushAsync,
};

/* ---- IClosable ---- */

DEFINE_WRAPPER_IINSPECTABLE(closable, IClosable)

static HRESULT WINAPI closable_Close(IClosable *iface)
{
    struct wrapper *impl = impl_from_IClosable(iface);
    struct shared_stream *shared;

    TRACE("iface %p.\n", iface);

    AcquireSRWLockExclusive(&impl->lock);
    shared = impl->shared;
    impl->shared = NULL;
    ReleaseSRWLockExclusive(&impl->lock);
    if (shared) shared_stream_release(shared);
    return S_OK;
}

static const IClosableVtbl closable_vtbl =
{
    closable_QueryInterface,
    closable_AddRef,
    closable_Release,
    closable_GetIids,
    closable_GetRuntimeClassName,
    closable_GetTrustLevel,
    closable_Close,
};

static HRESULT wrapper_create(struct shared_stream *shared, enum wrapper_kind kind, BOOL can_write, UINT64 position,
                              struct wrapper **out)
{
    struct wrapper *impl;

    if (!(impl = calloc(1, sizeof(*impl)))) return E_OUTOFMEMORY;
    impl->IRandomAccessStream_iface.lpVtbl = &random_access_vtbl;
    impl->IInputStream_iface.lpVtbl = &input_vtbl;
    impl->IOutputStream_iface.lpVtbl = &output_vtbl;
    impl->IClosable_iface.lpVtbl = &closable_vtbl;
    impl->ref = 1;
    impl->kind = kind;
    impl->can_write = can_write;
    impl->position = position;
    InitializeSRWLock(&impl->lock);
    InterlockedIncrement(&shared->ref);
    impl->shared = shared;
    *out = impl;
    return S_OK;
}

/*************************************************************************
 * CreateRandomAccessStreamOverStream        [SHCORE.@]
 */
HRESULT WINAPI CreateRandomAccessStreamOverStream(IStream *stream, BSOS_OPTIONS options, REFIID riid, void **ppv)
{
    struct shared_stream *shared;
    struct wrapper *wrapper;
    BOOL can_write = FALSE;
    STATSTG stat;
    HRESULT hr;

    TRACE("(%p, %d, %s, %p)\n", stream, options, debugstr_guid(riid), ppv);

    if (!ppv) return E_POINTER;
    *ppv = NULL;
    if (!stream) return E_INVALIDARG; /* crashes on Windows */
    if (options & BSOS_PREFERDESTINATIONSTREAM) FIXME("IDestinationStreamFactory is not asked for.\n");

    if (SUCCEEDED(IStream_Stat(stream, &stat, STATFLAG_NONAME)))
        can_write = (stat.grfMode & (STGM_WRITE | STGM_READWRITE)) == STGM_READWRITE;

    if (!(shared = calloc(1, sizeof(*shared)))) return E_OUTOFMEMORY;
    shared->ref = 1;
    InitializeSRWLock(&shared->lock);
    IStream_AddRef((shared->stream = stream));
    hr = wrapper_create(shared, WRAPPER_RANDOM_ACCESS, can_write, 0, &wrapper);
    shared_stream_release(shared);
    if (FAILED(hr)) return hr;
    hr = wrapper_QueryInterface(wrapper, riid, ppv);
    wrapper_Release(wrapper);
    return hr;
}

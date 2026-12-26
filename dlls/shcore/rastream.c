/*
 * CreateStreamOverRandomAccessStream: an IStream over a Windows.Storage.Streams.IRandomAccessStream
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

/* Every call of the IStream waits for the asynchronous call of the stream it wraps. Reads and writes go through a
 * buffer over the caller's memory (IBufferByteAccess), so no data is copied unless the stream answers a read with a
 * buffer of its own. As on Windows, the wrapper has a position of its own, starting at 0, and leaves the stream's
 * position where it was: each read or write seeks the stream to the wrapper's position and back. */

#include <stdarg.h>

#define COBJMACROS

#include "windef.h"
#include "winbase.h"
#include "objbase.h"
#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Storage_Streams
#include "windows.storage.streams.h"
#include "robuffer.h"
#include "shcore.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(shcore);

/* ---- a buffer over memory of the caller ---------------------------------------------------------------- */

struct memory_buffer
{
    IBuffer IBuffer_iface;
    IBufferByteAccess IBufferByteAccess_iface;
    LONG ref;
    BYTE *data;
    UINT32 capacity;
    UINT32 length;
};

static inline struct memory_buffer *impl_from_IBuffer(IBuffer *iface)
{
    return CONTAINING_RECORD(iface, struct memory_buffer, IBuffer_iface);
}

static HRESULT WINAPI memory_buffer_QueryInterface(IBuffer *iface, REFIID iid, void **out)
{
    struct memory_buffer *impl = impl_from_IBuffer(iface);

    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IInspectable) || IsEqualGUID(iid, &IID_IAgileObject) ||
        IsEqualGUID(iid, &IID_IBuffer))
        *out = &impl->IBuffer_iface;
    else if (IsEqualGUID(iid, &IID_IBufferByteAccess))
        *out = &impl->IBufferByteAccess_iface;
    else
    {
        *out = NULL;
        return E_NOINTERFACE;
    }
    IUnknown_AddRef((IUnknown *)*out);
    return S_OK;
}

static ULONG WINAPI memory_buffer_AddRef(IBuffer *iface)
{
    struct memory_buffer *impl = impl_from_IBuffer(iface);
    return InterlockedIncrement(&impl->ref);
}

static ULONG WINAPI memory_buffer_Release(IBuffer *iface)
{
    struct memory_buffer *impl = impl_from_IBuffer(iface);
    ULONG ref = InterlockedDecrement(&impl->ref);
    if (!ref) free(impl);
    return ref;
}

static HRESULT WINAPI memory_buffer_GetIids(IBuffer *iface, ULONG *iid_count, IID **iids)
{
    return E_NOTIMPL;
}

static HRESULT WINAPI memory_buffer_GetRuntimeClassName(IBuffer *iface, HSTRING *class_name)
{
    return E_NOTIMPL;
}

static HRESULT WINAPI memory_buffer_GetTrustLevel(IBuffer *iface, TrustLevel *trust_level)
{
    return E_NOTIMPL;
}

static HRESULT WINAPI memory_buffer_get_Capacity(IBuffer *iface, UINT32 *value)
{
    *value = impl_from_IBuffer(iface)->capacity;
    return S_OK;
}

static HRESULT WINAPI memory_buffer_get_Length(IBuffer *iface, UINT32 *value)
{
    *value = impl_from_IBuffer(iface)->length;
    return S_OK;
}

static HRESULT WINAPI memory_buffer_put_Length(IBuffer *iface, UINT32 value)
{
    struct memory_buffer *impl = impl_from_IBuffer(iface);
    if (value > impl->capacity) return E_INVALIDARG;
    impl->length = value;
    return S_OK;
}

static const struct IBufferVtbl memory_buffer_vtbl =
{
    memory_buffer_QueryInterface,
    memory_buffer_AddRef,
    memory_buffer_Release,
    memory_buffer_GetIids,
    memory_buffer_GetRuntimeClassName,
    memory_buffer_GetTrustLevel,
    memory_buffer_get_Capacity,
    memory_buffer_get_Length,
    memory_buffer_put_Length,
};

static inline struct memory_buffer *impl_from_IBufferByteAccess(IBufferByteAccess *iface)
{
    return CONTAINING_RECORD(iface, struct memory_buffer, IBufferByteAccess_iface);
}

static HRESULT WINAPI byte_access_QueryInterface(IBufferByteAccess *iface, REFIID iid, void **out)
{
    return memory_buffer_QueryInterface(&impl_from_IBufferByteAccess(iface)->IBuffer_iface, iid, out);
}

static ULONG WINAPI byte_access_AddRef(IBufferByteAccess *iface)
{
    return memory_buffer_AddRef(&impl_from_IBufferByteAccess(iface)->IBuffer_iface);
}

static ULONG WINAPI byte_access_Release(IBufferByteAccess *iface)
{
    return memory_buffer_Release(&impl_from_IBufferByteAccess(iface)->IBuffer_iface);
}

static HRESULT WINAPI byte_access_Buffer(IBufferByteAccess *iface, BYTE **value)
{
    *value = impl_from_IBufferByteAccess(iface)->data;
    return S_OK;
}

static const struct IBufferByteAccessVtbl byte_access_vtbl =
{
    byte_access_QueryInterface,
    byte_access_AddRef,
    byte_access_Release,
    byte_access_Buffer,
};

static HRESULT memory_buffer_create(BYTE *data, UINT32 capacity, UINT32 length, struct memory_buffer **out)
{
    struct memory_buffer *impl;

    if (!(impl = calloc(1, sizeof(*impl)))) return E_OUTOFMEMORY;
    impl->IBuffer_iface.lpVtbl = &memory_buffer_vtbl;
    impl->IBufferByteAccess_iface.lpVtbl = &byte_access_vtbl;
    impl->ref = 1;
    impl->data = data;
    impl->capacity = capacity;
    impl->length = length;
    *out = impl;
    return S_OK;
}

/* ---- waiting for an asynchronous call ------------------------------------------------------------------- */

/* one completion handler for every kind of operation: they share the layout QueryInterface, AddRef, Release, Invoke */
struct waiter
{
    IUnknown IUnknown_iface;
    LONG ref;
    const GUID *iid;
    HANDLE event;
};

struct waiter_vtbl
{
    HRESULT (WINAPI *QueryInterface)(IUnknown *iface, REFIID iid, void **out);
    ULONG (WINAPI *AddRef)(IUnknown *iface);
    ULONG (WINAPI *Release)(IUnknown *iface);
    HRESULT (WINAPI *Invoke)(IUnknown *iface, IUnknown *operation, AsyncStatus status);
};

static inline struct waiter *impl_from_waiter(IUnknown *iface)
{
    return CONTAINING_RECORD(iface, struct waiter, IUnknown_iface);
}

static HRESULT WINAPI waiter_QueryInterface(IUnknown *iface, REFIID iid, void **out)
{
    struct waiter *impl = impl_from_waiter(iface);

    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IAgileObject) || IsEqualGUID(iid, impl->iid))
    {
        IUnknown_AddRef(iface);
        *out = iface;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI waiter_AddRef(IUnknown *iface)
{
    return InterlockedIncrement(&impl_from_waiter(iface)->ref);
}

static ULONG WINAPI waiter_Release(IUnknown *iface)
{
    struct waiter *impl = impl_from_waiter(iface);
    ULONG ref = InterlockedDecrement(&impl->ref);

    if (!ref)
    {
        CloseHandle(impl->event);
        free(impl);
    }
    return ref;
}

static HRESULT WINAPI waiter_Invoke(IUnknown *iface, IUnknown *operation, AsyncStatus status)
{
    SetEvent(impl_from_waiter(iface)->event);
    return S_OK;
}

static const struct waiter_vtbl waiter_vtbl =
{
    waiter_QueryInterface,
    waiter_AddRef,
    waiter_Release,
    waiter_Invoke,
};

static struct waiter *waiter_create(const GUID *iid)
{
    struct waiter *impl;

    if (!(impl = calloc(1, sizeof(*impl)))) return NULL;
    impl->IUnknown_iface.lpVtbl = (const IUnknownVtbl *)&waiter_vtbl;
    impl->ref = 1;
    impl->iid = iid;
    if (!(impl->event = CreateEventW(NULL, TRUE, FALSE, NULL)))
    {
        free(impl);
        return NULL;
    }
    return impl;
}

/* after the handler ran: the error of a failed or canceled operation */
static HRESULT operation_error(IUnknown *operation)
{
    AsyncStatus status;
    IAsyncInfo *info;
    HRESULT hr, error = S_OK;

    if (FAILED(hr = IUnknown_QueryInterface(operation, &IID_IAsyncInfo, (void **)&info))) return hr;
    if (SUCCEEDED(hr = IAsyncInfo_get_Status(info, &status)))
    {
        if (status == Error) hr = SUCCEEDED(IAsyncInfo_get_ErrorCode(info, &error)) && FAILED(error) ? error : E_FAIL;
        else if (status == Canceled) hr = E_ABORT;
    }
    IAsyncInfo_Release(info);
    return hr;
}

/* ---- the IStream ---------------------------------------------------------------------------------------- */

struct ras_stream
{
    IStream IStream_iface;
    LONG ref;
    IRandomAccessStream *stream;
    IInputStream *input;
    IOutputStream *output;
    UINT64 position;
};

static inline struct ras_stream *impl_from_IStream(IStream *iface)
{
    return CONTAINING_RECORD(iface, struct ras_stream, IStream_iface);
}

static HRESULT ras_stream_create(IRandomAccessStream *stream, UINT64 position, IStream **out);

/* move the stream to the wrapper's position, keeping the stream's own */
static HRESULT stream_enter(struct ras_stream *impl, UINT64 *saved)
{
    HRESULT hr;

    if (FAILED(hr = IRandomAccessStream_get_Position(impl->stream, saved))) return hr;
    return IRandomAccessStream_Seek(impl->stream, impl->position);
}

/* take the position the call left the stream at as the wrapper's, and put the stream's back */
static void stream_leave(struct ras_stream *impl, UINT64 saved)
{
    IRandomAccessStream_get_Position(impl->stream, &impl->position);
    IRandomAccessStream_Seek(impl->stream, saved);
}

static HRESULT WINAPI ras_stream_QueryInterface(IStream *iface, REFIID iid, void **out)
{
    TRACE("iface %p, iid %s, out %p.\n", iface, debugstr_guid(iid), out);

    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_ISequentialStream) || IsEqualGUID(iid, &IID_IStream))
    {
        IStream_AddRef(iface);
        *out = iface;
        return S_OK;
    }
    WARN("%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid(iid));
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI ras_stream_AddRef(IStream *iface)
{
    struct ras_stream *impl = impl_from_IStream(iface);
    ULONG ref = InterlockedIncrement(&impl->ref);
    TRACE("iface %p, ref %lu.\n", iface, ref);
    return ref;
}

static ULONG WINAPI ras_stream_Release(IStream *iface)
{
    struct ras_stream *impl = impl_from_IStream(iface);
    ULONG ref = InterlockedDecrement(&impl->ref);

    TRACE("iface %p, ref %lu.\n", iface, ref);

    if (!ref)
    {
        if (impl->input) IInputStream_Release(impl->input);
        if (impl->output) IOutputStream_Release(impl->output);
        IRandomAccessStream_Release(impl->stream);
        free(impl);
    }
    return ref;
}

static HRESULT WINAPI ras_stream_Read(IStream *iface, void *data, ULONG size, ULONG *read)
{
    struct ras_stream *impl = impl_from_IStream(iface);
    IAsyncOperationWithProgress_IBuffer_UINT32 *operation;
    IBufferByteAccess *access;
    struct memory_buffer *buffer;
    struct waiter *waiter;
    IBuffer *result;
    UINT32 length = 0;
    UINT64 saved, end;
    BYTE *bytes;
    HRESULT hr;

    TRACE("iface %p, data %p, size %lu, read %p.\n", iface, data, size, read);

    if (read) *read = 0;
    if (!impl->input) return STG_E_ACCESSDENIED;
    if (!size) return S_OK;
    /* at the end the stream is not asked: .NET's stream over memory answers E_INVALIDARG there, and Windows' wrapper over
     * it S_FALSE */
    if (SUCCEEDED(IRandomAccessStream_get_Size(impl->stream, &end)) && impl->position >= end) return S_FALSE;
    if (FAILED(hr = memory_buffer_create(data, size, 0, &buffer))) return hr;
    if (!(waiter = waiter_create(&IID_IAsyncOperationWithProgressCompletedHandler_IBuffer_UINT32)))
    {
        IBuffer_Release(&buffer->IBuffer_iface);
        return E_OUTOFMEMORY;
    }
    if (FAILED(hr = stream_enter(impl, &saved)))
    {
        IUnknown_Release(&waiter->IUnknown_iface);
        IBuffer_Release(&buffer->IBuffer_iface);
        return hr;
    }
    if (SUCCEEDED(hr = IInputStream_ReadAsync(impl->input, &buffer->IBuffer_iface, size, InputStreamOptions_None, &operation)))
    {
        if (SUCCEEDED(hr = IAsyncOperationWithProgress_IBuffer_UINT32_put_Completed(operation,
                (IAsyncOperationWithProgressCompletedHandler_IBuffer_UINT32 *)&waiter->IUnknown_iface)))
        {
            WaitForSingleObject(waiter->event, INFINITE);
            if (SUCCEEDED(hr = operation_error((IUnknown *)operation)) &&
                SUCCEEDED(hr = IAsyncOperationWithProgress_IBuffer_UINT32_GetResults(operation, &result)))
            {
                IBuffer_get_Length(result, &length);
                if (length > size) length = size;
                /* a stream may answer with a buffer of its own */
                if (result != &buffer->IBuffer_iface && length &&
                    SUCCEEDED(IBuffer_QueryInterface(result, &IID_IBufferByteAccess, (void **)&access)))
                {
                    if (SUCCEEDED(IBufferByteAccess_Buffer(access, &bytes))) memcpy(data, bytes, length);
                    IBufferByteAccess_Release(access);
                }
                IBuffer_Release(result);
            }
        }
        IAsyncOperationWithProgress_IBuffer_UINT32_Release(operation);
    }
    stream_leave(impl, saved);
    IUnknown_Release(&waiter->IUnknown_iface);
    IBuffer_Release(&buffer->IBuffer_iface);
    if (FAILED(hr)) return hr;
    if (read) *read = length;
    return length < size ? S_FALSE : S_OK;
}

static HRESULT WINAPI ras_stream_Write(IStream *iface, const void *data, ULONG size, ULONG *written)
{
    struct ras_stream *impl = impl_from_IStream(iface);
    IAsyncOperationWithProgress_UINT32_UINT32 *operation;
    struct memory_buffer *buffer;
    struct waiter *waiter;
    UINT32 done = 0;
    UINT64 saved;
    HRESULT hr;

    TRACE("iface %p, data %p, size %lu, written %p.\n", iface, data, size, written);

    if (written) *written = 0;
    if (!impl->output) return STG_E_ACCESSDENIED;
    if (!size) return S_OK;
    if (FAILED(hr = memory_buffer_create((BYTE *)data, size, size, &buffer))) return hr;
    if (!(waiter = waiter_create(&IID_IAsyncOperationWithProgressCompletedHandler_UINT32_UINT32)))
    {
        IBuffer_Release(&buffer->IBuffer_iface);
        return E_OUTOFMEMORY;
    }
    if (FAILED(hr = stream_enter(impl, &saved)))
    {
        IUnknown_Release(&waiter->IUnknown_iface);
        IBuffer_Release(&buffer->IBuffer_iface);
        return hr;
    }
    if (SUCCEEDED(hr = IOutputStream_WriteAsync(impl->output, &buffer->IBuffer_iface, &operation)))
    {
        if (SUCCEEDED(hr = IAsyncOperationWithProgress_UINT32_UINT32_put_Completed(operation,
                (IAsyncOperationWithProgressCompletedHandler_UINT32_UINT32 *)&waiter->IUnknown_iface)))
        {
            WaitForSingleObject(waiter->event, INFINITE);
            if (SUCCEEDED(hr = operation_error((IUnknown *)operation)))
                hr = IAsyncOperationWithProgress_UINT32_UINT32_GetResults(operation, &done);
        }
        IAsyncOperationWithProgress_UINT32_UINT32_Release(operation);
    }
    stream_leave(impl, saved);
    IUnknown_Release(&waiter->IUnknown_iface);
    IBuffer_Release(&buffer->IBuffer_iface);
    if (FAILED(hr)) return hr;
    if (written) *written = done;
    return done < size ? STG_E_MEDIUMFULL : S_OK;
}

static HRESULT WINAPI ras_stream_Seek(IStream *iface, LARGE_INTEGER move, DWORD origin, ULARGE_INTEGER *position)
{
    struct ras_stream *impl = impl_from_IStream(iface);
    UINT64 base = 0;
    LONGLONG target;
    HRESULT hr;

    TRACE("iface %p, move %s, origin %lu, position %p.\n", iface, wine_dbgstr_longlong(move.QuadPart), origin, position);

    switch (origin)
    {
    case STREAM_SEEK_SET: break;
    case STREAM_SEEK_CUR: base = impl->position; break;
    case STREAM_SEEK_END: if (FAILED(hr = IRandomAccessStream_get_Size(impl->stream, &base))) return hr; break;
    default: return STG_E_INVALIDFUNCTION;
    }
    target = (LONGLONG)base + move.QuadPart;
    if (target < 0) return STG_E_INVALIDFUNCTION;
    impl->position = target;
    if (position) position->QuadPart = target;
    return S_OK;
}

static HRESULT WINAPI ras_stream_SetSize(IStream *iface, ULARGE_INTEGER size)
{
    struct ras_stream *impl = impl_from_IStream(iface);
    TRACE("iface %p, size %s.\n", iface, wine_dbgstr_longlong(size.QuadPart));
    return IRandomAccessStream_put_Size(impl->stream, size.QuadPart);
}

static HRESULT WINAPI ras_stream_CopyTo(IStream *iface, IStream *dest, ULARGE_INTEGER size, ULARGE_INTEGER *read,
                                        ULARGE_INTEGER *written)
{
    ULONGLONG total_read = 0, total_written = 0;
    ULONG chunk, got, put;
    BYTE *data;
    HRESULT hr = S_OK;

    TRACE("iface %p, dest %p, size %s, read %p, written %p.\n", iface, dest, wine_dbgstr_longlong(size.QuadPart), read, written);

    if (!dest) return STG_E_INVALIDPOINTER;
    if (!(data = malloc(65536))) return E_OUTOFMEMORY;
    while (total_read < size.QuadPart)
    {
        chunk = min(65536, size.QuadPart - total_read);
        if (FAILED(hr = IStream_Read(iface, data, chunk, &got)) || !got) break;
        total_read += got;
        if (FAILED(hr = IStream_Write(dest, data, got, &put))) break;
        total_written += put;
        if (got < chunk) break;
    }
    free(data);
    if (read) read->QuadPart = total_read;
    if (written) written->QuadPart = total_written;
    return FAILED(hr) ? hr : S_OK;
}

static HRESULT WINAPI ras_stream_Commit(IStream *iface, DWORD flags)
{
    struct ras_stream *impl = impl_from_IStream(iface);
    IAsyncOperation_boolean *operation;
    struct waiter *waiter;
    boolean flushed;
    HRESULT hr;

    TRACE("iface %p, flags %#lx.\n", iface, flags);

    if (!impl->output) return S_OK;
    if (!(waiter = waiter_create(&IID_IAsyncOperationCompletedHandler_boolean))) return E_OUTOFMEMORY;
    if (SUCCEEDED(hr = IOutputStream_FlushAsync(impl->output, &operation)))
    {
        if (SUCCEEDED(hr = IAsyncOperation_boolean_put_Completed(operation,
                (IAsyncOperationCompletedHandler_boolean *)&waiter->IUnknown_iface)))
        {
            WaitForSingleObject(waiter->event, INFINITE);
            if (SUCCEEDED(hr = operation_error((IUnknown *)operation)))
                hr = IAsyncOperation_boolean_GetResults(operation, &flushed);
        }
        IAsyncOperation_boolean_Release(operation);
    }
    IUnknown_Release(&waiter->IUnknown_iface);
    return hr;
}

static HRESULT WINAPI ras_stream_Revert(IStream *iface)
{
    TRACE("iface %p.\n", iface);
    return S_OK;
}

static HRESULT WINAPI ras_stream_LockRegion(IStream *iface, ULARGE_INTEGER offset, ULARGE_INTEGER size, DWORD type)
{
    TRACE("iface %p, offset %s, size %s, type %lu.\n", iface, wine_dbgstr_longlong(offset.QuadPart),
          wine_dbgstr_longlong(size.QuadPart), type);
    return STG_E_INVALIDFUNCTION;
}

static HRESULT WINAPI ras_stream_UnlockRegion(IStream *iface, ULARGE_INTEGER offset, ULARGE_INTEGER size, DWORD type)
{
    TRACE("iface %p, offset %s, size %s, type %lu.\n", iface, wine_dbgstr_longlong(offset.QuadPart),
          wine_dbgstr_longlong(size.QuadPart), type);
    return STG_E_INVALIDFUNCTION;
}

static HRESULT WINAPI ras_stream_Stat(IStream *iface, STATSTG *stat, DWORD flags)
{
    struct ras_stream *impl = impl_from_IStream(iface);
    UINT64 size = 0;
    HRESULT hr;

    TRACE("iface %p, stat %p, flags %#lx.\n", iface, stat, flags);

    if (!stat) return STG_E_INVALIDPOINTER;
    if (FAILED(hr = IRandomAccessStream_get_Size(impl->stream, &size))) return hr;
    memset(stat, 0, sizeof(*stat));
    stat->type = STGTY_STREAM;
    stat->cbSize.QuadPart = size;
    stat->grfMode = impl->output ? (impl->input ? STGM_READWRITE : STGM_WRITE) : STGM_READ;
    return S_OK;
}

static HRESULT WINAPI ras_stream_Clone(IStream *iface, IStream **out)
{
    struct ras_stream *impl = impl_from_IStream(iface);

    TRACE("iface %p, out %p.\n", iface, out);

    if (!out) return STG_E_INVALIDPOINTER;
    /* another wrapper over the same stream, at the same position */
    return ras_stream_create(impl->stream, impl->position, out);
}

static const IStreamVtbl ras_stream_vtbl =
{
    ras_stream_QueryInterface,
    ras_stream_AddRef,
    ras_stream_Release,
    ras_stream_Read,
    ras_stream_Write,
    ras_stream_Seek,
    ras_stream_SetSize,
    ras_stream_CopyTo,
    ras_stream_Commit,
    ras_stream_Revert,
    ras_stream_LockRegion,
    ras_stream_UnlockRegion,
    ras_stream_Stat,
    ras_stream_Clone,
};

static HRESULT ras_stream_create(IRandomAccessStream *stream, UINT64 position, IStream **out)
{
    struct ras_stream *impl;
    boolean can_read = FALSE, can_write = FALSE;

    if (!(impl = calloc(1, sizeof(*impl)))) return E_OUTOFMEMORY;
    impl->IStream_iface.lpVtbl = &ras_stream_vtbl;
    impl->ref = 1;
    impl->position = position;
    IRandomAccessStream_AddRef((impl->stream = stream));
    IRandomAccessStream_get_CanRead(stream, &can_read);
    IRandomAccessStream_get_CanWrite(stream, &can_write);
    if (can_read) IRandomAccessStream_QueryInterface(stream, &IID_IInputStream, (void **)&impl->input);
    if (can_write) IRandomAccessStream_QueryInterface(stream, &IID_IOutputStream, (void **)&impl->output);
    *out = &impl->IStream_iface;
    return S_OK;
}

/*************************************************************************
 * CreateStreamOverRandomAccessStream        [SHCORE.@]
 */
HRESULT WINAPI CreateStreamOverRandomAccessStream(IUnknown *random_access_stream, REFIID riid, void **ppv)
{
    IRandomAccessStream *stream;
    IStream *wrapper;
    HRESULT hr;

    TRACE("(%p, %s, %p)\n", random_access_stream, debugstr_guid(riid), ppv);

    if (!ppv) return E_POINTER;
    *ppv = NULL;
    if (!random_access_stream) return E_INVALIDARG;
    if (FAILED(hr = IUnknown_QueryInterface(random_access_stream, &IID_IRandomAccessStream, (void **)&stream))) return hr;
    hr = ras_stream_create(stream, 0, &wrapper);
    IRandomAccessStream_Release(stream);
    if (FAILED(hr)) return hr;
    hr = IStream_QueryInterface(wrapper, riid, ppv);
    IStream_Release(wrapper);
    return hr;
}

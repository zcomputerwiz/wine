/*
 * Tests for the life of a MIME filter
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

#define COBJMACROS
#define CONST_VTABLE

#include <stdarg.h>
#include <stdlib.h>

#include "windef.h"
#include "winbase.h"
#include "ole2.h"
#include "urlmon.h"
#include "initguid.h"

#include "wine/test.h"

DEFINE_GUID(CLSID_test_filter, 0x5b1ca3f0,0x7b43,0x4b43,0x9b,0x43,0x00,0x00,0x00,0x00,0x04,0x43);

/* a filter that changes each byte. It may still be asked after its Terminate */
struct filter
{
    IInternetProtocol IInternetProtocol_iface;
    IInternetProtocolSink IInternetProtocolSink_iface;
    LONG ref;
    BOOL in_use;
    struct filter *next_released;
    IInternetProtocol *protocol;
    IInternetProtocolSink *sink;
    IInternetBindInfo *bind_info;
};

static BOOL release_in_terminate;    /* give back what Start got in Terminate, and not only at the end */
static HRESULT terminate_result, lock_result;
static struct filter *released_filters;    /* their memory is kept, so that a use after the release is seen */
static int filters_created, filters_alive, terminated, results;

static struct filter *impl_from_IInternetProtocol(IInternetProtocol *iface)
{
    return CONTAINING_RECORD(iface, struct filter, IInternetProtocol_iface);
}

static struct filter *impl_from_IInternetProtocolSink(IInternetProtocolSink *iface)
{
    return CONTAINING_RECORD(iface, struct filter, IInternetProtocolSink_iface);
}

static void release_start_objects(struct filter *filter)
{
    if (filter->protocol) IInternetProtocol_Release(filter->protocol);
    if (filter->sink) IInternetProtocolSink_Release(filter->sink);
    if (filter->bind_info) IInternetBindInfo_Release(filter->bind_info);
    filter->protocol = NULL;
    filter->sink = NULL;
    filter->bind_info = NULL;
}

static HRESULT WINAPI filter_QueryInterface(IInternetProtocol *iface, REFIID riid, void **out)
{
    struct filter *filter = impl_from_IInternetProtocol(iface);

    if (IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IInternetProtocolRoot)
            || IsEqualGUID(riid, &IID_IInternetProtocol))
        *out = &filter->IInternetProtocol_iface;
    else if (IsEqualGUID(riid, &IID_IInternetProtocolSink))
        *out = &filter->IInternetProtocolSink_iface;
    else
    {
        *out = NULL;
        return E_NOINTERFACE;
    }
    IInternetProtocol_AddRef(iface);
    return S_OK;
}

static ULONG WINAPI filter_AddRef(IInternetProtocol *iface)
{
    return InterlockedIncrement(&impl_from_IInternetProtocol(iface)->ref);
}

static ULONG WINAPI filter_Release(IInternetProtocol *iface)
{
    struct filter *filter = impl_from_IInternetProtocol(iface);
    LONG ref = InterlockedDecrement(&filter->ref);

    if (!ref)
    {
        release_start_objects(filter);
        filters_alive--;
        filter->in_use = FALSE;
        filter->next_released = released_filters;
        released_filters = filter;
    }
    return ref;
}

static HRESULT WINAPI filter_Start(IInternetProtocol *iface, const WCHAR *mime, IInternetProtocolSink *sink,
        IInternetBindInfo *bind_info, DWORD flags, HANDLE_PTR data)
{
    struct filter *filter = impl_from_IInternetProtocol(iface);
    PROTOCOLFILTERDATA *filter_data = (PROTOCOLFILTERDATA *)data;

    ok(flags == (PI_FILTER_MODE | PI_FORCE_ASYNC), "got flags %#lx\n", flags);
    IInternetProtocol_AddRef(filter->protocol = filter_data->pProtocol);
    IInternetProtocolSink_AddRef(filter->sink = sink);
    IInternetBindInfo_AddRef(filter->bind_info = bind_info);
    return S_OK;
}

static HRESULT WINAPI filter_Continue(IInternetProtocol *iface, PROTOCOLDATA *data)
{
    return IInternetProtocol_Continue(impl_from_IInternetProtocol(iface)->protocol, data);
}

static HRESULT WINAPI filter_Abort(IInternetProtocol *iface, HRESULT reason, DWORD options)
{
    struct filter *filter = impl_from_IInternetProtocol(iface);

    return filter->protocol ? IInternetProtocol_Abort(filter->protocol, reason, options) : S_OK;
}

static HRESULT WINAPI filter_Terminate(IInternetProtocol *iface, DWORD options)
{
    struct filter *filter = impl_from_IInternetProtocol(iface);
    HRESULT hr;

    terminated++;
    hr = filter->protocol ? IInternetProtocol_Terminate(filter->protocol, options) : S_OK;
    if (release_in_terminate) release_start_objects(filter);
    return terminate_result == S_OK ? hr : terminate_result;
}

static HRESULT WINAPI filter_Suspend(IInternetProtocol *iface)
{
    ok(0, "unexpected call\n");
    return E_NOTIMPL;
}

static HRESULT WINAPI filter_Resume(IInternetProtocol *iface)
{
    ok(0, "unexpected call\n");
    return E_NOTIMPL;
}

static HRESULT WINAPI filter_Read(IInternetProtocol *iface, void *buffer, ULONG size, ULONG *read)
{
    struct filter *filter = impl_from_IInternetProtocol(iface);
    HRESULT hr;
    ULONG i;

    if (!filter->protocol) return S_FALSE;
    *read = 0;
    hr = IInternetProtocol_Read(filter->protocol, buffer, size, read);
    for (i = 0; i < *read; i++) ((char *)buffer)[i] ^= 1;
    return hr;
}

static HRESULT WINAPI filter_Seek(IInternetProtocol *iface, LARGE_INTEGER move, DWORD origin, ULARGE_INTEGER *pos)
{
    return IInternetProtocol_Seek(impl_from_IInternetProtocol(iface)->protocol, move, origin, pos);
}

static HRESULT WINAPI filter_LockRequest(IInternetProtocol *iface, DWORD options)
{
    struct filter *filter = impl_from_IInternetProtocol(iface);

    if (lock_result != S_OK) return lock_result;
    return filter->protocol ? IInternetProtocol_LockRequest(filter->protocol, options) : S_OK;
}

static HRESULT WINAPI filter_UnlockRequest(IInternetProtocol *iface)
{
    struct filter *filter = impl_from_IInternetProtocol(iface);

    return filter->protocol ? IInternetProtocol_UnlockRequest(filter->protocol) : S_OK;
}

static const IInternetProtocolVtbl filter_vtbl =
{
    filter_QueryInterface,
    filter_AddRef,
    filter_Release,
    filter_Start,
    filter_Continue,
    filter_Abort,
    filter_Terminate,
    filter_Suspend,
    filter_Resume,
    filter_Read,
    filter_Seek,
    filter_LockRequest,
    filter_UnlockRequest
};

static HRESULT WINAPI sink_QueryInterface(IInternetProtocolSink *iface, REFIID riid, void **out)
{
    return IInternetProtocol_QueryInterface(&impl_from_IInternetProtocolSink(iface)->IInternetProtocol_iface, riid, out);
}

static ULONG WINAPI sink_AddRef(IInternetProtocolSink *iface)
{
    return IInternetProtocol_AddRef(&impl_from_IInternetProtocolSink(iface)->IInternetProtocol_iface);
}

static ULONG WINAPI sink_Release(IInternetProtocolSink *iface)
{
    return IInternetProtocol_Release(&impl_from_IInternetProtocolSink(iface)->IInternetProtocol_iface);
}

static HRESULT WINAPI sink_Switch(IInternetProtocolSink *iface, PROTOCOLDATA *data)
{
    return IInternetProtocolSink_Switch(impl_from_IInternetProtocolSink(iface)->sink, data);
}

static HRESULT WINAPI sink_ReportProgress(IInternetProtocolSink *iface, ULONG status, const WCHAR *text)
{
    return IInternetProtocolSink_ReportProgress(impl_from_IInternetProtocolSink(iface)->sink, status, text);
}

static HRESULT WINAPI sink_ReportData(IInternetProtocolSink *iface, DWORD flags, ULONG progress, ULONG max)
{
    struct filter *filter = impl_from_IInternetProtocolSink(iface);
    HRESULT hr;

    hr = IInternetProtocolSink_ReportData(filter->sink, flags, progress, max);
    ok(filter->in_use, "the filter was released during ReportData\n");
    return hr;
}

static HRESULT WINAPI sink_ReportResult(IInternetProtocolSink *iface, HRESULT result, DWORD error, const WCHAR *text)
{
    struct filter *filter = impl_from_IInternetProtocolSink(iface);
    HRESULT hr;

    hr = IInternetProtocolSink_ReportResult(filter->sink, result, error, text);
    ok(filter->in_use, "the filter was released during ReportResult\n");
    return hr;
}

static const IInternetProtocolSinkVtbl sink_vtbl =
{
    sink_QueryInterface,
    sink_AddRef,
    sink_Release,
    sink_Switch,
    sink_ReportProgress,
    sink_ReportData,
    sink_ReportResult
};

static HRESULT WINAPI factory_QueryInterface(IClassFactory *iface, REFIID riid, void **out)
{
    if (IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IClassFactory))
    {
        *out = iface;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI factory_AddRef(IClassFactory *iface)
{
    return 2;
}

static ULONG WINAPI factory_Release(IClassFactory *iface)
{
    return 1;
}

static HRESULT WINAPI factory_CreateInstance(IClassFactory *iface, IUnknown *outer, REFIID riid, void **out)
{
    struct filter *filter = calloc(1, sizeof(*filter));
    HRESULT hr;

    ok(!outer, "got an outer object\n");
    filter->IInternetProtocol_iface.lpVtbl = &filter_vtbl;
    filter->IInternetProtocolSink_iface.lpVtbl = &sink_vtbl;
    filter->ref = 1;
    filter->in_use = TRUE;
    filters_created++;
    filters_alive++;
    hr = IInternetProtocol_QueryInterface(&filter->IInternetProtocol_iface, riid, out);
    IInternetProtocol_Release(&filter->IInternetProtocol_iface);
    return hr;
}

static HRESULT WINAPI factory_LockServer(IClassFactory *iface, BOOL lock)
{
    return S_OK;
}

static const IClassFactoryVtbl factory_vtbl =
{
    factory_QueryInterface,
    factory_AddRef,
    factory_Release,
    factory_CreateInstance,
    factory_LockServer
};

static IClassFactory factory = { &factory_vtbl };

static void test_filter_release(void)
{
    static const struct
    {
        DWORD size;
        BOOL release_in_terminate;
        BOOL read;
    }
    tests[] =
    {
        { 11,     FALSE, FALSE },
        { 11,     TRUE,  FALSE },
        { 11,     FALSE, TRUE },
        { 100000, FALSE, FALSE },
        { 100000, TRUE,  TRUE },
        { 100000, FALSE, TRUE },
    };
    WCHAR dir[MAX_PATH], path[MAX_PATH];
    char *data, buffer[4096];
    ULONG read, total, raw;
    unsigned int i;
    IStream *stream;
    IMoniker *mon;
    IBindCtx *ctx;
    HANDLE file;
    DWORD size;
    HRESULT hr;
    BOOL ret;

    GetTempPathW(ARRAY_SIZE(dir), dir);
    data = malloc(100000);
    memset(data, 'x', 100000);

    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        winetest_push_context("test %u", i);
        release_in_terminate = tests[i].release_in_terminate;
        filters_created = filters_alive = terminated = 0;

        swprintf(path, ARRAY_SIZE(path), L"%surlmon_filter%u.winetest_filter", dir, i);
        file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
        ok(file != INVALID_HANDLE_VALUE, "got error %lu\n", GetLastError());
        WriteFile(file, data, tests[i].size, &size, NULL);
        CloseHandle(file);

        hr = CreateURLMonikerEx(NULL, path, &mon, URL_MK_UNIFORM);
        ok(hr == S_OK, "got %#lx\n", hr);
        hr = CreateBindCtx(0, &ctx);
        ok(hr == S_OK, "got %#lx\n", hr);
        stream = NULL;
        hr = IMoniker_BindToStorage(mon, ctx, NULL, &IID_IStream, (void **)&stream);
        ok(hr == S_OK, "got %#lx\n", hr);
        ok(filters_created == 1, "got %d filters\n", filters_created);
        ok(terminated == 1, "Terminate was called %d times\n", terminated);
        todo_wine ok(!filters_alive, "the filter was not released\n");

        if (tests[i].read)
        {
            total = 0;
            raw = 0;
            while (IStream_Read(stream, buffer, sizeof(buffer), &read) == S_OK && read)
            {
                total += read;
                while (read--) if (buffer[read] != ('x' ^ 1)) raw++;
            }
            ok(total == tests[i].size, "got %lu bytes\n", total);
            /* this stream reads the file itself */
            ok(raw == total, "%lu bytes went through the filter\n", total - raw);
        }
        if (stream) IStream_Release(stream);
        IBindCtx_Release(ctx);
        IMoniker_Release(mon);
        ok(!filters_alive, "the filter was not released with the stream\n");

        ret = DeleteFileW(path);
        ok(ret, "the file is still open, error %lu\n", GetLastError());
        winetest_pop_context();
    }

    free(data);
}

static IInternetProtocol *terminate_in_result;    /* the binding ends inside of the filter's own call */

static HRESULT WINAPI test_sink_QueryInterface(IInternetProtocolSink *iface, REFIID riid, void **out)
{
    if (IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IInternetProtocolSink))
    {
        *out = iface;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI test_sink_AddRef(IInternetProtocolSink *iface)
{
    return 2;
}

static ULONG WINAPI test_sink_Release(IInternetProtocolSink *iface)
{
    return 1;
}

static HRESULT WINAPI test_sink_Switch(IInternetProtocolSink *iface, PROTOCOLDATA *data)
{
    ok(0, "unexpected call\n");
    return E_NOTIMPL;
}

static HRESULT WINAPI test_sink_ReportProgress(IInternetProtocolSink *iface, ULONG status, const WCHAR *text)
{
    return S_OK;
}

static HRESULT WINAPI test_sink_ReportData(IInternetProtocolSink *iface, DWORD flags, ULONG progress, ULONG max)
{
    return S_OK;
}

static HRESULT WINAPI test_sink_ReportResult(IInternetProtocolSink *iface, HRESULT result, DWORD error, const WCHAR *text)
{
    ok(result == S_OK, "got %#lx\n", result);
    results++;
    if (terminate_in_result)
    {
        HRESULT hr = IInternetProtocol_Terminate(terminate_in_result, 0);
        ok(hr == S_OK, "got %#lx\n", hr);
    }
    return S_OK;
}

static const IInternetProtocolSinkVtbl test_sink_vtbl =
{
    test_sink_QueryInterface,
    test_sink_AddRef,
    test_sink_Release,
    test_sink_Switch,
    test_sink_ReportProgress,
    test_sink_ReportData,
    test_sink_ReportResult
};

static IInternetProtocolSink test_sink = { &test_sink_vtbl };

static HRESULT WINAPI bind_info_QueryInterface(IInternetBindInfo *iface, REFIID riid, void **out)
{
    if (IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IInternetBindInfo))
    {
        *out = iface;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI bind_info_AddRef(IInternetBindInfo *iface)
{
    return 2;
}

static ULONG WINAPI bind_info_Release(IInternetBindInfo *iface)
{
    return 1;
}

static HRESULT WINAPI bind_info_GetBindInfo(IInternetBindInfo *iface, DWORD *flags, BINDINFO *info)
{
    DWORD size = info->cbSize;

    *flags = 0;
    memset(info, 0, size);
    info->cbSize = size;
    return S_OK;
}

static HRESULT WINAPI bind_info_GetBindString(IInternetBindInfo *iface, ULONG type, WCHAR **strings, ULONG count,
        ULONG *fetched)
{
    return E_NOTIMPL;
}

static const IInternetBindInfoVtbl bind_info_vtbl =
{
    bind_info_QueryInterface,
    bind_info_AddRef,
    bind_info_Release,
    bind_info_GetBindInfo,
    bind_info_GetBindString
};

static IInternetBindInfo test_bind_info = { &bind_info_vtbl };

/* a protocol with its data in memory: there is no file that a stream could read instead */
static ULONG memory_size, memory_pos;
static int memory_locks, memory_terminated;

static HRESULT WINAPI memory_QueryInterface(IInternetProtocol *iface, REFIID riid, void **out)
{
    if (IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IInternetProtocolRoot)
            || IsEqualGUID(riid, &IID_IInternetProtocol))
    {
        *out = iface;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI memory_AddRef(IInternetProtocol *iface)
{
    return 2;
}

static ULONG WINAPI memory_Release(IInternetProtocol *iface)
{
    return 1;
}

static HRESULT WINAPI memory_Start(IInternetProtocol *iface, const WCHAR *url, IInternetProtocolSink *sink,
        IInternetBindInfo *bind_info, DWORD flags, HANDLE_PTR data)
{
    memory_pos = 0;
    IInternetProtocolSink_AddRef(sink);
    IInternetProtocolSink_ReportProgress(sink, BINDSTATUS_VERIFIEDMIMETYPEAVAILABLE, L"application/x-winetest-filter");
    IInternetProtocolSink_ReportData(sink, BSCF_FIRSTDATANOTIFICATION | BSCF_LASTDATANOTIFICATION
            | BSCF_DATAFULLYAVAILABLE, memory_size, memory_size);
    IInternetProtocolSink_ReportResult(sink, S_OK, 0, NULL);
    IInternetProtocolSink_Release(sink);
    return S_OK;
}

static HRESULT WINAPI memory_Continue(IInternetProtocol *iface, PROTOCOLDATA *data)
{
    return S_OK;
}

static HRESULT WINAPI memory_Abort(IInternetProtocol *iface, HRESULT reason, DWORD options)
{
    return S_OK;
}

static HRESULT WINAPI memory_Terminate(IInternetProtocol *iface, DWORD options)
{
    memory_terminated++;
    return S_OK;
}

static HRESULT WINAPI memory_Suspend(IInternetProtocol *iface)
{
    return E_NOTIMPL;
}

static HRESULT WINAPI memory_Resume(IInternetProtocol *iface)
{
    return E_NOTIMPL;
}

static HRESULT WINAPI memory_Read(IInternetProtocol *iface, void *buffer, ULONG size, ULONG *read)
{
    *read = min(size, memory_size - memory_pos);
    memset(buffer, 'x', *read);
    memory_pos += *read;
    return *read ? S_OK : S_FALSE;
}

static HRESULT WINAPI memory_Seek(IInternetProtocol *iface, LARGE_INTEGER move, DWORD origin, ULARGE_INTEGER *pos)
{
    return E_NOTIMPL;
}

static HRESULT WINAPI memory_LockRequest(IInternetProtocol *iface, DWORD options)
{
    memory_locks++;
    return S_OK;
}

static HRESULT WINAPI memory_UnlockRequest(IInternetProtocol *iface)
{
    memory_locks--;
    return S_OK;
}

static const IInternetProtocolVtbl memory_vtbl =
{
    memory_QueryInterface,
    memory_AddRef,
    memory_Release,
    memory_Start,
    memory_Continue,
    memory_Abort,
    memory_Terminate,
    memory_Suspend,
    memory_Resume,
    memory_Read,
    memory_Seek,
    memory_LockRequest,
    memory_UnlockRequest
};

static IInternetProtocol memory_protocol = { &memory_vtbl };

static HRESULT WINAPI memory_factory_CreateInstance(IClassFactory *iface, IUnknown *outer, REFIID riid, void **out)
{
    if (outer)
    {
        *out = NULL;
        return CLASS_E_NOAGGREGATION;
    }
    return IInternetProtocol_QueryInterface(&memory_protocol, riid, out);
}

static const IClassFactoryVtbl memory_factory_vtbl =
{
    factory_QueryInterface,
    factory_AddRef,
    factory_Release,
    memory_factory_CreateInstance,
    factory_LockServer
};

static IClassFactory memory_factory = { &memory_factory_vtbl };

static IStream *callback_stream;
static ULONG callback_total, callback_raw;
static enum { READ_LATER, READ_IN_CALLBACK, READ_BOTH } read_mode;
static int stopped;

static void read_stream(IStream *stream, ULONG max)
{
    char buffer[4096];
    ULONG read;

    while (max && SUCCEEDED(IStream_Read(stream, buffer, min(max, sizeof(buffer)), &read)) && read)
    {
        max -= read;
        callback_total += read;
        while (read--) if (buffer[read] != ('x' ^ 1)) callback_raw++;
    }
}

static HRESULT WINAPI callback_QueryInterface(IBindStatusCallback *iface, REFIID riid, void **out)
{
    if (IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IBindStatusCallback))
    {
        *out = iface;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI callback_AddRef(IBindStatusCallback *iface)
{
    return 2;
}

static ULONG WINAPI callback_Release(IBindStatusCallback *iface)
{
    return 1;
}

static HRESULT WINAPI callback_OnStartBinding(IBindStatusCallback *iface, DWORD reserved, IBinding *binding)
{
    return S_OK;
}

static HRESULT WINAPI callback_GetPriority(IBindStatusCallback *iface, LONG *priority)
{
    return E_NOTIMPL;
}

static HRESULT WINAPI callback_OnLowResource(IBindStatusCallback *iface, DWORD reserved)
{
    return E_NOTIMPL;
}

static HRESULT WINAPI callback_OnProgress(IBindStatusCallback *iface, ULONG progress, ULONG max, ULONG status,
        const WCHAR *text)
{
    return S_OK;
}

static HRESULT WINAPI callback_OnStopBinding(IBindStatusCallback *iface, HRESULT result, const WCHAR *error)
{
    ok(result == S_OK, "got %#lx\n", result);
    stopped++;
    return S_OK;
}

static HRESULT WINAPI callback_GetBindInfo(IBindStatusCallback *iface, DWORD *flags, BINDINFO *info)
{
    *flags = BINDF_ASYNCHRONOUS | BINDF_ASYNCSTORAGE | BINDF_PULLDATA;
    return S_OK;
}

static HRESULT WINAPI callback_OnDataAvailable(IBindStatusCallback *iface, DWORD flags, DWORD size, FORMATETC *format,
        STGMEDIUM *medium)
{
    ok(medium->tymed == TYMED_ISTREAM, "got %#lx\n", medium->tymed);
    if (read_mode == READ_IN_CALLBACK) read_stream(medium->pstm, ~0u);
    if (read_mode == READ_BOTH && !callback_total) read_stream(medium->pstm, 5);
    if (!callback_stream) IStream_AddRef(callback_stream = medium->pstm);
    return S_OK;
}

static HRESULT WINAPI callback_OnObjectAvailable(IBindStatusCallback *iface, REFIID riid, IUnknown *unk)
{
    ok(0, "unexpected call\n");
    return E_NOTIMPL;
}

static const IBindStatusCallbackVtbl callback_vtbl =
{
    callback_QueryInterface,
    callback_AddRef,
    callback_Release,
    callback_OnStartBinding,
    callback_GetPriority,
    callback_OnLowResource,
    callback_OnProgress,
    callback_OnStopBinding,
    callback_GetBindInfo,
    callback_OnDataAvailable,
    callback_OnObjectAvailable
};

static IBindStatusCallback callback = { &callback_vtbl };

/* A stream that reads through the binding still gets what the filter makes of the data after the binding has ended. The
 * filter goes with the stream at the latest. */
static void test_callback_stream(IInternetSession *session)
{
    WCHAR dir[MAX_PATH], path[MAX_PATH];
    IStream *stream;
    IMoniker *mon;
    IBindCtx *ctx;
    HANDLE file;
    DWORD size;
    HRESULT hr;
    BOOL ret;
    int i;

    hr = IInternetSession_RegisterNameSpace(session, &memory_factory, &CLSID_test_filter, L"winetest-memory", 0, NULL, 0);
    ok(hr == S_OK, "got %#lx\n", hr);
    memory_size = 100000;
    GetTempPathW(ARRAY_SIZE(dir), dir);
    swprintf(path, ARRAY_SIZE(path), L"%surlmon_callback.winetest_filter", dir);

    for (i = 0; i < 12; i++)
    {
        winetest_push_context("release in Terminate %d, %s, read %s", i & 1, i & 2 ? "file" : "memory",
                i < 4 ? "later" : i < 8 ? "in the callback" : "in both");
        release_in_terminate = i & 1;
        read_mode = i >> 2;
        filters_created = filters_alive = terminated = memory_locks = memory_terminated = stopped = 0;
        callback_total = callback_raw = 0;
        callback_stream = NULL;

        if (i & 2)
        {
            file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
            ok(file != INVALID_HANDLE_VALUE, "got error %lu\n", GetLastError());
            WriteFile(file, "xxxxxxxxxx", 10, &size, NULL);
            CloseHandle(file);
        }

        hr = CreateURLMonikerEx(NULL, i & 2 ? path : L"winetest-memory:data", &mon, URL_MK_UNIFORM);
        ok(hr == S_OK, "got %#lx\n", hr);
        hr = CreateAsyncBindCtx(0, &callback, NULL, &ctx);
        ok(hr == S_OK, "got %#lx\n", hr);
        stream = NULL;
        hr = IMoniker_BindToStorage(mon, ctx, NULL, &IID_IStream, (void **)&stream);
        ok(hr == S_OK, "got %#lx\n", hr);
        ok(filters_created == 1, "got %d filters\n", filters_created);
        ok(terminated == 1, "Terminate was called %d times\n", terminated);
        ok(stopped == 1, "OnStopBinding was called %d times\n", stopped);
        ok(!!callback_stream, "got no stream\n");
        if (read_mode != READ_IN_CALLBACK) ok(filters_alive, "the filter was released before the data was read\n");
        if (stream) IStream_Release(stream);
        IBindCtx_Release(ctx);
        IMoniker_Release(mon);
        if (callback_stream)
        {
            read_stream(callback_stream, ~0u);
            /* a filter that has let go of the protocol cannot read any more */
            if (read_mode == READ_IN_CALLBACK || !release_in_terminate)
                ok(callback_total == (i & 2 ? 10 : memory_size), "got %lu bytes\n", callback_total);
            ok(!callback_raw, "%lu bytes did not go through the filter\n", callback_raw);
            IStream_Release(callback_stream);
        }
        /* Windows keeps one that holds the protocol, unless the data comes from a file */
        ok(!filters_alive || broken(!(i & 3)), "the filter was not released\n");
        if (i & 2)
        {
            ret = DeleteFileW(path);
            ok(ret, "the file is still open, error %lu\n", GetLastError());
        }
        winetest_pop_context();
    }
    IInternetSession_UnregisterNameSpace(session, &memory_factory, L"winetest-memory");
}

/* the binding itself after its Terminate */
static void test_after_terminate(IInternetSession *session)
{
    WCHAR dir[MAX_PATH], path[MAX_PATH], url[MAX_PATH + 8];
    IInternetProtocol *protocol;
    HRESULT hr;
    char buffer[16];
    HANDLE file;
    DWORD size;
    ULONG read;
    int i, has_filter, locked;
    BOOL ret;

    GetTempPathW(ARRAY_SIZE(dir), dir);
    swprintf(path, ARRAY_SIZE(path), L"%surlmon_terminate.winetest_filter", dir);
    swprintf(url, ARRAY_SIZE(url), L"file:///%s", path);

    for (i = 0; i < 6; i++)
    {
        has_filter = i < 4;
        locked = !!(i & 2);
        winetest_push_context("release in Terminate %d, locked %d, filter %d", i & 1, locked, has_filter);
        release_in_terminate = i & 1;
        filters_created = filters_alive = terminated = results = 0;

        file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
        ok(file != INVALID_HANDLE_VALUE, "got error %lu\n", GetLastError());
        WriteFile(file, "0123456789", 10, &size, NULL);
        CloseHandle(file);

        if (i == 4) IInternetSession_UnregisterMimeFilter(session, &factory, L"application/x-winetest-filter");
        hr = IInternetSession_CreateBinding(session, NULL, url, NULL, NULL, &protocol, 0);
        ok(hr == S_OK, "got %#lx\n", hr);
        hr = IInternetProtocol_Start(protocol, url, &test_sink, &test_bind_info, 0, 0);
        ok(hr == S_OK, "got %#lx\n", hr);
        ok(results == 1, "got %d results\n", results);
        ok(filters_created == has_filter && filters_alive == has_filter, "%d filters created, %d alive\n", filters_created,
                filters_alive);
        read = 0;
        hr = IInternetProtocol_Read(protocol, buffer, 4, &read);
        ok(hr == S_OK && read == 4, "got %#lx, %lu bytes\n", hr, read);

        if (locked)
        {
            hr = IInternetProtocol_LockRequest(protocol, 0);
            ok(hr == S_OK, "got %#lx\n", hr);
        }
        hr = IInternetProtocol_Terminate(protocol, 0);
        ok(hr == S_OK, "got %#lx\n", hr);
        ok(terminated == has_filter, "the filter's Terminate was called %d times\n", terminated);
        ok(filters_alive == (has_filter && locked), "%d filters are alive\n", filters_alive);
        read = 77;
        hr = IInternetProtocol_Read(protocol, buffer, 4, &read);
        if (!has_filter)
            ok(hr == S_OK && read == 4 && !memcmp(buffer, "4567", 4), "got %#lx, %s\n", hr, debugstr_an(buffer, read));
        else if (!locked)
            ok(hr == E_ABORT && !read, "got %#lx, %s\n", hr, debugstr_an(buffer, read));
        else if (release_in_terminate)
            ok(hr == S_FALSE && !read, "got %#lx, %s\n", hr, debugstr_an(buffer, read));
        else
            ok(hr == S_OK && read == 4 && !memcmp(buffer, "5476", 4), "got %#lx, %s\n", hr, debugstr_an(buffer, read));

        hr = IInternetProtocol_Terminate(protocol, 0);
        ok(hr == (has_filter ? E_FAIL : S_OK), "got %#lx\n", hr);
        ok(terminated == has_filter, "the filter's Terminate was called %d times\n", terminated);
        if (locked)
        {
            hr = IInternetProtocol_UnlockRequest(protocol);
            ok(hr == S_OK, "got %#lx\n", hr);
            read = 77;
            hr = IInternetProtocol_Read(protocol, buffer, 4, &read);
            ok(hr == E_ABORT && !read, "got %#lx, %s\n", hr, debugstr_an(buffer, read));
            ok(!filters_alive, "the filter was not released with the lock\n");
        }
        IInternetProtocol_Release(protocol);
        ok(!filters_alive, "the filter was not released\n");
        ret = DeleteFileW(path);
        ok(ret, "the file is still open, error %lu\n", GetLastError());
        winetest_pop_context();
    }
}

static IInternetProtocol *start_binding(IInternetSession *session, const WCHAR *url, BOOL terminate)
{
    IInternetProtocol *protocol;
    HRESULT hr;

    filters_created = filters_alive = terminated = results = 0;
    hr = IInternetSession_CreateBinding(session, NULL, url, NULL, NULL, &protocol, 0);
    ok(hr == S_OK, "got %#lx\n", hr);
    terminate_in_result = terminate ? protocol : NULL;
    hr = IInternetProtocol_Start(protocol, url, &test_sink, &test_bind_info, 0, 0);
    ok(hr == S_OK, "got %#lx\n", hr);
    terminate_in_result = NULL;
    ok(filters_created == 1, "got %d filters\n", filters_created);
    ok(results == 1, "got %d results\n", results);
    return protocol;
}

#define check_filter_gone(protocol) check_filter_gone_(__LINE__, protocol)
static void check_filter_gone_(unsigned int line, IInternetProtocol *protocol)
{
    ULONG read = 77;
    char buffer[2];
    HRESULT hr;

    ok_(__FILE__, line)(terminated == 1, "the filter's Terminate was called %d times\n", terminated);
    ok_(__FILE__, line)(!filters_alive, "the filter was not released\n");
    hr = IInternetProtocol_Read(protocol, buffer, 1, &read);
    ok_(__FILE__, line)(hr == E_ABORT && !read, "got %#lx, %lu bytes\n", hr, read);
}

static void test_terminate_filter(IInternetSession *session)
{
    WCHAR dir[MAX_PATH], path[MAX_PATH], url[MAX_PATH + 8];
    IInternetProtocol *protocol;
    HANDLE file;
    DWORD size;
    HRESULT hr;

    hr = IInternetSession_RegisterMimeFilter(session, &factory, &CLSID_test_filter, L"application/x-winetest-filter");
    ok(hr == S_OK, "got %#lx\n", hr);
    GetTempPathW(ARRAY_SIZE(dir), dir);
    swprintf(path, ARRAY_SIZE(path), L"%surlmon_locks.winetest_filter", dir);
    swprintf(url, ARRAY_SIZE(url), L"file:///%s", path);
    file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    ok(file != INVALID_HANDLE_VALUE, "got error %lu\n", GetLastError());
    WriteFile(file, "xxxxxxxxxx", 10, &size, NULL);
    CloseHandle(file);
    release_in_terminate = FALSE;

    /* a lock that the filter refuses is none */
    protocol = start_binding(session, url, FALSE);
    lock_result = E_NOTIMPL;
    hr = IInternetProtocol_LockRequest(protocol, 0);
    ok(hr == E_NOTIMPL, "got %#lx\n", hr);
    lock_result = S_OK;
    hr = IInternetProtocol_Terminate(protocol, 0);
    ok(hr == S_OK, "got %#lx\n", hr);
    check_filter_gone(protocol);
    IInternetProtocol_Release(protocol);

    /* what the filter's Terminate returns does not matter */
    protocol = start_binding(session, url, FALSE);
    terminate_result = E_FAIL;
    hr = IInternetProtocol_Terminate(protocol, 0);
    ok(hr == S_OK, "got %#lx\n", hr);
    check_filter_gone(protocol);
    hr = IInternetProtocol_Terminate(protocol, 0);
    ok(hr == E_FAIL, "got %#lx\n", hr);
    terminate_result = S_OK;
    check_filter_gone(protocol);
    IInternetProtocol_Release(protocol);

    /* the filter lives until its own call has returned */
    protocol = start_binding(session, url, TRUE);
    check_filter_gone(protocol);
    IInternetProtocol_Release(protocol);

    ok(DeleteFileW(path), "the file is still open, error %lu\n", GetLastError());
    IInternetSession_UnregisterMimeFilter(session, &factory, L"application/x-winetest-filter");
}

START_TEST(filter)
{
    HKEY root = HKEY_CLASSES_ROOT, key;
    IInternetSession *session;
    struct filter *filter;
    HRESULT hr;

    /* the type of a file comes from its extension; without administrator rights it goes to the user's own classes */
    if (RegCreateKeyExW(root, L".winetest_filter", 0, NULL, 0, KEY_SET_VALUE, NULL, &key, NULL)
            && (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Classes", 0, KEY_ALL_ACCESS, &root)
            || RegCreateKeyExW(root, L".winetest_filter", 0, NULL, 0, KEY_SET_VALUE, NULL, &key, NULL)))
    {
        skip("cannot register a file extension\n");
        return;
    }
    RegSetValueExW(key, L"Content Type", 0, REG_SZ, (const BYTE *)L"application/x-winetest-filter",
            sizeof(L"application/x-winetest-filter"));
    RegCloseKey(key);

    CoInitialize(NULL);
    hr = CoInternetGetSession(0, &session, 0);
    ok(hr == S_OK, "got %#lx\n", hr);
    hr = IInternetSession_RegisterMimeFilter(session, &factory, &CLSID_test_filter, L"application/x-winetest-filter");
    ok(hr == S_OK, "got %#lx\n", hr);

    test_filter_release();
    test_callback_stream(session);
    test_after_terminate(session);
    test_terminate_filter(session);

    IInternetSession_UnregisterMimeFilter(session, &factory, L"application/x-winetest-filter");
    IInternetSession_Release(session);
    CoUninitialize();
    while ((filter = released_filters))
    {
        released_filters = filter->next_released;
        free(filter);
    }
    RegDeleteKeyW(root, L".winetest_filter");
    if (root != HKEY_CLASSES_ROOT) RegCloseKey(root);
}

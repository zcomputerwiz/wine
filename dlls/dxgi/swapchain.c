/*
 * Copyright 2008 Henri Verbeet for CodeWeavers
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
 *
 */

#include "dxgi_private.h"
#include "ntuser.h"
#include "wine/dcomp_underlay.h"

#define VKD3D_NO_VULKAN_H
#define VKD3D_NO_WIN32_TYPES
#include "wine/vulkan.h"
#include <vkd3d.h>

WINE_DEFAULT_DEBUG_CHANNEL(dxgi);
WINE_DECLARE_DEBUG_CHANNEL(winediag);

/* Binding/DC changes must not race Present's parameter snapshot/enqueue. */
static SRWLOCK dcomp_binding_lock = SRWLOCK_INIT;
/* Protect lookup/AddRef of notification-window registrations against final
 * Release. No renderer / window destruction runs while this lock is held. */
static SRWLOCK dcomp_notification_lock = SRWLOCK_INIT;

static void dcomp_surface_frames_trim(struct d3d11_swapchain *swapchain, BOOL keep);

static void d3d11_present_history_cleanup(struct d3d11_swapchain *swapchain)
{
    if (swapchain->present_history) wined3d_texture_decref(swapchain->present_history);
    if (swapchain->present_next) wined3d_texture_decref(swapchain->present_next);
    swapchain->present_history = swapchain->present_next = NULL;
    swapchain->present_history_valid = FALSE;
}

static DXGI_SWAP_EFFECT dxgi_swap_effect_from_wined3d(enum wined3d_swap_effect swap_effect)
{
    switch (swap_effect)
    {
        case WINED3D_SWAP_EFFECT_DISCARD:
            return DXGI_SWAP_EFFECT_DISCARD;
        case WINED3D_SWAP_EFFECT_SEQUENTIAL:
            return DXGI_SWAP_EFFECT_SEQUENTIAL;
        case WINED3D_SWAP_EFFECT_FLIP_DISCARD:
            return DXGI_SWAP_EFFECT_FLIP_DISCARD;
        case WINED3D_SWAP_EFFECT_FLIP_SEQUENTIAL:
            return DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        default:
            FIXME("Invalid swap effect %#x.\n", swap_effect);
            return DXGI_SWAP_EFFECT_DISCARD;
    }
}

static BOOL dxgi_validate_flip_swap_effect_format(DXGI_FORMAT format)
{
    switch (format)
    {
        case DXGI_FORMAT_R16G16B16A16_FLOAT:
        case DXGI_FORMAT_R10G10B10A2_UNORM:
        case DXGI_FORMAT_R8G8B8A8_UNORM:
        case DXGI_FORMAT_B8G8R8A8_UNORM:
            return TRUE;
        default:
            WARN("Invalid swapchain format %#x for flip presentation model.\n", format);
            return FALSE;
    }
}

BOOL dxgi_validate_swapchain_desc(const DXGI_SWAP_CHAIN_DESC1 *desc)
{
    unsigned int min_buffer_count;

    switch (desc->SwapEffect)
    {
        case DXGI_SWAP_EFFECT_DISCARD:
        case DXGI_SWAP_EFFECT_SEQUENTIAL:
            min_buffer_count = 1;
            break;

        case DXGI_SWAP_EFFECT_FLIP_DISCARD:
        case DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL:
            min_buffer_count = 2;

            if (desc->Format && !dxgi_validate_flip_swap_effect_format(desc->Format))
                return FALSE;

            if (desc->SampleDesc.Count != 1 || desc->SampleDesc.Quality)
            {
                WARN("Invalid sample desc %u, %u for swap effect %#x.\n",
                        desc->SampleDesc.Count, desc->SampleDesc.Quality, desc->SwapEffect);
                return FALSE;
            }
            break;

        default:
            WARN("Invalid swap effect %u used.\n", desc->SwapEffect);
            return FALSE;
    }

    if (desc->BufferCount < min_buffer_count || desc->BufferCount > DXGI_MAX_SWAP_CHAIN_BUFFERS)
    {
        WARN("BufferCount is %u.\n", desc->BufferCount);
        return FALSE;
    }

    return TRUE;
}

BOOL dxgi_validate_swapchain_fullscreen_desc(const DXGI_SWAP_CHAIN_FULLSCREEN_DESC *desc)
{
    if (desc && !desc->Windowed)
    {
        if (!(desc->ScanlineOrdering >= DXGI_MODE_SCANLINE_ORDER_UNSPECIFIED
                && desc->ScanlineOrdering <= DXGI_MODE_SCANLINE_ORDER_LOWER_FIELD_FIRST))
        {
            WARN("Invalid scaline order %#x.\n", desc->ScanlineOrdering);
            return FALSE;
        }

        if (!(desc->Scaling >= DXGI_MODE_SCALING_UNSPECIFIED
                && desc->Scaling <= DXGI_MODE_SCALING_STRETCHED))
        {
            WARN("Invalid scaling %#x.\n", desc->Scaling);
            return FALSE;
        }
    }

    return TRUE;
}

HRESULT dxgi_get_output_from_window(IWineDXGIFactory *factory, HWND window, IDXGIOutput **dxgi_output)
{
    unsigned int adapter_idx, output_idx;
    DXGI_OUTPUT_DESC desc;
    IDXGIAdapter *adapter;
    IDXGIOutput *output;
    HMONITOR monitor;
    HRESULT hr;

    if (!(monitor = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST)))
    {
        WARN("Failed to get monitor from window.\n");
        return DXGI_ERROR_INVALID_CALL;
    }

    for (adapter_idx = 0; SUCCEEDED(hr = IWineDXGIFactory_EnumAdapters(factory, adapter_idx, &adapter));
            ++adapter_idx)
    {
        for (output_idx = 0; SUCCEEDED(hr = IDXGIAdapter_EnumOutputs(adapter, output_idx,
                &output)); ++output_idx)
        {
            if (FAILED(hr = IDXGIOutput_GetDesc(output, &desc)))
            {
                WARN("Adapter %u output %u: Failed to get output desc, hr %#lx.\n", adapter_idx,
                        output_idx, hr);
                IDXGIOutput_Release(output);
                continue;
            }

            if (desc.Monitor == monitor)
            {
                *dxgi_output = output;
                IDXGIAdapter_Release(adapter);
                return S_OK;
            }

            IDXGIOutput_Release(output);
        }
        IDXGIAdapter_Release(adapter);
    }

    if (hr != DXGI_ERROR_NOT_FOUND)
        WARN("Failed to enumerate outputs, hr %#lx.\n", hr);

    WARN("Output could not be found.\n");
    return DXGI_ERROR_NOT_FOUND;
}

static HRESULT dxgi_swapchain_resize_target(struct wined3d_swapchain_state *state,
        const DXGI_MODE_DESC *target_mode_desc)
{
    struct wined3d_display_mode mode;

    if (!target_mode_desc)
    {
        WARN("Invalid pointer.\n");
        return DXGI_ERROR_INVALID_CALL;
    }

    TRACE("Mode: %s.\n", debug_dxgi_mode(target_mode_desc));

    if (target_mode_desc->Scaling)
        FIXME("Ignoring scaling %#x.\n", target_mode_desc->Scaling);

    wined3d_display_mode_from_dxgi(&mode, target_mode_desc);

    return wined3d_swapchain_state_resize_target(state, &mode);
}

static HWND d3d11_swapchain_get_hwnd(struct d3d11_swapchain *swapchain)
{
    struct wined3d_swapchain_desc wined3d_desc;

    wined3d_mutex_lock();
    wined3d_swapchain_get_desc(swapchain->wined3d_swapchain, &wined3d_desc);
    wined3d_mutex_unlock();

    return wined3d_desc.device_window;
}

/* IUnknown methods */

static HRESULT STDMETHODCALLTYPE d3d11_swapchain_QueryInterface(IDXGISwapChain4 *iface, REFIID riid, void **object)
{
    struct d3d11_swapchain *swapchain = d3d11_swapchain_from_IDXGISwapChain4(iface);

    TRACE("iface %p, riid %s, object %p\n", iface, debugstr_guid(riid), object);

    if (IsEqualGUID(riid, &IID_IWineDCompSwapChain) && swapchain->comp_wnd)
    {
        *object = &swapchain->IWineDCompSwapChain_iface;
        IUnknown_AddRef(iface);
        return S_OK;
    }

    if (IsEqualGUID(riid, &IID_IUnknown)
            || IsEqualGUID(riid, &IID_IDXGIObject)
            || IsEqualGUID(riid, &IID_IDXGIDeviceSubObject)
            || IsEqualGUID(riid, &IID_IDXGISwapChain)
            || IsEqualGUID(riid, &IID_IDXGISwapChain1)
            || IsEqualGUID(riid, &IID_IDXGISwapChain2)
            || IsEqualGUID(riid, &IID_IDXGISwapChain3)
            || IsEqualGUID(riid, &IID_IDXGISwapChain4))
    {
        IUnknown_AddRef(iface);
        *object = iface;
        return S_OK;
    }

    WARN("%s not implemented, returning E_NOINTERFACE\n", debugstr_guid(riid));

    *object = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE d3d11_swapchain_AddRef(IDXGISwapChain4 *iface)
{
    struct d3d11_swapchain *swapchain = d3d11_swapchain_from_IDXGISwapChain4(iface);
    ULONG refcount = InterlockedIncrement(&swapchain->refcount);

    TRACE("%p increasing refcount to %lu.\n", swapchain, refcount);

    if (refcount == 1)
        wined3d_swapchain_incref(swapchain->wined3d_swapchain);

    return refcount;
}

/* The window surface a target is drawn into may be its top-level window's (a child target, as Chromium's), and a target
 * can show that window's pixels under its own: that surface's flushes (the application's painting, an expose when a
 * window above goes away, a region change) must ask for the retained frames of every target in the window again, so the
 * top-level window names a receiver for them (WINE_DCOMP_REPAINT_RECEIVER_PROP). The process of the window goes before
 * others with a target in it: a receiver there lives as long as the window. */
static void dcomp_set_repaint_sink(HWND target, HWND sink)
{
    HWND root = GetAncestor(target, GA_ROOT), receiver = dcomp_repaint_receiver(sink), current;
    DWORD pid = 0;

    SetPropW(target, WINE_DCOMP_REPAINT_SINK_PROP, sink);
    if (!root || (current = GetPropW(root, WINE_DCOMP_REPAINT_RECEIVER_PROP)) == receiver) return;
    GetWindowThreadProcessId(root, &pid);
    if (pid == GetCurrentProcessId() || !IsWindow(current)) SetPropW(root, WINE_DCOMP_REPAINT_RECEIVER_PROP, receiver);
}

static void dcomp_remove_repaint_sink(HWND target, HWND sink)
{
    if (GetPropW(target, WINE_DCOMP_REPAINT_SINK_PROP) == sink) RemovePropW(target, WINE_DCOMP_REPAINT_SINK_PROP);
}

static ULONG STDMETHODCALLTYPE d3d11_swapchain_Release(IDXGISwapChain4 *iface)
{
    struct d3d11_swapchain *swapchain = d3d11_swapchain_from_IDXGISwapChain4(iface);
    ULONG refcount;

    if (swapchain->comp_wnd) AcquireSRWLockExclusive(&dcomp_notification_lock);
    refcount = InterlockedDecrement(&swapchain->refcount);
    if (!refcount && swapchain->comp_wnd)
    {
        RemovePropW(swapchain->comp_wnd, L"__wine_dcomp_swapchain");
        RemovePropW(swapchain->sink_wnd, L"__wine_dcomp_swapchain");
    }
    if (swapchain->comp_wnd) ReleaseSRWLockExclusive(&dcomp_notification_lock);

    TRACE("%p decreasing refcount to %lu.\n", swapchain, refcount);

    if (!refcount)
    {
        IWineDXGIDevice *device = swapchain->device;
        HWND comp_wnd = swapchain->comp_wnd;

        if (swapchain->comp_wnd)
        {
            AcquireSRWLockExclusive(&dcomp_binding_lock);
            if (swapchain->target_hwnd) dcomp_remove_repaint_sink(swapchain->target_hwnd, swapchain->sink_wnd);
            dcomp_surface_frames_trim(swapchain, FALSE);
            ReleaseSRWLockExclusive(&dcomp_binding_lock);
            if (swapchain->sink_wnd != swapchain->comp_wnd) dcomp_destroy_window(swapchain->sink_wnd);
        }
        if (swapchain->target)
        {
            WARN("Releasing fullscreen swapchain.\n");
            IDXGIOutput_Release(swapchain->target);
        }
        IWineDXGIFactory_Release(swapchain->factory);
        wined3d_mutex_lock();
        d3d11_present_history_cleanup(swapchain);
        wined3d_mutex_unlock();
        wined3d_swapchain_decref(swapchain->wined3d_swapchain);
        /* After the wined3d swapchain, whose queued presents and device context use the window. Only the window's
         * thread can destroy it: the last Release may come from another thread (an application's render thread, or
         * dxgi's repaint thread), and DestroyWindow then failed and leaked the window. The swapchain may be freed by
         * now. */
        if (comp_wnd) dcomp_destroy_window(comp_wnd);
        IWineDXGIDevice_Release(device);
    }

    return refcount;
}

/* Returns whether the repaint drew through GDI. */
BOOL dcomp_swapchain_repaint(HWND window)
{
    HWND target, marked = NULL;
    BOOL copied, gdi = FALSE;
    struct d3d11_swapchain *swapchain;
    IDXGISwapChain4 *iface;
    RECT empty = {0};

    AcquireSRWLockShared(&dcomp_notification_lock);
    iface = GetPropW(window, L"__wine_dcomp_swapchain");
    if (iface) IDXGISwapChain4_AddRef(iface);
    ReleaseSRWLockShared(&dcomp_notification_lock);
    if (!iface) return FALSE;
    swapchain = d3d11_swapchain_from_IDXGISwapChain4(iface);
    TRACE("window %p, swapchain %p, target %p.\n", window, swapchain, swapchain->target_hwnd);
    AcquireSRWLockShared(&dcomp_binding_lock);
    if ((target = swapchain->target_hwnd) && GetPropW(target, WINE_DCOMP_REPAINT_SINK_PROP) == window)
    {
        /* Drawing through GDI (wined3d_swapchain_repaint_gdi) leaves the surface of the top-level window dirty until some
         * thread's next idle flush, which would ask for another repaint, for ever (BINT-16, B197): that window's own
         * surface, and no other, is flushed below while the window is marked. What this thread did not draw is not
         * flushed so: the flush of the application's painting must ask for the repaint that shows it (BGFX-34). */
        if (GetPropW(target, WINE_DCOMP_GDI_PRESENT_PROP) && (marked = GetAncestor(target, GA_ROOT)))
            SetPropW(marked, WINE_DCOMP_REPAINTING_PROP, ULongToHandle(GetCurrentThreadId()));
        /* The last frame of an offscreen target is kept: copying it to the window again needs no renderer. Otherwise
         * the retained frames are drawn again, on whatever thread the repaint arrives on, dxgi's own included: the
         * present is a clear-only present, which takes the wined3d mutex and hands the composition to the command
         * stream, and touches nothing of the device's immediate context or of the swapchain's Present state
         * (present_lock, the present history). Commit makes the same call on the application's thread. Lock order
         * is that of Present and Commit: dcomp_binding_lock, then the wined3d mutex. Drawing the frames again only
         * on the application's own thread (7c95637d) left a window black whose content was lost between its first
         * present and its first expose when the application never presented again (WineExplorer BINT-15).
         *
         * The repaint thread is shared by every window, so it does not wait for the command stream without a
         * bound: when no slot of the frame latency frees up in WINED3D_PRESENT_TRY_WAIT_MS, nothing was submitted
         * (WINED3DOK_PRESENT_BUSY) and the repaint is requested again, the burst of requests coalesced as for any
         * other. A request is never dropped. */
        /* The kept frame is out of date where it was composed over the window's own pixels, which are what changed:
         * shown at once all the same, and composed anew (BGFX-34).
         * A window whose composition is presented through GDI draws its kept last composition again (the
         * application's own painting of the window covered it); it has no rendered offscreen surface to copy. */
        copied = NtUserCallHwnd(target, NtUserCallHwnd_PresentClientSurfaces);
        if ((!copied || wined3d_swapchain_composed_over_window(swapchain->wined3d_swapchain))
                && !(gdi = wined3d_swapchain_repaint_gdi(swapchain->wined3d_swapchain))
                && wined3d_swapchain_present(swapchain->wined3d_swapchain, &empty, &empty, target,
                        0, WINED3D_PRESENT_CLEAR_ONLY | WINED3D_PRESENT_TRY_WAIT) == WINED3DOK_PRESENT_BUSY)
        {
            TRACE("The frame latency has no free slot, the repaint of %p is requested again.\n", window);
            PostMessageW(window, WM_WINE_DCOMP_REPAINT, 0, 0);
        }
    }
    ReleaseSRWLockShared(&dcomp_binding_lock);
    if (gdi) NtUserCallHwnd(target, NtUserCallHwnd_FlushWindowSurface);
    if (marked) RemovePropW(marked, WINE_DCOMP_REPAINTING_PROP);
    IDXGISwapChain4_Release(iface);
    return gdi;
}

/* IDXGIObject methods */

static HRESULT STDMETHODCALLTYPE d3d11_swapchain_SetPrivateData(IDXGISwapChain4 *iface,
        REFGUID guid, UINT data_size, const void *data)
{
    struct d3d11_swapchain *swapchain = d3d11_swapchain_from_IDXGISwapChain4(iface);

    TRACE("iface %p, guid %s, data_size %u, data %p.\n", iface, debugstr_guid(guid), data_size, data);

    return dxgi_set_private_data(&swapchain->private_store, guid, data_size, data);
}

static HRESULT STDMETHODCALLTYPE d3d11_swapchain_SetPrivateDataInterface(IDXGISwapChain4 *iface,
        REFGUID guid, const IUnknown *object)
{
    struct d3d11_swapchain *swapchain = d3d11_swapchain_from_IDXGISwapChain4(iface);

    TRACE("iface %p, guid %s, object %p.\n", iface, debugstr_guid(guid), object);

    return dxgi_set_private_data_interface(&swapchain->private_store, guid, object);
}

static HRESULT STDMETHODCALLTYPE d3d11_swapchain_GetPrivateData(IDXGISwapChain4 *iface,
        REFGUID guid, UINT *data_size, void *data)
{
    static const GUID dcomp_stats_guid = {0xa1042da3,0x2ea1,0x4d9a,{0xa4,0x03,0x01,0x1e,0xd3,0x61,0x83,0xfb}};
    struct d3d11_swapchain *swapchain = d3d11_swapchain_from_IDXGISwapChain4(iface);

    TRACE("iface %p, guid %s, data_size %p, data %p.\n", iface, debugstr_guid(guid), data_size, data);

    if (swapchain->comp_wnd && IsEqualGUID(guid, &dcomp_stats_guid))
    {
        struct wined3d_dcomp_stats stats;
        if (!data_size) return E_INVALIDARG;
        /* callers of the first version of the structure get its first WINED3D_DCOMP_STATS_V1_SIZE bytes */
        if (*data_size < WINED3D_DCOMP_STATS_V1_SIZE)
        {
            *data_size = sizeof(struct wined3d_dcomp_stats);
            return DXGI_ERROR_MORE_DATA;
        }
        if (!data) return E_INVALIDARG;
        AcquireSRWLockShared(&dcomp_binding_lock);
        wined3d_swapchain_get_dcomp_stats(swapchain->wined3d_swapchain, &stats);
        stats.surface_reuses = swapchain->surface_reuses;
        stats.surface_map_readbacks = swapchain->surface_map_readbacks;
        ReleaseSRWLockShared(&dcomp_binding_lock);
        if (*data_size < sizeof(stats)) *data_size = WINED3D_DCOMP_STATS_V1_SIZE;
        else *data_size = sizeof(stats);
        memcpy(data, &stats, *data_size);
        return S_OK;
    }

    return dxgi_get_private_data(&swapchain->private_store, guid, data_size, data);
}

static HRESULT STDMETHODCALLTYPE d3d11_swapchain_GetParent(IDXGISwapChain4 *iface, REFIID riid, void **parent)
{
    struct d3d11_swapchain *swapchain = d3d11_swapchain_from_IDXGISwapChain4(iface);

    TRACE("iface %p, riid %s, parent %p.\n", iface, debugstr_guid(riid), parent);

    return IWineDXGIFactory_QueryInterface(swapchain->factory, riid, parent);
}

/* IDXGIDeviceSubObject methods */

static HRESULT STDMETHODCALLTYPE d3d11_swapchain_GetDevice(IDXGISwapChain4 *iface, REFIID riid, void **device)
{
    struct d3d11_swapchain *swapchain = d3d11_swapchain_from_IDXGISwapChain4(iface);

    TRACE("iface %p, riid %s, device %p.\n", iface, debugstr_guid(riid), device);

    return IWineDXGIDevice_QueryInterface(swapchain->device, riid, device);
}

/* IDXGISwapChain1 methods */

static inline struct d3d11_swapchain *impl_from_IWineDCompSwapChain(IWineDCompSwapChain *iface)
{
    return CONTAINING_RECORD(iface, struct d3d11_swapchain, IWineDCompSwapChain_iface);
}

static HRESULT STDMETHODCALLTYPE dcomp_binding_QueryInterface(IWineDCompSwapChain *iface, REFIID iid, void **out)
{
    return d3d11_swapchain_QueryInterface(&impl_from_IWineDCompSwapChain(iface)->IDXGISwapChain4_iface, iid, out);
}

static ULONG STDMETHODCALLTYPE dcomp_binding_AddRef(IWineDCompSwapChain *iface)
{
    return d3d11_swapchain_AddRef(&impl_from_IWineDCompSwapChain(iface)->IDXGISwapChain4_iface);
}

static ULONG STDMETHODCALLTYPE dcomp_binding_Release(IWineDCompSwapChain *iface)
{
    return d3d11_swapchain_Release(&impl_from_IWineDCompSwapChain(iface)->IDXGISwapChain4_iface);
}

/* CPU copy of a composition surface's texture as a retained frame. Runs on the committing thread through the
 * surface device's immediate context; WineD3D's CS thread owns all GL work. The immediate context is shared with
 * the app thread (which draws and calls EndDraw on it), so the copy is serialized with ID3D11Multithread, the same
 * lock the app's D3D11 calls take. Returns E_NOTIMPL for an unsupported format and the D3D11 HRESULT (typically
 * E_OUTOFMEMORY) for a staging/Map failure. */
static HRESULT dcomp_surface_frame(ID3D11Texture2D *texture, struct wined3d_dcomp_frame **out)
{
    D3D11_MAPPED_SUBRESOURCE map;
    ID3D11DeviceContext *context;
    D3D11_TEXTURE2D_DESC desc;
    ID3D11Texture2D *staging = NULL;
    ID3D11Device *device;
    ID3D11Multithread *multithread = NULL;
    HRESULT hr;

    *out = NULL;
    ID3D11Texture2D_GetDesc(texture, &desc);
    if (desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM && desc.Format != DXGI_FORMAT_R8G8B8A8_UNORM)
        return E_NOTIMPL;
    TRACE("staging readback of a %ux%u composition surface.\n", desc.Width, desc.Height);
    ID3D11Texture2D_GetDevice(texture, &device);
    desc.MipLevels = desc.ArraySize = 1;
    desc.SampleDesc.Count = 1;
    desc.SampleDesc.Quality = 0;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    desc.MiscFlags = 0;
    if (FAILED(hr = ID3D11Device_CreateTexture2D(device, &desc, NULL, &staging)))
    {
        ID3D11Device_Release(device);
        return hr;
    }
    ID3D11Device_GetImmediateContext(device, &context);
    if (SUCCEEDED(IUnknown_QueryInterface((IUnknown *)context, &IID_ID3D11Multithread, (void **)&multithread)))
        ID3D11Multithread_Enter(multithread);
    ID3D11DeviceContext_CopyResource(context, (ID3D11Resource *)staging, (ID3D11Resource *)texture);
    hr = ID3D11DeviceContext_Map(context, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &map);
    if (SUCCEEDED(hr))
    {
        *out = wined3d_dcomp_frame_create_from_pixels(map.pData, map.RowPitch, desc.Width, desc.Height,
                desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM);
        if (!*out) hr = E_OUTOFMEMORY;
        ID3D11DeviceContext_Unmap(context, (ID3D11Resource *)staging, 0);
    }
    if (multithread)
    {
        ID3D11Multithread_Leave(multithread);
        ID3D11Multithread_Release(multithread);
    }
    ID3D11DeviceContext_Release(context);
    ID3D11Texture2D_Release(staging);
    ID3D11Device_Release(device);
    return hr;
}

static void dcomp_surface_frames_cleanup(struct dcomp_surface_frames *entry)
{
    if (entry->frames[0]) wined3d_dcomp_frame_release(entry->frames[0]);
    if (entry->frames[1]) wined3d_dcomp_frame_release(entry->frames[1]);
    if (entry->texture) ID3D11Texture2D_Release(entry->texture);
}

/* Drops the entries of surfaces the last prepared scene did not show; with keep FALSE, all of them. */
static void dcomp_surface_frames_trim(struct d3d11_swapchain *swapchain, BOOL keep)
{
    unsigned int i, j;

    for (i = j = 0; i < swapchain->surface_frame_count; ++i)
    {
        struct dcomp_surface_frames *entry = &swapchain->surface_frames[i];
        if (keep && entry->used)
        {
            entry->used = FALSE;
            swapchain->surface_frames[j++] = *entry;
        }
        else
            dcomp_surface_frames_cleanup(entry);
    }
    swapchain->surface_frame_count = j;
    if (!j)
    {
        free(swapchain->surface_frames);
        swapchain->surface_frames = NULL;
        swapchain->surface_frame_capacity = 0;
    }
}

static struct dcomp_surface_frames *dcomp_surface_frames_get(struct d3d11_swapchain *swapchain,
        IWineDCompSurface *surface, ID3D11Texture2D *texture)
{
    struct dcomp_surface_frames *entry;
    unsigned int i;

    for (i = 0; i < swapchain->surface_frame_count; ++i)
    {
        entry = &swapchain->surface_frames[i];
        if (entry->surface != surface) continue;
        /* the surface was resized: frames of its old texture are no use */
        if (entry->texture != texture)
        {
            dcomp_surface_frames_cleanup(entry);
            memset(entry, 0, sizeof(*entry));
            entry->surface = surface;
            entry->texture = texture;
            ID3D11Texture2D_AddRef(texture);
        }
        return entry;
    }
    if (swapchain->surface_frame_count == swapchain->surface_frame_capacity)
    {
        unsigned int capacity = max(16, swapchain->surface_frame_capacity * 2);
        if (!(entry = realloc(swapchain->surface_frames, capacity * sizeof(*entry)))) return NULL;
        swapchain->surface_frames = entry;
        swapchain->surface_frame_capacity = capacity;
    }
    entry = &swapchain->surface_frames[swapchain->surface_frame_count++];
    memset(entry, 0, sizeof(*entry));
    entry->surface = surface;
    entry->texture = texture;
    ID3D11Texture2D_AddRef(texture);
    return entry;
}

/* A retained frame of a composition surface's last ended draw, called with the committing dcomp device's lock held,
 * so no draw on the surface begins or ends meanwhile. A surface unchanged since its last frame reuses it. Otherwise
 * a texture on this swapchain's device is copied on its command stream, behind the draw (no CPU wait); one on
 * another device (another component's) is read back through that device, as before. The frame returned is the
 * caller's reference. */
static HRESULT dcomp_surface_layer_frame(struct d3d11_swapchain *swapchain, IWineDCompSurface *surface,
        ID3D11Texture2D *texture, struct wined3d_dcomp_frame **out)
{
    struct dcomp_surface_frames *entry;
    struct wined3d_texture *wined3d_texture;
    struct wined3d_dcomp_frame *frame = NULL, *reuse;
    unsigned int next;
    LONG generation = 0;
    HRESULT hr;

    *out = NULL;
    IWineDCompSurface_get_generation(surface, &generation);
    if (!(entry = dcomp_surface_frames_get(swapchain, surface, texture))) return dcomp_surface_frame(texture, out);
    entry->used = TRUE;
    if (entry->frames[entry->current] && entry->generation == generation)
    {
        wined3d_dcomp_frame_addref(entry->frames[entry->current]);
        *out = entry->frames[entry->current];
        ++swapchain->surface_reuses;
        if (entry->frames[0] && entry->frames[1]) wined3d_dcomp_frame_pair(entry->frames[0], entry->frames[1]);
        return S_OK;
    }
    next = entry->frames[entry->current] ? !entry->current : entry->current;
    /* WineD3D refills it if no scene holds it any more, after collecting the scenes the command stream retired and,
     * if a queued scene still holds it, waiting for that scene to be taken: at most two frames per surface. */
    reuse = entry->frames[next];
    if ((wined3d_texture = dxgi_wined3d_texture_from_unknown((IUnknown *)texture)))
        frame = wined3d_dcomp_frame_create_from_texture(swapchain->wined3d_swapchain, wined3d_texture, reuse);
    if (!frame)
    {
        if (!entry->warned)
        {
            static LONG once;
            D3D11_TEXTURE2D_DESC desc;

            ID3D11Texture2D_GetDesc(texture, &desc);
            if (!InterlockedExchange(&once, 1))
                FIXME("Reading back composition surfaces of another device (surface %p, %ux%u, format %#x).\n",
                        surface, desc.Width, desc.Height, desc.Format);
            else
                WARN("Reading back composition surface %p (%ux%u, format %#x) of another device.\n",
                        surface, desc.Width, desc.Height, desc.Format);
            entry->warned = TRUE;
        }
        if (FAILED(hr = dcomp_surface_frame(texture, &frame))) return hr;
        ++swapchain->surface_map_readbacks;
    }
    if (frame != entry->frames[next])
    {
        if (entry->frames[next]) wined3d_dcomp_frame_release(entry->frames[next]);
        entry->frames[next] = frame;
        wined3d_dcomp_frame_addref(frame);
    }
    entry->current = next;
    entry->generation = generation;
    /* WINE_EXPERIMENTAL=dcomplayers: the surface's two frames are one compositor layer */
    if (entry->frames[0] && entry->frames[1]) wined3d_dcomp_frame_pair(entry->frames[0], entry->frames[1]);
    *out = frame;
    return S_OK;
}

/* The layers are translated, and every composition surface read back, once, here; activation publishes the snapshot
 * WineD3D saved. */
static HRESULT STDMETHODCALLTYPE dcomp_binding_prepare_scene(IWineDCompSwapChain *iface, const void *scene)
{
    struct d3d11_swapchain *swapchain = impl_from_IWineDCompSwapChain(iface);
    const struct wine_dcomp_target_scene *dcomp_scene = (const struct wine_dcomp_target_scene *)scene;
    struct wined3d_dcomp_target_scene wined3d_scene;
    unsigned int i;
    HRESULT hr = S_OK;

    if (dcomp_scene && dcomp_scene->layer_count > WINED3D_DCOMP_MAX_LAYERS) return E_INVALIDARG;

    AcquireSRWLockExclusive(&dcomp_binding_lock);
    if (!dcomp_scene || !dcomp_scene->target_hwnd)
    {
        hr = wined3d_swapchain_prepare_target_scene(swapchain->wined3d_swapchain, NULL);
        ReleaseSRWLockExclusive(&dcomp_binding_lock);
        return hr;
    }

    memset(&wined3d_scene, 0, sizeof(wined3d_scene));
    wined3d_scene.target_hwnd = dcomp_scene->target_hwnd;
    wined3d_scene.layer_count = dcomp_scene->layer_count;

    for (i = 0; i < dcomp_scene->layer_count; ++i)
    {
        const struct wine_dcomp_layer_desc *src_layer = &dcomp_scene->layers[i];
        struct wined3d_dcomp_layer *dst_layer = &wined3d_scene.layers[i];
        IWineDCompSwapChain *layer_binding = NULL;
        BOOL surface_layer = FALSE;

        if (src_layer->content)
        {
            IWineDCompSurface *surface;
            if (SUCCEEDED(IUnknown_QueryInterface(src_layer->content,
                    &IID_IWineDCompSwapChain, (void **)&layer_binding)))
            {
                struct d3d11_swapchain *layer_sc = impl_from_IWineDCompSwapChain(layer_binding);
                if (layer_sc->device != swapchain->device)
                {
                    IWineDCompSwapChain_Release(layer_binding);
                    hr = E_NOTIMPL;
                    break;
                }
                dst_layer->swapchain = layer_sc->wined3d_swapchain;
                IWineDCompSwapChain_Release(layer_binding);
            }
            else if (SUCCEEDED(IUnknown_QueryInterface(src_layer->content,
                    &IID_IWineDCompSurface, (void **)&surface)))
            {
                ID3D11Texture2D *texture;
                BOOL content_valid = FALSE;
                IWineDCompSurface_get_content_valid(surface, &content_valid);
                /* A surface without a finished draw composes as fully transparent (no content). */
                surface_layer = !content_valid;
                if (content_valid && SUCCEEDED(IWineDCompSurface_get_physical_texture(surface, &texture)))
                {
                    if (FAILED(hr = dcomp_surface_layer_frame(swapchain, surface, texture, &dst_layer->frame)))
                    {
                        ID3D11Texture2D_Release(texture);
                        IWineDCompSurface_Release(surface);
                        break;
                    }
                    ID3D11Texture2D_Release(texture);
                }
                IWineDCompSurface_Release(surface);
            }
            if (!surface_layer && !dst_layer->swapchain && !dst_layer->frame)
            {
                hr = E_NOTIMPL;
                break;
            }
        }

        dst_layer->subtree_end = src_layer->subtree_end;
        dst_layer->opacity_mode = src_layer->opacity_mode;
        dst_layer->interpolation_mode = src_layer->interpolation_mode;
        dst_layer->soft_border = src_layer->soft_border;
        dst_layer->m11 = src_layer->m11;
        dst_layer->m12 = src_layer->m12;
        dst_layer->m21 = src_layer->m21;
        dst_layer->m22 = src_layer->m22;
        dst_layer->m31 = src_layer->m31;
        dst_layer->m32 = src_layer->m32;
        dst_layer->width = src_layer->width;
        dst_layer->height = src_layer->height;
        dst_layer->has_clip = src_layer->has_clip;
        dst_layer->clip_rect = (struct wined3d_dcomp_clip_rect){src_layer->clip_rect.left,
                src_layer->clip_rect.top, src_layer->clip_rect.right, src_layer->clip_rect.bottom};
        dst_layer->radius_tl_x = src_layer->radius_tl_x;
        dst_layer->radius_tl_y = src_layer->radius_tl_y;
        dst_layer->radius_tr_x = src_layer->radius_tr_x;
        dst_layer->radius_tr_y = src_layer->radius_tr_y;
        dst_layer->radius_bl_x = src_layer->radius_bl_x;
        dst_layer->radius_bl_y = src_layer->radius_bl_y;
        dst_layer->radius_br_x = src_layer->radius_br_x;
        dst_layer->radius_br_y = src_layer->radius_br_y;
        dst_layer->opacity = src_layer->opacity;
        dst_layer->ignore_alpha = src_layer->ignore_alpha;
    }

    if (SUCCEEDED(hr))
        hr = wined3d_swapchain_prepare_target_scene(swapchain->wined3d_swapchain, &wined3d_scene);
    /* only the surfaces of the scene just prepared keep their frames (at most two each) */
    if (SUCCEEDED(hr)) dcomp_surface_frames_trim(swapchain, TRUE);
    /* WineD3D took its own references on the surface frames. */
    for (i = 0; i < dcomp_scene->layer_count; ++i)
        if (wined3d_scene.layers[i].frame) wined3d_dcomp_frame_release(wined3d_scene.layers[i].frame);

    ReleaseSRWLockExclusive(&dcomp_binding_lock);
    return hr;
}

static HRESULT STDMETHODCALLTYPE dcomp_binding_activate_scene(IWineDCompSwapChain *iface, HWND target)
{
    struct d3d11_swapchain *swapchain = impl_from_IWineDCompSwapChain(iface);
    RECT empty = {0};
    HRESULT hr;

    if (!target) return E_INVALIDARG;

    AcquireSRWLockExclusive(&dcomp_binding_lock);
    if (SUCCEEDED(hr = wined3d_swapchain_activate_target_scene(swapchain->wined3d_swapchain)))
    {
        if (swapchain->target_hwnd && swapchain->target_hwnd != target)
            dcomp_remove_repaint_sink(swapchain->target_hwnd, swapchain->sink_wnd);
        swapchain->target_hwnd = target;
        dcomp_set_repaint_sink(target, swapchain->sink_wnd);
        wined3d_swapchain_set_window(swapchain->wined3d_swapchain, target);
        /* Commit redraws the retained frames, never the unpresented back buffer. */
        hr = wined3d_swapchain_present(swapchain->wined3d_swapchain, &empty, &empty,
                target, 0, WINED3D_PRESENT_CLEAR | WINED3D_PRESENT_CLEAR_ONLY);
    }
    ReleaseSRWLockExclusive(&dcomp_binding_lock);
    return hr;
}

/* WineD3D restores the current application underlay while revoking the scene, without consuming another
 * transaction's prepared scene. Not when another swapchain has the target already (Commit activates the new content
 * before it revokes the old): the underlay would cover its picture, for good if the application draws no more
 * (Chromium changes swapchains when its window is resized: a static page stayed black). */
static HRESULT STDMETHODCALLTYPE dcomp_binding_revoke_scene(IWineDCompSwapChain *iface)
{
    struct d3d11_swapchain *swapchain = impl_from_IWineDCompSwapChain(iface);
    HWND sink = NULL;
    HRESULT hr;

    AcquireSRWLockExclusive(&dcomp_binding_lock);
    if (swapchain->target_hwnd)
    {
        dcomp_remove_repaint_sink(swapchain->target_hwnd, swapchain->sink_wnd);
        /* the newest swapchain bound to the target has its sink there */
        sink = GetPropW(swapchain->target_hwnd, WINE_DCOMP_REPAINT_SINK_PROP);
    }
    hr = wined3d_swapchain_revoke_target_scene(swapchain->wined3d_swapchain, !!sink);
    dcomp_swapchain_clear_target(swapchain);
    dcomp_surface_frames_trim(swapchain, FALSE);
    ReleaseSRWLockExclusive(&dcomp_binding_lock);
    return hr;
}

static const struct IWineDCompSwapChainVtbl dcomp_binding_vtbl =
{
    dcomp_binding_QueryInterface,
    dcomp_binding_AddRef,
    dcomp_binding_Release,
    dcomp_binding_prepare_scene,
    dcomp_binding_activate_scene,
    dcomp_binding_revoke_scene,
};

static void STDMETHODCALLTYPE dxgi_present_texture_destroyed(void *parent) {}
static const struct wined3d_parent_ops dxgi_present_texture_ops = {dxgi_present_texture_destroyed};

/* Called with present_lock and the builtin binding read lock held. Allocate
 * both history images before replacing either; failed Present does not advance
 * the active history. Full Presents are recorded too, so a subsequent Present1
 * can preserve pixels across the rotating producer buffers. */
static HRESULT d3d11_present_prepare(struct d3d11_swapchain *swapchain,
        const DXGI_PRESENT_PARAMETERS *parameters)
{
    struct wined3d_texture *back_buffer, *history = NULL, *next = NULL;
    struct wined3d_resource_desc desc, old_desc;
    struct wined3d_device_context *context;
    struct wined3d_swapchain_desc sc_desc;
    RECT bounds, scroll, destination, source;
    const RECT *dirty;
    POINT offset = {0, 0};
    UINT count = parameters ? parameters->DirtyRectsCount : 0, i;
    HRESULT hr = S_FALSE;

    if (parameters && ((count && !parameters->pDirtyRects)
            || (!parameters->pScrollRect != !parameters->pScrollOffset))) return DXGI_ERROR_INVALID_CALL;
    wined3d_mutex_lock();
    wined3d_swapchain_get_desc(swapchain->wined3d_swapchain, &sc_desc);
    if ((sc_desc.swap_effect != WINED3D_SWAP_EFFECT_SEQUENTIAL
            && sc_desc.swap_effect != WINED3D_SWAP_EFFECT_FLIP_SEQUENTIAL)
            || sc_desc.multisample_type != WINED3D_MULTISAMPLE_NONE)
    {
        if (count) hr = DXGI_ERROR_INVALID_CALL;
        goto done;
    }
    back_buffer = wined3d_swapchain_get_back_buffer(swapchain->wined3d_swapchain, 0);
    wined3d_resource_get_desc(wined3d_texture_get_resource(back_buffer), &desc);
    SetRect(&bounds, 0, 0, desc.width, desc.height);
    for (i = 0; i < count; ++i)
    {
        dirty = &parameters->pDirtyRects[i];
        if (IsRectEmpty(dirty) || dirty->left < 0 || dirty->top < 0
                || dirty->right > bounds.right || dirty->bottom > bounds.bottom)
        { hr = DXGI_ERROR_INVALID_CALL; goto done; }
    }
    if (parameters && parameters->pScrollRect)
    {
        if (sc_desc.swap_effect != WINED3D_SWAP_EFFECT_FLIP_SEQUENTIAL)
        { hr = DXGI_ERROR_INVALID_CALL; goto done; }
        scroll = *parameters->pScrollRect;
        offset = *parameters->pScrollOffset;
        if (IsRectEmpty(&scroll) || scroll.left < 0 || scroll.top < 0
                || scroll.right > bounds.right || scroll.bottom > bounds.bottom)
        { hr = DXGI_ERROR_INVALID_CALL; goto done; }
        /* pScrollRect bounds the destination. Its previous-frame source is
         * destination minus offset; clip to both images in 64-bit arithmetic. */
        destination.left = max(scroll.left, min((LONGLONG)bounds.right, (LONGLONG)offset.x));
        destination.right = min(scroll.right, max(0, (LONGLONG)bounds.right + offset.x));
        destination.top = max(scroll.top, min((LONGLONG)bounds.bottom, (LONGLONG)offset.y));
        destination.bottom = min(scroll.bottom, max(0, (LONGLONG)bounds.bottom + offset.y));
    }
    if (swapchain->present_history)
        wined3d_resource_get_desc(wined3d_texture_get_resource(swapchain->present_history), &old_desc);
    if (!swapchain->present_history || desc.width != old_desc.width || desc.height != old_desc.height
            || desc.format != old_desc.format)
    {
        desc.bind_flags = WINED3D_BIND_RENDER_TARGET | WINED3D_BIND_SHADER_RESOURCE;
        desc.access = WINED3D_RESOURCE_ACCESS_GPU;
        desc.usage = 0;
        if (FAILED(hr = wined3d_texture_create(swapchain->present_device, &desc, 1, 1, 0,
                NULL, NULL, &dxgi_present_texture_ops, &history))) goto done;
        if (FAILED(hr = wined3d_texture_create(swapchain->present_device, &desc, 1, 1, 0,
                NULL, NULL, &dxgi_present_texture_ops, &next))) goto done;
        d3d11_present_history_cleanup(swapchain);
        swapchain->present_history = history; history = NULL;
        swapchain->present_next = next; next = NULL;
    }
    context = wined3d_device_get_immediate_context(swapchain->present_device);
    if (count && swapchain->present_history_valid)
    {
        /* Compose into a separate image: previous frame, scroll, then dirty
         * pixels. Last-write priority naturally handles arbitrary overlapping
         * dirty lists in O(n), without quadratic complement slicing or a cap.
         * Blit packets copy rectangles; no caller pointer survives this call. */
        if (FAILED(hr = wined3d_device_context_blt(context, swapchain->present_next, 0, &bounds,
                swapchain->present_history, 0, &bounds, WINED3D_BLT_RAW, NULL, WINED3D_TEXF_POINT))) goto done;
        if (parameters->pScrollRect && !IsRectEmpty(&destination))
        {
            SetRect(&source, (LONGLONG)destination.left - offset.x, (LONGLONG)destination.top - offset.y,
                    (LONGLONG)destination.right - offset.x, (LONGLONG)destination.bottom - offset.y);
            if (FAILED(hr = wined3d_device_context_blt(context, swapchain->present_next, 0, &destination,
                    swapchain->present_history, 0, &source, WINED3D_BLT_RAW, NULL, WINED3D_TEXF_POINT))) goto done;
        }
        for (i = 0; i < count; ++i)
        {
            dirty = &parameters->pDirtyRects[i];
            if (FAILED(hr = wined3d_device_context_blt(context, swapchain->present_next, 0, dirty,
                    back_buffer, 0, dirty, WINED3D_BLT_RAW, NULL, WINED3D_TEXF_POINT))) goto done;
        }
        hr = wined3d_device_context_blt(context, back_buffer, 0, &bounds,
                swapchain->present_next, 0, &bounds, WINED3D_BLT_RAW, NULL, WINED3D_TEXF_POINT);
    }
    else
        hr = wined3d_device_context_blt(context, swapchain->present_next, 0, &bounds,
                back_buffer, 0, &bounds, WINED3D_BLT_RAW, NULL, WINED3D_TEXF_POINT);
done:
    if (history) wined3d_texture_decref(history);
    if (next) wined3d_texture_decref(next);
    wined3d_mutex_unlock();
    return hr;
}

static HRESULT d3d11_swapchain_present_locked(struct d3d11_swapchain *swapchain,
        unsigned int sync_interval, unsigned int flags, const DXGI_PRESENT_PARAMETERS *parameters)
{
    HWND target_hwnd;
    HWND hwnd;
    HRESULT hr;
    BOOL history_ready = FALSE;
    BOOL capture_only;

    if (sync_interval > 4)
    {
        WARN("Invalid sync interval %u.\n", sync_interval);
        return DXGI_ERROR_INVALID_CALL;
    }

    AcquireSRWLockShared(&dcomp_binding_lock);
    wined3d_mutex_lock();
    target_hwnd = swapchain->target_hwnd;
    wined3d_mutex_unlock();

    hwnd = target_hwnd ? target_hwnd : d3d11_swapchain_get_hwnd(swapchain);
    /* wined3d reports occlusion of the swapchain's own window (and keeps the
     * frame latency semaphore balanced); it does not see a composition target. */
    if (target_hwnd && IsIconic(target_hwnd))
    {
        ReleaseSRWLockShared(&dcomp_binding_lock);
        return DXGI_STATUS_OCCLUDED;
    }

    if (flags & ~(DXGI_PRESENT_TEST | DXGI_PRESENT_ALLOW_TEARING))
        FIXME("Unimplemented flags %#x.\n", flags);
    if (flags & DXGI_PRESENT_TEST)
    {
        if (hwnd && IsIconic(hwnd))
        {
            ReleaseSRWLockShared(&dcomp_binding_lock);
            return DXGI_STATUS_OCCLUDED;
        }
        WARN("Returning S_OK for DXGI_PRESENT_TEST.\n");
        ReleaseSRWLockShared(&dcomp_binding_lock);
        return S_OK;
    }

    /* A producer may Present before it is attached to a visual tree. Retain
     * that frame without drawing it; Commit must not require a second Present. */
    capture_only = swapchain->comp_wnd && !target_hwnd;

    hr = d3d11_present_prepare(swapchain, parameters);
    if (FAILED(hr))
    {
        ReleaseSRWLockShared(&dcomp_binding_lock);
        return hr;
    }
    history_ready = hr == S_OK;
    hr = wined3d_swapchain_present(swapchain->wined3d_swapchain, NULL, NULL,
            target_hwnd, sync_interval, capture_only ? WINED3D_PRESENT_CAPTURE_ONLY
                    : swapchain->comp_wnd ? WINED3D_PRESENT_CLEAR : 0);
    if (hr == WINED3DOK_PRESENT_OCCLUDED)
    {
        ReleaseSRWLockShared(&dcomp_binding_lock);
        return DXGI_STATUS_OCCLUDED;
    }
    if (SUCCEEDED(hr))
    {
        InterlockedIncrement(&swapchain->present_count);
        if (history_ready)
        {
            struct wined3d_texture *old = swapchain->present_history;
            swapchain->present_history = swapchain->present_next;
            swapchain->present_next = old;
            swapchain->present_history_valid = TRUE;
        }
    }
    ReleaseSRWLockShared(&dcomp_binding_lock);
    return hr;
}

static HRESULT d3d11_swapchain_present(struct d3d11_swapchain *swapchain,
        unsigned int sync_interval, unsigned int flags, const DXGI_PRESENT_PARAMETERS *parameters)
{
    HRESULT hr;
    AcquireSRWLockExclusive(&swapchain->present_lock);
    hr = d3d11_swapchain_present_locked(swapchain, sync_interval, flags, parameters);
    ReleaseSRWLockExclusive(&swapchain->present_lock);
    return hr;
}

static HRESULT STDMETHODCALLTYPE DECLSPEC_HOTPATCH d3d11_swapchain_Present(IDXGISwapChain4 *iface, UINT sync_interval, UINT flags)
{
    struct d3d11_swapchain *swapchain = d3d11_swapchain_from_IDXGISwapChain4(iface);

    TRACE("iface %p, sync_interval %u, flags %#x.\n", iface, sync_interval, flags);

    return d3d11_swapchain_present(swapchain, sync_interval, flags, NULL);
}

static HRESULT STDMETHODCALLTYPE d3d11_swapchain_GetBuffer(IDXGISwapChain4 *iface,
        UINT buffer_idx, REFIID riid, void **surface)
{
    struct d3d11_swapchain *swapchain = d3d11_swapchain_from_IDXGISwapChain4(iface);
    struct wined3d_texture *texture;
    IUnknown *parent;
    HRESULT hr;

    TRACE("iface %p, buffer_idx %u, riid %s, surface %p\n",
            iface, buffer_idx, debugstr_guid(riid), surface);

    wined3d_mutex_lock();

    if (!(texture = wined3d_swapchain_get_back_buffer(swapchain->wined3d_swapchain, buffer_idx)))
    {
        wined3d_mutex_unlock();
        return DXGI_ERROR_INVALID_CALL;
    }

    parent = wined3d_texture_get_parent(texture);
    hr = IUnknown_QueryInterface(parent, riid, surface);
    wined3d_mutex_unlock();

    return hr;
}

static HRESULT STDMETHODCALLTYPE DECLSPEC_HOTPATCH d3d11_swapchain_SetFullscreenState(IDXGISwapChain4 *iface,
        BOOL fullscreen, IDXGIOutput *target)
{
    struct d3d11_swapchain *swapchain = d3d11_swapchain_from_IDXGISwapChain4(iface);
    struct wined3d_swapchain_desc swapchain_desc;
    struct wined3d_swapchain_state *state;
    struct dxgi_output *dxgi_output;
    LONG in_set_fullscreen_state;
    BOOL old_fs;
    HRESULT hr;

    TRACE("iface %p, fullscreen %#x, target %p.\n", iface, fullscreen, target);

    if (!fullscreen && target)
    {
        WARN("Invalid call.\n");
        return DXGI_ERROR_INVALID_CALL;
    }

    if (fullscreen)
    {
        DXGI_SWAP_CHAIN_FULLSCREEN_DESC test_fullscreen_desc = swapchain->fullscreen_desc;

        test_fullscreen_desc.Windowed = FALSE;
        if (!dxgi_validate_swapchain_fullscreen_desc(&test_fullscreen_desc))
            return DXGI_ERROR_INVALID_CALL;
    }

    if (target)
    {
        IDXGIOutput_AddRef(target);
    }
    else if (FAILED(hr = IDXGISwapChain4_GetContainingOutput(iface, &target)))
    {
        WARN("Failed to get target output for swapchain, hr %#lx.\n", hr);
        return hr;
    }
    dxgi_output = unsafe_impl_from_IDXGIOutput(target);

    /* DXGI catches nested SetFullscreenState invocations, earlier versions of d3d
     * do not. Final Fantasy XIV depends on this behavior. It tries to call SFS on
     * WM_WINDOWPOSCHANGED messages. */
    in_set_fullscreen_state = InterlockedExchange(&swapchain->in_set_fullscreen_state, 1);
    if (in_set_fullscreen_state)
    {
        WARN("Nested invocation of SetFullscreenState.\n");
        IDXGIOutput_Release(target);
        IDXGISwapChain4_GetFullscreenState(iface, &old_fs, NULL);
        return old_fs == fullscreen ? S_OK : DXGI_STATUS_MODE_CHANGE_IN_PROGRESS;
    }

    wined3d_mutex_lock();
    state = wined3d_swapchain_get_state(swapchain->wined3d_swapchain);
    wined3d_swapchain_get_desc(swapchain->wined3d_swapchain, &swapchain_desc);
    swapchain_desc.output = dxgi_output->wined3d_output;
    swapchain_desc.windowed = !fullscreen;
    hr = wined3d_swapchain_state_set_fullscreen(state, &swapchain_desc, NULL);
    if (FAILED(hr))
    {
        IDXGIOutput_Release(target);
        hr = DXGI_ERROR_NOT_CURRENTLY_AVAILABLE;
        goto done;
    }

    if (!fullscreen)
    {
        IDXGIOutput_Release(target);
        target = NULL;
    }

    if (swapchain->target)
        IDXGIOutput_Release(swapchain->target);
    swapchain->target = target;

done:
    wined3d_mutex_unlock();
    InterlockedExchange(&swapchain->in_set_fullscreen_state, 0);
    return hr;
}

static HRESULT STDMETHODCALLTYPE d3d11_swapchain_GetFullscreenState(IDXGISwapChain4 *iface,
        BOOL *fullscreen, IDXGIOutput **target)
{
    struct d3d11_swapchain *swapchain = d3d11_swapchain_from_IDXGISwapChain4(iface);
    struct wined3d_swapchain_state *state;
    BOOL windowed;
    HRESULT hr;

    TRACE("iface %p, fullscreen %p, target %p.\n", iface, fullscreen, target);

    if (fullscreen || target)
    {
        wined3d_mutex_lock();
        state = wined3d_swapchain_get_state(swapchain->wined3d_swapchain);
        windowed = wined3d_swapchain_state_is_windowed(state);
        wined3d_mutex_unlock();
    }

    if (fullscreen)
        *fullscreen = !windowed;

    if (target)
    {
        if (!windowed)
        {
            if (!swapchain->target && FAILED(hr = IDXGISwapChain4_GetContainingOutput(iface, &swapchain->target)))
                return hr;

            *target = swapchain->target;
            IDXGIOutput_AddRef(*target);
        }
        else
        {
            *target = NULL;
        }
    }

    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d3d11_swapchain_GetDesc(IDXGISwapChain4 *iface, DXGI_SWAP_CHAIN_DESC *desc)
{
    struct d3d11_swapchain *swapchain = d3d11_swapchain_from_IDXGISwapChain4(iface);
    struct wined3d_swapchain_desc wined3d_desc;

    TRACE("iface %p, desc %p.\n", iface, desc);

    if (!desc)
    {
        WARN("Invalid pointer.\n");
        return E_INVALIDARG;
    }

    wined3d_mutex_lock();
    wined3d_swapchain_get_desc(swapchain->wined3d_swapchain, &wined3d_desc);
    wined3d_mutex_unlock();

    FIXME("Ignoring ScanlineOrdering and Scaling.\n");

    desc->BufferDesc.Width = wined3d_desc.backbuffer_width;
    desc->BufferDesc.Height = wined3d_desc.backbuffer_height;
    desc->BufferDesc.RefreshRate.Numerator = wined3d_desc.refresh_rate;
    desc->BufferDesc.RefreshRate.Denominator = 1;
    desc->BufferDesc.Format = dxgi_format_from_wined3dformat(wined3d_desc.backbuffer_format);
    desc->BufferDesc.ScanlineOrdering = DXGI_MODE_SCANLINE_ORDER_UNSPECIFIED;
    desc->BufferDesc.Scaling = DXGI_MODE_SCALING_UNSPECIFIED;
    dxgi_sample_desc_from_wined3d(&desc->SampleDesc,
            wined3d_desc.multisample_type, wined3d_desc.multisample_quality);
    desc->BufferUsage = dxgi_usage_from_wined3d_bind_flags(wined3d_desc.backbuffer_bind_flags);
    desc->BufferCount = wined3d_desc.backbuffer_count;
    desc->OutputWindow = wined3d_desc.device_window;
    desc->Windowed = wined3d_desc.windowed;
    desc->SwapEffect = dxgi_swap_effect_from_wined3d(wined3d_desc.swap_effect);
    desc->Flags = dxgi_swapchain_flags_from_wined3d(wined3d_desc.flags);

    return S_OK;
}

static HRESULT d3d11_swapchain_create_d3d11_textures(struct d3d11_swapchain *swapchain,
        IWineDXGIDevice *device, struct wined3d_swapchain_desc *desc);

static HRESULT d3d11_swapchain_resize_buffers_locked(IDXGISwapChain4 *iface,
        UINT buffer_count, UINT width, UINT height, DXGI_FORMAT format, UINT flags)
{
    static const UINT supported_flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH
            | DXGI_SWAP_CHAIN_FLAG_GDI_COMPATIBLE
            | DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
    struct d3d11_swapchain *swapchain = d3d11_swapchain_from_IDXGISwapChain4(iface);
    struct wined3d_swapchain_desc wined3d_desc;
    struct wined3d_texture *texture;
    IUnknown *parent;
    unsigned int i;
    HRESULT hr;

    TRACE("iface %p, buffer_count %u, width %u, height %u, format %s, flags %#x.\n",
            iface, buffer_count, width, height, debug_dxgi_format(format), flags);

    if (flags & ~supported_flags)
        FIXME("Ignoring flags %#x.\n", flags & ~supported_flags);

    wined3d_mutex_lock();
    wined3d_swapchain_get_desc(swapchain->wined3d_swapchain, &wined3d_desc);
    if (!(wined3d_desc.flags & WINED3D_SWAPCHAIN_FRAME_LATENCY_WAITABLE_OBJECT)
            != !(flags & DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT))
    {
        wined3d_mutex_unlock();
        return E_INVALIDARG;
    }
    for (i = 0; i < wined3d_desc.backbuffer_count; ++i)
    {
        texture = wined3d_swapchain_get_back_buffer(swapchain->wined3d_swapchain, i);
        parent = wined3d_texture_get_parent(texture);
        IUnknown_AddRef(parent);
        if (IUnknown_Release(parent))
        {
            wined3d_mutex_unlock();
            return DXGI_ERROR_INVALID_CALL;
        }
    }
    if (format != DXGI_FORMAT_UNKNOWN)
        wined3d_desc.backbuffer_format = wined3dformat_from_dxgi_format(format);
    wined3d_desc.flags = wined3d_swapchain_flags_from_dxgi(flags);
    hr = wined3d_swapchain_resize_buffers(swapchain->wined3d_swapchain, buffer_count, width, height,
            wined3d_desc.backbuffer_format, wined3d_desc.multisample_type,
            wined3d_desc.multisample_quality, wined3d_desc.flags);
    /* wined3d_swapchain_resize_buffers() may recreate swapchain textures.
     * We do not need to remove the reference to the wined3d swapchain from the
     * old d3d11 textures: we just validated above that they have 0 references,
     * and therefore they are not actually holding a reference to the wined3d
     * swapchain, and will not do anything with it when they are destroyed. */
    d3d11_swapchain_create_d3d11_textures(swapchain, swapchain->device, &wined3d_desc);
    if (SUCCEEDED(hr)) d3d11_present_history_cleanup(swapchain);
    wined3d_mutex_unlock();

    return hr;
}

static HRESULT STDMETHODCALLTYPE d3d11_swapchain_ResizeBuffers(IDXGISwapChain4 *iface,
        UINT buffer_count, UINT width, UINT height, DXGI_FORMAT format, UINT flags)
{
    struct d3d11_swapchain *swapchain = d3d11_swapchain_from_IDXGISwapChain4(iface);
    HRESULT hr;
    AcquireSRWLockExclusive(&swapchain->present_lock);
    hr = d3d11_swapchain_resize_buffers_locked(iface, buffer_count, width, height, format, flags);
    ReleaseSRWLockExclusive(&swapchain->present_lock);
    return hr;
}

static HRESULT STDMETHODCALLTYPE d3d11_swapchain_ResizeTarget(IDXGISwapChain4 *iface,
        const DXGI_MODE_DESC *target_mode_desc)
{
    struct d3d11_swapchain *swapchain = d3d11_swapchain_from_IDXGISwapChain4(iface);
    struct wined3d_swapchain_state *state;

    TRACE("iface %p, target_mode_desc %p.\n", iface, target_mode_desc);

    state = wined3d_swapchain_get_state(swapchain->wined3d_swapchain);

    return dxgi_swapchain_resize_target(state, target_mode_desc);
}

static HRESULT STDMETHODCALLTYPE d3d11_swapchain_GetContainingOutput(IDXGISwapChain4 *iface, IDXGIOutput **output)
{
    struct d3d11_swapchain *swapchain = d3d11_swapchain_from_IDXGISwapChain4(iface);
    HWND window;

    TRACE("iface %p, output %p.\n", iface, output);

    if (swapchain->target)
    {
        IDXGIOutput_AddRef(*output = swapchain->target);
        return S_OK;
    }

    window = d3d11_swapchain_get_hwnd(swapchain);
    return dxgi_get_output_from_window(swapchain->factory, window, output);
}

static int dxgi_get_display_frequency(void)
{
    DEVMODEW mode;

    memset(&mode, 0, sizeof(mode));
    mode.dmSize = sizeof(mode);
    if (EnumDisplaySettingsExW(NULL, ENUM_CURRENT_SETTINGS, &mode, 0)
            && (mode.dmFields & DM_DISPLAYFREQUENCY) && mode.dmDisplayFrequency)
        return mode.dmDisplayFrequency;

    WARN("Failed to query display frequency, using 60 Hz.\n");
    return 60;
}

static HRESULT STDMETHODCALLTYPE d3d11_swapchain_GetFrameStatistics(IDXGISwapChain4 *iface,
        DXGI_FRAME_STATISTICS *stats)
{
    struct d3d11_swapchain *swapchain = d3d11_swapchain_from_IDXGISwapChain4(iface);
    struct wined3d_swapchain_desc desc;
    LARGE_INTEGER frequency, qpc;
    ULONGLONG period, refresh_count;
    int display_frequency;

    TRACE("iface %p, stats %p.\n", iface, stats);

    if (!stats)
        return E_INVALIDARG;

    memset(stats, 0, sizeof(*stats));
    stats->PresentCount = swapchain->present_count;
    if (!stats->PresentCount)
        return DXGI_ERROR_FRAME_STATISTICS_DISJOINT;

    wined3d_mutex_lock();
    wined3d_swapchain_get_desc(swapchain->wined3d_swapchain, &desc);
    wined3d_mutex_unlock();
    if (desc.windowed && desc.swap_effect != WINED3D_SWAP_EFFECT_FLIP_DISCARD
            && desc.swap_effect != WINED3D_SWAP_EFFECT_FLIP_SEQUENTIAL)
        return DXGI_ERROR_FRAME_STATISTICS_DISJOINT;

    QueryPerformanceFrequency(&frequency);
    display_frequency = dxgi_get_display_frequency();
    period = frequency.QuadPart / display_frequency;
    if (!period)
        return DXGI_ERROR_FRAME_STATISTICS_DISJOINT;

    QueryPerformanceCounter(&qpc);
    refresh_count = qpc.QuadPart / period;
    stats->SyncRefreshCount = refresh_count;
    stats->PresentRefreshCount = refresh_count;
    stats->SyncQPCTime.QuadPart = refresh_count * period;
    /* Based on Wine-Staging patch dxgi_getFrameStatistics: report no GPU timestamp. */
    stats->SyncGPUTime.QuadPart = 0;

    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d3d11_swapchain_GetLastPresentCount(IDXGISwapChain4 *iface,
        UINT *last_present_count)
{
    struct d3d11_swapchain *swapchain = d3d11_swapchain_from_IDXGISwapChain4(iface);

    TRACE("iface %p, last_present_count %p.\n", iface, last_present_count);

    *last_present_count =  swapchain->present_count;

    return S_OK;
}

/* IDXGISwapChain1 methods */

static HRESULT STDMETHODCALLTYPE d3d11_swapchain_GetDesc1(IDXGISwapChain4 *iface, DXGI_SWAP_CHAIN_DESC1 *desc)
{
    struct d3d11_swapchain *swapchain = d3d11_swapchain_from_IDXGISwapChain4(iface);
    struct wined3d_swapchain_desc wined3d_desc;

    TRACE("iface %p, desc %p.\n", iface, desc);

    if (!desc)
    {
        WARN("Invalid pointer.\n");
        return E_INVALIDARG;
    }

    wined3d_mutex_lock();
    wined3d_swapchain_get_desc(swapchain->wined3d_swapchain, &wined3d_desc);
    wined3d_mutex_unlock();

    FIXME("Ignoring Stereo and Scaling.\n");

    desc->Width = wined3d_desc.backbuffer_width;
    desc->Height = wined3d_desc.backbuffer_height;
    desc->Format = dxgi_format_from_wined3dformat(wined3d_desc.backbuffer_format);
    desc->Stereo = FALSE;
    dxgi_sample_desc_from_wined3d(&desc->SampleDesc,
            wined3d_desc.multisample_type, wined3d_desc.multisample_quality);
    desc->BufferUsage = dxgi_usage_from_wined3d_bind_flags(wined3d_desc.backbuffer_bind_flags);
    desc->BufferCount = wined3d_desc.backbuffer_count;
    desc->Scaling = DXGI_SCALING_STRETCH;
    desc->SwapEffect = dxgi_swap_effect_from_wined3d(wined3d_desc.swap_effect);
    desc->AlphaMode = swapchain->comp_wnd ? swapchain->composition_alpha_mode : DXGI_ALPHA_MODE_IGNORE;
    desc->Flags = dxgi_swapchain_flags_from_wined3d(wined3d_desc.flags);

    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d3d11_swapchain_GetFullscreenDesc(IDXGISwapChain4 *iface,
        DXGI_SWAP_CHAIN_FULLSCREEN_DESC *desc)
{
    struct d3d11_swapchain *swapchain = d3d11_swapchain_from_IDXGISwapChain4(iface);
    struct wined3d_swapchain_state *state;
    BOOL windowed;

    TRACE("iface %p, desc %p.\n", iface, desc);

    if (!desc)
    {
        WARN("Invalid pointer.\n");
        return E_INVALIDARG;
    }

    wined3d_mutex_lock();
    state = wined3d_swapchain_get_state(swapchain->wined3d_swapchain);
    windowed = wined3d_swapchain_state_is_windowed(state);
    wined3d_mutex_unlock();

    *desc = swapchain->fullscreen_desc;
    desc->Windowed = windowed;

    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d3d11_swapchain_GetHwnd(IDXGISwapChain4 *iface, HWND *hwnd)
{
    struct d3d11_swapchain *swapchain = d3d11_swapchain_from_IDXGISwapChain4(iface);

    TRACE("iface %p, hwnd %p.\n", iface, hwnd);

    if (!hwnd)
    {
        WARN("Invalid pointer.\n");
        return DXGI_ERROR_INVALID_CALL;
    }

    *hwnd = d3d11_swapchain_get_hwnd(swapchain);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d3d11_swapchain_GetCoreWindow(IDXGISwapChain4 *iface,
        REFIID iid, void **core_window)
{
    FIXME("iface %p, iid %s, core_window %p stub!\n", iface, debugstr_guid(iid), core_window);

    if (core_window)
        *core_window = NULL;

    return DXGI_ERROR_INVALID_CALL;
}

static HRESULT STDMETHODCALLTYPE d3d11_swapchain_Present1(IDXGISwapChain4 *iface,
        UINT sync_interval, UINT flags, const DXGI_PRESENT_PARAMETERS *present_parameters)
{
    struct d3d11_swapchain *swapchain = d3d11_swapchain_from_IDXGISwapChain4(iface);

    TRACE("iface %p, sync_interval %u, flags %#x, present_parameters %p.\n",
            iface, sync_interval, flags, present_parameters);

    return d3d11_swapchain_present(swapchain, sync_interval, flags, present_parameters);
}

static BOOL STDMETHODCALLTYPE d3d11_swapchain_IsTemporaryMonoSupported(IDXGISwapChain4 *iface)
{
    FIXME("iface %p stub!\n", iface);

    return FALSE;
}

static HRESULT STDMETHODCALLTYPE d3d11_swapchain_GetRestrictToOutput(IDXGISwapChain4 *iface, IDXGIOutput **output)
{
    FIXME("iface %p, output %p stub!\n", iface, output);

    if (!output)
    {
        WARN("Invalid pointer.\n");
        return E_INVALIDARG;
    }

    *output = NULL;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d3d11_swapchain_SetBackgroundColor(IDXGISwapChain4 *iface, const DXGI_RGBA *color)
{
    FIXME("iface %p, color %p stub!\n", iface, color);

    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d3d11_swapchain_GetBackgroundColor(IDXGISwapChain4 *iface, DXGI_RGBA *color)
{
    FIXME("iface %p, color %p stub!\n", iface, color);

    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d3d11_swapchain_SetRotation(IDXGISwapChain4 *iface, DXGI_MODE_ROTATION rotation)
{
    FIXME("iface %p, rotation %#x stub!\n", iface, rotation);

    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d3d11_swapchain_GetRotation(IDXGISwapChain4 *iface, DXGI_MODE_ROTATION *rotation)
{
    FIXME("iface %p, rotation %p stub!\n", iface, rotation);

    return E_NOTIMPL;
}

/* IDXGISwapChain2 methods */

static HRESULT STDMETHODCALLTYPE d3d11_swapchain_SetSourceSize(IDXGISwapChain4 *iface, UINT width, UINT height)
{
    FIXME("iface %p, width %u, height %u stub!\n", iface, width, height);

    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d3d11_swapchain_GetSourceSize(IDXGISwapChain4 *iface, UINT *width, UINT *height)
{
    FIXME("iface %p, width %p, height %p stub!\n", iface, width, height);

    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d3d11_swapchain_SetMaximumFrameLatency(IDXGISwapChain4 *iface, UINT max_latency)
{
    struct d3d11_swapchain *swapchain = d3d11_swapchain_from_IDXGISwapChain4(iface);
    HRESULT hr;

    TRACE("iface %p, max_latency %u.\n", iface, max_latency);

    wined3d_mutex_lock();
    hr = wined3d_swapchain_set_max_frame_latency(swapchain->wined3d_swapchain, max_latency);
    wined3d_mutex_unlock();

    if (hr == WINED3DERR_INVALIDCALL)
        hr = DXGI_ERROR_INVALID_CALL;

    return hr;
}

static HRESULT STDMETHODCALLTYPE d3d11_swapchain_GetMaximumFrameLatency(IDXGISwapChain4 *iface, UINT *max_latency)
{
    struct d3d11_swapchain *swapchain = d3d11_swapchain_from_IDXGISwapChain4(iface);
    HRESULT hr;

    TRACE("iface %p, max_latency %p.\n", iface, max_latency);

    if (!max_latency)
        return DXGI_ERROR_INVALID_CALL;

    wined3d_mutex_lock();
    hr = wined3d_swapchain_get_max_frame_latency(swapchain->wined3d_swapchain, max_latency);
    wined3d_mutex_unlock();

    if (hr == WINED3DERR_INVALIDCALL)
        hr = DXGI_ERROR_INVALID_CALL;

    return hr;
}

static HANDLE STDMETHODCALLTYPE d3d11_swapchain_GetFrameLatencyWaitableObject(IDXGISwapChain4 *iface)
{
    struct d3d11_swapchain *swapchain = d3d11_swapchain_from_IDXGISwapChain4(iface);

    TRACE("iface %p.\n", iface);

    return wined3d_swapchain_get_frame_latency_waitable_object(swapchain->wined3d_swapchain);
}

static HRESULT STDMETHODCALLTYPE d3d11_swapchain_SetMatrixTransform(IDXGISwapChain4 *iface,
        const DXGI_MATRIX_3X2_F *matrix)
{
    struct d3d11_swapchain *swapchain = d3d11_swapchain_from_IDXGISwapChain4(iface);

    TRACE("iface %p, matrix %p.\n", iface, matrix);

    /* only a composition swapchain has one, and it scales and translates only */
    if (!matrix || !swapchain->comp_wnd || matrix->_12 != 0.0f || matrix->_21 != 0.0f)
        return DXGI_ERROR_INVALID_CALL;

    /* The owner of the content reads it with GetMatrixTransform; DirectComposition visuals do not apply it yet. */
    if (matrix->_11 != 1.0f || matrix->_22 != 1.0f || matrix->_31 != 0.0f || matrix->_32 != 0.0f)
        FIXME("Scale %.8e,%.8e, offset %.8e,%.8e not applied to DirectComposition visuals.\n",
                matrix->_11, matrix->_22, matrix->_31, matrix->_32);

    wined3d_mutex_lock();
    swapchain->composition_matrix = *matrix;
    wined3d_mutex_unlock();
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d3d11_swapchain_GetMatrixTransform(IDXGISwapChain4 *iface,
        DXGI_MATRIX_3X2_F *matrix)
{
    struct d3d11_swapchain *swapchain = d3d11_swapchain_from_IDXGISwapChain4(iface);

    TRACE("iface %p, matrix %p.\n", iface, matrix);

    if (!matrix || !swapchain->comp_wnd)
        return DXGI_ERROR_INVALID_CALL;

    wined3d_mutex_lock();
    *matrix = swapchain->composition_matrix;
    wined3d_mutex_unlock();
    return S_OK;
}

/* IDXGISwapChain3 methods */

static UINT STDMETHODCALLTYPE d3d11_swapchain_GetCurrentBackBufferIndex(IDXGISwapChain4 *iface)
{
    TRACE("iface %p.\n", iface);

    return 0;
}

static HRESULT STDMETHODCALLTYPE d3d11_swapchain_CheckColorSpaceSupport(IDXGISwapChain4 *iface,
        DXGI_COLOR_SPACE_TYPE colour_space, UINT *colour_space_support)
{
    FIXME("iface %p, colour_space %#x, colour_space_support %p stub!\n",
            iface, colour_space, colour_space_support);

    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d3d11_swapchain_SetColorSpace1(IDXGISwapChain4 *iface,
        DXGI_COLOR_SPACE_TYPE colour_space)
{
    FIXME("iface %p, colour_space %#x stub!\n", iface, colour_space);

    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d3d11_swapchain_ResizeBuffers1(IDXGISwapChain4 *iface,
        UINT buffer_count, UINT width, UINT height, DXGI_FORMAT format, UINT flags,
        const UINT *node_mask, IUnknown * const *present_queue)
{
    TRACE("iface %p, buffer_count %u, width %u, height %u, format %s, flags %#x, "
            "node_mask %p, present_queue %p.\n",
            iface, buffer_count, width, height, debug_dxgi_format(format), flags, node_mask, present_queue);

    if (node_mask)
        FIXME("node_mask ignored.\n");
    if (present_queue)
        FIXME("present_queue ignored.\n");

    return d3d11_swapchain_ResizeBuffers(iface, buffer_count, width, height, format, flags);
}

/* IDXGISwapChain4 methods */

static HRESULT STDMETHODCALLTYPE d3d11_swapchain_SetHDRMetaData(IDXGISwapChain4 *iface,
        DXGI_HDR_METADATA_TYPE type, UINT size, void *metadata)
{
    FIXME("iface %p, type %#x, size %#x, metadata %p stub!\n", iface, type, size, metadata);

    return E_NOTIMPL;
}

static const struct IDXGISwapChain4Vtbl d3d11_swapchain_vtbl =
{
    /* IUnknown methods */
    d3d11_swapchain_QueryInterface,
    d3d11_swapchain_AddRef,
    d3d11_swapchain_Release,
    /* IDXGIObject methods */
    d3d11_swapchain_SetPrivateData,
    d3d11_swapchain_SetPrivateDataInterface,
    d3d11_swapchain_GetPrivateData,
    d3d11_swapchain_GetParent,
    /* IDXGIDeviceSubObject methods */
    d3d11_swapchain_GetDevice,
    /* IDXGISwapChain methods */
    d3d11_swapchain_Present,
    d3d11_swapchain_GetBuffer,
    d3d11_swapchain_SetFullscreenState,
    d3d11_swapchain_GetFullscreenState,
    d3d11_swapchain_GetDesc,
    d3d11_swapchain_ResizeBuffers,
    d3d11_swapchain_ResizeTarget,
    d3d11_swapchain_GetContainingOutput,
    d3d11_swapchain_GetFrameStatistics,
    d3d11_swapchain_GetLastPresentCount,
    /* IDXGISwapChain1 methods */
    d3d11_swapchain_GetDesc1,
    d3d11_swapchain_GetFullscreenDesc,
    d3d11_swapchain_GetHwnd,
    d3d11_swapchain_GetCoreWindow,
    d3d11_swapchain_Present1,
    d3d11_swapchain_IsTemporaryMonoSupported,
    d3d11_swapchain_GetRestrictToOutput,
    d3d11_swapchain_SetBackgroundColor,
    d3d11_swapchain_GetBackgroundColor,
    d3d11_swapchain_SetRotation,
    d3d11_swapchain_GetRotation,
    /* IDXGISwapChain2 methods */
    d3d11_swapchain_SetSourceSize,
    d3d11_swapchain_GetSourceSize,
    d3d11_swapchain_SetMaximumFrameLatency,
    d3d11_swapchain_GetMaximumFrameLatency,
    d3d11_swapchain_GetFrameLatencyWaitableObject,
    d3d11_swapchain_SetMatrixTransform,
    d3d11_swapchain_GetMatrixTransform,
    /* IDXGISwapChain3 methods */
    d3d11_swapchain_GetCurrentBackBufferIndex,
    d3d11_swapchain_CheckColorSpaceSupport,
    d3d11_swapchain_SetColorSpace1,
    d3d11_swapchain_ResizeBuffers1,
    /* IDXGISwapChain4 methods */
    d3d11_swapchain_SetHDRMetaData,
};

struct d3d11_swapchain *d3d11_swapchain_from_composition_candidate(IDXGISwapChain1 *iface)
{
    if ((const void *)iface->lpVtbl != &d3d11_swapchain_vtbl) return NULL;
    return d3d11_swapchain_from_IDXGISwapChain4((IDXGISwapChain4 *)iface);
}

static void STDMETHODCALLTYPE d3d11_swapchain_wined3d_object_released(void *parent)
{
    struct d3d11_swapchain *swapchain = parent;

    wined3d_private_store_cleanup(&swapchain->private_store);
    free(parent);
}

static const struct wined3d_parent_ops d3d11_swapchain_wined3d_parent_ops =
{
    d3d11_swapchain_wined3d_object_released,
};

static inline struct d3d11_swapchain *d3d11_swapchain_from_wined3d_swapchain_state_parent(struct wined3d_swapchain_state_parent *parent)
{
    return CONTAINING_RECORD(parent, struct d3d11_swapchain, state_parent);
}

static void CDECL d3d11_swapchain_windowed_state_changed(struct wined3d_swapchain_state_parent *parent,
        BOOL windowed)
{
    struct d3d11_swapchain *swapchain = d3d11_swapchain_from_wined3d_swapchain_state_parent(parent);

    TRACE("parent %p, windowed %d.\n", parent, windowed);

    if (windowed && swapchain->target)
    {
        IDXGIOutput_Release(swapchain->target);
        swapchain->target = NULL;
    }
}

static const struct wined3d_swapchain_state_parent_ops d3d11_swapchain_state_parent_ops =
{
    d3d11_swapchain_windowed_state_changed,
};

static HRESULT d3d11_swapchain_create_d3d11_textures(struct d3d11_swapchain *swapchain,
        IWineDXGIDevice *device, struct wined3d_swapchain_desc *desc)
{
    IWineDXGIDeviceParent *dxgi_device_parent;
    unsigned int texture_flags = 0;
    unsigned int i;
    HRESULT hr;

    if (FAILED(hr = IWineDXGIDevice_QueryInterface(device,
            &IID_IWineDXGIDeviceParent, (void **)&dxgi_device_parent)))
    {
        ERR("Device should implement IWineDXGIDeviceParent.\n");
        return E_FAIL;
    }

    if (desc->flags & WINED3D_SWAPCHAIN_GDI_COMPATIBLE)
        texture_flags |= WINED3D_TEXTURE_CREATE_GET_DC;

    for (i = 0; i < desc->backbuffer_count; ++i)
    {
        IDXGISurface *surface;

        if (FAILED(hr = IWineDXGIDeviceParent_register_swapchain_texture(dxgi_device_parent,
                wined3d_swapchain_get_back_buffer(swapchain->wined3d_swapchain, i), texture_flags, &surface)))
        {
            ERR("Failed to create parent swapchain texture, hr %#lx.\n", hr);
            break;
        }
        IDXGISurface_Release(surface);
    }

    IWineDXGIDeviceParent_Release(dxgi_device_parent);
    return hr;
}

HRESULT d3d11_swapchain_init(struct d3d11_swapchain *swapchain, struct dxgi_device *device,
        struct wined3d_swapchain_desc *desc, const DXGI_SWAP_CHAIN_FULLSCREEN_DESC *fullscreen_desc)
{
    struct wined3d_swapchain_state *state;
    BOOL fullscreen;
    HRESULT hr;

    if (desc->backbuffer_format == WINED3DFMT_UNKNOWN)
        return E_INVALIDARG;

    if (FAILED(hr = IWineDXGIAdapter_GetParent(device->adapter,
            &IID_IWineDXGIFactory, (void **)&swapchain->factory)))
    {
        WARN("Failed to get adapter parent, hr %#lx.\n", hr);
        return hr;
    }
    IWineDXGIDevice_AddRef(swapchain->device = &device->IWineDXGIDevice_iface);
    swapchain->present_device = device->wined3d_device;
    InitializeSRWLock(&swapchain->present_lock);
    swapchain->composition_matrix._11 = swapchain->composition_matrix._22 = 1.0f;

    swapchain->IDXGISwapChain4_iface.lpVtbl = &d3d11_swapchain_vtbl;
    swapchain->IWineDCompSwapChain_iface.lpVtbl = &dcomp_binding_vtbl;
    swapchain->state_parent.ops = &d3d11_swapchain_state_parent_ops;
    swapchain->fullscreen_desc = *fullscreen_desc;
    swapchain->refcount = 1;
    wined3d_mutex_lock();
    wined3d_private_store_init(&swapchain->private_store);

    if (!desc->windowed && (!desc->backbuffer_width || !desc->backbuffer_height))
        FIXME("Fullscreen swapchain with back buffer width/height equal to 0 not supported properly.\n");

    fullscreen = !desc->windowed;
    desc->windowed = TRUE;
    if (FAILED(hr = wined3d_swapchain_create(device->wined3d_device, desc, &swapchain->state_parent,
            swapchain, &d3d11_swapchain_wined3d_parent_ops, &swapchain->wined3d_swapchain)))
    {
        WARN("Failed to create wined3d swapchain, hr %#lx.\n", hr);
        if (hr == WINED3DERR_INVALIDCALL)
            hr = E_INVALIDARG;
        goto cleanup;
    }

    state = wined3d_swapchain_get_state(swapchain->wined3d_swapchain);
    wined3d_swapchain_state_get_size(state, &desc->backbuffer_width, &desc->backbuffer_height);

    if (FAILED(hr = d3d11_swapchain_create_d3d11_textures(swapchain, &device->IWineDXGIDevice_iface, desc)))
    {
        ERR("Failed to create d3d11 textures, hr %#lx.\n", hr);
        goto cleanup;
    }

    swapchain->target = NULL;
    if (fullscreen)
    {
        desc->windowed = FALSE;

        if (FAILED(hr = IDXGISwapChain4_GetContainingOutput(&swapchain->IDXGISwapChain4_iface,
                &swapchain->target)))
        {
            WARN("Failed to get target output for fullscreen swapchain, hr %#lx.\n", hr);
            wined3d_swapchain_decref(swapchain->wined3d_swapchain);
            goto cleanup;
        }

        if (FAILED(hr = wined3d_swapchain_state_set_fullscreen(state, desc, NULL)))
        {
            WARN("Failed to set fullscreen state, hr %#lx.\n", hr);
            IDXGIOutput_Release(swapchain->target);
            wined3d_swapchain_decref(swapchain->wined3d_swapchain);
            goto cleanup;
        }

    }
    wined3d_mutex_unlock();

    return S_OK;

cleanup:
    wined3d_private_store_cleanup(&swapchain->private_store);
    wined3d_mutex_unlock();
    IWineDXGIFactory_Release(swapchain->factory);
    IWineDXGIDevice_Release(swapchain->device);
    return hr;
}

struct dxgi_vk_funcs
{
    PFN_vkAcquireNextImageKHR p_vkAcquireNextImageKHR;
    PFN_vkAllocateCommandBuffers p_vkAllocateCommandBuffers;
    PFN_vkAllocateMemory p_vkAllocateMemory;
    PFN_vkBeginCommandBuffer p_vkBeginCommandBuffer;
    PFN_vkBindImageMemory p_vkBindImageMemory;
    PFN_vkCmdBlitImage p_vkCmdBlitImage;
    PFN_vkCmdPipelineBarrier p_vkCmdPipelineBarrier;
    PFN_vkCreateCommandPool p_vkCreateCommandPool;
    PFN_vkCreateFence p_vkCreateFence;
    PFN_vkCreateImage p_vkCreateImage;
    PFN_vkCreateSemaphore p_vkCreateSemaphore;
    PFN_vkCreateSwapchainKHR p_vkCreateSwapchainKHR;
    PFN_vkCreateWin32SurfaceKHR p_vkCreateWin32SurfaceKHR;
    PFN_vkDestroyCommandPool p_vkDestroyCommandPool;
    PFN_vkDestroyFence p_vkDestroyFence;
    PFN_vkDestroyImage p_vkDestroyImage;
    PFN_vkDestroySemaphore p_vkDestroySemaphore;
    PFN_vkDestroySurfaceKHR p_vkDestroySurfaceKHR;
    PFN_vkResetCommandBuffer p_vkResetCommandBuffer;
    PFN_vkDestroySwapchainKHR p_vkDestroySwapchainKHR;
    PFN_vkEndCommandBuffer p_vkEndCommandBuffer;
    PFN_vkFreeMemory p_vkFreeMemory;
    PFN_vkGetImageMemoryRequirements p_vkGetImageMemoryRequirements;
    PFN_vkGetInstanceProcAddr p_vkGetInstanceProcAddr;
    PFN_vkGetPhysicalDeviceMemoryProperties p_vkGetPhysicalDeviceMemoryProperties;
    PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR p_vkGetPhysicalDeviceSurfaceCapabilitiesKHR;
    PFN_vkGetPhysicalDeviceSurfaceFormatsKHR p_vkGetPhysicalDeviceSurfaceFormatsKHR;
    PFN_vkGetPhysicalDeviceSurfacePresentModesKHR p_vkGetPhysicalDeviceSurfacePresentModesKHR;
    PFN_vkGetPhysicalDeviceSurfaceSupportKHR p_vkGetPhysicalDeviceSurfaceSupportKHR;
    PFN_vkGetPhysicalDeviceWin32PresentationSupportKHR p_vkGetPhysicalDeviceWin32PresentationSupportKHR;
    PFN_vkGetSwapchainImagesKHR p_vkGetSwapchainImagesKHR;
    PFN_vkQueuePresentKHR p_vkQueuePresentKHR;
    PFN_vkQueueSubmit p_vkQueueSubmit;
    PFN_vkQueueWaitIdle p_vkQueueWaitIdle;
    PFN_vkResetFences p_vkResetFences;
    PFN_vkWaitForFences p_vkWaitForFences;

    void *vulkan_module;
};

static HRESULT hresult_from_vk_result(VkResult vr)
{
    switch (vr)
    {
        case VK_SUCCESS:
            return S_OK;
        case VK_ERROR_OUT_OF_HOST_MEMORY:
        case VK_ERROR_OUT_OF_DEVICE_MEMORY:
            return E_OUTOFMEMORY;
        default:
            FIXME("Unhandled VkResult %d.\n", vr);
            return E_FAIL;
    }
}

#define INVALID_VK_IMAGE_INDEX (~(uint32_t)0)

struct d3d12_swapchain
{
    IDXGISwapChain4 IDXGISwapChain4_iface;
    LONG refcount;
    struct wined3d_private_store private_store;

    struct wined3d_swapchain_state *state;
    struct wined3d_swapchain_state_parent state_parent;

    VkSurfaceKHR vk_surface;
    VkFence vk_fence;
    VkInstance vk_instance;
    VkDevice vk_device;
    VkPhysicalDevice vk_physical_device;

    HANDLE worker_thread;
    CRITICAL_SECTION worker_cs;
    CONDITION_VARIABLE worker_cv;
    bool worker_running;
    struct list worker_ops;

    /* D3D12 side of the swapchain (frontend): these objects are
     * visible to the IDXGISwapChain client, so they must never be
     * recreated, except when ResizeBuffers*() is called. */
    unsigned int buffer_count;
    VkDeviceMemory vk_memory;
    VkImage vk_images[DXGI_MAX_SWAP_CHAIN_BUFFERS];
    ID3D12Resource *buffers[DXGI_MAX_SWAP_CHAIN_BUFFERS];
    unsigned int current_buffer_index;
    VkFormat vk_format;

    /* Vulkan side of the swapchain (backend): these objects are also
     * destroyed and recreated when the Vulkan swapchain becomes out
     * of date or when the synchronization interval is changed; this
     * operation should be transparent to the IDXGISwapChain client
     * (except for timings: recreating the Vulkan swapchain creates a
     * noticeable delay, unfortunately). */
    VkSwapchainKHR vk_swapchain;
    VkCommandPool vk_cmd_pool;
    VkImage vk_swapchain_images[DXGI_MAX_SWAP_CHAIN_BUFFERS];
    VkCommandBuffer vk_cmd_buffers[DXGI_MAX_SWAP_CHAIN_BUFFERS];
    VkSemaphore vk_semaphores[DXGI_MAX_SWAP_CHAIN_BUFFERS];
    unsigned int vk_swapchain_width;
    unsigned int vk_swapchain_height;
    VkPresentModeKHR present_mode;
    DXGI_SWAP_CHAIN_DESC1 backend_desc;

    ID3D12Fence *present_fence;

    uint32_t vk_image_index;

    struct dxgi_vk_funcs vk_funcs;

    ID3D12CommandQueue *command_queue;
    ID3D12Device *device;
    IWineDXGIFactory *factory;

    HWND window;
    IDXGIOutput *target;
    DXGI_SWAP_CHAIN_DESC1 desc;
    DXGI_SWAP_CHAIN_FULLSCREEN_DESC fullscreen_desc;
    LONG in_set_fullscreen_state;

    HANDLE frame_latency_semaphore;

    uint64_t frame_number;
    uint32_t frame_latency;
};

enum d3d12_swapchain_op_type
{
    D3D12_SWAPCHAIN_OP_PRESENT,
    D3D12_SWAPCHAIN_OP_RESIZE_BUFFERS,
};

struct d3d12_swapchain_op
{
    struct list entry;
    enum d3d12_swapchain_op_type type;
    union
    {
        struct
        {
            unsigned int sync_interval;
            VkImage vk_image;
            unsigned int frame_number;
        } present;
        struct
        {
            /* The resize buffers op takes ownership of the memory and
             * images used to back the previous ID3D12Resource
             * objects, so that they're only released once the worker
             * thread is done with them. */
            VkDeviceMemory vk_memory;
            VkImage vk_images[DXGI_MAX_SWAP_CHAIN_BUFFERS];
            DXGI_SWAP_CHAIN_DESC1 desc;
        } resize_buffers;
    };
};

static void d3d12_swapchain_op_destroy(struct d3d12_swapchain *swapchain, struct d3d12_swapchain_op *op)
{
    const struct dxgi_vk_funcs *vk_funcs = &swapchain->vk_funcs;
    unsigned int i;

    if (op->type == D3D12_SWAPCHAIN_OP_RESIZE_BUFFERS)
    {
        assert(swapchain->vk_device);

        for (i = 0; i < DXGI_MAX_SWAP_CHAIN_BUFFERS; ++i)
            vk_funcs->p_vkDestroyImage(swapchain->vk_device, op->resize_buffers.vk_images[i], NULL);

        vk_funcs->p_vkFreeMemory(swapchain->vk_device, op->resize_buffers.vk_memory, NULL);
    }

    free(op);
}

static HRESULT d3d12_swapchain_op_present_execute(struct d3d12_swapchain *swapchain, struct d3d12_swapchain_op *op);
static HRESULT d3d12_swapchain_op_resize_buffers_execute(struct d3d12_swapchain *swapchain, struct d3d12_swapchain_op *op);

static DWORD WINAPI d3d12_swapchain_worker_proc(void *data)
{
    struct d3d12_swapchain *swapchain = data;

    EnterCriticalSection(&swapchain->worker_cs);

    while (swapchain->worker_running)
    {
        if (!list_empty(&swapchain->worker_ops))
        {
            struct d3d12_swapchain_op *op = LIST_ENTRY(list_head(&swapchain->worker_ops), struct d3d12_swapchain_op, entry);

            list_remove(&op->entry);

            LeaveCriticalSection(&swapchain->worker_cs);

            switch (op->type)
            {
                case D3D12_SWAPCHAIN_OP_PRESENT:
                    d3d12_swapchain_op_present_execute(swapchain, op);
                    break;

                case D3D12_SWAPCHAIN_OP_RESIZE_BUFFERS:
                    d3d12_swapchain_op_resize_buffers_execute(swapchain, op);
                    break;
            }

            d3d12_swapchain_op_destroy(swapchain, op);

            EnterCriticalSection(&swapchain->worker_cs);
        }
        else if (!SleepConditionVariableCS(&swapchain->worker_cv, &swapchain->worker_cs, INFINITE))
        {
            ERR("Cannot sleep on condition variable, last error %ld.\n", GetLastError());
            break;
        }
    }

    LeaveCriticalSection(&swapchain->worker_cs);

    return 0;
}

static DXGI_FORMAT dxgi_format_from_vk_format(VkFormat vk_format)
{
    switch (vk_format)
    {
        case VK_FORMAT_B8G8R8A8_UNORM: return DXGI_FORMAT_B8G8R8A8_UNORM;
        case VK_FORMAT_R8G8B8A8_UNORM: return DXGI_FORMAT_R8G8B8A8_UNORM;
        case VK_FORMAT_A2B10G10R10_UNORM_PACK32: return DXGI_FORMAT_R10G10B10A2_UNORM;
        case VK_FORMAT_R16G16B16A16_SFLOAT: return DXGI_FORMAT_R16G16B16A16_FLOAT;
        default:
            WARN("Unhandled format %#x.\n", vk_format);
            return DXGI_FORMAT_UNKNOWN;
    }
}

static VkFormat get_swapchain_fallback_format(VkFormat vk_format)
{
    switch (vk_format)
    {
        case VK_FORMAT_R8G8B8A8_UNORM:
        case VK_FORMAT_A2B10G10R10_UNORM_PACK32:
        case VK_FORMAT_R16G16B16A16_SFLOAT:
            return VK_FORMAT_B8G8R8A8_UNORM;
        default:
            WARN("Unhandled format %#x.\n", vk_format);
            return VK_FORMAT_UNDEFINED;
    }
}

static HRESULT select_vk_format(const struct dxgi_vk_funcs *vk_funcs,
        VkPhysicalDevice vk_physical_device, VkSurfaceKHR vk_surface,
        const DXGI_SWAP_CHAIN_DESC1 *swapchain_desc, VkFormat *vk_format)
{
    VkSurfaceFormatKHR *formats;
    uint32_t format_count;
    VkFormat format;
    unsigned int i;
    VkResult vr;

    *vk_format = VK_FORMAT_UNDEFINED;

    format = vkd3d_get_vk_format(swapchain_desc->Format);

    vr = vk_funcs->p_vkGetPhysicalDeviceSurfaceFormatsKHR(vk_physical_device, vk_surface, &format_count, NULL);
    if (vr < 0 || !format_count)
    {
        WARN("Failed to get supported surface formats, vr %d.\n", vr);
        return DXGI_ERROR_INVALID_CALL;
    }

    if (!(formats = calloc(format_count, sizeof(*formats))))
        return E_OUTOFMEMORY;

    if ((vr = vk_funcs->p_vkGetPhysicalDeviceSurfaceFormatsKHR(vk_physical_device,
            vk_surface, &format_count, formats)) < 0)
    {
        WARN("Failed to enumerate supported surface formats, vr %d.\n", vr);
        free(formats);
        return hresult_from_vk_result(vr);
    }

    for (i = 0; i < format_count; ++i)
    {
        if (formats[i].format == format && formats[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
            break;
    }
    if (i == format_count)
    {
        /* Try to create a swapchain with format conversion. */
        format = get_swapchain_fallback_format(format);
        WARN("Failed to find Vulkan swapchain format for %s.\n", debug_dxgi_format(swapchain_desc->Format));
        for (i = 0; i < format_count; ++i)
        {
            if (formats[i].format == format && formats[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
            {
                format = formats[i].format;
                break;
            }
        }
    }
    free(formats);
    if (i == format_count)
    {
        FIXME("Failed to find Vulkan swapchain format for %s.\n", debug_dxgi_format(swapchain_desc->Format));
        return DXGI_ERROR_UNSUPPORTED;
    }

    TRACE("Using Vulkan swapchain format %#x.\n", format);

    *vk_format = format;
    return S_OK;
}

static HRESULT vk_select_memory_type(const struct dxgi_vk_funcs *vk_funcs,
        VkPhysicalDevice vk_physical_device, uint32_t memory_type_mask,
        VkMemoryPropertyFlags flags, uint32_t *memory_type_index)
{
    VkPhysicalDeviceMemoryProperties memory_properties;
    unsigned int i;

    vk_funcs->p_vkGetPhysicalDeviceMemoryProperties(vk_physical_device, &memory_properties);
    for (i = 0; i < memory_properties.memoryTypeCount; ++i)
    {
        if (!(memory_type_mask & (1u << i)))
            continue;

        if ((memory_properties.memoryTypes[i].propertyFlags & flags) == flags)
        {
            *memory_type_index = i;
            return S_OK;
        }
    }

    FIXME("Failed to find memory type (allowed types %#x).\n", memory_type_mask);
    return E_FAIL;
}

static BOOL d3d12_swapchain_is_present_mode_supported(struct d3d12_swapchain *swapchain,
        VkPresentModeKHR present_mode)
{
    VkPhysicalDevice vk_physical_device = swapchain->vk_physical_device;
    const struct dxgi_vk_funcs *vk_funcs = &swapchain->vk_funcs;
    VkPresentModeKHR *modes;
    uint32_t count, i;
    BOOL supported;
    VkResult vr;

    if (present_mode == VK_PRESENT_MODE_FIFO_KHR)
        return TRUE;

    if ((vr = vk_funcs->p_vkGetPhysicalDeviceSurfacePresentModesKHR(vk_physical_device,
            swapchain->vk_surface, &count, NULL)) < 0)
    {
        WARN("Failed to get count of available present modes, vr %d.\n", vr);
        return FALSE;
    }

    supported = FALSE;

    if (!(modes = calloc(count, sizeof(*modes))))
        return FALSE;
    if ((vr = vk_funcs->p_vkGetPhysicalDeviceSurfacePresentModesKHR(vk_physical_device,
            swapchain->vk_surface, &count, modes)) >= 0)
    {
        for (i = 0; i < count; ++i)
        {
            if (modes[i] == present_mode)
            {
                supported = TRUE;
                break;
            }
        }
    }
    else
    {
        WARN("Failed to get available present modes, vr %d.\n", vr);
    }
    free(modes);

    return supported;
}

static HRESULT d3d12_swapchain_create_user_buffers(struct d3d12_swapchain *swapchain)
{
    const struct dxgi_vk_funcs *vk_funcs = &swapchain->vk_funcs;
    VkDeviceSize image_offset[DXGI_MAX_SWAP_CHAIN_BUFFERS];
    VkDevice vk_device = swapchain->vk_device;
    VkMemoryAllocateInfo allocate_info;
    VkMemoryRequirements requirements;
    VkImageCreateInfo image_info;
    uint32_t memory_type_mask;
    VkDeviceSize memory_size;
    unsigned int i;
    VkResult vr;
    HRESULT hr;

    memset(&image_info, 0, sizeof(image_info));
    image_info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    image_info.flags = VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
    image_info.imageType = VK_IMAGE_TYPE_2D;
    image_info.format = swapchain->vk_format;
    image_info.extent.width = swapchain->desc.Width;
    image_info.extent.height = swapchain->desc.Height;
    image_info.extent.depth = 1;
    image_info.mipLevels = 1;
    image_info.arrayLayers = 1;
    image_info.samples = VK_SAMPLE_COUNT_1_BIT;
    image_info.tiling = VK_IMAGE_TILING_OPTIMAL;
    image_info.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT
            | VK_IMAGE_USAGE_TRANSFER_DST_BIT
            | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    if (swapchain->desc.BufferUsage & DXGI_USAGE_SHADER_INPUT)
            image_info.usage |= VK_IMAGE_USAGE_SAMPLED_BIT;
    image_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    image_info.queueFamilyIndexCount = 0;
    image_info.pQueueFamilyIndices = NULL;
    image_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    for (i = 0; i < swapchain->desc.BufferCount; ++i)
    {
        assert(swapchain->vk_images[i] == VK_NULL_HANDLE);
        if ((vr = vk_funcs->p_vkCreateImage(vk_device, &image_info, NULL, &swapchain->vk_images[i])) < 0)
        {
            WARN("Failed to create Vulkan image, vr %d.\n", vr);
            swapchain->vk_images[i] = VK_NULL_HANDLE;
            return hresult_from_vk_result(vr);
        }
    }

    memory_size = 0;
    memory_type_mask = ~0u;
    for (i = 0; i < swapchain->desc.BufferCount; ++i)
    {
        vk_funcs->p_vkGetImageMemoryRequirements(vk_device, swapchain->vk_images[i], &requirements);

        TRACE("Size %s, alignment %s, memory types %#x.\n",
                wine_dbgstr_longlong(requirements.size), wine_dbgstr_longlong(requirements.alignment),
                requirements.memoryTypeBits);

        image_offset[i] = (memory_size + (requirements.alignment - 1)) & ~(requirements.alignment - 1);
        memory_size = image_offset[i] + requirements.size;

        memory_type_mask &= requirements.memoryTypeBits;
    }

    TRACE("Allocating %s bytes for user images.\n", wine_dbgstr_longlong(memory_size));

    allocate_info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocate_info.pNext = NULL;
    allocate_info.allocationSize = memory_size;

    if (FAILED(hr = vk_select_memory_type(vk_funcs, swapchain->vk_physical_device,
            memory_type_mask, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &allocate_info.memoryTypeIndex)))
        return hr;

    assert(swapchain->vk_memory == VK_NULL_HANDLE);
    if ((vr = vk_funcs->p_vkAllocateMemory(vk_device, &allocate_info, NULL, &swapchain->vk_memory)) < 0)
    {
        WARN("Failed to allocate device memory, vr %d.\n", vr);
        swapchain->vk_memory = VK_NULL_HANDLE;
        return hresult_from_vk_result(vr);
    }

    for (i = 0; i < swapchain->desc.BufferCount; ++i)
    {
        if ((vr = vk_funcs->p_vkBindImageMemory(vk_device, swapchain->vk_images[i],
                swapchain->vk_memory, image_offset[i])) < 0)
        {
            WARN("Failed to bind image memory, vr %d.\n", vr);
            return hresult_from_vk_result(vr);
        }
    }

    return S_OK;
}

static void vk_cmd_image_barrier(const struct dxgi_vk_funcs *vk_funcs, VkCommandBuffer cmd_buffer,
        VkPipelineStageFlags src_stage_mask, VkPipelineStageFlags dst_stage_mask,
        VkAccessFlags src_access_mask, VkAccessFlags dst_access_mask,
        VkImageLayout old_layout, VkImageLayout new_layout, VkImage image)
{
    VkImageMemoryBarrier barrier;

    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.pNext = NULL;
    barrier.srcAccessMask = src_access_mask;
    barrier.dstAccessMask = dst_access_mask;
    barrier.oldLayout = old_layout;
    barrier.newLayout = new_layout;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.baseMipLevel = 0;
    barrier.subresourceRange.levelCount = VK_REMAINING_MIP_LEVELS;
    barrier.subresourceRange.baseArrayLayer = 0;
    barrier.subresourceRange.layerCount = VK_REMAINING_ARRAY_LAYERS;

    vk_funcs->p_vkCmdPipelineBarrier(cmd_buffer,
            src_stage_mask, dst_stage_mask, 0, 0, NULL, 0, NULL, 1, &barrier);
}

static VkResult d3d12_swapchain_record_swapchain_blit(struct d3d12_swapchain *swapchain,
        VkCommandBuffer vk_cmd_buffer, VkImage vk_dst_image, VkImage vk_src_image)
{
    const struct dxgi_vk_funcs *vk_funcs = &swapchain->vk_funcs;
    VkCommandBufferBeginInfo begin_info;
    VkImageBlit blit;
    VkFilter filter;
    VkResult vr;

    if (swapchain->desc.Width != swapchain->vk_swapchain_width
            || swapchain->desc.Height != swapchain->vk_swapchain_height)
        filter = VK_FILTER_LINEAR;
    else
        filter = VK_FILTER_NEAREST;

    begin_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin_info.pNext = NULL;
    begin_info.flags = 0;
    begin_info.pInheritanceInfo = NULL;

    if ((vr = vk_funcs->p_vkBeginCommandBuffer(vk_cmd_buffer, &begin_info)) < 0)
    {
        WARN("Failed to begin command buffer, vr %d.\n", vr);
        return vr;
    }

    vk_cmd_image_barrier(vk_funcs, vk_cmd_buffer,
            VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
            0, VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, vk_dst_image);

    blit.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    blit.srcSubresource.mipLevel = 0;
    blit.srcSubresource.baseArrayLayer = 0;
    blit.srcSubresource.layerCount = 1;
    blit.srcOffsets[0].x = 0;
    blit.srcOffsets[0].y = 0;
    blit.srcOffsets[0].z = 0;
    blit.srcOffsets[1].x = swapchain->desc.Width;
    blit.srcOffsets[1].y = swapchain->desc.Height;
    blit.srcOffsets[1].z = 1;
    blit.dstSubresource = blit.srcSubresource;
    blit.dstOffsets[0].x = 0;
    blit.dstOffsets[0].y = 0;
    blit.dstOffsets[0].z = 0;
    if (swapchain->desc.Scaling == DXGI_SCALING_NONE)
    {
        blit.srcOffsets[1].x = min(swapchain->vk_swapchain_width, blit.srcOffsets[1].x);
        blit.srcOffsets[1].y = min(swapchain->vk_swapchain_height, blit.srcOffsets[1].y);
        blit.dstOffsets[1].x = blit.srcOffsets[1].x;
        blit.dstOffsets[1].y = blit.srcOffsets[1].y;
    }
    else
    {
        /* FIXME: handle DXGI_SCALING_ASPECT_RATIO_STRETCH. */
        blit.dstOffsets[1].x = swapchain->vk_swapchain_width;
        blit.dstOffsets[1].y = swapchain->vk_swapchain_height;
    }
    blit.dstOffsets[1].z = 1;

    vk_funcs->p_vkCmdBlitImage(vk_cmd_buffer,
            vk_src_image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            vk_dst_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            1, &blit, filter);

    vk_cmd_image_barrier(vk_funcs, vk_cmd_buffer,
            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
            VK_ACCESS_TRANSFER_WRITE_BIT, 0,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, vk_dst_image);

    if ((vr = vk_funcs->p_vkEndCommandBuffer(vk_cmd_buffer)) < 0)
        WARN("Failed to end command buffer, vr %d.\n", vr);

    return vr;
}

static HRESULT d3d12_swapchain_create_command_buffers(struct d3d12_swapchain *swapchain)
{
    const struct dxgi_vk_funcs *vk_funcs = &swapchain->vk_funcs;
    VkDevice vk_device = swapchain->vk_device;
    VkCommandBufferAllocateInfo allocate_info;
    VkSemaphoreCreateInfo semaphore_info;
    VkCommandPoolCreateInfo pool_info;
    unsigned int i;
    VkResult vr;

    pool_info.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    pool_info.pNext = NULL;
    pool_info.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pool_info.queueFamilyIndex = vkd3d_get_vk_queue_family_index(swapchain->command_queue);

    assert(swapchain->vk_cmd_pool == VK_NULL_HANDLE);
    if ((vr = vk_funcs->p_vkCreateCommandPool(vk_device, &pool_info,
            NULL, &swapchain->vk_cmd_pool)) < 0)
    {
        WARN("Failed to create command pool, vr %d.\n", vr);
        swapchain->vk_cmd_pool = VK_NULL_HANDLE;
        return hresult_from_vk_result(vr);
    }

    allocate_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocate_info.pNext = NULL;
    allocate_info.commandPool = swapchain->vk_cmd_pool;
    allocate_info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocate_info.commandBufferCount = swapchain->buffer_count;

    if ((vr = vk_funcs->p_vkAllocateCommandBuffers(vk_device, &allocate_info,
            swapchain->vk_cmd_buffers)) < 0)
    {
        WARN("Failed to allocate command buffers, vr %d.\n", vr);
        return hresult_from_vk_result(vr);
    }

    for (i = 0; i < swapchain->buffer_count; ++i)
    {
        semaphore_info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        semaphore_info.pNext = NULL;
        semaphore_info.flags = 0;

        assert(swapchain->vk_semaphores[i] == VK_NULL_HANDLE);
        if ((vr = vk_funcs->p_vkCreateSemaphore(vk_device, &semaphore_info,
                NULL, &swapchain->vk_semaphores[i])) < 0)
        {
            WARN("Failed to create semaphore, vr %d.\n", vr);
            swapchain->vk_semaphores[i] = VK_NULL_HANDLE;
            return hresult_from_vk_result(vr);
        }
    }

    return S_OK;
}

static HRESULT d3d12_swapchain_create_image_resources(struct d3d12_swapchain *swapchain)
{
    struct vkd3d_image_resource_create_info resource_info;
    ID3D12Device *device = swapchain->device;
    unsigned int i;
    HRESULT hr;

    resource_info.type = VKD3D_STRUCTURE_TYPE_IMAGE_RESOURCE_CREATE_INFO;
    resource_info.next = NULL;
    resource_info.desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    resource_info.desc.Alignment = 0;
    resource_info.desc.Width = swapchain->desc.Width;
    resource_info.desc.Height = swapchain->desc.Height;
    resource_info.desc.DepthOrArraySize = 1;
    resource_info.desc.MipLevels = 1;
    resource_info.desc.Format = dxgi_format_from_vk_format(swapchain->vk_format);
    resource_info.desc.SampleDesc.Count = 1;
    resource_info.desc.SampleDesc.Quality = 0;
    resource_info.desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    resource_info.desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    resource_info.flags = VKD3D_RESOURCE_INITIAL_STATE_TRANSITION | VKD3D_RESOURCE_PRESENT_STATE_TRANSITION;
    resource_info.present_state = D3D12_RESOURCE_STATE_COPY_SOURCE;

    for (i = 0; i < swapchain->desc.BufferCount; ++i)
    {
        assert(swapchain->vk_images[i]);
        assert(!swapchain->buffers[i]);

        resource_info.vk_image = swapchain->vk_images[i];

        if (FAILED(hr = vkd3d_create_image_resource(device, &resource_info, &swapchain->buffers[i])))
        {
            WARN("Failed to create vkd3d resource for Vulkan image %u, hr %#lx.\n", i, hr);
            return hr;
        }

        vkd3d_resource_incref(swapchain->buffers[i]);
        ID3D12Resource_Release(swapchain->buffers[i]);
    }

    return S_OK;
}

static VkResult d3d12_swapchain_acquire_next_vulkan_image(struct d3d12_swapchain *swapchain)
{
    const struct dxgi_vk_funcs *vk_funcs = &swapchain->vk_funcs;
    VkDevice vk_device = swapchain->vk_device;
    VkFence vk_fence = swapchain->vk_fence;
    VkResult vr;

    swapchain->vk_image_index = INVALID_VK_IMAGE_INDEX;

    if ((vr = vk_funcs->p_vkAcquireNextImageKHR(vk_device, swapchain->vk_swapchain, UINT64_MAX,
            VK_NULL_HANDLE, vk_fence, &swapchain->vk_image_index)) < 0)
    {
        WARN("Failed to acquire next Vulkan image, vr %d.\n", vr);
        return vr;
    }

    if ((vr = vk_funcs->p_vkWaitForFences(vk_device, 1, &vk_fence, VK_TRUE, UINT64_MAX)) != VK_SUCCESS)
    {
        ERR("Failed to wait for fence, vr %d.\n", vr);
        return vr;
    }
    if ((vr = vk_funcs->p_vkResetFences(vk_device, 1, &vk_fence)) < 0)
        ERR("Failed to reset fence, vr %d.\n", vr);

    return vr;
}

static void d3d12_swapchain_destroy_vulkan_resources(struct d3d12_swapchain *swapchain)
{
    const struct dxgi_vk_funcs *vk_funcs = &swapchain->vk_funcs;
    VkQueue vk_queue;
    unsigned int i;

    if (swapchain->command_queue)
    {
        vk_queue = vkd3d_acquire_vk_queue(swapchain->command_queue);
        vk_funcs->p_vkQueueWaitIdle(vk_queue);
        vkd3d_release_vk_queue(swapchain->command_queue);
    }

    if (swapchain->vk_device)
    {
        for (i = 0; i < swapchain->buffer_count; ++i)
        {
            vk_funcs->p_vkDestroySemaphore(swapchain->vk_device, swapchain->vk_semaphores[i], NULL);
            swapchain->vk_semaphores[i] = VK_NULL_HANDLE;
        }

        vk_funcs->p_vkDestroyCommandPool(swapchain->vk_device, swapchain->vk_cmd_pool, NULL);
        swapchain->vk_cmd_pool = VK_NULL_HANDLE;
    }
}

static void d3d12_swapchain_destroy_d3d12_resources(struct d3d12_swapchain *swapchain)
{
    const struct dxgi_vk_funcs *vk_funcs = &swapchain->vk_funcs;
    unsigned int i;

    for (i = 0; i < swapchain->desc.BufferCount; ++i)
    {
        if (swapchain->buffers[i])
        {
            vkd3d_resource_decref(swapchain->buffers[i]);
            swapchain->buffers[i] = NULL;
        }
        if (swapchain->vk_device)
        {
            vk_funcs->p_vkDestroyImage(swapchain->vk_device, swapchain->vk_images[i], NULL);
            swapchain->vk_images[i] = VK_NULL_HANDLE;
        }
    }
    if (swapchain->vk_device)
    {
        vk_funcs->p_vkFreeMemory(swapchain->vk_device, swapchain->vk_memory, NULL);
        swapchain->vk_memory = VK_NULL_HANDLE;
    }
}

static HRESULT d3d12_swapchain_create_vulkan_swapchain(struct d3d12_swapchain *swapchain)
{
    VkPhysicalDevice vk_physical_device = swapchain->vk_physical_device;
    const struct dxgi_vk_funcs *vk_funcs = &swapchain->vk_funcs;
    VkSwapchainCreateInfoKHR vk_swapchain_desc;
    VkDevice vk_device = swapchain->vk_device;
    unsigned int width, height, image_count;
    VkSurfaceCapabilitiesKHR surface_caps;
    VkFormat vk_swapchain_format;
    VkSwapchainKHR vk_swapchain;
    VkImageUsageFlags usage;
    VkResult vr;
    HRESULT hr;

    if (FAILED(hr = select_vk_format(vk_funcs, vk_physical_device,
            swapchain->vk_surface, &swapchain->backend_desc, &vk_swapchain_format)))
        return hr;

    if ((vr = vk_funcs->p_vkGetPhysicalDeviceSurfaceCapabilitiesKHR(vk_physical_device,
            swapchain->vk_surface, &surface_caps)) < 0)
    {
        WARN("Failed to get surface capabilities, vr %d.\n", vr);
        return hresult_from_vk_result(vr);
    }

    image_count = swapchain->backend_desc.BufferCount;
    image_count = max(image_count, surface_caps.minImageCount);
    if (surface_caps.maxImageCount)
        image_count = min(image_count, surface_caps.maxImageCount);

    if (image_count != swapchain->backend_desc.BufferCount)
    {
        WARN("Buffer count %u is not supported (%u-%u).\n", swapchain->backend_desc.BufferCount,
                surface_caps.minImageCount, surface_caps.maxImageCount);
    }

    width = swapchain->backend_desc.Width;
    height = swapchain->backend_desc.Height;
    width = max(width, surface_caps.minImageExtent.width);
    width = min(width, surface_caps.maxImageExtent.width);
    height = max(height, surface_caps.minImageExtent.height);
    height = min(height, surface_caps.maxImageExtent.height);

    if (width != swapchain->backend_desc.Width || height != swapchain->backend_desc.Height)
    {
        WARN("Swapchain dimensions %ux%u are not supported (%u-%u x %u-%u).\n",
                swapchain->backend_desc.Width, swapchain->backend_desc.Height,
                surface_caps.minImageExtent.width, surface_caps.maxImageExtent.width,
                surface_caps.minImageExtent.height, surface_caps.maxImageExtent.height);
    }

    TRACE("Vulkan swapchain extent %ux%u.\n", width, height);

    if (!(surface_caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR))
    {
        FIXME("Unsupported alpha mode.\n");
        return DXGI_ERROR_UNSUPPORTED;
    }

    usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    usage |= surface_caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    usage |= surface_caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (!(usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) || !(usage & VK_IMAGE_USAGE_TRANSFER_DST_BIT))
        WARN("Transfer not supported for swapchain images.\n");
    if (swapchain->backend_desc.BufferUsage & DXGI_USAGE_SHADER_INPUT)
    {
        usage |= surface_caps.supportedUsageFlags & VK_IMAGE_USAGE_SAMPLED_BIT;
        if (!(usage & VK_IMAGE_USAGE_SAMPLED_BIT))
            WARN("Sampling not supported for swapchain images.\n");
    }

    vk_swapchain_desc.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    vk_swapchain_desc.pNext = NULL;
    vk_swapchain_desc.flags = 0;
    vk_swapchain_desc.surface = swapchain->vk_surface;
    vk_swapchain_desc.minImageCount = image_count;
    vk_swapchain_desc.imageFormat = vk_swapchain_format;
    vk_swapchain_desc.imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    vk_swapchain_desc.imageExtent.width = width;
    vk_swapchain_desc.imageExtent.height = height;
    vk_swapchain_desc.imageArrayLayers = 1;
    vk_swapchain_desc.imageUsage = usage;
    vk_swapchain_desc.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    vk_swapchain_desc.queueFamilyIndexCount = 0;
    vk_swapchain_desc.pQueueFamilyIndices = NULL;
    vk_swapchain_desc.preTransform = surface_caps.currentTransform;
    vk_swapchain_desc.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    vk_swapchain_desc.presentMode = swapchain->present_mode;
    vk_swapchain_desc.clipped = VK_TRUE;
    vk_swapchain_desc.oldSwapchain = swapchain->vk_swapchain;
    if ((vr = vk_funcs->p_vkCreateSwapchainKHR(vk_device, &vk_swapchain_desc, NULL, &vk_swapchain)) < 0)
    {
        WARN("Failed to create Vulkan swapchain, vr %d.\n", vr);
        return hresult_from_vk_result(vr);
    }

    if (swapchain->vk_swapchain)
        vk_funcs->p_vkDestroySwapchainKHR(swapchain->vk_device, swapchain->vk_swapchain, NULL);

    if ((vr = vk_funcs->p_vkGetSwapchainImagesKHR(vk_device, vk_swapchain, &image_count, NULL)) < 0)
    {
        WARN("Failed to get Vulkan swapchain images, vr %d.\n", vr);
        return hresult_from_vk_result(vr);
    }
    if (image_count > ARRAY_SIZE(swapchain->vk_swapchain_images))
    {
        FIXME("Unsupported Vulkan swapchain image count %u.\n", image_count);
        return E_FAIL;
    }
    swapchain->buffer_count = image_count;
    if ((vr = vk_funcs->p_vkGetSwapchainImagesKHR(vk_device, vk_swapchain,
            &image_count, swapchain->vk_swapchain_images)) < 0)
    {
        WARN("Failed to get Vulkan swapchain images, vr %d.\n", vr);
        return hresult_from_vk_result(vr);
    }

    swapchain->vk_swapchain = vk_swapchain;
    swapchain->vk_swapchain_width = width;
    swapchain->vk_swapchain_height = height;

    swapchain->vk_image_index = INVALID_VK_IMAGE_INDEX;

    return S_OK;
}

static HRESULT d3d12_swapchain_create_vulkan_resources(struct d3d12_swapchain *swapchain)
{
    HRESULT hr;

    if (FAILED(hr = d3d12_swapchain_create_vulkan_swapchain(swapchain)))
        return hr;

    return d3d12_swapchain_create_command_buffers(swapchain);
}

static HRESULT d3d12_swapchain_create_d3d12_resources(struct d3d12_swapchain *swapchain)
{
    HRESULT hr;

    if (!(swapchain->vk_format = vkd3d_get_vk_format(swapchain->desc.Format)))
    {
        WARN("Invalid format %#x.\n", swapchain->desc.Format);
        return DXGI_ERROR_INVALID_CALL;
    }

    if (FAILED(hr = d3d12_swapchain_create_user_buffers(swapchain)))
        return hr;

    return d3d12_swapchain_create_image_resources(swapchain);
}

static inline struct d3d12_swapchain *d3d12_swapchain_from_IDXGISwapChain4(IDXGISwapChain4 *iface)
{
    return CONTAINING_RECORD(iface, struct d3d12_swapchain, IDXGISwapChain4_iface);
}

/* IUnknown methods */

static HRESULT STDMETHODCALLTYPE d3d12_swapchain_QueryInterface(IDXGISwapChain4 *iface, REFIID iid, void **object)
{
    TRACE("iface %p, iid %s, object %p.\n", iface, debugstr_guid(iid), object);

    if (IsEqualGUID(iid, &IID_IUnknown)
            || IsEqualGUID(iid, &IID_IDXGIObject)
            || IsEqualGUID(iid, &IID_IDXGIDeviceSubObject)
            || IsEqualGUID(iid, &IID_IDXGISwapChain)
            || IsEqualGUID(iid, &IID_IDXGISwapChain1)
            || IsEqualGUID(iid, &IID_IDXGISwapChain2)
            || IsEqualGUID(iid, &IID_IDXGISwapChain3)
            || IsEqualGUID(iid, &IID_IDXGISwapChain4))
    {
        IUnknown_AddRef(iface);
        *object = iface;
        return S_OK;
    }

    WARN("%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid(iid));

    *object = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE d3d12_swapchain_AddRef(IDXGISwapChain4 *iface)
{
    struct d3d12_swapchain *swapchain = d3d12_swapchain_from_IDXGISwapChain4(iface);
    ULONG refcount = InterlockedIncrement(&swapchain->refcount);

    TRACE("%p increasing refcount to %lu.\n", swapchain, refcount);

    return refcount;
}

static void d3d12_swapchain_destroy(struct d3d12_swapchain *swapchain)
{
    const struct dxgi_vk_funcs *vk_funcs = &swapchain->vk_funcs;
    void *vulkan_module = vk_funcs->vulkan_module;
    struct d3d12_swapchain_op *op, *op2;
    DWORD ret;

    EnterCriticalSection(&swapchain->worker_cs);
    swapchain->worker_running = false;
    WakeAllConditionVariable(&swapchain->worker_cv);
    LeaveCriticalSection(&swapchain->worker_cs);

    if (swapchain->worker_thread)
    {
        if ((ret = WaitForSingleObject(swapchain->worker_thread, INFINITE)) != WAIT_OBJECT_0)
            ERR("Failed to wait for worker thread, return value %ld.\n", ret);

        if (!CloseHandle(swapchain->worker_thread))
            ERR("Failed to close worker thread, last error %ld.\n", GetLastError());
    }

    DeleteCriticalSection(&swapchain->worker_cs);

    LIST_FOR_EACH_ENTRY_SAFE(op, op2, &swapchain->worker_ops, struct d3d12_swapchain_op, entry)
    {
        d3d12_swapchain_op_destroy(swapchain, op);
    }

    d3d12_swapchain_destroy_vulkan_resources(swapchain);
    d3d12_swapchain_destroy_d3d12_resources(swapchain);

    if (swapchain->present_fence)
        ID3D12Fence_Release(swapchain->present_fence);

    if (swapchain->frame_latency_semaphore)
        CloseHandle(swapchain->frame_latency_semaphore);

    if (swapchain->command_queue)
        ID3D12CommandQueue_Release(swapchain->command_queue);

    wined3d_private_store_cleanup(&swapchain->private_store);

    if (swapchain->vk_device)
    {
        vk_funcs->p_vkDestroyFence(swapchain->vk_device, swapchain->vk_fence, NULL);
        vk_funcs->p_vkDestroySwapchainKHR(swapchain->vk_device, swapchain->vk_swapchain, NULL);
    }

    if (swapchain->vk_instance)
        vk_funcs->p_vkDestroySurfaceKHR(swapchain->vk_instance, swapchain->vk_surface, NULL);

    if (swapchain->target)
    {
        WARN("Destroying fullscreen swapchain.\n");
        IDXGIOutput_Release(swapchain->target);
    }

    if (swapchain->device)
        ID3D12Device_Release(swapchain->device);

    if (swapchain->factory)
        IWineDXGIFactory_Release(swapchain->factory);

    FreeLibrary(vulkan_module);

    wined3d_swapchain_state_destroy(swapchain->state);
}

static ULONG STDMETHODCALLTYPE d3d12_swapchain_Release(IDXGISwapChain4 *iface)
{
    struct d3d12_swapchain *swapchain = d3d12_swapchain_from_IDXGISwapChain4(iface);
    ULONG refcount = InterlockedDecrement(&swapchain->refcount);

    TRACE("%p decreasing refcount to %lu.\n", swapchain, refcount);

    if (!refcount)
    {
        d3d12_swapchain_destroy(swapchain);
        free(swapchain);
    }

    return refcount;
}

/* IDXGIObject methods */

static HRESULT STDMETHODCALLTYPE d3d12_swapchain_SetPrivateData(IDXGISwapChain4 *iface,
        REFGUID guid, UINT data_size, const void *data)
{
    struct d3d12_swapchain *swapchain = d3d12_swapchain_from_IDXGISwapChain4(iface);

    TRACE("iface %p, guid %s, data_size %u, data %p.\n", iface, debugstr_guid(guid), data_size, data);

    return dxgi_set_private_data(&swapchain->private_store, guid, data_size, data);
}

static HRESULT STDMETHODCALLTYPE d3d12_swapchain_SetPrivateDataInterface(IDXGISwapChain4 *iface,
        REFGUID guid, const IUnknown *object)
{
    struct d3d12_swapchain *swapchain = d3d12_swapchain_from_IDXGISwapChain4(iface);

    TRACE("iface %p, guid %s, object %p.\n", iface, debugstr_guid(guid), object);

    return dxgi_set_private_data_interface(&swapchain->private_store, guid, object);
}

static HRESULT STDMETHODCALLTYPE d3d12_swapchain_GetPrivateData(IDXGISwapChain4 *iface,
        REFGUID guid, UINT *data_size, void *data)
{
    struct d3d12_swapchain *swapchain = d3d12_swapchain_from_IDXGISwapChain4(iface);

    TRACE("iface %p, guid %s, data_size %p, data %p.\n", iface, debugstr_guid(guid), data_size, data);

    return dxgi_get_private_data(&swapchain->private_store, guid, data_size, data);
}

static HRESULT STDMETHODCALLTYPE d3d12_swapchain_GetParent(IDXGISwapChain4 *iface, REFIID iid, void **parent)
{
    struct d3d12_swapchain *swapchain = d3d12_swapchain_from_IDXGISwapChain4(iface);

    TRACE("iface %p, iid %s, parent %p.\n", iface, debugstr_guid(iid), parent);

    return IWineDXGIFactory_QueryInterface(swapchain->factory, iid, parent);
}

/* IDXGIDeviceSubObject methods */

static HRESULT STDMETHODCALLTYPE d3d12_swapchain_GetDevice(IDXGISwapChain4 *iface, REFIID iid, void **device)
{
    struct d3d12_swapchain *swapchain = d3d12_swapchain_from_IDXGISwapChain4(iface);

    TRACE("iface %p, iid %s, device %p.\n", iface, debugstr_guid(iid), device);

    return ID3D12Device_QueryInterface(swapchain->device, iid, device);
}

/* IDXGISwapChain methods */

static HRESULT d3d12_swapchain_set_sync_interval(struct d3d12_swapchain *swapchain,
        unsigned int sync_interval)
{
    VkPresentModeKHR present_mode;

    switch (sync_interval)
    {
        case 0:
            present_mode = VK_PRESENT_MODE_IMMEDIATE_KHR;
            break;
        default:
            FIXME("Unsupported sync interval %u.\n", sync_interval);
        case 1:
            present_mode = VK_PRESENT_MODE_FIFO_KHR;
            break;
    }

    if (swapchain->present_mode == present_mode)
        return S_OK;

    if (!d3d12_swapchain_is_present_mode_supported(swapchain, present_mode))
    {
        FIXME("Vulkan present mode %#x is not supported.\n", present_mode);
        return S_OK;
    }

    d3d12_swapchain_destroy_vulkan_resources(swapchain);
    swapchain->present_mode = present_mode;
    return d3d12_swapchain_create_vulkan_resources(swapchain);
}

static VkResult d3d12_swapchain_queue_present(struct d3d12_swapchain *swapchain, VkImage vk_src_image,
        uint64_t frame_number)
{
    const struct dxgi_vk_funcs *vk_funcs = &swapchain->vk_funcs;
    VkPresentInfoKHR present_info;
    VkCommandBuffer vk_cmd_buffer;
    VkSubmitInfo submit_info;
    VkImage vk_dst_image;
    VkQueue vk_queue;
    VkResult vr;
    HRESULT hr;

    if (swapchain->vk_image_index == INVALID_VK_IMAGE_INDEX)
    {
        if ((vr = d3d12_swapchain_acquire_next_vulkan_image(swapchain)) < 0)
            return vr;
    }

    assert(swapchain->vk_image_index < swapchain->buffer_count);

    vk_cmd_buffer = swapchain->vk_cmd_buffers[swapchain->vk_image_index];
    vk_dst_image = swapchain->vk_swapchain_images[swapchain->vk_image_index];

    if ((vr = vk_funcs->p_vkResetCommandBuffer(vk_cmd_buffer, 0)) < 0)
    {
        ERR("Failed to reset command buffer, vr %d.\n", vr);
        return vr;
    }

    if ((vr = d3d12_swapchain_record_swapchain_blit(swapchain,
            vk_cmd_buffer, vk_dst_image, vk_src_image)) < 0 )
        return vr;

    if (FAILED(hr = ID3D12Fence_SetEventOnCompletion(swapchain->present_fence, frame_number + 1, NULL)))
    {
        ERR("Failed to wait for present event, hr %#lx.\n", hr);
        return VK_ERROR_UNKNOWN;
    }

    vk_queue = vkd3d_acquire_vk_queue(swapchain->command_queue);

    submit_info.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit_info.pNext = NULL;
    submit_info.waitSemaphoreCount = 0;
    submit_info.pWaitSemaphores = NULL;
    submit_info.pWaitDstStageMask = NULL;
    submit_info.commandBufferCount = 1;
    submit_info.pCommandBuffers = &vk_cmd_buffer;
    submit_info.signalSemaphoreCount = 1;
    submit_info.pSignalSemaphores = &swapchain->vk_semaphores[swapchain->vk_image_index];

    if ((vr = vk_funcs->p_vkQueueSubmit(vk_queue, 1, &submit_info, VK_NULL_HANDLE)) < 0)
    {
        ERR("Failed to blit swapchain buffer, vr %d.\n", vr);
        vkd3d_release_vk_queue(swapchain->command_queue);
        return vr;
    }

    present_info.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    present_info.pNext = NULL;
    present_info.waitSemaphoreCount = 1;
    present_info.pWaitSemaphores = &swapchain->vk_semaphores[swapchain->vk_image_index];
    present_info.swapchainCount = 1;
    present_info.pSwapchains = &swapchain->vk_swapchain;
    present_info.pImageIndices = &swapchain->vk_image_index;
    present_info.pResults = NULL;

    if ((vr = vk_funcs->p_vkQueuePresentKHR(vk_queue, &present_info)) >= 0)
        swapchain->vk_image_index = INVALID_VK_IMAGE_INDEX;

    vkd3d_release_vk_queue(swapchain->command_queue);

    return vr;
}

static HRESULT d3d12_swapchain_op_present_execute(struct d3d12_swapchain *swapchain, struct d3d12_swapchain_op *op)
{
    VkResult vr;
    HRESULT hr;

    if (FAILED(hr = d3d12_swapchain_set_sync_interval(swapchain, op->present.sync_interval)))
        return hr;

    vr = d3d12_swapchain_queue_present(swapchain, op->present.vk_image, op->present.frame_number);
    if (vr == VK_ERROR_OUT_OF_DATE_KHR)
    {
        TRACE("Recreating Vulkan swapchain.\n");

        d3d12_swapchain_destroy_vulkan_resources(swapchain);
        if (FAILED(hr = d3d12_swapchain_create_vulkan_resources(swapchain)))
            return hr;

        if ((vr = d3d12_swapchain_queue_present(swapchain, op->present.vk_image, op->present.frame_number)) < 0)
            ERR("Failed to present after recreating swapchain, vr %d.\n", vr);
    }

    if (vr < 0)
    {
        ERR("Failed to queue present, vr %d.\n", vr);
        return hresult_from_vk_result(vr);
    }

    if (!ReleaseSemaphore(swapchain->frame_latency_semaphore, 1, NULL))
    {
        ERR("Failed to release frame latency semaphore, last error %ld.\n", GetLastError());
        return HRESULT_FROM_WIN32(GetLastError());
    }

    return S_OK;
}

static HRESULT d3d12_swapchain_present(struct d3d12_swapchain *swapchain,
        unsigned int sync_interval, unsigned int flags)
{
    struct d3d12_swapchain_op *op;
    HRESULT hr;

    if (sync_interval > 4)
    {
        WARN("Invalid sync interval %u.\n", sync_interval);
        return DXGI_ERROR_INVALID_CALL;
    }

    if (flags & ~DXGI_PRESENT_TEST)
        FIXME("Unimplemented flags %#x.\n", flags);
    if (flags & DXGI_PRESENT_TEST)
    {
        WARN("Returning S_OK for DXGI_PRESENT_TEST.\n");
        return S_OK;
    }

    if (!(swapchain->desc.Flags & DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT))
    {
        /* After around two seconds Present() will succeed anyway, without any error. */
        DWORD ret = WaitForSingleObject(swapchain->frame_latency_semaphore, 2000);
        if (ret != WAIT_OBJECT_0 && ret != WAIT_TIMEOUT)
        {
            ERR("Failed to wait for frame latency semaphore, last error %ld.\n", GetLastError());
            return HRESULT_FROM_WIN32(GetLastError());
        }
    }

    if (!(op = calloc(1, sizeof(*op))))
    {
        WARN("Cannot allocate memory.\n");
        return E_OUTOFMEMORY;
    }

    op->type = D3D12_SWAPCHAIN_OP_PRESENT;
    op->present.sync_interval = sync_interval;
    op->present.vk_image = swapchain->vk_images[swapchain->current_buffer_index];
    op->present.frame_number = swapchain->frame_number;

    EnterCriticalSection(&swapchain->worker_cs);
    list_add_tail(&swapchain->worker_ops, &op->entry);
    WakeAllConditionVariable(&swapchain->worker_cv);
    LeaveCriticalSection(&swapchain->worker_cs);

    ++swapchain->frame_number;

    if (FAILED(hr = vkd3d_queue_signal_on_cpu(swapchain->command_queue,
            swapchain->present_fence, swapchain->frame_number)))
    {
        ERR("Failed to signal present fence, hf %#lx.\n", hr);
        return hr;
    }

    swapchain->current_buffer_index = (swapchain->current_buffer_index + 1) % swapchain->desc.BufferCount;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d3d12_swapchain_Present(IDXGISwapChain4 *iface, UINT sync_interval, UINT flags)
{
    struct d3d12_swapchain *swapchain = d3d12_swapchain_from_IDXGISwapChain4(iface);

    TRACE("iface %p, sync_interval %u, flags %#x.\n", iface, sync_interval, flags);

    return d3d12_swapchain_present(swapchain, sync_interval, flags);
}

static HRESULT STDMETHODCALLTYPE d3d12_swapchain_GetBuffer(IDXGISwapChain4 *iface,
        UINT buffer_idx, REFIID iid, void **surface)
{
    struct d3d12_swapchain *swapchain = d3d12_swapchain_from_IDXGISwapChain4(iface);

    TRACE("iface %p, buffer_idx %u, iid %s, surface %p.\n",
            iface, buffer_idx, debugstr_guid(iid), surface);

    if (buffer_idx >= swapchain->desc.BufferCount)
    {
        WARN("Invalid buffer index %u.\n", buffer_idx);
        return DXGI_ERROR_INVALID_CALL;
    }

    assert(swapchain->buffers[buffer_idx]);
    return ID3D12Resource_QueryInterface(swapchain->buffers[buffer_idx], iid, surface);
}

static HRESULT STDMETHODCALLTYPE DECLSPEC_HOTPATCH d3d12_swapchain_SetFullscreenState(IDXGISwapChain4 *iface,
        BOOL fullscreen, IDXGIOutput *target)
{
    struct d3d12_swapchain *swapchain = d3d12_swapchain_from_IDXGISwapChain4(iface);
    DXGI_SWAP_CHAIN_FULLSCREEN_DESC *fullscreen_desc = &swapchain->fullscreen_desc;
    const DXGI_SWAP_CHAIN_DESC1 *swapchain_desc = &swapchain->desc;
    struct wined3d_swapchain_desc wined3d_desc;
    HWND window = swapchain->window;
    LONG in_set_fullscreen_state;
    BOOL old_fs;
    HRESULT hr;

    TRACE("iface %p, fullscreen %#x, target %p.\n", iface, fullscreen, target);

    if (!fullscreen && target)
    {
        WARN("Invalid call.\n");
        return DXGI_ERROR_INVALID_CALL;
    }

    if (fullscreen)
    {
        DXGI_SWAP_CHAIN_FULLSCREEN_DESC test_fullscreen_desc = *fullscreen_desc;

        test_fullscreen_desc.Windowed = FALSE;
        if (!dxgi_validate_swapchain_fullscreen_desc(&test_fullscreen_desc))
            return DXGI_ERROR_INVALID_CALL;
    }

    if (target)
    {
        IDXGIOutput_AddRef(target);
    }
    else if (FAILED(hr = IDXGISwapChain4_GetContainingOutput(iface, &target)))
    {
        WARN("Failed to get target output for swapchain, hr %#lx.\n", hr);
        return hr;
    }

    if (FAILED(hr = wined3d_swapchain_desc_from_dxgi(&wined3d_desc, target, window, swapchain_desc,
            fullscreen_desc)))
    {
        IDXGIOutput_Release(target);
        return hr;
    }

    in_set_fullscreen_state = InterlockedExchange(&swapchain->in_set_fullscreen_state, 1);
    if (in_set_fullscreen_state)
    {
        WARN("Nested invocation of SetFullscreenState.\n");
        IDXGIOutput_Release(target);
        IDXGISwapChain4_GetFullscreenState(iface, &old_fs, NULL);
        return old_fs == fullscreen ? S_OK : DXGI_STATUS_MODE_CHANGE_IN_PROGRESS;
    }

    wined3d_mutex_lock();
    wined3d_desc.windowed = !fullscreen;
    hr = wined3d_swapchain_state_set_fullscreen(swapchain->state, &wined3d_desc, NULL);
    if (FAILED(hr))
    {
        IDXGIOutput_Release(target);
        hr = DXGI_ERROR_NOT_CURRENTLY_AVAILABLE;
        goto done;
    }

    fullscreen_desc->Windowed = wined3d_desc.windowed;
    if (!fullscreen)
    {
        IDXGIOutput_Release(target);
        target = NULL;
    }

    if (swapchain->target)
        IDXGIOutput_Release(swapchain->target);
    swapchain->target = target;

done:
    wined3d_mutex_unlock();
    InterlockedExchange(&swapchain->in_set_fullscreen_state, 0);
    return hr;
}

static HRESULT STDMETHODCALLTYPE d3d12_swapchain_GetFullscreenState(IDXGISwapChain4 *iface,
        BOOL *fullscreen, IDXGIOutput **target)
{
    struct d3d12_swapchain *swapchain = d3d12_swapchain_from_IDXGISwapChain4(iface);
    BOOL windowed;
    HRESULT hr;

    TRACE("iface %p, fullscreen %p, target %p.\n", iface, fullscreen, target);

    if (fullscreen || target)
    {
        wined3d_mutex_lock();
        windowed = wined3d_swapchain_state_is_windowed(swapchain->state);
        wined3d_mutex_unlock();
    }

    if (fullscreen)
        *fullscreen = !windowed;

    if (target)
    {
        if (!windowed)
        {
            if (!swapchain->target && FAILED(hr = IDXGISwapChain4_GetContainingOutput(iface,
                    &swapchain->target)))
                return hr;

            *target = swapchain->target;
            IDXGIOutput_AddRef(*target);
        }
        else
        {
            *target = NULL;
        }
    }

    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d3d12_swapchain_GetDesc(IDXGISwapChain4 *iface, DXGI_SWAP_CHAIN_DESC *desc)
{
    struct d3d12_swapchain *swapchain = d3d12_swapchain_from_IDXGISwapChain4(iface);
    const DXGI_SWAP_CHAIN_FULLSCREEN_DESC *fullscreen_desc = &swapchain->fullscreen_desc;
    const DXGI_SWAP_CHAIN_DESC1 *swapchain_desc = &swapchain->desc;
    BOOL windowed;

    TRACE("iface %p, desc %p.\n", iface, desc);

    if (!desc)
    {
        WARN("Invalid pointer.\n");
        return E_INVALIDARG;
    }

    wined3d_mutex_lock();
    windowed = wined3d_swapchain_state_is_windowed(swapchain->state);
    wined3d_mutex_unlock();

    desc->BufferDesc.Width = swapchain_desc->Width;
    desc->BufferDesc.Height = swapchain_desc->Height;
    desc->BufferDesc.RefreshRate = fullscreen_desc->RefreshRate;
    desc->BufferDesc.Format = swapchain_desc->Format;
    desc->BufferDesc.ScanlineOrdering = fullscreen_desc->ScanlineOrdering;
    desc->BufferDesc.Scaling = fullscreen_desc->Scaling;
    desc->SampleDesc = swapchain_desc->SampleDesc;
    desc->BufferUsage = swapchain_desc->BufferUsage;
    desc->BufferCount = swapchain_desc->BufferCount;
    desc->OutputWindow = swapchain->window;
    desc->Windowed = windowed;
    desc->SwapEffect = swapchain_desc->SwapEffect;
    desc->Flags = swapchain_desc->Flags;

    return S_OK;
}

static HRESULT d3d12_swapchain_op_resize_buffers_execute(struct d3d12_swapchain *swapchain, struct d3d12_swapchain_op *op)
{
    d3d12_swapchain_destroy_vulkan_resources(swapchain);

    swapchain->backend_desc = op->resize_buffers.desc;

    return d3d12_swapchain_create_vulkan_resources(swapchain);
}

static HRESULT d3d12_swapchain_resize_buffers(struct d3d12_swapchain *swapchain,
        UINT buffer_count, UINT width, UINT height, DXGI_FORMAT format, UINT flags)
{
    static const UINT supported_flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH
            | DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
    DXGI_SWAP_CHAIN_DESC1 *desc, new_desc;
    struct d3d12_swapchain_op *op;
    unsigned int i;
    ULONG refcount;

    if (flags & ~supported_flags)
        FIXME("Ignoring flags %#x.\n", flags & ~supported_flags);

    if ((swapchain->desc.Flags ^ flags) & DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT)
        return E_INVALIDARG;

    for (i = 0; i < swapchain->desc.BufferCount; ++i)
    {
        ID3D12Resource_AddRef(swapchain->buffers[i]);
        if ((refcount = ID3D12Resource_Release(swapchain->buffers[i])))
        {
            WARN("Buffer %p has %lu references left.\n", swapchain->buffers[i], refcount);
            return DXGI_ERROR_INVALID_CALL;
        }
    }

    desc = &swapchain->desc;
    new_desc = swapchain->desc;
    new_desc.Flags = flags;

    if (buffer_count)
        new_desc.BufferCount = buffer_count;
    if (!width || !height)
    {
        RECT client_rect;

        if (!GetClientRect(swapchain->window, &client_rect))
        {
            WARN("Failed to get client rect, last error %#lx.\n", GetLastError());
            return DXGI_ERROR_INVALID_CALL;
        }

        if (!width)
            width = client_rect.right;
        if (!height)
            height = client_rect.bottom;
    }
    new_desc.Width = width;
    new_desc.Height = height;

    if (format)
        new_desc.Format = format;

    if (!dxgi_validate_swapchain_desc(&new_desc))
        return DXGI_ERROR_INVALID_CALL;

    if (desc->Width == new_desc.Width && desc->Height == new_desc.Height
            && desc->Format == new_desc.Format && desc->BufferCount == new_desc.BufferCount)
    {
        swapchain->current_buffer_index = 0;
        /* DXGI_SWAP_CHAIN_FLAG_GDI_COMPATIBLE is not applicable on D3D12. So there is no need to
         * recreate buffers when the flag gets toggled */
        swapchain->desc.Flags = flags;
        return S_OK;
    }

    if (!(op = calloc(1, sizeof(*op))))
    {
        WARN("Cannot allocate memory.\n");
        return E_OUTOFMEMORY;
    }

    op->type = D3D12_SWAPCHAIN_OP_RESIZE_BUFFERS;
    op->resize_buffers.vk_memory = swapchain->vk_memory;
    swapchain->vk_memory = VK_NULL_HANDLE;
    memcpy(&op->resize_buffers.vk_images, &swapchain->vk_images, sizeof(swapchain->vk_images));
    memset(&swapchain->vk_images, 0, sizeof(swapchain->vk_images));
    op->resize_buffers.desc = new_desc;

    EnterCriticalSection(&swapchain->worker_cs);
    list_add_tail(&swapchain->worker_ops, &op->entry);
    WakeAllConditionVariable(&swapchain->worker_cv);
    LeaveCriticalSection(&swapchain->worker_cs);

    swapchain->current_buffer_index = 0;

    d3d12_swapchain_destroy_d3d12_resources(swapchain);

    swapchain->desc = new_desc;

    return d3d12_swapchain_create_d3d12_resources(swapchain);
}

static HRESULT STDMETHODCALLTYPE d3d12_swapchain_ResizeBuffers(IDXGISwapChain4 *iface,
        UINT buffer_count, UINT width, UINT height, DXGI_FORMAT format, UINT flags)
{
    struct d3d12_swapchain *swapchain = d3d12_swapchain_from_IDXGISwapChain4(iface);

    TRACE("iface %p, buffer_count %u, width %u, height %u, format %s, flags %#x.\n",
            iface, buffer_count, width, height, debug_dxgi_format(format), flags);

    return d3d12_swapchain_resize_buffers(swapchain, buffer_count, width, height, format, flags);
}

static HRESULT STDMETHODCALLTYPE d3d12_swapchain_ResizeTarget(IDXGISwapChain4 *iface,
        const DXGI_MODE_DESC *target_mode_desc)
{
    struct d3d12_swapchain *swapchain = d3d12_swapchain_from_IDXGISwapChain4(iface);

    TRACE("iface %p, target_mode_desc %p.\n", iface, target_mode_desc);

    return dxgi_swapchain_resize_target(swapchain->state, target_mode_desc);
}

static HRESULT STDMETHODCALLTYPE d3d12_swapchain_GetContainingOutput(IDXGISwapChain4 *iface,
        IDXGIOutput **output)
{
    struct d3d12_swapchain *swapchain = d3d12_swapchain_from_IDXGISwapChain4(iface);
    IUnknown *device_parent;
    IWineDXGIFactory *factory;
    IDXGIAdapter *adapter;
    HRESULT hr;

    TRACE("iface %p, output %p.\n", iface, output);

    if (swapchain->target)
    {
        IDXGIOutput_AddRef(*output = swapchain->target);
        return S_OK;
    }

    device_parent = vkd3d_get_device_parent(swapchain->device);

    if (FAILED(hr = IUnknown_QueryInterface(device_parent, &IID_IDXGIAdapter, (void **)&adapter)))
    {
        WARN("Failed to get adapter, hr %#lx.\n", hr);
        return hr;
    }

    if (FAILED(hr = IDXGIAdapter_GetParent(adapter, &IID_IWineDXGIFactory, (void **)&factory)))
    {
        WARN("Failed to get factory, hr %#lx.\n", hr);
        IDXGIAdapter_Release(adapter);
        return hr;
    }

    hr = dxgi_get_output_from_window(factory, swapchain->window, output);
    IWineDXGIFactory_Release(factory);
    IDXGIAdapter_Release(adapter);
    return hr;
}

static HRESULT STDMETHODCALLTYPE d3d12_swapchain_GetFrameStatistics(IDXGISwapChain4 *iface,
        DXGI_FRAME_STATISTICS *stats)
{
    FIXME("iface %p, stats %p stub!\n", iface, stats);

    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d3d12_swapchain_GetLastPresentCount(IDXGISwapChain4 *iface,
        UINT *last_present_count)
{
    struct d3d12_swapchain *swapchain = d3d12_swapchain_from_IDXGISwapChain4(iface);

    TRACE("iface %p, last_present_count %p.\n", iface, last_present_count);

    *last_present_count = swapchain->frame_number;

    return S_OK;
}

/* IDXGISwapChain1 methods */

static HRESULT STDMETHODCALLTYPE d3d12_swapchain_GetDesc1(IDXGISwapChain4 *iface, DXGI_SWAP_CHAIN_DESC1 *desc)
{
    struct d3d12_swapchain *swapchain = d3d12_swapchain_from_IDXGISwapChain4(iface);

    TRACE("iface %p, desc %p.\n", iface, desc);

    if (!desc)
    {
        WARN("Invalid pointer.\n");
        return E_INVALIDARG;
    }

    *desc = swapchain->desc;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d3d12_swapchain_GetFullscreenDesc(IDXGISwapChain4 *iface,
        DXGI_SWAP_CHAIN_FULLSCREEN_DESC *desc)
{
    struct d3d12_swapchain *swapchain = d3d12_swapchain_from_IDXGISwapChain4(iface);
    BOOL windowed;

    TRACE("iface %p, desc %p.\n", iface, desc);

    if (!desc)
    {
        WARN("Invalid pointer.\n");
        return E_INVALIDARG;
    }

    wined3d_mutex_lock();
    windowed = wined3d_swapchain_state_is_windowed(swapchain->state);
    wined3d_mutex_unlock();

    *desc = swapchain->fullscreen_desc;
    desc->Windowed = windowed;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d3d12_swapchain_GetHwnd(IDXGISwapChain4 *iface, HWND *hwnd)
{
    struct d3d12_swapchain *swapchain = d3d12_swapchain_from_IDXGISwapChain4(iface);

    TRACE("iface %p, hwnd %p.\n", iface, hwnd);

    if (!hwnd)
    {
        WARN("Invalid pointer.\n");
        return DXGI_ERROR_INVALID_CALL;
    }

    *hwnd = swapchain->window;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d3d12_swapchain_GetCoreWindow(IDXGISwapChain4 *iface,
        REFIID iid, void **core_window)
{
    FIXME("iface %p, iid %s, core_window %p stub!\n", iface, debugstr_guid(iid), core_window);

    if (core_window)
        *core_window = NULL;

    return DXGI_ERROR_INVALID_CALL;
}

static HRESULT STDMETHODCALLTYPE d3d12_swapchain_Present1(IDXGISwapChain4 *iface,
        UINT sync_interval, UINT flags, const DXGI_PRESENT_PARAMETERS *present_parameters)
{
    struct d3d12_swapchain *swapchain = d3d12_swapchain_from_IDXGISwapChain4(iface);

    TRACE("iface %p, sync_interval %u, flags %#x, present_parameters %p.\n",
            iface, sync_interval, flags, present_parameters);

    if (present_parameters)
        FIXME("Ignored present parameters %p.\n", present_parameters);

    return d3d12_swapchain_present(swapchain, sync_interval, flags);
}

static BOOL STDMETHODCALLTYPE d3d12_swapchain_IsTemporaryMonoSupported(IDXGISwapChain4 *iface)
{
    FIXME("iface %p stub!\n", iface);

    return FALSE;
}

static HRESULT STDMETHODCALLTYPE d3d12_swapchain_GetRestrictToOutput(IDXGISwapChain4 *iface, IDXGIOutput **output)
{
    FIXME("iface %p, output %p stub!\n", iface, output);

    if (!output)
    {
        WARN("Invalid pointer.\n");
        return E_INVALIDARG;
    }

    *output = NULL;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d3d12_swapchain_SetBackgroundColor(IDXGISwapChain4 *iface, const DXGI_RGBA *color)
{
    FIXME("iface %p, color %p stub!\n", iface, color);

    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d3d12_swapchain_GetBackgroundColor(IDXGISwapChain4 *iface, DXGI_RGBA *color)
{
    FIXME("iface %p, color %p stub!\n", iface, color);

    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d3d12_swapchain_SetRotation(IDXGISwapChain4 *iface, DXGI_MODE_ROTATION rotation)
{
    FIXME("iface %p, rotation %#x stub!\n", iface, rotation);

    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d3d12_swapchain_GetRotation(IDXGISwapChain4 *iface, DXGI_MODE_ROTATION *rotation)
{
    FIXME("iface %p, rotation %p stub!\n", iface, rotation);

    return E_NOTIMPL;
}

/* IDXGISwapChain2 methods */

static HRESULT STDMETHODCALLTYPE d3d12_swapchain_SetSourceSize(IDXGISwapChain4 *iface, UINT width, UINT height)
{
    FIXME("iface %p, width %u, height %u stub!\n", iface, width, height);

    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d3d12_swapchain_GetSourceSize(IDXGISwapChain4 *iface, UINT *width, UINT *height)
{
    FIXME("iface %p, width %p, height %p stub!\n", iface, width, height);

    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d3d12_swapchain_SetMaximumFrameLatency(IDXGISwapChain4 *iface, UINT max_latency)
{
    struct d3d12_swapchain *swapchain = d3d12_swapchain_from_IDXGISwapChain4(iface);

    TRACE("iface %p, max_latency %u.\n", iface, max_latency);

    if (!(swapchain->desc.Flags & DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT))
    {
        WARN("DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT not set for swap chain %p.\n", iface);
        return DXGI_ERROR_INVALID_CALL;
    }

    if (!max_latency)
    {
        WARN("Invalid maximum frame latency %u.\n", max_latency);
        return DXGI_ERROR_INVALID_CALL;
    }

    if (max_latency > swapchain->frame_latency)
    {
        if (!ReleaseSemaphore(swapchain->frame_latency_semaphore, max_latency - swapchain->frame_latency, NULL))
        {
            ERR("Failed to release frame latency semaphore, last error %lu.\n", GetLastError());
            return HRESULT_FROM_WIN32(GetLastError());
        }
    }

    swapchain->frame_latency = max_latency;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d3d12_swapchain_GetMaximumFrameLatency(IDXGISwapChain4 *iface, UINT *max_latency)
{
    struct d3d12_swapchain *swapchain = d3d12_swapchain_from_IDXGISwapChain4(iface);

    TRACE("iface %p, max_latency %p.\n", iface, max_latency);

    if (!(swapchain->desc.Flags & DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT))
    {
        WARN("DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT not set for swap chain %p.\n", iface);
        return DXGI_ERROR_INVALID_CALL;
    }

    *max_latency = swapchain->frame_latency;
    return S_OK;
}

static HANDLE STDMETHODCALLTYPE d3d12_swapchain_GetFrameLatencyWaitableObject(IDXGISwapChain4 *iface)
{
    struct d3d12_swapchain *swapchain = d3d12_swapchain_from_IDXGISwapChain4(iface);
    HANDLE dup;
    BOOL ret;

    TRACE("iface %p.\n", iface);

    if (!(swapchain->desc.Flags & DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT))
    {
        WARN("DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT not set for swap chain %p.\n", iface);
        return NULL;
    }

    ret = DuplicateHandle(GetCurrentProcess(), swapchain->frame_latency_semaphore, GetCurrentProcess(),
            &dup, 0, FALSE, DUPLICATE_SAME_ACCESS);

    if (!ret)
    {
        ERR("Cannot duplicate handle, last error %lu.\n", GetLastError());
        return NULL;
    }

    return dup;
}

static HRESULT STDMETHODCALLTYPE d3d12_swapchain_SetMatrixTransform(IDXGISwapChain4 *iface,
        const DXGI_MATRIX_3X2_F *matrix)
{
    FIXME("iface %p, matrix %p stub!\n", iface, matrix);

    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d3d12_swapchain_GetMatrixTransform(IDXGISwapChain4 *iface,
        DXGI_MATRIX_3X2_F *matrix)
{
    FIXME("iface %p, matrix %p stub!\n", iface, matrix);

    return E_NOTIMPL;
}

/* IDXGISwapChain3 methods */

static UINT STDMETHODCALLTYPE d3d12_swapchain_GetCurrentBackBufferIndex(IDXGISwapChain4 *iface)
{
    struct d3d12_swapchain *swapchain = d3d12_swapchain_from_IDXGISwapChain4(iface);

    TRACE("iface %p.\n", iface);

    TRACE("Current back buffer index %u.\n", swapchain->current_buffer_index);
    assert(swapchain->current_buffer_index < swapchain->desc.BufferCount);
    return swapchain->current_buffer_index;
}

static HRESULT STDMETHODCALLTYPE d3d12_swapchain_CheckColorSpaceSupport(IDXGISwapChain4 *iface,
        DXGI_COLOR_SPACE_TYPE colour_space, UINT *colour_space_support)
{
    UINT support_flags = 0;

    FIXME("iface %p, colour_space %#x, colour_space_support %p semi-stub!\n",
            iface, colour_space, colour_space_support);

    if (!colour_space_support)
        return E_INVALIDARG;

    if (colour_space == DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709)
      support_flags |= DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT;

    *colour_space_support = support_flags;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d3d12_swapchain_SetColorSpace1(IDXGISwapChain4 *iface,
        DXGI_COLOR_SPACE_TYPE colour_space)
{
    FIXME("iface %p, colour_space %#x semi-stub!\n", iface, colour_space);

    if (colour_space != DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709)
    {
        WARN("Colour space %u not supported.\n", colour_space);
        return E_INVALIDARG;
    }

    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d3d12_swapchain_ResizeBuffers1(IDXGISwapChain4 *iface,
        UINT buffer_count, UINT width, UINT height, DXGI_FORMAT format, UINT flags,
        const UINT *node_mask, IUnknown * const *present_queue)
{
    struct d3d12_swapchain *swapchain = d3d12_swapchain_from_IDXGISwapChain4(iface);
    size_t i, count;

    TRACE("iface %p, buffer_count %u, width %u, height %u, format %s, flags %#x, "
            "node_mask %p, present_queue %p.\n",
            iface, buffer_count, width, height, debug_dxgi_format(format), flags, node_mask, present_queue);

    if (!node_mask || !present_queue)
        return DXGI_ERROR_INVALID_CALL;

    count = buffer_count ? buffer_count : swapchain->desc.BufferCount;
    for (i = 0; i < count; ++i)
    {
        if (node_mask[i] > 1 || !present_queue[i])
            return DXGI_ERROR_INVALID_CALL;
        if ((ID3D12CommandQueue*)present_queue[i] != swapchain->command_queue)
            FIXME("Ignoring present queue %p.\n", present_queue[i]);
    }

    return d3d12_swapchain_resize_buffers(swapchain, buffer_count, width, height, format, flags);
}

/* IDXGISwapChain4 methods */

static HRESULT STDMETHODCALLTYPE d3d12_swapchain_SetHDRMetaData(IDXGISwapChain4 *iface,
        DXGI_HDR_METADATA_TYPE type, UINT size, void *metadata)
{
    FIXME("iface %p, type %#x, size %#x, metadata %p stub!\n", iface, type, size, metadata);

    return E_NOTIMPL;
}

static const struct IDXGISwapChain4Vtbl d3d12_swapchain_vtbl =
{
    /* IUnknown methods */
    d3d12_swapchain_QueryInterface,
    d3d12_swapchain_AddRef,
    d3d12_swapchain_Release,
    /* IDXGIObject methods */
    d3d12_swapchain_SetPrivateData,
    d3d12_swapchain_SetPrivateDataInterface,
    d3d12_swapchain_GetPrivateData,
    d3d12_swapchain_GetParent,
    /* IDXGIDeviceSubObject methods */
    d3d12_swapchain_GetDevice,
    /* IDXGISwapChain methods */
    d3d12_swapchain_Present,
    d3d12_swapchain_GetBuffer,
    d3d12_swapchain_SetFullscreenState,
    d3d12_swapchain_GetFullscreenState,
    d3d12_swapchain_GetDesc,
    d3d12_swapchain_ResizeBuffers,
    d3d12_swapchain_ResizeTarget,
    d3d12_swapchain_GetContainingOutput,
    d3d12_swapchain_GetFrameStatistics,
    d3d12_swapchain_GetLastPresentCount,
    /* IDXGISwapChain1 methods */
    d3d12_swapchain_GetDesc1,
    d3d12_swapchain_GetFullscreenDesc,
    d3d12_swapchain_GetHwnd,
    d3d12_swapchain_GetCoreWindow,
    d3d12_swapchain_Present1,
    d3d12_swapchain_IsTemporaryMonoSupported,
    d3d12_swapchain_GetRestrictToOutput,
    d3d12_swapchain_SetBackgroundColor,
    d3d12_swapchain_GetBackgroundColor,
    d3d12_swapchain_SetRotation,
    d3d12_swapchain_GetRotation,
    /* IDXGISwapChain2 methods */
    d3d12_swapchain_SetSourceSize,
    d3d12_swapchain_GetSourceSize,
    d3d12_swapchain_SetMaximumFrameLatency,
    d3d12_swapchain_GetMaximumFrameLatency,
    d3d12_swapchain_GetFrameLatencyWaitableObject,
    d3d12_swapchain_SetMatrixTransform,
    d3d12_swapchain_GetMatrixTransform,
    /* IDXGISwapChain3 methods */
    d3d12_swapchain_GetCurrentBackBufferIndex,
    d3d12_swapchain_CheckColorSpaceSupport,
    d3d12_swapchain_SetColorSpace1,
    d3d12_swapchain_ResizeBuffers1,
    /* IDXGISwapChain4 methods */
    d3d12_swapchain_SetHDRMetaData,
};

static BOOL init_vk_funcs(struct dxgi_vk_funcs *dxgi, VkInstance vk_instance, VkDevice vk_device)
{
    PFN_vkGetInstanceProcAddr vkGetInstanceProcAddr;
    PFN_vkGetDeviceProcAddr vkGetDeviceProcAddr;

    dxgi->vulkan_module = LoadLibraryA("vulkan-1.dll");
    if (!(vkGetInstanceProcAddr = (void *)GetProcAddress(dxgi->vulkan_module, "vkGetInstanceProcAddr")))
    {
        ERR_(winediag)("Failed to load Vulkan.\n");
        return FALSE;
    }

    vkGetDeviceProcAddr = (void *)vkGetInstanceProcAddr(vk_instance, "vkGetDeviceProcAddr");

#define LOAD_INSTANCE_PFN(name) \
    if (!(dxgi->p_##name = (void *)vkGetInstanceProcAddr(vk_instance, #name))) \
    { \
        ERR("Failed to get instance proc "#name".\n"); \
        FreeLibrary(dxgi->vulkan_module); \
        return FALSE; \
    }
    LOAD_INSTANCE_PFN(vkCreateWin32SurfaceKHR)
    LOAD_INSTANCE_PFN(vkDestroySurfaceKHR)
    LOAD_INSTANCE_PFN(vkGetPhysicalDeviceMemoryProperties)
    LOAD_INSTANCE_PFN(vkGetPhysicalDeviceSurfaceCapabilitiesKHR)
    LOAD_INSTANCE_PFN(vkGetPhysicalDeviceSurfaceFormatsKHR)
    LOAD_INSTANCE_PFN(vkGetPhysicalDeviceSurfacePresentModesKHR)
    LOAD_INSTANCE_PFN(vkGetPhysicalDeviceSurfaceSupportKHR)
    LOAD_INSTANCE_PFN(vkGetPhysicalDeviceWin32PresentationSupportKHR)
#undef LOAD_INSTANCE_PFN

#define LOAD_DEVICE_PFN(name) \
    if (!(dxgi->p_##name = (void *)vkGetDeviceProcAddr(vk_device, #name))) \
    { \
        ERR("Failed to get device proc "#name".\n"); \
        FreeLibrary(dxgi->vulkan_module); \
        return FALSE; \
    }
    LOAD_DEVICE_PFN(vkAcquireNextImageKHR)
    LOAD_DEVICE_PFN(vkAllocateCommandBuffers)
    LOAD_DEVICE_PFN(vkAllocateMemory)
    LOAD_DEVICE_PFN(vkBeginCommandBuffer)
    LOAD_DEVICE_PFN(vkBindImageMemory)
    LOAD_DEVICE_PFN(vkCmdBlitImage)
    LOAD_DEVICE_PFN(vkCmdPipelineBarrier)
    LOAD_DEVICE_PFN(vkCreateCommandPool)
    LOAD_DEVICE_PFN(vkCreateFence)
    LOAD_DEVICE_PFN(vkCreateImage)
    LOAD_DEVICE_PFN(vkCreateSemaphore)
    LOAD_DEVICE_PFN(vkCreateSwapchainKHR)
    LOAD_DEVICE_PFN(vkDestroyCommandPool)
    LOAD_DEVICE_PFN(vkDestroyFence)
    LOAD_DEVICE_PFN(vkDestroyImage)
    LOAD_DEVICE_PFN(vkDestroySemaphore)
    LOAD_DEVICE_PFN(vkDestroySwapchainKHR)
    LOAD_DEVICE_PFN(vkEndCommandBuffer)
    LOAD_DEVICE_PFN(vkFreeMemory)
    LOAD_DEVICE_PFN(vkResetCommandBuffer)
    LOAD_DEVICE_PFN(vkGetImageMemoryRequirements)
    LOAD_DEVICE_PFN(vkGetSwapchainImagesKHR)
    LOAD_DEVICE_PFN(vkQueuePresentKHR)
    LOAD_DEVICE_PFN(vkQueueSubmit)
    LOAD_DEVICE_PFN(vkQueueWaitIdle)
    LOAD_DEVICE_PFN(vkResetFences)
    LOAD_DEVICE_PFN(vkWaitForFences)
#undef LOAD_DEVICE_PFN

    return TRUE;
}

static inline struct d3d12_swapchain *d3d12_swapchain_from_wined3d_swapchain_state_parent(struct wined3d_swapchain_state_parent *parent)
{
    return CONTAINING_RECORD(parent, struct d3d12_swapchain, state_parent);
}

static void CDECL d3d12_swapchain_windowed_state_changed(struct wined3d_swapchain_state_parent *parent,
        BOOL windowed)
{
    struct d3d12_swapchain *swapchain = d3d12_swapchain_from_wined3d_swapchain_state_parent(parent);

    TRACE("parent %p, windowed %d.\n", parent, windowed);

    if (windowed && swapchain->target)
    {
        IDXGIOutput_Release(swapchain->target);
        swapchain->target = NULL;
    }
}

static const struct wined3d_swapchain_state_parent_ops d3d12_swapchain_state_parent_ops =
{
    d3d12_swapchain_windowed_state_changed,
};

static HRESULT d3d12_swapchain_init(struct d3d12_swapchain *swapchain, IWineDXGIFactory *factory,
        ID3D12Device *device, ID3D12CommandQueue *queue, HWND window,
        const DXGI_SWAP_CHAIN_DESC1 *swapchain_desc, const DXGI_SWAP_CHAIN_FULLSCREEN_DESC *fullscreen_desc)
{
    const struct dxgi_vk_funcs *vk_funcs = &swapchain->vk_funcs;
    struct wined3d_swapchain_desc wined3d_desc;
    VkWin32SurfaceCreateInfoKHR surface_desc;
    VkPhysicalDevice vk_physical_device;
    struct dxgi_factory *dxgi_factory;
    VkFenceCreateInfo fence_desc;
    uint32_t queue_family_index;
    VkSurfaceKHR vk_surface;
    VkInstance vk_instance;
    IDXGIOutput *output;
    VkBool32 supported;
    VkDevice vk_device;
    VkFence vk_fence;
    bool fullscreen;
    VkResult vr;
    HRESULT hr;

    if (window == GetDesktopWindow())
    {
        WARN("D3D12 swapchain cannot be created on desktop window.\n");
        return E_ACCESSDENIED;
    }

    swapchain->IDXGISwapChain4_iface.lpVtbl = &d3d12_swapchain_vtbl;
    swapchain->state_parent.ops = &d3d12_swapchain_state_parent_ops;
    swapchain->refcount = 1;

    swapchain->window = window;
    swapchain->desc = *swapchain_desc;
    swapchain->backend_desc = *swapchain_desc;
    swapchain->fullscreen_desc = *fullscreen_desc;

    swapchain->present_mode = VK_PRESENT_MODE_FIFO_KHR;

    switch (swapchain_desc->SwapEffect)
    {
        case DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL:
        case DXGI_SWAP_EFFECT_FLIP_DISCARD:
            FIXME("Ignoring swap effect %#x.\n", swapchain_desc->SwapEffect);
            break;
        default:
            WARN("Invalid swap effect %#x.\n", swapchain_desc->SwapEffect);
            return DXGI_ERROR_INVALID_CALL;
    }

    if (FAILED(hr = dxgi_get_output_from_window(factory, window, &output)))
    {
        WARN("Failed to get output from window %p, hr %#lx.\n", window, hr);
        return hr;
    }

    hr = wined3d_swapchain_desc_from_dxgi(&wined3d_desc, output, window, swapchain_desc,
            fullscreen_desc);
    if (FAILED(hr))
    {
        IDXGIOutput_Release(output);
        return hr;
    }

    fullscreen = !wined3d_desc.windowed;
    wined3d_desc.windowed = TRUE;

    dxgi_factory = unsafe_impl_from_IDXGIFactory((IDXGIFactory *)factory);
    if (FAILED(hr = wined3d_swapchain_state_create(&wined3d_desc, window, dxgi_factory->wined3d,
            &swapchain->state_parent, &swapchain->state)))
    {
        IDXGIOutput_Release(output);
        return hr;
    }

    wined3d_swapchain_state_get_size(swapchain->state, &swapchain->desc.Width, &swapchain->desc.Height);

    if (fullscreen)
    {
        wined3d_desc.windowed = FALSE;
        hr = wined3d_swapchain_state_set_fullscreen(swapchain->state, &wined3d_desc, NULL);
        if (FAILED(hr))
        {
            wined3d_swapchain_state_destroy(swapchain->state);
            IDXGIOutput_Release(output);
            return hr;
        }

        swapchain->target = output;
    }
    else
    {
        IDXGIOutput_Release(output);
    }

    if (swapchain_desc->BufferUsage & ~(DXGI_USAGE_RENDER_TARGET_OUTPUT | DXGI_USAGE_SHADER_INPUT))
        FIXME("Ignoring buffer usage %#x.\n", swapchain_desc->BufferUsage & ~(DXGI_USAGE_RENDER_TARGET_OUTPUT | DXGI_USAGE_SHADER_INPUT));
    if (swapchain_desc->Scaling != DXGI_SCALING_STRETCH && swapchain_desc->Scaling != DXGI_SCALING_NONE)
        FIXME("Ignoring scaling %#x.\n", swapchain_desc->Scaling);
    if (swapchain_desc->AlphaMode && swapchain_desc->AlphaMode != DXGI_ALPHA_MODE_IGNORE)
        FIXME("Ignoring alpha mode %#x.\n", swapchain_desc->AlphaMode);
    if (swapchain_desc->Flags & ~(DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT))
        FIXME("Ignoring swapchain flags %#x.\n", swapchain_desc->Flags);

    if (fullscreen_desc->RefreshRate.Numerator || fullscreen_desc->RefreshRate.Denominator)
        FIXME("Ignoring refresh rate.\n");
    if (fullscreen_desc->ScanlineOrdering)
        FIXME("Unhandled scanline ordering %#x.\n", fullscreen_desc->ScanlineOrdering);
    if (fullscreen_desc->Scaling)
        FIXME("Unhandled mode scaling %#x.\n", fullscreen_desc->Scaling);

    vk_instance = vkd3d_instance_get_vk_instance(vkd3d_instance_from_device(device));
    vk_physical_device = vkd3d_get_vk_physical_device(device);
    vk_device = vkd3d_get_vk_device(device);

    swapchain->vk_instance = vk_instance;
    swapchain->vk_device = vk_device;
    swapchain->vk_physical_device = vk_physical_device;

    if (!init_vk_funcs(&swapchain->vk_funcs, vk_instance, vk_device))
    {
        wined3d_swapchain_state_destroy(swapchain->state);
        return E_FAIL;
    }

    wined3d_private_store_init(&swapchain->private_store);

    InitializeCriticalSection(&swapchain->worker_cs);
    InitializeConditionVariable(&swapchain->worker_cv);
    swapchain->worker_running = true;
    list_init(&swapchain->worker_ops);

    surface_desc.sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR;
    surface_desc.pNext = NULL;
    surface_desc.flags = 0;
    surface_desc.hinstance = GetModuleHandleA("dxgi.dll");
    surface_desc.hwnd = window;
    if ((vr = vk_funcs->p_vkCreateWin32SurfaceKHR(vk_instance, &surface_desc, NULL, &vk_surface)) < 0)
    {
        WARN("Failed to create Vulkan surface, vr %d.\n", vr);
        d3d12_swapchain_destroy(swapchain);
        return hresult_from_vk_result(vr);
    }
    swapchain->vk_surface = vk_surface;

    queue_family_index = vkd3d_get_vk_queue_family_index(queue);
    if ((vr = vk_funcs->p_vkGetPhysicalDeviceSurfaceSupportKHR(vk_physical_device,
            queue_family_index, vk_surface, &supported)) < 0 || !supported)
    {
        FIXME("Queue family does not support presentation, vr %d.\n", vr);
        d3d12_swapchain_destroy(swapchain);
        return DXGI_ERROR_UNSUPPORTED;
    }

    ID3D12CommandQueue_AddRef(swapchain->command_queue = queue);
    ID3D12Device_AddRef(swapchain->device = device);

    if (FAILED(hr = d3d12_swapchain_create_d3d12_resources(swapchain)))
    {
        d3d12_swapchain_destroy(swapchain);
        return hr;
    }

    if (FAILED(hr = d3d12_swapchain_create_vulkan_resources(swapchain)))
    {
        d3d12_swapchain_destroy(swapchain);
        return hr;
    }

    fence_desc.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    fence_desc.pNext = NULL;
    fence_desc.flags = 0;
    if ((vr = vk_funcs->p_vkCreateFence(vk_device, &fence_desc, NULL, &vk_fence)) < 0)
    {
        WARN("Failed to create Vulkan fence, vr %d.\n", vr);
        d3d12_swapchain_destroy(swapchain);
        return hresult_from_vk_result(vr);
    }
    swapchain->vk_fence = vk_fence;

    swapchain->current_buffer_index = 0;

    if (swapchain_desc->Flags & DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT)
        swapchain->frame_latency = 1;
    else
        swapchain->frame_latency = 3;

    if (!(swapchain->frame_latency_semaphore = CreateSemaphoreW(NULL, swapchain->frame_latency, LONG_MAX, NULL)))
    {
        hr = HRESULT_FROM_WIN32(GetLastError());
        WARN("Failed to create frame latency semaphore, hr %#lx.\n", hr);
        d3d12_swapchain_destroy(swapchain);
        return hr;
    }

    if (FAILED(hr = ID3D12Device_CreateFence(device, 0, 0,
            &IID_ID3D12Fence, (void **)&swapchain->present_fence)))
    {
        WARN("Failed to create present fence, hr %#lx.\n", hr);
        d3d12_swapchain_destroy(swapchain);
        return hr;
    }

    IWineDXGIFactory_AddRef(swapchain->factory = factory);

    if (!(swapchain->worker_thread = CreateThread(NULL, 0, d3d12_swapchain_worker_proc, swapchain, 0, NULL)))
    {
        hr = HRESULT_FROM_WIN32(GetLastError());
        WARN("Failed to create worker thread, hr %#lx.\n", hr);
        d3d12_swapchain_destroy(swapchain);
        return hr;
    }

    return S_OK;
}

HRESULT d3d12_swapchain_create(IWineDXGIFactory *factory, ID3D12CommandQueue *queue, HWND window,
        const DXGI_SWAP_CHAIN_DESC1 *swapchain_desc, const DXGI_SWAP_CHAIN_FULLSCREEN_DESC *fullscreen_desc,
        IDXGISwapChain1 **swapchain)
{
    struct D3D12_COMMAND_QUEUE_DESC queue_desc;
    struct d3d12_swapchain *object;
    ID3D12Device *device;
    HRESULT hr;

    if (swapchain_desc->Format == DXGI_FORMAT_UNKNOWN)
        return DXGI_ERROR_INVALID_CALL;

    queue_desc = ID3D12CommandQueue_GetDesc(queue);
    if (queue_desc.Type != D3D12_COMMAND_LIST_TYPE_DIRECT)
        return DXGI_ERROR_INVALID_CALL;

    if (!(object = calloc(1, sizeof(*object))))
        return E_OUTOFMEMORY;

    if (FAILED(hr = ID3D12CommandQueue_GetDevice(queue, &IID_ID3D12Device, (void **)&device)))
    {
        ERR("Failed to get d3d12 device, hr %#lx.\n", hr);
        free(object);
        return hr;
    }

    hr = d3d12_swapchain_init(object, factory, device, queue, window, swapchain_desc, fullscreen_desc);
    ID3D12Device_Release(device);
    if (FAILED(hr))
    {
        free(object);
        return hr;
    }

    TRACE("Created swapchain %p.\n", object);

    *swapchain = (IDXGISwapChain1 *)&object->IDXGISwapChain4_iface;

    return S_OK;
}

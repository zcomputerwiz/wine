/*
 * Unit test for DirectComposition
 *
 * Copyright 2023 Zhiyi Zhang for CodeWeavers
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
#include "initguid.h"
#include <math.h>
#include <d2d1_1.h>
#include <d3d10_1.h>
#include <d3d11_4.h>
#include <dxgi1_2.h>
#include <psapi.h>
#include "dcomp.h"
#include "wine/dcomp_shared.h"
#include "wine/test.h"

static HRESULT (WINAPI *pDCompositionCreateDevice)(IDXGIDevice *dxgi_device, REFIID iid, void **device);
static HRESULT (WINAPI *pDCompositionCreateDevice2)(IUnknown *rendering_device, REFIID iid, void **device);
static HRESULT (WINAPI *pDCompositionCreateDevice3)(IUnknown *rendering_device, REFIID iid, void **device);

typedef struct IDCompositionSurfaceUnknown IDCompositionSurfaceUnknown;
typedef struct IDCompositionSurfaceUnknownVtbl IDCompositionSurfaceUnknownVtbl;
struct IDCompositionSurfaceUnknown { const IDCompositionSurfaceUnknownVtbl *lpVtbl; };
struct IDCompositionSurfaceUnknownVtbl
{
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(IDCompositionSurfaceUnknown *, REFIID, void **);
    ULONG (STDMETHODCALLTYPE *AddRef)(IDCompositionSurfaceUnknown *);
    ULONG (STDMETHODCALLTYPE *Release)(IDCompositionSurfaceUnknown *);
    HRESULT (STDMETHODCALLTYPE *BeginDraw)(IDCompositionSurfaceUnknown *, const RECT *, REFIID, void **, POINT *);
    HRESULT (STDMETHODCALLTYPE *EndDraw)(IDCompositionSurfaceUnknown *);
    HRESULT (STDMETHODCALLTYPE *SuspendDraw)(IDCompositionSurfaceUnknown *);
    HRESULT (STDMETHODCALLTYPE *ResumeDraw)(IDCompositionSurfaceUnknown *);
    HRESULT (STDMETHODCALLTYPE *Scroll)(IDCompositionSurfaceUnknown *, const RECT *, const RECT *, int, int);
    HRESULT (STDMETHODCALLTYPE *Unknown[99])();
};
static const GUID IID_IDCompositionSurfaceUnknown =
        {0x5680c979, 0x14c8, 0x48b5, {0x8b, 0x92, 0x32, 0x47, 0x37, 0x9f, 0xd9, 0x07}};
#define IDCompositionSurfaceUnknown_Unknown3(iface, width, height) \
    ((iface)->lpVtbl->Unknown[2]((iface), (width), (height)))


#define expect_ref(obj,ref) _expect_ref((IUnknown *)obj, ref, __LINE__)
static void _expect_ref(IUnknown *obj, ULONG ref, int line)
{
    ULONG rc;
    IUnknown_AddRef(obj);
    rc = IUnknown_Release(obj);
    ok_(__FILE__, line)(rc == ref, "expected refcount %ld, got %ld\n", ref, rc);
}

#define check_interface(a, b, c) check_interface_(__LINE__, a, b, c)
static void check_interface_(unsigned int line, void *iface_ptr, REFIID iid, BOOL supported)
{
    IUnknown *iface = iface_ptr;
    HRESULT hr, expected;
    IUnknown *unk;

    expected = supported ? S_OK : E_NOINTERFACE;
    hr = IUnknown_QueryInterface(iface, iid, (void **)&unk);
    ok_(__FILE__, line)(hr == expected, "got hr %#lx, expected %#lx.\n", hr, expected);
    if (SUCCEEDED(hr))
        IUnknown_Release(unk);
}

#define check_inherited_interface(a, b, c) _check_inherited_interface(__LINE__, a, b, c)
static void _check_inherited_interface(unsigned int line, void *iface, REFIID inherited_iid, REFIID iid)
{
    IUnknown *unknown, *unknown2;
    HRESULT hr, hr2;

    hr = IUnknown_QueryInterface((IUnknown *)iface, inherited_iid, (void **)&unknown);
    ok_(__FILE__, line)(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    if (SUCCEEDED(hr))
        IUnknown_Release(unknown);
    hr2 = IUnknown_QueryInterface((IUnknown *)iface, iid, (void **)&unknown2);
    ok_(__FILE__, line)(hr2 == S_OK, "Got unexpected hr %#lx.\n", hr2);
    if (SUCCEEDED(hr2))
        IUnknown_Release(unknown2);
    ok_(__FILE__, line)(unknown2 == unknown, "Interface is not inherited.\n");
}

static HWND create_window(void)
{
    RECT r = {0, 0, 640, 480};

    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW | WS_VISIBLE, FALSE);
    return CreateWindowW(L"static", L"dcomp_test", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0,
            r.right - r.left, r.bottom - r.top, NULL, NULL, NULL, NULL);
}

static IDXGIDevice *create_device(unsigned int flags)
{
    IDXGIDevice *dxgi_device;
    ID3D10Device1 *device;
    HRESULT hr;

    hr = D3D10CreateDevice1(NULL, D3D10_DRIVER_TYPE_HARDWARE, NULL, flags, D3D10_FEATURE_LEVEL_10_0,
            D3D10_1_SDK_VERSION, &device);
    if (SUCCEEDED(hr))
        goto success;
    if (SUCCEEDED(D3D10CreateDevice1(NULL, D3D10_DRIVER_TYPE_WARP, NULL, flags,
            D3D10_FEATURE_LEVEL_10_0, D3D10_1_SDK_VERSION, &device)))
        goto success;
    if (SUCCEEDED(D3D10CreateDevice1(NULL, D3D10_DRIVER_TYPE_REFERENCE, NULL, flags,
            D3D10_FEATURE_LEVEL_10_0, D3D10_1_SDK_VERSION, &device)))
        goto success;

    return NULL;

success:
    hr = ID3D10Device1_QueryInterface(device, &IID_IDXGIDevice, (void **)&dxgi_device);
    ok(SUCCEEDED(hr), "Created device does not implement IDXGIDevice.\n");
    ID3D10Device1_Release(device);
    return dxgi_device;
}

#define get_factory(a, b) get_factory_(__LINE__, a, b)
static void get_factory_(unsigned int line, IDXGIDevice *device, IDXGIFactory **factory)
{
    IDXGIAdapter *adapter;
    HRESULT hr;

    hr = IDXGIDevice_GetAdapter(device, &adapter);
    ok_(__FILE__, line)(hr == S_OK, "Failed to get adapter, hr %#lx.\n", hr);
    hr = IDXGIAdapter_GetParent(adapter, &IID_IDXGIFactory, (void **)factory);
    ok_(__FILE__, line)(hr == S_OK, "Failed to get parent, hr %#lx.\n", hr);
    IDXGIAdapter_Release(adapter);
}

#define create_swapchain(a, b) create_swapchain_(__LINE__, a, b)
static IDXGISwapChain *create_swapchain_(unsigned int line, IDXGIDevice *device, HWND window)
{
    DXGI_SWAP_CHAIN_DESC desc;
    IDXGISwapChain *swapchain;
    IDXGIFactory *factory;
    HRESULT hr;

    desc.BufferDesc.Width = 640;
    desc.BufferDesc.Height = 480;
    desc.BufferDesc.RefreshRate.Numerator = 60;
    desc.BufferDesc.RefreshRate.Denominator = 1;
    desc.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.BufferDesc.ScanlineOrdering = DXGI_MODE_SCANLINE_ORDER_UNSPECIFIED;
    desc.BufferDesc.Scaling = DXGI_MODE_SCALING_UNSPECIFIED;
    desc.SampleDesc.Count = 1;
    desc.SampleDesc.Quality = 0;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 1;
    desc.OutputWindow = window;
    desc.Windowed = TRUE;
    desc.SwapEffect = DXGI_SWAP_EFFECT_SEQUENTIAL;
    desc.Flags = 0;

    get_factory(device, &factory);
    hr = IDXGIFactory_CreateSwapChain(factory, (IUnknown *)device, &desc, &swapchain);
    ok_(__FILE__, line)(hr == S_OK, "Failed to create swapchain, hr %#lx.\n", hr);
    IDXGIFactory_Release(factory);

    return swapchain;
}

/* Based on Wine-Staging patch 0002 by Zhiyi Zhang */
static void test_DCompositionCreateDevice(void)
{
    IDCompositionDevice *dcomp_device;
    IDXGIDevice *dxgi_device;
    ULONG refcount;
    HRESULT hr;

    /* D3D device created without BGRA support */
    if (!(dxgi_device = create_device(0)))
    {
        skip("Failed to create device.\n");
        return;
    }

    hr = pDCompositionCreateDevice(dxgi_device, &IID_IDCompositionDevice, (void **)&dcomp_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    if (SUCCEEDED(hr))
    {
        refcount = IDCompositionDevice_Release(dcomp_device);
        ok(!refcount, "Device has %lu references left.\n", refcount);
    }
    refcount = IDXGIDevice_Release(dxgi_device);
    ok(!refcount, "Device has %lu references left.\n", refcount);

    /* D3D device created with BGRA support */
    if (!(dxgi_device = create_device(D3D10_CREATE_DEVICE_BGRA_SUPPORT)))
    {
        skip("Failed to create device.\n");
        return;
    }

    hr = pDCompositionCreateDevice(dxgi_device, &IID_IDCompositionDevice, (void **)&dcomp_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    if (SUCCEEDED(hr))
    {
        check_interface(dcomp_device, &IID_IDCompositionDevice, TRUE);
        /* Device created from DCompositionCreateDevice() doesn't support IDCompositionDevice2 */
        check_interface(dcomp_device, &IID_IDCompositionDevice2, FALSE);

        refcount = IDCompositionDevice_Release(dcomp_device);
        ok(!refcount, "Device has %lu references left.\n", refcount);
    }

    /* Parameter checks */
    hr = pDCompositionCreateDevice(NULL, &IID_IDCompositionDevice, (void **)&dcomp_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    if (SUCCEEDED(hr))
    {
        refcount = IDCompositionDevice_Release(dcomp_device);
        ok(!refcount, "Device has %lu references left.\n", refcount);
    }

    hr = pDCompositionCreateDevice(dxgi_device, &IID_IDCompositionDevice2, (void **)&dcomp_device);
    ok(hr == E_NOINTERFACE, "Got unexpected hr %#lx.\n", hr);

    hr = pDCompositionCreateDevice(dxgi_device, &IID_IDCompositionDevice, NULL);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);

    refcount = IDXGIDevice_Release(dxgi_device);
    ok(!refcount, "Device has %lu references left.\n", refcount);
}

/* Based on Wine-Staging patch 0004 by Zhiyi Zhang */
static void test_DCompositionCreateDevice2(void)
{
    IDCompositionDesktopDevice *desktop_device;
    IDCompositionDevice2 *dcomp_device2;
    IDCompositionDevice *dcomp_device;
    IDXGIDevice *dxgi_device;
    ULONG refcount;
    HRESULT hr;

    /* D3D device created without BGRA support */
    if (!(dxgi_device = create_device(0)))
    {
        skip("Failed to create device.\n");
        return;
    }

    hr = pDCompositionCreateDevice2((IUnknown *)dxgi_device, &IID_IDCompositionDevice,
            (void **)&dcomp_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    if (SUCCEEDED(hr))
    {
        refcount = IDCompositionDevice_Release(dcomp_device);
        ok(!refcount, "Device has %lu references left.\n", refcount);
    }
    refcount = IDXGIDevice_Release(dxgi_device);
    ok(!refcount, "Device has %lu references left.\n", refcount);

    /* D3D device created with BGRA support */
    if (!(dxgi_device = create_device(D3D10_CREATE_DEVICE_BGRA_SUPPORT)))
    {
        skip("Failed to create device.\n");
        return;
    }

    hr = pDCompositionCreateDevice2((IUnknown *)dxgi_device, &IID_IDCompositionDevice,
            (void **)&dcomp_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    if (SUCCEEDED(hr))
    {
        check_interface(dcomp_device, &IID_IUnknown, TRUE);
        check_interface(dcomp_device, &IID_IDCompositionDevice, TRUE);
        check_interface(dcomp_device, &IID_IDCompositionDevice2, TRUE);
        check_interface(dcomp_device, &IID_IDCompositionDesktopDevice, TRUE);

        refcount = IDCompositionDevice_Release(dcomp_device);
        ok(!refcount, "Device has %lu references left.\n", refcount);
    }

    /* Parameter checks */
    hr = pDCompositionCreateDevice2(NULL, &IID_IDCompositionDevice, (void **)&dcomp_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    if (SUCCEEDED(hr))
    {
        refcount = IDCompositionDevice_Release(dcomp_device);
        ok(!refcount, "Device has %lu references left.\n", refcount);
    }

    /* IDCompositionDevice2 needs to be queried from the device instance */
    hr = pDCompositionCreateDevice2((IUnknown *)dxgi_device, &IID_IDCompositionDevice2,
            (void **)&dcomp_device2);
    ok(hr == E_NOINTERFACE, "Got unexpected hr %#lx.\n", hr);

    hr = pDCompositionCreateDevice2((IUnknown *)dxgi_device, &IID_IDCompositionDesktopDevice,
            (void **)&desktop_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    if (SUCCEEDED(hr))
    {
        refcount = IDCompositionDesktopDevice_Release(desktop_device);
        ok(!refcount, "Device has %lu references left.\n", refcount);
    }

    hr = pDCompositionCreateDevice2((IUnknown *)dxgi_device, &IID_IDCompositionDevice, NULL);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);

    refcount = IDXGIDevice_Release(dxgi_device);
    ok(!refcount, "Device has %lu references left.\n", refcount);
}

static void test_DCompositionCreateDevice3(void)
{
    IDCompositionDevice *dcomp_device;
    IDXGIDevice *dxgi_device;
    ULONG refcount;
    HRESULT hr;

    /* D3D device created without BGRA support */
    if (!(dxgi_device = create_device(0)))
    {
        skip("Failed to create device.\n");
        return;
    }

    hr = pDCompositionCreateDevice3((IUnknown *)dxgi_device, &IID_IDCompositionDevice,
            (void **)&dcomp_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    if (SUCCEEDED(hr))
    {
        refcount = IDCompositionDevice_Release(dcomp_device);
        ok(!refcount, "Device has %lu references left.\n", refcount);
    }
    refcount = IDXGIDevice_Release(dxgi_device);
    ok(!refcount, "Device has %lu references left.\n", refcount);

    /* D3D device created with BGRA support */
    if (!(dxgi_device = create_device(D3D10_CREATE_DEVICE_BGRA_SUPPORT)))
    {
        skip("Failed to create device.\n");
        return;
    }

    hr = pDCompositionCreateDevice3((IUnknown *)dxgi_device, &IID_IDCompositionDevice,
            (void **)&dcomp_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    if (SUCCEEDED(hr))
    {
        /* Interface checks */
        check_interface(dcomp_device, &IID_IUnknown, TRUE);
        check_interface(dcomp_device, &IID_IDCompositionDevice, TRUE);
        check_interface(dcomp_device, &IID_IDCompositionDevice2, TRUE);
        check_interface(dcomp_device, &IID_IDCompositionDesktopDevice, TRUE);

        refcount = IDCompositionDevice_Release(dcomp_device);
        ok(!refcount, "Device has %lu references left.\n", refcount);
    }

    /* Parameter checks */
    hr = pDCompositionCreateDevice3(NULL, &IID_IDCompositionDevice, (void **)&dcomp_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    if (SUCCEEDED(hr))
    {
        refcount = IDCompositionDevice_Release(dcomp_device);
        ok(!refcount, "Device has %lu references left.\n", refcount);
    }

    refcount = IDXGIDevice_Release(dxgi_device);
    ok(!refcount, "Device has %lu references left.\n", refcount);
}

/* The shared visuals of the Windows App Runtime: DCompositionCreateSharedVisualHandle, the private interfaces of the device and its
 * method that opens a handle as a visual or a target (slot 29 of the vtable of IDCompositionDesktopDevice, after the public methods).
 * Observed on Windows 11. */
static void test_shared_visual(void)
{
    static const GUID IID_alias_a = {0xd14b6158, 0xc3fa, 0x4bce, {0x9c, 0x1f, 0xb6, 0x1d, 0x86, 0x65, 0xea, 0xb0}};
    static const GUID IID_alias_b = {0x28d6ad3d, 0xee2a, 0x4bcd, {0x94, 0x19, 0x7d, 0x54, 0x80, 0x04, 0x35, 0xb1}};
    static const GUID IID_visual_private = {0x2c4eef28, 0x1bc0, 0x4736, {0xb7, 0xdd, 0xb6, 0x26, 0x92, 0xf9, 0xbd, 0x67}};
    typedef HRESULT (WINAPI *create_handle_t)(HANDLE *);
    typedef HRESULT (STDMETHODCALLTYPE *open_t)(void *iface, HANDLE handle, REFIID iid, void **out);
    create_handle_t create_handle;
    IDCompositionDesktopDevice *desktop;
    IDCompositionDevice *device;
    IDCompositionVisual *visual;
    IDCompositionTarget *target;
    IUnknown *alias_a, *alias_b;
    HANDLE handle, handle2;
    open_t open;
    void *out;
    HRESULT hr;

    create_handle = (void *)GetProcAddress(GetModuleHandleW(L"dcomp.dll"), "DCompositionCreateSharedVisualHandle");
    if (!create_handle || !pDCompositionCreateDevice3)
    {
        win_skip("DCompositionCreateSharedVisualHandle() or DCompositionCreateDevice3() is unavailable.\n");
        return;
    }

    hr = create_handle(NULL);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);
    handle = NULL;
    hr = create_handle(&handle);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    ok(handle != NULL && handle != INVALID_HANDLE_VALUE, "Got handle %p.\n", handle);
    hr = create_handle(&handle2);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    hr = pDCompositionCreateDevice3(NULL, &IID_IDCompositionDesktopDevice, (void **)&desktop);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    if (FAILED(hr)) goto done;

    /* two other IIDs answer with the very interface of IDCompositionDesktopDevice */
    hr = IDCompositionDesktopDevice_QueryInterface(desktop, &IID_alias_a, (void **)&alias_a);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    ok(alias_a == (IUnknown *)desktop, "Got %p, expected %p.\n", alias_a, desktop);
    if (SUCCEEDED(hr)) IUnknown_Release(alias_a);
    hr = IDCompositionDesktopDevice_QueryInterface(desktop, &IID_alias_b, (void **)&alias_b);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    ok(alias_b == (IUnknown *)desktop, "Got %p, expected %p.\n", alias_b, desktop);
    if (SUCCEEDED(hr)) IUnknown_Release(alias_b);

    /* Private method 46 (one pointer argument: 8 bytes removed on 32-bit Windows 11): stores the id of the newest completed batch of
     * changes in a dword, 0 when nothing was submitted; the second dword of an eight-byte block is not touched. Observed on Windows
     * 11 only: older Windows may not have the method. The NULL pointer is checked on Wine, where it was not measured. */
    {
        typedef HRESULT (STDMETHODCALLTYPE *method46_t)(void *iface, void *completed);
        typedef LONG (WINAPI *rtl_get_version_t)(RTL_OSVERSIONINFOW *);
        HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
        BOOL is_wine = !!GetProcAddress(ntdll, "wine_get_version");
        rtl_get_version_t get_version = (void *)GetProcAddress(ntdll, "RtlGetVersion");
        RTL_OSVERSIONINFOW version = {sizeof(version)};
        method46_t method46 = (*(method46_t **)desktop)[46];
        UINT64 block;

        if (get_version) get_version(&version);
        if (!is_wine && version.dwBuildNumber < 22000)
        {
            win_skip("Private method 46 is only known on Windows 11.\n");
        }
        else
        {
            block = 0xdeadbeef00000000ull;
            hr = method46(desktop, &block);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            /* Windows 11 may read 1 already (Notepad's trace shows 1 before its first Commit; the system compositor's own
             * count, not this device's) */
            ok(block == 0xdeadbeef00000000ull || broken(block == 0xdeadbeef00000001ull), "Got block %#I64x.\n", block);

#ifdef __x86_64__
            /* method 45 (the newest submitted batch; its stack size on i386 is not measured): 0 on a fresh device too; after a
             * Commit that completed, the completed batch is at least 1 and the submitted one is not behind it */
            {
                method46_t method45 = (*(method46_t **)desktop)[45];
                DWORD submitted = 0xdeadbeef, completed = 0xdeadbeef;

                hr = method45(desktop, &submitted);
                ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
                ok(!submitted || broken(submitted == 1), "Got submitted %lu.\n", submitted);

                hr = IDCompositionDesktopDevice_Commit(desktop);
                ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
                hr = IDCompositionDesktopDevice_WaitForCommitCompletion(desktop);
                ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
                hr = method46(desktop, &completed);
                ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
                hr = method45(desktop, &submitted);
                ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
                /* Windows 11 sometimes still reads 0 (two runs out of three) */
                ok(completed >= 1 || broken(!completed), "Got completed %lu.\n", completed);
                ok(submitted >= completed, "Got submitted %lu, completed %lu.\n", submitted, completed);
            }
#endif

            if (is_wine)
            {
                hr = method46(desktop, NULL);
                ok(hr == E_POINTER, "Got unexpected hr %#lx.\n", hr);
            }
        }
    }

    /* The interface {6b556968-...} of the device. Windows 11 answers the query; its slot 8 is not the one the runtime's helper
     * calls there (it removes 12 bytes and returns E_INVALIDARG for an event handle), so the slot is checked on Wine only: it takes
     * the commit completion event, which Commit signals, also when it fails. */
    {
        static const GUID IID_commit = {0x6b556968, 0x2d25, 0x11e2, {0x99, 0xf6, 0x8b, 0xc3, 0x60, 0x88, 0x70, 0x9b}};
        typedef HRESULT (STDMETHODCALLTYPE *set_event_t)(void *iface, HANDLE event, void *arg);
        BOOL is_wine = !!GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version");
        HANDLE event = CreateEventW(NULL, TRUE, FALSE, NULL);
        set_event_t set_event;
        void *commit = NULL;

        hr = IDCompositionDesktopDevice_QueryInterface(desktop, &IID_commit, &commit);
        ok(hr == S_OK || broken(hr == E_NOINTERFACE), "Got unexpected hr %#lx.\n", hr);
        if (hr == S_OK && is_wine)
        {
            IDCompositionTarget *failing_target;
            IDCompositionVisual2 *root;
            HWND window;

            set_event = (*(set_event_t **)commit)[8];
            hr = set_event(commit, event, NULL);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            ok(WaitForSingleObject(event, 0) == WAIT_TIMEOUT, "The event is signaled before a commit.\n");
            hr = IDCompositionDesktopDevice_Commit(desktop);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            ok(WaitForSingleObject(event, 0) == WAIT_OBJECT_0, "The event is not signaled after a commit.\n");
            ResetEvent(event);

            /* a commit that fails (the window of a target is gone) signals it as well */
            window = CreateWindowW(L"static", L"test", WS_POPUP, 0, 0, 1, 1, 0, 0, 0, 0);
            hr = IDCompositionDesktopDevice_CreateVisual(desktop, &root);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            hr = IDCompositionDesktopDevice_CreateTargetForHwnd(desktop, window, TRUE, &failing_target);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            hr = IDCompositionTarget_SetRoot(failing_target, (IDCompositionVisual *)root);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            DestroyWindow(window);
            hr = IDCompositionDesktopDevice_Commit(desktop);
            ok(FAILED(hr), "Got unexpected hr %#lx.\n", hr);
            ok(WaitForSingleObject(event, 0) == WAIT_OBJECT_0, "The event is not signaled after a failed commit.\n");
            ResetEvent(event);
            IDCompositionTarget_SetRoot(failing_target, NULL);
            IDCompositionTarget_Release(failing_target);
            IDCompositionVisual2_Release(root);

            hr = set_event(commit, NULL, NULL);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            IDCompositionDesktopDevice_Commit(desktop);
            ok(WaitForSingleObject(event, 0) == WAIT_TIMEOUT, "The cleared event is signaled.\n");
        }
        if (commit) IUnknown_Release((IUnknown *)commit);
        CloseHandle(event);
    }

    open = (*(open_t **)desktop)[WINE_DCOMP_OPEN_SHARED_OBJECT_SLOT];

    hr = open(desktop, handle, &IID_IDCompositionVisual, (void **)&visual);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    if (SUCCEEDED(hr))
    {
        /* the visuals of the system dcomp answer a private interface: the visual itself, the same pointer as for IUnknown, with its
         * reference count (observed on Windows 11) */
        IUnknown *unknown = NULL;

        out = NULL;
        hr = IDCompositionVisual_QueryInterface(visual, &IID_visual_private, &out);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        ok(out == (void *)visual, "Got %p, expected %p.\n", out, visual);
        if (SUCCEEDED(hr))
        {
            hr = IUnknown_QueryInterface((IUnknown *)out, &IID_IUnknown, (void **)&unknown);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            ok(unknown == (IUnknown *)visual, "Got %p, expected %p.\n", unknown, visual);
            if (SUCCEEDED(hr)) IUnknown_Release(unknown);
            IUnknown_Release((IUnknown *)out);
        }
        IDCompositionVisual_Release(visual);
    }

    /* An object has one visual at a time, on the device that opened it first: another open is E_ACCESSDENIED while it lives, another
     * device stays refused after it is released, and the first device opens it again (Windows 11). The visual is not kept alive,
     * and does not keep the device alive, when nobody holds it (the reference counts are checked on Wine). */
    {
        BOOL is_wine = !!GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version");
        IDCompositionDesktopDevice *desktop2;
        IDCompositionVisual *visual1, *visual2;
        ULONG refcount;

        if (is_wine)
        {
            refcount = IDCompositionDesktopDevice_AddRef(desktop);
            ok(refcount == 2, "Got refcount %lu.\n", refcount);
            IDCompositionDesktopDevice_Release(desktop);
        }

        hr = pDCompositionCreateDevice3(NULL, &IID_IDCompositionDesktopDevice, (void **)&desktop2);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        hr = open(desktop, handle, &IID_IDCompositionVisual, (void **)&visual1);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        visual2 = (void *)0xdeadbeef;
        hr = ((open_t)(*(open_t **)desktop2)[WINE_DCOMP_OPEN_SHARED_OBJECT_SLOT])(desktop2, handle, &IID_IDCompositionVisual, (void **)&visual2);
        ok(hr == E_ACCESSDENIED, "Got unexpected hr %#lx.\n", hr);
        ok(!visual2, "Got %p.\n", visual2);
        if (SUCCEEDED(hr)) IDCompositionVisual_Release(visual2);
        if (visual1) IDCompositionVisual_Release(visual1);
        visual2 = (void *)0xdeadbeef;
        hr = ((open_t)(*(open_t **)desktop2)[WINE_DCOMP_OPEN_SHARED_OBJECT_SLOT])(desktop2, handle, &IID_IDCompositionVisual, (void **)&visual2);
        ok(hr == E_ACCESSDENIED, "Got unexpected hr %#lx.\n", hr);
        if (SUCCEEDED(hr)) IDCompositionVisual_Release(visual2);
        hr = open(desktop, handle, &IID_IDCompositionVisual, (void **)&visual1);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        if (SUCCEEDED(hr)) IDCompositionVisual_Release(visual1);
        /* another device opens another object (an object opens as a target once: handle stays for the target opened below) */
        hr = ((open_t)(*(open_t **)desktop2)[WINE_DCOMP_OPEN_SHARED_OBJECT_SLOT])(desktop2, handle2, &IID_IDCompositionVisual, (void **)&visual2);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        hr = ((open_t)(*(open_t **)desktop2)[WINE_DCOMP_OPEN_SHARED_OBJECT_SLOT])(desktop2, handle2, &IID_IDCompositionTarget, (void **)&target);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        if (SUCCEEDED(hr))
        {
            hr = IDCompositionTarget_SetRoot(target, visual2);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            IDCompositionTarget_SetRoot(target, NULL);
            IDCompositionTarget_Release(target);
        }
        if (visual2 && visual2 != (void *)0xdeadbeef) IDCompositionVisual_Release(visual2);
        refcount = IDCompositionDesktopDevice_Release(desktop2);
        ok(!refcount, "Device 2 has %lu references left.\n", refcount);
        if (is_wine)
        {
            refcount = IDCompositionDesktopDevice_AddRef(desktop);
            ok(refcount == 2, "Got refcount %lu.\n", refcount);
            IDCompositionDesktopDevice_Release(desktop);
        }
    }

    hr = open(desktop, handle, &IID_IDCompositionTarget, (void **)&target);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    if (SUCCEEDED(hr)) IDCompositionTarget_Release(target);

    out = (void *)0xdeadbeef;
    hr = open(desktop, (HANDLE)0x12345678, &IID_IDCompositionVisual, &out);
    ok(FAILED(hr), "Got unexpected hr %#lx.\n", hr);
    ok(!out, "Got %p.\n", out);

    out = (void *)0xdeadbeef;
    hr = open(desktop, handle2, &IID_IDispatch, &out);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);
    ok(!out, "Got %p.\n", out);

    hr = IDCompositionDesktopDevice_QueryInterface(desktop, &IID_IDCompositionDevice, (void **)&device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    if (SUCCEEDED(hr)) IDCompositionDevice_Release(device);
    IDCompositionDesktopDevice_Release(desktop);

done:
    CloseHandle(handle);
    CloseHandle(handle2);
}

/* Based on Wine-Staging patch 0007 by Zhiyi Zhang */
static void test_device_CreateTargetForHwnd(void)
{
    IDCompositionTarget *target, *target2, *target3;
    IDCompositionDesktopDevice *desktop_device;
    IDCompositionDevice *dcomp_device;
    IDXGIDevice *dxgi_device;
    HRESULT hr, hr2, hr3;
    ULONG refcount;
    HWND hwnd;

    if (!(dxgi_device = create_device(D3D10_CREATE_DEVICE_BGRA_SUPPORT)))
    {
        skip("Failed to create device.\n");
        return;
    }

    hwnd = CreateWindowW(L"static", L"test", WS_POPUP, 0, 0, 1, 1, 0, 0, 0, 0);
    ok(!!hwnd, "Failed to create a test window.\n");

    /* Test CreateTargetForHwnd() with IDCompositionDevice */
    hr = pDCompositionCreateDevice(dxgi_device, &IID_IDCompositionDevice, (void **)&dcomp_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    /* Parameter checks */
    hr = IDCompositionDevice_CreateTargetForHwnd(dcomp_device, NULL, FALSE, &target);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);

    hr = IDCompositionDevice_CreateTargetForHwnd(dcomp_device, GetDesktopWindow(), FALSE, &target);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);

    hr = IDCompositionDevice_CreateTargetForHwnd(dcomp_device, hwnd, FALSE, &target);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    hr2 = IDCompositionDevice_CreateTargetForHwnd(dcomp_device, hwnd, TRUE, &target2);
    ok(hr2 == S_OK, "Got unexpected hr %#lx.\n", hr2);

    hr3 = IDCompositionDevice_CreateTargetForHwnd(dcomp_device, hwnd, FALSE, &target3);
    ok(hr3 == DCOMPOSITION_ERROR_WINDOW_ALREADY_COMPOSED, "Got unexpected hr %#lx.\n", hr3);

    hr3 = IDCompositionDevice_CreateTargetForHwnd(dcomp_device, hwnd, TRUE, &target3);
    ok(hr3 == DCOMPOSITION_ERROR_WINDOW_ALREADY_COMPOSED, "Got unexpected hr %#lx.\n", hr3);

    if (SUCCEEDED(hr))
        IDCompositionTarget_Release(target);
    if (SUCCEEDED(hr2))
        IDCompositionTarget_Release(target2);

    hr = IDCompositionDevice_CreateTargetForHwnd(dcomp_device, hwnd, FALSE, NULL);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);

    refcount = IDCompositionDevice_Release(dcomp_device);
    ok(!refcount, "Device has %lu references left.\n", refcount);

    /* Test CreateTargetForHwnd() with IDCompositionDesktopDevice */
    hr = pDCompositionCreateDevice2((IUnknown *)dxgi_device, &IID_IDCompositionDesktopDevice,
            (void **)&desktop_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    /* Parameter checks */
    hr = IDCompositionDesktopDevice_CreateTargetForHwnd(desktop_device, NULL, FALSE, &target);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);

    hr = IDCompositionDesktopDevice_CreateTargetForHwnd(desktop_device, hwnd, FALSE, &target);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    if (SUCCEEDED(hr))
        IDCompositionTarget_Release(target);

    hr = IDCompositionDesktopDevice_CreateTargetForHwnd(desktop_device, hwnd, TRUE, &target);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    if (SUCCEEDED(hr))
        IDCompositionTarget_Release(target);

    hr = IDCompositionDesktopDevice_CreateTargetForHwnd(desktop_device, hwnd, FALSE, NULL);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);

    refcount = IDCompositionDesktopDevice_Release(desktop_device);
    ok(!refcount, "Device has %lu references left.\n", refcount);

    DestroyWindow(hwnd);
    refcount = IDXGIDevice_Release(dxgi_device);
    ok(!refcount, "Device has %lu references left.\n", refcount);
}

/* Based on Wine-Staging patch 0009 by Zhiyi Zhang */
static void test_device_CreateVisual(void)
{
    IDCompositionDesktopDevice *desktop_device;
    IDCompositionDevice *dcomp_device;
    IDCompositionVisual2 *visual2;
    IDCompositionVisual *visual;
    IDXGIDevice *dxgi_device;
    ULONG refcount;
    HRESULT hr;

    if (!(dxgi_device = create_device(D3D10_CREATE_DEVICE_BGRA_SUPPORT)))
    {
        skip("Failed to create device.\n");
        return;
    }

    /* Test CreateVisual() with IDCompositionDevice */
    hr = pDCompositionCreateDevice(dxgi_device, &IID_IDCompositionDevice, (void **)&dcomp_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    /* Parameter checks */
    hr = IDCompositionDevice_CreateVisual(dcomp_device, NULL);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);

    hr = IDCompositionDevice_CreateVisual(dcomp_device, &visual);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    if (SUCCEEDED(hr))
    {
        /* IDCompositionVisual objects created from a device from DCompositionCreateDevice() doesn't
         * support IDCompositionVisual2 */
        hr = IDCompositionVisual_QueryInterface(visual, &IID_IDCompositionVisual2, (void **)&visual2);
        ok(hr == E_NOINTERFACE, "Got unexpected hr %#lx.\n", hr);
        IDCompositionVisual_Release(visual);
    }

    refcount = IDCompositionDevice_Release(dcomp_device);
    ok(!refcount, "Device has %lu references left.\n", refcount);

    /* Test CreateVisual() with IDCompositionDesktopDevice */
    hr = pDCompositionCreateDevice2((IUnknown *)dxgi_device, &IID_IDCompositionDesktopDevice,
            (void **)&desktop_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    /* Parameter checks */
    hr = IDCompositionDesktopDevice_CreateVisual(desktop_device, NULL);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);

    hr = IDCompositionDesktopDevice_CreateVisual(desktop_device, &visual2);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    if (SUCCEEDED(hr))
    {
        hr = IDCompositionVisual2_QueryInterface(visual2, &IID_IDCompositionVisual, (void **)&visual);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        if (SUCCEEDED(hr))
            IDCompositionVisual_Release(visual);
        IDCompositionVisual2_Release(visual2);
    }

    refcount = IDCompositionDesktopDevice_Release(desktop_device);
    ok(!refcount, "Device has %lu references left.\n", refcount);

    refcount = IDXGIDevice_Release(dxgi_device);
    ok(!refcount, "Device has %lu references left.\n", refcount);
}

static void test_device_CreateSurfaceFactory(void)
{
    IDCompositionSurfaceFactory *surface_factory;
    IDCompositionDevice2 *dcomp_device2;
    IDCompositionDevice *dcomp_device;
    IDXGIDevice *dxgi_device;
    ID2D1Device *d2d_device;
    ULONG refcount;
    HRESULT hr;

    if (!(dxgi_device = create_device(D3D10_CREATE_DEVICE_BGRA_SUPPORT)))
    {
        skip("Failed to create device.\n");
        return;
    }

    hr = pDCompositionCreateDevice2((IUnknown *)dxgi_device, &IID_IDCompositionDevice,
            (void **)&dcomp_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDevice_QueryInterface(dcomp_device, &IID_IDCompositionDevice2, (void *)&dcomp_device2);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    /* NULL rendering device pointer */
    hr = IDCompositionDevice2_CreateSurfaceFactory(dcomp_device2, NULL, &surface_factory);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);

    /* Rendering device pointer is not an IDXGIDevice, ID3D11Device or ID2D1Device */
    hr = IDCompositionDevice2_CreateSurfaceFactory(dcomp_device2, (IUnknown *)dcomp_device, &surface_factory);
    ok(hr == E_NOINTERFACE, "Got unexpected hr %#lx.\n", hr);

    /* Rendering device pointer is an IDXGIDevice */
    hr = IDCompositionDevice2_CreateSurfaceFactory(dcomp_device2, (IUnknown *)dxgi_device, &surface_factory);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    if (hr == S_OK)
        IDCompositionSurfaceFactory_Release(surface_factory);

    /* Rendering device pointer is an ID2D1Device */
    hr = D2D1CreateDevice(dxgi_device, NULL, &d2d_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDevice2_CreateSurfaceFactory(dcomp_device2, (IUnknown *)d2d_device, &surface_factory);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    if (hr == S_OK)
        IDCompositionSurfaceFactory_Release(surface_factory);
    ID2D1Device_Release(d2d_device);

    IDCompositionDevice2_Release(dcomp_device2);
    IDCompositionDevice_Release(dcomp_device);
    refcount = IDXGIDevice_Release(dxgi_device);
    ok(!refcount, "Device has %lu references left.\n", refcount);
}

static void test_surface_factory_CreateSurface(void)
{
    IDCompositionSurfaceFactory *surface_factories[2];
    IDCompositionDevice2 *dcomp_device2;
    IDCompositionDevice *dcomp_device;
    IDCompositionSurface *surface;
    IDXGIDevice *dxgi_device;
    ID2D1Device *d2d_device;
    ULONG refcount;
    unsigned int i, j;
    HRESULT hr;

    static const struct
    {
        UINT width;
        UINT height;
        DXGI_FORMAT pixel_format;
        DXGI_ALPHA_MODE alpha_mode;
        HRESULT hr;
    }
    tests[] =
    {
        /* Invalid width */
        {0, 1, DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_ALPHA_MODE_IGNORE, E_INVALIDARG},
        /* Invalid height */
        {1, 0, DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_ALPHA_MODE_IGNORE, E_INVALIDARG},
        /* Invalid pixel format */
        {1, 1, DXGI_FORMAT_UNKNOWN, DXGI_ALPHA_MODE_IGNORE, E_INVALIDARG},
        /* Invalid alpha mode */
        {1, 1, DXGI_FORMAT_UNKNOWN, DXGI_ALPHA_MODE_STRAIGHT, E_INVALIDARG},
        /* Valid pixel formats */
        {1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_IGNORE, S_OK},
        {1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_ALPHA_MODE_IGNORE, S_OK},
        {1, 1, DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_ALPHA_MODE_IGNORE, S_OK},
        /* Valid alpha modes */
        {1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_UNSPECIFIED, S_OK},
        {1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED, S_OK},
        {1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_IGNORE, S_OK},
    };

    if (!(dxgi_device = create_device(D3D10_CREATE_DEVICE_BGRA_SUPPORT)))
    {
        skip("Failed to create device.\n");
        return;
    }

    hr = pDCompositionCreateDevice2((IUnknown *)dxgi_device, &IID_IDCompositionDevice,
            (void **)&dcomp_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDevice_QueryInterface(dcomp_device, &IID_IDCompositionDevice2, (void *)&dcomp_device2);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    /* Rendering device pointer is an IDXGIDevice */
    hr = IDCompositionDevice2_CreateSurfaceFactory(dcomp_device2, (IUnknown *)dxgi_device, &surface_factories[0]);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    /* Rendering device pointer is an ID2D1Device */
    hr = D2D1CreateDevice(dxgi_device, NULL, &d2d_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDevice2_CreateSurfaceFactory(dcomp_device2, (IUnknown *)d2d_device, &surface_factories[1]);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    ID2D1Device_Release(d2d_device);

    for (i = 0; i < ARRAY_SIZE(surface_factories); i++)
    {
        winetest_push_context("%d", i);

        for (j = 0; j < ARRAY_SIZE(tests); j++)
        {
            winetest_push_context("%d", j);

            hr = IDCompositionSurfaceFactory_CreateSurface(surface_factories[i], tests[j].width,
                    tests[j].height, tests[j].pixel_format, tests[j].alpha_mode, &surface);
            ok(hr == tests[j].hr, "Got unexpected hr %#lx.\n", hr);
            if (hr == S_OK)
                IDCompositionSurface_Release(surface);
            winetest_pop_context();
        }

        IDCompositionSurfaceFactory_Release(surface_factories[i]);
        winetest_pop_context();
    }

    IDCompositionDevice2_Release(dcomp_device2);
    IDCompositionDevice_Release(dcomp_device);
    refcount = IDXGIDevice_Release(dxgi_device);
    ok(!refcount, "Device has %lu references left.\n", refcount);
}

/* Based on Wine-Staging patch 0064 by Zhiyi Zhang */
static void test_surface_interface(void)
{
    static const unsigned int width = 640, height = 480;
    IDCompositionSurfaceFactory *surface_factory;
    IDCompositionSurfaceUnknown *surface_unknown;
    IDCompositionDevice2 *dcomp_device2;
    IDCompositionDevice *dcomp_device;
    IDCompositionSurface *surface;
    IDXGISurface *dxgi_surface;
    IDXGIDevice *dxgi_device;
    ULONG refcount;
    POINT offset;
    HRESULT hr;
    RECT rect;

    /* IDCompositionSurfaceUnknown is undocumented and its layout changed on current Windows builds (the call below
     * crashes on Windows 11 build 26300): only Wine implements the layout from Wine-Staging patch 0063. */
    if (!GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version"))
    {
        skip("IDCompositionSurfaceUnknown layout is not stable across Windows builds.\n");
        return;
    }

    if (!(dxgi_device = create_device(D3D10_CREATE_DEVICE_BGRA_SUPPORT)))
    {
        skip("Failed to create device.\n");
        return;
    }

    hr = pDCompositionCreateDevice2((IUnknown *)dxgi_device, &IID_IDCompositionDevice,
            (void **)&dcomp_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDevice_QueryInterface(dcomp_device, &IID_IDCompositionDevice2, (void *)&dcomp_device2);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDevice2_CreateSurfaceFactory(dcomp_device2, (IUnknown *)dxgi_device, &surface_factory);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionSurfaceFactory_CreateSurface(surface_factory, width, height,
            DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_IGNORE, &surface);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    check_interface(surface, &IID_IDCompositionSurface, TRUE);
    check_interface(surface, &IID_IDCompositionSurfaceUnknown, TRUE);
    check_inherited_interface(surface, &IID_IDCompositionSurfaceUnknown, &IID_IDCompositionSurface);

    /* Test IDCompositionSurfaceUnknown. */
    hr = IDCompositionSurface_QueryInterface(surface, &IID_IDCompositionSurfaceUnknown,
            (void **)&surface_unknown);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    /* Test IDCompositionSurfaceUnknown::Unknown3. */
    hr = IDCompositionSurfaceUnknown_Unknown3(surface_unknown, 0, 0);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);

    hr = IDCompositionSurfaceUnknown_Unknown3(surface_unknown, 0, 1);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionSurfaceUnknown_Unknown3(surface_unknown, 1, 0);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionSurfaceUnknown_Unknown3(surface_unknown, 1, 1);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    /* Test resize while a draw is active. */
    SetRect(&rect, 0, 0, 1, 1);
    hr = IDCompositionSurface_BeginDraw(surface, &rect, &IID_IDXGISurface, (void **)&dxgi_surface,
            &offset);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionSurfaceUnknown_Unknown3(surface_unknown, 2, 2);
    ok(hr == DCOMPOSITION_ERROR_SURFACE_BEING_RENDERED, "Got unexpected hr %#lx.\n", hr);
    IDXGISurface_Release(dxgi_surface);
    hr = IDCompositionSurface_EndDraw(surface);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    /* Unknown3 resizes the physical surface and invalidates the old bounds. */
    hr = IDCompositionSurfaceUnknown_Unknown3(surface_unknown, 100, 100);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    SetRect(&rect, 0, 0, 100, 101);
    hr = IDCompositionSurface_BeginDraw(surface, &rect, &IID_IDXGISurface, (void **)&dxgi_surface,
            &offset);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);

    IUnknown_Release((IUnknown *)surface_unknown);
    IDCompositionSurface_Release(surface);
    IDCompositionSurfaceFactory_Release(surface_factory);
    IDCompositionDevice2_Release(dcomp_device2);
    IDCompositionDevice_Release(dcomp_device);
    refcount = IDXGIDevice_Release(dxgi_device);
    ok(!refcount, "Device has %lu references left.\n", refcount);
}

static void test_surface_begin_end_Draw(void)
{
    static const unsigned int width = 640, height = 480;
    IDCompositionSurfaceFactory *surface_factories[2];
    IDXGISurface *dxgi_surface, *dxgi_surface2;
    IDCompositionSurface *surface = NULL, *surface2 = NULL;
    ID2D1DeviceContext *d2d_device_context;
    IDCompositionDevice2 *dcomp_device2;
    IDCompositionDevice *dcomp_device;
    ID3D10Texture2D *d3d10_texture;
    ID3D11Texture2D *d3d11_texture;
    IDXGIDevice *dxgi_device;
    ID2D1Device *d2d_device;
    DXGI_SURFACE_DESC dxgi_surface_desc;
    D3D11_TEXTURE2D_DESC d3d11_texture_desc;
    D3D10_TEXTURE2D_DESC d3d10_texture_desc;
    unsigned int i, j;
    ULONG refcount;
    POINT offset;
    HRESULT hr;
    RECT rect;

    static const struct
    {
        DXGI_FORMAT pixel_format;
        DXGI_ALPHA_MODE alpha_mode;
    }
    formats[] =
    {
        {DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_IGNORE},
        {DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED},
        {DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_ALPHA_MODE_IGNORE},
        {DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED},
        {DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_ALPHA_MODE_IGNORE},
        {DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_ALPHA_MODE_PREMULTIPLIED},
    };

    if (!(dxgi_device = create_device(D3D10_CREATE_DEVICE_BGRA_SUPPORT)))
    {
        skip("Failed to create device.\n");
        return;
    }

    hr = pDCompositionCreateDevice2((IUnknown *)dxgi_device, &IID_IDCompositionDevice,
            (void **)&dcomp_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDevice_QueryInterface(dcomp_device, &IID_IDCompositionDevice2, (void *)&dcomp_device2);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    /* Rendering device pointer is an IDXGIDevice */
    hr = IDCompositionDevice2_CreateSurfaceFactory(dcomp_device2, (IUnknown *)dxgi_device, &surface_factories[0]);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    /* Rendering device pointer is an ID2D1Device */
    hr = D2D1CreateDevice(dxgi_device, NULL, &d2d_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDevice2_CreateSurfaceFactory(dcomp_device2, (IUnknown *)d2d_device, &surface_factories[1]);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    ID2D1Device_Release(d2d_device);

    for (i = 0; i < ARRAY_SIZE(surface_factories); i++)
    {
        winetest_push_context("%d", i);

        for (j = 0; j < ARRAY_SIZE(formats); j++)
        {
            winetest_push_context("%d", j);

            hr = IDCompositionSurfaceFactory_CreateSurface(surface_factories[i], width, height,
                    formats[j].pixel_format, formats[j].alpha_mode, &surface);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            if (hr != S_OK)
            {
                winetest_pop_context();
                continue;
            }

            hr = IDCompositionSurfaceFactory_CreateSurface(surface_factories[i], width, height,
                    formats[j].pixel_format, formats[j].alpha_mode, &surface2);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

            /* Width out of range */
            SetRect(&rect, 0, 0, width + 1, height);
            hr = IDCompositionSurface_BeginDraw(surface, &rect, &IID_IDXGISurface,
                    (void **)&dxgi_surface, &offset);
            ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);

            /* Height out of range */
            SetRect(&rect, 0, 0, width, height + 1);
            hr = IDCompositionSurface_BeginDraw(surface, &rect, &IID_IDXGISurface,
                    (void **)&dxgi_surface, &offset);
            ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);

            /* Not full width for the first BeginDraw() */
            SetRect(&rect, 0, 0, width - 1, height);
            hr = IDCompositionSurface_BeginDraw(surface, &rect, &IID_IDXGISurface,
                    (void **)&dxgi_surface, &offset);
            ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);

            /* Not full height for the first BeginDraw() */
            SetRect(&rect, 0, 0, width, height - 1);
            hr = IDCompositionSurface_BeginDraw(surface, &rect, &IID_IDXGISurface,
                    (void **)&dxgi_surface, &offset);
            ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);

            /* NULL object pointer */
            SetRect(&rect, 0, 0, width, height);
            hr = IDCompositionSurface_BeginDraw(surface, &rect, &IID_IDXGISurface, NULL, &offset);
            ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);

            /* NULL offset pointer */
            hr = IDCompositionSurface_BeginDraw(surface, &rect, &IID_IDXGISurface,
                    (void **)&dxgi_surface, NULL);
            ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);

            /* Normal call with NULL rect pointer */
            dxgi_surface = NULL;
            hr = IDCompositionSurface_BeginDraw(surface, NULL, &IID_IDXGISurface,
                    (void **)&dxgi_surface, &offset);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            if (hr == S_OK)
            {
                hr = IDXGISurface_GetDesc(dxgi_surface, &dxgi_surface_desc);
                ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
                ok(dxgi_surface_desc.Width >= width, "Got width %d < %d.\n",
                        dxgi_surface_desc.Width, width);
                ok(dxgi_surface_desc.Height >= height, "Got height %d < %d.\n",
                        dxgi_surface_desc.Height, height);
                ok(dxgi_surface_desc.Format == formats[j].pixel_format, "Expected format %d, got %d.\n",
                        formats[j].pixel_format, dxgi_surface_desc.Format);
                ok(dxgi_surface_desc.SampleDesc.Count == 1, "Got unexpected sample count %d.\n",
                        dxgi_surface_desc.SampleDesc.Count);
                ok(dxgi_surface_desc.SampleDesc.Quality == 0, "Got unexpected sample quality %d.\n",
                        dxgi_surface_desc.SampleDesc.Quality);
            }

            /* Second BeginDraw() for the same surface without EndDraw(). This is supposed to fail
             * according to MSDN */
            hr = IDCompositionSurface_BeginDraw(surface, NULL, &IID_IDXGISurface,
                    (void **)&dxgi_surface2, &offset);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            if (hr == S_OK)
            {
                ok(dxgi_surface2 == dxgi_surface, "Got unexpected surface.\n");
                IDXGISurface_Release(dxgi_surface2);
            }

            /* Second BeginDraw() for the same surface without EndDraw() with a different rectangle.
             * This is supposed to fail according to MSDN */
            SetRect(&rect, 10, 10, width, height);
            hr = IDCompositionSurface_BeginDraw(surface, &rect, &IID_IDXGISurface,
                    (void **)&dxgi_surface2, &offset);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            if (hr == S_OK)
            {
                ok(dxgi_surface2 == dxgi_surface, "Got unexpected surface.\n");
                IDXGISurface_Release(dxgi_surface2);
            }

            if (dxgi_surface)
                IDXGISurface_Release(dxgi_surface);

            /* Second BeginDraw() for the another surface without EndDraw() */
            hr = IDCompositionSurface_BeginDraw(surface2, &rect, &IID_IDXGISurface,
                    (void **)&dxgi_surface2, &offset);
            ok(hr == DCOMPOSITION_ERROR_SURFACE_BEING_RENDERED, "Got unexpected hr %#lx.\n", hr);
            if (hr == S_OK)
                IDXGISurface_Release(dxgi_surface2);

            hr = IDCompositionSurface_EndDraw(surface);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

            /* Second BeginDraw() for the same surface with overlapping rectangles */
            dxgi_surface = NULL;
            SetRect(&rect, 0, 0, 100, 100);
            hr = IDCompositionSurface_BeginDraw(surface, &rect, &IID_IDXGISurface,
                    (void **)&dxgi_surface, &offset);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

            SetRect(&rect, 50, 50, 150, 150);
            hr = IDCompositionSurface_BeginDraw(surface, &rect, &IID_IDXGISurface,
                    (void **)&dxgi_surface2, &offset);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            if (hr == S_OK)
            {
                ok(dxgi_surface2 == dxgi_surface, "Got unexpected surface.\n");
                IDXGISurface_Release(dxgi_surface2);
            }

            if (dxgi_surface)
                IDXGISurface_Release(dxgi_surface);

            hr = IDCompositionSurface_EndDraw(surface);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

            /* Normal call with IID_ID3D10Texture2D */
            hr = IDCompositionSurface_BeginDraw(surface, &rect, &IID_ID3D10Texture2D,
                    (void **)&d3d10_texture, &offset);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            if (hr == S_OK)
            {
                ID3D10Texture2D_GetDesc(d3d10_texture, &d3d10_texture_desc);

                ok(d3d10_texture_desc.Width >= width, "Got width %d < %d.\n",
                        d3d10_texture_desc.Width, width);
                ok(d3d10_texture_desc.Height >= height, "Got height %d < %d.\n",
                        d3d10_texture_desc.Height, height);
                ok(d3d10_texture_desc.MipLevels == 1, "Got mipmap levels %d.\n",
                        d3d10_texture_desc.MipLevels);
                ok(d3d10_texture_desc.ArraySize == 1, "Got array size %d.\n",
                        d3d10_texture_desc.ArraySize);
                ok(d3d10_texture_desc.Format == formats[j].pixel_format,
                        "Expected format %d, got %d.\n", formats[j].pixel_format,
                        d3d10_texture_desc.Format);
                ok(d3d10_texture_desc.SampleDesc.Count == 1, "Got sample count %d.\n",
                        d3d10_texture_desc.SampleDesc.Count);
                ok(d3d10_texture_desc.SampleDesc.Quality == 0, "Got sample quality %d.\n",
                        d3d10_texture_desc.SampleDesc.Quality);
                ok(d3d10_texture_desc.Usage == D3D10_USAGE_DEFAULT, "Got usage %d.\n",
                        d3d10_texture_desc.Usage);
                ok(d3d10_texture_desc.BindFlags == D3D10_BIND_RENDER_TARGET,
                        "Got bind flags %#x.\n", d3d10_texture_desc.BindFlags);
                ok(d3d10_texture_desc.CPUAccessFlags == 0, "Got CPU access flags %#x.\n",
                        d3d10_texture_desc.CPUAccessFlags);
                if (formats[j].pixel_format == DXGI_FORMAT_B8G8R8A8_UNORM)
                    ok(d3d10_texture_desc.MiscFlags == D3D10_RESOURCE_MISC_GDI_COMPATIBLE,
                            "Got misc flags %#x.\n", d3d10_texture_desc.MiscFlags);
                else
                    ok(d3d10_texture_desc.MiscFlags == 0, "Got misc flags %#x.\n",
                            d3d10_texture_desc.MiscFlags);

                ID3D10Texture2D_Release(d3d10_texture);
                hr = IDCompositionSurface_EndDraw(surface);
                ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            }

            /* Normal call with IID_ID3D11Texture2D */
            hr = IDCompositionSurface_BeginDraw(surface, &rect, &IID_ID3D11Texture2D,
                    (void **)&d3d11_texture, &offset);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            if (hr == S_OK)
            {
                ID3D11Texture2D_GetDesc(d3d11_texture, &d3d11_texture_desc);

                ok(d3d11_texture_desc.Width >= width, "Got width %d < %d.\n",
                        d3d11_texture_desc.Width, width);
                ok(d3d11_texture_desc.Height >= height, "Got height %d < %d.\n",
                        d3d11_texture_desc.Height, height);
                ok(d3d11_texture_desc.MipLevels == 1, "Got mipmap levels %d.\n",
                        d3d11_texture_desc.MipLevels);
                ok(d3d11_texture_desc.ArraySize == 1, "Got array size %d.\n",
                        d3d11_texture_desc.ArraySize);
                ok(d3d11_texture_desc.Format == formats[j].pixel_format,
                        "Expected format %d, got %d.\n", formats[j].pixel_format,
                        d3d11_texture_desc.Format);
                ok(d3d11_texture_desc.SampleDesc.Count == 1, "Got sample count %d.\n",
                        d3d11_texture_desc.SampleDesc.Count);
                ok(d3d11_texture_desc.SampleDesc.Quality == 0, "Got sample quality %d.\n",
                        d3d11_texture_desc.SampleDesc.Quality);
                ok(d3d11_texture_desc.Usage == D3D11_USAGE_DEFAULT, "Got usage %d.\n",
                        d3d11_texture_desc.Usage);
                ok(d3d11_texture_desc.BindFlags == D3D11_BIND_RENDER_TARGET,
                        "Got bind flags %#x.\n", d3d11_texture_desc.BindFlags);
                ok(d3d11_texture_desc.CPUAccessFlags == 0, "Got CPU access flags %#x.\n",
                        d3d11_texture_desc.CPUAccessFlags);
                if (formats[j].pixel_format == DXGI_FORMAT_B8G8R8A8_UNORM)
                    /* native Windows returns GDI_COMPATIBLE | SHARED_NTHANDLE */
                    todo_wine(d3d11_texture_desc.MiscFlags == (D3D11_RESOURCE_MISC_GDI_COMPATIBLE |
                                    D3D11_RESOURCE_MISC_SHARED_NTHANDLE),
                            "Got misc flags %#x.\n", d3d11_texture_desc.MiscFlags);
                else
                    /* native Windows returns SHARED_NTHANDLE */
                    todo_wine(d3d11_texture_desc.MiscFlags == D3D11_RESOURCE_MISC_SHARED_NTHANDLE,
                            "Got misc flags %#x.\n", d3d11_texture_desc.MiscFlags);

                ID3D11Texture2D_Release(d3d11_texture);
                hr = IDCompositionSurface_EndDraw(surface);
                ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            }

            /* Normal call with ID2D1DeviceContext */
            hr = IDCompositionSurface_BeginDraw(surface, &rect, &IID_ID2D1DeviceContext,
                    (void **)&d2d_device_context, &offset);
            if (i == 0)
            {
                ok(hr == E_NOINTERFACE, "Got unexpected hr %#lx.\n", hr);
            }
            else
            {
                ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
                if (hr == S_OK)
                {
                    ID2D1DeviceContext_Release(d2d_device_context);
                    hr = IDCompositionSurface_EndDraw(surface);
                    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
                }
            }

            /* Call EndDraw() without BeginDraw() */
            hr = IDCompositionSurface_EndDraw(surface);
            ok(hr == DCOMPOSITION_ERROR_SURFACE_NOT_BEING_RENDERED, "Got unexpected hr %#lx.\n", hr);

            /* Call EndDraw() twice after BeginDraw() twice for the same surface */
            hr = IDCompositionSurface_BeginDraw(surface, NULL, &IID_IDXGISurface,
                    (void **)&dxgi_surface, &offset);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            if (hr == S_OK)
            {
                hr = IDCompositionSurface_BeginDraw(surface, NULL, &IID_IDXGISurface,
                        (void **)&dxgi_surface2, &offset);
                ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
                IDXGISurface_Release(dxgi_surface2);
                IDXGISurface_Release(dxgi_surface);
                hr = IDCompositionSurface_EndDraw(surface);
                ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
                hr = IDCompositionSurface_EndDraw(surface);
                ok(hr == DCOMPOSITION_ERROR_SURFACE_NOT_BEING_RENDERED, "Got unexpected hr %#lx.\n", hr);
            }

            IDCompositionSurface_Release(surface2);
            IDCompositionSurface_Release(surface);
            winetest_pop_context();
        }

        IDCompositionSurfaceFactory_Release(surface_factories[i]);
        winetest_pop_context();
    }

    IDCompositionDevice2_Release(dcomp_device2);
    IDCompositionDevice_Release(dcomp_device);
    refcount = IDXGIDevice_Release(dxgi_device);
    ok(!refcount, "Device has %lu references left.\n", refcount);
}

#define expect_rendered_color(a, b, c, d) _expect_rendered_color(__LINE__, a, b, c, d)
static void _expect_rendered_color(int line, HWND hwnd, int x, int y, COLORREF expected_color)
{
    COLORREF color = CLR_INVALID;
    DWORD start = GetTickCount();
    HDC hdc;
    POINT point;

    /* DWM composites the surface to the screen, not to the window DC, so read the screen DC at the
     * window's client position converted to screen coordinates. */
    point.x = x;
    point.y = y;
    ClientToScreen(hwnd, &point);
    hdc = GetDC(NULL);
    while (GetTickCount() - start < 1000)
    {
        color = GetPixel(hdc, point.x, point.y);
        if (color == expected_color)
            break;
        Sleep(20);
    }
    ReleaseDC(NULL, hdc);
    ok_(__FILE__, line)(color == expected_color, "Expected color %#06lx at (%d, %d), got %#06lx.\n",
            expected_color, x, y, color);
}

/* BeginDraw(rect), ClearRenderTargetView of the whole texture handed out, EndDraw */
static void render_surface_rect_color(ID3D11Device *d3d11_device, IDCompositionSurface *surface, const RECT *rect,
        float r, float g, float b)
{
    ID3D11DeviceContext *context;
    ID3D11RenderTargetView *rtv;
    ID3D11Texture2D *texture;
    D3D11_RENDER_TARGET_VIEW_DESC rtv_desc;
    D3D11_TEXTURE2D_DESC texture_desc;
    float clear_color[4];
    POINT offset;
    HRESULT hr;

    hr = IDCompositionSurface_BeginDraw(surface, rect, &IID_ID3D11Texture2D,
            (void **)&texture, &offset);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    if (FAILED(hr))
        return;

    ID3D11Texture2D_GetDesc(texture, &texture_desc);
    rtv_desc.Format = texture_desc.Format;
    rtv_desc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
    rtv_desc.Texture2D.MipSlice = 0;
    hr = ID3D11Device_CreateRenderTargetView(d3d11_device, (ID3D11Resource *)texture,
            &rtv_desc, &rtv);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    if (SUCCEEDED(hr))
    {
        ID3D11Device_GetImmediateContext(d3d11_device, &context);
        clear_color[0] = r;
        clear_color[1] = g;
        clear_color[2] = b;
        clear_color[3] = 1.0f;
        ID3D11DeviceContext_ClearRenderTargetView(context, rtv, clear_color);
        ID3D11DeviceContext_Release(context);
        ID3D11RenderTargetView_Release(rtv);
    }
    ID3D11Texture2D_Release(texture);
    hr = IDCompositionSurface_EndDraw(surface);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
}

static void render_surface_color(ID3D11Device *d3d11_device, IDCompositionSurface *surface,
        float r, float g, float b)
{
    render_surface_rect_color(d3d11_device, surface, NULL, r, g, b);
}

static void test_surface_suspend_scroll_virtual(void)
{
    IDCompositionVirtualSurface *virtual_surface = NULL;
    IDCompositionDevice2 *device2;
    IDCompositionDevice *device;
    IDCompositionSurface *surface, *surface2;
    IDXGIDevice *dxgi_device;
    ID3D11Texture2D *texture;
    POINT offset;
    RECT rect;
    HRESULT hr;

    if (!(dxgi_device = create_device(D3D10_CREATE_DEVICE_BGRA_SUPPORT)))
    {
        skip("Failed to create device.\n");
        return;
    }
    hr = pDCompositionCreateDevice2((IUnknown *)dxgi_device, &IID_IDCompositionDevice,
            (void **)&device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    if (FAILED(hr))
    {
        IDXGIDevice_Release(dxgi_device);
        return;
    }
    hr = IDCompositionDevice_QueryInterface(device, &IID_IDCompositionDevice2, (void **)&device2);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    if (FAILED(hr))
    {
        IDCompositionDevice_Release(device);
        IDXGIDevice_Release(dxgi_device);
        return;
    }

    /* the first device interface makes surfaces too; a surface is not a swap chain (a caller asks to tell them apart) */
    hr = IDCompositionDevice_CreateSurface(device, 32, 32, DXGI_FORMAT_B8G8R8A8_UNORM,
            DXGI_ALPHA_MODE_PREMULTIPLIED, &surface);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    if (SUCCEEDED(hr))
    {
        IUnknown *unk = (IUnknown *)0xdeadbeef;

        hr = IDCompositionSurface_QueryInterface(surface, &IID_IDXGISwapChain1, (void **)&unk);
        ok(hr == E_NOINTERFACE, "Got unexpected hr %#lx.\n", hr);
        ok(!unk, "Got unexpected pointer %p.\n", unk);
        IDCompositionSurface_Release(surface);
    }

    hr = IDCompositionDevice2_CreateSurface(device2, 32, 32, DXGI_FORMAT_B8G8R8A8_UNORM,
            DXGI_ALPHA_MODE_PREMULTIPLIED, &surface);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDevice2_CreateSurface(device2, 32, 32, DXGI_FORMAT_B8G8R8A8_UNORM,
            DXGI_ALPHA_MODE_PREMULTIPLIED, &surface2);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    if (surface && surface2)
    {
        hr = IDCompositionSurface_BeginDraw(surface, NULL, &IID_ID3D11Texture2D,
                (void **)&texture, &offset);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        if (SUCCEEDED(hr))
        {
            ID3D11Texture2D_Release(texture);
            hr = IDCompositionSurface_SuspendDraw(surface);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            hr = IDCompositionSurface_BeginDraw(surface2, NULL, &IID_ID3D11Texture2D,
                    (void **)&texture, &offset);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            if (SUCCEEDED(hr))
            {
                ID3D11Texture2D_Release(texture);
                hr = IDCompositionSurface_ResumeDraw(surface);
                ok(hr == DCOMPOSITION_ERROR_SURFACE_BEING_RENDERED, "Got unexpected hr %#lx.\n", hr);
                hr = IDCompositionSurface_EndDraw(surface2);
                ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            }
            hr = IDCompositionSurface_ResumeDraw(surface);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            hr = IDCompositionSurface_EndDraw(surface);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            hr = IDCompositionSurface_ResumeDraw(surface);
            ok(hr == DCOMPOSITION_ERROR_SURFACE_NOT_BEING_RENDERED, "Got unexpected hr %#lx.\n", hr);
        }
    }

    hr = IDCompositionDevice2_CreateVirtualSurface(device2, 64, 64, DXGI_FORMAT_B8G8R8A8_UNORM,
            DXGI_ALPHA_MODE_PREMULTIPLIED, &virtual_surface);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    if (SUCCEEDED(hr))
    {
        SetRect(&rect, 4, 4, 20, 20);
        hr = IDCompositionVirtualSurface_BeginDraw(virtual_surface, &rect, &IID_ID3D11Texture2D,
                (void **)&texture, &offset);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        if (SUCCEEDED(hr))
        {
            ID3D11Texture2D_Release(texture);
            hr = IDCompositionVirtualSurface_EndDraw(virtual_surface);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        }
        hr = IDCompositionVirtualSurface_Scroll(virtual_surface, NULL, NULL, 1, 1);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        hr = IDCompositionVirtualSurface_Trim(virtual_surface, &rect, 1);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        hr = IDCompositionVirtualSurface_Resize(virtual_surface, 48, 48);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        IDCompositionVirtualSurface_Release(virtual_surface);
    }

    if (surface2) IDCompositionSurface_Release(surface2);
    if (surface) IDCompositionSurface_Release(surface);
    IDCompositionDevice2_Release(device2);
    IDCompositionDevice_Release(device);
    IDXGIDevice_Release(dxgi_device);
}

static void test_surface_composition(void)
{
    static const unsigned int window_size = 200, surface_size = 100;
    IDCompositionSurfaceFactory *surface_factory;
    IDCompositionDesktopDevice *desktop_device;
    IDCompositionDevice *dcomp_device;
    IDCompositionSurface *surface;
    ID3D11Device *d3d11_device;
    IDCompositionTarget *target;
    IDCompositionVisual *visual;
    D3D_FEATURE_LEVEL feature_level;
    ULONG refcount;
    HRESULT hr;
    HWND hwnd;

    /* Visible 200x200 topmost window at the top-left of the primary monitor, so the composited surface
     * is not covered by other windows when the screen is read. */
    hwnd = CreateWindowExW(WS_EX_TOPMOST, L"static", L"dcomp_surface_composition",
            WS_OVERLAPPED | WS_VISIBLE, 0, 0, window_size, window_size, NULL, NULL, NULL, NULL);
    ok(hwnd != NULL, "Failed to create window.\n");
    if (!hwnd)
        return;
    MoveWindow(hwnd, 0, 0, window_size, window_size, TRUE);

    hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0,
            D3D11_SDK_VERSION, &d3d11_device, &feature_level, NULL);
    if (FAILED(hr))
        hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_WARP, NULL, 0, NULL, 0,
                D3D11_SDK_VERSION, &d3d11_device, &feature_level, NULL);
    ok(hr == S_OK, "Failed to create D3D11 device, hr %#lx.\n", hr);
    if (FAILED(hr))
    {
        DestroyWindow(hwnd);
        return;
    }

    hr = pDCompositionCreateDevice2((IUnknown *)d3d11_device, &IID_IDCompositionDesktopDevice,
            (void **)&desktop_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    hr = IDCompositionDesktopDevice_CreateTargetForHwnd(desktop_device, hwnd, TRUE, &target);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    hr = IDCompositionDesktopDevice_QueryInterface(desktop_device, &IID_IDCompositionDevice,
            (void **)&dcomp_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDevice_CreateVisual(dcomp_device, &visual);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    hr = IDCompositionDesktopDevice_CreateSurfaceFactory(desktop_device, (IUnknown *)d3d11_device,
            &surface_factory);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    hr = IDCompositionSurfaceFactory_CreateSurface(surface_factory, surface_size, surface_size,
            DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED, &surface);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    /* Render the surface green and commit: a surface-only scene is presented
     * through the target's auxiliary producer. */
    render_surface_color(d3d11_device, surface, 0.0f, 1.0f, 0.0f);

    hr = IDCompositionVisual_SetContent(visual, (IUnknown *)surface);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    hr = IDCompositionTarget_SetRoot(target, visual);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    hr = IDCompositionDesktopDevice_Commit(desktop_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_WaitForCommitCompletion(desktop_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    expect_rendered_color(hwnd, 50, 50, RGB(0, 0xff, 0x00));

    /* Render the surface yellow. */
    render_surface_color(d3d11_device, surface, 1.0f, 1.0f, 0.0f);

    /* Remains green before calling Commit(). */
    expect_rendered_color(hwnd, 50, 50, RGB(0, 0xff, 0x00));

    hr = IDCompositionDesktopDevice_Commit(desktop_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_WaitForCommitCompletion(desktop_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    expect_rendered_color(hwnd, 50, 50, RGB(0xff, 0xff, 0x00));

    IDCompositionVisual_SetContent(visual, NULL);
    IDCompositionSurface_Release(surface);
    IDCompositionSurfaceFactory_Release(surface_factory);
    IDCompositionTarget_Release(target);
    IDCompositionVisual_Release(visual);
    IDCompositionDevice_Release(dcomp_device);
    IDCompositionDesktopDevice_Release(desktop_device);
    refcount = ID3D11Device_Release(d3d11_device);
    ok(!refcount, "Device has %lu references left.\n", refcount);
    DestroyWindow(hwnd);
}

static ID3D11Device *create_d3d11_device(void);
static void commit_and_wait(IDCompositionDesktopDevice *device);

/* FNV-1a of the window's client area as shown on the screen, once two reads 50 ms apart agree */
static UINT64 screen_hash(HWND hwnd, unsigned int size, unsigned int *distinct)
{
    BITMAPINFO info = {{sizeof(BITMAPINFOHEADER), size, -(int)size, 1, 32, BI_RGB}};
    UINT64 hash = 0, last = 1;
    DWORD start = GetTickCount();
    HDC screen, memory;
    HBITMAP bitmap;
    DWORD *bits;
    POINT point = {0, 0};
    unsigned int i, j;

    ClientToScreen(hwnd, &point);
    screen = GetDC(NULL);
    memory = CreateCompatibleDC(screen);
    bitmap = CreateDIBSection(memory, &info, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
    SelectObject(memory, bitmap);
    while (GetTickCount() - start < 3000)
    {
        BitBlt(memory, 0, 0, size, size, screen, point.x, point.y, SRCCOPY);
        GdiFlush();
        hash = 0xcbf29ce484222325ull;
        for (i = 0; i < size * size; ++i)
            hash = (hash ^ (bits[i] & 0xffffff)) * 0x100000001b3ull;
        if (hash == last) break;
        last = hash;
        Sleep(50);
    }
    /* colours that are neither the window's nor the surface's: the antialiased edge */
    *distinct = 0;
    for (i = 0; i < size * size; ++i)
    {
        DWORD c = bits[i] & 0xffffff;
        for (j = 0; j < i && j < 4096; ++j) if ((bits[j] & 0xffffff) == c) break;
        if (j == i || j == 4096) ++*distinct;
        if (*distinct > 16) break;
    }
    DeleteDC(memory);
    DeleteObject(bitmap);
    ReleaseDC(NULL, screen);
    return hash;
}

/* A rotated soft-border visual clipped by a rounded rectangle, composed on the CPU (WineExplorer's F): its pixels
 * must not depend on WINE_DCOMP_CPU_FAST. The child process composes the same scene with F off and writes its hash. */
static UINT64 compose_rotated_soft_clip(unsigned int *distinct)
{
    static const unsigned int window_size = 200, surface_size = 120;
    IDCompositionSurfaceFactory *surface_factory;
    IDCompositionDesktopDevice *desktop_device;
    IDCompositionRotateTransform *rotate;
    IDCompositionRectangleClip *clip;
    IDCompositionSurface *surface;
    IDCompositionVisual2 *visual;
    IDCompositionTarget *target;
    ID3D11Device *d3d11_device;
    UINT64 hash = 0;
    HRESULT hr;
    HWND hwnd;

    *distinct = 0;
    hwnd = CreateWindowExW(WS_EX_TOPMOST, L"static", L"dcomp_cpu_fast", WS_POPUP | WS_VISIBLE,
            0, 0, window_size, window_size, NULL, NULL, NULL, NULL);
    ok(hwnd != NULL, "Failed to create window.\n");
    if (!(d3d11_device = create_d3d11_device()))
    {
        skip("No D3D11 device.\n");
        DestroyWindow(hwnd);
        return 0;
    }
    hr = pDCompositionCreateDevice2((IUnknown *)d3d11_device, &IID_IDCompositionDesktopDevice, (void **)&desktop_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_CreateTargetForHwnd(desktop_device, hwnd, TRUE, &target);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_CreateVisual(desktop_device, &visual);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_CreateSurfaceFactory(desktop_device, (IUnknown *)d3d11_device, &surface_factory);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionSurfaceFactory_CreateSurface(surface_factory, surface_size, surface_size,
            DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED, &surface);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    render_surface_color(d3d11_device, surface, 0.0f, 0.5f, 1.0f);

    hr = IDCompositionDesktopDevice_CreateRotateTransform(desktop_device, &rotate);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    IDCompositionRotateTransform_SetAngle(rotate, 27.0f);
    IDCompositionRotateTransform_SetCenterX(rotate, 60.0f);
    IDCompositionRotateTransform_SetCenterY(rotate, 60.0f);
    hr = IDCompositionDesktopDevice_CreateRectangleClip(desktop_device, &clip);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    IDCompositionRectangleClip_SetLeft(clip, 10.0f);
    IDCompositionRectangleClip_SetTop(clip, 8.0f);
    IDCompositionRectangleClip_SetRight(clip, 112.5f);
    IDCompositionRectangleClip_SetBottom(clip, 104.25f);
    IDCompositionRectangleClip_SetTopLeftRadiusX(clip, 12.0f);
    IDCompositionRectangleClip_SetTopLeftRadiusY(clip, 12.0f);
    IDCompositionRectangleClip_SetBottomRightRadiusX(clip, 20.0f);
    IDCompositionRectangleClip_SetBottomRightRadiusY(clip, 9.0f);

    IDCompositionVisual2_SetContent(visual, (IUnknown *)surface);
    IDCompositionVisual2_SetOffsetX(visual, 40.0f);
    IDCompositionVisual2_SetOffsetY(visual, 35.0f);
    IDCompositionVisual2_SetTransform_1(visual, (IDCompositionTransform *)rotate);
    IDCompositionVisual2_SetClip_1(visual, (IDCompositionClip *)clip);
    hr = IDCompositionVisual2_SetBorderMode(visual, DCOMPOSITION_BORDER_MODE_SOFT);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    IDCompositionTarget_SetRoot(target, (IDCompositionVisual *)visual);
    commit_and_wait(desktop_device);
    /* The Commit is complete before its frame is on the screen, and an empty window reads the same twice: wait
     * until the surface's centre, at (100, 95) after the offset and the rotation about it, shows the surface. */
    {
        DWORD start = GetTickCount();
        POINT point = {100, 95};
        COLORREF color = CLR_INVALID;
        HDC screen = GetDC(NULL);

        ClientToScreen(hwnd, &point);
        while (GetTickCount() - start < 3000 && (color = GetPixel(screen, point.x, point.y)) != RGB(0, 0x80, 0xff))
            Sleep(20);
        ReleaseDC(NULL, screen);
        ok(color == RGB(0, 0x80, 0xff), "Got %#lx at the surface's centre.\n", color);
    }
    hash = screen_hash(hwnd, window_size, distinct);

    IDCompositionTarget_SetRoot(target, NULL);
    commit_and_wait(desktop_device);
    IDCompositionVisual2_Release(visual);
    IDCompositionRectangleClip_Release(clip);
    IDCompositionRotateTransform_Release(rotate);
    IDCompositionSurface_Release(surface);
    IDCompositionSurfaceFactory_Release(surface_factory);
    IDCompositionTarget_Release(target);
    IDCompositionDesktopDevice_Release(desktop_device);
    ID3D11Device_Release(d3d11_device);
    DestroyWindow(hwnd);
    return hash;
}

static void test_cpu_composition_fast(void)
{
    char path[MAX_PATH], file[MAX_PATH], cmdline[3 * MAX_PATH];
    PROCESS_INFORMATION pi;
    STARTUPINFOA si = {sizeof(si)};
    UINT64 hash, child_hash = 0;
    unsigned int distinct;
    char **argv;
    HANDLE h;
    DWORD read;

    if (strcmp(winetest_platform, "wine"))
    {
        skip("WINE_DCOMP_CPU_FAST is Wine's.\n");
        return;
    }
    hash = compose_rotated_soft_clip(&distinct);
    if (!hash) return;
    ok(distinct > 2, "Got %u distinct colours: the edge is not antialiased.\n", distinct);

    winetest_get_mainargs(&argv);
    GetTempPathA(MAX_PATH, path);
    GetTempFileNameA(path, "dcf", 0, file);
    sprintf(cmdline, "\"%s\" dcomp cpu_fast_child \"%s\"", argv[0], file);
    SetEnvironmentVariableA("WINE_DCOMP_CPU_FAST", "0");
    ok(CreateProcessA(NULL, cmdline, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi), "CreateProcess failed.\n");
    SetEnvironmentVariableA("WINE_DCOMP_CPU_FAST", NULL);
    wait_child_process(&pi);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    h = CreateFileA(file, GENERIC_READ, 0, NULL, OPEN_EXISTING, 0, NULL);
    ok(h != INVALID_HANDLE_VALUE, "No result from the child.\n");
    if (h != INVALID_HANDLE_VALUE)
    {
        ReadFile(h, &child_hash, sizeof(child_hash), &read, NULL);
        CloseHandle(h);
    }
    DeleteFileA(file);
    ok(hash == child_hash, "F on and off composed different pixels: %#I64x, %#I64x.\n", hash, child_hash);
}

static void cpu_fast_child(const char *file)
{
    unsigned int distinct;
    UINT64 hash = compose_rotated_soft_clip(&distinct);
    DWORD written;
    HANDLE h;

    h = CreateFileA(file, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    WriteFile(h, &hash, sizeof(hash), &written, NULL);
    CloseHandle(h);
}

static ID3D11Device *create_d3d11_device(void)
{
    ID3D11Device *device = NULL;
    HRESULT hr;

    hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0, D3D11_SDK_VERSION, &device, NULL, NULL);
    if (FAILED(hr))
        hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_WARP, NULL, 0, NULL, 0, D3D11_SDK_VERSION, &device, NULL, NULL);
    return SUCCEEDED(hr) ? device : NULL;
}

static void commit_and_wait(IDCompositionDesktopDevice *device)
{
    HRESULT hr;

    hr = IDCompositionDesktopDevice_Commit(device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_WaitForCommitCompletion(device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
}

/* the window is repainted without a Commit; what it shows must not change */
#define expect_kept_color(a, b, c, d) _expect_kept_color(__LINE__, a, b, c, d)
static void _expect_kept_color(int line, HWND hwnd, int x, int y, COLORREF expected_color)
{
    DWORD start = GetTickCount();
    MSG msg;

    RedrawWindow(hwnd, NULL, NULL, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
    while (GetTickCount() - start < 100)
    {
        while (PeekMessageW(&msg, 0, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
        Sleep(10);
    }
    _expect_rendered_color(line, hwnd, x, y, expected_color);
}

struct snapshot_draw_thread
{
    ID3D11Device *device;
    IDCompositionSurface *surface;
    HANDLE drawn, begun, end;
};

static DWORD WINAPI snapshot_draw_thread_proc(void *param)
{
    struct snapshot_draw_thread *t = param;
    static const RECT rect = {0, 0, 50, 50};
    ID3D11DeviceContext *context;
    ID3D11RenderTargetView *rtv;
    ID3D11Texture2D *texture;
    static const float red[4] = {1.0f, 0.0f, 0.0f, 1.0f};
    POINT offset;
    HRESULT hr;

    render_surface_color(t->device, t->surface, 0.0f, 0.0f, 1.0f);
    SetEvent(t->drawn);
    /* a partial draw begun and not ended: the surface keeps showing what it showed */
    hr = IDCompositionSurface_BeginDraw(t->surface, &rect, &IID_ID3D11Texture2D, (void **)&texture, &offset);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    if (SUCCEEDED(hr))
    {
        hr = ID3D11Device_CreateRenderTargetView(t->device, (ID3D11Resource *)texture, NULL, &rtv);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        if (SUCCEEDED(hr))
        {
            ID3D11Device_GetImmediateContext(t->device, &context);
            ID3D11DeviceContext_ClearRenderTargetView(context, rtv, red);
            ID3D11DeviceContext_Release(context);
            ID3D11RenderTargetView_Release(rtv);
        }
        ID3D11Texture2D_Release(texture);
    }
    SetEvent(t->begun);
    WaitForSingleObject(t->end, INFINITE);
    if (SUCCEEDED(hr))
    {
        hr = IDCompositionSurface_EndDraw(t->surface);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    }
    return 0;
}

/* Wine's private composition counters (dxgi's swap chain private data; not on Windows) */
struct dcomp_stats
{
    UINT64 gpu_captures, cpu_readbacks, gpu_compositions, cpu_compositions;
    UINT64 surface_snapshots, surface_reuses, surface_map_readbacks, surface_downloads;
    UINT64 scene_drains, scene_waits;
    UINT64 gpu_scene_fallbacks;
    UINT32 gpu_scene_reason, reserved;
    UINT64 layer_scenes, layers_shown, surface_layers_shown;
    UINT64 layer_buffer_swaps, layer_buffers_held, layer_buffers_forced;
};

struct stress_draw_thread
{
    ID3D11Device *device;
    IDCompositionSurface *surface;
    LONG stop;
    unsigned int draws;
};

static DWORD WINAPI stress_draw_thread_proc(void *param)
{
    struct stress_draw_thread *t = param;

    while (!ReadAcquire(&t->stop))
    {
        render_surface_color(t->device, t->surface, (t->draws & 1) ? 1.0f : 0.0f, 0.5f, (t->draws & 2) ? 1.0f : 0.0f);
        ++t->draws;
        Sleep(1);
    }
    return 0;
}

static BOOL get_dcomp_stats(IDXGISwapChain1 *swapchain, struct dcomp_stats *stats)
{
    static const GUID dcomp_stats_guid = {0xa1042da3,0x2ea1,0x4d9a,{0xa4,0x03,0x01,0x1e,0xd3,0x61,0x83,0xfb}};
    UINT size = sizeof(*stats);

    memset(stats, 0, sizeof(*stats));
    return SUCCEEDED(IDXGISwapChain1_GetPrivateData(swapchain, &dcomp_stats_guid, &size, stats))
            && size == sizeof(*stats);
}

/* What a Commit shows is the surfaces' content at the Commit: a draw after it (on the same or another thread) shows only
 * after the next Commit, even when the window is repainted meanwhile. Unchanged surfaces are not copied again. */
static void test_surface_snapshots(void)
{
    static const unsigned int window_size = 200, surface_size = 100;
    IDCompositionSurfaceFactory *surface_factory, *surface_factory2;
    IDCompositionVirtualSurface *virtual_surface;
    IDCompositionDesktopDevice *desktop_device;
    IDCompositionVisual2 *visual, *visual2, *visual3;
    struct snapshot_draw_thread thread_data;
    struct dcomp_stats stats, stats2;
    ID3D11Device *d3d11_device, *d3d11_device2;
    IDCompositionSurface *surface, *surface2;
    ID3D11Multithread *multithread;
    IDXGISwapChain1 *swapchain = NULL;
    IDCompositionTarget *target;
    ID3D11Texture2D *texture;
    HANDLE thread;
    POINT offset;
    ULONG refcount;
    HRESULT hr;
    HWND hwnd;

    hwnd = CreateWindowExW(WS_EX_TOPMOST, L"static", L"dcomp_surface_snapshots",
            WS_OVERLAPPED | WS_VISIBLE, 0, 0, window_size, window_size, NULL, NULL, NULL, NULL);
    ok(hwnd != NULL, "Failed to create window.\n");
    MoveWindow(hwnd, 0, 0, window_size, window_size, TRUE);
    /* the window's first paint, before anything is composed over it */
    UpdateWindow(hwnd);
    {
        MSG msg;
        while (PeekMessageW(&msg, 0, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
    }
    if (!(d3d11_device = create_d3d11_device()))
    {
        skip("No D3D11 device.\n");
        DestroyWindow(hwnd);
        return;
    }
    if (SUCCEEDED(ID3D11Device_QueryInterface(d3d11_device, &IID_ID3D11Multithread, (void **)&multithread)))
    {
        ID3D11Multithread_SetMultithreadProtected(multithread, TRUE);
        ID3D11Multithread_Release(multithread);
    }
    hr = pDCompositionCreateDevice2((IUnknown *)d3d11_device, &IID_IDCompositionDesktopDevice, (void **)&desktop_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_CreateTargetForHwnd(desktop_device, hwnd, TRUE, &target);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_CreateVisual(desktop_device, &visual);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_CreateSurfaceFactory(desktop_device, (IUnknown *)d3d11_device, &surface_factory);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionSurfaceFactory_CreateSurface(surface_factory, surface_size, surface_size,
            DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED, &surface);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    IDCompositionVisual2_SetContent(visual, (IUnknown *)surface);
    IDCompositionTarget_SetRoot(target, (IDCompositionVisual *)visual);

    winetest_push_context("snapshot");
    render_surface_color(d3d11_device, surface, 0.0f, 1.0f, 0.0f);
    commit_and_wait(desktop_device);
    expect_rendered_color(hwnd, 50, 50, RGB(0, 0xff, 0));
    /* the first repaint after the first composition shows the scene: the repaint presents the retained frames from
     * dxgi's own thread too (BINT-15; it showed the window's own paint before, BNPAD-16) */
    expect_kept_color(hwnd, 50, 50, RGB(0, 0xff, 0));
    commit_and_wait(desktop_device);
    expect_rendered_color(hwnd, 50, 50, RGB(0, 0xff, 0));
    /* a whole-surface draw goes to the surface's own texture: the shown frame is a copy */
    render_surface_color(d3d11_device, surface, 1.0f, 0.0f, 0.0f);
    expect_kept_color(hwnd, 50, 50, RGB(0, 0xff, 0));
    commit_and_wait(desktop_device);
    expect_rendered_color(hwnd, 50, 50, RGB(0xff, 0, 0));
    /* a draw begun and not ended */
    hr = IDCompositionSurface_BeginDraw(surface, NULL, &IID_ID3D11Texture2D, (void **)&texture, &offset);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    if (SUCCEEDED(hr)) ID3D11Texture2D_Release(texture);
    expect_kept_color(hwnd, 50, 50, RGB(0xff, 0, 0));
    hr = IDCompositionSurface_EndDraw(surface);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    winetest_pop_context();

    /* the draw on another thread, the Commit on this one, the device's immediate context shared between them */
    winetest_push_context("threads");
    thread_data.device = d3d11_device;
    thread_data.surface = surface;
    thread_data.drawn = CreateEventW(NULL, FALSE, FALSE, NULL);
    thread_data.begun = CreateEventW(NULL, FALSE, FALSE, NULL);
    thread_data.end = CreateEventW(NULL, FALSE, FALSE, NULL);
    thread = CreateThread(NULL, 0, snapshot_draw_thread_proc, &thread_data, 0, NULL);
    ok(thread != NULL, "Failed to create a thread.\n");
    WaitForSingleObject(thread_data.drawn, 5000);
    WaitForSingleObject(thread_data.begun, 5000);
    commit_and_wait(desktop_device);
    expect_rendered_color(hwnd, 25, 25, RGB(0, 0, 0xff));
    expect_kept_color(hwnd, 25, 25, RGB(0, 0, 0xff));
    SetEvent(thread_data.end);
    WaitForSingleObject(thread, 5000);
    CloseHandle(thread);
    expect_kept_color(hwnd, 25, 25, RGB(0, 0, 0xff));
    commit_and_wait(desktop_device);
    expect_rendered_color(hwnd, 25, 25, RGB(0xff, 0, 0));
    expect_rendered_color(hwnd, 75, 75, RGB(0, 0, 0xff));
    CloseHandle(thread_data.drawn);
    CloseHandle(thread_data.begun);
    CloseHandle(thread_data.end);
    winetest_pop_context();

    /* a virtual surface: Trim keeps what is shown, after Resize the next draw shows */
    winetest_push_context("virtual");
    hr = IDCompositionSurfaceFactory_CreateVirtualSurface(surface_factory, surface_size, surface_size,
            DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED, &virtual_surface);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    if (SUCCEEDED(hr))
    {
        RECT rect = {0, 0, surface_size, surface_size};

        render_surface_color(d3d11_device, (IDCompositionSurface *)virtual_surface, 0.0f, 0.0f, 1.0f);
        IDCompositionVisual2_SetContent(visual, (IUnknown *)virtual_surface);
        commit_and_wait(desktop_device);
        expect_rendered_color(hwnd, 50, 50, RGB(0, 0, 0xff));
        hr = IDCompositionVirtualSurface_Trim(virtual_surface, &rect, 1);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        commit_and_wait(desktop_device);
        expect_rendered_color(hwnd, 50, 50, RGB(0, 0, 0xff));
        hr = IDCompositionVirtualSurface_Resize(virtual_surface, 60, 60);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        render_surface_color(d3d11_device, (IDCompositionSurface *)virtual_surface, 1.0f, 1.0f, 0.0f);
        commit_and_wait(desktop_device);
        expect_rendered_color(hwnd, 30, 30, RGB(0xff, 0xff, 0));
        IDCompositionVisual2_SetContent(visual, (IUnknown *)surface);
        IDCompositionVirtualSurface_Release(virtual_surface);
    }
    winetest_pop_context();

    /* a scene with a swap chain is presented through it: its counters show what was copied; a surface of another
     * device is read back */
    winetest_push_context("counters");
    d3d11_device2 = create_d3d11_device();
    {
        DXGI_SWAP_CHAIN_DESC1 desc = {64, 64, DXGI_FORMAT_B8G8R8A8_UNORM, FALSE, {1, 0}, DXGI_USAGE_RENDER_TARGET_OUTPUT, 2,
                DXGI_SCALING_STRETCH, DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL, DXGI_ALPHA_MODE_PREMULTIPLIED, 0};
        static const float magenta[4] = {1.0f, 0.0f, 1.0f, 1.0f};
        ID3D11DeviceContext *context;
        ID3D11RenderTargetView *rtv;
        IDXGIFactory2 *factory = NULL;
        ID3D11Texture2D *buffer;
        IDXGIAdapter *adapter;
        IDXGIDevice *dxgi_device;

        ID3D11Device_QueryInterface(d3d11_device, &IID_IDXGIDevice, (void **)&dxgi_device);
        IDXGIDevice_GetAdapter(dxgi_device, &adapter);
        IDXGIAdapter_GetParent(adapter, &IID_IDXGIFactory2, (void **)&factory);
        hr = IDXGIFactory2_CreateSwapChainForComposition(factory, (IUnknown *)d3d11_device, &desc, NULL, &swapchain);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        IDXGIFactory2_Release(factory);
        IDXGIAdapter_Release(adapter);
        IDXGIDevice_Release(dxgi_device);
        if (swapchain && SUCCEEDED(IDXGISwapChain1_GetBuffer(swapchain, 0, &IID_ID3D11Texture2D, (void **)&buffer)))
        {
            if (SUCCEEDED(ID3D11Device_CreateRenderTargetView(d3d11_device, (ID3D11Resource *)buffer, NULL, &rtv)))
            {
                ID3D11Device_GetImmediateContext(d3d11_device, &context);
                ID3D11DeviceContext_ClearRenderTargetView(context, rtv, magenta);
                ID3D11DeviceContext_Release(context);
                ID3D11RenderTargetView_Release(rtv);
            }
            ID3D11Texture2D_Release(buffer);
            hr = IDXGISwapChain1_Present(swapchain, 0, 0);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        }
    }
    if (swapchain && d3d11_device2)
    {
        hr = IDCompositionDesktopDevice_CreateSurfaceFactory(desktop_device, (IUnknown *)d3d11_device2, &surface_factory2);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        hr = IDCompositionSurfaceFactory_CreateSurface(surface_factory2, 50, 50,
                DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED, &surface2);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        render_surface_color(d3d11_device2, surface2, 1.0f, 1.0f, 0.0f);
        IDCompositionDesktopDevice_CreateVisual(desktop_device, &visual2);
        IDCompositionVisual2_SetOffsetX(visual2, 120.0f);
        IDCompositionVisual2_SetContent(visual2, (IUnknown *)swapchain);
        IDCompositionVisual2_AddVisual(visual, (IDCompositionVisual *)visual2, FALSE, NULL);
        IDCompositionDesktopDevice_CreateVisual(desktop_device, &visual3);
        IDCompositionVisual2_SetOffsetY(visual3, 120.0f);
        IDCompositionVisual2_SetContent(visual3, (IUnknown *)surface2);
        IDCompositionVisual2_AddVisual(visual, (IDCompositionVisual *)visual3, FALSE, NULL);
        render_surface_color(d3d11_device, surface, 0.0f, 1.0f, 0.0f);
        commit_and_wait(desktop_device);
        /* the scene moves from dcomp's own producer to the swap chain: revoking the former must not cover the latter's
         * first frame (BNPAD-15) */
        expect_rendered_color(hwnd, 50, 50, RGB(0, 0xff, 0));
        expect_rendered_color(hwnd, 140, 20, RGB(0xff, 0, 0xff));
        expect_rendered_color(hwnd, 20, 140, RGB(0xff, 0xff, 0));
        commit_and_wait(desktop_device);
        expect_rendered_color(hwnd, 50, 50, RGB(0, 0xff, 0));
        expect_rendered_color(hwnd, 140, 20, RGB(0xff, 0, 0xff));
        expect_rendered_color(hwnd, 20, 140, RGB(0xff, 0xff, 0));
        if (!get_dcomp_stats(swapchain, &stats))
        {
            win_skip("No composition counters.\n");
        }
        else
        {
            ok(stats.surface_snapshots >= 1, "Got %I64u snapshots.\n", stats.surface_snapshots);
            ok(stats.surface_map_readbacks >= 1, "Got %I64u readbacks.\n", stats.surface_map_readbacks);
            /* nothing drawn: both surfaces are reused */
            commit_and_wait(desktop_device);
            get_dcomp_stats(swapchain, &stats2);
            ok(stats2.surface_snapshots == stats.surface_snapshots, "Got %I64u snapshots, expected %I64u.\n",
                    stats2.surface_snapshots, stats.surface_snapshots);
            ok(stats2.surface_map_readbacks == stats.surface_map_readbacks, "Got %I64u readbacks, expected %I64u.\n",
                    stats2.surface_map_readbacks, stats.surface_map_readbacks);
            ok(stats2.surface_reuses >= stats.surface_reuses + 2, "Got %I64u reuses, expected at least %I64u.\n",
                    stats2.surface_reuses, stats.surface_reuses + 2);
            /* one surface drawn: one copy */
            render_surface_color(d3d11_device, surface, 0.0f, 0.0f, 1.0f);
            commit_and_wait(desktop_device);
            expect_rendered_color(hwnd, 50, 50, RGB(0, 0, 0xff));
            get_dcomp_stats(swapchain, &stats);
            ok(stats.surface_snapshots == stats2.surface_snapshots + 1, "Got %I64u snapshots, expected %I64u.\n",
                    stats.surface_snapshots, stats2.surface_snapshots + 1);
            ok(stats.surface_map_readbacks == stats2.surface_map_readbacks, "Got %I64u readbacks, expected %I64u.\n",
                    stats.surface_map_readbacks, stats2.surface_map_readbacks);
            /* the other device's surface drawn: one readback */
            render_surface_color(d3d11_device2, surface2, 0.0f, 1.0f, 1.0f);
            commit_and_wait(desktop_device);
            expect_rendered_color(hwnd, 20, 140, RGB(0, 0xff, 0xff));
            get_dcomp_stats(swapchain, &stats2);
            ok(stats2.surface_snapshots == stats.surface_snapshots, "Got %I64u snapshots, expected %I64u.\n",
                    stats2.surface_snapshots, stats.surface_snapshots);
            ok(stats2.surface_map_readbacks == stats.surface_map_readbacks + 1, "Got %I64u readbacks, expected %I64u.\n",
                    stats2.surface_map_readbacks, stats.surface_map_readbacks + 1);
            /* after warm-up, a Commit drains the command stream nowhere (WineExplorer DCOMP_SURFACE_FRAMES.md, C) */
            ok(stats2.scene_drains == stats.scene_drains, "Got %I64u scene drains, expected %I64u.\n",
                    stats2.scene_drains, stats.scene_drains);

            /* 200 Commits while another thread draws, the swap chain leaving the scene and coming back halfway */
            winetest_push_context("stress");
            {
                struct stress_draw_thread stress = {d3d11_device, surface, 0, 0};
                unsigned int i;

                get_dcomp_stats(swapchain, &stats);
                thread = CreateThread(NULL, 0, stress_draw_thread_proc, &stress, 0, NULL);
                ok(thread != NULL, "Failed to create a thread.\n");
                for (i = 0; i < 200; ++i)
                {
                    if (i == 100) IDCompositionVisual2_SetContent(visual2, NULL);
                    if (i == 110) IDCompositionVisual2_SetContent(visual2, (IUnknown *)swapchain);
                    hr = IDCompositionDesktopDevice_Commit(desktop_device);
                    ok(hr == S_OK, "Commit %u: got unexpected hr %#lx.\n", i, hr);
                    /* let the drawing thread in between Commits (the device is multithread protected) */
                    Sleep(1);
                }
                WriteRelease(&stress.stop, 1);
                WaitForSingleObject(thread, 10000);
                CloseHandle(thread);
                ok(stress.draws >= 10, "Only %u draws during 200 Commits.\n", stress.draws);
                render_surface_color(d3d11_device, surface, 1.0f, 0.0f, 0.0f);
                commit_and_wait(desktop_device);
                expect_rendered_color(hwnd, 50, 50, RGB(0xff, 0, 0));
                expect_rendered_color(hwnd, 140, 20, RGB(0xff, 0, 0xff));
                get_dcomp_stats(swapchain, &stats2);
                ok(stats2.scene_drains == stats.scene_drains, "Got %I64u scene drains, expected %I64u.\n",
                        stats2.scene_drains, stats.scene_drains);
                trace("%I64u waits for a queued scene.\n", stats2.scene_waits - stats.scene_waits);
            }
            winetest_pop_context();
        }
        IDCompositionVisual2_RemoveAllVisuals(visual);
        IDCompositionVisual2_SetContent(visual2, NULL);
        IDCompositionVisual2_SetContent(visual3, NULL);
        commit_and_wait(desktop_device);
        IDCompositionVisual2_Release(visual3);
        IDCompositionVisual2_Release(visual2);
        IDCompositionSurface_Release(surface2);
        IDCompositionSurfaceFactory_Release(surface_factory2);
    }
    if (swapchain) IDXGISwapChain1_Release(swapchain);
    if (d3d11_device2) ID3D11Device_Release(d3d11_device2);
    winetest_pop_context();

    IDCompositionVisual2_SetContent(visual, NULL);
    IDCompositionTarget_SetRoot(target, NULL);
    commit_and_wait(desktop_device);
    IDCompositionSurface_Release(surface);
    IDCompositionSurfaceFactory_Release(surface_factory);
    IDCompositionTarget_Release(target);
    IDCompositionVisual2_Release(visual);
    IDCompositionDesktopDevice_Release(desktop_device);
    refcount = ID3D11Device_Release(d3d11_device);
    ok(!refcount, "Device has %lu references left.\n", refcount);
    DestroyWindow(hwnd);
}

/* WineExplorer's D-GPU 1a: scenes of whole-pixel translations and clips are composed by a GLSL pass that must give
 * the CPU compositor's pixels (exactly at opacity 1, within 1 per overlapping layer with fades); every other feature
 * falls back to the CPU with a reason (wined3d's WINED3D_DCOMP_GPU_* codes). */
enum gpu_scene_kind
{
    GPU_SCENE_PLAIN,
    GPU_SCENE_FADE,
    GPU_SCENE_CLIP,         /* on B and on the root, and A presents again into the scene */
    GPU_SCENE_CLIP_ROUND,
    GPU_SCENE_CLIP_SOFT,    /* a soft clip edge inside a pixel */
    GPU_SCENE_SUBPIXEL,
    GPU_SCENE_SCALE,
    GPU_SCENE_GROUP,
    GPU_SCENE_ROTATE,
    GPU_SCENE_MENU,     /* as WinUI draws a menu: a plain colour, one pixel stretched, in a rounded clip, its content over it */
    GPU_SCENE_EMPTY,    /* plain, and a scaled and clipped visual without content, with a faded one below it */
    GPU_SCENE_UNDERLAY,
    /* GPU_SCENE_CLIP in a glass sheet, whose window gets the shape of the scene: with B opaque, with a rounded clip on
     * B (the corner is over A, so the shape is the same), with B at opacity 0.4; then A, still translucent, over the
     * whole window: no shape */
    GPU_SCENE_SHEET,
    GPU_SCENE_SHEET_ROUND,
    GPU_SCENE_SHEET_FADE,
    GPU_SCENE_SHEET_FULL,
    /* the target is a NOREDIRECTIONBITMAP | LAYERED child covering a white parent: no layered call, one
     * UpdateLayeredWindow call before the target, one after the first Commit, SetLayeredWindowAttributes alpha
     * 128, alpha 255 */
    GPU_SCENE_LAYERED,
    GPU_SCENE_LAYERED_ULW,
    GPU_SCENE_LAYERED_ULW_AFTER,
    GPU_SCENE_LAYERED_ALPHA,
    GPU_SCENE_LAYERED_OPAQUE,
};

/* the GDI background of the underlay scene's window (a DIB pixel 0x40a020); an earlier one is painted first */
#define GPU_SCENE_UNDERLAY_RGB RGB(0x40, 0xa0, 0x20)
#define GPU_SCENE_STALE_RGB RGB(0xc0, 0x20, 0x60)
#define GPU_SCENE_BOTTOM_RGB RGB(0x20, 0x40, 0xc0)  /* the final bottom half, a DIB pixel 0x2040c0 */

#define GPU_SCENE_SIZE 200

static void screen_pixels(HWND hwnd, unsigned int size, DWORD *pixels)
{
    BITMAPINFO info = {{sizeof(BITMAPINFOHEADER), size, -(int)size, 1, 32, BI_RGB}};
    DWORD start = GetTickCount();
    POINT point = {0, 0};
    HDC screen, memory;
    HBITMAP bitmap;
    DWORD *bits;
    unsigned int i;

    ClientToScreen(hwnd, &point);
    screen = GetDC(NULL);
    memory = CreateCompatibleDC(screen);
    bitmap = CreateDIBSection(memory, &info, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
    SelectObject(memory, bitmap);
    memset(pixels, 0, size * size * sizeof(*pixels));
    while (GetTickCount() - start < 3000)
    {
        BitBlt(memory, 0, 0, size, size, screen, point.x, point.y, SRCCOPY);
        GdiFlush();
        for (i = 0; i < size * size; ++i) if ((bits[i] & 0xffffff) != pixels[i]) break;
        if (i == size * size) break;
        for (i = 0; i < size * size; ++i) pixels[i] = bits[i] & 0xffffff;
        Sleep(50);
    }
    DeleteDC(memory);
    DeleteObject(bitmap);
    ReleaseDC(NULL, screen);
}

/* an opaque green UpdateLayeredWindow bitmap: while the window is a target, Windows shows the composition tree */
static void update_layered_green(HWND hwnd)
{
    BITMAPINFO info = {{sizeof(BITMAPINFOHEADER), GPU_SCENE_SIZE, -GPU_SCENE_SIZE, 1, 32, BI_RGB}};
    BLENDFUNCTION blend = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    SIZE size = {GPU_SCENE_SIZE, GPU_SCENE_SIZE};
    HDC memory = CreateCompatibleDC(NULL);
    POINT origin = {0, 0};
    HBITMAP bitmap;
    unsigned int i;
    DWORD *bits;

    bitmap = CreateDIBSection(memory, &info, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
    SelectObject(memory, bitmap);
    for (i = 0; i < GPU_SCENE_SIZE * GPU_SCENE_SIZE; ++i) bits[i] = 0xff00ff00;
    ok(UpdateLayeredWindow(hwnd, NULL, NULL, &size, memory, &origin, 0, &blend, ULW_ALPHA),
            "UpdateLayeredWindow failed, error %lu.\n", GetLastError());
    DeleteDC(memory);
    DeleteObject(bitmap);
}

static void pump_for(DWORD ms);

static BOOL compose_gpu_scene(enum gpu_scene_kind kind, DWORD *pixels, struct dcomp_stats *stats)
{
    BOOL sheet = kind >= GPU_SCENE_SHEET && kind <= GPU_SCENE_SHEET_FULL;
    static const float mostly_opaque[4] = {0.25f, 0.0f, 0.5f, 0.75f};
    DXGI_SWAP_CHAIN_DESC1 desc = {100, 100, DXGI_FORMAT_B8G8R8A8_UNORM, FALSE, {1, 0}, DXGI_USAGE_RENDER_TARGET_OUTPUT, 2,
            DXGI_SCALING_STRETCH, DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL, DXGI_ALPHA_MODE_PREMULTIPLIED, 0};
    static const float translucent[4] = {0.25f, 0.0f, 0.5f, 0.5f};
    IDCompositionVisual2 *root, *visual_a, *visual_b;
    IDCompositionSurfaceFactory *surface_factory;
    IDCompositionDesktopDevice *desktop_device;
    IDCompositionScaleTransform *scale = NULL;
    IDCompositionRectangleClip *clip = NULL;
    IDXGISwapChain1 *swapchain = NULL;
    IDCompositionVisual3 *visual3;
    IDCompositionSurface *surface;
    ID3D11DeviceContext *context;
    IDCompositionTarget *target;
    ID3D11RenderTargetView *rtv;
    IDXGIFactory2 *factory;
    ID3D11Device *device;
    IDXGIDevice *dxgi_device;
    ID3D11Texture2D *buffer;
    IDXGIAdapter *adapter;
    HWND hwnd, parent = NULL;
    BOOL ret = FALSE;
    unsigned int i;
    HRESULT hr;

    memset(stats, 0, sizeof(*stats));
    if (kind == GPU_SCENE_SHEET_FULL) desc.Width = desc.Height = GPU_SCENE_SIZE;
    if (kind >= GPU_SCENE_LAYERED)
    {
        static ATOM class;

        if (!class)
        {
            WNDCLASSW wc = {0};

            wc.lpfnWndProc = DefWindowProcW;
            wc.hInstance = GetModuleHandleW(NULL);
            wc.hbrBackground = GetStockObject(WHITE_BRUSH);
            wc.lpszClassName = L"dcomp_gpu_white";
            class = RegisterClassW(&wc);
        }
        parent = CreateWindowExW(WS_EX_TOPMOST, L"dcomp_gpu_white", L"dcomp_gpu_scene", WS_POPUP | WS_VISIBLE,
                0, 0, GPU_SCENE_SIZE, GPU_SCENE_SIZE, NULL, NULL, NULL, NULL);
        UpdateWindow(parent);
        /* Windows needs a Windows 8 manifest for a layered child */
        hwnd = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_LAYERED, L"static", NULL, WS_CHILD | WS_VISIBLE,
                0, 0, GPU_SCENE_SIZE, GPU_SCENE_SIZE, parent, NULL, NULL, NULL);
        if (!hwnd)
        {
            win_skip("No layered child window.\n");
            DestroyWindow(parent);
            return FALSE;
        }
        if (kind == GPU_SCENE_LAYERED_ULW)
            update_layered_green(hwnd);
        else if (kind == GPU_SCENE_LAYERED_ALPHA || kind == GPU_SCENE_LAYERED_OPAQUE)
            ok(SetLayeredWindowAttributes(hwnd, 0, kind == GPU_SCENE_LAYERED_ALPHA ? 128 : 255, LWA_ALPHA),
                    "SetLayeredWindowAttributes failed.\n");
    }
    else if (kind == GPU_SCENE_UNDERLAY)
    {
        /* a window with a painted GDI background and no opaque layer over all of it: the underlay shows through A
         * and around both layers */
        static ATOM class;

        if (!class)
        {
            WNDCLASSW wc = {0};

            wc.lpfnWndProc = DefWindowProcW;
            wc.hInstance = GetModuleHandleW(NULL);
            wc.hbrBackground = CreateSolidBrush(GPU_SCENE_UNDERLAY_RGB);
            wc.lpszClassName = L"dcomp_gpu_underlay";
            class = RegisterClassW(&wc);
        }
        hwnd = CreateWindowExW(WS_EX_TOPMOST, L"dcomp_gpu_underlay", L"dcomp_gpu_scene", WS_POPUP | WS_VISIBLE,
                0, 0, GPU_SCENE_SIZE, GPU_SCENE_SIZE, NULL, NULL, NULL, NULL);
        UpdateWindow(hwnd);
    }
    else
        hwnd = CreateWindowExW(WS_EX_TOPMOST, L"static", L"dcomp_gpu_scene", WS_POPUP | WS_VISIBLE,
                0, 0, GPU_SCENE_SIZE, GPU_SCENE_SIZE, NULL, NULL, NULL, NULL);
    ok(hwnd != NULL, "Failed to create window.\n");
    if (!(device = create_d3d11_device()))
    {
        skip("No D3D11 device.\n");
        DestroyWindow(hwnd);
        if (parent) DestroyWindow(parent);
        return FALSE;
    }
    hr = pDCompositionCreateDevice2((IUnknown *)device, &IID_IDCompositionDesktopDevice, (void **)&desktop_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    if (sheet) SetPropW(hwnd, L"__wine_dwm_sheet", (HANDLE)1);
    hr = IDCompositionDesktopDevice_CreateTargetForHwnd(desktop_device, hwnd, TRUE, &target);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    IDCompositionDesktopDevice_CreateVisual(desktop_device, &root);
    IDCompositionDesktopDevice_CreateVisual(desktop_device, &visual_a);
    IDCompositionDesktopDevice_CreateVisual(desktop_device, &visual_b);

    /* A: a premultiplied, half-transparent swap chain (the counters are read through it) */
    ID3D11Device_QueryInterface(device, &IID_IDXGIDevice, (void **)&dxgi_device);
    IDXGIDevice_GetAdapter(dxgi_device, &adapter);
    IDXGIAdapter_GetParent(adapter, &IID_IDXGIFactory2, (void **)&factory);
    hr = IDXGIFactory2_CreateSwapChainForComposition(factory, (IUnknown *)device, &desc, NULL, &swapchain);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    IDXGIFactory2_Release(factory);
    IDXGIAdapter_Release(adapter);
    IDXGIDevice_Release(dxgi_device);
    if (FAILED(hr)) goto done;
    IDXGISwapChain1_GetBuffer(swapchain, 0, &IID_ID3D11Texture2D, (void **)&buffer);
    ID3D11Device_CreateRenderTargetView(device, (ID3D11Resource *)buffer, NULL, &rtv);
    ID3D11Device_GetImmediateContext(device, &context);
    ID3D11DeviceContext_ClearRenderTargetView(context, rtv, sheet ? mostly_opaque : translucent);
    ID3D11DeviceContext_Release(context);
    ID3D11RenderTargetView_Release(rtv);
    ID3D11Texture2D_Release(buffer);
    hr = IDXGISwapChain1_Present(swapchain, 0, 0);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    IDCompositionVisual2_SetContent(visual_a, (IUnknown *)swapchain);
    IDCompositionVisual2_SetOffsetX(visual_a, kind == GPU_SCENE_SHEET_FULL ? 0.0f : 10.0f);
    IDCompositionVisual2_SetOffsetY(visual_a, kind == GPU_SCENE_SHEET_FULL ? 0.0f : 10.0f);

    /* B: an opaque surface over part of A, SOFT border and linear interpolation as XAML sets them */
    hr = IDCompositionDesktopDevice_CreateSurfaceFactory(desktop_device, (IUnknown *)device, &surface_factory);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionSurfaceFactory_CreateSurface(surface_factory, 80, 80,
            DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED, &surface);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    render_surface_color(device, surface, 0.0f, 0.5f, 1.0f);
    IDCompositionVisual2_SetContent(visual_b, (IUnknown *)surface);
    IDCompositionVisual2_SetOffsetX(visual_b, kind == GPU_SCENE_SUBPIXEL ? 60.5f : 60.0f);
    IDCompositionVisual2_SetOffsetY(visual_b, 70.0f);
    IDCompositionVisual2_SetBorderMode(visual_b, DCOMPOSITION_BORDER_MODE_SOFT);
    IDCompositionVisual2_SetBitmapInterpolationMode(visual_b, DCOMPOSITION_BITMAP_INTERPOLATION_MODE_LINEAR);

    switch (kind)
    {
        case GPU_SCENE_FADE:
            /* MULTIPLY at the root passes 0.75 down; B is a single-leaf LAYER at 0.6 */
            IDCompositionVisual2_SetOpacityMode(root, DCOMPOSITION_OPACITY_MODE_MULTIPLY);
            IDCompositionVisual2_QueryInterface(root, &IID_IDCompositionVisual3, (void **)&visual3);
            IDCompositionVisual3_SetOpacity(visual3, 0.75f);
            IDCompositionVisual3_Release(visual3);
            IDCompositionVisual2_QueryInterface(visual_b, &IID_IDCompositionVisual3, (void **)&visual3);
            IDCompositionVisual3_SetOpacity(visual3, 0.6f);
            IDCompositionVisual3_Release(visual3);
            break;
        case GPU_SCENE_SHEET_FADE:
            IDCompositionVisual2_QueryInterface(visual_b, &IID_IDCompositionVisual3, (void **)&visual3);
            IDCompositionVisual3_SetOpacity(visual3, 0.4f);
            IDCompositionVisual3_Release(visual3);
            /* fall through */
        case GPU_SCENE_SHEET:
        case GPU_SCENE_SHEET_ROUND:
        case GPU_SCENE_CLIP:
            /* the root is HARD, so its clip takes the pixels whose centre is inside */
            IDCompositionDesktopDevice_CreateRectangleClip(desktop_device, &clip);
            IDCompositionRectangleClip_SetLeft(clip, 20.5f);
            IDCompositionRectangleClip_SetTop(clip, 30.6f);
            IDCompositionRectangleClip_SetRight(clip, 120.4f);
            IDCompositionRectangleClip_SetBottom(clip, 190.0f);
            IDCompositionVisual2_SetClip_1(root, (IDCompositionClip *)clip);
            IDCompositionRectangleClip_Release(clip);
            clip = NULL;
            /* fall through */
        case GPU_SCENE_CLIP_ROUND:
        case GPU_SCENE_CLIP_SOFT:
            IDCompositionDesktopDevice_CreateRectangleClip(desktop_device, &clip);
            if (kind == GPU_SCENE_CLIP_ROUND || kind == GPU_SCENE_SHEET_ROUND)
            {
                IDCompositionRectangleClip_SetTopLeftRadiusX(clip, 8.0f);
                IDCompositionRectangleClip_SetTopLeftRadiusY(clip, 8.0f);
            }
            IDCompositionRectangleClip_SetLeft(clip, kind == GPU_SCENE_CLIP_SOFT ? 5.5f : 5.0f);
            IDCompositionRectangleClip_SetTop(clip, 5.0f);
            IDCompositionRectangleClip_SetRight(clip, 70.0f);
            IDCompositionRectangleClip_SetBottom(clip, 70.0f);
            IDCompositionVisual2_SetClip_1(visual_b, (IDCompositionClip *)clip);
            break;
        case GPU_SCENE_SCALE:
            IDCompositionDesktopDevice_CreateScaleTransform(desktop_device, &scale);
            IDCompositionScaleTransform_SetScaleX(scale, 1.5f);
            IDCompositionScaleTransform_SetScaleY(scale, 1.5f);
            IDCompositionVisual2_SetTransform_1(visual_b, (IDCompositionTransform *)scale);
            break;
        case GPU_SCENE_ROTATE:
        {
            static const D2D_MATRIX_3X2_F quarter = {{{0.0f, 1.0f, -1.0f, 0.0f, 90.0f, 20.0f}}};

            IDCompositionVisual2_SetTransform(visual_b, &quarter);
            break;
        }
        case GPU_SCENE_MENU:
        {
            static const D2D_MATRIX_3X2_F stretch = {{{4096.0f, 0.0f, 0.0f, 4096.0f, 0.0f, 0.0f}}};
            static const D2D_RECT_F bounds = {-3.0f, 12.25f, 175.0f, 180.0f};
            IDCompositionVisual2 *outer, *card, *fill;
            IDCompositionSurface *pixel;

            IDCompositionDesktopDevice_CreateVisual(desktop_device, &outer);
            IDCompositionDesktopDevice_CreateVisual(desktop_device, &card);
            IDCompositionDesktopDevice_CreateVisual(desktop_device, &fill);
            IDCompositionSurfaceFactory_CreateSurface(surface_factory, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM,
                    DXGI_ALPHA_MODE_PREMULTIPLIED, &pixel);
            render_surface_color(device, pixel, 0.75f, 0.5f, 0.25f);
            IDCompositionVisual2_SetContent(fill, (IUnknown *)pixel);
            IDCompositionVisual2_SetTransform(fill, &stretch);
            IDCompositionDesktopDevice_CreateRectangleClip(desktop_device, &clip);
            IDCompositionRectangleClip_SetLeft(clip, 8.0f);
            IDCompositionRectangleClip_SetTop(clip, 8.5f);
            IDCompositionRectangleClip_SetRight(clip, 180.0f);
            IDCompositionRectangleClip_SetBottom(clip, 170.25f);
            IDCompositionRectangleClip_SetTopLeftRadiusX(clip, 12.0f);
            IDCompositionRectangleClip_SetTopLeftRadiusY(clip, 9.0f);
            IDCompositionRectangleClip_SetTopRightRadiusX(clip, 20.0f);
            IDCompositionRectangleClip_SetTopRightRadiusY(clip, 20.0f);
            IDCompositionRectangleClip_SetBottomLeftRadiusX(clip, 7.5f);
            IDCompositionRectangleClip_SetBottomLeftRadiusY(clip, 7.5f);
            IDCompositionRectangleClip_SetBottomRightRadiusX(clip, 30.0f);
            IDCompositionRectangleClip_SetBottomRightRadiusY(clip, 15.0f);
            IDCompositionVisual2_SetClip_1(card, (IDCompositionClip *)clip);
            IDCompositionVisual2_SetClip(outer, &bounds);
            IDCompositionVisual2_SetBorderMode(outer, DCOMPOSITION_BORDER_MODE_SOFT);
            IDCompositionVisual2_SetBitmapInterpolationMode(outer, DCOMPOSITION_BITMAP_INTERPOLATION_MODE_LINEAR);
            IDCompositionVisual2_SetOffsetX(card, 3.5f);
            IDCompositionVisual2_AddVisual(outer, (IDCompositionVisual *)card, FALSE, NULL);
            IDCompositionVisual2_AddVisual(card, (IDCompositionVisual *)fill, FALSE, NULL);
            IDCompositionVisual2_AddVisual(root, (IDCompositionVisual *)outer, FALSE, NULL);
            IDCompositionSurface_Release(pixel);
            IDCompositionVisual2_Release(fill);
            IDCompositionVisual2_Release(card);
            IDCompositionVisual2_Release(outer);
            break;
        }
        case GPU_SCENE_GROUP:
            /* an isolated group of two overlapping layers at 0.5 */
            IDCompositionVisual2_SetOpacityMode(root, DCOMPOSITION_OPACITY_MODE_LAYER);
            IDCompositionVisual2_QueryInterface(root, &IID_IDCompositionVisual3, (void **)&visual3);
            IDCompositionVisual3_SetOpacity(visual3, 0.5f);
            IDCompositionVisual3_Release(visual3);
            break;
        case GPU_SCENE_EMPTY:
        {
            static const D2D_MATRIX_3X2_F stretch = {{{214.0f, 0.0f, 0.0f, 164.0f, 0.5f, 0.0f}}};
            static const D2D_RECT_F rect = {0.0f, 0.0f, 0.3f, 1.0f};
            IDCompositionVisual2 *empty, *below;

            IDCompositionDesktopDevice_CreateVisual(desktop_device, &empty);
            IDCompositionDesktopDevice_CreateVisual(desktop_device, &below);
            IDCompositionVisual2_SetTransform(empty, &stretch);
            IDCompositionVisual2_SetClip(empty, &rect);
            IDCompositionVisual2_QueryInterface(below, &IID_IDCompositionVisual3, (void **)&visual3);
            IDCompositionVisual3_SetOpacity(visual3, 0.5f);
            IDCompositionVisual3_Release(visual3);
            IDCompositionVisual2_AddVisual(empty, (IDCompositionVisual *)below, FALSE, NULL);
            IDCompositionVisual2_AddVisual(root, (IDCompositionVisual *)empty, FALSE, NULL);
            IDCompositionVisual2_Release(below);
            IDCompositionVisual2_Release(empty);
            break;
        }
        default:
            break;
    }
    IDCompositionVisual2_AddVisual(root, (IDCompositionVisual *)visual_a, FALSE, NULL);
    IDCompositionVisual2_AddVisual(root, (IDCompositionVisual *)visual_b, TRUE, (IDCompositionVisual *)visual_a);
    IDCompositionTarget_SetRoot(target, (IDCompositionVisual *)root);

    /* the route compiles its program after the first frame: later Commits use it */
    for (i = 0; i < 4; ++i)
    {
        if (kind == GPU_SCENE_UNDERLAY && i != 1)
        {
            /* another background first, then the final one: the last frames must not show a stale capture */
            RECT rect = {0, 0, GPU_SCENE_SIZE, GPU_SCENE_SIZE};
            HBRUSH brush = CreateSolidBrush(i ? GPU_SCENE_UNDERLAY_RGB : GPU_SCENE_STALE_RGB);
            HDC dc = GetDC(hwnd);

            FillRect(dc, &rect, brush);
            DeleteObject(brush);
            if (i)
            {
                /* the bottom half differs, so a flipped underlay shows */
                rect.top = GPU_SCENE_SIZE / 2;
                brush = CreateSolidBrush(GPU_SCENE_BOTTOM_RGB);
                FillRect(dc, &rect, brush);
                DeleteObject(brush);
            }
            GdiFlush();
            ReleaseDC(hwnd, dc);
        }
        if (kind == GPU_SCENE_LAYERED_ULW_AFTER && i == 1) update_layered_green(hwnd);
        if (kind == GPU_SCENE_CLIP || sheet)
        {
            IDXGISwapChain1_GetBuffer(swapchain, 0, &IID_ID3D11Texture2D, (void **)&buffer);
            ID3D11Device_CreateRenderTargetView(device, (ID3D11Resource *)buffer, NULL, &rtv);
            ID3D11Device_GetImmediateContext(device, &context);
            ID3D11DeviceContext_ClearRenderTargetView(context, rtv, sheet ? mostly_opaque : translucent);
            ID3D11DeviceContext_Release(context);
            ID3D11RenderTargetView_Release(rtv);
            ID3D11Texture2D_Release(buffer);
            hr = IDXGISwapChain1_Present(swapchain, 0, 0);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        }
        render_surface_color(device, surface, 0.0f, 0.5f, 1.0f);
        commit_and_wait(desktop_device);
        Sleep(50);
    }
    /* A completed Commit may not be on the screen yet, and an empty window reads the same twice: wait until B's
     * centre differs from the window outside both layers, as it does in every one of these scenes. */
    {
        POINT inside = {100, 110}, outside = {195, 5};
        DWORD start = GetTickCount();
        HDC screen = GetDC(NULL);

        ClientToScreen(hwnd, &inside);
        ClientToScreen(hwnd, &outside);
        while (GetTickCount() - start < 3000
                && GetPixel(screen, inside.x, inside.y) == GetPixel(screen, outside.x, outside.y))
            Sleep(20);
        ReleaseDC(NULL, screen);
    }
    if (kind == GPU_SCENE_SHEET_FULL)
    {
        /* a region of the whole window is a change for the application, which draws again: Copilot never stopped */
        HRGN region = CreateRectRgn(0, 0, 0, 0);

        pump_for(200);
        ok(GetWindowRgn(hwnd, region) == ERROR, "Got a region.\n");
        DeleteObject(region);
    }
    else if (sheet)
    {
        HRGN expected = CreateRectRgn(20, 31, 110, 110), region = CreateRectRgn(65, 75, 120, 140);
        DWORD start = GetTickCount(), size;
        RGNDATA *data;

        /* A (alpha 0.75) and, at opacity 1, B; a worker sets the region */
        if (kind != GPU_SCENE_SHEET_FADE) CombineRgn(expected, expected, region, RGN_OR);
        while ((GetWindowRgn(hwnd, region) == ERROR || !EqualRgn(region, expected)) && GetTickCount() - start < 3000)
            pump_for(20);
        size = GetRegionData(region, 0, NULL);
        data = malloc(size);
        GetRegionData(region, size, data);
        ok(EqualRgn(region, expected), "Got a region of %lu rectangles, bounds %s.\n", data->rdh.nCount,
                wine_dbgstr_rect(&data->rdh.rcBound));
        free(data);
        DeleteObject(region);
        DeleteObject(expected);
    }
    screen_pixels(hwnd, GPU_SCENE_SIZE, pixels);
    ret = get_dcomp_stats(swapchain, stats);

    IDCompositionTarget_SetRoot(target, NULL);
    commit_and_wait(desktop_device);
    IDCompositionVisual2_RemoveAllVisuals(root);
    IDCompositionVisual2_SetContent(visual_a, NULL);
    IDCompositionVisual2_SetContent(visual_b, NULL);
    commit_and_wait(desktop_device);
    if (clip) IDCompositionRectangleClip_Release(clip);
    if (scale) IDCompositionScaleTransform_Release(scale);
    IDCompositionSurface_Release(surface);
    IDCompositionSurfaceFactory_Release(surface_factory);
done:
    if (swapchain) IDXGISwapChain1_Release(swapchain);
    IDCompositionVisual2_Release(visual_b);
    IDCompositionVisual2_Release(visual_a);
    IDCompositionVisual2_Release(root);
    IDCompositionTarget_Release(target);
    IDCompositionDesktopDevice_Release(desktop_device);
    ID3D11Device_Release(device);
    DestroyWindow(hwnd);
    if (parent) DestroyWindow(parent);
    return ret;
}

/* composed by the GPU and, in a child, by the CPU; bound: how much a colour may differ */
static const struct
{
    enum gpu_scene_kind kind;
    unsigned int bound;
    const char *name;
}
gpu_scenes_compared[] =
{
    {GPU_SCENE_PLAIN, 0, "plain"},
    {GPU_SCENE_FADE, 2, "fade"},        /* two layers over the underlay, 1 each */
    {GPU_SCENE_UNDERLAY, 0, "underlay"},
    {GPU_SCENE_CLIP, 0, "clip"},
    {GPU_SCENE_CLIP_ROUND, 1, "rounded clip"},
    {GPU_SCENE_CLIP_SOFT, 1, "soft clip inside a pixel"},
    {GPU_SCENE_SUBPIXEL, 1, "sub-pixel offset"},
    {GPU_SCENE_SCALE, 1, "scale"},
    {GPU_SCENE_MENU, 1, "menu"},
};

static void gpu_scene_child(const char *file)
{
    DWORD *pixels = malloc(ARRAY_SIZE(gpu_scenes_compared) * GPU_SCENE_SIZE * GPU_SCENE_SIZE * sizeof(*pixels)), written;
    struct dcomp_stats stats;
    unsigned int i;
    HANDLE h;

    for (i = 0; i < ARRAY_SIZE(gpu_scenes_compared); ++i)
    {
        compose_gpu_scene(gpu_scenes_compared[i].kind, pixels + i * GPU_SCENE_SIZE * GPU_SCENE_SIZE, &stats);
        ok(stats.gpu_scene_reason == 1, "Got reason %u, expected 1 (disabled).\n", stats.gpu_scene_reason);
    }
    h = CreateFileA(file, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    WriteFile(h, pixels, ARRAY_SIZE(gpu_scenes_compared) * GPU_SCENE_SIZE * GPU_SCENE_SIZE * sizeof(*pixels), &written, NULL);
    CloseHandle(h);
    free(pixels);
}

static unsigned int pixel_diff(DWORD a, DWORD b)
{
    unsigned int i, d, max_diff = 0;

    for (i = 0; i < 24; i += 8)
    {
        d = abs((int)((a >> i) & 0xff) - (int)((b >> i) & 0xff));
        if (d > max_diff) max_diff = d;
    }
    return max_diff;
}

static void test_gpu_scene(void)
{
    static const struct
    {
        enum gpu_scene_kind kind;
        unsigned int reason;
        const char *name;
    }
    fallbacks[] =
    {
        {GPU_SCENE_ROTATE, 3, "rotated"},
        {GPU_SCENE_GROUP, 5, "group"},
    };
    char path[MAX_PATH], file[MAX_PATH], cmdline[3 * MAX_PATH];
    unsigned int size = GPU_SCENE_SIZE * GPU_SCENE_SIZE, i, j, d, max_diff, diffs;
    DWORD *gpu, *cpu, read;
    PROCESS_INFORMATION pi;
    STARTUPINFOA si = {sizeof(si)};
    struct dcomp_stats stats;
    char **argv;
    HANDLE h;

    if (strcmp(winetest_platform, "wine"))
    {
        skip("The GPU scene route is Wine's.\n");
        return;
    }
    gpu = calloc(ARRAY_SIZE(gpu_scenes_compared) * size, sizeof(*gpu));
    cpu = calloc(ARRAY_SIZE(gpu_scenes_compared) * size, sizeof(*cpu));

    for (i = 0; i < ARRAY_SIZE(gpu_scenes_compared); ++i)
    {
        winetest_push_context("%s", gpu_scenes_compared[i].name);
        if (!compose_gpu_scene(gpu_scenes_compared[i].kind, gpu + i * size, &stats))
        {
            win_skip("No composition counters.\n");
            winetest_pop_context();
            goto done;
        }
        if (stats.gpu_scene_reason == 1 || stats.gpu_scene_reason == 2)
        {
            skip("The GPU scene route is %s.\n", stats.gpu_scene_reason == 1 ? "disabled" : "not available");
            winetest_pop_context();
            goto done;
        }
        ok(!stats.gpu_scene_reason, "Got reason %u.\n", stats.gpu_scene_reason);
        ok(stats.gpu_compositions >= 1, "Got %I64u GPU compositions.\n", stats.gpu_compositions);
        /* B's opaque (0, 0.5, 1) inside its rectangle, A only where B is not */
        if (gpu_scenes_compared[i].kind != GPU_SCENE_FADE && gpu_scenes_compared[i].kind != GPU_SCENE_MENU)
            ok(gpu[i * size + 110 * GPU_SCENE_SIZE + 100] == 0x0080ff, "Got %#lx in B.\n",
                    gpu[i * size + 110 * GPU_SCENE_SIZE + 100]);
        if (gpu_scenes_compared[i].kind == GPU_SCENE_CLIP)
        {
            const DWORD *p = gpu + i * size;

            /* A begins at the root's clip: column 20 (20.5 is inside), row 31 (30.5 is not) */
            ok(p[50 * GPU_SCENE_SIZE + 20] != p[50 * GPU_SCENE_SIZE + 19], "The root's clip has no left edge.\n");
            ok(p[31 * GPU_SCENE_SIZE + 50] != p[30 * GPU_SCENE_SIZE + 50], "The root's clip has no top edge.\n");
            /* B between its own clip and the root's */
            ok(p[110 * GPU_SCENE_SIZE + 119] == 0x0080ff, "Got %#lx in B.\n", p[110 * GPU_SCENE_SIZE + 119]);
            ok(p[110 * GPU_SCENE_SIZE + 120] != 0x0080ff, "B passes the root's clip.\n");
            ok(p[139 * GPU_SCENE_SIZE + 100] == 0x0080ff, "Got %#lx in B.\n", p[139 * GPU_SCENE_SIZE + 100]);
            ok(p[140 * GPU_SCENE_SIZE + 100] != 0x0080ff, "B passes its own clip.\n");
        }
        if (gpu_scenes_compared[i].kind == GPU_SCENE_UNDERLAY)
        {
            DWORD outside = gpu[i * size + 190 * GPU_SCENE_SIZE + 190], in_a = gpu[i * size + 20 * GPU_SCENE_SIZE + 20];

            /* the current background (not the earlier one) around the layers, its halves the right way up */
            ok(outside == 0x2040c0, "Got %#lx outside the layers, bottom.\n", outside);
            ok(gpu[i * size + 2 * GPU_SCENE_SIZE + 190] == 0x40a020, "Got %#lx at the top.\n",
                    gpu[i * size + 2 * GPU_SCENE_SIZE + 190]);
            /* A's premultiplied (0.25, 0, 0.5, 0.5) over it: (96, 80, 144) */
            ok(pixel_diff(in_a, 0x605090) <= 1, "Got %#lx in A.\n", in_a);
        }
        winetest_pop_context();
    }
    /* visuals that show nothing do not count */
    compose_gpu_scene(GPU_SCENE_EMPTY, cpu, &stats);
    ok(!stats.gpu_scene_reason, "Empty visuals: got reason %u.\n", stats.gpu_scene_reason);
    ok(stats.gpu_compositions >= 1, "Empty visuals: got %I64u GPU compositions.\n", stats.gpu_compositions);
    ok(!memcmp(cpu, gpu, size * sizeof(*cpu)), "Empty visuals change the picture.\n");

    for (i = 0; i < ARRAY_SIZE(fallbacks); ++i)
    {
        winetest_push_context("%s", fallbacks[i].name);
        compose_gpu_scene(fallbacks[i].kind, cpu, &stats);
        ok(stats.gpu_scene_reason == fallbacks[i].reason, "Got reason %u, expected %u.\n",
                stats.gpu_scene_reason, fallbacks[i].reason);
        ok(stats.gpu_scene_fallbacks >= 1, "Got %I64u fallbacks.\n", stats.gpu_scene_fallbacks);
        ok(stats.cpu_compositions >= 1, "Got %I64u CPU compositions.\n", stats.cpu_compositions);
        winetest_pop_context();
    }

    /* the same scenes composed on the CPU in a child */
    winetest_get_mainargs(&argv);
    GetTempPathA(MAX_PATH, path);
    GetTempFileNameA(path, "dgs", 0, file);
    sprintf(cmdline, "\"%s\" dcomp gpu_scene_child \"%s\"", argv[0], file);
    SetEnvironmentVariableA("WINE_DCOMP_GPU", "0");
    ok(CreateProcessA(NULL, cmdline, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi), "CreateProcess failed.\n");
    SetEnvironmentVariableA("WINE_DCOMP_GPU", NULL);
    wait_child_process(&pi);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    h = CreateFileA(file, GENERIC_READ, 0, NULL, OPEN_EXISTING, 0, NULL);
    ok(h != INVALID_HANDLE_VALUE, "No result from the child.\n");
    if (h != INVALID_HANDLE_VALUE)
    {
        ReadFile(h, cpu, ARRAY_SIZE(gpu_scenes_compared) * size * sizeof(*cpu), &read, NULL);
        CloseHandle(h);
        ok(read == ARRAY_SIZE(gpu_scenes_compared) * size * sizeof(*cpu), "Read %lu bytes.\n", read);
    }
    DeleteFileA(file);
    for (i = 0; i < ARRAY_SIZE(gpu_scenes_compared); ++i)
    {
        for (j = 0, max_diff = 0, diffs = 0; j < size; ++j)
        {
            d = pixel_diff(gpu[i * size + j], cpu[i * size + j]);
            if (d) ++diffs;
            if (d > max_diff) max_diff = d;
        }
        trace("%s: %u pixels differ, by at most %u.\n", gpu_scenes_compared[i].name, diffs, max_diff);
        ok(max_diff <= gpu_scenes_compared[i].bound, "%s: %u pixels differ from the CPU compositor, by up to %u.\n",
                gpu_scenes_compared[i].name, diffs, max_diff);
    }
done:
    free(gpu);
    free(cpu);
}

/* The target of a glass sheet (dwmapi's property): the pixels at least half covered become the window's region. The
 * rounded clip takes the CPU compositor's per-pixel walk, the others the alpha rows of the GPU route's scenes. */
static void test_gpu_scene_sheet(void)
{
    static const struct
    {
        enum gpu_scene_kind kind;
        const char *name;
    }
    tests[] =
    {
        {GPU_SCENE_SHEET, "opaque"},
        {GPU_SCENE_SHEET_ROUND, "rounded clip"},
        {GPU_SCENE_SHEET_FADE, "fade"},
        {GPU_SCENE_SHEET_FULL, "whole window"},
    };
    struct dcomp_stats stats;
    unsigned int i;
    DWORD *pixels;

    if (strcmp(winetest_platform, "wine"))
    {
        skip("The shape of a sheet is Wine's.\n");
        return;
    }
    pixels = malloc(GPU_SCENE_SIZE * GPU_SCENE_SIZE * sizeof(*pixels));
    for (i = 0; i < ARRAY_SIZE(tests); ++i)
    {
        winetest_push_context("sheet, %s", tests[i].name);
        if (compose_gpu_scene(tests[i].kind, pixels, &stats) && tests[i].kind == GPU_SCENE_SHEET_FULL && !stats.gpu_scene_reason)
            /* the GPU says that nothing is to be cut */
            ok(!stats.cpu_readbacks, "Got %I64u readbacks.\n", stats.cpu_readbacks);
        trace("%I64u readbacks, %I64u GPU compositions.\n", stats.cpu_readbacks, stats.gpu_compositions);
        winetest_pop_context();
    }
    free(pixels);
}

/* A NOREDIRECTIONBITMAP | LAYERED target (Chromium's DirectComposition child) shows the composition tree as a plain
 * window does when it has no layered attributes, also after UpdateLayeredWindow, whose bitmap is not shown. Alpha
 * from SetLayeredWindowAttributes multiplies the tree. On Wine the first two and alpha 255 take the GPU scene route;
 * other alpha falls back with reason 9 (a layered window). Pixels are 0xRRGGBB, over the parent's white. */
static void test_gpu_scene_layered(void)
{
    static const struct
    {
        enum gpu_scene_kind kind;
        unsigned int reason;
        DWORD in_a, in_b;
        const char *name;
    }
    tests[] =
    {
        /* A: premultiplied (0.25, 0, 0.5, 0.5) over white; B: opaque (0, 0.5, 1); alpha 128: the whole tree at 0.5,
         * an isolated group of the two layers on Wine, which the GPU route leaves to the CPU (reason 5) */
        {GPU_SCENE_LAYERED, 0, 0xbf80ff, 0x0080ff, "no attributes"},
        {GPU_SCENE_LAYERED_ULW, 0, 0xbf80ff, 0x0080ff, "UpdateLayeredWindow"},
        {GPU_SCENE_LAYERED_ULW_AFTER, 0, 0xbf80ff, 0x0080ff, "UpdateLayeredWindow after the Commit"},
        {GPU_SCENE_LAYERED_ALPHA, 5, 0xdfc0ff, 0x80c0ff, "alpha 128"},
        {GPU_SCENE_LAYERED_OPAQUE, 0, 0xbf80ff, 0x0080ff, "alpha 255"},
    };
    unsigned int size = GPU_SCENE_SIZE * GPU_SCENE_SIZE, i;
    struct dcomp_stats stats;
    DWORD *pixels, pixel;
    BOOL have_stats;

    pixels = calloc(size, sizeof(*pixels));
    for (i = 0; i < ARRAY_SIZE(tests); ++i)
    {
        winetest_push_context("%s", tests[i].name);
        have_stats = compose_gpu_scene(tests[i].kind, pixels, &stats);
        pixel = pixels[20 * GPU_SCENE_SIZE + 20];
        ok(pixel_diff(pixel, tests[i].in_a) <= 2, "Got %#lx in A, expected %#lx.\n", pixel, tests[i].in_a);
        pixel = pixels[110 * GPU_SCENE_SIZE + 100];
        ok(pixel_diff(pixel, tests[i].in_b) <= 2, "Got %#lx in B, expected %#lx.\n", pixel, tests[i].in_b);
        /* nothing of the tree here: the parent shows, never the UpdateLayeredWindow bitmap */
        pixel = pixels[190 * GPU_SCENE_SIZE + 190];
        ok(pixel == 0xffffff, "Got %#lx outside the layers.\n", pixel);
        if (have_stats && stats.gpu_scene_reason != 1 && stats.gpu_scene_reason != 2)
        {
            ok(stats.gpu_scene_reason == tests[i].reason, "Got reason %u, expected %u.\n",
                    stats.gpu_scene_reason, tests[i].reason);
            if (tests[i].reason)
                ok(stats.cpu_compositions >= 1, "Got %I64u CPU compositions.\n", stats.cpu_compositions);
            else
                ok(stats.gpu_compositions >= 1, "Got %I64u GPU compositions.\n", stats.gpu_compositions);
        }
        winetest_pop_context();
    }
    free(pixels);
}

static void pump_for(DWORD ms)
{
    DWORD end = GetTickCount() + ms;
    MSG msg;

    while (GetTickCount() < end)
    {
        while (PeekMessageW(&msg, 0, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
        Sleep(10);
    }
}

static COLORREF screen_pixel(HWND hwnd)
{
    RECT rect;
    COLORREF color;
    HDC dc;

    GetWindowRect(hwnd, &rect);
    dc = GetDC(NULL);
    color = GetPixel(dc, (rect.left + rect.right) / 2, (rect.top + rect.bottom) / 2);
    ReleaseDC(NULL, dc);
    return color;
}

/* the pixel at the window's centre on the screen, waiting for the frame (the first one of a process compiles its shaders) */
static COLORREF wait_screen_pixel(HWND hwnd, COLORREF expected)
{
    COLORREF color;
    unsigned int i;

    for (i = 0; i < 60; ++i)
    {
        pump_for(50);
        if ((color = screen_pixel(hwnd)) == expected) break;
    }
    return color;
}

/* A plain NOREDIRECTIONBITMAP composition popup (no DwmAlpha) shows its composition on the screen. */
static COLORREF plain_popup_color(ID3D11Device *device, BOOL use_surface, const char *title, COLORREF *after_gdi)
{
    static const float green[4] = {0.0f, 1.0f, 0.0f, 1.0f};
    static const DXGI_SWAP_CHAIN_DESC1 swapchain_desc =
    {
        .Width = 160, .Height = 120, .Format = DXGI_FORMAT_B8G8R8A8_UNORM, .SampleDesc.Count = 1,
        .BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT, .BufferCount = 2, .SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL,
        .AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED,
    };
    IDCompositionDesktopDevice *desktop_device;
    IDCompositionSurfaceFactory *surface_factory;
    IDCompositionSurface *surface;
    IDCompositionVisual2 *visual;
    IDCompositionTarget *target;
    ID3D11RenderTargetView *rtv;
    ID3D11DeviceContext *context;
    IDXGISwapChain1 *swapchain;
    IDXGIDevice *dxgi_device;
    IDXGIFactory2 *factory;
    IDXGIAdapter *adapter;
    ID3D11Texture2D *buffer;
    WCHAR wtitle[64];
    COLORREF color;
    HWND hwnd;
    HRESULT hr;

    MultiByteToWideChar(CP_ACP, 0, title, -1, wtitle, ARRAY_SIZE(wtitle));
    hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOREDIRECTIONBITMAP, L"static", wtitle,
            WS_POPUP | WS_VISIBLE, 300, 60, 160, 120, NULL, NULL, NULL, NULL);
    ok(hwnd != NULL, "Failed to create window.\n");

    hr = pDCompositionCreateDevice2((IUnknown *)device, &IID_IDCompositionDesktopDevice, (void **)&desktop_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_CreateTargetForHwnd(desktop_device, hwnd, TRUE, &target);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    IDCompositionDesktopDevice_CreateVisual(desktop_device, &visual);
    if (use_surface)
    {
        hr = IDCompositionDesktopDevice_CreateSurfaceFactory(desktop_device, (IUnknown *)device, &surface_factory);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        hr = IDCompositionSurfaceFactory_CreateSurface(surface_factory, 160, 120, DXGI_FORMAT_B8G8R8A8_UNORM,
                DXGI_ALPHA_MODE_PREMULTIPLIED, &surface);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        render_surface_color(device, surface, 0.0f, 1.0f, 0.0f);
        IDCompositionVisual2_SetContent(visual, (IUnknown *)surface);
        IDCompositionSurface_Release(surface);
        IDCompositionSurfaceFactory_Release(surface_factory);
    }
    else
    {
        ID3D11Device_QueryInterface(device, &IID_IDXGIDevice, (void **)&dxgi_device);
        IDXGIDevice_GetAdapter(dxgi_device, &adapter);
        IDXGIAdapter_GetParent(adapter, &IID_IDXGIFactory2, (void **)&factory);
        hr = IDXGIFactory2_CreateSwapChainForComposition(factory, (IUnknown *)device, &swapchain_desc, NULL, &swapchain);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        IDXGIFactory2_Release(factory);
        IDXGIAdapter_Release(adapter);
        IDXGIDevice_Release(dxgi_device);
        IDXGISwapChain1_GetBuffer(swapchain, 0, &IID_ID3D11Texture2D, (void **)&buffer);
        ID3D11Device_CreateRenderTargetView(device, (ID3D11Resource *)buffer, NULL, &rtv);
        ID3D11Device_GetImmediateContext(device, &context);
        ID3D11DeviceContext_ClearRenderTargetView(context, rtv, green);
        ID3D11DeviceContext_Release(context);
        ID3D11RenderTargetView_Release(rtv);
        ID3D11Texture2D_Release(buffer);
        hr = IDXGISwapChain1_Present(swapchain, 0, 0);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        IDCompositionVisual2_SetContent(visual, (IUnknown *)swapchain);
        IDXGISwapChain1_Release(swapchain);
    }
    IDCompositionTarget_SetRoot(target, (IDCompositionVisual *)visual);
    commit_and_wait(desktop_device);
    color = wait_screen_pixel(hwnd, RGB(0, 0xff, 0));
    if (after_gdi)
    {
        /* BINT-14: the window has no redirection bitmap, what the application draws into its DC is dropped (Windows
         * shows only the composition) */
        HDC dc = GetDC(hwnd);
        HBRUSH brush = CreateSolidBrush(RGB(0, 0, 0xff));
        RECT rect = {0, 0, 160, 120};

        FillRect(dc, &rect, brush);
        DeleteObject(brush);
        ReleaseDC(hwnd, dc);
        pump_for(400);
        *after_gdi = screen_pixel(hwnd);
    }

    IDCompositionVisual2_Release(visual);
    IDCompositionTarget_Release(target);
    IDCompositionDesktopDevice_Release(desktop_device);
    DestroyWindow(hwnd);
    return color;
}

/* BINT-15: a second composition popup on a Direct3D device that served a first one, which has been destroyed since, is
 * black on the screen on Wine (X11): neither its content type nor the order matters, only the reuse of the device. */
static void test_plain_toplevel(void)
{
    ID3D11Device *device, *fresh;
    COLORREF color, after_gdi;

    if (!pDCompositionCreateDevice2)
    {
        win_skip("DCompositionCreateDevice2() is unavailable.\n");
        return;
    }
    if (!(device = create_d3d11_device()))
    {
        skip("No D3D11 device.\n");
        return;
    }

    color = plain_popup_color(device, TRUE, "plain_first_surface", &after_gdi);
    ok(color == RGB(0, 0xff, 0), "Got screen pixel %06lx for the first popup.\n", color);
    ok(after_gdi == RGB(0, 0xff, 0), "Got screen pixel %06lx after GDI output to the first popup.\n", after_gdi);
    color = plain_popup_color(device, FALSE, "plain_second_swapchain", NULL);
    /* The first present can land before the window's client window is exposed and its content is lost; the repaint the
     * expose asks for presents the scene again (BINT-15), the application never presents a second time here. */
    ok(color == RGB(0, 0xff, 0), "Got screen pixel %06lx for the second popup on the same device.\n", color);
    ID3D11Device_Release(device);

    /* the same two popups, each on a device of its own, or a swap chain first, are shown */
    fresh = create_d3d11_device();
    color = plain_popup_color(fresh, FALSE, "plain_swapchain_first", NULL);
    ok(color == RGB(0, 0xff, 0), "Got screen pixel %06lx for a first swap chain popup.\n", color);
    ID3D11Device_Release(fresh);
    fresh = create_d3d11_device();
    color = plain_popup_color(fresh, FALSE, "plain_second_fresh_device", NULL);
    ok(color == RGB(0, 0xff, 0), "Got screen pixel %06lx for a popup on a fresh device.\n", color);
    ID3D11Device_Release(fresh);
}

/* A top-level NOREDIRECTIONBITMAP popup whose only content is a composition target shows the composition on the screen,
 * also on Wine with per-pixel alpha windows (the __wine_dwm_alpha property DwmExtendFrameIntoClientArea sets, DwmAlpha) and
 * whatever the window class paints in the window itself (BNPAD-31). A window that renders GL into its own drawable keeps
 * showing that, and gets no GDI presentation. */
static void test_dwm_alpha_toplevel(void)
{
    static const float green[4] = {0.0f, 1.0f, 0.0f, 1.0f};
    static const DXGI_SWAP_CHAIN_DESC1 swapchain_desc =
    {
        .Width = 160, .Height = 120, .Format = DXGI_FORMAT_B8G8R8A8_UNORM, .SampleDesc.Count = 1,
        .BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT, .BufferCount = 2, .SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL,
        .AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED,
    };
    static const char *names[] = {"surface", "swap chain"};
    IDCompositionDesktopDevice *desktop_device;
    IDCompositionSurfaceFactory *surface_factory;
    IDCompositionSurface *surface;
    IDCompositionVisual2 *visual;
    IDCompositionTarget *target;
    ID3D11RenderTargetView *rtv;
    ID3D11DeviceContext *context;
    IDXGISwapChain1 *swapchain;
    IDXGIDevice *dxgi_device;
    IDXGIFactory2 *factory;
    IDXGIAdapter *adapter;
    ID3D11Texture2D *buffer;
    ID3D11Device *device;
    unsigned int i;
    COLORREF color;
    HWND hwnd;
    HRESULT hr;

    if (!pDCompositionCreateDevice2)
    {
        win_skip("DCompositionCreateDevice2() is unavailable.\n");
        return;
    }
    if (!(device = create_d3d11_device()))
    {
        skip("No D3D11 device.\n");
        return;
    }

    for (i = 0; i < 2; ++i)
    {
        winetest_push_context("%s", names[i]);
        hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOREDIRECTIONBITMAP, L"static", L"dwm_alpha_toplevel",
                WS_POPUP | WS_VISIBLE, 300, 60, 160, 120, NULL, NULL, NULL, NULL);
        ok(hwnd != NULL, "Failed to create window.\n");
        SetPropW(hwnd, L"__wine_dwm_alpha", (HANDLE)1);

        hr = pDCompositionCreateDevice2((IUnknown *)device, &IID_IDCompositionDesktopDevice, (void **)&desktop_device);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        hr = IDCompositionDesktopDevice_CreateTargetForHwnd(desktop_device, hwnd, TRUE, &target);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        IDCompositionDesktopDevice_CreateVisual(desktop_device, &visual);
        if (!i)
        {
            hr = IDCompositionDesktopDevice_CreateSurfaceFactory(desktop_device, (IUnknown *)device, &surface_factory);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            hr = IDCompositionSurfaceFactory_CreateSurface(surface_factory, 160, 120, DXGI_FORMAT_B8G8R8A8_UNORM,
                    DXGI_ALPHA_MODE_PREMULTIPLIED, &surface);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            render_surface_color(device, surface, 0.0f, 1.0f, 0.0f);
            IDCompositionVisual2_SetContent(visual, (IUnknown *)surface);
            IDCompositionSurface_Release(surface);
            IDCompositionSurfaceFactory_Release(surface_factory);
        }
        else
        {
            ID3D11Device_QueryInterface(device, &IID_IDXGIDevice, (void **)&dxgi_device);
            IDXGIDevice_GetAdapter(dxgi_device, &adapter);
            IDXGIAdapter_GetParent(adapter, &IID_IDXGIFactory2, (void **)&factory);
            hr = IDXGIFactory2_CreateSwapChainForComposition(factory, (IUnknown *)device, &swapchain_desc, NULL, &swapchain);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            IDXGIFactory2_Release(factory);
            IDXGIAdapter_Release(adapter);
            IDXGIDevice_Release(dxgi_device);
            IDXGISwapChain1_GetBuffer(swapchain, 0, &IID_ID3D11Texture2D, (void **)&buffer);
            ID3D11Device_CreateRenderTargetView(device, (ID3D11Resource *)buffer, NULL, &rtv);
            ID3D11Device_GetImmediateContext(device, &context);
            ID3D11DeviceContext_ClearRenderTargetView(context, rtv, green);
            ID3D11DeviceContext_Release(context);
            ID3D11RenderTargetView_Release(rtv);
            ID3D11Texture2D_Release(buffer);
            hr = IDXGISwapChain1_Present(swapchain, 0, 0);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            IDCompositionVisual2_SetContent(visual, (IUnknown *)swapchain);
            IDXGISwapChain1_Release(swapchain);
        }
        IDCompositionTarget_SetRoot(target, (IDCompositionVisual *)visual);
        commit_and_wait(desktop_device);
        color = wait_screen_pixel(hwnd, RGB(0, 0xff, 0));
        ok(color == RGB(0, 0xff, 0), "Got screen pixel %06lx.\n", color);

        /* the window paints itself again, late: its class paints the background, and the composition is back after it */
        pump_for(100);
        InvalidateRect(hwnd, NULL, TRUE);
        UpdateWindow(hwnd);
        color = wait_screen_pixel(hwnd, RGB(0, 0xff, 0));
        ok(color == RGB(0, 0xff, 0), "Got screen pixel %06lx after a late paint.\n", color);

        IDCompositionVisual2_Release(visual);
        IDCompositionTarget_Release(target);
        IDCompositionDesktopDevice_Release(desktop_device);
        DestroyWindow(hwnd);
        winetest_pop_context();
    }
    ID3D11Device_Release(device);
}

static BOOL color_is_near(COLORREF color, COLORREF expected)
{
    return abs(GetRValue(color) - GetRValue(expected)) <= 2 && abs(GetGValue(color) - GetGValue(expected)) <= 2
            && abs(GetBValue(color) - GetBValue(expected)) <= 2;
}

static void check_screen_pixel_(unsigned int line, HWND hwnd, int x, int y, COLORREF expected, const char *what)
{
    DWORD start = GetTickCount();
    POINT point = {x, y};
    COLORREF color;
    HDC dc;

    ClientToScreen(hwnd, &point);
    do
    {
        pump_for(50);
        dc = GetDC(NULL);
        color = GetPixel(dc, point.x, point.y);
        ReleaseDC(NULL, dc);
    } while (!color_is_near(color, expected) && GetTickCount() - start < 3000);
    ok_(__FILE__, line)(color_is_near(color, expected), "Got screen pixel %06lx, expected %06lx %s.\n", color, expected, what);
}
#define check_screen_pixel(a, b, c, d, e) check_screen_pixel_(__LINE__, a, b, c, d, e)

/* A translucent sheet of glass (a WinUI menu or flyout) shows what is behind it, whatever is done to the window. Wine composes it on
 * the GPU, into a surface of its own. */
static void test_dwm_alpha_sheet(void)
{
    static const float half_green[4] = {0.0f, 0.25f, 0.0f, 0.5f}, more_green[4] = {0.0f, 0.5f, 0.0f, 0.5f};
    static const float half_blue[4] = {0.0f, 0.0f, 0.5f, 0.5f};
    static const DXGI_SWAP_CHAIN_DESC1 swapchain_desc =
    {
        .Width = 160, .Height = 120, .Format = DXGI_FORMAT_B8G8R8A8_UNORM, .SampleDesc.Count = 1,
        .BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT, .BufferCount = 2, .SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL,
        .AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED,
    };
    static const char *names[] = {"sheet", "margins first"};
    HRESULT (WINAPI *pDwmExtendFrameIntoClientArea)(HWND, const int *);
    static const int margins[2][4] = {{-1, -1, -1, -1}, {4, 4, 4, 4}};
    IDCompositionDesktopDevice *desktop_device;
    IDCompositionVisual2 *visual;
    IDCompositionTarget *target;
    ID3D11RenderTargetView *rtv;
    ID3D11DeviceContext *context;
    IDXGISwapChain1 *swapchain;
    IDXGIDevice *dxgi_device;
    struct dcomp_stats stats;
    IDXGIFactory2 *factory;
    IDXGIAdapter *adapter;
    ID3D11Texture2D *buffer;
    WNDCLASSW wc = {0};
    ID3D11Device *device;
    HWND behind, hwnd;
    unsigned int i, j;
    HRESULT hr;

    pDwmExtendFrameIntoClientArea = (void *)GetProcAddress(LoadLibraryW(L"dwmapi.dll"), "DwmExtendFrameIntoClientArea");
    if (!pDCompositionCreateDevice2 || !pDwmExtendFrameIntoClientArea)
    {
        win_skip("DCompositionCreateDevice2() is unavailable.\n");
        return;
    }
    if (!(device = create_d3d11_device()))
    {
        skip("No D3D11 device.\n");
        return;
    }
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"dwm_sheet_behind";
    wc.hbrBackground = CreateSolidBrush(RGB(0xff, 0, 0));
    RegisterClassW(&wc);

    for (i = 0; i < ARRAY_SIZE(names); ++i)
    {
        winetest_push_context("%s", names[i]);
        behind = CreateWindowExW(WS_EX_TOPMOST, L"dwm_sheet_behind", L"dwm_sheet_behind", WS_POPUP | WS_VISIBLE,
                280, 40, 260, 220, NULL, NULL, NULL, NULL);
        UpdateWindow(behind);
        hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOREDIRECTIONBITMAP, L"static", L"dwm_alpha_sheet",
                WS_POPUP | WS_VISIBLE, 300, 60, 160, 120, NULL, NULL, NULL, NULL);
        ok(hwnd != NULL, "Failed to create window.\n");
        pDwmExtendFrameIntoClientArea(hwnd, margins[i]);
        /* the window has a surface now, which is not clear in the second case */
        UpdateWindow(hwnd);
        pump_for(200);

        ID3D11Device_QueryInterface(device, &IID_IDXGIDevice, (void **)&dxgi_device);
        IDXGIDevice_GetAdapter(dxgi_device, &adapter);
        IDXGIAdapter_GetParent(adapter, &IID_IDXGIFactory2, (void **)&factory);
        hr = IDXGIFactory2_CreateSwapChainForComposition(factory, (IUnknown *)device, &swapchain_desc, NULL, &swapchain);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        IDXGIFactory2_Release(factory);
        IDXGIAdapter_Release(adapter);
        IDXGIDevice_Release(dxgi_device);
        IDXGISwapChain1_GetBuffer(swapchain, 0, &IID_ID3D11Texture2D, (void **)&buffer);
        ID3D11Device_CreateRenderTargetView(device, (ID3D11Resource *)buffer, NULL, &rtv);
        ID3D11Texture2D_Release(buffer);
        ID3D11Device_GetImmediateContext(device, &context);

        hr = pDCompositionCreateDevice2((IUnknown *)device, &IID_IDCompositionDesktopDevice, (void **)&desktop_device);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        hr = IDCompositionDesktopDevice_CreateTargetForHwnd(desktop_device, hwnd, TRUE, &target);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        IDCompositionDesktopDevice_CreateVisual(desktop_device, &visual);
        IDCompositionVisual2_SetContent(visual, (IUnknown *)swapchain);
        IDCompositionTarget_SetRoot(target, (IDCompositionVisual *)visual);
        for (j = 0; j < 4; ++j)
        {
            ID3D11DeviceContext_ClearRenderTargetView(context, rtv, half_green);
            IDXGISwapChain1_Present(swapchain, 0, 0);
            if (!j) commit_and_wait(desktop_device);
            pump_for(50);
            if (i && !j) pDwmExtendFrameIntoClientArea(hwnd, margins[0]);
        }
        if (!strcmp(winetest_platform, "wine") && !GetPropW(hwnd, L"__wine_dwm_alpha"))
        {
            skip("No per-pixel alpha.\n");
            goto done;
        }
        check_screen_pixel(hwnd, 80, 60, RGB(0x80, 0x40, 0), "at first");

        /* moved: what it leaves shows what is behind it, where it comes it is blended */
        SetWindowPos(hwnd, 0, 360, 120, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        check_screen_pixel(hwnd, 150, 110, RGB(0x80, 0x40, 0), "after a move");
        check_screen_pixel(hwnd, -30, -30, RGB(0xff, 0, 0), "where it was");
        SetWindowPos(hwnd, 0, 300, 60, 140, 100, SWP_NOZORDER | SWP_NOACTIVATE);
        InvalidateRect(hwnd, NULL, TRUE);
        UpdateWindow(hwnd);
        ID3D11DeviceContext_ClearRenderTargetView(context, rtv, more_green);
        IDXGISwapChain1_Present(swapchain, 0, 0);
        check_screen_pixel(hwnd, 80, 60, RGB(0x80, 0x80, 0), "with a new size");
        check_screen_pixel(hwnd, 150, 60, RGB(0xff, 0, 0), "beside the smaller window");

        /* the window's region cuts it */
        SetWindowRgn(hwnd, CreateRectRgn(0, 0, 70, 100), TRUE);
        ID3D11DeviceContext_ClearRenderTargetView(context, rtv, half_blue);
        IDXGISwapChain1_Present(swapchain, 0, 0);
        check_screen_pixel(hwnd, 35, 50, RGB(0x80, 0, 0x80), "in the region");
        check_screen_pixel(hwnd, 105, 50, RGB(0xff, 0, 0), "outside the region");
        SetWindowRgn(hwnd, NULL, TRUE);
        ID3D11DeviceContext_ClearRenderTargetView(context, rtv, more_green);
        IDXGISwapChain1_Present(swapchain, 0, 0);
        check_screen_pixel(hwnd, 105, 50, RGB(0x80, 0x80, 0), "without a region");

        /* and its opacity applies, on top of the content's own */
        SetWindowLongW(hwnd, GWL_EXSTYLE, GetWindowLongW(hwnd, GWL_EXSTYLE) | WS_EX_LAYERED);
        SetLayeredWindowAttributes(hwnd, 0, 0x80, LWA_ALPHA);
        ID3D11DeviceContext_ClearRenderTargetView(context, rtv, half_blue);
        IDXGISwapChain1_Present(swapchain, 0, 0);
        check_screen_pixel(hwnd, 80, 60, RGB(0xbf, 0, 0x40), "at half opacity");
        SetLayeredWindowAttributes(hwnd, 0, 0xff, LWA_ALPHA);
        check_screen_pixel(hwnd, 80, 60, RGB(0x80, 0, 0x80), "at full opacity");

        if (get_dcomp_stats(swapchain, &stats))
        {
            trace("%I64u GPU and %I64u CPU compositions, reason %u.\n", stats.gpu_compositions, stats.cpu_compositions,
                    stats.gpu_scene_reason);
            if (stats.gpu_scene_reason != 1 && stats.gpu_scene_reason != 2 && GetPropW(hwnd, L"__wine_dcomp_argb"))
                ok(stats.gpu_compositions > stats.cpu_compositions, "Got %I64u GPU and %I64u CPU compositions.\n",
                        stats.gpu_compositions, stats.cpu_compositions);
        }
done:
        IDCompositionVisual2_Release(visual);
        IDCompositionTarget_Release(target);
        IDCompositionDesktopDevice_Release(desktop_device);
        ID3D11RenderTargetView_Release(rtv);
        ID3D11DeviceContext_Release(context);
        IDXGISwapChain1_Release(swapchain);
        DestroyWindow(hwnd);
        DestroyWindow(behind);
        winetest_pop_context();
    }
    ID3D11Device_Release(device);
    UnregisterClassW(L"dwm_sheet_behind", GetModuleHandleW(NULL));
    DeleteObject(wc.hbrBackground);
}

static void test_dwm_alpha_gl(void)
{
    PIXELFORMATDESCRIPTOR pfd = {.nSize = sizeof(pfd), .nVersion = 1,
            .dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER, .iPixelType = PFD_TYPE_RGBA,
            .cColorBits = 32, .cAlphaBits = 8};
    WNDCLASSW wc = {0};
    HGLRC (WINAPI *pwglCreateContext)(HDC);
    BOOL (WINAPI *pwglMakeCurrent)(HDC, HGLRC);
    BOOL (WINAPI *pwglDeleteContext)(HGLRC);
    void (WINAPI *pglClearColor)(float, float, float, float);
    void (WINAPI *pglClear)(unsigned int);
    HMODULE opengl32;
    COLORREF color;
    HGLRC ctx;
    HWND hwnd;
    int format;
    HDC dc;

    if (!(opengl32 = LoadLibraryW(L"opengl32.dll")))
    {
        skip("No opengl32.\n");
        return;
    }
    /* a class that paints nothing itself: the GL content is all there is */
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"dwm_alpha_gl_class";
    RegisterClassW(&wc);
    pwglCreateContext = (void *)GetProcAddress(opengl32, "wglCreateContext");
    pwglMakeCurrent = (void *)GetProcAddress(opengl32, "wglMakeCurrent");
    pwglDeleteContext = (void *)GetProcAddress(opengl32, "wglDeleteContext");
    pglClearColor = (void *)GetProcAddress(opengl32, "glClearColor");
    pglClear = (void *)GetProcAddress(opengl32, "glClear");

    hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOREDIRECTIONBITMAP, L"dwm_alpha_gl_class", L"dwm_alpha_gl",
            WS_POPUP | WS_VISIBLE, 300, 60, 160, 120, NULL, NULL, NULL, NULL);
    ok(hwnd != NULL, "Failed to create window.\n");
    SetPropW(hwnd, L"__wine_dwm_alpha", (HANDLE)1);
    dc = GetDC(hwnd);
    format = ChoosePixelFormat(dc, &pfd);
    if (!format || !SetPixelFormat(dc, format, &pfd) || !(ctx = pwglCreateContext(dc)))
    {
        skip("No OpenGL context.\n");
        goto done;
    }
    ok(pwglMakeCurrent(dc, ctx), "wglMakeCurrent failed.\n");
    pglClearColor(0.0f, 1.0f, 0.0f, 1.0f);
    pglClear(0x4000 /* GL_COLOR_BUFFER_BIT */);
    SwapBuffers(dc);
    pglClear(0x4000);
    SwapBuffers(dc);
    color = wait_screen_pixel(hwnd, RGB(0, 0xff, 0));
    ok(color == RGB(0, 0xff, 0), "Got screen pixel %06lx.\n", color);
    /* the window is not presented through GDI: its client surface keeps being copied to it */
    ok(!GetPropW(hwnd, L"__wine_dcomp_gdi_present"), "The window is marked as presented through GDI.\n");
    pwglMakeCurrent(NULL, NULL);
    pwglDeleteContext(ctx);

done:
    ReleaseDC(hwnd, dc);
    DestroyWindow(hwnd);
    UnregisterClassW(L"dwm_alpha_gl_class", GetModuleHandleW(NULL));
    FreeLibrary(opengl32);
}

/* IDCompositionVisualDebug and IDCompositionVisual3 are the visual itself; SetVisible(FALSE) and SetOpacity(0) take a visual
 * out of the picture, and the visual behind it shows. The Windows App SDK sets the backdrop of its popups this way. */
static void test_visual3(void)
{
    static const unsigned int window_size = 200, surface_size = 100;
    static const D2D_MATRIX_4X4_F identity = {{{1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f,
            0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f}}};
    IDCompositionSurface *back_surface, *front_surface;
    IDCompositionVisual2 *back_visual, *front_visual, *kept_visual;
    IDCompositionSurfaceFactory *surface_factory;
    IDCompositionDesktopDevice *desktop_device;
    IDCompositionVisualDebug *visual_debug;
    IDCompositionVisual3 *visual3;
    ID3D11Device *d3d11_device;
    IDCompositionTarget *target;
    D3D_FEATURE_LEVEL feature_level;
    IUnknown *unknown;
    ULONG refcount;
    HRESULT hr;
    HWND hwnd;

    hwnd = CreateWindowExW(WS_EX_TOPMOST, L"static", L"dcomp_visual3",
            WS_OVERLAPPED | WS_VISIBLE, 0, 0, window_size, window_size, NULL, NULL, NULL, NULL);
    ok(hwnd != NULL, "Failed to create window.\n");
    if (!hwnd)
        return;
    MoveWindow(hwnd, 0, 0, window_size, window_size, TRUE);

    hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, NULL, 0,
            D3D11_SDK_VERSION, &d3d11_device, &feature_level, NULL);
    if (FAILED(hr))
        hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_WARP, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, NULL, 0,
                D3D11_SDK_VERSION, &d3d11_device, &feature_level, NULL);
    ok(hr == S_OK, "Failed to create D3D11 device, hr %#lx.\n", hr);
    if (FAILED(hr))
    {
        DestroyWindow(hwnd);
        return;
    }

    hr = pDCompositionCreateDevice2((IUnknown *)d3d11_device, &IID_IDCompositionDesktopDevice,
            (void **)&desktop_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_CreateVisual(desktop_device, &back_visual);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_CreateVisual(desktop_device, &front_visual);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    hr = IDCompositionVisual2_QueryInterface(front_visual, &IID_IDCompositionVisual3, (void **)&visual3);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    ok((void *)visual3 == (void *)front_visual, "Got %p, expected %p.\n", visual3, front_visual);
    hr = IDCompositionVisual2_QueryInterface(front_visual, &IID_IDCompositionVisualDebug, (void **)&visual_debug);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    ok((void *)visual_debug == (void *)front_visual, "Got %p, expected %p.\n", visual_debug, front_visual);
    IDCompositionVisualDebug_Release(visual_debug);
    hr = IDCompositionVisual3_QueryInterface(visual3, &IID_IUnknown, (void **)&unknown);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    ok((void *)unknown == (void *)front_visual, "Got %p, expected %p.\n", unknown, front_visual);
    IUnknown_Release(unknown);

    hr = IDCompositionVisual3_SetDepthMode(visual3, DCOMPOSITION_DEPTH_MODE_TREE);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionVisual3_SetOffsetZ(visual3, 0.0f);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionVisual3_SetTransform3D(visual3, &identity);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    /* the Windows App SDK clears the 3D transform object of a visual with NULL */
    hr = IDCompositionVisual3_SetTransform3D_1(visual3, NULL);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    hr = IDCompositionDesktopDevice_CreateTargetForHwnd(desktop_device, hwnd, TRUE, &target);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_CreateSurfaceFactory(desktop_device, (IUnknown *)d3d11_device, &surface_factory);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionSurfaceFactory_CreateSurface(surface_factory, surface_size, surface_size,
            DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED, &back_surface);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionSurfaceFactory_CreateSurface(surface_factory, surface_size, surface_size,
            DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED, &front_surface);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    render_surface_color(d3d11_device, back_surface, 0.0f, 1.0f, 0.0f);
    render_surface_color(d3d11_device, front_surface, 1.0f, 1.0f, 0.0f);

    /* green behind, yellow in front */
    hr = IDCompositionVisual2_SetContent(back_visual, (IUnknown *)back_surface);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionVisual2_SetContent(front_visual, (IUnknown *)front_surface);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionVisual2_AddVisual(back_visual, (IDCompositionVisual *)front_visual, FALSE, NULL);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionTarget_SetRoot(target, (IDCompositionVisual *)back_visual);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_Commit(desktop_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_WaitForCommitCompletion(desktop_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    expect_rendered_color(hwnd, 50, 50, RGB(0xff, 0xff, 0x00));

    hr = IDCompositionVisual3_SetVisible(visual3, FALSE);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_Commit(desktop_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_WaitForCommitCompletion(desktop_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    expect_rendered_color(hwnd, 50, 50, RGB(0x00, 0xff, 0x00));

    hr = IDCompositionVisual3_SetVisible(visual3, TRUE);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_Commit(desktop_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_WaitForCommitCompletion(desktop_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    expect_rendered_color(hwnd, 50, 50, RGB(0xff, 0xff, 0x00));

    hr = IDCompositionVisual3_SetOpacity(visual3, 0.0f);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_Commit(desktop_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_WaitForCommitCompletion(desktop_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    expect_rendered_color(hwnd, 50, 50, RGB(0x00, 0xff, 0x00));

    hr = IDCompositionVisual3_SetOpacity(visual3, 1.0f);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_Commit(desktop_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_WaitForCommitCompletion(desktop_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    expect_rendered_color(hwnd, 50, 50, RGB(0xff, 0xff, 0x00));

    hr = IDCompositionVisual2_RemoveVisual(back_visual, (IDCompositionVisual *)front_visual);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_Commit(desktop_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_WaitForCommitCompletion(desktop_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    expect_rendered_color(hwnd, 50, 50, RGB(0x00, 0xff, 0x00));

    /* A child stays in its parent after its last Release (the Windows App Runtime releases the visual opened from a popup's
     * backdrop handle right after adding it), and goes when it is taken out; the device's last Release below shows it went. */
    hr = IDCompositionDesktopDevice_CreateVisual(desktop_device, &kept_visual);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionVisual2_SetContent(kept_visual, (IUnknown *)front_surface);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionVisual2_AddVisual(back_visual, (IDCompositionVisual *)kept_visual, FALSE, NULL);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    refcount = IDCompositionVisual2_Release(kept_visual);
    ok(!refcount, "Got unexpected refcount %lu.\n", refcount);
    hr = IDCompositionDesktopDevice_Commit(desktop_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_WaitForCommitCompletion(desktop_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    expect_rendered_color(hwnd, 50, 50, RGB(0xff, 0xff, 0x00));

    hr = IDCompositionVisual2_RemoveAllVisuals(back_visual);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_Commit(desktop_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_WaitForCommitCompletion(desktop_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    expect_rendered_color(hwnd, 50, 50, RGB(0x00, 0xff, 0x00));

    IDCompositionVisual3_Release(visual3);
    IDCompositionVisual2_SetContent(front_visual, NULL);
    IDCompositionVisual2_SetContent(back_visual, NULL);
    IDCompositionTarget_SetRoot(target, NULL);
    IDCompositionSurface_Release(front_surface);
    IDCompositionSurface_Release(back_surface);
    IDCompositionSurfaceFactory_Release(surface_factory);
    IDCompositionTarget_Release(target);
    IDCompositionVisual2_Release(front_visual);
    IDCompositionVisual2_Release(back_visual);
    refcount = IDCompositionDesktopDevice_Release(desktop_device);
    ok(!refcount, "Device has %lu references left.\n", refcount);
    ID3D11Device_Release(d3d11_device);
    DestroyWindow(hwnd);
}

/* pixel (x, y) of a texture through a staging copy on its own device; 0xdeadbeef on failure */
static DWORD get_texture_pixel(ID3D11Texture2D *texture, unsigned int x, unsigned int y)
{
    D3D11_MAPPED_SUBRESOURCE map;
    D3D11_TEXTURE2D_DESC desc;
    ID3D11DeviceContext *context;
    ID3D11Texture2D *staging;
    ID3D11Device *device;
    DWORD value = 0xdeadbeef;

    ID3D11Texture2D_GetDesc(texture, &desc);
    if (x >= desc.Width || y >= desc.Height)
        return value;
    desc.MipLevels = desc.ArraySize = 1;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    desc.MiscFlags = 0;
    ID3D11Texture2D_GetDevice(texture, &device);
    if (SUCCEEDED(ID3D11Device_CreateTexture2D(device, &desc, NULL, &staging)))
    {
        ID3D11Device_GetImmediateContext(device, &context);
        ID3D11DeviceContext_CopyResource(context, (ID3D11Resource *)staging, (ID3D11Resource *)texture);
        if (SUCCEEDED(ID3D11DeviceContext_Map(context, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &map)))
        {
            value = ((DWORD *)((BYTE *)map.pData + y * map.RowPitch))[x];
            ID3D11DeviceContext_Unmap(context, (ID3D11Resource *)staging, 0);
        }
        ID3D11DeviceContext_Release(context);
        ID3D11Texture2D_Release(staging);
    }
    ID3D11Device_Release(device);
    return value;
}

/* The first frame of a scene the GPU route can take is composed on the CPU, and the route's program is compiled after
 * it. What the application draws next, with the shaders it had set before, still arrives (it was black: BGFX-16). */
static void test_gpu_scene_program(void)
{
    static const D3D11_INPUT_ELEMENT_DESC layout_desc[] =
    {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
    };
    static const DWORD default_vs_code[] =
    {
#if 0
        float4 main(float4 position : POSITION) : SV_POSITION
        {
            return position;
        }
#endif
        0x43425844, 0x4fb19b86, 0x955fa240, 0x1a630688, 0x24eb9db4, 0x00000001, 0x000001e0, 0x00000006,
        0x00000038, 0x00000084, 0x000000d0, 0x00000134, 0x00000178, 0x000001ac, 0x53414e58, 0x00000044,
        0x00000044, 0xfffe0200, 0x00000020, 0x00000024, 0x00240000, 0x00240000, 0x00240000, 0x00240000,
        0x00240000, 0xfffe0200, 0x0200001f, 0x80000005, 0x900f0000, 0x02000001, 0xc00f0000, 0x80e40000,
        0x0000ffff, 0x50414e58, 0x00000044, 0x00000044, 0xfffe0200, 0x00000020, 0x00000024, 0x00240000,
        0x00240000, 0x00240000, 0x00240000, 0x00240000, 0xfffe0200, 0x0200001f, 0x80000005, 0x900f0000,
        0x02000001, 0xc00f0000, 0x80e40000, 0x0000ffff, 0x396e6f41, 0x0000005c, 0x0000005c, 0xfffe0200,
        0x00000034, 0x00000028, 0x00240000, 0x00240000, 0x00240000, 0x00240000, 0x00240001, 0x00000000,
        0xfffe0200, 0x0200001f, 0x80000005, 0x900f0000, 0x04000004, 0xc0030000, 0x90ff0000, 0xa0e40000,
        0x90e40000, 0x02000001, 0xc00c0000, 0x90e40000, 0x0000ffff, 0x52444853, 0x0000003c, 0x00010040,
        0x0000000f, 0x0300005f, 0x001010f2, 0x00000000, 0x04000067, 0x001020f2, 0x00000000, 0x00000001,
        0x05000036, 0x001020f2, 0x00000000, 0x00101e46, 0x00000000, 0x0100003e, 0x4e475349, 0x0000002c,
        0x00000001, 0x00000008, 0x00000020, 0x00000000, 0x00000000, 0x00000003, 0x00000000, 0x00000f0f,
        0x49534f50, 0x4e4f4954, 0xababab00, 0x4e47534f, 0x0000002c, 0x00000001, 0x00000008, 0x00000020,
        0x00000000, 0x00000001, 0x00000003, 0x00000000, 0x0000000f, 0x505f5653, 0x5449534f, 0x004e4f49,
    };
    static const DWORD ps_color_code[] =
    {
#if 0
        float4 color;

        float4 main() : SV_TARGET
        {
            return color;
        }
#endif
        0x43425844, 0xe7ffb369, 0x72bb84ee, 0x6f684dcd, 0xd367d788, 0x00000001, 0x00000158, 0x00000005,
        0x00000034, 0x00000080, 0x000000cc, 0x00000114, 0x00000124, 0x53414e58, 0x00000044, 0x00000044,
        0xffff0200, 0x00000014, 0x00000030, 0x00240001, 0x00300000, 0x00300000, 0x00240000, 0x00300000,
        0x00000000, 0x00000001, 0x00000000, 0xffff0200, 0x02000001, 0x800f0800, 0xa0e40000, 0x0000ffff,
        0x396e6f41, 0x00000044, 0x00000044, 0xffff0200, 0x00000014, 0x00000030, 0x00240001, 0x00300000,
        0x00300000, 0x00240000, 0x00300000, 0x00000000, 0x00000001, 0x00000000, 0xffff0200, 0x02000001,
        0x800f0800, 0xa0e40000, 0x0000ffff, 0x52444853, 0x00000040, 0x00000040, 0x00000010, 0x04000059,
        0x00208e46, 0x00000000, 0x00000001, 0x03000065, 0x001020f2, 0x00000000, 0x06000036, 0x001020f2,
        0x00000000, 0x00208e46, 0x00000000, 0x00000000, 0x0100003e, 0x4e475349, 0x00000008, 0x00000000,
        0x00000008, 0x4e47534f, 0x0000002c, 0x00000001, 0x00000008, 0x00000020, 0x00000000, 0x00000000,
        0x00000003, 0x00000000, 0x0000000f, 0x545f5653, 0x45475241, 0xabab0054,
    };
    static const float quad[] = {-1.0f, -1.0f, 0.0f, -1.0f, 1.0f, 0.0f, 1.0f, -1.0f, 0.0f, 1.0f, 1.0f, 0.0f};
    static const float green[4] = {0.0f, 1.0f, 0.0f, 1.0f}, red[4] = {1.0f, 0.0f, 0.0f, 1.0f}, black[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    D3D11_TEXTURE2D_DESC texture_desc = {64, 64, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT,
            D3D11_BIND_RENDER_TARGET};
    D3D11_BUFFER_DESC vb_desc = {sizeof(quad), D3D11_USAGE_DEFAULT, D3D11_BIND_VERTEX_BUFFER};
    D3D11_BUFFER_DESC cb_desc = {sizeof(green), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER};
    D3D11_SUBRESOURCE_DATA vb_data = {quad}, cb_data = {green};
    D3D11_VIEWPORT viewport = {0.0f, 0.0f, 64.0f, 64.0f, 0.0f, 1.0f};
    IDCompositionSurfaceFactory *surface_factory;
    IDCompositionDesktopDevice *desktop_device;
    unsigned int stride = 12, offset = 0;
    IDCompositionSurface *surface;
    ID3D11DeviceContext *context;
    IDCompositionVisual2 *visual;
    ID3D11RenderTargetView *rtv;
    IDCompositionTarget *target;
    ID3D11InputLayout *layout;
    ID3D11Texture2D *texture;
    ID3D11VertexShader *vs;
    ID3D11PixelShader *ps;
    ID3D11Buffer *vb, *cb;
    ID3D11Device *device;
    DWORD colour;
    HWND hwnd;
    HRESULT hr;

    if (!pDCompositionCreateDevice2 || !(device = create_d3d11_device()))
    {
        skip("No device.\n");
        return;
    }
    hwnd = CreateWindowExW(WS_EX_TOPMOST, L"static", L"dcomp_gpu_program", WS_POPUP | WS_VISIBLE, 0, 0, 100, 100,
            NULL, NULL, NULL, NULL);
    hr = pDCompositionCreateDevice2((IUnknown *)device, &IID_IDCompositionDesktopDevice, (void **)&desktop_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_CreateTargetForHwnd(desktop_device, hwnd, TRUE, &target);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    IDCompositionDesktopDevice_CreateVisual(desktop_device, &visual);
    hr = IDCompositionDesktopDevice_CreateSurfaceFactory(desktop_device, (IUnknown *)device, &surface_factory);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionSurfaceFactory_CreateSurface(surface_factory, 80, 80, DXGI_FORMAT_B8G8R8A8_UNORM,
            DXGI_ALPHA_MODE_PREMULTIPLIED, &surface);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    render_surface_color(device, surface, 0.0f, 0.5f, 1.0f);
    IDCompositionVisual2_SetContent(visual, (IUnknown *)surface);

    ID3D11Device_GetImmediateContext(device, &context);
    ID3D11Device_CreateTexture2D(device, &texture_desc, NULL, &texture);
    ID3D11Device_CreateRenderTargetView(device, (ID3D11Resource *)texture, NULL, &rtv);
    ID3D11Device_CreateInputLayout(device, layout_desc, ARRAY_SIZE(layout_desc), default_vs_code,
            sizeof(default_vs_code), &layout);
    hr = ID3D11Device_CreateVertexShader(device, default_vs_code, sizeof(default_vs_code), NULL, &vs);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = ID3D11Device_CreatePixelShader(device, ps_color_code, sizeof(ps_color_code), NULL, &ps);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    ID3D11Device_CreateBuffer(device, &vb_desc, &vb_data, &vb);
    ID3D11Device_CreateBuffer(device, &cb_desc, &cb_data, &cb);
    ID3D11DeviceContext_IASetInputLayout(context, layout);
    ID3D11DeviceContext_IASetPrimitiveTopology(context, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    ID3D11DeviceContext_IASetVertexBuffers(context, 0, 1, &vb, &stride, &offset);
    ID3D11DeviceContext_VSSetShader(context, vs, NULL, 0);
    ID3D11DeviceContext_PSSetShader(context, ps, NULL, 0);
    ID3D11DeviceContext_PSSetConstantBuffers(context, 0, 1, &cb);
    ID3D11DeviceContext_OMSetRenderTargets(context, 1, &rtv, NULL);
    ID3D11DeviceContext_RSSetViewports(context, 1, &viewport);
    ID3D11DeviceContext_Draw(context, 4, 0);
    colour = get_texture_pixel(texture, 32, 32);
    ok(colour == 0xff00ff00, "Got %#lx before the scene.\n", colour);

    ID3D11DeviceContext_Draw(context, 4, 0);
    IDCompositionTarget_SetRoot(target, (IDCompositionVisual *)visual);
    commit_and_wait(desktop_device);
    /* no state changes here but the constant and the clear */
    ID3D11DeviceContext_ClearRenderTargetView(context, rtv, black);
    ID3D11DeviceContext_UpdateSubresource(context, (ID3D11Resource *)cb, 0, NULL, red, 0, 0);
    ID3D11DeviceContext_Draw(context, 4, 0);
    colour = get_texture_pixel(texture, 32, 32);
    ok(colour == 0xffff0000, "Got %#lx after the scene's first frame.\n", colour);

    ID3D11DeviceContext_ClearState(context);
    ID3D11Buffer_Release(cb);
    ID3D11Buffer_Release(vb);
    ID3D11PixelShader_Release(ps);
    ID3D11VertexShader_Release(vs);
    ID3D11InputLayout_Release(layout);
    ID3D11RenderTargetView_Release(rtv);
    ID3D11Texture2D_Release(texture);
    ID3D11DeviceContext_Release(context);
    IDCompositionSurface_Release(surface);
    IDCompositionSurfaceFactory_Release(surface_factory);
    IDCompositionVisual2_Release(visual);
    IDCompositionTarget_Release(target);
    IDCompositionDesktopDevice_Release(desktop_device);
    ID3D11Device_Release(device);
    DestroyWindow(hwnd);
}

/* BeginDraw(rect), a Direct2D Clear of the whole target it hands out (no clip), EndDraw. With subresource, the d2d target is
 * made from IDXGIResource1::CreateSubresourceSurface of the texture, as the Windows App SDK's compositor does. For a partial
 * rect the texture is read before EndDraw: the clear colour inside, something else right of the rectangle (Windows hands out
 * an atlas and reads zero there, Wine a texture of its own of the surface's size). */
static void clear_surface_d2d(ID2D1DeviceContext *context, IDCompositionSurface *surface, const RECT *rect,
        BOOL subresource, const D2D1_COLOR_F *colour, DWORD bgra)
{
    D2D1_BITMAP_PROPERTIES1 props = {{DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED}, 96.0f, 96.0f,
            D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW, NULL};
    IDXGISurface2 *sub_surface = NULL;
    IDXGISurface *dxgi_surface;
    IDXGIResource1 *resource;
    ID3D11Texture2D *texture;
    ID2D1Bitmap1 *bitmap;
    POINT offset;
    HRESULT hr;

    hr = IDCompositionSurface_BeginDraw(surface, rect, &IID_ID3D11Texture2D, (void **)&texture, &offset);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    if (FAILED(hr))
        return;
    if (subresource)
    {
        hr = ID3D11Texture2D_QueryInterface(texture, &IID_IDXGIResource1, (void **)&resource);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        hr = IDXGIResource1_CreateSubresourceSurface(resource, 0, &sub_surface);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        IDXGIResource1_Release(resource);
        dxgi_surface = (IDXGISurface *)sub_surface;
    }
    else
    {
        hr = ID3D11Texture2D_QueryInterface(texture, &IID_IDXGISurface, (void **)&dxgi_surface);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    }
    if (SUCCEEDED(hr))
    {
        hr = ID2D1DeviceContext_CreateBitmapFromDxgiSurface(context, dxgi_surface, &props, &bitmap);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        if (SUCCEEDED(hr))
        {
            ID2D1DeviceContext_SetTarget(context, (ID2D1Image *)bitmap);
            ID2D1DeviceContext_BeginDraw(context);
            ID2D1DeviceContext_Clear(context, colour);
            hr = ID2D1DeviceContext_EndDraw(context, NULL, NULL);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            ID2D1DeviceContext_SetTarget(context, NULL);
            ID2D1Bitmap1_Release(bitmap);
            if (rect)
            {
                unsigned int width = rect->right - rect->left, height = rect->bottom - rect->top;
                DWORD inside = get_texture_pixel(texture, offset.x + width / 2, offset.y + height / 2);
                DWORD outside = get_texture_pixel(texture, offset.x + width + 2, offset.y + height / 2);

                ok(inside == bgra, "Got inside %#lx, expected %#lx.\n", inside, bgra);
                ok(outside != bgra && outside != 0xdeadbeef, "Got outside %#lx.\n", outside);
            }
        }
        IDXGISurface_Release(dxgi_surface);
    }
    ID3D11Texture2D_Release(texture);
    hr = IDCompositionSurface_EndDraw(surface);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
}

/* fills the w x h rectangle at offset of a texture with bgra, through UpdateSubresource (nothing else is written) */
static void fill_texture_rect(ID3D11Device *device, ID3D11Texture2D *texture, POINT offset, unsigned int w, unsigned int h,
        DWORD bgra)
{
    ID3D11DeviceContext *context;
    D3D11_BOX box;
    DWORD *data;
    unsigned int i;

    if (!(data = malloc(w * h * sizeof(*data))))
        return;
    for (i = 0; i < w * h; ++i)
        data[i] = bgra;
    box.left = offset.x;
    box.top = offset.y;
    box.front = 0;
    box.right = offset.x + w;
    box.bottom = offset.y + h;
    box.back = 1;
    ID3D11Device_GetImmediateContext(device, &context);
    ID3D11DeviceContext_UpdateSubresource(context, (ID3D11Resource *)texture, 0, &box, data, w * sizeof(*data), 0);
    ID3D11DeviceContext_Release(context);
    free(data);
}

/* BeginDraw(a), a filled red, a nested BeginDraw(b) (NULL: the whole surface), b filled green when fill_b, EndDraw */
static void nested_draw(ID3D11Device *device, IDCompositionSurface *surface, const RECT *a, const RECT *b, BOOL fill_b)
{
    ID3D11Texture2D *first, *second;
    POINT offset;
    HRESULT hr;

    hr = IDCompositionSurface_BeginDraw(surface, a, &IID_ID3D11Texture2D, (void **)&first, &offset);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    if (FAILED(hr))
        return;
    fill_texture_rect(device, first, offset, a->right - a->left, a->bottom - a->top, 0xffff0000);
    hr = IDCompositionSurface_BeginDraw(surface, b, &IID_ID3D11Texture2D, (void **)&second, &offset);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    if (SUCCEEDED(hr))
    {
        ok(second == first, "Got a different texture.\n");
        if (fill_b)
            fill_texture_rect(device, second, offset, b->right - b->left, b->bottom - b->top, 0xff00ff00);
        ID3D11Texture2D_Release(second);
    }
    ID3D11Texture2D_Release(first);
    hr = IDCompositionSurface_EndDraw(surface);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
}

/* Direct2D drawing on what a partial BeginDraw hands out stays inside the update rectangle, a Clear of the whole target
 * included: the rest of the surface keeps its content. Notepad's compositor redraws one button of its menu strip this way. */
static void test_surface_partial_clear(void)
{
    static const unsigned int window_size = 200, surface_size = 100;
    static const D2D1_COLOR_F red = {1.0f, 0.0f, 0.0f, 1.0f}, blue = {0.0f, 0.0f, 1.0f, 1.0f};
    IDCompositionSurfaceFactory *surface_factory;
    IDCompositionDesktopDevice *desktop_device;
    ID2D1DeviceContext *d2d_context;
    IDCompositionDevice *dcomp_device;
    IDCompositionSurface *surface;
    ID3D11Device *d3d11_device;
    IDCompositionTarget *target;
    IDCompositionVisual *visual;
    ID2D1Factory1 *d2d_factory;
    IDXGIDevice *dxgi_device;
    ID2D1Device *d2d_device;
    unsigned int i;
    ULONG refcount;
    HRESULT hr;
    HWND hwnd;
    RECT rect;

    hwnd = CreateWindowExW(WS_EX_TOPMOST, L"static", L"dcomp_surface_partial_clear",
            WS_OVERLAPPED | WS_VISIBLE, 0, 0, window_size, window_size, NULL, NULL, NULL, NULL);
    ok(hwnd != NULL, "Failed to create window.\n");
    if (!hwnd)
        return;
    MoveWindow(hwnd, 0, 0, window_size, window_size, TRUE);

    hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, NULL, 0,
            D3D11_SDK_VERSION, &d3d11_device, NULL, NULL);
    if (FAILED(hr))
        hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_WARP, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, NULL, 0,
                D3D11_SDK_VERSION, &d3d11_device, NULL, NULL);
    if (FAILED(hr))
    {
        skip("Failed to create a D3D11 device, hr %#lx.\n", hr);
        DestroyWindow(hwnd);
        return;
    }
    hr = ID3D11Device_QueryInterface(d3d11_device, &IID_IDXGIDevice, (void **)&dxgi_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &IID_ID2D1Factory1, NULL, (void **)&d2d_factory);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = ID2D1Factory1_CreateDevice(d2d_factory, dxgi_device, &d2d_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = ID2D1Device_CreateDeviceContext(d2d_device, D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &d2d_context);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    hr = pDCompositionCreateDevice2((IUnknown *)d3d11_device, &IID_IDCompositionDesktopDevice,
            (void **)&desktop_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_CreateTargetForHwnd(desktop_device, hwnd, TRUE, &target);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_QueryInterface(desktop_device, &IID_IDCompositionDevice, (void **)&dcomp_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDevice_CreateVisual(dcomp_device, &visual);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_CreateSurfaceFactory(desktop_device, (IUnknown *)d3d11_device, &surface_factory);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionSurfaceFactory_CreateSurface(surface_factory, surface_size, surface_size,
            DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED, &surface);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionVisual_SetContent(visual, (IUnknown *)surface);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionTarget_SetRoot(target, visual);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    for (i = 0; i < 2; ++i)
    {
        winetest_push_context(i ? "subresource surface" : "texture surface");

        render_surface_color(d3d11_device, surface, 0.0f, 1.0f, 0.0f);
        hr = IDCompositionDesktopDevice_Commit(desktop_device);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        hr = IDCompositionDesktopDevice_WaitForCommitCompletion(desktop_device);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        expect_rendered_color(hwnd, 75, 75, RGB(0, 0xff, 0));

        SetRect(&rect, 10, 10, 40, 40);
        clear_surface_d2d(d2d_context, surface, &rect, i, &red, 0xffff0000);
        hr = IDCompositionDesktopDevice_Commit(desktop_device);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        hr = IDCompositionDesktopDevice_WaitForCommitCompletion(desktop_device);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        expect_rendered_color(hwnd, 25, 25, RGB(0xff, 0, 0));
        expect_rendered_color(hwnd, 75, 75, RGB(0, 0xff, 0));
        expect_rendered_color(hwnd, 45, 25, RGB(0, 0xff, 0));

        /* the next draw of the whole surface is not confined to the earlier rectangle */
        clear_surface_d2d(d2d_context, surface, NULL, i, &blue, 0xff0000ff);
        hr = IDCompositionDesktopDevice_Commit(desktop_device);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        hr = IDCompositionDesktopDevice_WaitForCommitCompletion(desktop_device);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        expect_rendered_color(hwnd, 25, 25, RGB(0, 0, 0xff));
        expect_rendered_color(hwnd, 75, 75, RGB(0, 0, 0xff));

        winetest_pop_context();
    }

    /* a Direct3D clear of the whole texture a partial BeginDraw hands out changes only the rectangle (BNPAD-9: Notepad's
     * compositor redraws one item of a menu, and the other items vanished) */
    SetRect(&rect, 60, 60, 90, 90);
    render_surface_rect_color(d3d11_device, surface, &rect, 1.0f, 1.0f, 0.0f);
    hr = IDCompositionDesktopDevice_Commit(desktop_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_WaitForCommitCompletion(desktop_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    expect_rendered_color(hwnd, 75, 75, RGB(0xff, 0xff, 0));
    expect_rendered_color(hwnd, 25, 25, RGB(0, 0, 0xff));
    expect_rendered_color(hwnd, 50, 75, RGB(0, 0, 0xff));
    expect_rendered_color(hwnd, 95, 95, RGB(0, 0, 0xff));

    /* A BeginDraw nested in a partial one hands out the same texture, and what is drawn in either rectangle reaches the
     * surface; pixels drawn in neither keep the surface's content: the nested rectangle when not drawn, the corners of the
     * two rectangles' bounding box, the rest of the surface after a nested BeginDraw(NULL). Measured on Windows 11
     * (WineExplorer's tests/uwp/alpc/dcomp-nested-probe.cpp). */
    for (i = 0; i < 3; ++i)
    {
        static const RECT a = {10, 10, 40, 40}, b = {30, 30, 70, 70};

        winetest_push_context("nested %u", i);
        render_surface_color(d3d11_device, surface, 0.0f, 0.0f, 1.0f);
        nested_draw(d3d11_device, surface, &a, i == 2 ? NULL : &b, i == 0);
        hr = IDCompositionDesktopDevice_Commit(desktop_device);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        hr = IDCompositionDesktopDevice_WaitForCommitCompletion(desktop_device);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        expect_rendered_color(hwnd, 15, 15, RGB(0xff, 0, 0));
        expect_rendered_color(hwnd, 35, 35, i == 0 ? RGB(0, 0xff, 0) : RGB(0xff, 0, 0));
        expect_rendered_color(hwnd, 60, 60, i == 0 ? RGB(0, 0xff, 0) : RGB(0, 0, 0xff));
        expect_rendered_color(hwnd, 60, 15, RGB(0, 0, 0xff));
        expect_rendered_color(hwnd, 15, 60, RGB(0, 0, 0xff));
        expect_rendered_color(hwnd, 85, 85, RGB(0, 0, 0xff));
        winetest_pop_context();
    }

    IDCompositionVisual_SetContent(visual, NULL);
    IDCompositionSurface_Release(surface);
    IDCompositionSurfaceFactory_Release(surface_factory);
    IDCompositionTarget_Release(target);
    IDCompositionVisual_Release(visual);
    IDCompositionDevice_Release(dcomp_device);
    IDCompositionDesktopDevice_Release(desktop_device);
    ID2D1DeviceContext_Release(d2d_context);
    ID2D1Device_Release(d2d_device);
    ID2D1Factory1_Release(d2d_factory);
    IDXGIDevice_Release(dxgi_device);
    refcount = ID3D11Device_Release(d3d11_device);
    ok(!refcount, "Device has %lu references left.\n", refcount);
    DestroyWindow(hwnd);
}

typedef HRESULT (STDMETHODCALLTYPE *open_shared_t)(void *iface, HANDLE handle, REFIID iid, void **out);

static HRESULT open_shared(IDCompositionDesktopDevice *device, HANDLE handle, REFIID iid, void **out)
{
    /* the private OpenSharedObject of IDCompositionDesktopDevice (include/wine/dcomp_shared.h), see test_shared_visual() */
    return (*(open_shared_t **)device)[WINE_DCOMP_OPEN_SHARED_OBJECT_SLOT](device, handle, iid, out);
}

/* A target opened from a shared visual handle is a portal: what another device commits as its root shows inside the visual of the
 * same handle (the compositor of the Windows App SDK shows its scene in the window of the UI thread this way). */
static void test_shared_visual_portal(void)
{
    static const unsigned int window_size = 200, surface_size = 100;
    typedef HRESULT (WINAPI *create_handle_t)(HANDLE *);
    typedef HRESULT (WINAPI *create_surface_handle_t)(DWORD, SECURITY_ATTRIBUTES *, HANDLE *);
    IDCompositionDesktopDevice *viewer, *portal_device;
    create_surface_handle_t create_surface_handle;
    IDCompositionVisual2 *shared, *portal_root;
    IDCompositionSurfaceFactory *factory;
    IDCompositionTarget *window_target, *portal;
    HANDLE handle, duplicate, other;
    create_handle_t create_handle;
    D3D_FEATURE_LEVEL feature_level;
    IDCompositionSurface *surface;
    ID3D11Device *d3d11_device;
    unsigned int order, i;
    ULONG refcount;
    void *out;
    HRESULT hr;
    HWND hwnd;

    create_handle = (void *)GetProcAddress(GetModuleHandleW(L"dcomp.dll"), "DCompositionCreateSharedVisualHandle");
    create_surface_handle = (void *)GetProcAddress(GetModuleHandleW(L"dcomp.dll"), "DCompositionCreateSurfaceHandle");
    if (!create_handle || !pDCompositionCreateDevice3)
    {
        win_skip("DCompositionCreateSharedVisualHandle() or DCompositionCreateDevice3() is unavailable.\n");
        return;
    }

    hr = pDCompositionCreateDevice3(NULL, &IID_IDCompositionDesktopDevice, (void **)&viewer);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    if (FAILED(hr)) return;

    /* only a handle of DCompositionCreateSharedVisualHandle opens: another object, or a closed handle, is E_HANDLE (Windows 11) */
    hr = create_handle(&handle);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    for (i = 0; i < 4; ++i)
    {
        winetest_push_context("handle %u", i);
        other = NULL;
        if (i == 0) other = CreateEventW(NULL, TRUE, FALSE, NULL);
        else if (i == 1) other = GetCurrentProcess();
        else if (i == 2)
        {
            hr = create_handle(&other);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            CloseHandle(other);
        }
        /* a handle of DCompositionCreateSurfaceHandle (a stub in Wine) */
        else if (!create_surface_handle || strcmp(winetest_platform, "windows")
                || FAILED(create_surface_handle(COMPOSITIONOBJECT_ALL_ACCESS, NULL, &other)))
        {
            skip("No composition surface handle.\n");
            winetest_pop_context();
            continue;
        }
        out = (void *)0xdeadbeef;
        hr = open_shared(viewer, other, &IID_IDCompositionVisual, &out);
        ok(hr == E_HANDLE, "Got unexpected hr %#lx.\n", hr);
        ok(!out, "Got %p.\n", out);
        out = (void *)0xdeadbeef;
        hr = open_shared(viewer, other, &IID_IDCompositionTarget, &out);
        ok(hr == E_HANDLE, "Got unexpected hr %#lx.\n", hr);
        ok(!out, "Got %p.\n", out);
        if (i == 0 || i == 3) CloseHandle(other);
        winetest_pop_context();
    }
    CloseHandle(handle);
    refcount = IDCompositionDesktopDevice_Release(viewer);
    ok(!refcount, "Device has %lu references left.\n", refcount);

    hwnd = CreateWindowExW(WS_EX_TOPMOST, L"static", L"dcomp_shared_visual_portal",
            WS_OVERLAPPED | WS_VISIBLE, 0, 0, window_size, window_size, NULL, NULL, NULL, NULL);
    ok(hwnd != NULL, "Failed to create window.\n");
    if (!hwnd) return;
    MoveWindow(hwnd, 0, 0, window_size, window_size, TRUE);

    hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, NULL, 0,
            D3D11_SDK_VERSION, &d3d11_device, &feature_level, NULL);
    if (FAILED(hr))
        hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_WARP, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, NULL, 0,
                D3D11_SDK_VERSION, &d3d11_device, &feature_level, NULL);
    ok(hr == S_OK, "Failed to create D3D11 device, hr %#lx.\n", hr);
    if (FAILED(hr))
    {
        DestroyWindow(hwnd);
        return;
    }

    /* order 0 releases the viewer first, order 1 the device of the portal first */
    for (order = 0; order < 2; ++order)
    {
        winetest_push_context("order %u", order);

        hr = create_handle(&handle);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        ok(DuplicateHandle(GetCurrentProcess(), handle, GetCurrentProcess(), &duplicate, 0, FALSE, DUPLICATE_SAME_ACCESS),
                "DuplicateHandle failed, error %lu.\n", GetLastError());

        /* the viewer: the shared visual is the root of the window's target */
        hr = pDCompositionCreateDevice3((IUnknown *)d3d11_device, &IID_IDCompositionDesktopDevice, (void **)&viewer);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        hr = open_shared(viewer, handle, &IID_IDCompositionVisual2, (void **)&shared);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        hr = IDCompositionDesktopDevice_CreateTargetForHwnd(viewer, hwnd, TRUE, &window_target);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        hr = IDCompositionTarget_SetRoot(window_target, (IDCompositionVisual *)shared);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        hr = IDCompositionDesktopDevice_Commit(viewer);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

        /* the portal: another device opens a duplicate of the handle as a target, and its root is a green surface */
        hr = pDCompositionCreateDevice3((IUnknown *)d3d11_device, &IID_IDCompositionDesktopDevice, (void **)&portal_device);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        hr = open_shared(portal_device, duplicate, &IID_IDCompositionTarget, (void **)&portal);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        hr = IDCompositionDesktopDevice_CreateVisual(portal_device, &portal_root);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        hr = IDCompositionDesktopDevice_CreateSurfaceFactory(portal_device, (IUnknown *)d3d11_device, &factory);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        hr = IDCompositionSurfaceFactory_CreateSurface(factory, surface_size, surface_size,
                DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED, &surface);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        render_surface_color(d3d11_device, surface, 0.0f, 1.0f, 0.0f);
        hr = IDCompositionVisual2_SetContent(portal_root, (IUnknown *)surface);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        hr = IDCompositionTarget_SetRoot(portal, (IDCompositionVisual *)portal_root);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        hr = IDCompositionDesktopDevice_Commit(portal_device);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        hr = IDCompositionDesktopDevice_WaitForCommitCompletion(portal_device);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        expect_rendered_color(hwnd, 50, 50, RGB(0, 0xff, 0));

        /* a commit of the portal's device alone shows its new content in the viewer's window */
        render_surface_color(d3d11_device, surface, 1.0f, 1.0f, 0.0f);
        hr = IDCompositionDesktopDevice_Commit(portal_device);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        hr = IDCompositionDesktopDevice_WaitForCommitCompletion(portal_device);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        expect_rendered_color(hwnd, 50, 50, RGB(0xff, 0xff, 0));

        IDCompositionSurface_Release(surface);
        IDCompositionSurfaceFactory_Release(factory);
        IDCompositionVisual2_Release(portal_root);
        CloseHandle(handle);
        CloseHandle(duplicate);

        if (!order)
        {
            /* the viewer goes first; the portal's device still commits */
            IDCompositionTarget_Release(window_target);
            IDCompositionVisual2_Release(shared);
            refcount = IDCompositionDesktopDevice_Release(viewer);
            ok(!refcount, "Viewer has %lu references left.\n", refcount);
            hr = IDCompositionDesktopDevice_Commit(portal_device);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            /* the committed tree holds the device's objects until a commit without it (Windows 11) */
            hr = IDCompositionTarget_SetRoot(portal, NULL);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            hr = IDCompositionDesktopDevice_Commit(portal_device);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            IDCompositionTarget_Release(portal);
            refcount = IDCompositionDesktopDevice_Release(portal_device);
            ok(!refcount, "Portal device has %lu references left.\n", refcount);
        }
        else
        {
            /* the portal goes first; the viewer still commits */
            hr = IDCompositionTarget_SetRoot(portal, NULL);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            hr = IDCompositionDesktopDevice_Commit(portal_device);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            IDCompositionTarget_Release(portal);
            refcount = IDCompositionDesktopDevice_Release(portal_device);
            ok(!refcount, "Portal device has %lu references left.\n", refcount);
            hr = IDCompositionDesktopDevice_Commit(viewer);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            IDCompositionTarget_Release(window_target);
            IDCompositionVisual2_Release(shared);
            refcount = IDCompositionDesktopDevice_Release(viewer);
            ok(!refcount, "Viewer has %lu references left.\n", refcount);
        }
        winetest_pop_context();
    }

    refcount = ID3D11Device_Release(d3d11_device);
    ok(!refcount, "Device has %lu references left.\n", refcount);
    DestroyWindow(hwnd);
}

#define expect_not_rendered_color(a, b, c, d) _expect_not_rendered_color(__LINE__, a, b, c, d)
static void _expect_not_rendered_color(int line, HWND hwnd, int x, int y, COLORREF old_color)
{
    COLORREF color = CLR_INVALID;
    DWORD start = GetTickCount();
    POINT point = {x, y};
    HDC hdc;

    ClientToScreen(hwnd, &point);
    hdc = GetDC(NULL);
    while (GetTickCount() - start < 1000)
    {
        if ((color = GetPixel(hdc, point.x, point.y)) != old_color) break;
        Sleep(20);
    }
    ReleaseDC(NULL, hdc);
    ok_(__FILE__, line)(color != old_color, "Still color %#06lx at (%d, %d).\n", color, x, y);
}

static IDCompositionSurface *create_color_surface(IDCompositionDesktopDevice *device, ID3D11Device *d3d11_device,
        unsigned int size, float r, float g, float b)
{
    IDCompositionSurfaceFactory *factory;
    IDCompositionSurface *surface = NULL;
    HRESULT hr;

    hr = IDCompositionDesktopDevice_CreateSurfaceFactory(device, (IUnknown *)d3d11_device, &factory);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    if (FAILED(hr)) return NULL;
    hr = IDCompositionSurfaceFactory_CreateSurface(factory, size, size, DXGI_FORMAT_B8G8R8A8_UNORM,
            DXGI_ALPHA_MODE_PREMULTIPLIED, &surface);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    IDCompositionSurfaceFactory_Release(factory);
    if (surface) render_surface_color(d3d11_device, surface, r, g, b);
    return surface;
}

/* one thread's loop: commits its device, switching the portal's root and its content if given */
struct portal_thread
{
    IDCompositionDesktopDevice *device;
    IDCompositionTarget *target;
    IDCompositionVisual2 *roots[2];
    IDCompositionSurface *surface;
    unsigned int iterations;
    LONG failures;
};

static DWORD WINAPI portal_thread_proc(void *arg)
{
    struct portal_thread *t = arg;
    unsigned int i;

    for (i = 0; i < t->iterations; ++i)
    {
        if (t->target) IDCompositionTarget_SetRoot(t->target, (IDCompositionVisual *)t->roots[i & 1]);
        if (t->surface) IDCompositionVisual2_SetContent(t->roots[0], (i & 2) ? NULL : (IUnknown *)t->surface);
        if (FAILED(IDCompositionDesktopDevice_Commit(t->device))) InterlockedIncrement(&t->failures);
    }
    return 0;
}

static BOOL run_portal_threads(struct portal_thread *threads, unsigned int count)
{
    HANDLE handles[4];
    unsigned int i;
    DWORD ret;

    for (i = 0; i < count; ++i) handles[i] = CreateThread(NULL, 0, portal_thread_proc, &threads[i], 0, NULL);
    ret = WaitForMultipleObjects(count, handles, TRUE, 120000);
    for (i = 0; i < count; ++i) CloseHandle(handles[i]);
    return ret < WAIT_OBJECT_0 + count;
}

static SIZE_T get_private_bytes(void)
{
    BOOL (WINAPI *get_info)(HANDLE, PROCESS_MEMORY_COUNTERS *, DWORD);
    PROCESS_MEMORY_COUNTERS counters = {sizeof(counters)};

    get_info = (void *)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "K32GetProcessMemoryInfo");
    if (!get_info || !get_info(GetCurrentProcess(), &counters, sizeof(counters))) return 0;
    return counters.PagefileUsage;   /* the private bytes */
}

static DWORD get_handle_count(void)
{
    BOOL (WINAPI *get_count)(HANDLE, DWORD *);
    DWORD count = 0;

    get_count = (void *)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetProcessHandleCount");
    if (get_count) get_count(GetCurrentProcess(), &count);
    return count;
}

/* The portal cases of the signed-off design (docs/uwp/PORTAL_SNAPSHOT_DESIGN.md in WineExplorer): one target per object, removal,
 * swap chains, two devices committing at once, a cycle and nesting of portals, and the registry of shared handles. */
static void test_shared_visual_portal_cases(void)
{
    static const unsigned int window_size = 200, surface_size = 100;
    typedef HRESULT (WINAPI *create_handle_t)(HANDLE *);
    IDCompositionDesktopDevice *viewer, *portal_device, *device_a, *device_b, *device_c;
    IDCompositionVisual2 *shared, *shared2, *root, *root2, *child, *v_c_a, *v_a_b, *root_d, *root_e, *v_a_e, *v_b_d;
    IDCompositionTarget *window_target, *portal, *portal_a, *portal_b, *portal_d, *portal_e;
    IDCompositionSurface *surface, *surface2;
    struct portal_thread threads[2];
    D3D_FEATURE_LEVEL feature_level;
    create_handle_t create_handle;
    HANDLE handle, duplicate, h_a, h_b, h_d, h_e, other;
    ID3D11Device *d3d11_device;
    BOOL is_wine = !strcmp(winetest_platform, "wine");
    SIZE_T before, after;
    DWORD count_before, count_after;
    unsigned int i;
    ULONG refcount;
    void *out;
    HRESULT hr;
    HWND hwnd;

    create_handle = (void *)GetProcAddress(GetModuleHandleW(L"dcomp.dll"), "DCompositionCreateSharedVisualHandle");
    if (!create_handle || !pDCompositionCreateDevice3)
    {
        win_skip("DCompositionCreateSharedVisualHandle() or DCompositionCreateDevice3() is unavailable.\n");
        return;
    }
    hwnd = CreateWindowExW(WS_EX_TOPMOST, L"static", L"dcomp_shared_visual_portal_cases",
            WS_OVERLAPPED | WS_VISIBLE, 0, 0, window_size, window_size, NULL, NULL, NULL, NULL);
    ok(hwnd != NULL, "Failed to create window.\n");
    if (!hwnd) return;
    MoveWindow(hwnd, 0, 0, window_size, window_size, TRUE);
    hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, NULL, 0,
            D3D11_SDK_VERSION, &d3d11_device, &feature_level, NULL);
    if (FAILED(hr))
        hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_WARP, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, NULL, 0,
                D3D11_SDK_VERSION, &d3d11_device, &feature_level, NULL);
    ok(hr == S_OK, "Failed to create D3D11 device, hr %#lx.\n", hr);
    if (FAILED(hr))
    {
        DestroyWindow(hwnd);
        return;
    }

    /* A duplicate handle is the same object, also after the original is closed: while the visual lives, another open is
     * E_ACCESSDENIED, and once it is released the duplicate opens a visual again. An object opens as a target once (Windows 11:
     * E_ACCESSDENIED for a second target, also after the first was released, on any device). */
    winetest_push_context("one target");
    hr = pDCompositionCreateDevice3((IUnknown *)d3d11_device, &IID_IDCompositionDesktopDevice, (void **)&viewer);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = pDCompositionCreateDevice3((IUnknown *)d3d11_device, &IID_IDCompositionDesktopDevice, (void **)&portal_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = create_handle(&handle);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    DuplicateHandle(GetCurrentProcess(), handle, GetCurrentProcess(), &duplicate, 0, FALSE, DUPLICATE_SAME_ACCESS);
    hr = open_shared(viewer, handle, &IID_IDCompositionVisual2, (void **)&shared);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    CloseHandle(handle);
    out = (void *)0xdeadbeef;
    hr = open_shared(viewer, duplicate, &IID_IDCompositionVisual2, &out);
    ok(hr == E_ACCESSDENIED, "Got unexpected hr %#lx.\n", hr);
    ok(!out, "Got %p.\n", out);
    if (SUCCEEDED(hr)) IUnknown_Release((IUnknown *)out);
    IDCompositionVisual2_Release(shared);
    hr = open_shared(viewer, duplicate, &IID_IDCompositionVisual2, (void **)&shared);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = open_shared(viewer, duplicate, &IID_IDCompositionTarget, (void **)&portal);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    out = (void *)0xdeadbeef;
    hr = open_shared(viewer, duplicate, &IID_IDCompositionTarget, &out);
    ok(hr == E_ACCESSDENIED, "Got unexpected hr %#lx.\n", hr);
    ok(!out, "Got %p.\n", out);
    IDCompositionTarget_Release(portal);
    out = (void *)0xdeadbeef;
    hr = open_shared(portal_device, duplicate, &IID_IDCompositionTarget, &out);
    ok(hr == E_ACCESSDENIED, "Got unexpected hr %#lx.\n", hr);
    ok(!out, "Got %p.\n", out);
    if (shared) IDCompositionVisual2_Release(shared);
    CloseHandle(duplicate);
    refcount = IDCompositionDesktopDevice_Release(portal_device);
    ok(!refcount, "Device has %lu references left.\n", refcount);
    refcount = IDCompositionDesktopDevice_Release(viewer);
    ok(!refcount, "Device has %lu references left.\n", refcount);
    winetest_pop_context();

    /* Removal: a root of NULL, and the release of a portal target with a root, take the portal out of the viewer's window. */
    winetest_push_context("removal");
    hr = pDCompositionCreateDevice3((IUnknown *)d3d11_device, &IID_IDCompositionDesktopDevice, (void **)&viewer);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = pDCompositionCreateDevice3((IUnknown *)d3d11_device, &IID_IDCompositionDesktopDevice, (void **)&portal_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = create_handle(&handle);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = open_shared(viewer, handle, &IID_IDCompositionVisual2, (void **)&shared);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_CreateTargetForHwnd(viewer, hwnd, TRUE, &window_target);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    IDCompositionTarget_SetRoot(window_target, (IDCompositionVisual *)shared);
    hr = IDCompositionDesktopDevice_Commit(viewer);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = open_shared(portal_device, handle, &IID_IDCompositionTarget, (void **)&portal);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_CreateVisual(portal_device, &root);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    surface = create_color_surface(portal_device, d3d11_device, surface_size, 1.0f, 1.0f, 0.0f);
    IDCompositionVisual2_SetContent(root, (IUnknown *)surface);
    IDCompositionTarget_SetRoot(portal, (IDCompositionVisual *)root);
    hr = IDCompositionDesktopDevice_Commit(portal_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    expect_rendered_color(hwnd, 50, 50, RGB(0xff, 0xff, 0));
    IDCompositionTarget_SetRoot(portal, NULL);
    hr = IDCompositionDesktopDevice_Commit(portal_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    expect_not_rendered_color(hwnd, 50, 50, RGB(0xff, 0xff, 0));
    IDCompositionTarget_SetRoot(portal, (IDCompositionVisual *)root);
    hr = IDCompositionDesktopDevice_Commit(portal_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    expect_rendered_color(hwnd, 50, 50, RGB(0xff, 0xff, 0));
    /* A released portal target keeps showing what it committed last (Windows 11), also when the viewer commits, takes the
     * shared visual out of its window and puts it back. */
    IDCompositionTarget_Release(portal);
    hr = IDCompositionDesktopDevice_Commit(portal_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_Commit(viewer);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    expect_rendered_color(hwnd, 50, 50, RGB(0xff, 0xff, 0));
    IDCompositionTarget_SetRoot(window_target, NULL);
    hr = IDCompositionDesktopDevice_Commit(viewer);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    expect_not_rendered_color(hwnd, 50, 50, RGB(0xff, 0xff, 0));
    IDCompositionTarget_SetRoot(window_target, (IDCompositionVisual *)shared);
    hr = IDCompositionDesktopDevice_Commit(viewer);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    expect_rendered_color(hwnd, 50, 50, RGB(0xff, 0xff, 0));
    winetest_pop_context();

    /* A swap chain in a portal's tree is not shown (a FIXME in Wine); the commits succeed and the surface beside it shows. */
    winetest_push_context("swap chain");
    {
        DXGI_SWAP_CHAIN_DESC1 desc = {64, 64, DXGI_FORMAT_B8G8R8A8_UNORM, FALSE, {1, 0}, DXGI_USAGE_RENDER_TARGET_OUTPUT, 2,
                DXGI_SCALING_STRETCH, DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL, DXGI_ALPHA_MODE_PREMULTIPLIED, 0};
        IDXGISwapChain1 *swapchain = NULL;
        IDXGIFactory2 *factory = NULL;
        IDXGIAdapter *adapter;
        IDXGIDevice *dxgi_device;

        ID3D11Device_QueryInterface(d3d11_device, &IID_IDXGIDevice, (void **)&dxgi_device);
        IDXGIDevice_GetAdapter(dxgi_device, &adapter);
        IDXGIAdapter_GetParent(adapter, &IID_IDXGIFactory2, (void **)&factory);
        hr = IDXGIFactory2_CreateSwapChainForComposition(factory, (IUnknown *)d3d11_device, &desc, NULL, &swapchain);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        IDXGIFactory2_Release(factory);
        IDXGIAdapter_Release(adapter);
        IDXGIDevice_Release(dxgi_device);

        hr = create_handle(&h_a);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        hr = open_shared(viewer, h_a, &IID_IDCompositionVisual2, (void **)&shared2);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        IDCompositionTarget_SetRoot(window_target, (IDCompositionVisual *)shared2);
        hr = IDCompositionDesktopDevice_Commit(viewer);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        hr = open_shared(portal_device, h_a, &IID_IDCompositionTarget, (void **)&portal);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        hr = IDCompositionDesktopDevice_CreateVisual(portal_device, &child);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        IDCompositionVisual2_SetOffsetX(child, 120.0f);
        if (swapchain) IDCompositionVisual2_SetContent(child, (IUnknown *)swapchain);
        render_surface_color(d3d11_device, surface, 0.0f, 1.0f, 0.0f);
        IDCompositionVisual2_AddVisual(root, (IDCompositionVisual *)child, FALSE, NULL);
        IDCompositionTarget_SetRoot(portal, (IDCompositionVisual *)root);
        hr = IDCompositionDesktopDevice_Commit(portal_device);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        hr = IDCompositionDesktopDevice_Commit(viewer);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        expect_rendered_color(hwnd, 50, 50, RGB(0, 0xff, 0));
        IDCompositionVisual2_RemoveAllVisuals(root);
        IDCompositionTarget_SetRoot(portal, NULL);
        hr = IDCompositionDesktopDevice_Commit(portal_device);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        IDCompositionTarget_Release(portal);
        IDCompositionVisual2_SetContent(child, NULL);
        IDCompositionVisual2_Release(child);
        if (swapchain) IDXGISwapChain1_Release(swapchain);
        IDCompositionTarget_SetRoot(window_target, (IDCompositionVisual *)shared);
        IDCompositionVisual2_Release(shared2);
        CloseHandle(h_a);
    }
    winetest_pop_context();

    /* Two threads: the viewer commits while the portal's device switches its root and the root's content (P1 of the review). */
    winetest_push_context("concurrent");
    hr = create_handle(&h_b);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = open_shared(viewer, h_b, &IID_IDCompositionVisual2, (void **)&shared2);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    IDCompositionTarget_SetRoot(window_target, (IDCompositionVisual *)shared2);
    hr = IDCompositionDesktopDevice_Commit(viewer);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = open_shared(portal_device, h_b, &IID_IDCompositionTarget, (void **)&portal);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_CreateVisual(portal_device, &root2);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    surface2 = create_color_surface(portal_device, d3d11_device, surface_size, 0.0f, 0.0f, 1.0f);
    IDCompositionVisual2_SetContent(root2, (IUnknown *)surface2);
    memset(threads, 0, sizeof(threads));
    threads[0].device = viewer;
    threads[0].iterations = 500;
    threads[1].device = portal_device;
    threads[1].target = portal;
    threads[1].roots[0] = root;
    threads[1].roots[1] = root2;
    threads[1].surface = surface;
    threads[1].iterations = 500;
    ok(run_portal_threads(threads, 2), "The threads did not finish.\n");
    ok(!threads[0].failures, "The viewer's commit failed %ld times.\n", threads[0].failures);
    ok(!threads[1].failures, "The portal's commit failed %ld times.\n", threads[1].failures);
    IDCompositionTarget_SetRoot(portal, NULL);
    hr = IDCompositionDesktopDevice_Commit(portal_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    IDCompositionTarget_Release(portal);
    IDCompositionTarget_SetRoot(window_target, NULL);
    hr = IDCompositionDesktopDevice_Commit(viewer);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    IDCompositionTarget_Release(window_target);
    IDCompositionVisual2_Release(shared2);
    IDCompositionVisual2_Release(shared);
    IDCompositionVisual2_SetContent(root, NULL);
    IDCompositionVisual2_SetContent(root2, NULL);
    IDCompositionVisual2_Release(root2);
    IDCompositionVisual2_Release(root);
    IDCompositionSurface_Release(surface2);
    IDCompositionSurface_Release(surface);
    CloseHandle(h_b);
    CloseHandle(handle);
    /* Windows 11 may still hold the objects of the last frames here (it releases them later) */
    IDCompositionDesktopDevice_WaitForCommitCompletion(portal_device);
    IDCompositionDesktopDevice_WaitForCommitCompletion(viewer);
    refcount = IDCompositionDesktopDevice_Release(portal_device);
    ok(!refcount || broken(refcount), "Portal device has %lu references left.\n", refcount);
    refcount = IDCompositionDesktopDevice_Release(viewer);
    ok(!refcount || broken(refcount), "Viewer has %lu references left.\n", refcount);
    winetest_pop_context();

    /* Nesting: device C's window shows the portal of A, and A's portal tree holds a visual of B's portal: B's green surface shows in
     * C's window through A (Wine flattens a nested portal into the outer snapshot). Then a cycle of two other objects: A's portal
     * tree shows B's portal and B's shows A's (each object has one visual at a time). A and B committing at once both return, and
     * memory does not grow. */
    winetest_push_context("nesting");
    hr = pDCompositionCreateDevice3((IUnknown *)d3d11_device, &IID_IDCompositionDesktopDevice, (void **)&device_a);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = pDCompositionCreateDevice3((IUnknown *)d3d11_device, &IID_IDCompositionDesktopDevice, (void **)&device_b);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = pDCompositionCreateDevice3((IUnknown *)d3d11_device, &IID_IDCompositionDesktopDevice, (void **)&device_c);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    create_handle(&h_a);
    create_handle(&h_b);
    hr = open_shared(device_c, h_a, &IID_IDCompositionVisual2, (void **)&v_c_a);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_CreateTargetForHwnd(device_c, hwnd, TRUE, &window_target);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    IDCompositionTarget_SetRoot(window_target, (IDCompositionVisual *)v_c_a);
    hr = IDCompositionDesktopDevice_Commit(device_c);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    hr = open_shared(device_a, h_a, &IID_IDCompositionTarget, (void **)&portal_a);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = open_shared(device_a, h_b, &IID_IDCompositionVisual2, (void **)&v_a_b);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_CreateVisual(device_a, &root);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    IDCompositionVisual2_AddVisual(root, (IDCompositionVisual *)v_a_b, FALSE, NULL);
    IDCompositionTarget_SetRoot(portal_a, (IDCompositionVisual *)root);

    hr = open_shared(device_b, h_b, &IID_IDCompositionTarget, (void **)&portal_b);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_CreateVisual(device_b, &root2);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    surface2 = create_color_surface(device_b, d3d11_device, surface_size, 0.0f, 1.0f, 0.0f);
    IDCompositionVisual2_SetContent(root2, (IUnknown *)surface2);
    IDCompositionTarget_SetRoot(portal_b, (IDCompositionVisual *)root2);

    hr = IDCompositionDesktopDevice_Commit(device_b);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_Commit(device_a);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    expect_rendered_color(hwnd, 50, 50, RGB(0, 0xff, 0));
    /* a commit of the inner portal's device alone shows (Notepad's compositor commits without the UI thread) */
    render_surface_color(d3d11_device, surface2, 0.0f, 0.0f, 1.0f);
    hr = IDCompositionDesktopDevice_Commit(device_b);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    expect_rendered_color(hwnd, 50, 50, RGB(0, 0, 0xff));
    render_surface_color(d3d11_device, surface2, 0.0f, 1.0f, 0.0f);

    /* the cycle: D on device A shows E, E on device B shows D */
    create_handle(&h_d);
    create_handle(&h_e);
    hr = open_shared(device_a, h_d, &IID_IDCompositionTarget, (void **)&portal_d);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = open_shared(device_a, h_e, &IID_IDCompositionVisual2, (void **)&v_a_e);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_CreateVisual(device_a, &root_d);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    IDCompositionVisual2_AddVisual(root_d, (IDCompositionVisual *)v_a_e, FALSE, NULL);
    IDCompositionTarget_SetRoot(portal_d, (IDCompositionVisual *)root_d);
    hr = open_shared(device_b, h_e, &IID_IDCompositionTarget, (void **)&portal_e);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = open_shared(device_b, h_d, &IID_IDCompositionVisual2, (void **)&v_b_d);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_CreateVisual(device_b, &root_e);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    IDCompositionVisual2_SetContent(root_e, (IUnknown *)surface2);
    IDCompositionVisual2_SetOffsetX(v_b_d, 10.0f);
    IDCompositionVisual2_AddVisual(root_e, (IDCompositionVisual *)v_b_d, FALSE, NULL);
    IDCompositionTarget_SetRoot(portal_e, (IDCompositionVisual *)root_e);

    /* warm up, then measure */
    memset(threads, 0, sizeof(threads));
    threads[0].device = device_a;
    threads[0].iterations = 50;
    threads[1].device = device_b;
    threads[1].iterations = 50;
    ok(run_portal_threads(threads, 2), "The threads did not finish.\n");
    before = get_private_bytes();
    threads[0].iterations = threads[1].iterations = 400;
    ok(run_portal_threads(threads, 2), "The threads did not finish.\n");
    after = get_private_bytes();
    ok(!threads[0].failures && !threads[1].failures, "Commits failed %ld and %ld times.\n",
            threads[0].failures, threads[1].failures);
    if (is_wine && before && after)
        ok(after < before + 8 * 1024 * 1024, "Private bytes grew from %Iu to %Iu.\n", before, after);

    IDCompositionTarget_SetRoot(portal_a, NULL);
    IDCompositionTarget_SetRoot(portal_b, NULL);
    IDCompositionTarget_SetRoot(portal_d, NULL);
    IDCompositionTarget_SetRoot(portal_e, NULL);
    IDCompositionDesktopDevice_Commit(device_a);
    IDCompositionDesktopDevice_Commit(device_b);
    IDCompositionTarget_SetRoot(window_target, NULL);
    IDCompositionDesktopDevice_Commit(device_c);
    IDCompositionTarget_Release(window_target);
    IDCompositionTarget_Release(portal_a);
    IDCompositionTarget_Release(portal_b);
    IDCompositionTarget_Release(portal_d);
    IDCompositionTarget_Release(portal_e);
    IDCompositionVisual2_RemoveAllVisuals(root);
    IDCompositionVisual2_RemoveAllVisuals(root_d);
    IDCompositionVisual2_RemoveAllVisuals(root_e);
    IDCompositionVisual2_SetContent(root2, NULL);
    IDCompositionVisual2_SetContent(root_e, NULL);
    IDCompositionVisual2_Release(root);
    IDCompositionVisual2_Release(root2);
    IDCompositionVisual2_Release(root_d);
    IDCompositionVisual2_Release(root_e);
    IDCompositionVisual2_Release(v_a_b);
    IDCompositionVisual2_Release(v_a_e);
    IDCompositionVisual2_Release(v_b_d);
    IDCompositionVisual2_Release(v_c_a);
    IDCompositionSurface_Release(surface2);
    CloseHandle(h_a);
    CloseHandle(h_b);
    CloseHandle(h_d);
    CloseHandle(h_e);
    /* (see above: Windows 11 may still hold objects of the last frames) */
    refcount = IDCompositionDesktopDevice_Release(device_c);
    ok(!refcount || broken(refcount), "Device C has %lu references left.\n", refcount);
    refcount = IDCompositionDesktopDevice_Release(device_b);
    ok(!refcount || broken(refcount), "Device B has %lu references left.\n", refcount);
    refcount = IDCompositionDesktopDevice_Release(device_a);
    ok(!refcount || broken(refcount), "Device A has %lu references left.\n", refcount);
    winetest_pop_context();

    /* Two portals whose surfaces are drawn on two D3D devices, in one window: both show (a popup of the Windows App Runtime
     * shows its content, drawn on the runtime's device, over a backdrop drawn on another component's device). */
    winetest_push_context("two D3D devices");
    {
        IDCompositionDesktopDevice *portal_devices[2];
        IDCompositionVisual2 *viewer_root, *shared_visuals[2], *portal_roots[2];
        IDCompositionSurface *surfaces[2];
        IDCompositionTarget *portals[2];
        ID3D11Device *d3d11_devices[2];
        HANDLE handles[2];
        HWND hwnd2;

        hwnd2 = CreateWindowExW(WS_EX_TOPMOST, L"static", L"dcomp_two_d3d_devices",
                WS_OVERLAPPED | WS_VISIBLE, 0, 0, window_size, window_size, NULL, NULL, NULL, NULL);
        ok(hwnd2 != NULL, "Failed to create window.\n");
        MoveWindow(hwnd2, 0, 0, window_size, window_size, TRUE);
        d3d11_devices[0] = d3d11_device;
        ID3D11Device_AddRef(d3d11_device);
        hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, NULL, 0,
                D3D11_SDK_VERSION, &d3d11_devices[1], &feature_level, NULL);
        if (FAILED(hr))
            hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_WARP, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, NULL, 0,
                    D3D11_SDK_VERSION, &d3d11_devices[1], &feature_level, NULL);
        ok(hr == S_OK, "Failed to create D3D11 device, hr %#lx.\n", hr);
        ok(d3d11_devices[1] != d3d11_devices[0], "Got the same device.\n");

        hr = pDCompositionCreateDevice3(NULL, &IID_IDCompositionDesktopDevice, (void **)&viewer);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        hr = IDCompositionDesktopDevice_CreateTargetForHwnd(viewer, hwnd2, TRUE, &window_target);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        hr = IDCompositionDesktopDevice_CreateVisual(viewer, &viewer_root);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        for (i = 0; i < 2; ++i)
        {
            hr = create_handle(&handles[i]);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            hr = open_shared(viewer, handles[i], &IID_IDCompositionVisual2, (void **)&shared_visuals[i]);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            IDCompositionVisual2_SetOffsetX(shared_visuals[i], i * 100.0f);
            hr = IDCompositionVisual2_AddVisual(viewer_root, (IDCompositionVisual *)shared_visuals[i], FALSE, NULL);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        }
        IDCompositionTarget_SetRoot(window_target, (IDCompositionVisual *)viewer_root);
        hr = IDCompositionDesktopDevice_Commit(viewer);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        for (i = 0; i < 2; ++i)
        {
            hr = pDCompositionCreateDevice3((IUnknown *)d3d11_devices[i], &IID_IDCompositionDesktopDevice,
                    (void **)&portal_devices[i]);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            hr = open_shared(portal_devices[i], handles[i], &IID_IDCompositionTarget, (void **)&portals[i]);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            hr = IDCompositionDesktopDevice_CreateVisual(portal_devices[i], &portal_roots[i]);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            surfaces[i] = create_color_surface(portal_devices[i], d3d11_devices[i], surface_size,
                    i ? 0.0f : 1.0f, 1.0f, i ? 1.0f : 0.0f);
            IDCompositionVisual2_SetContent(portal_roots[i], (IUnknown *)surfaces[i]);
            IDCompositionTarget_SetRoot(portals[i], (IDCompositionVisual *)portal_roots[i]);
            hr = IDCompositionDesktopDevice_Commit(portal_devices[i]);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        }
        expect_rendered_color(hwnd2, 50, 50, RGB(0xff, 0xff, 0));
        expect_rendered_color(hwnd2, 150, 50, RGB(0, 0xff, 0xff));

        for (i = 0; i < 2; ++i)
        {
            IDCompositionTarget_SetRoot(portals[i], NULL);
            IDCompositionDesktopDevice_Commit(portal_devices[i]);
            IDCompositionTarget_Release(portals[i]);
            IDCompositionVisual2_Release(portal_roots[i]);
            IDCompositionSurface_Release(surfaces[i]);
            refcount = IDCompositionDesktopDevice_Release(portal_devices[i]);
            ok(!refcount, "Device has %lu references left.\n", refcount);
        }
        IDCompositionTarget_SetRoot(window_target, NULL);
        IDCompositionDesktopDevice_Commit(viewer);
        IDCompositionTarget_Release(window_target);
        for (i = 0; i < 2; ++i)
        {
            IDCompositionVisual2_Release(shared_visuals[i]);
            CloseHandle(handles[i]);
        }
        IDCompositionVisual2_Release(viewer_root);
        refcount = IDCompositionDesktopDevice_Release(viewer);
        ok(!refcount, "Device has %lu references left.\n", refcount);
        ID3D11Device_Release(d3d11_devices[1]);
        ID3D11Device_Release(d3d11_devices[0]);
        DestroyWindow(hwnd2);
    }
    winetest_pop_context();

    /* The registry of shared handles: a named event of the caller's is not a shared handle, and a share leaves the registry
     * once its handles are all closed (Wine: the process's handle count stays flat). */
    winetest_push_context("registry");
    hr = pDCompositionCreateDevice3(NULL, &IID_IDCompositionDesktopDevice, (void **)&viewer);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    other = CreateEventW(NULL, TRUE, FALSE, L"wine_dcomp_test_named_event");
    out = (void *)0xdeadbeef;
    hr = open_shared(viewer, other, &IID_IDCompositionVisual, &out);
    ok(hr == E_HANDLE, "Got unexpected hr %#lx.\n", hr);
    ok(!out, "Got %p.\n", out);
    CloseHandle(other);
    if (is_wine)
    {
        create_handle(&handle);
        CloseHandle(handle);
        count_before = get_handle_count();
        for (i = 0; i < 32; ++i)
        {
            create_handle(&handle);
            CloseHandle(handle);
        }
        count_after = get_handle_count();
        ok(count_after <= count_before + 1, "Handle count grew from %lu to %lu.\n", count_before, count_after);
    }
    refcount = IDCompositionDesktopDevice_Release(viewer);
    ok(!refcount, "Device has %lu references left.\n", refcount);
    winetest_pop_context();

    refcount = ID3D11Device_Release(d3d11_device);
    ok(!refcount || broken(refcount), "Device has %lu references left.\n", refcount);
    DestroyWindow(hwnd);
}

/* Based on Wine-Staging patch 0014 by Zhiyi Zhang */
static void test_target_SetRoot(void)
{
    IDCompositionTarget *target, *target2;
    IDCompositionDevice *dcomp_device;
    IDCompositionVisual *visual;
    IDXGISwapChain *swapchain;
    IDXGIDevice *dxgi_device;
    HWND hwnd, hwnd2, hwnd3;
    ULONG refcount;
    HRESULT hr;

    if (!(dxgi_device = create_device(D3D10_CREATE_DEVICE_BGRA_SUPPORT)))
    {
        skip("Failed to create device.\n");
        return;
    }

    hwnd = create_window();
    swapchain = create_swapchain(dxgi_device, hwnd);
    hr = pDCompositionCreateDevice(dxgi_device, &IID_IDCompositionDevice, (void **)&dcomp_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDevice_CreateVisual(dcomp_device, &visual);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionVisual_SetContent(visual, (IUnknown *)swapchain);
    ok(hr == S_OK || broken(hr == DXGI_ERROR_UNSUPPORTED),
            "Got unexpected hr %#lx.\n", hr);
    hwnd2 = create_window();
    hr = IDCompositionDevice_CreateTargetForHwnd(dcomp_device, hwnd2, TRUE, &target);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hwnd3 = create_window();
    hr = IDCompositionDevice_CreateTargetForHwnd(dcomp_device, hwnd3, TRUE, &target2);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    hr = IDCompositionTarget_SetRoot(target, visual);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    /* SetRoot with a visual already bound to a target */
    hr = IDCompositionTarget_SetRoot(target2, visual);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);

    hr = IDCompositionTarget_SetRoot(target, NULL);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    hr = IDCompositionTarget_SetRoot(target2, visual);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    DestroyWindow(hwnd3);
    DestroyWindow(hwnd2);
    IDCompositionTarget_Release(target2);
    IDCompositionTarget_Release(target);
    IDCompositionVisual_Release(visual);
    refcount = IDCompositionDevice_Release(dcomp_device);
    ok(!refcount, "Device has %lu references left.\n", refcount);
    IDXGISwapChain_Release(swapchain);
    DestroyWindow(hwnd);
    refcount = IDXGIDevice_Release(dxgi_device);
    ok(!refcount, "Device has %lu references left.\n", refcount);
}

/* Based on Wine-Staging patch 0050 by Zhiyi Zhang */
static void test_visual_SetContent(void)
{
    IDCompositionDevice *dcomp_device;
    IDCompositionVisual *visual;
    IDXGISwapChain *swapchain;
    IDXGIDevice *dxgi_device;
    ULONG refcount;
    HRESULT hr;
    HWND hwnd;

    if (!(dxgi_device = create_device(D3D10_CREATE_DEVICE_BGRA_SUPPORT)))
    {
        skip("Failed to create device.\n");
        return;
    }

    hwnd = create_window();
    swapchain = create_swapchain(dxgi_device, hwnd);
    hr = pDCompositionCreateDevice(dxgi_device, &IID_IDCompositionDevice, (void **)&dcomp_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDevice_CreateVisual(dcomp_device, &visual);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    /* Obviously IDCompositionDevice doesn't have IDXGISwapChain1 */
    hr = IDCompositionVisual_SetContent(visual, (IUnknown *)dcomp_device);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);

    hr = IDCompositionVisual_SetContent(visual, (IUnknown *)swapchain);
    ok(hr == S_OK || broken(hr == DXGI_ERROR_UNSUPPORTED),
            "Got unexpected hr %#lx.\n", hr);

    hr = IDCompositionVisual_SetContent(visual, NULL);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    IDCompositionVisual_Release(visual);
    refcount = IDCompositionDevice_Release(dcomp_device);
    ok(!refcount, "Device has %lu references left.\n", refcount);
    IDXGISwapChain_Release(swapchain);
    DestroyWindow(hwnd);
    refcount = IDXGIDevice_Release(dxgi_device);
    ok(!refcount, "Device has %lu references left.\n", refcount);
}

/* Based on Wine-Staging patch 0039 by Zhiyi Zhang */
static void test_visual_SetBitmapInterpolationMode(void)
{
    static const struct
    {
        unsigned int mode;
        HRESULT hr;
    }
    tests[] =
    {
        {DCOMPOSITION_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR, S_OK},
        {DCOMPOSITION_BITMAP_INTERPOLATION_MODE_LINEAR, S_OK},
        {DCOMPOSITION_BITMAP_INTERPOLATION_MODE_INHERIT, S_OK},
        {DCOMPOSITION_BITMAP_INTERPOLATION_MODE_LINEAR + 1, E_INVALIDARG},
    };
    IDCompositionDesktopDevice *dcomp_device;
    IDCompositionVisual2 *visual;
    IDXGISwapChain *swapchain;
    IDXGIDevice *dxgi_device;
    ULONG refcount;
    unsigned int i;
    HRESULT hr;
    HWND hwnd;

    if (!(dxgi_device = create_device(D3D10_CREATE_DEVICE_BGRA_SUPPORT)))
    {
        skip("Failed to create device.\n");
        return;
    }

    hwnd = create_window();
    swapchain = create_swapchain(dxgi_device, hwnd);
    hr = pDCompositionCreateDevice2((IUnknown *)dxgi_device, &IID_IDCompositionDesktopDevice, (void **)&dcomp_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_CreateVisual(dcomp_device, &visual);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        hr = IDCompositionVisual2_SetBitmapInterpolationMode(visual, tests[i].mode);
        ok(hr == tests[i].hr, "Got unexpected hr %#lx for mode %u.\n", hr, tests[i].mode);
    }

    IDCompositionVisual2_Release(visual);
    refcount = IDCompositionDesktopDevice_Release(dcomp_device);
    ok(!refcount, "Device has %lu references left.\n", refcount);
    IDXGISwapChain_Release(swapchain);
    DestroyWindow(hwnd);
    refcount = IDXGIDevice_Release(dxgi_device);
    ok(!refcount, "Device has %lu references left.\n", refcount);
}

/* Based on Wine-Staging patch 0039 by Zhiyi Zhang */
static void test_visual_SetBorderMode(void)
{
    static const struct
    {
        unsigned int mode;
        HRESULT hr;
    }
    tests[] =
    {
        {DCOMPOSITION_BORDER_MODE_SOFT, S_OK},
        {DCOMPOSITION_BORDER_MODE_HARD, S_OK},
        {DCOMPOSITION_BORDER_MODE_INHERIT, S_OK},
        {DCOMPOSITION_BORDER_MODE_HARD + 1, E_INVALIDARG},
    };
    IDCompositionDesktopDevice *dcomp_device;
    IDCompositionVisual2 *visual;
    IDXGISwapChain *swapchain;
    IDXGIDevice *dxgi_device;
    ULONG refcount;
    unsigned int i;
    HRESULT hr;
    HWND hwnd;

    if (!(dxgi_device = create_device(D3D10_CREATE_DEVICE_BGRA_SUPPORT)))
    {
        skip("Failed to create device.\n");
        return;
    }

    hwnd = create_window();
    swapchain = create_swapchain(dxgi_device, hwnd);
    hr = pDCompositionCreateDevice2((IUnknown *)dxgi_device, &IID_IDCompositionDesktopDevice, (void **)&dcomp_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_CreateVisual(dcomp_device, &visual);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        hr = IDCompositionVisual2_SetBorderMode(visual, tests[i].mode);
        ok(hr == tests[i].hr, "Got unexpected hr %#lx for mode %u.\n", hr, tests[i].mode);
    }

    IDCompositionVisual2_Release(visual);
    refcount = IDCompositionDesktopDevice_Release(dcomp_device);
    ok(!refcount, "Device has %lu references left.\n", refcount);
    IDXGISwapChain_Release(swapchain);
    DestroyWindow(hwnd);
    refcount = IDXGIDevice_Release(dxgi_device);
    ok(!refcount, "Device has %lu references left.\n", refcount);
}

/* Based on Wine-Staging patch 0039 by Zhiyi Zhang */
static void test_visual_SetBackFaceVisibility(void)
{
    static const struct
    {
        unsigned int visibility;
        HRESULT hr;
    }
    tests[] =
    {
        {DCOMPOSITION_BACKFACE_VISIBILITY_VISIBLE, S_OK},
        {DCOMPOSITION_BACKFACE_VISIBILITY_HIDDEN, S_OK},
        {DCOMPOSITION_BACKFACE_VISIBILITY_INHERIT, S_OK},
        {DCOMPOSITION_BACKFACE_VISIBILITY_HIDDEN + 1, E_INVALIDARG},
    };
    IDCompositionDesktopDevice *dcomp_device;
    IDCompositionVisual2 *visual;
    IDXGISwapChain *swapchain;
    IDXGIDevice *dxgi_device;
    ULONG refcount;
    unsigned int i;
    HRESULT hr;
    HWND hwnd;

    if (!(dxgi_device = create_device(D3D10_CREATE_DEVICE_BGRA_SUPPORT)))
    {
        skip("Failed to create device.\n");
        return;
    }

    hwnd = create_window();
    swapchain = create_swapchain(dxgi_device, hwnd);
    hr = pDCompositionCreateDevice2((IUnknown *)dxgi_device, &IID_IDCompositionDesktopDevice, (void **)&dcomp_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_CreateVisual(dcomp_device, &visual);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        hr = IDCompositionVisual2_SetBackFaceVisibility(visual, tests[i].visibility);
        ok(hr == tests[i].hr, "Got unexpected hr %#lx for visibility %u.\n", hr, tests[i].visibility);
    }

    IDCompositionVisual2_Release(visual);
    refcount = IDCompositionDesktopDevice_Release(dcomp_device);
    ok(!refcount, "Device has %lu references left.\n", refcount);
    IDXGISwapChain_Release(swapchain);
    DestroyWindow(hwnd);
    refcount = IDXGIDevice_Release(dxgi_device);
    ok(!refcount, "Device has %lu references left.\n", refcount);
}

/* Based on Wine-Staging patch 0045 by Zhiyi Zhang */
static void test_visual_SetOffsetX(void)
{
    IDCompositionDevice *dcomp_device;
    IDCompositionVisual *visual;
    IDXGISwapChain *swapchain;
    IDXGIDevice *dxgi_device;
    ULONG refcount;
    HRESULT hr;
    HWND hwnd;

    if (!(dxgi_device = create_device(D3D10_CREATE_DEVICE_BGRA_SUPPORT)))
    {
        skip("Failed to create device.\n");
        return;
    }

    hwnd = create_window();
    swapchain = create_swapchain(dxgi_device, hwnd);
    hr = pDCompositionCreateDevice(dxgi_device, &IID_IDCompositionDevice, (void **)&dcomp_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDevice_CreateVisual(dcomp_device, &visual);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    hr = IDCompositionVisual_SetOffsetX(visual, 0);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    hr = IDCompositionVisual_SetOffsetX(visual, 2000000.0f);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    hr = IDCompositionVisual_SetOffsetX(visual, -2000000.0f);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    IDCompositionVisual_Release(visual);
    refcount = IDCompositionDevice_Release(dcomp_device);
    ok(!refcount, "Device has %lu references left.\n", refcount);
    IDXGISwapChain_Release(swapchain);
    DestroyWindow(hwnd);
    refcount = IDXGIDevice_Release(dxgi_device);
    ok(!refcount, "Device has %lu references left.\n", refcount);
}

/* Based on Wine-Staging patch 0044 by Zhiyi Zhang */
static void test_visual_SetOffsetXAnimation(void)
{
    IDCompositionAnimation *animation;
    IDCompositionDevice *dcomp_device;
    IDCompositionVisual *visual;
    IDXGISwapChain *swapchain;
    IDXGIDevice *dxgi_device;
    ULONG refcount;
    HRESULT hr;
    HWND hwnd;

    if (!(dxgi_device = create_device(D3D10_CREATE_DEVICE_BGRA_SUPPORT)))
    {
        skip("Failed to create device.\n");
        return;
    }

    hwnd = create_window();
    swapchain = create_swapchain(dxgi_device, hwnd);
    hr = pDCompositionCreateDevice(dxgi_device, &IID_IDCompositionDevice, (void **)&dcomp_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDevice_CreateVisual(dcomp_device, &visual);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDevice_CreateAnimation(dcomp_device, &animation);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    if (FAILED(hr))
        goto done;

    /* NULL animation pointer */
    hr = IDCompositionVisual_SetOffsetX_1(visual, NULL);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);

    /* An animation which didn't end */
    hr = IDCompositionVisual_SetOffsetX_1(visual, animation);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);

    /* Normal animation */
    hr = IDCompositionAnimation_End(animation, 1, 1);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    hr = IDCompositionVisual_SetOffsetX_1(visual, animation);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    IDCompositionAnimation_Release(animation);
done:
    IDCompositionVisual_Release(visual);
    refcount = IDCompositionDevice_Release(dcomp_device);
    ok(!refcount, "Device has %lu references left.\n", refcount);
    IDXGISwapChain_Release(swapchain);
    DestroyWindow(hwnd);
    refcount = IDXGIDevice_Release(dxgi_device);
    ok(!refcount, "Device has %lu references left.\n", refcount);
}

static void test_animation(void)
{
    IDCompositionAnimation *animation;
    IDCompositionDevice *dcomp_device;
    IDXGIDevice *dxgi_device;
    ULONG refcount;
    HRESULT hr;

    if (!(dxgi_device = create_device(D3D10_CREATE_DEVICE_BGRA_SUPPORT)))
    {
        skip("Failed to create device.\n");
        return;
    }

    hr = pDCompositionCreateDevice(dxgi_device, &IID_IDCompositionDevice, (void **)&dcomp_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDevice_CreateAnimation(dcomp_device, &animation);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    if (FAILED(hr))
        goto done;

    /* AddRepeat before any segment */
    hr = IDCompositionAnimation_AddRepeat(animation, 0, 1);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);

    /* AddCubic: valid */
    hr = IDCompositionAnimation_AddCubic(animation, 0, 0, 1, 0, 0);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    /* AddCubic: offset earlier than the last end */
    hr = IDCompositionAnimation_AddCubic(animation, -1, 0, 1, 0, 0);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);

    /* AddCubic: NaN offset */
    hr = IDCompositionAnimation_AddCubic(animation, NAN, 0, 1, 0, 0);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);

    /* AddCubic: NaN coefficient */
    hr = IDCompositionAnimation_AddCubic(animation, 0, NAN, 1, 0, 0);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);

    /* AddRepeat: offset not after the previous segment */
    hr = IDCompositionAnimation_AddRepeat(animation, 0, 1);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);

    /* AddRepeat: valid */
    hr = IDCompositionAnimation_AddRepeat(animation, 1, 1);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    /* AddRepeat: negative duration */
    hr = IDCompositionAnimation_AddRepeat(animation, 1, -1);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);

    /* AddRepeat: duration longer than the offset */
    hr = IDCompositionAnimation_AddRepeat(animation, 2, 3);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);

    /* AddSinusoidal: valid */
    hr = IDCompositionAnimation_AddSinusoidal(animation, 1, 0, 1, 1, 0);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    /* AddSinusoidal: offset earlier than the last end */
    hr = IDCompositionAnimation_AddSinusoidal(animation, 0, 0, 1, 1, 0);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);

    /* End: valid */
    hr = IDCompositionAnimation_End(animation, 2, 1);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    /* AddCubic after End */
    hr = IDCompositionAnimation_AddCubic(animation, 3, 0, 1, 0, 0);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);

    /* Reset, then End before any segment */
    hr = IDCompositionAnimation_Reset(animation);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionAnimation_End(animation, 1, 1);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    IDCompositionAnimation_Release(animation);
done:
    refcount = IDCompositionDevice_Release(dcomp_device);
    ok(!refcount, "Device has %lu references left.\n", refcount);
    refcount = IDXGIDevice_Release(dxgi_device);
    ok(!refcount, "Device has %lu references left.\n", refcount);
}

/* Based on Wine-Staging patch 0039 by Zhiyi Zhang */
static void test_visual_AddVisual(void)
{
    IDCompositionVisual *parent_visual, *parent_visual2, *child_visual, *ref_visual;
    IDCompositionDevice *dcomp_device;
    IDXGISwapChain *swapchain;
    IDXGIDevice *dxgi_device;
    IDCompositionTarget *target;
    ULONG refcount;
    HRESULT hr;
    HWND hwnd, hwnd2;

    if (!(dxgi_device = create_device(D3D10_CREATE_DEVICE_BGRA_SUPPORT)))
    {
        skip("Failed to create device.\n");
        return;
    }

    hwnd = create_window();
    swapchain = create_swapchain(dxgi_device, hwnd);
    hr = pDCompositionCreateDevice(dxgi_device, &IID_IDCompositionDevice, (void **)&dcomp_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDevice_CreateVisual(dcomp_device, &parent_visual);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDevice_CreateVisual(dcomp_device, &parent_visual2);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDevice_CreateVisual(dcomp_device, &child_visual);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDevice_CreateVisual(dcomp_device, &ref_visual);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    /* Adding NULL visual */
    hr = IDCompositionVisual_AddVisual(parent_visual, NULL, FALSE, NULL);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);

    /* Adding a visual with a reference visual not added to any parent */
    hr = IDCompositionVisual_AddVisual(parent_visual, child_visual, FALSE, ref_visual);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);

    /* Adding a visual with a reference visual added to a different parent */
    hr = IDCompositionVisual_AddVisual(parent_visual2, ref_visual, FALSE, NULL);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionVisual_AddVisual(parent_visual, child_visual, FALSE, ref_visual);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionVisual_RemoveAllVisuals(parent_visual2);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    /* Adding a root visual */
    hwnd2 = create_window();
    hr = IDCompositionDevice_CreateTargetForHwnd(dcomp_device, hwnd2, TRUE, &target);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionTarget_SetRoot(target, child_visual);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    hr = IDCompositionVisual_AddVisual(parent_visual, child_visual, FALSE, NULL);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);

    hr = IDCompositionTarget_SetRoot(target, NULL);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    IDCompositionTarget_Release(target);
    DestroyWindow(hwnd2);

    /* Adding a visual below a reference visual */
    hr = IDCompositionVisual_AddVisual(parent_visual, ref_visual, FALSE, NULL);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    expect_ref(parent_visual, 1);
    expect_ref(child_visual, 1);
    hr = IDCompositionVisual_AddVisual(parent_visual, child_visual, FALSE, ref_visual);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    expect_ref(parent_visual, 1);
    expect_ref(child_visual, 1);

    /* Adding a visual that's already a child */
    hr = IDCompositionVisual_AddVisual(parent_visual, child_visual, FALSE, NULL);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);

    /* Adding a visual above a reference visual */
    hr = IDCompositionVisual_RemoveVisual(parent_visual, child_visual);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionVisual_AddVisual(parent_visual, child_visual, TRUE, ref_visual);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    /* Adding a visual above all child visuals */
    hr = IDCompositionVisual_RemoveAllVisuals(parent_visual);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionVisual_AddVisual(parent_visual, child_visual, TRUE, NULL);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    /* Adding a visual below all child visuals */
    hr = IDCompositionVisual_RemoveAllVisuals(parent_visual);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionVisual_AddVisual(parent_visual, child_visual, FALSE, NULL);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    hr = IDCompositionVisual_RemoveAllVisuals(parent_visual2);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionVisual_RemoveAllVisuals(parent_visual);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    IDCompositionVisual_Release(ref_visual);
    IDCompositionVisual_Release(child_visual);
    IDCompositionVisual_Release(parent_visual2);
    IDCompositionVisual_Release(parent_visual);
    refcount = IDCompositionDevice_Release(dcomp_device);
    ok(!refcount, "Device has %lu references left.\n", refcount);
    IDXGISwapChain_Release(swapchain);
    DestroyWindow(hwnd);
    refcount = IDXGIDevice_Release(dxgi_device);
    ok(!refcount, "Device has %lu references left.\n", refcount);
}

static void test_clip_animation(void)
{
    IDCompositionAnimation *animation;
    IDCompositionDevice *dcomp_device;
    IDCompositionRectangleClip *clip;
    IDXGIDevice *dxgi_device;
    ULONG refcount;
    HRESULT hr;

    if (!(dxgi_device = create_device(D3D10_CREATE_DEVICE_BGRA_SUPPORT)))
    {
        skip("Failed to create device.\n");
        return;
    }

    hr = pDCompositionCreateDevice(dxgi_device, &IID_IDCompositionDevice, (void **)&dcomp_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDevice_CreateRectangleClip(dcomp_device, &clip);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDevice_CreateAnimation(dcomp_device, &animation);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    if (FAILED(hr))
        goto done;

    /* NULL animation pointer */
    hr = IDCompositionRectangleClip_SetLeft_1(clip, NULL);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionRectangleClip_SetTopLeftRadiusX_1(clip, NULL);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);

    /* An animation which didn't end */
    hr = IDCompositionRectangleClip_SetLeft_1(clip, animation);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionRectangleClip_SetTopLeftRadiusX_1(clip, animation);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);

    /* Normal (ended) animation accepted on every property */
    hr = IDCompositionAnimation_End(animation, 1, 1);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionRectangleClip_SetLeft_1(clip, animation);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionRectangleClip_SetTop_1(clip, animation);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionRectangleClip_SetRight_1(clip, animation);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionRectangleClip_SetBottom_1(clip, animation);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionRectangleClip_SetTopLeftRadiusX_1(clip, animation);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionRectangleClip_SetTopLeftRadiusY_1(clip, animation);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionRectangleClip_SetTopRightRadiusX_1(clip, animation);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionRectangleClip_SetTopRightRadiusY_1(clip, animation);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionRectangleClip_SetBottomLeftRadiusX_1(clip, animation);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionRectangleClip_SetBottomLeftRadiusY_1(clip, animation);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionRectangleClip_SetBottomRightRadiusX_1(clip, animation);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionRectangleClip_SetBottomRightRadiusY_1(clip, animation);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    /* Plain setters: only finiteness is validated (no range, negative radii ok) */
    hr = IDCompositionRectangleClip_SetLeft(clip, NAN);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionRectangleClip_SetLeft(clip, 2000000.0f);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionRectangleClip_SetLeft(clip, -2000000.0f);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionRectangleClip_SetTopLeftRadiusX(clip, -1.0f);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    IDCompositionAnimation_Release(animation);
    IDCompositionRectangleClip_Release(clip);
done:
    refcount = IDCompositionDevice_Release(dcomp_device);
    ok(!refcount, "Device has %lu references left.\n", refcount);
    refcount = IDXGIDevice_Release(dxgi_device);
    ok(!refcount, "Device has %lu references left.\n", refcount);
}

static void test_effect_group_opacity(void)
{
    IDCompositionAnimation *animation;
    IDCompositionDevice *dcomp_device;
    IDCompositionEffectGroup *group;
    IDXGIDevice *dxgi_device;
    ULONG refcount;
    HRESULT hr;

    if (!(dxgi_device = create_device(D3D10_CREATE_DEVICE_BGRA_SUPPORT)))
    {
        skip("Failed to create device.\n");
        return;
    }

    hr = pDCompositionCreateDevice(dxgi_device, &IID_IDCompositionDevice, (void **)&dcomp_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDevice_CreateEffectGroup(dcomp_device, &group);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDevice_CreateAnimation(dcomp_device, &animation);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    if (FAILED(hr))
        goto done;

    /* NULL animation pointer */
    hr = IDCompositionEffectGroup_SetOpacity_1(group, NULL);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);

    /* An animation which didn't end */
    hr = IDCompositionEffectGroup_SetOpacity_1(group, animation);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);

    /* Normal (ended) animation */
    hr = IDCompositionAnimation_End(animation, 1, 1);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionEffectGroup_SetOpacity_1(group, animation);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    /* Plain opacity: only finiteness is validated (values outside [0,1] accepted) */
    hr = IDCompositionEffectGroup_SetOpacity(group, NAN);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionEffectGroup_SetOpacity(group, 2.0f);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionEffectGroup_SetOpacity(group, -1.0f);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    IDCompositionAnimation_Release(animation);
    IDCompositionEffectGroup_Release(group);
done:
    refcount = IDCompositionDevice_Release(dcomp_device);
    ok(!refcount, "Device has %lu references left.\n", refcount);
    refcount = IDXGIDevice_Release(dxgi_device);
    ok(!refcount, "Device has %lu references left.\n", refcount);
}

static void test_transforms(void)
{
    IDCompositionAnimation *animation;
    IDCompositionDevice *dcomp_device;
    IDCompositionTranslateTransform *translate;
    IDCompositionScaleTransform *scale;
    IDCompositionRotateTransform *rotate;
    IDCompositionSkewTransform *skew;
    IDCompositionMatrixTransform *matrix;
    IDXGIDevice *dxgi_device;
    ULONG refcount;
    HRESULT hr;

    if (!(dxgi_device = create_device(D3D10_CREATE_DEVICE_BGRA_SUPPORT)))
    {
        skip("Failed to create device.\n");
        return;
    }

    hr = pDCompositionCreateDevice(dxgi_device, &IID_IDCompositionDevice, (void **)&dcomp_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDevice_CreateAnimation(dcomp_device, &animation);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    if (FAILED(hr))
        goto done;

    /* NULL out pointer */
    hr = IDCompositionDevice_CreateTranslateTransform(dcomp_device, NULL);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);

    /* Translate transform */
    hr = IDCompositionDevice_CreateTranslateTransform(dcomp_device, &translate);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    if (SUCCEEDED(hr))
    {
        void *p1, *p2;
        expect_ref(translate, 1);
        check_interface(translate, &IID_IUnknown, TRUE);
        check_interface(translate, &IID_IDCompositionEffect, TRUE);
        check_interface(translate, &IID_IDCompositionTransform3D, TRUE);
        check_interface(translate, &IID_IDCompositionTransform, TRUE);
        check_interface(translate, &IID_IDCompositionTranslateTransform, TRUE);
        check_interface(translate, &IID_IDCompositionScaleTransform, FALSE);
        check_interface(translate, &IID_IDCompositionVisual, FALSE);
        /* All transform interfaces resolve to the same pointer */
        hr = IUnknown_QueryInterface((IUnknown *)translate, &IID_IDCompositionTransform, &p1);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        hr = IUnknown_QueryInterface((IUnknown *)translate, &IID_IDCompositionTranslateTransform, &p2);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        ok(p1 == p2, "Expected the same pointer, got %p and %p.\n", p1, p2);
        IUnknown_Release((IUnknown *)p1);
        IUnknown_Release((IUnknown *)p2);

        /* Plain setters: only finiteness is validated */
        hr = IDCompositionTranslateTransform_SetOffsetX(translate, NAN);
        ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);
        hr = IDCompositionTranslateTransform_SetOffsetX(translate, 2000000.0f);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        hr = IDCompositionTranslateTransform_SetOffsetY(translate, -2000000.0f);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

        /* Animation setters */
        hr = IDCompositionTranslateTransform_SetOffsetX_1(translate, NULL);
        ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);
        hr = IDCompositionTranslateTransform_SetOffsetX_1(translate, animation);
        ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);
        hr = IDCompositionAnimation_End(animation, 1, 1);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        hr = IDCompositionTranslateTransform_SetOffsetX_1(translate, animation);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

        IDCompositionTranslateTransform_Release(translate);
    }

    /* Scale transform */
    hr = IDCompositionDevice_CreateScaleTransform(dcomp_device, &scale);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    if (SUCCEEDED(hr))
    {
        expect_ref(scale, 1);
        check_interface(scale, &IID_IDCompositionScaleTransform, TRUE);
        check_interface(scale, &IID_IDCompositionTranslateTransform, FALSE);
        hr = IDCompositionScaleTransform_SetScaleX(scale, NAN);
        ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);
        hr = IDCompositionScaleTransform_SetScaleX(scale, 0.0f);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        hr = IDCompositionScaleTransform_SetCenterX(scale, -1.0f);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        IDCompositionScaleTransform_Release(scale);
    }

    /* Rotate transform */
    hr = IDCompositionDevice_CreateRotateTransform(dcomp_device, &rotate);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    if (SUCCEEDED(hr))
    {
        expect_ref(rotate, 1);
        check_interface(rotate, &IID_IDCompositionRotateTransform, TRUE);
        hr = IDCompositionRotateTransform_SetAngle(rotate, NAN);
        ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);
        hr = IDCompositionRotateTransform_SetAngle(rotate, 360.0f);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        IDCompositionRotateTransform_Release(rotate);
    }

    /* Skew transform */
    hr = IDCompositionDevice_CreateSkewTransform(dcomp_device, &skew);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    if (SUCCEEDED(hr))
    {
        expect_ref(skew, 1);
        check_interface(skew, &IID_IDCompositionSkewTransform, TRUE);
        hr = IDCompositionSkewTransform_SetAngleX(skew, NAN);
        ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);
        hr = IDCompositionSkewTransform_SetAngleX(skew, 45.0f);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        IDCompositionSkewTransform_Release(skew);
    }

    /* Matrix transform */
    hr = IDCompositionDevice_CreateMatrixTransform(dcomp_device, &matrix);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    if (SUCCEEDED(hr))
    {
        D2D1_MATRIX_3X2_F m;
        expect_ref(matrix, 1);
        check_interface(matrix, &IID_IDCompositionMatrixTransform, TRUE);
        /* SetMatrix: no validation (NaN accepted) */
        m._11 = NAN; m._12 = 0.0f; m._21 = 0.0f; m._22 = 1.0f; m._31 = 0.0f; m._32 = 0.0f;
        hr = IDCompositionMatrixTransform_SetMatrix(matrix, &m);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        /* SetMatrixElement: row in [0,2], col in [0,1], value finite */
        hr = IDCompositionMatrixTransform_SetMatrixElement(matrix, 0, 0, NAN);
        ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);
        hr = IDCompositionMatrixTransform_SetMatrixElement(matrix, 2, 1, 1.0f);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        hr = IDCompositionMatrixTransform_SetMatrixElement(matrix, 3, 0, 1.0f);
        ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);
        hr = IDCompositionMatrixTransform_SetMatrixElement(matrix, 0, 2, 1.0f);
        ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);
        /* SetMatrixElementAnimation: same bounds plus animation validation */
        hr = IDCompositionMatrixTransform_SetMatrixElement_1(matrix, 0, 0, NULL);
        ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);
        hr = IDCompositionMatrixTransform_SetMatrixElement_1(matrix, 3, 0, animation);
        ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);
        hr = IDCompositionMatrixTransform_SetMatrixElement_1(matrix, 0, 0, animation);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        IDCompositionMatrixTransform_Release(matrix);
    }

    IDCompositionAnimation_Release(animation);
done:
    refcount = IDCompositionDevice_Release(dcomp_device);
    ok(!refcount, "Device has %lu references left.\n", refcount);
    refcount = IDXGIDevice_Release(dxgi_device);
    ok(!refcount, "Device has %lu references left.\n", refcount);
}

static void test_visual_SetTransform_scale(void)
{
    IDCompositionDesktopDevice *dcomp_device;
    IDCompositionVisual2 *visual;
    D2D_MATRIX_3X2_F matrix = {{{1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f}}};
    IDXGIDevice *dxgi_device;
    ULONG refcount;
    HRESULT hr;

    if (!(dxgi_device = create_device(D3D10_CREATE_DEVICE_BGRA_SUPPORT)))
    {
        skip("Failed to create device.\n");
        return;
    }

    hr = pDCompositionCreateDevice2((IUnknown *)dxgi_device, &IID_IDCompositionDesktopDevice, (void **)&dcomp_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_CreateVisual(dcomp_device, &visual);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    /* Chromium scales a 1x1 solid-colour surface up to the layer size. */
    matrix._11 = 1920.0f;
    matrix._22 = 1080.0f;
    matrix._31 = 4000000.0f;
    hr = IDCompositionVisual2_SetTransform(visual, &matrix);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_Commit(dcomp_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    IDCompositionVisual2_Release(visual);
    refcount = IDCompositionDesktopDevice_Release(dcomp_device);
    ok(!refcount, "Device has %lu references left.\n", refcount);
    refcount = IDXGIDevice_Release(dxgi_device);
    ok(!refcount, "Device has %lu references left.\n", refcount);
}

static void test_visual_SetTransformObject(void)
{
    IDCompositionDevice *dcomp_device, *dcomp_device2;
    IDCompositionVisual *visual;
    IDCompositionTranslateTransform *translate, *foreign;
    IDXGIDevice *dxgi_device, *dxgi_device2;
    IDCompositionTarget *target;
    ULONG refcount;
    HRESULT hr;
    HWND hwnd;

    if (!(dxgi_device = create_device(D3D10_CREATE_DEVICE_BGRA_SUPPORT)))
    {
        skip("Failed to create device.\n");
        return;
    }

    hr = pDCompositionCreateDevice(dxgi_device, &IID_IDCompositionDevice, (void **)&dcomp_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDevice_CreateVisual(dcomp_device, &visual);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDevice_CreateTranslateTransform(dcomp_device, &translate);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    if (FAILED(hr))
        goto done;

    /* NULL transform */
    hr = IDCompositionVisual_SetTransform_1(visual, NULL);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    /* Same-device transform: accepted, and no reference is taken */
    hr = IDCompositionVisual_SetTransform_1(visual, (IDCompositionTransform *)translate);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    expect_ref(translate, 1);

    /* Clearing with NULL keeps the reference count unchanged */
    hr = IDCompositionVisual_SetTransform_1(visual, NULL);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    expect_ref(translate, 1);

    /* Foreign-device transform is rejected */
    if ((dxgi_device2 = create_device(D3D10_CREATE_DEVICE_BGRA_SUPPORT)))
    {
        hr = pDCompositionCreateDevice(dxgi_device2, &IID_IDCompositionDevice, (void **)&dcomp_device2);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        hr = IDCompositionDevice_CreateTranslateTransform(dcomp_device2, &foreign);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        if (SUCCEEDED(hr))
        {
            hr = IDCompositionVisual_SetTransform_1(visual, (IDCompositionTransform *)foreign);
            ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);
            IDCompositionTranslateTransform_Release(foreign);
        }
        refcount = IDCompositionDevice_Release(dcomp_device2);
        ok(!refcount, "Device has %lu references left.\n", refcount);
        refcount = IDXGIDevice_Release(dxgi_device2);
        ok(!refcount, "Device has %lu references left.\n", refcount);
    }

    /* The application may release the transform after Commit: the visual keeps using it without a reference */
    if ((hwnd = create_window()))
    {
        hr = IDCompositionDevice_CreateTargetForHwnd(dcomp_device, hwnd, FALSE, &target);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        if (SUCCEEDED(hr))
        {
            hr = IDCompositionTarget_SetRoot(target, visual);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            hr = IDCompositionTranslateTransform_SetOffsetX(translate, 10.0f);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            hr = IDCompositionVisual_SetTransform_1(visual, (IDCompositionTransform *)translate);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            hr = IDCompositionDevice_Commit(dcomp_device);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            refcount = IDCompositionTranslateTransform_Release(translate);
            ok(!refcount, "Transform has %lu references left.\n", refcount);
            translate = NULL;
            hr = IDCompositionVisual_SetOffsetX(visual, 1.0f);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            hr = IDCompositionDevice_Commit(dcomp_device);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            hr = IDCompositionVisual_SetTransform_1(visual, NULL);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            hr = IDCompositionDevice_Commit(dcomp_device);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            IDCompositionTarget_SetRoot(target, NULL);
            IDCompositionTarget_Release(target);
        }
        DestroyWindow(hwnd);
    }

    if (translate) IDCompositionTranslateTransform_Release(translate);
    IDCompositionVisual_Release(visual);
done:
    refcount = IDCompositionDevice_Release(dcomp_device);
    ok(!refcount, "Device has %lu references left.\n", refcount);
    refcount = IDXGIDevice_Release(dxgi_device);
    ok(!refcount, "Device has %lu references left.\n", refcount);
}

/* The viewer's thread uses the viewer's D3D11 device (immediate context: draws into its own surface, commits its device) while
 * another thread commits the portal's device. A Commit of the portal redraws the viewer's window on the thread that committed,
 * so it must not touch the D3D11 device the application uses on its own thread. Failures show as a removed device, a failed
 * Commit, a wrong final color or a crash. */
struct viewer_thread
{
    IDCompositionDesktopDevice *device;
    ID3D11Device *d3d11_device;
    IDCompositionSurface *surface;
    unsigned int iterations;
    LONG failures;
};

static DWORD WINAPI viewer_thread_proc(void *arg)
{
    struct viewer_thread *t = arg;
    unsigned int i;

    for (i = 0; i < t->iterations; ++i)
    {
        render_surface_color(t->d3d11_device, t->surface, (i & 1) ? 1.0f : 0.0f, 0.0f, (i & 1) ? 0.0f : 1.0f);
        if (FAILED(IDCompositionDesktopDevice_Commit(t->device))) InterlockedIncrement(&t->failures);
    }
    return 0;
}

static void test_shared_visual_portal_viewer_thread(void)
{
    static const unsigned int window_size = 200, surface_size = 100, iterations = 300;
    typedef HRESULT (WINAPI *create_handle_t)(HANDLE *);
    IDCompositionVisual2 *shared, *portal_root, *own_root;
    IDCompositionDesktopDevice *viewer, *portal_device;
    IDCompositionTarget *window_target, *portal;
    IDCompositionSurface *own_surface, *portal_surface;
    create_handle_t create_handle;
    D3D_FEATURE_LEVEL feature_level;
    struct viewer_thread vt = {0};
    ID3D11Device *d3d11_device;
    HANDLE handle, thread;
    unsigned int i;
    ULONG refcount;
    HRESULT hr;
    HWND hwnd;

    create_handle = (void *)GetProcAddress(GetModuleHandleW(L"dcomp.dll"), "DCompositionCreateSharedVisualHandle");
    if (!create_handle || !pDCompositionCreateDevice3)
    {
        win_skip("DCompositionCreateSharedVisualHandle() or DCompositionCreateDevice3() is unavailable.\n");
        return;
    }
    hwnd = CreateWindowExW(WS_EX_TOPMOST, L"static", L"dcomp_portal_viewer_thread",
            WS_OVERLAPPED | WS_VISIBLE, 0, 0, window_size, window_size, NULL, NULL, NULL, NULL);
    ok(hwnd != NULL, "Failed to create window.\n");
    if (!hwnd) return;
    MoveWindow(hwnd, 0, 0, window_size, window_size, TRUE);
    hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, NULL, 0,
            D3D11_SDK_VERSION, &d3d11_device, &feature_level, NULL);
    if (FAILED(hr))
        hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_WARP, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, NULL, 0,
                D3D11_SDK_VERSION, &d3d11_device, &feature_level, NULL);
    ok(hr == S_OK, "Failed to create D3D11 device, hr %#lx.\n", hr);
    if (FAILED(hr))
    {
        DestroyWindow(hwnd);
        return;
    }

    /* the viewer: its window shows the shared visual, with a surface of its own as the visual's sibling content */
    hr = pDCompositionCreateDevice3((IUnknown *)d3d11_device, &IID_IDCompositionDesktopDevice, (void **)&viewer);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = create_handle(&handle);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = open_shared(viewer, handle, &IID_IDCompositionVisual2, (void **)&shared);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_CreateVisual(viewer, &own_root);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    own_surface = create_color_surface(viewer, d3d11_device, surface_size, 0.0f, 0.0f, 1.0f);
    ok(own_surface != NULL, "Failed to create the viewer's surface.\n");
    hr = IDCompositionVisual2_SetContent(own_root, (IUnknown *)own_surface);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionVisual2_AddVisual(own_root, (IDCompositionVisual *)shared, TRUE, NULL);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionVisual2_SetOffsetX(shared, 100.0f);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_CreateTargetForHwnd(viewer, hwnd, TRUE, &window_target);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionTarget_SetRoot(window_target, (IDCompositionVisual *)own_root);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_Commit(viewer);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    /* the portal: another device, a surface that changes at each Commit */
    hr = pDCompositionCreateDevice3((IUnknown *)d3d11_device, &IID_IDCompositionDesktopDevice, (void **)&portal_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = open_shared(portal_device, handle, &IID_IDCompositionTarget, (void **)&portal);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_CreateVisual(portal_device, &portal_root);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    portal_surface = create_color_surface(portal_device, d3d11_device, surface_size, 0.0f, 1.0f, 0.0f);
    ok(portal_surface != NULL, "Failed to create the portal's surface.\n");
    hr = IDCompositionVisual2_SetContent(portal_root, (IUnknown *)portal_surface);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionTarget_SetRoot(portal, (IDCompositionVisual *)portal_root);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_Commit(portal_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_WaitForCommitCompletion(portal_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    expect_rendered_color(hwnd, 150, 50, RGB(0, 0xff, 0));

    /* the viewer's thread draws on the D3D11 device and commits; this thread commits the portal, with new pixels each time */
    vt.device = viewer;
    vt.d3d11_device = d3d11_device;
    vt.surface = own_surface;
    vt.iterations = iterations;
    thread = CreateThread(NULL, 0, viewer_thread_proc, &vt, 0, NULL);
    ok(thread != NULL, "Failed to create thread.\n");
    for (i = 0; i < iterations; ++i)
    {
        /* nothing is drawn here: the D3D11 device belongs to the viewer's thread. Every Commit publishes a snapshot and redraws
         * the viewers anyway (PORTAL_SNAPSHOT_DESIGN.md, section 1) */
        hr = IDCompositionDesktopDevice_Commit(portal_device);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        if (FAILED(hr)) break;
    }
    ok(WaitForSingleObject(thread, 120000) == WAIT_OBJECT_0, "The viewer's thread did not end.\n");
    CloseHandle(thread);
    ok(!vt.failures, "%ld commits of the viewer failed.\n", vt.failures);
    hr = ID3D11Device_GetDeviceRemovedReason(d3d11_device);
    ok(hr == S_OK, "The D3D11 device was removed, hr %#lx.\n", hr);

    /* both devices still work: a last Commit shows the viewer's own surface and the portal's */
    render_surface_color(d3d11_device, own_surface, 1.0f, 1.0f, 0.0f);
    hr = IDCompositionDesktopDevice_Commit(viewer);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_WaitForCommitCompletion(viewer);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    expect_rendered_color(hwnd, 50, 50, RGB(0xff, 0xff, 0));
    expect_rendered_color(hwnd, 150, 50, RGB(0, 0xff, 0));

    hr = IDCompositionTarget_SetRoot(portal, NULL);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_Commit(portal_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    IDCompositionSurface_Release(portal_surface);
    IDCompositionVisual2_Release(portal_root);
    IDCompositionTarget_Release(portal);
    refcount = IDCompositionDesktopDevice_Release(portal_device);
    ok(!refcount, "Portal device has %lu references left.\n", refcount);
    IDCompositionTarget_Release(window_target);
    IDCompositionSurface_Release(own_surface);
    IDCompositionVisual2_Release(own_root);
    IDCompositionVisual2_Release(shared);
    CloseHandle(handle);
    refcount = IDCompositionDesktopDevice_Release(viewer);
    ok(!refcount, "Viewer has %lu references left.\n", refcount);
    refcount = ID3D11Device_Release(d3d11_device);
    ok(!refcount, "Device has %lu references left.\n", refcount);
    DestroyWindow(hwnd);
}

/* WINE_EXPERIMENTAL=dcomplayers on Wayland (WineExplorer docs/WAYLAND_DCOMP_LAYERS.md, G4B/E): a composition surface
 * and a swap chain in one scene are shown as compositor layers, with no composition and no readback in the
 * application. The surface's two snapshot frames are the layer's two buffers: a draw after a Commit shows after the
 * next one, an unchanged surface shows without a copy, and releasing the surface while it is shown leaves the
 * window showing what is left. Where the scene cannot be layers (X11, no WGL_WINE_layer, the flag off) the test
 * skips: the other tests cover the composed routes. */
/* WINE_DCOMP_TEST_HOLD_MS: keep the frame on the screen that long (the harness grabs it from the compositor, tests/wex/run-layers.sh) */
static void hold_frame(void)
{
    char env[16];

    if (GetEnvironmentVariableA("WINE_DCOMP_TEST_HOLD_MS", env, sizeof(env)))
    {
        DWORD end = GetTickCount() + atoi(env);
        MSG msg;

        while ((int)(end - GetTickCount()) > 0)
        {
            while (PeekMessageW(&msg, 0, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
            Sleep(10);
        }
    }
}

static void test_surface_layer(void)
{
    static const unsigned int window_size = 300;
    DXGI_SWAP_CHAIN_DESC1 desc = {64, 64, DXGI_FORMAT_B8G8R8A8_UNORM, FALSE, {1, 0}, DXGI_USAGE_RENDER_TARGET_OUTPUT, 2,
            DXGI_SCALING_STRETCH, DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL, DXGI_ALPHA_MODE_PREMULTIPLIED, 0};
    static const float magenta[4] = {1.0f, 0.0f, 1.0f, 1.0f};
    IDCompositionSurfaceFactory *surface_factory;
    IDCompositionDesktopDevice *desktop_device;
    IDCompositionVisual2 *visual, *visual2, *visual3;
    struct dcomp_stats stats, stats2;
    ID3D11Device *d3d11_device;
    IDCompositionSurface *surface;
    ID3D11DeviceContext *context;
    ID3D11RenderTargetView *rtv;
    IDXGISwapChain1 *swapchain = NULL;
    IDCompositionTarget *target;
    IDXGIFactory2 *factory = NULL;
    IDXGIAdapter *adapter;
    IDXGIDevice *dxgi_device;
    ID3D11Texture2D *buffer;
    char env[64];
    ULONG refcount;
    HRESULT hr;
    HWND hwnd;
    int i;

    if (!GetProcAddress(GetModuleHandleA("ntdll.dll"), "wine_get_version")
            || !GetEnvironmentVariableA("WINE_EXPERIMENTAL", env, sizeof(env)) || !strstr(env, "dcomplayers"))
    {
        skip("WINE_EXPERIMENTAL=dcomplayers is not set.\n");
        return;
    }
    hwnd = CreateWindowExW(WS_EX_TOPMOST, L"static", L"dcomp_surface_layer",
            WS_OVERLAPPED | WS_VISIBLE, 0, 0, window_size, window_size, NULL, NULL, NULL, NULL);
    ok(hwnd != NULL, "Failed to create window.\n");
    MoveWindow(hwnd, 0, 0, window_size, window_size, TRUE);
    UpdateWindow(hwnd);
    {
        MSG msg;
        while (PeekMessageW(&msg, 0, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
    }
    if (!(d3d11_device = create_d3d11_device()))
    {
        skip("No D3D11 device.\n");
        DestroyWindow(hwnd);
        return;
    }
    hr = pDCompositionCreateDevice2((IUnknown *)d3d11_device, &IID_IDCompositionDesktopDevice, (void **)&desktop_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_CreateTargetForHwnd(desktop_device, hwnd, TRUE, &target);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    IDCompositionDesktopDevice_CreateVisual(desktop_device, &visual);
    IDCompositionTarget_SetRoot(target, (IDCompositionVisual *)visual);
    IDCompositionDesktopDevice_CreateSurfaceFactory(desktop_device, (IUnknown *)d3d11_device, &surface_factory);
    hr = IDCompositionSurfaceFactory_CreateSurface(surface_factory, 100, 100,
            DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED, &surface);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    /* a swap chain for the counters, and as the layer that shares the scene with the surface */
    ID3D11Device_QueryInterface(d3d11_device, &IID_IDXGIDevice, (void **)&dxgi_device);
    IDXGIDevice_GetAdapter(dxgi_device, &adapter);
    IDXGIAdapter_GetParent(adapter, &IID_IDXGIFactory2, (void **)&factory);
    hr = IDXGIFactory2_CreateSwapChainForComposition(factory, (IUnknown *)d3d11_device, &desc, NULL, &swapchain);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    IDXGIFactory2_Release(factory);
    IDXGIAdapter_Release(adapter);
    IDXGIDevice_Release(dxgi_device);
    if (swapchain && SUCCEEDED(IDXGISwapChain1_GetBuffer(swapchain, 0, &IID_ID3D11Texture2D, (void **)&buffer)))
    {
        if (SUCCEEDED(ID3D11Device_CreateRenderTargetView(d3d11_device, (ID3D11Resource *)buffer, NULL, &rtv)))
        {
            ID3D11Device_GetImmediateContext(d3d11_device, &context);
            ID3D11DeviceContext_ClearRenderTargetView(context, rtv, magenta);
            ID3D11DeviceContext_Release(context);
            ID3D11RenderTargetView_Release(rtv);
        }
        ID3D11Texture2D_Release(buffer);
        hr = IDXGISwapChain1_Present(swapchain, 0, 0);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    }
    if (!swapchain)
    {
        IDCompositionSurface_Release(surface);
        IDCompositionSurfaceFactory_Release(surface_factory);
        IDCompositionTarget_Release(target);
        IDCompositionVisual2_Release(visual);
        IDCompositionDesktopDevice_Release(desktop_device);
        ID3D11Device_Release(d3d11_device);
        DestroyWindow(hwnd);
        return;
    }
    IDCompositionDesktopDevice_CreateVisual(desktop_device, &visual2);
    IDCompositionVisual2_SetOffsetX(visual2, 150.0f);
    IDCompositionVisual2_SetContent(visual2, (IUnknown *)swapchain);
    IDCompositionVisual2_AddVisual(visual, (IDCompositionVisual *)visual2, FALSE, NULL);
    IDCompositionDesktopDevice_CreateVisual(desktop_device, &visual3);
    IDCompositionVisual2_SetOffsetY(visual3, 150.0f);
    IDCompositionVisual2_SetContent(visual3, (IUnknown *)surface);
    IDCompositionVisual2_AddVisual(visual, (IDCompositionVisual *)visual3, FALSE, NULL);

    render_surface_color(d3d11_device, surface, 0.0f, 1.0f, 0.0f);
    /* the pair is made by the second Commit of a changed surface, so a few Commits with draws in between */
    for (i = 0; i < 4; ++i)
    {
        render_surface_color(d3d11_device, surface, 0.0f, i & 1, 1.0f - (i & 1));
        commit_and_wait(desktop_device);
    }
    render_surface_color(d3d11_device, surface, 0.0f, 1.0f, 0.0f);
    commit_and_wait(desktop_device);
    commit_and_wait(desktop_device);
    expect_rendered_color(hwnd, 20, 170, RGB(0, 0xff, 0));
    expect_rendered_color(hwnd, 170, 20, RGB(0xff, 0, 0xff));
    hold_frame();
    if (!get_dcomp_stats(swapchain, &stats))
    {
        win_skip("No composition counters.\n");
        goto done;
    }
    if (!stats.layer_scenes)
    {
        skip("The scene is not shown as compositor layers here.\n");
        goto done;
    }
    ok(stats.surface_layers_shown, "The surface was never a layer.\n");

    /* the layer route composes nothing and reads nothing back, Commit after Commit */
    render_surface_color(d3d11_device, surface, 1.0f, 0.0f, 0.0f);
    commit_and_wait(desktop_device);
    expect_rendered_color(hwnd, 20, 170, RGB(0xff, 0, 0));
    hold_frame();
    get_dcomp_stats(swapchain, &stats2);
    ok(stats2.cpu_compositions == stats.cpu_compositions, "Got %I64u CPU compositions, expected %I64u.\n",
            stats2.cpu_compositions, stats.cpu_compositions);
    ok(stats2.surface_map_readbacks == stats.surface_map_readbacks, "Got %I64u readbacks.\n", stats2.surface_map_readbacks);
    ok(stats2.surface_layers_shown > stats.surface_layers_shown, "Got %I64u surface layers, expected more than %I64u.\n",
            stats2.surface_layers_shown, stats.surface_layers_shown);

    /* the snapshot rule: a draw after a Commit shows after the next one, also while the window is repainted */
    stats = stats2;
    render_surface_color(d3d11_device, surface, 0.0f, 0.0f, 1.0f);
    expect_kept_color(hwnd, 20, 170, RGB(0xff, 0, 0));
    commit_and_wait(desktop_device);
    expect_rendered_color(hwnd, 20, 170, RGB(0, 0, 0xff));
    hold_frame();
    /* an unchanged surface: no copy, still a layer */
    get_dcomp_stats(swapchain, &stats2);
    commit_and_wait(desktop_device);
    get_dcomp_stats(swapchain, &stats);
    ok(stats.surface_snapshots == stats2.surface_snapshots, "Got %I64u snapshots, expected %I64u.\n",
            stats.surface_snapshots, stats2.surface_snapshots);
    ok(stats.surface_layers_shown > stats2.surface_layers_shown, "Got %I64u surface layers, expected more than %I64u.\n",
            stats.surface_layers_shown, stats2.surface_layers_shown);
    expect_rendered_color(hwnd, 20, 170, RGB(0, 0, 0xff));

    /* a tree shaped like a XAML island's: most of its layers are empty (structure only), few carry a surface. The empty
     * ones must not send the scene to the composed route, and every surface of the scene is a layer */
    {
        IDCompositionVisual2 *empty[6], *visual4;
        IDCompositionSurface *surface2;
        unsigned int k;

        for (k = 0; k < ARRAY_SIZE(empty); ++k) IDCompositionDesktopDevice_CreateVisual(desktop_device, &empty[k]);
        IDCompositionVisual2_AddVisual(visual, (IDCompositionVisual *)empty[0], FALSE, NULL);
        IDCompositionVisual2_AddVisual(empty[0], (IDCompositionVisual *)empty[1], FALSE, NULL);
        IDCompositionVisual2_SetOffsetX(empty[1], 10.0f);
        IDCompositionVisual2_AddVisual(empty[1], (IDCompositionVisual *)empty[2], FALSE, NULL);
        for (k = 3; k < ARRAY_SIZE(empty); ++k)
        {
            IDCompositionVisual2_SetOffsetY(empty[k], 5.0f * k);
            IDCompositionVisual2_AddVisual(visual, (IDCompositionVisual *)empty[k], FALSE, NULL);
        }
        get_dcomp_stats(swapchain, &stats2);
        render_surface_color(d3d11_device, surface, 1.0f, 0.0f, 0.0f);
        commit_and_wait(desktop_device);
        get_dcomp_stats(swapchain, &stats);
        ok(stats.cpu_compositions == stats2.cpu_compositions, "Got %I64u CPU compositions with empty layers, expected %I64u.\n",
                stats.cpu_compositions, stats2.cpu_compositions);
        ok(stats.surface_layers_shown > stats2.surface_layers_shown, "Got %I64u surface layers with empty layers, expected more than %I64u.\n",
                stats.surface_layers_shown, stats2.surface_layers_shown);

        /* a second surface in the same scene, under the empty structure */
        hr = IDCompositionSurfaceFactory_CreateSurface(surface_factory, 100, 100,
                DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED, &surface2);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        IDCompositionDesktopDevice_CreateVisual(desktop_device, &visual4);
        IDCompositionVisual2_SetOffsetX(visual4, 140.0f);   /* plus the 10 of its parent */
        IDCompositionVisual2_SetOffsetY(visual4, 150.0f);
        IDCompositionVisual2_SetContent(visual4, (IUnknown *)surface2);
        IDCompositionVisual2_AddVisual(empty[2], (IDCompositionVisual *)visual4, FALSE, NULL);
        for (i = 0; i < 4; ++i)
        {
            render_surface_color(d3d11_device, surface2, 1.0f, 1.0f, i & 1 ? 1.0f : 0.0f);
            render_surface_color(d3d11_device, surface, 0.0f, 0.0f, 1.0f);
            commit_and_wait(desktop_device);
        }
        render_surface_color(d3d11_device, surface2, 1.0f, 1.0f, 0.0f);
        commit_and_wait(desktop_device);
        get_dcomp_stats(swapchain, &stats2);
        render_surface_color(d3d11_device, surface2, 1.0f, 1.0f, 0.0f);
        render_surface_color(d3d11_device, surface, 0.0f, 0.0f, 1.0f);
        commit_and_wait(desktop_device);
        get_dcomp_stats(swapchain, &stats);
        ok(stats.cpu_compositions == stats2.cpu_compositions, "Got %I64u CPU compositions with two surfaces, expected %I64u.\n",
                stats.cpu_compositions, stats2.cpu_compositions);
        ok(stats.surface_layers_shown >= stats2.surface_layers_shown + 2, "Got %I64u surface layers with two surfaces, expected %I64u.\n",
                stats.surface_layers_shown, stats2.surface_layers_shown + 2);
        expect_rendered_color(hwnd, 20, 170, RGB(0, 0, 0xff));
        expect_rendered_color(hwnd, 170, 170, RGB(0xff, 0xff, 0));
        hold_frame();

        /* one of the two goes away while its layer is shown */
        IDCompositionVisual2_SetContent(visual4, NULL);
        IDCompositionSurface_Release(surface2);
        commit_and_wait(desktop_device);
        expect_rendered_color(hwnd, 20, 170, RGB(0, 0, 0xff));
        IDCompositionVisual2_Release(visual4);
        IDCompositionVisual2_RemoveAllVisuals(visual);
        for (k = 0; k < ARRAY_SIZE(empty); ++k)
        {
            IDCompositionVisual2_RemoveAllVisuals(empty[k]);
            IDCompositionVisual2_Release(empty[k]);
        }
        IDCompositionVisual2_AddVisual(visual, (IDCompositionVisual *)visual2, FALSE, NULL);
        IDCompositionVisual2_AddVisual(visual, (IDCompositionVisual *)visual3, FALSE, NULL);
        commit_and_wait(desktop_device);
    }

    /* the surface goes away while its layer is shown: the window shows what is left, and nothing breaks */
    IDCompositionVisual2_SetContent(visual3, NULL);
    IDCompositionSurface_Release(surface);
    surface = NULL;
    commit_and_wait(desktop_device);
    expect_rendered_color(hwnd, 170, 20, RGB(0xff, 0, 0xff));

done:
    IDCompositionVisual2_RemoveAllVisuals(visual);
    IDCompositionVisual2_SetContent(visual2, NULL);
    IDCompositionVisual2_SetContent(visual3, NULL);
    commit_and_wait(desktop_device);
    IDCompositionVisual2_Release(visual3);
    IDCompositionVisual2_Release(visual2);
    IDXGISwapChain1_Release(swapchain);
    if (surface) IDCompositionSurface_Release(surface);
    IDCompositionSurfaceFactory_Release(surface_factory);
    IDCompositionTarget_Release(target);
    IDCompositionVisual2_Release(visual);
    IDCompositionDesktopDevice_Release(desktop_device);
    refcount = ID3D11Device_Release(d3d11_device);
    ok(!refcount, "Device has %lu references left.\n", refcount);
    DestroyWindow(hwnd);
}

/* One composition surface in two targets (two windows of one device): each target has its own pair of snapshot frames
 * and its own layer, so each shows it as layers, a draw is snapshotted once per target, and taking the surface out of
 * one target leaves the other as it is. */
static void test_surface_two_targets(void)
{
    static const unsigned int window_size = 300;
    DXGI_SWAP_CHAIN_DESC1 desc = {64, 64, DXGI_FORMAT_B8G8R8A8_UNORM, FALSE, {1, 0}, DXGI_USAGE_RENDER_TARGET_OUTPUT, 2,
            DXGI_SCALING_STRETCH, DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL, DXGI_ALPHA_MODE_PREMULTIPLIED, 0};
    static const float colours[2][4] = {{1.0f, 0.0f, 1.0f, 1.0f}, {0.0f, 1.0f, 1.0f, 1.0f}};
    IDCompositionVisual2 *root[2], *chain_visual[2], *surface_visual[2];
    IDCompositionSurfaceFactory *surface_factory;
    IDCompositionDesktopDevice *desktop_device;
    struct dcomp_stats stats[2], stats2[2];
    IDXGISwapChain1 *swapchain[2] = {0};
    IDCompositionTarget *target[2];
    ID3D11DeviceContext *context;
    IDCompositionSurface *surface;
    ID3D11Device *d3d11_device;
    ID3D11RenderTargetView *rtv;
    IDXGIDevice *dxgi_device;
    IDXGIFactory2 *factory;
    IDXGIAdapter *adapter;
    ID3D11Texture2D *buffer;
    HWND hwnd[2];
    char env[64];
    HRESULT hr;
    int i, k;

    if (!GetProcAddress(GetModuleHandleA("ntdll.dll"), "wine_get_version")
            || !GetEnvironmentVariableA("WINE_EXPERIMENTAL", env, sizeof(env)) || !strstr(env, "dcomplayers"))
    {
        skip("WINE_EXPERIMENTAL=dcomplayers is not set.\n");
        return;
    }
    for (i = 0; i < 2; ++i)
    {
        hwnd[i] = CreateWindowExW(WS_EX_TOPMOST, L"static", L"dcomp_two_targets",
                WS_OVERLAPPED | WS_VISIBLE, 330 * i, 0, window_size, window_size, NULL, NULL, NULL, NULL);
        ok(hwnd[i] != NULL, "Failed to create window.\n");
    }
    {
        MSG msg;
        while (PeekMessageW(&msg, 0, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
    }
    if (!(d3d11_device = create_d3d11_device()))
    {
        skip("No D3D11 device.\n");
        for (i = 0; i < 2; ++i) DestroyWindow(hwnd[i]);
        return;
    }
    hr = pDCompositionCreateDevice2((IUnknown *)d3d11_device, &IID_IDCompositionDesktopDevice, (void **)&desktop_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    IDCompositionDesktopDevice_CreateSurfaceFactory(desktop_device, (IUnknown *)d3d11_device, &surface_factory);
    hr = IDCompositionSurfaceFactory_CreateSurface(surface_factory, 100, 100,
            DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED, &surface);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    ID3D11Device_QueryInterface(d3d11_device, &IID_IDXGIDevice, (void **)&dxgi_device);
    IDXGIDevice_GetAdapter(dxgi_device, &adapter);
    IDXGIAdapter_GetParent(adapter, &IID_IDXGIFactory2, (void **)&factory);
    for (i = 0; i < 2; ++i)
    {
        hr = IDCompositionDesktopDevice_CreateTargetForHwnd(desktop_device, hwnd[i], TRUE, &target[i]);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        hr = IDXGIFactory2_CreateSwapChainForComposition(factory, (IUnknown *)d3d11_device, &desc, NULL, &swapchain[i]);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        if (swapchain[i] && SUCCEEDED(IDXGISwapChain1_GetBuffer(swapchain[i], 0, &IID_ID3D11Texture2D, (void **)&buffer)))
        {
            if (SUCCEEDED(ID3D11Device_CreateRenderTargetView(d3d11_device, (ID3D11Resource *)buffer, NULL, &rtv)))
            {
                ID3D11Device_GetImmediateContext(d3d11_device, &context);
                ID3D11DeviceContext_ClearRenderTargetView(context, rtv, colours[i]);
                ID3D11DeviceContext_Release(context);
                ID3D11RenderTargetView_Release(rtv);
            }
            ID3D11Texture2D_Release(buffer);
            IDXGISwapChain1_Present(swapchain[i], 0, 0);
        }
        IDCompositionDesktopDevice_CreateVisual(desktop_device, &root[i]);
        IDCompositionTarget_SetRoot(target[i], (IDCompositionVisual *)root[i]);
        IDCompositionDesktopDevice_CreateVisual(desktop_device, &chain_visual[i]);
        IDCompositionVisual2_SetOffsetX(chain_visual[i], 150.0f);
        IDCompositionVisual2_SetContent(chain_visual[i], (IUnknown *)swapchain[i]);
        IDCompositionVisual2_AddVisual(root[i], (IDCompositionVisual *)chain_visual[i], FALSE, NULL);
        IDCompositionDesktopDevice_CreateVisual(desktop_device, &surface_visual[i]);
        IDCompositionVisual2_SetOffsetY(surface_visual[i], 150.0f);
        IDCompositionVisual2_SetContent(surface_visual[i], (IUnknown *)surface);
        IDCompositionVisual2_AddVisual(root[i], (IDCompositionVisual *)surface_visual[i], FALSE, NULL);
    }
    IDXGIFactory2_Release(factory);
    IDXGIAdapter_Release(adapter);
    IDXGIDevice_Release(dxgi_device);
    if (!swapchain[0] || !swapchain[1]) goto done;

    /* yellow in both windows; a few Commits so that both pairs exist */
    for (k = 0; k < 5; ++k)
    {
        render_surface_color(d3d11_device, surface, 1.0f, k & 1 ? 1.0f : 0.0f, 0.0f);
        commit_and_wait(desktop_device);
    }
    render_surface_color(d3d11_device, surface, 1.0f, 1.0f, 0.0f);
    commit_and_wait(desktop_device);
    commit_and_wait(desktop_device);
    if (!get_dcomp_stats(swapchain[0], &stats[0]) || !get_dcomp_stats(swapchain[1], &stats[1]))
    {
        win_skip("No composition counters.\n");
        goto done;
    }
    if (!stats[0].layer_scenes || !stats[1].layer_scenes)
    {
        skip("The scenes are not shown as compositor layers here.\n");
        goto done;
    }
    for (i = 0; i < 2; ++i)
        ok(stats[i].surface_layers_shown, "The surface was never a layer in target %d.\n", i);

    /* one draw: both targets snapshot it (twice the copies of one target), neither composes or reads back */
    render_surface_color(d3d11_device, surface, 1.0f, 0.0f, 0.0f);
    commit_and_wait(desktop_device);
    for (i = 0; i < 2; ++i) get_dcomp_stats(swapchain[i], &stats2[i]);
    for (i = 0; i < 2; ++i)
    {
        ok(stats2[i].surface_snapshots == stats[i].surface_snapshots + 1, "Target %d: got %I64u snapshots, expected %I64u.\n",
                i, stats2[i].surface_snapshots, stats[i].surface_snapshots + 1);
        ok(stats2[i].surface_layers_shown > stats[i].surface_layers_shown, "Target %d: got %I64u surface layers, expected more than %I64u.\n",
                i, stats2[i].surface_layers_shown, stats[i].surface_layers_shown);
        ok(stats2[i].cpu_compositions == stats[i].cpu_compositions, "Target %d: got %I64u CPU compositions, expected %I64u.\n",
                i, stats2[i].cpu_compositions, stats[i].cpu_compositions);
        ok(stats2[i].surface_map_readbacks == stats[i].surface_map_readbacks, "Target %d: got %I64u readbacks.\n",
                i, stats2[i].surface_map_readbacks);
    }
    expect_rendered_color(hwnd[0], 20, 170, RGB(0xff, 0, 0));
    expect_rendered_color(hwnd[1], 20, 170, RGB(0xff, 0, 0));
    /* the harness grabs the compositor's output (scripts/check-wayland-dcomp-layers.sh): yellow in both windows */
    render_surface_color(d3d11_device, surface, 1.0f, 1.0f, 0.0f);
    commit_and_wait(desktop_device);
    hold_frame();

    /* the surface leaves the second target: the first keeps showing it, as a layer */
    for (i = 0; i < 2; ++i) stats[i] = stats2[i];
    IDCompositionVisual2_SetContent(surface_visual[1], NULL);
    render_surface_color(d3d11_device, surface, 0.0f, 0.0f, 1.0f);
    commit_and_wait(desktop_device);
    for (i = 0; i < 2; ++i) get_dcomp_stats(swapchain[i], &stats2[i]);
    ok(stats2[0].surface_layers_shown > stats[0].surface_layers_shown, "Got %I64u surface layers, expected more than %I64u.\n",
            stats2[0].surface_layers_shown, stats[0].surface_layers_shown);
    ok(stats2[0].cpu_compositions == stats[0].cpu_compositions, "Got %I64u CPU compositions, expected %I64u.\n",
            stats2[0].cpu_compositions, stats[0].cpu_compositions);
    expect_rendered_color(hwnd[0], 20, 170, RGB(0, 0, 0xff));
    /* and the surface is released while the first target still shows it */
    IDCompositionVisual2_SetContent(surface_visual[0], NULL);
    IDCompositionSurface_Release(surface);
    surface = NULL;
    commit_and_wait(desktop_device);
    expect_rendered_color(hwnd[0], 170, 20, RGB(0xff, 0, 0xff));
    expect_rendered_color(hwnd[1], 170, 20, RGB(0, 0xff, 0xff));

done:
    for (i = 0; i < 2; ++i)
    {
        IDCompositionVisual2_RemoveAllVisuals(root[i]);
        IDCompositionVisual2_SetContent(chain_visual[i], NULL);
        IDCompositionVisual2_SetContent(surface_visual[i], NULL);
    }
    commit_and_wait(desktop_device);
    for (i = 0; i < 2; ++i)
    {
        IDCompositionVisual2_Release(surface_visual[i]);
        IDCompositionVisual2_Release(chain_visual[i]);
        IDCompositionVisual2_Release(root[i]);
        if (swapchain[i]) IDXGISwapChain1_Release(swapchain[i]);
        IDCompositionTarget_Release(target[i]);
    }
    if (surface) IDCompositionSurface_Release(surface);
    IDCompositionSurfaceFactory_Release(surface_factory);
    IDCompositionDesktopDevice_Release(desktop_device);
    ID3D11Device_Release(d3d11_device);
    for (i = 0; i < 2; ++i) DestroyWindow(hwnd[i]);
}

/* BINT-17: a swap chain layer's buffer the compositor still holds is never drawn into. The compositor's hold is
 * simulated (WINED3D_DCOMP_TEST_HOLD, see wined3d's dcomp_test_hold): with only the next buffer held another released
 * buffer takes its place (a swap); with every buffer held the application gets a spare and that frame is composed on
 * the CPU, instead of waiting 100 ms and drawing into a held buffer. */
static void present_colour(ID3D11Device *device, IDXGISwapChain1 *swapchain, const float *colour)
{
    ID3D11RenderTargetView *rtv;
    ID3D11DeviceContext *context;
    ID3D11Texture2D *buffer;

    if (SUCCEEDED(IDXGISwapChain1_GetBuffer(swapchain, 0, &IID_ID3D11Texture2D, (void **)&buffer)))
    {
        if (SUCCEEDED(ID3D11Device_CreateRenderTargetView(device, (ID3D11Resource *)buffer, NULL, &rtv)))
        {
            ID3D11Device_GetImmediateContext(device, &context);
            ID3D11DeviceContext_ClearRenderTargetView(context, rtv, colour);
            ID3D11DeviceContext_Release(context);
            ID3D11RenderTargetView_Release(rtv);
        }
        ID3D11Texture2D_Release(buffer);
    }
    IDXGISwapChain1_Present(swapchain, 0, 0);
}

static void test_swapchain_layer_held_buffers(void)
{
    DXGI_SWAP_CHAIN_DESC1 desc = {64, 64, DXGI_FORMAT_B8G8R8A8_UNORM, FALSE, {1, 0}, DXGI_USAGE_RENDER_TARGET_OUTPUT, 4,
            DXGI_SCALING_STRETCH, DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL, DXGI_ALPHA_MODE_PREMULTIPLIED, 0};
    static const float colours[3][4] = {{1.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 1.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 1.0f, 1.0f}};
    IDCompositionDesktopDevice *desktop_device;
    struct dcomp_stats stats, stats2;
    ID3D11Device *d3d11_device;
    IDXGIDevice *dxgi_device;
    IDCompositionTarget *target;
    IDCompositionVisual2 *visual;
    IDXGISwapChain1 *swapchain;
    IDXGIFactory2 *factory;
    IDXGIAdapter *adapter;
    DWORD start, elapsed;
    char env[64];
    HWND hwnd;
    HRESULT hr;
    int i;

    if (!GetProcAddress(GetModuleHandleA("ntdll.dll"), "wine_get_version")
            || !GetEnvironmentVariableA("WINE_EXPERIMENTAL", env, sizeof(env)) || !strstr(env, "dcomplayers"))
    {
        skip("WINE_EXPERIMENTAL=dcomplayers is not set.\n");
        return;
    }
    hwnd = CreateWindowExW(WS_EX_TOPMOST, L"static", L"dcomp_held_buffers",
            WS_OVERLAPPED | WS_VISIBLE, 0, 0, 200, 200, NULL, NULL, NULL, NULL);
    ok(hwnd != NULL, "Failed to create window.\n");
    {
        MSG msg;
        while (PeekMessageW(&msg, 0, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
    }
    if (!(d3d11_device = create_d3d11_device()))
    {
        skip("No D3D11 device.\n");
        DestroyWindow(hwnd);
        return;
    }
    hr = pDCompositionCreateDevice2((IUnknown *)d3d11_device, &IID_IDCompositionDesktopDevice, (void **)&desktop_device);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_CreateTargetForHwnd(desktop_device, hwnd, TRUE, &target);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    ID3D11Device_QueryInterface(d3d11_device, &IID_IDXGIDevice, (void **)&dxgi_device);
    IDXGIDevice_GetAdapter(dxgi_device, &adapter);
    IDXGIAdapter_GetParent(adapter, &IID_IDXGIFactory2, (void **)&factory);
    hr = IDXGIFactory2_CreateSwapChainForComposition(factory, (IUnknown *)d3d11_device, &desc, NULL, &swapchain);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    IDXGIFactory2_Release(factory);
    IDXGIAdapter_Release(adapter);
    IDXGIDevice_Release(dxgi_device);
    IDCompositionDesktopDevice_CreateVisual(desktop_device, &visual);
    IDCompositionTarget_SetRoot(target, (IDCompositionVisual *)visual);
    IDCompositionVisual2_SetContent(visual, (IUnknown *)swapchain);
    present_colour(d3d11_device, swapchain, colours[0]);
    commit_and_wait(desktop_device);
    for (i = 0; i < 4; ++i) present_colour(d3d11_device, swapchain, colours[i % 3]);
    if (!get_dcomp_stats(swapchain, &stats))
    {
        win_skip("No composition counters.\n");
        goto done;
    }
    if (!stats.layer_scenes)
    {
        skip("The scene is not shown as compositor layers here.\n");
        goto done;
    }
    ok(!stats.layer_buffers_held && !stats.layer_buffers_forced, "Got %I64u held, %I64u forced.\n",
            stats.layer_buffers_held, stats.layer_buffers_forced);

    /* only the next buffer is held: another one takes its place, still layers, nothing composed */
    SetEnvironmentVariableA("WINED3D_DCOMP_TEST_HOLD", "next");
    for (i = 0; i < 8; ++i) present_colour(d3d11_device, swapchain, colours[i % 3]);
    get_dcomp_stats(swapchain, &stats2);
    SetEnvironmentVariableA("WINED3D_DCOMP_TEST_HOLD", NULL);
    ok(stats2.layer_buffer_swaps > stats.layer_buffer_swaps, "Got %I64u swaps, expected more than %I64u.\n",
            stats2.layer_buffer_swaps, stats.layer_buffer_swaps);
    ok(stats2.layer_buffers_held == stats.layer_buffers_held, "Got %I64u spares, expected %I64u.\n",
            stats2.layer_buffers_held, stats.layer_buffers_held);
    ok(stats2.cpu_compositions == stats.cpu_compositions, "Got %I64u CPU compositions, expected %I64u.\n",
            stats2.cpu_compositions, stats.cpu_compositions);
    ok(stats2.layer_buffers_forced == 0, "Got %I64u held buffers handed out.\n", stats2.layer_buffers_forced);

    /* every buffer held: the application gets a spare, that frame is composed on the CPU, and nothing waits 100 ms
     * for a compositor that holds the buffer */
    stats = stats2;
    SetEnvironmentVariableA("WINED3D_DCOMP_TEST_HOLD", "all");
    start = GetTickCount();
    for (i = 0; i < 8; ++i) present_colour(d3d11_device, swapchain, colours[i % 3]);
    elapsed = GetTickCount() - start;
    SetEnvironmentVariableA("WINED3D_DCOMP_TEST_HOLD", NULL);
    get_dcomp_stats(swapchain, &stats2);
    ok(stats2.layer_buffers_held > stats.layer_buffers_held, "Got %I64u spares, expected more than %I64u.\n",
            stats2.layer_buffers_held, stats.layer_buffers_held);
    ok(stats2.cpu_compositions + stats2.gpu_compositions > stats.cpu_compositions + stats.gpu_compositions,
            "Got %I64u compositions, expected more than %I64u.\n", stats2.cpu_compositions + stats2.gpu_compositions,
            stats.cpu_compositions + stats.gpu_compositions);
    ok(stats2.layer_buffers_forced == 0, "Got %I64u held buffers handed out.\n", stats2.layer_buffers_forced);
    ok(elapsed < 8 * 100, "Eight Presents took %lu ms.\n", elapsed);

    /* the compositor lets go: layers again */
    Sleep(300);
    stats = stats2;
    for (i = 0; i < 8; ++i) present_colour(d3d11_device, swapchain, colours[i % 3]);
    get_dcomp_stats(swapchain, &stats2);
    ok(stats2.layers_shown > stats.layers_shown, "Got %I64u layers, expected more than %I64u.\n",
            stats2.layers_shown, stats.layers_shown);
    ok(stats2.layer_buffers_forced == 0, "Got %I64u held buffers handed out.\n", stats2.layer_buffers_forced);

done:
    SetEnvironmentVariableA("WINED3D_DCOMP_TEST_HOLD", NULL);
    IDCompositionVisual2_SetContent(visual, NULL);
    commit_and_wait(desktop_device);
    IDXGISwapChain1_Release(swapchain);
    IDCompositionVisual2_Release(visual);
    IDCompositionTarget_Release(target);
    IDCompositionDesktopDevice_Release(desktop_device);
    ID3D11Device_Release(d3d11_device);
    DestroyWindow(hwnd);
}

START_TEST(dcomp)
{
    HMODULE module;

    module = LoadLibraryW(L"dcomp.dll");
    if (!module)
    {
        win_skip("dcomp.dll not found.\n");
        return;
    }

    /* a compositor without a hardware cursor paints the pointer into what the tests read from the screen */
    ShowCursor(FALSE);

    pDCompositionCreateDevice = (void *)GetProcAddress(module, "DCompositionCreateDevice");
    pDCompositionCreateDevice2 = (void *)GetProcAddress(module, "DCompositionCreateDevice2");
    pDCompositionCreateDevice3 = (void *)GetProcAddress(module, "DCompositionCreateDevice3");

    {
        char **argv;
        if (winetest_get_mainargs(&argv) >= 4 && !strcmp(argv[2], "cpu_fast_child"))
        {
            cpu_fast_child(argv[3]);
            return;
        }
        if (winetest_get_mainargs(&argv) >= 4 && !strcmp(argv[2], "gpu_scene_child"))
        {
            gpu_scene_child(argv[3]);
            return;
        }
    }

    if (!pDCompositionCreateDevice)
    {
        win_skip("DCompositionCreateDevice() is unavailable.\n");
        FreeLibrary(module);
        return;
    }

    test_DCompositionCreateDevice();
    test_DCompositionCreateDevice2();
    test_DCompositionCreateDevice3();
    test_shared_visual();
    test_device_CreateTargetForHwnd();
    test_device_CreateVisual();
    test_device_CreateSurfaceFactory();
    test_surface_factory_CreateSurface();
    test_surface_interface();
    test_surface_begin_end_Draw();
    test_surface_suspend_scroll_virtual();
    test_surface_composition();
    test_surface_snapshots();
    test_surface_layer();
    test_surface_two_targets();
    test_swapchain_layer_held_buffers();
    test_cpu_composition_fast();
    test_gpu_scene();
    test_gpu_scene_sheet();
    test_gpu_scene_program();
    test_gpu_scene_layered();
    test_plain_toplevel();
    test_dwm_alpha_sheet();
    test_dwm_alpha_gl();
    test_dwm_alpha_toplevel();
    test_visual3();
    test_surface_partial_clear();
    test_shared_visual_portal();
    test_shared_visual_portal_cases();
    test_shared_visual_portal_viewer_thread();
    test_target_SetRoot();
    test_visual_SetContent();
    test_visual_SetBitmapInterpolationMode();
    test_visual_SetBorderMode();
    test_visual_SetBackFaceVisibility();
    test_visual_SetOffsetX();
    test_visual_SetOffsetXAnimation();
    test_animation();
    test_clip_animation();
    test_effect_group_opacity();
    test_transforms();
    test_visual_SetTransformObject();
    test_visual_SetTransform_scale();
    test_visual_AddVisual();

    FreeLibrary(module);
}

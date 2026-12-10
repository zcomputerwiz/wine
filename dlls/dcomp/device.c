/*
 * DirectComposition device implementation
 *
 * Copyright 2020 Nikolay Sivov for CodeWeavers
 * Copyright 2025 Zhiyi Zhang for CodeWeavers
 * Copyright 2026 Giang Nguyen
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
#include <stdio.h>
#include <math.h>
#include <float.h>

#define INITGUID
#define COBJMACROS
#include "initguid.h"
#include "windef.h"
#include "winbase.h"
#include "wingdi.h"
#include "winuser.h"
#include "uxtheme.h"
#include "objidl.h"
#include "dxgi.h"
#include "d3d11.h"
#include "d2d1_3.h"
struct wined3d_resource;
struct wined3d_texture;
struct wined3d_device_parent;
#include "wine/winedxgi.h"
#include "dcomp.h"
#include "wine/debug.h"
#include "wine/exception.h"
#include "wine/list.h"
#include "wine/dcomp_layer.h"
#include "wine/dcomp_underlay.h"
#include "wine/dcomp_shared.h"
#include "wine/d3d11_update_rect.h"

WINE_DEFAULT_DEBUG_CHANNEL(dcomp);

struct dcomp_device;
struct dcomp_target;
struct dcomp_visual;

static void dcomp_visual_unbind_tree(struct dcomp_visual *visual);
/* the vtable of the visuals: IDCompositionVisual2 (0 to 21), then IDCompositionVisualDebug and IDCompositionVisual3 (22 to 33),
 * then the private slots */
struct dcomp_visual_ext_vtbl
{
    struct IDCompositionVisual2Vtbl base;
    void *private_methods[42];   /* slots 22 to 63 (22 to 33 are IDCompositionVisualDebug and IDCompositionVisual3) */
};
static const struct dcomp_visual_ext_vtbl dcomp_visual_vtbl;
static const struct IDCompositionAnimationVtbl dcomp_animation_vtbl;
struct dcomp_animation;
static inline struct dcomp_animation *impl_from_IDCompositionAnimation(IDCompositionAnimation *iface);
static HRESULT dcomp_animation_check_for_property(IDCompositionAnimation *animation,
        struct dcomp_device *device);
struct dcomp_transform;
struct dcomp_animated_float;
static inline struct dcomp_transform *impl_from_IDCompositionTransform(IDCompositionTransform *iface);
static void dcomp_transform_hold(IDCompositionTransform *transform);
static void dcomp_transform_unhold(IDCompositionTransform *transform);
static float dcomp_animated_float_sample(const struct dcomp_animated_float *prop, LONGLONG now_100ns);
static SRWLOCK target_registration_lock = SRWLOCK_INIT;

struct dcomp_device;
struct dcomp_target;
struct dcomp_visual;
struct dcomp_share;
struct dcomp_portal_snapshot;

struct dcomp_effect_group
{
    IDCompositionEffectGroup IDCompositionEffectGroup_iface;
    LONG refcount;
    struct dcomp_device *device;
    float opacity;
    IDCompositionAnimation *opacity_animation;
    IDCompositionTransform3D *transform_3d;
};

/* A plain float property that may be driven by an attached animation. When an
 * animation is present it is sampled once at Commit (dcomp_animated_float_sample);
 * setting the plain value replaces the animation, as Windows does. */
struct dcomp_animated_float
{
    float value;
    IDCompositionAnimation *animation;
};

struct dcomp_rectangle_clip
{
    IDCompositionRectangleClip IDCompositionRectangleClip_iface;
    LONG refcount;
    struct dcomp_device *device;
    float left, top, right, bottom;
    float top_left_radius_x, top_left_radius_y;
    float top_right_radius_x, top_right_radius_y;
    float bottom_left_radius_x, bottom_left_radius_y;
    float bottom_right_radius_x, bottom_right_radius_y;
    IDCompositionAnimation *left_animation, *top_animation, *right_animation, *bottom_animation;
    IDCompositionAnimation *top_left_radius_x_animation, *top_left_radius_y_animation;
    IDCompositionAnimation *top_right_radius_x_animation, *top_right_radius_y_animation;
    IDCompositionAnimation *bottom_left_radius_x_animation, *bottom_left_radius_y_animation;
    IDCompositionAnimation *bottom_right_radius_x_animation, *bottom_right_radius_y_animation;
};

struct dcomp_visual_state
{
    float offset_x;
    float offset_y;
    IDCompositionAnimation *offset_x_animation;
    IDCompositionAnimation *offset_y_animation;
    BOOL has_clip;
    D2D_RECT_F clip;
    IDCompositionClip *clip_obj;
    IUnknown *content;
    IDCompositionEffect *effect;
    float opacity;
    enum DCOMPOSITION_OPACITY_MODE opacity_mode;
    enum DCOMPOSITION_BITMAP_INTERPOLATION_MODE interpolation_mode;
    enum DCOMPOSITION_BORDER_MODE border_mode;
    BOOL has_transform;
    D2D_MATRIX_3X2_F transform;
    /* Transform object attached with SetTransformObject. Not referenced (the
     * caller keeps it alive, matching Windows); its matrix is sampled at Commit. */
    IDCompositionTransform *transform_obj;
    float radius_tl_x, radius_tl_y;
    float radius_tr_x, radius_tr_y;
    float radius_bl_x, radius_bl_y;
    float radius_br_x, radius_br_y;
    /* IDCompositionVisual3: the visual's own opacity (multiplied with an effect group's), visibility, and the 3D
     * properties, which are kept but not drawn (the scene is 2D) */
    float visual_opacity;
    IDCompositionAnimation *visual_opacity_animation;
    BOOL hidden;
    enum DCOMPOSITION_DEPTH_MODE depth_mode;
    float offset_z;
    IDCompositionAnimation *offset_z_animation;
    IDCompositionTransform3D *transform_3d;
    BOOL has_transform_3d;
    D2D_MATRIX_4X4_F transform_3d_matrix;
};

struct dcomp_visual
{
    IDCompositionVisual2 IDCompositionVisual2_iface;
    LONG refcount;
    struct dcomp_device *device;
    /* A visual opened from a shared visual handle: its share (a reference) and its link in the share's visuals, which holds no
     * reference (Release takes the shared lock first). */
    struct dcomp_share *share;
    struct list share_entry;

    /* Pending state (modified by setters, staged for next Commit) */
    struct dcomp_visual_state pending;
    struct dcomp_visual *pending_parent;
    struct dcomp_visual *pending_children;
    struct dcomp_visual *pending_next_sibling;
    /* The last reference went while the visual had a parent: the parent keeps it until it is taken out (see Release). */
    BOOL kept;
    BOOL is_root;

    /* Active state (applied atomically on Commit) */
    struct dcomp_visual_state active;
    struct dcomp_visual *active_parent;
    struct dcomp_visual *active_children;
    struct dcomp_visual *active_next_sibling;

    /* the composition input sink attached by private method 35 (a handle value of the caller's), or NULL */
    HANDLE input_sink;
};

/* the sinks a scene or a portal snapshot shows (an island has one) */
#define DCOMP_MAX_INPUT_SINKS 8

static void dcomp_publish_input_sink(HWND hwnd, HANDLE sink);

enum dcomp_transform_type
{
    DCOMP_TRANSFORM_TRANSLATE,
    DCOMP_TRANSFORM_SCALE,
    DCOMP_TRANSFORM_ROTATE,
    DCOMP_TRANSFORM_SKEW,
    DCOMP_TRANSFORM_MATRIX,
};

/* A 2D transform object (IDCompositionTransform and derived). All five types
 * share this struct; only the fields matching `type` are meaningful. Each
 * property is a plain float plus an optional animation sampled at Commit. */
struct dcomp_transform
{
    IDCompositionTransform IDCompositionTransform_iface;
    LONG refcount;
    LONG total;     /* the references and the visual states' holds (dcomp_transform_hold) */
    struct dcomp_device *device;
    enum dcomp_transform_type type;
    struct dcomp_animated_float offset_x, offset_y;   /* translate */
    struct dcomp_animated_float scale_x, scale_y;     /* scale */
    struct dcomp_animated_float center_x, center_y;   /* scale / rotate / skew */
    struct dcomp_animated_float angle;                /* rotate */
    struct dcomp_animated_float angle_x, angle_y;     /* skew */
    struct dcomp_animated_float matrix[6];            /* matrix: m11,m12,m21,m22,m31,m32 */
};

struct dcomp_target
{
    IDCompositionTarget IDCompositionTarget_iface;
    LONG refcount;
    struct dcomp_device *device;
    struct list entry;   /* in the device's targets, or in its portal_targets for a portal */
    HWND hwnd;
    BOOL topmost;
    struct dcomp_visual *pending_root;
    struct dcomp_visual *active_root;
    /* A target opened from a shared visual handle is a portal: its device publishes a snapshot of its committed tree in the
     * share (a reference), and the visuals opened from the same object show it. */
    struct dcomp_share *share;
    /* A window target: the portal snapshots its active scene shows (references), kept until a later scene replaces it. */
    struct dcomp_portal_snapshot **shown;
    unsigned int shown_count;
    /* A window target: the input sink its scene shows, published as WINE_DCOMP_INPUT_SINK_PROP on the window, or NULL */
    HANDLE shown_sink;
    /* Lazily created auxiliary producer for scenes whose content is only
     * IDCompositionSurface layers (which have no IWineDCompSwapChain binding
     * of their own). Created from the first surface layer's rendering device. */
    IDXGISwapChain1 *aux_swapchain;
    IWineDCompSwapChain *aux_binding;
    ID3D11Device *aux_device;
};

struct dcomp_device
{
    IDCompositionDevice IDCompositionDevice_iface;
    IDCompositionDevice2 IDCompositionDevice2_iface;
    IDCompositionDevice3 IDCompositionDevice3_iface;
    IDCompositionDesktopDevice IDCompositionDesktopDevice_iface;
    const void *const *commit_iface;   /* the interface {6b556968-...}: dcomp_commit_vtbl */
    HANDLE commit_event;
    LONG batch;   /* the id of the newest batch submitted (methods 45 and 46); a Commit completes before it returns */
    int version;
    LONG refcount;
    struct list targets;
    struct list portal_targets;   /* targets opened from shared handles (no window): activated at Commit, shown elsewhere */
    LONG serial;                  /* names the device for the shares whose visual it owns (a pointer could be reused) */
    BOOL portal_swapchain_logged; /* the FIXME for a swap chain in a portal was printed (under the device's lock) */
    CRITICAL_SECTION cs;
    IUnknown *rendering_device;
    GUID rendering_device_iid;
    IDCompositionSurface *drawing_surface;
};

struct dcomp_surface_factory
{
    IDCompositionSurfaceFactory IDCompositionSurfaceFactory_iface;
    IDCompositionDevice *device;
    IUnknown *rendering_device;
    GUID rendering_device_iid;
    LONG refcount;
};

typedef struct IDCompositionSurfaceUnknown IDCompositionSurfaceUnknown;
typedef struct IDCompositionSurfaceUnknownVtbl IDCompositionSurfaceUnknownVtbl;

/* Based on Wine-Staging patch 0063 by Zhiyi Zhang. */

struct IDCompositionSurfaceUnknown
{
    const IDCompositionSurfaceUnknownVtbl *lpVtbl;
};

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

struct dcomp_surface
{
    IDCompositionSurface IDCompositionSurface_iface;
    IDCompositionVirtualSurface IDCompositionVirtualSurface_iface;
    IWineDCompSurface IWineDCompSurface_iface;
    IDCompositionDevice *device;
    IUnknown *rendering_device;
    GUID rendering_device_iid;
    ID3D11Texture2D *physical_surface;
    /* what a partial BeginDraw handed out (dcomp_surface_create_update_texture()); EndDraw copies its draw_rect into
     * physical_surface */
    ID3D11Texture2D *update_texture;
    UINT width;
    UINT height;
    DXGI_FORMAT pixel_format;
    DXGI_ALPHA_MODE alpha_mode;
    RECT draw_rect;
    BOOL drawn;
    BOOL virtual_surface;
    BOOL suspended;
    /* TRUE once a BeginDraw/EndDraw pair has completed; the composed content
     * is the last ended draw. A never-drawn surface (or one with a draw in
     * progress) composes as fully transparent. */
    BOOL content_valid;
    /* changes whenever the pixels a Commit would show may have changed (BeginDraw, EndDraw, Scroll, Resize, Trim):
     * dxgi copies a surface again only when it differs from the copy it made last */
    LONG generation;
    LONG refcount;
};

static void dcomp_surface_changed(struct dcomp_surface *surface)
{
    InterlockedIncrement(&surface->generation);
}

static inline struct dcomp_device *impl_from_IDCompositionDevice(IDCompositionDevice *iface)
{
    return CONTAINING_RECORD(iface, struct dcomp_device, IDCompositionDevice_iface);
}

static inline struct dcomp_device *impl_from_IDCompositionDevice2(IDCompositionDevice2 *iface)
{
    return CONTAINING_RECORD(iface, struct dcomp_device, IDCompositionDevice2_iface);
}

static inline struct dcomp_device *impl_from_IDCompositionDevice3(IDCompositionDevice3 *iface)
{
    return CONTAINING_RECORD(iface, struct dcomp_device, IDCompositionDevice3_iface);
}

static inline struct dcomp_device *impl_from_IDCompositionDesktopDevice(IDCompositionDesktopDevice *iface)
{
    return CONTAINING_RECORD(iface, struct dcomp_device, IDCompositionDesktopDevice_iface);
}

static inline struct dcomp_target *impl_from_IDCompositionTarget(IDCompositionTarget *iface)
{
    return CONTAINING_RECORD(iface, struct dcomp_target, IDCompositionTarget_iface);
}

static inline struct dcomp_visual *impl_from_IDCompositionVisual(IDCompositionVisual *iface)
{
    return CONTAINING_RECORD(iface, struct dcomp_visual, IDCompositionVisual2_iface);
}

static inline struct dcomp_visual *impl_from_IDCompositionVisual2(IDCompositionVisual2 *iface)
{
    return CONTAINING_RECORD(iface, struct dcomp_visual, IDCompositionVisual2_iface);
}

static inline struct dcomp_effect_group *impl_from_IDCompositionEffectGroup(IDCompositionEffectGroup *iface)
{
    return CONTAINING_RECORD(iface, struct dcomp_effect_group, IDCompositionEffectGroup_iface);
}

static inline struct dcomp_rectangle_clip *impl_from_IDCompositionRectangleClip(IDCompositionRectangleClip *iface)
{
    return CONTAINING_RECORD(iface, struct dcomp_rectangle_clip, IDCompositionRectangleClip_iface);
}

static inline struct dcomp_surface_factory *impl_from_IDCompositionSurfaceFactory(IDCompositionSurfaceFactory *iface)
{
    return CONTAINING_RECORD(iface, struct dcomp_surface_factory, IDCompositionSurfaceFactory_iface);
}

static inline struct dcomp_surface *impl_from_IDCompositionSurface(IDCompositionSurface *iface)
{
    return CONTAINING_RECORD(iface, struct dcomp_surface, IDCompositionSurface_iface);
}

static inline struct dcomp_surface *impl_from_IDCompositionSurfaceUnknown(IDCompositionSurfaceUnknown *iface)
{
    return CONTAINING_RECORD((IDCompositionSurface *)iface, struct dcomp_surface, IDCompositionSurface_iface);
}

static inline struct dcomp_surface *impl_from_IDCompositionVirtualSurface(IDCompositionVirtualSurface *iface)
{
    return CONTAINING_RECORD(iface, struct dcomp_surface, IDCompositionVirtualSurface_iface);
}

static HRESULT dcomp_target_ensure_aux_producer(struct dcomp_target *target,
        IUnknown *rendering_device, const GUID *rendering_device_iid);
static void dcomp_target_release_aux_producer(struct dcomp_target *target);

static const struct IDCompositionVirtualSurfaceVtbl dcomp_virtual_surface_vtbl;
static void dcomp_surface_drop_update_texture(struct dcomp_surface *surface);

/* =====================================================================
 * Surface helpers
 * ===================================================================== */

static HRESULT dcomp_hold_rendering_device(IUnknown *rendering_device, IUnknown **held_device, GUID *held_iid)
{
    IDXGIDevice *dxgi_device;
    ID3D11Device *d3d11_device;
    ID2D1Device *d2d_device;

    if (SUCCEEDED(IUnknown_QueryInterface(rendering_device, &IID_IDXGIDevice, (void **)&dxgi_device)))
    {
        *held_device = (IUnknown *)dxgi_device;
        *held_iid = IID_IDXGIDevice;
        return S_OK;
    }
    if (SUCCEEDED(IUnknown_QueryInterface(rendering_device, &IID_ID3D11Device, (void **)&d3d11_device)))
    {
        *held_device = (IUnknown *)d3d11_device;
        *held_iid = IID_ID3D11Device;
        return S_OK;
    }
    if (SUCCEEDED(IUnknown_QueryInterface(rendering_device, &IID_ID2D1Device, (void **)&d2d_device)))
    {
        *held_device = (IUnknown *)d2d_device;
        *held_iid = IID_ID2D1Device;
        return S_OK;
    }

    return E_NOINTERFACE;
}

static HRESULT dcomp_get_d3d11_device(IUnknown *rendering_device, const GUID *rendering_device_iid,
        ID3D11Device **d3d11_device)
{
    HRESULT hr;

    if (IsEqualGUID(rendering_device_iid, &IID_ID2D1Device))
    {
        ID2D1Device2 *d2d_device;
        IDXGIDevice *dxgi_device;

        if (FAILED(hr = IUnknown_QueryInterface(rendering_device, &IID_ID2D1Device2, (void **)&d2d_device)))
            return hr;
        hr = ID2D1Device2_GetDxgiDevice(d2d_device, &dxgi_device);
        ID2D1Device2_Release(d2d_device);
        if (FAILED(hr))
            return hr;
        hr = IUnknown_QueryInterface((IUnknown *)dxgi_device, &IID_ID3D11Device, (void **)d3d11_device);
        IDXGIDevice_Release(dxgi_device);
        return hr;
    }

    return IUnknown_QueryInterface(rendering_device, &IID_ID3D11Device, (void **)d3d11_device);
}

/* =====================================================================
 * Auxiliary producer (surface-only scenes)
 * ===================================================================== */

static HRESULT dcomp_target_ensure_aux_producer(struct dcomp_target *target,
        IUnknown *rendering_device, const GUID *rendering_device_iid)
{
    ID3D11Device *d3d11_device;
    IDXGIDevice *dxgi_device = NULL;
    IDXGIAdapter *adapter = NULL;
    IDXGIFactory2 *factory = NULL;
    DXGI_SWAP_CHAIN_DESC1 desc;
    HRESULT hr;

    if (target->aux_binding)
        return S_OK;

    if (FAILED(hr = dcomp_get_d3d11_device(rendering_device, rendering_device_iid, &d3d11_device)))
        return hr;

    hr = IUnknown_QueryInterface((IUnknown *)d3d11_device, &IID_IDXGIDevice, (void **)&dxgi_device);
    if (SUCCEEDED(hr))
        hr = IDXGIDevice_GetAdapter(dxgi_device, &adapter);
    if (SUCCEEDED(hr))
        hr = IDXGIAdapter_GetParent(adapter, &IID_IDXGIFactory2, (void **)&factory);

    if (SUCCEEDED(hr))
    {
        memset(&desc, 0, sizeof(desc));
        desc.Width = 1;
        desc.Height = 1;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 2;
        desc.Scaling = DXGI_SCALING_STRETCH;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        desc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
        hr = IDXGIFactory2_CreateSwapChainForComposition(factory, (IUnknown *)d3d11_device,
                &desc, NULL, &target->aux_swapchain);
    }
    if (SUCCEEDED(hr))
        hr = IUnknown_QueryInterface((IUnknown *)target->aux_swapchain, &IID_IWineDCompSwapChain,
                (void **)&target->aux_binding);
    if (SUCCEEDED(hr))
        target->aux_device = d3d11_device;
    else
    {
        if (target->aux_swapchain)
        {
            IDXGISwapChain1_Release(target->aux_swapchain);
            target->aux_swapchain = NULL;
        }
        target->aux_binding = NULL;
        ID3D11Device_Release(d3d11_device);
    }
    if (factory)
        IDXGIFactory2_Release(factory);
    if (adapter)
        IDXGIAdapter_Release(adapter);
    if (dxgi_device)
        IDXGIDevice_Release(dxgi_device);
    return hr;
}

static void dcomp_target_release_aux_producer(struct dcomp_target *target)
{
    if (target->aux_binding)
    {
        IWineDCompSwapChain_set_target_scene(target->aux_binding, NULL, NULL);
        IWineDCompSwapChain_Release(target->aux_binding);
        target->aux_binding = NULL;
    }
    if (target->aux_swapchain)
    {
        IDXGISwapChain1_Release(target->aux_swapchain);
        target->aux_swapchain = NULL;
    }
    if (target->aux_device)
    {
        ID3D11Device_Release(target->aux_device);
        target->aux_device = NULL;
    }
}

/* =====================================================================
 * IDCompositionSurface
 * ===================================================================== */

static HRESULT STDMETHODCALLTYPE dcomp_surface_QueryInterface(IDCompositionSurface *iface,
        REFIID iid, void **out)
{
    struct dcomp_surface *surface = impl_from_IDCompositionSurface(iface);

    TRACE("iface %p, iid %s, out %p.\n", iface, debugstr_guid(iid), out);

    if (!out)
        return E_POINTER;

    if (IsEqualGUID(iid, &IID_IUnknown) ||
        IsEqualGUID(iid, &IID_IDCompositionSurface))
    {
        *out = &surface->IDCompositionSurface_iface;
        IDCompositionSurface_AddRef(iface);
        return S_OK;
    }
    else if (IsEqualGUID(iid, &IID_IDCompositionSurfaceUnknown))
    {
        *out = iface;
        IDCompositionSurface_AddRef(iface);
        return S_OK;
    }
    else if (IsEqualGUID(iid, &IID_IWineDCompSurface))
    {
        *out = &surface->IWineDCompSurface_iface;
        IDCompositionSurface_AddRef(iface);
        return S_OK;
    }
    else if (IsEqualGUID(iid, &IID_IDCompositionVirtualSurface) && surface->virtual_surface)
    {
        *out = &surface->IDCompositionVirtualSurface_iface;
        IDCompositionSurface_AddRef(iface);
        return S_OK;
    }

    WARN("Unsupported interface %s.\n", debugstr_guid(iid));
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE dcomp_surface_AddRef(IDCompositionSurface *iface)
{
    struct dcomp_surface *surface = impl_from_IDCompositionSurface(iface);
    ULONG refcount = InterlockedIncrement(&surface->refcount);

    TRACE("iface %p, refcount %lu.\n", iface, refcount);
    return refcount;
}

/* On Windows Direct2D drawing on what BeginDraw hands out stays inside the update rectangle, even a Clear of the whole target
 * (tests/uwp/alpc/dcomp-clear-probe.cpp of WineExplorer): the surface's content elsewhere is kept. Here the caller draws on the
 * surface's own texture, so the rectangle goes on it as private data, which d2d1 adds to its scissor rectangle, for as long
 * as the draw is open. NULL takes it off. */
static void dcomp_surface_set_update_rect(struct dcomp_surface *surface, const RECT *rect)
{
    /* a partial draw goes to the update texture (dcomp_surface_create_update_texture()), which is confined the same way */
    ID3D11Texture2D *texture = surface->update_texture ? surface->update_texture : surface->physical_surface;

    if (rect)
        ID3D11Texture2D_SetPrivateData(texture, &wine_d3d11_update_rect, sizeof(*rect), rect);
    else
        ID3D11Texture2D_SetPrivateData(texture, &wine_d3d11_update_rect, 0, NULL);
}

static ULONG STDMETHODCALLTYPE dcomp_surface_Release(IDCompositionSurface *iface)
{
    struct dcomp_surface *surface = impl_from_IDCompositionSurface(iface);
    ULONG refcount = InterlockedDecrement(&surface->refcount);

    TRACE("iface %p, refcount %lu.\n", iface, refcount);

    if (!refcount)
    {
        struct dcomp_device *device = impl_from_IDCompositionDevice(surface->device);

        /* without the device's lock: the last reference of a surface may go where another device's lock is held (a portal
         * snapshot), and the device's own users set this pointer only to surfaces with references */
        InterlockedCompareExchangePointer((void **)&device->drawing_surface, NULL, &surface->IDCompositionSurface_iface);

        dcomp_surface_drop_update_texture(surface);
        if (surface->physical_surface)
        {
            /* a caller may still hold what BeginDraw handed out; it is not confined after the surface is gone
             * (SetPrivateData takes the texture's own lock, none of the device's) */
            dcomp_surface_set_update_rect(surface, NULL);
            ID3D11Texture2D_Release(surface->physical_surface);
        }
        IUnknown_Release(surface->rendering_device);
        IDCompositionDevice_Release(surface->device);
        free(surface);
    }

    return refcount;
}

/* On Windows a partial BeginDraw hands out an atlas texture with an offset, and EndDraw takes only the update rectangle from
 * it: whatever the caller draws elsewhere, with Direct3D or Direct2D, never reaches the surface (BNPAD-9: the compositor of the
 * Windows App SDK redraws one item of a menu, and the other items stayed only while every draw went through Direct2D's
 * scissor rectangle). Here the texture handed out is a new one of the surface's size (on Windows the atlas is at least that
 * large, tests), with the rectangle at its own place; the rectangle starts with the surface's pixels, as drawing in place
 * did before, and the rest is zero, as Windows reads it.
 * A BeginDraw nested in it hands out the same texture, and EndDraw takes both rectangles: measured on Windows 11
 * (WineExplorer's tests/uwp/alpc/dcomp-nested-probe.cpp), what is drawn in either rectangle reaches the surface, and
 * pixels not drawn, in the nested rectangle or in the corners of the two rectangles' bounding box, keep the surface's
 * content. Here EndDraw takes the bounding box, and the part of it a nested BeginDraw adds is seeded from the surface.
 * One difference remains: what a caller draws in the box's corners after a nested BeginDraw (a Direct3D clear of the
 * whole texture) reaches the surface here, while Windows confines it to the two rectangles (the probe confines such a
 * clear to the one rectangle of a draw that is not nested). */
static void dcomp_copy_rect(ID3D11Texture2D *destination, ID3D11Texture2D *source, const RECT *rect)
{
    ID3D11DeviceContext *context;
    ID3D11Device *d3d11_device;
    D3D11_BOX box;

    box.left = rect->left;
    box.top = rect->top;
    box.front = 0;
    box.right = rect->right;
    box.bottom = rect->bottom;
    box.back = 1;
    ID3D11Texture2D_GetDevice(destination, &d3d11_device);
    ID3D11Device_GetImmediateContext(d3d11_device, &context);
    ID3D11DeviceContext_CopySubresourceRegion(context, (ID3D11Resource *)destination, 0,
            rect->left, rect->top, 0, (ID3D11Resource *)source, 0, &box);
    ID3D11DeviceContext_Release(context);
    ID3D11Device_Release(d3d11_device);
}

static HRESULT dcomp_surface_create_update_texture(struct dcomp_surface *surface, const RECT *rect,
        ID3D11Texture2D **texture)
{
    struct dcomp_device *device = impl_from_IDCompositionDevice(surface->device);
    D3D11_TEXTURE2D_DESC desc;
    ID3D11Device *d3d11_device;
    HRESULT hr;

    /* a resize replaces physical_surface under the device's lock */
    EnterCriticalSection(&device->cs);
    ID3D11Texture2D_GetDesc(surface->physical_surface, &desc);
    ID3D11Texture2D_GetDevice(surface->physical_surface, &d3d11_device);
    LeaveCriticalSection(&device->cs);
    hr = ID3D11Device_CreateTexture2D(d3d11_device, &desc, NULL, texture);
    ID3D11Device_Release(d3d11_device);
    if (FAILED(hr))
        return hr;

    EnterCriticalSection(&device->cs);
    if (desc.Width != surface->width || desc.Height != surface->height
            || rect->right > (LONG)desc.Width || rect->bottom > (LONG)desc.Height)
    {
        /* resized since the rectangle was checked (before GetDesc too: then desc has the new size) */
        LeaveCriticalSection(&device->cs);
        ID3D11Texture2D_Release(*texture);
        *texture = NULL;
        return DCOMPOSITION_ERROR_SURFACE_BEING_RENDERED;
    }
    dcomp_copy_rect(*texture, surface->physical_surface, rect);
    LeaveCriticalSection(&device->cs);
    return S_OK;
}

/* Called with the device's lock held, or from the last Release. The update rectangle comes off the texture first: a caller
 * may still hold it. */
static void dcomp_surface_drop_update_texture(struct dcomp_surface *surface)
{
    if (!surface->update_texture)
        return;
    ID3D11Texture2D_SetPrivateData(surface->update_texture, &wine_d3d11_update_rect, 0, NULL);
    ID3D11Texture2D_Release(surface->update_texture);
    surface->update_texture = NULL;
}

/* Called with the device's lock held: a nested BeginDraw of rect grows draw_rect to the bounding box, and the part it adds
 * (up to four strips around the old rectangle, which keeps what was drawn) is seeded from the surface. */
static void dcomp_surface_grow_update(struct dcomp_surface *surface, const RECT *rect)
{
    RECT old = surface->draw_rect, grown, strip;

    UnionRect(&grown, &old, rect);
    if (EqualRect(&grown, &old))
        return;
    /* above and below the old rectangle, the whole width of the box */
    SetRect(&strip, grown.left, grown.top, grown.right, old.top);
    if (!IsRectEmpty(&strip))
        dcomp_copy_rect(surface->update_texture, surface->physical_surface, &strip);
    SetRect(&strip, grown.left, old.bottom, grown.right, grown.bottom);
    if (!IsRectEmpty(&strip))
        dcomp_copy_rect(surface->update_texture, surface->physical_surface, &strip);
    /* left and right of it, its height */
    SetRect(&strip, grown.left, old.top, old.left, old.bottom);
    if (!IsRectEmpty(&strip))
        dcomp_copy_rect(surface->update_texture, surface->physical_surface, &strip);
    SetRect(&strip, old.right, old.top, grown.right, old.bottom);
    if (!IsRectEmpty(&strip))
        dcomp_copy_rect(surface->update_texture, surface->physical_surface, &strip);
    surface->draw_rect = grown;
    dcomp_surface_set_update_rect(surface, &grown);
}

static HRESULT STDMETHODCALLTYPE dcomp_surface_BeginDraw(IDCompositionSurface *iface,
        const RECT *rect, REFIID iid, void **object, POINT *offset)
{
    struct dcomp_surface *surface = impl_from_IDCompositionSurface(iface);
    struct dcomp_device *device = impl_from_IDCompositionDevice(surface->device);
    ID3D11Texture2D *update_texture = NULL;
    RECT whole_rect;
    BOOL nested;
    HRESULT hr;

    TRACE("iface %p, rect %s, iid %s, object %p, offset %p.\n", iface, wine_dbgstr_rect(rect),
            debugstr_guid(iid), object, offset);

    if (!object || !offset)
        return E_INVALIDARG;

    /* Another surface of the device being drawn to is reported before the rectangle is validated. */
    EnterCriticalSection(&device->cs);
    hr = device->drawing_surface && device->drawing_surface != &surface->IDCompositionSurface_iface
            ? DCOMPOSITION_ERROR_SURFACE_BEING_RENDERED : S_OK;
    nested = device->drawing_surface == &surface->IDCompositionSurface_iface;
    LeaveCriticalSection(&device->cs);
    if (FAILED(hr))
        return hr;

    if (!rect)
    {
        SetRect(&whole_rect, 0, 0, surface->width, surface->height);
        rect = &whole_rect;
    }

    /* The first BeginDraw of a non-virtual surface must cover the whole surface */
    if (!surface->virtual_surface && !surface->drawn && !(rect->left == 0 && rect->top == 0
            && rect->right == surface->width && rect->bottom == surface->height))
        return E_INVALIDARG;

    if (rect->left < 0 || rect->top < 0 || rect->right > surface->width
            || rect->bottom > surface->height)
        return E_INVALIDARG;

    if (IsEqualGUID(iid, &IID_ID2D1DeviceContext))
    {
        ID2D1Device *d2d_device;

        if (!IsEqualGUID(&surface->rendering_device_iid, &IID_ID2D1Device))
            return E_NOINTERFACE;

        if (FAILED(hr = IUnknown_QueryInterface(surface->rendering_device, &IID_ID2D1Device,
                (void **)&d2d_device)))
            return hr;
        hr = ID2D1Device_CreateDeviceContext(d2d_device, D2D1_DEVICE_CONTEXT_OPTIONS_NONE,
                (ID2D1DeviceContext **)object);
        ID2D1Device_Release(d2d_device);
        if (FAILED(hr))
            return hr;
    }
    else if (nested && surface->update_texture)
    {
        /* a BeginDraw during a draw of the same surface hands out the same object (tests), here the update texture */
        EnterCriticalSection(&device->cs);
        if (!surface->update_texture || rect->right > surface->width || rect->bottom > surface->height)
        {
            /* resized since the rectangle was checked */
            LeaveCriticalSection(&device->cs);
            return DCOMPOSITION_ERROR_SURFACE_BEING_RENDERED;
        }
        if (FAILED(hr = IUnknown_QueryInterface((IUnknown *)surface->update_texture, iid, object)))
        {
            LeaveCriticalSection(&device->cs);
            return hr;
        }
        dcomp_surface_grow_update(surface, rect);
        LeaveCriticalSection(&device->cs);
        offset->x = rect->left;
        offset->y = rect->top;
        return S_OK;
    }
    else
    {
        ID3D11Texture2D *texture = surface->physical_surface;

        if (!nested && (rect->left || rect->top || rect->right != surface->width || rect->bottom != surface->height)
                && !IsRectEmpty(rect))
        {
            if (FAILED(hr = dcomp_surface_create_update_texture(surface, rect, &update_texture)))
                return hr;
            texture = update_texture;
        }
        if (FAILED(hr = IUnknown_QueryInterface((IUnknown *)texture, iid, object)))
        {
            if (update_texture)
                ID3D11Texture2D_Release(update_texture);
            return hr;
        }
    }

    EnterCriticalSection(&device->cs);
    if (device->drawing_surface && device->drawing_surface != &surface->IDCompositionSurface_iface)
    {
        LeaveCriticalSection(&device->cs);
        IUnknown_Release((IUnknown *)*object);
        if (update_texture)
            ID3D11Texture2D_Release(update_texture);
        return DCOMPOSITION_ERROR_SURFACE_BEING_RENDERED;
    }
    device->drawing_surface = &surface->IDCompositionSurface_iface;
    surface->drawn = TRUE;
    surface->suspended = FALSE;
    surface->draw_rect = *rect;
    /* a draw that was suspended and not ended is dropped */
    dcomp_surface_drop_update_texture(surface);
    surface->update_texture = update_texture;
    /* with an update texture the surface keeps showing its content until EndDraw */
    if (!update_texture)
        surface->content_valid = FALSE;
    dcomp_surface_changed(surface);
    dcomp_surface_set_update_rect(surface, rect);
    LeaveCriticalSection(&device->cs);

    offset->x = rect->left;
    offset->y = rect->top;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE dcomp_surface_EndDraw(IDCompositionSurface *iface)
{
    struct dcomp_surface *surface = impl_from_IDCompositionSurface(iface);
    struct dcomp_device *device = impl_from_IDCompositionDevice(surface->device);

    TRACE("iface %p.\n", iface);

    EnterCriticalSection(&device->cs);
    if (!(device->drawing_surface && device->drawing_surface == &surface->IDCompositionSurface_iface))
    {
        LeaveCriticalSection(&device->cs);
        return DCOMPOSITION_ERROR_SURFACE_NOT_BEING_RENDERED;
    }
    device->drawing_surface = NULL;
    if (surface->update_texture)
    {
        /* a committing thread reads physical_surface under the device's lock, held here */
        dcomp_copy_rect(surface->physical_surface, surface->update_texture, &surface->draw_rect);
        dcomp_surface_drop_update_texture(surface);
    }
    surface->content_valid = TRUE;
    surface->suspended = FALSE;
    dcomp_surface_changed(surface);
    dcomp_surface_set_update_rect(surface, NULL);
    SetRectEmpty(&surface->draw_rect);
    LeaveCriticalSection(&device->cs);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE dcomp_surface_SuspendDraw(IDCompositionSurface *iface)
{
    struct dcomp_surface *surface = impl_from_IDCompositionSurface(iface);
    struct dcomp_device *device = impl_from_IDCompositionDevice(surface->device);

    TRACE("iface %p.\n", iface);

    EnterCriticalSection(&device->cs);
    if (device->drawing_surface != iface)
    {
        LeaveCriticalSection(&device->cs);
        return DCOMPOSITION_ERROR_SURFACE_NOT_BEING_RENDERED;
    }
    device->drawing_surface = NULL;
    surface->suspended = TRUE;
    dcomp_surface_set_update_rect(surface, NULL);
    LeaveCriticalSection(&device->cs);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE dcomp_surface_ResumeDraw(IDCompositionSurface *iface)
{
    struct dcomp_surface *surface = impl_from_IDCompositionSurface(iface);
    struct dcomp_device *device = impl_from_IDCompositionDevice(surface->device);

    TRACE("iface %p.\n", iface);

    EnterCriticalSection(&device->cs);
    if (!surface->suspended)
    {
        LeaveCriticalSection(&device->cs);
        return DCOMPOSITION_ERROR_SURFACE_NOT_BEING_RENDERED;
    }
    if (device->drawing_surface)
    {
        LeaveCriticalSection(&device->cs);
        return DCOMPOSITION_ERROR_SURFACE_BEING_RENDERED;
    }
    device->drawing_surface = iface;
    surface->suspended = FALSE;
    dcomp_surface_set_update_rect(surface, &surface->draw_rect);
    LeaveCriticalSection(&device->cs);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE dcomp_surface_Scroll(IDCompositionSurface *iface, const RECT *scroll,
        const RECT *clip, int offset_x, int offset_y)
{
    struct dcomp_surface *surface = impl_from_IDCompositionSurface(iface);
    struct dcomp_device *device = impl_from_IDCompositionDevice(surface->device);
    ID3D11DeviceContext *context;
    ID3D11Device *d3d11_device;
    ID3D11Resource *source_resource = NULL, *destination_resource = NULL, *temporary_resource = NULL;
    ID3D11Texture2D *temporary;
    D3D11_TEXTURE2D_DESC desc;
    D3D11_BOX source_box;
    RECT whole, source, destination;
    HRESULT hr;

    TRACE("iface %p, scroll %s, clip %s, offset_x %d, offset_y %d.\n", iface,
            wine_dbgstr_rect(scroll), wine_dbgstr_rect(clip), offset_x, offset_y);

    EnterCriticalSection(&device->cs);
    if (device->drawing_surface == iface)
    {
        LeaveCriticalSection(&device->cs);
        return DCOMPOSITION_ERROR_SURFACE_BEING_RENDERED;
    }
    LeaveCriticalSection(&device->cs);

    SetRect(&whole, 0, 0, surface->width, surface->height);
    if (!scroll)
        scroll = &whole;
    if (!clip)
        clip = &whole;
    if (scroll->left < 0 || scroll->top < 0 || scroll->right > (LONG)surface->width
            || scroll->bottom > (LONG)surface->height || scroll->left >= scroll->right
            || scroll->top >= scroll->bottom || clip->left < 0 || clip->top < 0
            || clip->right > (LONG)surface->width || clip->bottom > (LONG)surface->height
            || clip->left >= clip->right || clip->top >= clip->bottom)
        return E_INVALIDARG;

    destination = *scroll;
    OffsetRect(&destination, offset_x, offset_y);
    if (!IntersectRect(&destination, &destination, clip)
            || !IntersectRect(&destination, &destination, &whole))
        return S_OK;
    source = destination;
    OffsetRect(&source, -offset_x, -offset_y);
    if (!IntersectRect(&source, &source, scroll))
        return S_OK;

    if (FAILED(hr = dcomp_get_d3d11_device(surface->rendering_device,
            &surface->rendering_device_iid, &d3d11_device)))
        return hr;
    ID3D11Texture2D_GetDesc(surface->physical_surface, &desc);
    hr = ID3D11Device_CreateTexture2D(d3d11_device, &desc, NULL, &temporary);
    if (SUCCEEDED(hr))
    {
        hr = ID3D11Texture2D_QueryInterface(surface->physical_surface, &IID_ID3D11Resource,
                (void **)&source_resource);
        if (SUCCEEDED(hr))
            hr = ID3D11Texture2D_QueryInterface(surface->physical_surface, &IID_ID3D11Resource,
                    (void **)&destination_resource);
        if (SUCCEEDED(hr))
            hr = ID3D11Texture2D_QueryInterface(temporary, &IID_ID3D11Resource,
                    (void **)&temporary_resource);
        if (FAILED(hr))
        {
            if (destination_resource) ID3D11Resource_Release(destination_resource);
            if (source_resource) ID3D11Resource_Release(source_resource);
            ID3D11Texture2D_Release(temporary);
            ID3D11Device_Release(d3d11_device);
            return hr;
        }
        ID3D11Device_GetImmediateContext(d3d11_device, &context);
        ID3D11DeviceContext_CopyResource(context, temporary_resource, source_resource);
        source_box.left = source.left;
        source_box.top = source.top;
        source_box.front = 0;
        source_box.right = source.right;
        source_box.bottom = source.bottom;
        source_box.back = 1;
        ID3D11DeviceContext_CopySubresourceRegion(context, destination_resource, 0,
                destination.left, destination.top, 0, temporary_resource, 0, &source_box);
        ID3D11DeviceContext_Release(context);
        ID3D11Resource_Release(temporary_resource);
        ID3D11Resource_Release(destination_resource);
        ID3D11Resource_Release(source_resource);
        ID3D11Texture2D_Release(temporary);
        surface->content_valid = TRUE;
        dcomp_surface_changed(surface);
    }
    ID3D11Device_Release(d3d11_device);
    return hr;
}

/* =====================================================================
 * IWineDCompSurface
 * ===================================================================== */

static inline struct dcomp_surface *impl_from_IWineDCompSurface(IWineDCompSurface *iface)
{
    return CONTAINING_RECORD(iface, struct dcomp_surface, IWineDCompSurface_iface);
}

static HRESULT STDMETHODCALLTYPE dcomp_wine_surface_QueryInterface(IWineDCompSurface *iface,
        REFIID riid, void **out)
{
    struct dcomp_surface *surface = impl_from_IWineDCompSurface(iface);
    return IDCompositionSurface_QueryInterface(&surface->IDCompositionSurface_iface, riid, out);
}

static ULONG STDMETHODCALLTYPE dcomp_wine_surface_AddRef(IWineDCompSurface *iface)
{
    struct dcomp_surface *surface = impl_from_IWineDCompSurface(iface);
    return IDCompositionSurface_AddRef(&surface->IDCompositionSurface_iface);
}

static ULONG STDMETHODCALLTYPE dcomp_wine_surface_Release(IWineDCompSurface *iface)
{
    struct dcomp_surface *surface = impl_from_IWineDCompSurface(iface);
    return IDCompositionSurface_Release(&surface->IDCompositionSurface_iface);
}

static HRESULT STDMETHODCALLTYPE dcomp_wine_surface_get_physical_texture(IWineDCompSurface *iface,
        ID3D11Texture2D **texture)
{
    struct dcomp_surface *surface = impl_from_IWineDCompSurface(iface);
    *texture = surface->physical_surface;
    ID3D11Texture2D_AddRef(*texture);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE dcomp_wine_surface_get_content_valid(IWineDCompSurface *iface, BOOL *valid)
{
    struct dcomp_surface *surface = impl_from_IWineDCompSurface(iface);
    *valid = surface->content_valid;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE dcomp_wine_surface_get_generation(IWineDCompSurface *iface, LONG *generation)
{
    struct dcomp_surface *surface = impl_from_IWineDCompSurface(iface);
    *generation = ReadNoFence(&surface->generation);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE dcomp_surface_unknown_QueryInterface(IDCompositionSurfaceUnknown *iface,
        REFIID iid, void **out)
{
    struct dcomp_surface *surface = impl_from_IDCompositionSurfaceUnknown(iface);
    return dcomp_surface_QueryInterface(&surface->IDCompositionSurface_iface, iid, out);
}

static ULONG STDMETHODCALLTYPE dcomp_surface_unknown_AddRef(IDCompositionSurfaceUnknown *iface)
{
    struct dcomp_surface *surface = impl_from_IDCompositionSurfaceUnknown(iface);
    return dcomp_surface_AddRef(&surface->IDCompositionSurface_iface);
}

static ULONG STDMETHODCALLTYPE dcomp_surface_unknown_Release(IDCompositionSurfaceUnknown *iface)
{
    struct dcomp_surface *surface = impl_from_IDCompositionSurfaceUnknown(iface);
    return dcomp_surface_Release(&surface->IDCompositionSurface_iface);
}

static HRESULT STDMETHODCALLTYPE dcomp_surface_unknown_BeginDraw(IDCompositionSurfaceUnknown *iface,
        const RECT *rect, REFIID iid, void **object, POINT *offset)
{
    struct dcomp_surface *surface = impl_from_IDCompositionSurfaceUnknown(iface);
    return dcomp_surface_BeginDraw(&surface->IDCompositionSurface_iface, rect, iid, object, offset);
}

static HRESULT STDMETHODCALLTYPE dcomp_surface_unknown_EndDraw(IDCompositionSurfaceUnknown *iface)
{
    struct dcomp_surface *surface = impl_from_IDCompositionSurfaceUnknown(iface);
    return dcomp_surface_EndDraw(&surface->IDCompositionSurface_iface);
}

static HRESULT STDMETHODCALLTYPE dcomp_surface_unknown_SuspendDraw(IDCompositionSurfaceUnknown *iface)
{
    struct dcomp_surface *surface = impl_from_IDCompositionSurfaceUnknown(iface);
    return dcomp_surface_SuspendDraw(&surface->IDCompositionSurface_iface);
}

static HRESULT STDMETHODCALLTYPE dcomp_surface_unknown_ResumeDraw(IDCompositionSurfaceUnknown *iface)
{
    struct dcomp_surface *surface = impl_from_IDCompositionSurfaceUnknown(iface);
    return dcomp_surface_ResumeDraw(&surface->IDCompositionSurface_iface);
}

static HRESULT STDMETHODCALLTYPE dcomp_surface_unknown_Scroll(IDCompositionSurfaceUnknown *iface,
        const RECT *scroll, const RECT *clip, int offset_x, int offset_y)
{
    struct dcomp_surface *surface = impl_from_IDCompositionSurfaceUnknown(iface);
    return dcomp_surface_Scroll(&surface->IDCompositionSurface_iface, scroll, clip, offset_x, offset_y);
}

static HRESULT STDMETHODCALLTYPE dcomp_surface_unknown_Stub(IDCompositionSurfaceUnknown *iface)
{
    FIXME("iface %p stub.\n", iface);
    return E_NOTIMPL;
}

static HRESULT dcomp_surface_resize(struct dcomp_surface *surface, UINT width, UINT height)
{
    struct dcomp_device *device = impl_from_IDCompositionDevice(surface->device);
    ID3D11Texture2D *texture;
    ID3D11Resource *source_resource = NULL, *destination_resource = NULL;
    ID3D11DeviceContext *context;
    ID3D11Device *d3d11_device;
    D3D11_TEXTURE2D_DESC desc;
    D3D11_BOX box;
    UINT copy_width, copy_height;
    HRESULT hr;

    if (!width || !height || width > 16384 || height > 16384)
        return E_INVALIDARG;

    /* the whole resize under the device lock: a committing thread reads physical_surface and the size */
    EnterCriticalSection(&device->cs);
    if (device->drawing_surface)
    {
        LeaveCriticalSection(&device->cs);
        return DCOMPOSITION_ERROR_SURFACE_BEING_RENDERED;
    }
    if (width == surface->width && height == surface->height)
    {
        LeaveCriticalSection(&device->cs);
        return S_OK;
    }

    if (FAILED(hr = dcomp_get_d3d11_device(surface->rendering_device,
            &surface->rendering_device_iid, &d3d11_device)))
    {
        LeaveCriticalSection(&device->cs);
        return hr;
    }
    ID3D11Texture2D_GetDesc(surface->physical_surface, &desc);
    desc.Width = width;
    desc.Height = height;
    hr = ID3D11Device_CreateTexture2D(d3d11_device, &desc, NULL, &texture);
    if (SUCCEEDED(hr))
    {
        hr = ID3D11Texture2D_QueryInterface(texture, &IID_ID3D11Resource,
                (void **)&destination_resource);
        if (SUCCEEDED(hr))
            hr = ID3D11Texture2D_QueryInterface(surface->physical_surface, &IID_ID3D11Resource,
                    (void **)&source_resource);
        if (SUCCEEDED(hr))
        {
            copy_width = min(surface->width, width);
            copy_height = min(surface->height, height);
            ID3D11Device_GetImmediateContext(d3d11_device, &context);
            box.left = 0;
            box.top = 0;
            box.front = 0;
            box.right = copy_width;
            box.bottom = copy_height;
            box.back = 1;
            ID3D11DeviceContext_CopySubresourceRegion(context, destination_resource, 0,
                    0, 0, 0, source_resource, 0, &box);
            ID3D11DeviceContext_Release(context);
        }
        if (source_resource) ID3D11Resource_Release(source_resource);
        if (destination_resource) ID3D11Resource_Release(destination_resource);
        if (SUCCEEDED(hr))
        {
            ID3D11Texture2D_Release(surface->physical_surface);
            surface->physical_surface = texture;
            surface->width = width;
            surface->height = height;
            surface->drawn = FALSE;
            surface->content_valid = FALSE;
            surface->suspended = FALSE;
            dcomp_surface_changed(surface);
            SetRectEmpty(&surface->draw_rect);
            /* a suspended partial draw is dropped with the old size */
            dcomp_surface_drop_update_texture(surface);
        }
        else
            ID3D11Texture2D_Release(texture);
    }
    LeaveCriticalSection(&device->cs);
    ID3D11Device_Release(d3d11_device);
    return hr;
}

static HRESULT STDMETHODCALLTYPE dcomp_surface_unknown_Unknown3(IDCompositionSurfaceUnknown *iface,
        UINT width, UINT height)
{
    struct dcomp_surface *surface = impl_from_IDCompositionSurfaceUnknown(iface);
    TRACE("iface %p, width %u, height %u.\n", iface, width, height);
    return dcomp_surface_resize(surface, width, height);
}

static const struct IWineDCompSurfaceVtbl dcomp_wine_surface_vtbl =
{
    /* IUnknown methods */
    dcomp_wine_surface_QueryInterface,
    dcomp_wine_surface_AddRef,
    dcomp_wine_surface_Release,
    /* IWineDCompSurface methods */
    dcomp_wine_surface_get_physical_texture,
    dcomp_wine_surface_get_content_valid,
    dcomp_wine_surface_get_generation,
};

static const struct IDCompositionSurfaceUnknownVtbl dcomp_surface_unknown_vtbl =
{
    dcomp_surface_unknown_QueryInterface,
    dcomp_surface_unknown_AddRef,
    dcomp_surface_unknown_Release,
    dcomp_surface_unknown_BeginDraw,
    dcomp_surface_unknown_EndDraw,
    dcomp_surface_unknown_SuspendDraw,
    dcomp_surface_unknown_ResumeDraw,
    dcomp_surface_unknown_Scroll,
    .Unknown =
    {
        [0 ... 98] = dcomp_surface_unknown_Stub,
        [2] = (HRESULT (STDMETHODCALLTYPE *)())dcomp_surface_unknown_Unknown3,
    },
};

static HRESULT STDMETHODCALLTYPE dcomp_virtual_surface_Resize(IDCompositionVirtualSurface *iface,
        UINT width, UINT height)
{
    struct dcomp_surface *surface = impl_from_IDCompositionVirtualSurface(iface);

    TRACE("iface %p, width %u, height %u.\n", iface, width, height);
    return dcomp_surface_resize(surface, width, height);
}

static HRESULT STDMETHODCALLTYPE dcomp_virtual_surface_Trim(IDCompositionVirtualSurface *iface,
        const RECT *rectangles, UINT count)
{
    struct dcomp_surface *surface = impl_from_IDCompositionVirtualSurface(iface);
    UINT i;

    TRACE("iface %p, rectangles %p, count %u.\n", iface, rectangles, count);

    if (count && !rectangles)
        return E_INVALIDARG;
    for (i = 0; i < count; ++i)
    {
        const RECT *rect = &rectangles[i];
        if (rect->left < 0 || rect->top < 0 || rect->right > (LONG)surface->width
                || rect->bottom > (LONG)surface->height || rect->left >= rect->right
                || rect->top >= rect->bottom)
            return E_INVALIDARG;
    }
    /* the pixels outside the rectangles may be dropped (they are kept here) */
    dcomp_surface_changed(surface);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE dcomp_virtual_surface_QueryInterface(IDCompositionVirtualSurface *iface,
        REFIID iid, void **out)
{
    struct dcomp_surface *surface = impl_from_IDCompositionVirtualSurface(iface);
    return dcomp_surface_QueryInterface(&surface->IDCompositionSurface_iface, iid, out);
}

static ULONG STDMETHODCALLTYPE dcomp_virtual_surface_AddRef(IDCompositionVirtualSurface *iface)
{
    struct dcomp_surface *surface = impl_from_IDCompositionVirtualSurface(iface);
    return dcomp_surface_AddRef(&surface->IDCompositionSurface_iface);
}

static ULONG STDMETHODCALLTYPE dcomp_virtual_surface_Release(IDCompositionVirtualSurface *iface)
{
    struct dcomp_surface *surface = impl_from_IDCompositionVirtualSurface(iface);
    return dcomp_surface_Release(&surface->IDCompositionSurface_iface);
}

static HRESULT STDMETHODCALLTYPE dcomp_virtual_surface_BeginDraw(IDCompositionVirtualSurface *iface,
        const RECT *rect, REFIID iid, void **object, POINT *offset)
{
    struct dcomp_surface *surface = impl_from_IDCompositionVirtualSurface(iface);
    return dcomp_surface_BeginDraw(&surface->IDCompositionSurface_iface, rect, iid, object, offset);
}

static HRESULT STDMETHODCALLTYPE dcomp_virtual_surface_EndDraw(IDCompositionVirtualSurface *iface)
{
    struct dcomp_surface *surface = impl_from_IDCompositionVirtualSurface(iface);
    return dcomp_surface_EndDraw(&surface->IDCompositionSurface_iface);
}

static HRESULT STDMETHODCALLTYPE dcomp_virtual_surface_SuspendDraw(IDCompositionVirtualSurface *iface)
{
    struct dcomp_surface *surface = impl_from_IDCompositionVirtualSurface(iface);
    return dcomp_surface_SuspendDraw(&surface->IDCompositionSurface_iface);
}

static HRESULT STDMETHODCALLTYPE dcomp_virtual_surface_ResumeDraw(IDCompositionVirtualSurface *iface)
{
    struct dcomp_surface *surface = impl_from_IDCompositionVirtualSurface(iface);
    return dcomp_surface_ResumeDraw(&surface->IDCompositionSurface_iface);
}

static HRESULT STDMETHODCALLTYPE dcomp_virtual_surface_Scroll(IDCompositionVirtualSurface *iface,
        const RECT *scroll, const RECT *clip, int offset_x, int offset_y)
{
    struct dcomp_surface *surface = impl_from_IDCompositionVirtualSurface(iface);
    return dcomp_surface_Scroll(&surface->IDCompositionSurface_iface, scroll, clip, offset_x, offset_y);
}

static const struct IDCompositionVirtualSurfaceVtbl dcomp_virtual_surface_vtbl =
{
    dcomp_virtual_surface_QueryInterface,
    dcomp_virtual_surface_AddRef,
    dcomp_virtual_surface_Release,
    dcomp_virtual_surface_BeginDraw,
    dcomp_virtual_surface_EndDraw,
    dcomp_virtual_surface_SuspendDraw,
    dcomp_virtual_surface_ResumeDraw,
    dcomp_virtual_surface_Scroll,
    dcomp_virtual_surface_Resize,
    dcomp_virtual_surface_Trim,
};

static HRESULT dcomp_surface_create(IDCompositionDevice *device, IUnknown *rendering_device,
        const GUID *rendering_device_iid, UINT width, UINT height, DXGI_FORMAT pixel_format,
        DXGI_ALPHA_MODE alpha_mode, IDCompositionSurface **surface)
{
    struct dcomp_surface *obj;
    ID3D11Device *d3d11_device;
    ID3D11Texture2D *texture;
    D3D11_TEXTURE2D_DESC desc;
    HRESULT hr;

    if (!surface)
        return E_INVALIDARG;

    if (!width || !height)
        return E_INVALIDARG;

    if (pixel_format != DXGI_FORMAT_B8G8R8A8_UNORM && pixel_format != DXGI_FORMAT_R8G8B8A8_UNORM
            && pixel_format != DXGI_FORMAT_R16G16B16A16_FLOAT)
        return E_INVALIDARG;

    if (alpha_mode == DXGI_ALPHA_MODE_UNSPECIFIED)
        alpha_mode = DXGI_ALPHA_MODE_IGNORE;

    if (alpha_mode != DXGI_ALPHA_MODE_PREMULTIPLIED && alpha_mode != DXGI_ALPHA_MODE_IGNORE)
        return E_INVALIDARG;

    if (!rendering_device)
        return E_INVALIDARG;

    if (FAILED(hr = dcomp_get_d3d11_device(rendering_device, rendering_device_iid, &d3d11_device)))
        return hr;

    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = pixel_format;
    desc.SampleDesc.Count = 1;
    desc.SampleDesc.Quality = 0;
    desc.Usage = D3D11_USAGE_DEFAULT;
    /* Native Windows exposes the surface texture as a render target only; the CPU composition copy uses
     * ID3D11DeviceContext_CopyResource, which does not require the shader resource bind flag. */
    desc.BindFlags = D3D11_BIND_RENDER_TARGET;
    desc.CPUAccessFlags = 0;
    desc.MiscFlags = (pixel_format == DXGI_FORMAT_B8G8R8A8_UNORM) ? D3D11_RESOURCE_MISC_GDI_COMPATIBLE : 0;

    hr = ID3D11Device_CreateTexture2D(d3d11_device, &desc, NULL, &texture);
    ID3D11Device_Release(d3d11_device);
    if (FAILED(hr))
    {
        ERR("Failed to create the surface texture, hr %#lx.\n", hr);
        return hr;
    }

    if (!(obj = calloc(1, sizeof(*obj))))
    {
        ID3D11Texture2D_Release(texture);
        return E_OUTOFMEMORY;
    }

    obj->IDCompositionSurface_iface.lpVtbl = (const struct IDCompositionSurfaceVtbl *)&dcomp_surface_unknown_vtbl;
    obj->IDCompositionVirtualSurface_iface.lpVtbl = &dcomp_virtual_surface_vtbl;
    obj->IWineDCompSurface_iface.lpVtbl = &dcomp_wine_surface_vtbl;
    obj->refcount = 1;
    obj->device = device;
    IDCompositionDevice_AddRef(device);
    obj->rendering_device = rendering_device;
    IUnknown_AddRef(rendering_device);
    obj->rendering_device_iid = *rendering_device_iid;
    obj->physical_surface = texture;
    obj->width = width;
    obj->height = height;
    obj->pixel_format = pixel_format;
    obj->alpha_mode = alpha_mode;
    obj->drawn = FALSE;
    obj->virtual_surface = FALSE;
    obj->content_valid = FALSE;

    *surface = &obj->IDCompositionSurface_iface;
    return S_OK;
}

static HRESULT dcomp_virtual_surface_create(IDCompositionDevice *device, IUnknown *rendering_device,
        const GUID *rendering_device_iid, UINT width, UINT height, DXGI_FORMAT pixel_format,
        DXGI_ALPHA_MODE alpha_mode, IDCompositionVirtualSurface **surface)
{
    IDCompositionSurface *base_surface;
    struct dcomp_surface *obj;
    HRESULT hr;

    if (!surface)
        return E_INVALIDARG;
    if (width > 16384 || height > 16384)
        return E_NOTIMPL;
    if (FAILED(hr = dcomp_surface_create(device, rendering_device, rendering_device_iid,
            width, height, pixel_format, alpha_mode, &base_surface)))
        return hr;

    obj = impl_from_IDCompositionSurface(base_surface);
    obj->virtual_surface = TRUE;
    hr = IDCompositionSurface_QueryInterface(base_surface, &IID_IDCompositionVirtualSurface,
            (void **)surface);
    IDCompositionSurface_Release(base_surface);
    return hr;
}

static HRESULT dcomp_device_create_virtual_surface(struct dcomp_device *device, UINT width, UINT height,
        DXGI_FORMAT pixel_format, DXGI_ALPHA_MODE alpha_mode, IDCompositionVirtualSurface **surface)
{
    TRACE("device %p, width %u, height %u, pixel_format %#x, alpha_mode %#x, surface %p.\n",
            device, width, height, pixel_format, alpha_mode, surface);

    return dcomp_virtual_surface_create(&device->IDCompositionDevice_iface,
            device->rendering_device, &device->rendering_device_iid, width, height,
            pixel_format, alpha_mode, surface);
}

/* =====================================================================
 * IDCompositionSurfaceFactory
 * ===================================================================== */

static HRESULT STDMETHODCALLTYPE dcomp_surface_factory_QueryInterface(IDCompositionSurfaceFactory *iface,
        REFIID iid, void **out)
{
    struct dcomp_surface_factory *factory = impl_from_IDCompositionSurfaceFactory(iface);

    TRACE("iface %p, iid %s, out %p.\n", iface, debugstr_guid(iid), out);

    if (!out)
        return E_POINTER;

    if (IsEqualGUID(iid, &IID_IUnknown) ||
        IsEqualGUID(iid, &IID_IDCompositionSurfaceFactory))
    {
        *out = &factory->IDCompositionSurfaceFactory_iface;
        IDCompositionSurfaceFactory_AddRef(iface);
        return S_OK;
    }

    WARN("Unsupported interface %s.\n", debugstr_guid(iid));
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE dcomp_surface_factory_AddRef(IDCompositionSurfaceFactory *iface)
{
    struct dcomp_surface_factory *factory = impl_from_IDCompositionSurfaceFactory(iface);
    ULONG refcount = InterlockedIncrement(&factory->refcount);

    TRACE("iface %p, refcount %lu.\n", iface, refcount);
    return refcount;
}

static ULONG STDMETHODCALLTYPE dcomp_surface_factory_Release(IDCompositionSurfaceFactory *iface)
{
    struct dcomp_surface_factory *factory = impl_from_IDCompositionSurfaceFactory(iface);
    ULONG refcount = InterlockedDecrement(&factory->refcount);

    TRACE("iface %p, refcount %lu.\n", iface, refcount);

    if (!refcount)
    {
        IUnknown_Release(factory->rendering_device);
        IDCompositionDevice_Release(factory->device);
        free(factory);
    }

    return refcount;
}

static HRESULT STDMETHODCALLTYPE dcomp_surface_factory_CreateSurface(IDCompositionSurfaceFactory *iface,
        UINT width, UINT height, DXGI_FORMAT pixel_format, DXGI_ALPHA_MODE alpha_mode,
        IDCompositionSurface **surface)
{
    struct dcomp_surface_factory *factory = impl_from_IDCompositionSurfaceFactory(iface);

    TRACE("iface %p, width %u, height %u, pixel_format %#x, alpha_mode %#x, surface %p.\n",
            iface, width, height, pixel_format, alpha_mode, surface);

    return dcomp_surface_create(factory->device, factory->rendering_device,
            &factory->rendering_device_iid, width, height, pixel_format, alpha_mode, surface);
}

static HRESULT STDMETHODCALLTYPE dcomp_surface_factory_CreateVirtualSurface(IDCompositionSurfaceFactory *iface,
        UINT width, UINT height, DXGI_FORMAT pixel_format, DXGI_ALPHA_MODE alpha_mode,
        IDCompositionVirtualSurface **surface)
{
    struct dcomp_surface_factory *factory = impl_from_IDCompositionSurfaceFactory(iface);

    TRACE("iface %p, width %u, height %u, pixel_format %#x, alpha_mode %#x, surface %p.\n",
            iface, width, height, pixel_format, alpha_mode, surface);

    return dcomp_virtual_surface_create(factory->device, factory->rendering_device,
            &factory->rendering_device_iid, width, height, pixel_format, alpha_mode, surface);
}

static const struct IDCompositionSurfaceFactoryVtbl dcomp_surface_factory_vtbl =
{
    /* IUnknown methods */
    dcomp_surface_factory_QueryInterface,
    dcomp_surface_factory_AddRef,
    dcomp_surface_factory_Release,
    /* IDCompositionSurfaceFactory methods */
    dcomp_surface_factory_CreateSurface,
    dcomp_surface_factory_CreateVirtualSurface,
};

static HRESULT dcomp_surface_factory_create(IDCompositionDevice *device, IUnknown *rendering_device,
        IDCompositionSurfaceFactory **factory)
{
    struct dcomp_surface_factory *obj;
    IUnknown *held_device;
    GUID held_iid;
    HRESULT hr;

    if (!factory)
        return E_INVALIDARG;

    if (!rendering_device)
        return E_INVALIDARG;

    if (FAILED(hr = dcomp_hold_rendering_device(rendering_device, &held_device, &held_iid)))
        return hr;

    if (!(obj = calloc(1, sizeof(*obj))))
    {
        IUnknown_Release(held_device);
        return E_OUTOFMEMORY;
    }

    obj->IDCompositionSurfaceFactory_iface.lpVtbl = &dcomp_surface_factory_vtbl;
    obj->refcount = 1;
    obj->device = device;
    IDCompositionDevice_AddRef(device);
    obj->rendering_device = held_device;
    obj->rendering_device_iid = held_iid;

    *factory = &obj->IDCompositionSurfaceFactory_iface;
    return S_OK;
}

/* =====================================================================
 * IDCompositionEffectGroup
 * ===================================================================== */

static HRESULT STDMETHODCALLTYPE dcomp_effect_group_QueryInterface(IDCompositionEffectGroup *iface,
        REFIID iid, void **out)
{
    struct dcomp_effect_group *group = impl_from_IDCompositionEffectGroup(iface);

    if (!out) return E_POINTER;
    if (IsEqualGUID(iid, &IID_IUnknown) ||
        IsEqualGUID(iid, &IID_IDCompositionEffect) ||
        IsEqualGUID(iid, &IID_IDCompositionEffectGroup))
    {
        *out = &group->IDCompositionEffectGroup_iface;
        IDCompositionEffectGroup_AddRef(iface);
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE dcomp_effect_group_AddRef(IDCompositionEffectGroup *iface)
{
    struct dcomp_effect_group *group = impl_from_IDCompositionEffectGroup(iface);
    return InterlockedIncrement(&group->refcount);
}

static ULONG STDMETHODCALLTYPE dcomp_effect_group_Release(IDCompositionEffectGroup *iface)
{
    struct dcomp_effect_group *group = impl_from_IDCompositionEffectGroup(iface);
    ULONG refcount = InterlockedDecrement(&group->refcount);
    if (!refcount)
    {
        if (group->transform_3d)
            IDCompositionTransform3D_Release(group->transform_3d);
        if (group->opacity_animation)
            IDCompositionAnimation_Release(group->opacity_animation);
        IDCompositionDevice_Release(&group->device->IDCompositionDevice_iface);
        free(group);
    }
    return refcount;
}

static HRESULT STDMETHODCALLTYPE dcomp_effect_group_SetOpacityAnimation(IDCompositionEffectGroup *iface,
        IDCompositionAnimation *animation)
{
    struct dcomp_effect_group *group = impl_from_IDCompositionEffectGroup(iface);
    struct dcomp_device *device = group->device;
    HRESULT hr;

    TRACE("iface %p, animation %p.\n", iface, animation);

    EnterCriticalSection(&device->cs);
    if (FAILED(hr = dcomp_animation_check_for_property(animation, device)))
    {
        LeaveCriticalSection(&device->cs);
        return hr;
    }
    if (group->opacity_animation)
        IDCompositionAnimation_Release(group->opacity_animation);
    group->opacity_animation = animation;
    IDCompositionAnimation_AddRef(animation);
    LeaveCriticalSection(&device->cs);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE dcomp_effect_group_SetOpacity(IDCompositionEffectGroup *iface, float opacity)
{
    struct dcomp_effect_group *group = impl_from_IDCompositionEffectGroup(iface);
    struct dcomp_device *device = group->device;
    /* Windows validates only finiteness (values outside [0,1] are accepted). */
    if (!isfinite(opacity)) return E_INVALIDARG;
    EnterCriticalSection(&device->cs);
    group->opacity = opacity;
    /* A plain value replaces any attached animation. */
    if (group->opacity_animation)
    {
        IDCompositionAnimation_Release(group->opacity_animation);
        group->opacity_animation = NULL;
    }
    LeaveCriticalSection(&device->cs);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE dcomp_effect_group_SetTransform3D(IDCompositionEffectGroup *iface,
        IDCompositionTransform3D *transform)
{
    struct dcomp_effect_group *group = impl_from_IDCompositionEffectGroup(iface);
    if (transform)
        return E_NOTIMPL;
    EnterCriticalSection(&group->device->cs);
    if (group->transform_3d)
        IDCompositionTransform3D_Release(group->transform_3d);
    group->transform_3d = transform;
    LeaveCriticalSection(&group->device->cs);
    return S_OK;
}

static const struct IDCompositionEffectGroupVtbl dcomp_effect_group_vtbl =
{
    dcomp_effect_group_QueryInterface,
    dcomp_effect_group_AddRef,
    dcomp_effect_group_Release,
    dcomp_effect_group_SetOpacityAnimation,
    dcomp_effect_group_SetOpacity,
    dcomp_effect_group_SetTransform3D,
};

static HRESULT dcomp_effect_group_create(struct dcomp_device *device, IDCompositionEffectGroup **out)
{
    struct dcomp_effect_group *group;
    if (!out) return E_POINTER;
    if (!(group = calloc(1, sizeof(*group)))) return E_OUTOFMEMORY;
    group->IDCompositionEffectGroup_iface.lpVtbl = &dcomp_effect_group_vtbl;
    group->refcount = 1;
    group->device = device;
    IDCompositionDevice_AddRef(&device->IDCompositionDevice_iface);
    group->opacity = 1.0f;
    *out = &group->IDCompositionEffectGroup_iface;
    return S_OK;
}

/* =====================================================================
 * IDCompositionRectangleClip
 * ===================================================================== */

static HRESULT STDMETHODCALLTYPE dcomp_rectangle_clip_QueryInterface(IDCompositionRectangleClip *iface,
        REFIID iid, void **out)
{
    struct dcomp_rectangle_clip *clip = impl_from_IDCompositionRectangleClip(iface);

    if (!out) return E_POINTER;
    if (IsEqualGUID(iid, &IID_IUnknown) ||
        IsEqualGUID(iid, &IID_IDCompositionClip) ||
        IsEqualGUID(iid, &IID_IDCompositionRectangleClip))
    {
        *out = &clip->IDCompositionRectangleClip_iface;
        IDCompositionRectangleClip_AddRef(iface);
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE dcomp_rectangle_clip_AddRef(IDCompositionRectangleClip *iface)
{
    struct dcomp_rectangle_clip *clip = impl_from_IDCompositionRectangleClip(iface);
    return InterlockedIncrement(&clip->refcount);
}

static void dcomp_rectangle_clip_release_animations(struct dcomp_rectangle_clip *clip)
{
    IDCompositionAnimation *animations[12] =
    {
        clip->left_animation, clip->top_animation, clip->right_animation, clip->bottom_animation,
        clip->top_left_radius_x_animation, clip->top_left_radius_y_animation,
        clip->top_right_radius_x_animation, clip->top_right_radius_y_animation,
        clip->bottom_left_radius_x_animation, clip->bottom_left_radius_y_animation,
        clip->bottom_right_radius_x_animation, clip->bottom_right_radius_y_animation,
    };
    unsigned int i;
    for (i = 0; i < ARRAY_SIZE(animations); i++)
        if (animations[i])
            IDCompositionAnimation_Release(animations[i]);
}

static ULONG STDMETHODCALLTYPE dcomp_rectangle_clip_Release(IDCompositionRectangleClip *iface)
{
    struct dcomp_rectangle_clip *clip = impl_from_IDCompositionRectangleClip(iface);
    ULONG refcount = InterlockedDecrement(&clip->refcount);
    if (!refcount)
    {
        dcomp_rectangle_clip_release_animations(clip);
        IDCompositionDevice_Release(&clip->device->IDCompositionDevice_iface);
        free(clip);
    }
    return refcount;
}

/* Windows validates only finiteness for these setters (no range, negative
 * radii allowed); a plain value replaces any attached animation. */
static HRESULT dcomp_rectangle_clip_set_value(struct dcomp_rectangle_clip *clip,
        float *field, IDCompositionAnimation **animation_field, float value)
{
    if (!isfinite(value)) return E_INVALIDARG;
    EnterCriticalSection(&clip->device->cs);
    *field = value;
    if (*animation_field)
    {
        IDCompositionAnimation_Release(*animation_field);
        *animation_field = NULL;
    }
    LeaveCriticalSection(&clip->device->cs);
    return S_OK;
}

static HRESULT dcomp_rectangle_clip_set_animation(struct dcomp_rectangle_clip *clip,
        IDCompositionAnimation **animation_field, IDCompositionAnimation *animation)
{
    struct dcomp_device *device = clip->device;
    HRESULT hr;

    EnterCriticalSection(&device->cs);
    if (FAILED(hr = dcomp_animation_check_for_property(animation, device)))
    {
        LeaveCriticalSection(&device->cs);
        return hr;
    }
    if (*animation_field)
        IDCompositionAnimation_Release(*animation_field);
    *animation_field = animation;
    IDCompositionAnimation_AddRef(animation);
    LeaveCriticalSection(&device->cs);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE dcomp_rectangle_clip_SetLeftAnimation(IDCompositionRectangleClip *iface, IDCompositionAnimation *animation)
{
    struct dcomp_rectangle_clip *clip = impl_from_IDCompositionRectangleClip(iface);
    return dcomp_rectangle_clip_set_animation(clip, &clip->left_animation, animation);
}
static HRESULT STDMETHODCALLTYPE dcomp_rectangle_clip_SetLeft(IDCompositionRectangleClip *iface, float left)
{
    struct dcomp_rectangle_clip *clip = impl_from_IDCompositionRectangleClip(iface);
    return dcomp_rectangle_clip_set_value(clip, &clip->left, &clip->left_animation, left);
}
static HRESULT STDMETHODCALLTYPE dcomp_rectangle_clip_SetTopAnimation(IDCompositionRectangleClip *iface, IDCompositionAnimation *animation)
{
    struct dcomp_rectangle_clip *clip = impl_from_IDCompositionRectangleClip(iface);
    return dcomp_rectangle_clip_set_animation(clip, &clip->top_animation, animation);
}
static HRESULT STDMETHODCALLTYPE dcomp_rectangle_clip_SetTop(IDCompositionRectangleClip *iface, float top)
{
    struct dcomp_rectangle_clip *clip = impl_from_IDCompositionRectangleClip(iface);
    return dcomp_rectangle_clip_set_value(clip, &clip->top, &clip->top_animation, top);
}
static HRESULT STDMETHODCALLTYPE dcomp_rectangle_clip_SetRightAnimation(IDCompositionRectangleClip *iface, IDCompositionAnimation *animation)
{
    struct dcomp_rectangle_clip *clip = impl_from_IDCompositionRectangleClip(iface);
    return dcomp_rectangle_clip_set_animation(clip, &clip->right_animation, animation);
}
static HRESULT STDMETHODCALLTYPE dcomp_rectangle_clip_SetRight(IDCompositionRectangleClip *iface, float right)
{
    struct dcomp_rectangle_clip *clip = impl_from_IDCompositionRectangleClip(iface);
    return dcomp_rectangle_clip_set_value(clip, &clip->right, &clip->right_animation, right);
}
static HRESULT STDMETHODCALLTYPE dcomp_rectangle_clip_SetBottomAnimation(IDCompositionRectangleClip *iface, IDCompositionAnimation *animation)
{
    struct dcomp_rectangle_clip *clip = impl_from_IDCompositionRectangleClip(iface);
    return dcomp_rectangle_clip_set_animation(clip, &clip->bottom_animation, animation);
}
static HRESULT STDMETHODCALLTYPE dcomp_rectangle_clip_SetBottom(IDCompositionRectangleClip *iface, float bottom)
{
    struct dcomp_rectangle_clip *clip = impl_from_IDCompositionRectangleClip(iface);
    return dcomp_rectangle_clip_set_value(clip, &clip->bottom, &clip->bottom_animation, bottom);
}

static HRESULT STDMETHODCALLTYPE dcomp_rectangle_clip_SetTopLeftRadiusXAnimation(IDCompositionRectangleClip *iface, IDCompositionAnimation *animation)
{
    struct dcomp_rectangle_clip *clip = impl_from_IDCompositionRectangleClip(iface);
    return dcomp_rectangle_clip_set_animation(clip, &clip->top_left_radius_x_animation, animation);
}
static HRESULT STDMETHODCALLTYPE dcomp_rectangle_clip_SetTopLeftRadiusX(IDCompositionRectangleClip *iface, float r)
{
    struct dcomp_rectangle_clip *clip = impl_from_IDCompositionRectangleClip(iface);
    return dcomp_rectangle_clip_set_value(clip, &clip->top_left_radius_x, &clip->top_left_radius_x_animation, r);
}
static HRESULT STDMETHODCALLTYPE dcomp_rectangle_clip_SetTopLeftRadiusYAnimation(IDCompositionRectangleClip *iface, IDCompositionAnimation *animation)
{
    struct dcomp_rectangle_clip *clip = impl_from_IDCompositionRectangleClip(iface);
    return dcomp_rectangle_clip_set_animation(clip, &clip->top_left_radius_y_animation, animation);
}
static HRESULT STDMETHODCALLTYPE dcomp_rectangle_clip_SetTopLeftRadiusY(IDCompositionRectangleClip *iface, float r)
{
    struct dcomp_rectangle_clip *clip = impl_from_IDCompositionRectangleClip(iface);
    return dcomp_rectangle_clip_set_value(clip, &clip->top_left_radius_y, &clip->top_left_radius_y_animation, r);
}

static HRESULT STDMETHODCALLTYPE dcomp_rectangle_clip_SetTopRightRadiusXAnimation(IDCompositionRectangleClip *iface, IDCompositionAnimation *animation)
{
    struct dcomp_rectangle_clip *clip = impl_from_IDCompositionRectangleClip(iface);
    return dcomp_rectangle_clip_set_animation(clip, &clip->top_right_radius_x_animation, animation);
}
static HRESULT STDMETHODCALLTYPE dcomp_rectangle_clip_SetTopRightRadiusX(IDCompositionRectangleClip *iface, float r)
{
    struct dcomp_rectangle_clip *clip = impl_from_IDCompositionRectangleClip(iface);
    return dcomp_rectangle_clip_set_value(clip, &clip->top_right_radius_x, &clip->top_right_radius_x_animation, r);
}
static HRESULT STDMETHODCALLTYPE dcomp_rectangle_clip_SetTopRightRadiusYAnimation(IDCompositionRectangleClip *iface, IDCompositionAnimation *animation)
{
    struct dcomp_rectangle_clip *clip = impl_from_IDCompositionRectangleClip(iface);
    return dcomp_rectangle_clip_set_animation(clip, &clip->top_right_radius_y_animation, animation);
}
static HRESULT STDMETHODCALLTYPE dcomp_rectangle_clip_SetTopRightRadiusY(IDCompositionRectangleClip *iface, float r)
{
    struct dcomp_rectangle_clip *clip = impl_from_IDCompositionRectangleClip(iface);
    return dcomp_rectangle_clip_set_value(clip, &clip->top_right_radius_y, &clip->top_right_radius_y_animation, r);
}

static HRESULT STDMETHODCALLTYPE dcomp_rectangle_clip_SetBottomLeftRadiusXAnimation(IDCompositionRectangleClip *iface, IDCompositionAnimation *animation)
{
    struct dcomp_rectangle_clip *clip = impl_from_IDCompositionRectangleClip(iface);
    return dcomp_rectangle_clip_set_animation(clip, &clip->bottom_left_radius_x_animation, animation);
}
static HRESULT STDMETHODCALLTYPE dcomp_rectangle_clip_SetBottomLeftRadiusX(IDCompositionRectangleClip *iface, float r)
{
    struct dcomp_rectangle_clip *clip = impl_from_IDCompositionRectangleClip(iface);
    return dcomp_rectangle_clip_set_value(clip, &clip->bottom_left_radius_x, &clip->bottom_left_radius_x_animation, r);
}
static HRESULT STDMETHODCALLTYPE dcomp_rectangle_clip_SetBottomLeftRadiusYAnimation(IDCompositionRectangleClip *iface, IDCompositionAnimation *animation)
{
    struct dcomp_rectangle_clip *clip = impl_from_IDCompositionRectangleClip(iface);
    return dcomp_rectangle_clip_set_animation(clip, &clip->bottom_left_radius_y_animation, animation);
}
static HRESULT STDMETHODCALLTYPE dcomp_rectangle_clip_SetBottomLeftRadiusY(IDCompositionRectangleClip *iface, float r)
{
    struct dcomp_rectangle_clip *clip = impl_from_IDCompositionRectangleClip(iface);
    return dcomp_rectangle_clip_set_value(clip, &clip->bottom_left_radius_y, &clip->bottom_left_radius_y_animation, r);
}

static HRESULT STDMETHODCALLTYPE dcomp_rectangle_clip_SetBottomRightRadiusXAnimation(IDCompositionRectangleClip *iface, IDCompositionAnimation *animation)
{
    struct dcomp_rectangle_clip *clip = impl_from_IDCompositionRectangleClip(iface);
    return dcomp_rectangle_clip_set_animation(clip, &clip->bottom_right_radius_x_animation, animation);
}
static HRESULT STDMETHODCALLTYPE dcomp_rectangle_clip_SetBottomRightRadiusX(IDCompositionRectangleClip *iface, float r)
{
    struct dcomp_rectangle_clip *clip = impl_from_IDCompositionRectangleClip(iface);
    return dcomp_rectangle_clip_set_value(clip, &clip->bottom_right_radius_x, &clip->bottom_right_radius_x_animation, r);
}
static HRESULT STDMETHODCALLTYPE dcomp_rectangle_clip_SetBottomRightRadiusYAnimation(IDCompositionRectangleClip *iface, IDCompositionAnimation *animation)
{
    struct dcomp_rectangle_clip *clip = impl_from_IDCompositionRectangleClip(iface);
    return dcomp_rectangle_clip_set_animation(clip, &clip->bottom_right_radius_y_animation, animation);
}
static HRESULT STDMETHODCALLTYPE dcomp_rectangle_clip_SetBottomRightRadiusY(IDCompositionRectangleClip *iface, float r)
{
    struct dcomp_rectangle_clip *clip = impl_from_IDCompositionRectangleClip(iface);
    return dcomp_rectangle_clip_set_value(clip, &clip->bottom_right_radius_y, &clip->bottom_right_radius_y_animation, r);
}

static const struct IDCompositionRectangleClipVtbl dcomp_rectangle_clip_vtbl =
{
    dcomp_rectangle_clip_QueryInterface,
    dcomp_rectangle_clip_AddRef,
    dcomp_rectangle_clip_Release,
    dcomp_rectangle_clip_SetLeftAnimation,
    dcomp_rectangle_clip_SetLeft,
    dcomp_rectangle_clip_SetTopAnimation,
    dcomp_rectangle_clip_SetTop,
    dcomp_rectangle_clip_SetRightAnimation,
    dcomp_rectangle_clip_SetRight,
    dcomp_rectangle_clip_SetBottomAnimation,
    dcomp_rectangle_clip_SetBottom,
    dcomp_rectangle_clip_SetTopLeftRadiusXAnimation,
    dcomp_rectangle_clip_SetTopLeftRadiusX,
    dcomp_rectangle_clip_SetTopLeftRadiusYAnimation,
    dcomp_rectangle_clip_SetTopLeftRadiusY,
    dcomp_rectangle_clip_SetTopRightRadiusXAnimation,
    dcomp_rectangle_clip_SetTopRightRadiusX,
    dcomp_rectangle_clip_SetTopRightRadiusYAnimation,
    dcomp_rectangle_clip_SetTopRightRadiusY,
    dcomp_rectangle_clip_SetBottomLeftRadiusXAnimation,
    dcomp_rectangle_clip_SetBottomLeftRadiusX,
    dcomp_rectangle_clip_SetBottomLeftRadiusYAnimation,
    dcomp_rectangle_clip_SetBottomLeftRadiusY,
    dcomp_rectangle_clip_SetBottomRightRadiusXAnimation,
    dcomp_rectangle_clip_SetBottomRightRadiusX,
    dcomp_rectangle_clip_SetBottomRightRadiusYAnimation,
    dcomp_rectangle_clip_SetBottomRightRadiusY,
};

static HRESULT dcomp_rectangle_clip_create(struct dcomp_device *device, IDCompositionRectangleClip **out)
{
    struct dcomp_rectangle_clip *clip;
    if (!out) return E_POINTER;
    if (!(clip = calloc(1, sizeof(*clip)))) return E_OUTOFMEMORY;
    clip->IDCompositionRectangleClip_iface.lpVtbl = &dcomp_rectangle_clip_vtbl;
    clip->refcount = 1;
    clip->device = device;
    IDCompositionDevice_AddRef(&device->IDCompositionDevice_iface);
    clip->left = clip->top = -FLT_MAX;
    clip->right = clip->bottom = FLT_MAX;
    *out = &clip->IDCompositionRectangleClip_iface;
    return S_OK;
}

/* =====================================================================
 * IDCompositionAnimation
 *
 * A keyframe animation: an ordered list of segments (cubic polynomial,
 * sinusoidal, repeat, end) over a relative timeline in seconds. The
 * absolute begin time is set with SetAbsoluteBeginTime (100 ns units).
 * The value is sampled once at Commit (dcomp_animation_value_at); there
 * is no per-frame animation engine.
 * ===================================================================== */

enum dcomp_animation_segment_type
{
    DCOMP_ANIM_SEGMENT_CUBIC,
    DCOMP_ANIM_SEGMENT_SINUSOIDAL,
    DCOMP_ANIM_SEGMENT_REPEAT,
    DCOMP_ANIM_SEGMENT_END,
};

struct dcomp_animation_segment
{
    enum dcomp_animation_segment_type type;
    double begin_offset;
    union
    {
        struct
        {
            float c0, c1, c2, c3;
        } cubic;
        struct
        {
            float bias, amplitude, frequency, phase;
        } sinusoidal;
        struct
        {
            double duration;
            int prev_index;
        } repeat;
        struct
        {
            float value;
        } end;
    };
};

struct dcomp_animation
{
    IDCompositionAnimation IDCompositionAnimation_iface;
    LONG refcount;
    struct dcomp_device *device;
    LARGE_INTEGER begin_time;
    struct dcomp_animation_segment *segments;
    unsigned int segment_count;
    unsigned int segment_capacity;
    /* Offset of the last added segment (0 if none). Segments must be added in
     * non-decreasing offset order; a repeat must start strictly after it. */
    double last_offset;
    BOOL ended;
};

static inline struct dcomp_animation *impl_from_IDCompositionAnimation(IDCompositionAnimation *iface)
{
    return CONTAINING_RECORD(iface, struct dcomp_animation, IDCompositionAnimation_iface);
}

static HRESULT dcomp_animation_reserve(struct dcomp_animation *anim)
{
    unsigned int new_capacity;
    struct dcomp_animation_segment *new_segments;

    if (anim->segment_count < anim->segment_capacity)
        return S_OK;
    new_capacity = anim->segment_capacity ? anim->segment_capacity * 2 : 8;
    new_segments = realloc(anim->segments, new_capacity * sizeof(*new_segments));
    if (!new_segments)
        return E_OUTOFMEMORY;
    anim->segments = new_segments;
    anim->segment_capacity = new_capacity;
    return S_OK;
}

/* Caller holds the device lock. Appends a segment starting at `offset`.
 * Segments must be added in non-decreasing offset order. */
static HRESULT dcomp_animation_begin_segment_locked(struct dcomp_animation *anim,
        enum dcomp_animation_segment_type type, double offset)
{
    struct dcomp_animation_segment *seg;
    HRESULT hr;

    if (anim->ended)
        return E_INVALIDARG;
    if (!isfinite(offset) || offset < anim->last_offset)
        return E_INVALIDARG;
    if (FAILED(hr = dcomp_animation_reserve(anim)))
        return hr;
    seg = &anim->segments[anim->segment_count++];
    seg->type = type;
    seg->begin_offset = offset;
    anim->last_offset = offset;
    return S_OK;
}

static float dcomp_animation_eval_segment(const struct dcomp_animation_segment *seg, double time)
{
    double t = time - seg->begin_offset;

    switch (seg->type)
    {
    case DCOMP_ANIM_SEGMENT_CUBIC:
        return seg->cubic.c0 + seg->cubic.c1 * t + seg->cubic.c2 * t * t + seg->cubic.c3 * t * t * t;
    case DCOMP_ANIM_SEGMENT_SINUSOIDAL:
        return seg->sinusoidal.bias + seg->sinusoidal.amplitude *
                sin(seg->sinusoidal.frequency * t + seg->sinusoidal.phase);
    default:
        return 0.0f;
    }
}

/* Evaluate the animation at `time`, the elapsed seconds since the begin
 * time. Cubic/sinusoidal segments run until the next segment; a repeat
 * replays the previous segment; after End the value is clamped to the
 * end value. Caller holds the device lock. */
static float dcomp_animation_value_at(struct dcomp_animation *anim, double time)
{
    unsigned int i;

    if (!anim->segment_count)
        return 0.0f;

    if (time < anim->segments[0].begin_offset)
        return dcomp_animation_eval_segment(&anim->segments[0], anim->segments[0].begin_offset);

    for (i = 0; i < anim->segment_count; i++)
    {
        const struct dcomp_animation_segment *seg = &anim->segments[i];
        double seg_end;

        switch (seg->type)
        {
        case DCOMP_ANIM_SEGMENT_END:
            seg_end = INFINITY;
            break;
        case DCOMP_ANIM_SEGMENT_REPEAT:
            seg_end = seg->begin_offset + seg->repeat.duration;
            break;
        default:
            seg_end = (i + 1 < anim->segment_count) ? anim->segments[i + 1].begin_offset : INFINITY;
            break;
        }
        if (time < seg->begin_offset)
            break;
        if (time >= seg_end)
            continue;
        switch (seg->type)
        {
        case DCOMP_ANIM_SEGMENT_END:
            return seg->end.value;
        case DCOMP_ANIM_SEGMENT_REPEAT:
            {
                const struct dcomp_animation_segment *prev = &anim->segments[seg->repeat.prev_index];
                double prev_begin = prev->begin_offset;
                double prev_duration = (prev->type == DCOMP_ANIM_SEGMENT_REPEAT)
                        ? prev->repeat.duration : seg->begin_offset - prev_begin;
                double t = time - seg->begin_offset;
                if (prev_duration <= 0.0)
                    prev_duration = 1.0;
                return dcomp_animation_eval_segment(prev, prev_begin + fmod(t, prev_duration));
            }
        default:
            return dcomp_animation_eval_segment(seg, time);
        }
    }

    if (anim->ended)
        return anim->segments[anim->segment_count - 1].end.value;
    return 0.0f;
}

/* Validate that `animation` is one of ours, belongs to `device`, and has
 * been ended, so it may be attached to a property. Caller holds the device
 * lock (the ended flag is read under it). */
static HRESULT dcomp_animation_check_for_property(IDCompositionAnimation *animation,
        struct dcomp_device *device)
{
    struct dcomp_animation *anim;

    if (!animation)
        return E_INVALIDARG;
    if ((const void *)animation->lpVtbl != &dcomp_animation_vtbl)
        return E_NOTIMPL;
    anim = impl_from_IDCompositionAnimation(animation);
    if (anim->device != device)
        return E_INVALIDARG;
    if (!anim->ended)
        return E_INVALIDARG;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE dcomp_animation_QueryInterface(IDCompositionAnimation *iface,
        REFIID iid, void **out)
{
    struct dcomp_animation *anim = impl_from_IDCompositionAnimation(iface);

    TRACE("iface %p, iid %s, out %p.\n", iface, debugstr_guid(iid), out);

    if (!out)
        return E_POINTER;

    if (IsEqualGUID(iid, &IID_IUnknown) ||
        IsEqualGUID(iid, &IID_IDCompositionAnimation))
    {
        *out = &anim->IDCompositionAnimation_iface;
        IDCompositionAnimation_AddRef(iface);
        return S_OK;
    }

    WARN("Unsupported interface %s.\n", debugstr_guid(iid));
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE dcomp_animation_AddRef(IDCompositionAnimation *iface)
{
    struct dcomp_animation *anim = impl_from_IDCompositionAnimation(iface);
    ULONG refcount = InterlockedIncrement(&anim->refcount);

    TRACE("iface %p, refcount %lu.\n", iface, refcount);
    return refcount;
}

static ULONG STDMETHODCALLTYPE dcomp_animation_Release(IDCompositionAnimation *iface)
{
    struct dcomp_animation *anim = impl_from_IDCompositionAnimation(iface);
    ULONG refcount = InterlockedDecrement(&anim->refcount);

    TRACE("iface %p, refcount %lu.\n", iface, refcount);

    if (!refcount)
    {
        struct dcomp_device *device = anim->device;
        free(anim->segments);
        IDCompositionDevice_Release(&device->IDCompositionDevice_iface);
        free(anim);
    }

    return refcount;
}

static HRESULT STDMETHODCALLTYPE dcomp_animation_Reset(IDCompositionAnimation *iface)
{
    struct dcomp_animation *anim = impl_from_IDCompositionAnimation(iface);
    struct dcomp_device *device = anim->device;

    TRACE("iface %p.\n", iface);

    EnterCriticalSection(&device->cs);
    free(anim->segments);
    anim->segments = NULL;
    anim->segment_count = 0;
    anim->segment_capacity = 0;
    anim->last_offset = 0.0;
    anim->ended = FALSE;
    anim->begin_time.QuadPart = 0;
    LeaveCriticalSection(&device->cs);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE dcomp_animation_SetAbsoluteBeginTime(IDCompositionAnimation *iface,
        LARGE_INTEGER time)
{
    struct dcomp_animation *anim = impl_from_IDCompositionAnimation(iface);
    struct dcomp_device *device = anim->device;

    TRACE("iface %p, time %lld.\n", iface, (LONGLONG)time.QuadPart);

    EnterCriticalSection(&device->cs);
    anim->begin_time = time;
    LeaveCriticalSection(&device->cs);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE dcomp_animation_AddCubic(IDCompositionAnimation *iface,
        double offset, float c0, float c1, float c2, float c3)
{
    struct dcomp_animation *anim = impl_from_IDCompositionAnimation(iface);
    struct dcomp_device *device = anim->device;
    struct dcomp_animation_segment *seg;
    HRESULT hr;

    TRACE("iface %p, offset %f, c0 %f, c1 %f, c2 %f, c3 %f.\n", iface, offset, c0, c1, c2, c3);

    if (!isfinite(offset) || !isfinite(c0) || !isfinite(c1) || !isfinite(c2) || !isfinite(c3))
        return E_INVALIDARG;

    EnterCriticalSection(&device->cs);
    if (FAILED(hr = dcomp_animation_begin_segment_locked(anim, DCOMP_ANIM_SEGMENT_CUBIC, offset)))
    {
        LeaveCriticalSection(&device->cs);
        return hr;
    }
    seg = &anim->segments[anim->segment_count - 1];
    seg->cubic.c0 = c0;
    seg->cubic.c1 = c1;
    seg->cubic.c2 = c2;
    seg->cubic.c3 = c3;
    LeaveCriticalSection(&device->cs);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE dcomp_animation_AddSinusoidal(IDCompositionAnimation *iface,
        double offset, float bias, float amplitude, float frequency, float phase)
{
    struct dcomp_animation *anim = impl_from_IDCompositionAnimation(iface);
    struct dcomp_device *device = anim->device;
    struct dcomp_animation_segment *seg;
    HRESULT hr;

    TRACE("iface %p, offset %f, bias %f, amplitude %f, frequency %f, phase %f.\n",
            iface, offset, bias, amplitude, frequency, phase);

    if (!isfinite(offset) || !isfinite(bias) || !isfinite(amplitude)
            || !isfinite(frequency) || !isfinite(phase))
        return E_INVALIDARG;

    EnterCriticalSection(&device->cs);
    if (FAILED(hr = dcomp_animation_begin_segment_locked(anim, DCOMP_ANIM_SEGMENT_SINUSOIDAL, offset)))
    {
        LeaveCriticalSection(&device->cs);
        return hr;
    }
    seg = &anim->segments[anim->segment_count - 1];
    seg->sinusoidal.bias = bias;
    seg->sinusoidal.amplitude = amplitude;
    seg->sinusoidal.frequency = frequency;
    seg->sinusoidal.phase = phase;
    LeaveCriticalSection(&device->cs);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE dcomp_animation_AddRepeat(IDCompositionAnimation *iface,
        double offset, double duration)
{
    struct dcomp_animation *anim = impl_from_IDCompositionAnimation(iface);
    struct dcomp_device *device = anim->device;
    struct dcomp_animation_segment *seg;
    HRESULT hr;

    TRACE("iface %p, offset %f, duration %f.\n", iface, offset, duration);

    /* A repeat must start strictly after the previous segment, have a positive
     * duration, and may not last longer than its start offset. */
    if (!isfinite(offset) || !isfinite(duration) || duration <= 0.0 || duration > offset)
        return E_INVALIDARG;

    EnterCriticalSection(&device->cs);
    if (!anim->segment_count || offset <= anim->last_offset)
    {
        LeaveCriticalSection(&device->cs);
        return E_INVALIDARG;
    }
    if (FAILED(hr = dcomp_animation_begin_segment_locked(anim, DCOMP_ANIM_SEGMENT_REPEAT, offset)))
    {
        LeaveCriticalSection(&device->cs);
        return hr;
    }
    seg = &anim->segments[anim->segment_count - 1];
    seg->repeat.duration = duration;
    seg->repeat.prev_index = (int)(anim->segment_count - 2);
    LeaveCriticalSection(&device->cs);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE dcomp_animation_End(IDCompositionAnimation *iface,
        double offset, float value)
{
    struct dcomp_animation *anim = impl_from_IDCompositionAnimation(iface);
    struct dcomp_device *device = anim->device;
    struct dcomp_animation_segment *seg;
    HRESULT hr;

    TRACE("iface %p, offset %f, value %f.\n", iface, offset, value);

    if (!isfinite(offset) || !isfinite(value))
        return E_INVALIDARG;

    EnterCriticalSection(&device->cs);
    if (FAILED(hr = dcomp_animation_begin_segment_locked(anim, DCOMP_ANIM_SEGMENT_END, offset)))
    {
        LeaveCriticalSection(&device->cs);
        return hr;
    }
    seg = &anim->segments[anim->segment_count - 1];
    seg->end.value = value;
    anim->ended = TRUE;
    LeaveCriticalSection(&device->cs);
    return S_OK;
}

static const struct IDCompositionAnimationVtbl dcomp_animation_vtbl =
{
    dcomp_animation_QueryInterface,
    dcomp_animation_AddRef,
    dcomp_animation_Release,
    dcomp_animation_Reset,
    dcomp_animation_SetAbsoluteBeginTime,
    dcomp_animation_AddCubic,
    dcomp_animation_AddSinusoidal,
    dcomp_animation_AddRepeat,
    dcomp_animation_End,
};

static HRESULT dcomp_animation_create(struct dcomp_device *device, IDCompositionAnimation **out)
{
    struct dcomp_animation *anim;

    if (!out)
        return E_INVALIDARG;

    if (!(anim = calloc(1, sizeof(*anim))))
        return E_OUTOFMEMORY;

    anim->IDCompositionAnimation_iface.lpVtbl = &dcomp_animation_vtbl;
    anim->refcount = 1;
    anim->device = device;
    IDCompositionDevice_AddRef(&device->IDCompositionDevice_iface);
    anim->begin_time.QuadPart = 0;
    anim->last_offset = 0.0;
    anim->ended = FALSE;

    *out = &anim->IDCompositionAnimation_iface;
    return S_OK;
}

/* The value of a property at `now_100ns`: its animation's value when one is attached, else the plain value.
 * Caller holds the device lock. */
static float dcomp_sample_animation(IDCompositionAnimation *animation, float value, LONGLONG now_100ns)
{
    struct dcomp_animation *anim;

    if (!animation) return value;
    anim = impl_from_IDCompositionAnimation(animation);
    return dcomp_animation_value_at(anim, (now_100ns - anim->begin_time.QuadPart) / 10000000.0);
}

/* Sample one clip property (plain value or attached animation) at
 * `now_100ns`. Caller holds the device lock. */
static float dcomp_clip_sample_value(struct dcomp_rectangle_clip *clip, float value,
        IDCompositionAnimation *animation, LONGLONG now_100ns)
{
    return dcomp_sample_animation(animation, value, now_100ns);
}

/* Sample all clip properties at `now_100ns` into the visual state's clip and
 * radius fields. Caller holds the device lock. */
static void dcomp_rectangle_clip_sample(struct dcomp_rectangle_clip *clip, LONGLONG now_100ns,
        struct dcomp_visual_state *state)
{
    state->has_clip = TRUE;
    state->clip.left = dcomp_clip_sample_value(clip, clip->left, clip->left_animation, now_100ns);
    state->clip.top = dcomp_clip_sample_value(clip, clip->top, clip->top_animation, now_100ns);
    state->clip.right = dcomp_clip_sample_value(clip, clip->right, clip->right_animation, now_100ns);
    state->clip.bottom = dcomp_clip_sample_value(clip, clip->bottom, clip->bottom_animation, now_100ns);
    state->radius_tl_x = dcomp_clip_sample_value(clip, clip->top_left_radius_x, clip->top_left_radius_x_animation, now_100ns);
    state->radius_tl_y = dcomp_clip_sample_value(clip, clip->top_left_radius_y, clip->top_left_radius_y_animation, now_100ns);
    state->radius_tr_x = dcomp_clip_sample_value(clip, clip->top_right_radius_x, clip->top_right_radius_x_animation, now_100ns);
    state->radius_tr_y = dcomp_clip_sample_value(clip, clip->top_right_radius_y, clip->top_right_radius_y_animation, now_100ns);
    state->radius_bl_x = dcomp_clip_sample_value(clip, clip->bottom_left_radius_x, clip->bottom_left_radius_x_animation, now_100ns);
    state->radius_bl_y = dcomp_clip_sample_value(clip, clip->bottom_left_radius_y, clip->bottom_left_radius_y_animation, now_100ns);
    state->radius_br_x = dcomp_clip_sample_value(clip, clip->bottom_right_radius_x, clip->bottom_right_radius_x_animation, now_100ns);
    state->radius_br_y = dcomp_clip_sample_value(clip, clip->bottom_right_radius_y, clip->bottom_right_radius_y_animation, now_100ns);
}

/* Sample the effect group's opacity at `now_100ns`, evaluating the attached
 * animation if present. Caller holds the device lock. */
static float dcomp_effect_group_sample_opacity(struct dcomp_effect_group *eg, LONGLONG now_100ns)
{
    return dcomp_sample_animation(eg->opacity_animation, eg->opacity, now_100ns);
}

/* =====================================================================
 * IDCompositionVisual & IDCompositionVisual2
 * ===================================================================== */

static void dcomp_visual_state_cleanup(struct dcomp_visual_state *state)
{
    if (state->content)
    {
        IUnknown_Release(state->content);
        state->content = NULL;
    }
    if (state->effect)
    {
        IDCompositionEffect_Release(state->effect);
        state->effect = NULL;
    }
    if (state->clip_obj)
    {
        IDCompositionClip_Release(state->clip_obj);
        state->clip_obj = NULL;
    }
    if (state->offset_x_animation)
    {
        IDCompositionAnimation_Release(state->offset_x_animation);
        state->offset_x_animation = NULL;
    }
    if (state->offset_y_animation)
    {
        IDCompositionAnimation_Release(state->offset_y_animation);
        state->offset_y_animation = NULL;
    }
    if (state->visual_opacity_animation)
    {
        IDCompositionAnimation_Release(state->visual_opacity_animation);
        state->visual_opacity_animation = NULL;
    }
    if (state->offset_z_animation)
    {
        IDCompositionAnimation_Release(state->offset_z_animation);
        state->offset_z_animation = NULL;
    }
    if (state->transform_3d)
    {
        IDCompositionTransform3D_Release(state->transform_3d);
        state->transform_3d = NULL;
    }
    /* transform_obj is held, not referenced (native parity) */
    dcomp_transform_unhold(state->transform_obj);
    state->transform_obj = NULL;
}

/* =====================================================================
 * IDCompositionTransform and derived 2D transform objects
 *
 * All five 2D transform types (translate, scale, rotate, skew, matrix)
 * share one struct and per-type vtables. Each property is a plain float
 * plus an optional animation, sampled once at Commit (like the visual
 * offset animations). A visual that uses a transform object does not hold
 * a reference to it (native parity); the caller keeps it alive.
 * ===================================================================== */

static inline struct dcomp_transform *impl_from_IDCompositionTransform(IDCompositionTransform *iface)
{
    return CONTAINING_RECORD(iface, struct dcomp_transform, IDCompositionTransform_iface);
}

static ULONG dcomp_transform_addref_impl(struct dcomp_transform *t);

static HRESULT dcomp_transform_qi_impl(struct dcomp_transform *t, REFIID iid, void **out)
{
    if (!out)
        return E_POINTER;

    if (IsEqualGUID(iid, &IID_IUnknown) ||
        IsEqualGUID(iid, &IID_IDCompositionEffect) ||
        IsEqualGUID(iid, &IID_IDCompositionTransform3D) ||
        IsEqualGUID(iid, &IID_IDCompositionTransform) ||
        (IsEqualGUID(iid, &IID_IDCompositionTranslateTransform) && t->type == DCOMP_TRANSFORM_TRANSLATE) ||
        (IsEqualGUID(iid, &IID_IDCompositionScaleTransform) && t->type == DCOMP_TRANSFORM_SCALE) ||
        (IsEqualGUID(iid, &IID_IDCompositionRotateTransform) && t->type == DCOMP_TRANSFORM_ROTATE) ||
        (IsEqualGUID(iid, &IID_IDCompositionSkewTransform) && t->type == DCOMP_TRANSFORM_SKEW) ||
        (IsEqualGUID(iid, &IID_IDCompositionMatrixTransform) && t->type == DCOMP_TRANSFORM_MATRIX))
    {
        *out = &t->IDCompositionTransform_iface;
        dcomp_transform_addref_impl(t);
        return S_OK;
    }

    WARN("Unsupported interface %s.\n", debugstr_guid(iid));
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG dcomp_transform_addref_impl(struct dcomp_transform *t)
{
    InterlockedIncrement(&t->total);
    return InterlockedIncrement(&t->refcount);
}

static void dcomp_transform_release_animations(struct dcomp_transform *t)
{
    struct dcomp_animated_float *props[15];
    unsigned int i, count = 0;

    props[count++] = &t->offset_x;
    props[count++] = &t->offset_y;
    props[count++] = &t->scale_x;
    props[count++] = &t->scale_y;
    props[count++] = &t->center_x;
    props[count++] = &t->center_y;
    props[count++] = &t->angle;
    props[count++] = &t->angle_x;
    props[count++] = &t->angle_y;
    for (i = 0; i < 6; i++)
        props[count++] = &t->matrix[i];
    for (i = 0; i < count; i++)
    {
        if (props[i]->animation)
        {
            IDCompositionAnimation_Release(props[i]->animation);
            props[i]->animation = NULL;
        }
    }
}

/* A visual's pending and active states hold the transform object they use without a reference (Windows does not add
 * one: the caller's count stays as it is), so that a transform released after SetTransform and Commit is still there at
 * the next Commit or redraw. total counts the references and the holds; the object goes when both are gone. A hold is
 * dropped under the device's lock while the visual still references the device, so the device release here is never
 * the last one. */
static void dcomp_transform_drop_total(struct dcomp_transform *t)
{
    if (InterlockedDecrement(&t->total)) return;
    dcomp_transform_release_animations(t);
    IDCompositionDevice_Release(&t->device->IDCompositionDevice_iface);
    free(t);
}

static void dcomp_transform_hold(IDCompositionTransform *transform)
{
    if (transform) InterlockedIncrement(&impl_from_IDCompositionTransform(transform)->total);
}

static void dcomp_transform_unhold(IDCompositionTransform *transform)
{
    if (transform) dcomp_transform_drop_total(impl_from_IDCompositionTransform(transform));
}

static ULONG dcomp_transform_release_impl(struct dcomp_transform *t)
{
    ULONG refcount = InterlockedDecrement(&t->refcount);

    dcomp_transform_drop_total(t);
    return refcount;
}

/* Windows validates only finiteness for these setters (no range checks);
 * a plain value replaces any attached animation. */
static HRESULT dcomp_transform_set_value(struct dcomp_transform *t, struct dcomp_animated_float *prop,
        float value)
{
    if (!isfinite(value))
        return E_INVALIDARG;
    EnterCriticalSection(&t->device->cs);
    prop->value = value;
    if (prop->animation)
    {
        IDCompositionAnimation_Release(prop->animation);
        prop->animation = NULL;
    }
    LeaveCriticalSection(&t->device->cs);
    return S_OK;
}

static HRESULT dcomp_transform_set_animation(struct dcomp_transform *t, struct dcomp_animated_float *prop,
        IDCompositionAnimation *animation)
{
    struct dcomp_device *device = t->device;
    HRESULT hr;

    EnterCriticalSection(&device->cs);
    if (FAILED(hr = dcomp_animation_check_for_property(animation, device)))
    {
        LeaveCriticalSection(&device->cs);
        return hr;
    }
    if (prop->animation)
        IDCompositionAnimation_Release(prop->animation);
    prop->animation = animation;
    IDCompositionAnimation_AddRef(animation);
    LeaveCriticalSection(&device->cs);
    return S_OK;
}

static float dcomp_animated_float_sample(const struct dcomp_animated_float *prop, LONGLONG now_100ns)
{
    return dcomp_sample_animation(prop->animation, prop->value, now_100ns);
}

/* Build the 2D matrix of a transform object, sampling its animations at
 * `now_100ns`. Caller holds the device lock. */
static void dcomp_transform_matrix(const struct dcomp_transform *t, LONGLONG now_100ns,
        D2D_MATRIX_3X2_F *out)
{
    float ox, oy, sx, sy, cx, cy, angle, ax, ay;

    switch (t->type)
    {
    case DCOMP_TRANSFORM_TRANSLATE:
        ox = dcomp_animated_float_sample(&t->offset_x, now_100ns);
        oy = dcomp_animated_float_sample(&t->offset_y, now_100ns);
        *out = (D2D_MATRIX_3X2_F){1.0f, 0.0f, 0.0f, 1.0f, ox, oy};
        break;
    case DCOMP_TRANSFORM_SCALE:
        sx = dcomp_animated_float_sample(&t->scale_x, now_100ns);
        sy = dcomp_animated_float_sample(&t->scale_y, now_100ns);
        cx = dcomp_animated_float_sample(&t->center_x, now_100ns);
        cy = dcomp_animated_float_sample(&t->center_y, now_100ns);
        *out = (D2D_MATRIX_3X2_F){sx, 0.0f, 0.0f, sy, cx * (1.0f - sx), cy * (1.0f - sy)};
        break;
    case DCOMP_TRANSFORM_ROTATE:
        angle = dcomp_animated_float_sample(&t->angle, now_100ns);
        cx = dcomp_animated_float_sample(&t->center_x, now_100ns);
        cy = dcomp_animated_float_sample(&t->center_y, now_100ns);
        {
            float rad = angle * (3.14159265358979323846f / 180.0f);
            float c = cosf(rad), s = sinf(rad);
            *out = (D2D_MATRIX_3X2_F){c, s, -s, c, cx * (1.0f - c) + cy * s, cy * (1.0f - c) - cx * s};
        }
        break;
    case DCOMP_TRANSFORM_SKEW:
        ax = dcomp_animated_float_sample(&t->angle_x, now_100ns);
        ay = dcomp_animated_float_sample(&t->angle_y, now_100ns);
        cx = dcomp_animated_float_sample(&t->center_x, now_100ns);
        cy = dcomp_animated_float_sample(&t->center_y, now_100ns);
        {
            float radx = ax * (3.14159265358979323846f / 180.0f);
            float rady = ay * (3.14159265358979323846f / 180.0f);
            float tx = tanf(radx), ty = tanf(rady);
            *out = (D2D_MATRIX_3X2_F){1.0f, ty, tx, 1.0f, -cx * tx, -cy * ty};
        }
        break;
    case DCOMP_TRANSFORM_MATRIX:
        out->_11 = dcomp_animated_float_sample(&t->matrix[0], now_100ns);
        out->_12 = dcomp_animated_float_sample(&t->matrix[1], now_100ns);
        out->_21 = dcomp_animated_float_sample(&t->matrix[2], now_100ns);
        out->_22 = dcomp_animated_float_sample(&t->matrix[3], now_100ns);
        out->_31 = dcomp_animated_float_sample(&t->matrix[4], now_100ns);
        out->_32 = dcomp_animated_float_sample(&t->matrix[5], now_100ns);
        break;
    }
}

static HRESULT STDMETHODCALLTYPE dcomp_translate_SetOffsetXAnimation(IDCompositionTranslateTransform *iface,
        IDCompositionAnimation *animation)
{
    struct dcomp_transform *t = impl_from_IDCompositionTransform((IDCompositionTransform *)iface);
    return dcomp_transform_set_animation(t, &t->offset_x, animation);
}
static HRESULT STDMETHODCALLTYPE dcomp_translate_SetOffsetX(IDCompositionTranslateTransform *iface, float offset)
{
    struct dcomp_transform *t = impl_from_IDCompositionTransform((IDCompositionTransform *)iface);
    return dcomp_transform_set_value(t, &t->offset_x, offset);
}
static HRESULT STDMETHODCALLTYPE dcomp_translate_SetOffsetYAnimation(IDCompositionTranslateTransform *iface,
        IDCompositionAnimation *animation)
{
    struct dcomp_transform *t = impl_from_IDCompositionTransform((IDCompositionTransform *)iface);
    return dcomp_transform_set_animation(t, &t->offset_y, animation);
}
static HRESULT STDMETHODCALLTYPE dcomp_translate_SetOffsetY(IDCompositionTranslateTransform *iface, float offset)
{
    struct dcomp_transform *t = impl_from_IDCompositionTransform((IDCompositionTransform *)iface);
    return dcomp_transform_set_value(t, &t->offset_y, offset);
}

static HRESULT STDMETHODCALLTYPE dcomp_scale_SetScaleXAnimation(IDCompositionScaleTransform *iface,
        IDCompositionAnimation *animation)
{
    struct dcomp_transform *t = impl_from_IDCompositionTransform((IDCompositionTransform *)iface);
    return dcomp_transform_set_animation(t, &t->scale_x, animation);
}
static HRESULT STDMETHODCALLTYPE dcomp_scale_SetScaleX(IDCompositionScaleTransform *iface, float scale)
{
    struct dcomp_transform *t = impl_from_IDCompositionTransform((IDCompositionTransform *)iface);
    return dcomp_transform_set_value(t, &t->scale_x, scale);
}
static HRESULT STDMETHODCALLTYPE dcomp_scale_SetScaleYAnimation(IDCompositionScaleTransform *iface,
        IDCompositionAnimation *animation)
{
    struct dcomp_transform *t = impl_from_IDCompositionTransform((IDCompositionTransform *)iface);
    return dcomp_transform_set_animation(t, &t->scale_y, animation);
}
static HRESULT STDMETHODCALLTYPE dcomp_scale_SetScaleY(IDCompositionScaleTransform *iface, float scale)
{
    struct dcomp_transform *t = impl_from_IDCompositionTransform((IDCompositionTransform *)iface);
    return dcomp_transform_set_value(t, &t->scale_y, scale);
}
static HRESULT STDMETHODCALLTYPE dcomp_scale_SetCenterXAnimation(IDCompositionScaleTransform *iface,
        IDCompositionAnimation *animation)
{
    struct dcomp_transform *t = impl_from_IDCompositionTransform((IDCompositionTransform *)iface);
    return dcomp_transform_set_animation(t, &t->center_x, animation);
}
static HRESULT STDMETHODCALLTYPE dcomp_scale_SetCenterX(IDCompositionScaleTransform *iface, float center)
{
    struct dcomp_transform *t = impl_from_IDCompositionTransform((IDCompositionTransform *)iface);
    return dcomp_transform_set_value(t, &t->center_x, center);
}
static HRESULT STDMETHODCALLTYPE dcomp_scale_SetCenterYAnimation(IDCompositionScaleTransform *iface,
        IDCompositionAnimation *animation)
{
    struct dcomp_transform *t = impl_from_IDCompositionTransform((IDCompositionTransform *)iface);
    return dcomp_transform_set_animation(t, &t->center_y, animation);
}
static HRESULT STDMETHODCALLTYPE dcomp_scale_SetCenterY(IDCompositionScaleTransform *iface, float center)
{
    struct dcomp_transform *t = impl_from_IDCompositionTransform((IDCompositionTransform *)iface);
    return dcomp_transform_set_value(t, &t->center_y, center);
}

static HRESULT STDMETHODCALLTYPE dcomp_rotate_SetAngleAnimation(IDCompositionRotateTransform *iface,
        IDCompositionAnimation *animation)
{
    struct dcomp_transform *t = impl_from_IDCompositionTransform((IDCompositionTransform *)iface);
    return dcomp_transform_set_animation(t, &t->angle, animation);
}
static HRESULT STDMETHODCALLTYPE dcomp_rotate_SetAngle(IDCompositionRotateTransform *iface, float angle)
{
    struct dcomp_transform *t = impl_from_IDCompositionTransform((IDCompositionTransform *)iface);
    return dcomp_transform_set_value(t, &t->angle, angle);
}
static HRESULT STDMETHODCALLTYPE dcomp_rotate_SetCenterXAnimation(IDCompositionRotateTransform *iface,
        IDCompositionAnimation *animation)
{
    struct dcomp_transform *t = impl_from_IDCompositionTransform((IDCompositionTransform *)iface);
    return dcomp_transform_set_animation(t, &t->center_x, animation);
}
static HRESULT STDMETHODCALLTYPE dcomp_rotate_SetCenterX(IDCompositionRotateTransform *iface, float center)
{
    struct dcomp_transform *t = impl_from_IDCompositionTransform((IDCompositionTransform *)iface);
    return dcomp_transform_set_value(t, &t->center_x, center);
}
static HRESULT STDMETHODCALLTYPE dcomp_rotate_SetCenterYAnimation(IDCompositionRotateTransform *iface,
        IDCompositionAnimation *animation)
{
    struct dcomp_transform *t = impl_from_IDCompositionTransform((IDCompositionTransform *)iface);
    return dcomp_transform_set_animation(t, &t->center_y, animation);
}
static HRESULT STDMETHODCALLTYPE dcomp_rotate_SetCenterY(IDCompositionRotateTransform *iface, float center)
{
    struct dcomp_transform *t = impl_from_IDCompositionTransform((IDCompositionTransform *)iface);
    return dcomp_transform_set_value(t, &t->center_y, center);
}

static HRESULT STDMETHODCALLTYPE dcomp_skew_SetAngleXAnimation(IDCompositionSkewTransform *iface,
        IDCompositionAnimation *animation)
{
    struct dcomp_transform *t = impl_from_IDCompositionTransform((IDCompositionTransform *)iface);
    return dcomp_transform_set_animation(t, &t->angle_x, animation);
}
static HRESULT STDMETHODCALLTYPE dcomp_skew_SetAngleX(IDCompositionSkewTransform *iface, float angle)
{
    struct dcomp_transform *t = impl_from_IDCompositionTransform((IDCompositionTransform *)iface);
    return dcomp_transform_set_value(t, &t->angle_x, angle);
}
static HRESULT STDMETHODCALLTYPE dcomp_skew_SetAngleYAnimation(IDCompositionSkewTransform *iface,
        IDCompositionAnimation *animation)
{
    struct dcomp_transform *t = impl_from_IDCompositionTransform((IDCompositionTransform *)iface);
    return dcomp_transform_set_animation(t, &t->angle_y, animation);
}
static HRESULT STDMETHODCALLTYPE dcomp_skew_SetAngleY(IDCompositionSkewTransform *iface, float angle)
{
    struct dcomp_transform *t = impl_from_IDCompositionTransform((IDCompositionTransform *)iface);
    return dcomp_transform_set_value(t, &t->angle_y, angle);
}
static HRESULT STDMETHODCALLTYPE dcomp_skew_SetCenterXAnimation(IDCompositionSkewTransform *iface,
        IDCompositionAnimation *animation)
{
    struct dcomp_transform *t = impl_from_IDCompositionTransform((IDCompositionTransform *)iface);
    return dcomp_transform_set_animation(t, &t->center_x, animation);
}
static HRESULT STDMETHODCALLTYPE dcomp_skew_SetCenterX(IDCompositionSkewTransform *iface, float center)
{
    struct dcomp_transform *t = impl_from_IDCompositionTransform((IDCompositionTransform *)iface);
    return dcomp_transform_set_value(t, &t->center_x, center);
}
static HRESULT STDMETHODCALLTYPE dcomp_skew_SetCenterYAnimation(IDCompositionSkewTransform *iface,
        IDCompositionAnimation *animation)
{
    struct dcomp_transform *t = impl_from_IDCompositionTransform((IDCompositionTransform *)iface);
    return dcomp_transform_set_animation(t, &t->center_y, animation);
}
static HRESULT STDMETHODCALLTYPE dcomp_skew_SetCenterY(IDCompositionSkewTransform *iface, float center)
{
    struct dcomp_transform *t = impl_from_IDCompositionTransform((IDCompositionTransform *)iface);
    return dcomp_transform_set_value(t, &t->center_y, center);
}

static HRESULT STDMETHODCALLTYPE dcomp_matrix_SetMatrix(IDCompositionMatrixTransform *iface,
        const D2D_MATRIX_3X2_F *matrix)
{
    struct dcomp_transform *t = impl_from_IDCompositionTransform((IDCompositionTransform *)iface);
    unsigned int i;

    /* Windows does not validate the matrix (NaN accepted); a NULL pointer
     * crashes natively, so we reject it instead. */
    if (!matrix)
        return E_INVALIDARG;
    EnterCriticalSection(&t->device->cs);
    t->matrix[0].value = matrix->_11;
    t->matrix[1].value = matrix->_12;
    t->matrix[2].value = matrix->_21;
    t->matrix[3].value = matrix->_22;
    t->matrix[4].value = matrix->_31;
    t->matrix[5].value = matrix->_32;
    /* A plain matrix replaces any attached element animations. */
    for (i = 0; i < 6; i++)
    {
        if (t->matrix[i].animation)
        {
            IDCompositionAnimation_Release(t->matrix[i].animation);
            t->matrix[i].animation = NULL;
        }
    }
    LeaveCriticalSection(&t->device->cs);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE dcomp_matrix_SetMatrixElementAnimation(IDCompositionMatrixTransform *iface,
        int row, int column, IDCompositionAnimation *animation)
{
    struct dcomp_transform *t = impl_from_IDCompositionTransform((IDCompositionTransform *)iface);
    if (row < 0 || row > 2 || column < 0 || column > 1)
        return E_INVALIDARG;
    return dcomp_transform_set_animation(t, &t->matrix[row * 2 + column], animation);
}

static HRESULT STDMETHODCALLTYPE dcomp_matrix_SetMatrixElement(IDCompositionMatrixTransform *iface,
        int row, int column, float value)
{
    struct dcomp_transform *t = impl_from_IDCompositionTransform((IDCompositionTransform *)iface);
    if (row < 0 || row > 2 || column < 0 || column > 1)
        return E_INVALIDARG;
    return dcomp_transform_set_value(t, &t->matrix[row * 2 + column], value);
}

/* Per-type IUnknown wrappers so each vtable's first three slots match its interface's exact function-pointer types. */
#define DCOMP_TRANSFORM_IUNKNOWN(name, type) \
static HRESULT STDMETHODCALLTYPE dcomp_##name##_qi(type *iface, REFIID iid, void **out) \
{ \
    return dcomp_transform_qi_impl(impl_from_IDCompositionTransform((IDCompositionTransform *)iface), iid, out); \
} \
static ULONG STDMETHODCALLTYPE dcomp_##name##_addref(type *iface) \
{ \
    return dcomp_transform_addref_impl(impl_from_IDCompositionTransform((IDCompositionTransform *)iface)); \
} \
static ULONG STDMETHODCALLTYPE dcomp_##name##_release(type *iface) \
{ \
    return dcomp_transform_release_impl(impl_from_IDCompositionTransform((IDCompositionTransform *)iface)); \
}

DCOMP_TRANSFORM_IUNKNOWN(translate, IDCompositionTranslateTransform)
DCOMP_TRANSFORM_IUNKNOWN(scale, IDCompositionScaleTransform)
DCOMP_TRANSFORM_IUNKNOWN(rotate, IDCompositionRotateTransform)
DCOMP_TRANSFORM_IUNKNOWN(skew, IDCompositionSkewTransform)
DCOMP_TRANSFORM_IUNKNOWN(matrix, IDCompositionMatrixTransform)

static const IDCompositionTranslateTransformVtbl dcomp_translate_transform_vtbl =
{
    dcomp_translate_qi,
    dcomp_translate_addref,
    dcomp_translate_release,
    dcomp_translate_SetOffsetXAnimation,
    dcomp_translate_SetOffsetX,
    dcomp_translate_SetOffsetYAnimation,
    dcomp_translate_SetOffsetY,
};

static const IDCompositionScaleTransformVtbl dcomp_scale_transform_vtbl =
{
    dcomp_scale_qi,
    dcomp_scale_addref,
    dcomp_scale_release,
    dcomp_scale_SetScaleXAnimation,
    dcomp_scale_SetScaleX,
    dcomp_scale_SetScaleYAnimation,
    dcomp_scale_SetScaleY,
    dcomp_scale_SetCenterXAnimation,
    dcomp_scale_SetCenterX,
    dcomp_scale_SetCenterYAnimation,
    dcomp_scale_SetCenterY,
};

static const IDCompositionRotateTransformVtbl dcomp_rotate_transform_vtbl =
{
    dcomp_rotate_qi,
    dcomp_rotate_addref,
    dcomp_rotate_release,
    dcomp_rotate_SetAngleAnimation,
    dcomp_rotate_SetAngle,
    dcomp_rotate_SetCenterXAnimation,
    dcomp_rotate_SetCenterX,
    dcomp_rotate_SetCenterYAnimation,
    dcomp_rotate_SetCenterY,
};

static const IDCompositionSkewTransformVtbl dcomp_skew_transform_vtbl =
{
    dcomp_skew_qi,
    dcomp_skew_addref,
    dcomp_skew_release,
    dcomp_skew_SetAngleXAnimation,
    dcomp_skew_SetAngleX,
    dcomp_skew_SetAngleYAnimation,
    dcomp_skew_SetAngleY,
    dcomp_skew_SetCenterXAnimation,
    dcomp_skew_SetCenterX,
    dcomp_skew_SetCenterYAnimation,
    dcomp_skew_SetCenterY,
};

static const IDCompositionMatrixTransformVtbl dcomp_matrix_transform_vtbl =
{
    dcomp_matrix_qi,
    dcomp_matrix_addref,
    dcomp_matrix_release,
    dcomp_matrix_SetMatrix,
    dcomp_matrix_SetMatrixElementAnimation,
    dcomp_matrix_SetMatrixElement,
};

static BOOL dcomp_transform_is_ours(IDCompositionTransform *transform)
{
    const void *vtbl = transform->lpVtbl;
    return vtbl == &dcomp_translate_transform_vtbl ||
           vtbl == &dcomp_scale_transform_vtbl ||
           vtbl == &dcomp_rotate_transform_vtbl ||
           vtbl == &dcomp_skew_transform_vtbl ||
           vtbl == &dcomp_matrix_transform_vtbl;
}

static HRESULT dcomp_transform_create(struct dcomp_device *device, enum dcomp_transform_type type,
        IDCompositionTransform **out)
{
    struct dcomp_transform *t;
    const void *vtbl;

    if (!out)
        return E_INVALIDARG;

    switch (type)
    {
    case DCOMP_TRANSFORM_TRANSLATE: vtbl = &dcomp_translate_transform_vtbl; break;
    case DCOMP_TRANSFORM_SCALE:     vtbl = &dcomp_scale_transform_vtbl; break;
    case DCOMP_TRANSFORM_ROTATE:    vtbl = &dcomp_rotate_transform_vtbl; break;
    case DCOMP_TRANSFORM_SKEW:      vtbl = &dcomp_skew_transform_vtbl; break;
    case DCOMP_TRANSFORM_MATRIX:    vtbl = &dcomp_matrix_transform_vtbl; break;
    default: return E_INVALIDARG;
    }

    if (!(t = calloc(1, sizeof(*t))))
        return E_OUTOFMEMORY;

    t->IDCompositionTransform_iface.lpVtbl = vtbl;
    t->refcount = 1;
    t->total = 1;
    t->device = device;
    t->type = type;
    IDCompositionDevice_AddRef(&device->IDCompositionDevice_iface);
    *out = &t->IDCompositionTransform_iface;
    return S_OK;
}

static void dcomp_visual_state_copy(struct dcomp_visual_state *dst, const struct dcomp_visual_state *src)
{
    dcomp_visual_state_cleanup(dst);
    *dst = *src;
    if (dst->content)
        IUnknown_AddRef(dst->content);
    if (dst->effect)
        IDCompositionEffect_AddRef(dst->effect);
    if (dst->clip_obj)
        IDCompositionClip_AddRef(dst->clip_obj);
    if (dst->offset_x_animation)
        IDCompositionAnimation_AddRef(dst->offset_x_animation);
    if (dst->offset_y_animation)
        IDCompositionAnimation_AddRef(dst->offset_y_animation);
    if (dst->visual_opacity_animation)
        IDCompositionAnimation_AddRef(dst->visual_opacity_animation);
    if (dst->offset_z_animation)
        IDCompositionAnimation_AddRef(dst->offset_z_animation);
    if (dst->transform_3d)
        IDCompositionTransform3D_AddRef(dst->transform_3d);
    dcomp_transform_hold(dst->transform_obj);
}

/* under the device's lock */
static void dcomp_visual_set_pending_transform_obj(struct dcomp_visual *visual, IDCompositionTransform *transform)
{
    IDCompositionTransform *old = visual->pending.transform_obj;

    dcomp_transform_hold(transform);
    visual->pending.transform_obj = transform;
    dcomp_transform_unhold(old);
}

/*
 * {2c4eef28-1bc0-4736-b7dd-b62692f9bd67}: the private interface of the visuals. Measured on Windows 11 (tests/uwp/alpc/dcomp-visualpriv-probe.cpp,
 * both versions of the device): QueryInterface for it returns the visual itself, the same pointer as for IUnknown and IDCompositionVisual2, with
 * the reference count of the visual. The private methods are therefore further slots of the vtable of the visual, after the public ones; the
 * Windows App Runtime calls slots 40 and 41, always as a pair on one visual, each with one pointer argument (32-bit Windows removes 8 bytes: the
 * interface pointer and one argument), and both return S_OK without any effect that a caller can see (no output, no change of the reference
 * count). The meaning of the argument is not known. The other private slots are not known at all: their argument counts cannot be guessed on
 * i386, so calling one raises the stub exception instead of returning.
 */
static const GUID IID_dcomp_visual_private = {0x2c4eef28, 0x1bc0, 0x4736, {0xb7, 0xdd, 0xb6, 0x26, 0x92, 0xf9, 0xbd, 0x67}};

static HRESULT STDMETHODCALLTYPE dcomp_visual_private_method40(IDCompositionVisual2 *iface, void *arg)
{
    FIXME("iface %p, visual private method 40: %p semi-stub\n", iface, arg);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE dcomp_visual_private_method41(IDCompositionVisual2 *iface, void *arg)
{
    FIXME("iface %p, visual private method 41: %p semi-stub\n", iface, arg);
    return S_OK;
}

#ifdef __x86_64__
/* Slot 35, measured on 64-bit Windows 11 (wintrace dcomp.dll!visual[35] in Notepad): called by the framework of the Windows App SDK for
 * its input state manager with one small value that looks like a kernel handle, returns 0 and writes nothing through its arguments.
 * Its size on the stack of i386 is not measured, so 32-bit callers still get the stub exception. */
/* The handle is a composition input sink (NtCreateCompositionInputSink) of the caller's input thread: measured on Windows 11, the
 * five handles Notepad passes here are the five sinks its input thread made (WineExplorer docs/uwp/DESIGN_DELEGATED_INPUT.md). The
 * visual keeps the value; the window whose target shows the visual gets it as WINE_DCOMP_INPUT_SINK_PROP at Commit. */
static HRESULT STDMETHODCALLTYPE dcomp_visual_private_method35(IDCompositionVisual2 *iface, HANDLE handle)
{
    struct dcomp_visual *visual = impl_from_IDCompositionVisual2(iface);

    TRACE("iface %p, input sink %p.\n", iface, handle);

    EnterCriticalSection(&visual->device->cs);
    visual->input_sink = handle;
    LeaveCriticalSection(&visual->device->cs);
    return S_OK;
}
#endif

#define DCOMP_VISUAL_PRIVATE_UNIMPLEMENTED(n) \
static void STDMETHODCALLTYPE dcomp_visual_private_unimplemented##n(void) \
{ \
    ULONG_PTR args[2] = {(ULONG_PTR)L"dcomp.dll", (ULONG_PTR)"visual private method " #n}; \
    ERR("visual private method " #n " is not implemented\n"); \
    RaiseException(0x80000100 /* EXCEPTION_WINE_STUB */, EXCEPTION_NONCONTINUABLE, 2, args); \
}
DCOMP_VISUAL_PRIVATE_UNIMPLEMENTED(34)
#ifndef __x86_64__
DCOMP_VISUAL_PRIVATE_UNIMPLEMENTED(35)
DCOMP_VISUAL_PRIVATE_UNIMPLEMENTED(36)
DCOMP_VISUAL_PRIVATE_UNIMPLEMENTED(37)
#endif
DCOMP_VISUAL_PRIVATE_UNIMPLEMENTED(38)
DCOMP_VISUAL_PRIVATE_UNIMPLEMENTED(39)
DCOMP_VISUAL_PRIVATE_UNIMPLEMENTED(42)
DCOMP_VISUAL_PRIVATE_UNIMPLEMENTED(43)
DCOMP_VISUAL_PRIVATE_UNIMPLEMENTED(44)
DCOMP_VISUAL_PRIVATE_UNIMPLEMENTED(45)
DCOMP_VISUAL_PRIVATE_UNIMPLEMENTED(46)
DCOMP_VISUAL_PRIVATE_UNIMPLEMENTED(47)
DCOMP_VISUAL_PRIVATE_UNIMPLEMENTED(48)
DCOMP_VISUAL_PRIVATE_UNIMPLEMENTED(49)
DCOMP_VISUAL_PRIVATE_UNIMPLEMENTED(50)
DCOMP_VISUAL_PRIVATE_UNIMPLEMENTED(51)
DCOMP_VISUAL_PRIVATE_UNIMPLEMENTED(52)
DCOMP_VISUAL_PRIVATE_UNIMPLEMENTED(53)
DCOMP_VISUAL_PRIVATE_UNIMPLEMENTED(54)
DCOMP_VISUAL_PRIVATE_UNIMPLEMENTED(55)
DCOMP_VISUAL_PRIVATE_UNIMPLEMENTED(56)
DCOMP_VISUAL_PRIVATE_UNIMPLEMENTED(57)
DCOMP_VISUAL_PRIVATE_UNIMPLEMENTED(58)
DCOMP_VISUAL_PRIVATE_UNIMPLEMENTED(59)
DCOMP_VISUAL_PRIVATE_UNIMPLEMENTED(60)
DCOMP_VISUAL_PRIVATE_UNIMPLEMENTED(61)
DCOMP_VISUAL_PRIVATE_UNIMPLEMENTED(62)
DCOMP_VISUAL_PRIVATE_UNIMPLEMENTED(63)

static HRESULT STDMETHODCALLTYPE dcomp_visual_QueryInterface(IDCompositionVisual2 *iface,
        REFIID iid, void **out)
{
    struct dcomp_visual *visual = impl_from_IDCompositionVisual2(iface);

    TRACE("iface %p, iid %s, out %p.\n", iface, debugstr_guid(iid), out);

    if (!out)
        return E_POINTER;

    if (IsEqualGUID(iid, &IID_IUnknown) ||
        IsEqualGUID(iid, &IID_IDCompositionVisual) ||
        IsEqualGUID(iid, &IID_dcomp_visual_private) ||
        (visual->device->version >= 2 && (IsEqualGUID(iid, &IID_IDCompositionVisual2) ||
                IsEqualGUID(iid, &IID_IDCompositionVisualDebug) || IsEqualGUID(iid, &IID_IDCompositionVisual3))))
    {
        *out = &visual->IDCompositionVisual2_iface;
        IDCompositionVisual2_AddRef(iface);
        return S_OK;
    }

    WARN("Unsupported interface %s.\n", debugstr_guid(iid));
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE dcomp_visual_AddRef(IDCompositionVisual2 *iface)
{
    struct dcomp_visual *visual = impl_from_IDCompositionVisual2(iface);
    ULONG refcount = InterlockedIncrement(&visual->refcount);

    TRACE("iface %p, refcount %lu.\n", iface, refcount);
    return refcount;
}

static void dcomp_shared_lock_acquire(void);
static void dcomp_shared_lock_release(void);
static void dcomp_share_release(struct dcomp_share *share);
static struct dcomp_portal_snapshot *dcomp_share_remove_visual_locked(struct dcomp_visual *visual);
static void dcomp_snapshot_release(struct dcomp_portal_snapshot *snapshot);

static void dcomp_visual_destroy(struct dcomp_visual *visual);

/* Under the device's lock, after a child was taken out of its parent's pending children: a child the tree kept after its last
 * Release goes now, unless a reference was taken since (the active tree's, a share's lookup), whose Release ends it then. */
static void dcomp_visual_unparented_locked(struct dcomp_visual *child)
{
    struct dcomp_portal_snapshot *unused = NULL;
    BOOL destroy;

    if (!child->kept) return;
    /* the share's lookup takes a reference under this lock, so whether the last one is gone is read under it too */
    if (child->share) dcomp_shared_lock_acquire();
    child->kept = FALSE;
    if ((destroy = !child->refcount) && child->share) unused = dcomp_share_remove_visual_locked(child);
    if (child->share) dcomp_shared_lock_release();
    dcomp_snapshot_release(unused);
    if (destroy) dcomp_visual_destroy(child);
}

/*
 * The last Release of a visual that is a child of another one leaves it in its parent: measured on Windows 11
 * (WineExplorer tests/uwp/alpc/dcomp-addvisual-ref-probe.cpp), AddVisual does not change the child's reference count, and the
 * Windows App Runtime releases the visual opened from a popup's backdrop handle right after adding it to its parent, which then
 * shows the backdrop. The visual goes when it is taken out of its parent or the parent goes.
 */
static ULONG STDMETHODCALLTYPE dcomp_visual_Release(IDCompositionVisual2 *iface)
{
    struct dcomp_visual *visual = impl_from_IDCompositionVisual2(iface);
    struct dcomp_device *device = visual->device;
    struct dcomp_portal_snapshot *unused = NULL;
    BOOL destroy = FALSE;
    ULONG refcount;

    /* the device's lock guards the parent link; the share's lookup takes a reference under the shared lock, so the last one
     * is dropped under it too */
    EnterCriticalSection(&device->cs);
    if (visual->share) dcomp_shared_lock_acquire();
    refcount = InterlockedDecrement(&visual->refcount);
    if (!refcount)
    {
        if (visual->pending_parent) visual->kept = TRUE;
        else
        {
            destroy = TRUE;
            if (visual->share) unused = dcomp_share_remove_visual_locked(visual);
        }
    }
    if (visual->share) dcomp_shared_lock_release();
    LeaveCriticalSection(&device->cs);
    dcomp_snapshot_release(unused);

    TRACE("iface %p, refcount %lu%s.\n", iface, refcount, !refcount && !destroy ? ", kept by its parent" : "");

    if (destroy) dcomp_visual_destroy(visual);
    return refcount;
}

/* The visual has no references and no parent, and is out of its share's list. */
static void dcomp_visual_destroy(struct dcomp_visual *visual)
{
    struct dcomp_device *device = visual->device;

    TRACE("visual %p.\n", visual);

    EnterCriticalSection(&device->cs);
    dcomp_visual_state_cleanup(&visual->pending);
    dcomp_visual_state_cleanup(&visual->active);

    while (visual->pending_children)
    {
        struct dcomp_visual *child = visual->pending_children;
        visual->pending_children = child->pending_next_sibling;
        child->pending_parent = NULL;
        child->pending_next_sibling = NULL;
        dcomp_visual_unparented_locked(child);
    }

    while (visual->active_children)
    {
        struct dcomp_visual *child = visual->active_children;
        visual->active_children = child->active_next_sibling;
        child->active_parent = NULL;
        child->active_next_sibling = NULL;
        IDCompositionVisual2_Release(&child->IDCompositionVisual2_iface);
    }

    LeaveCriticalSection(&device->cs);
    if (visual->share) dcomp_share_release(visual->share);
    free(visual);
    IDCompositionDevice_Release(&device->IDCompositionDevice_iface);
}

static HRESULT STDMETHODCALLTYPE dcomp_visual_SetOffsetXAnimation(IDCompositionVisual2 *iface,
        IDCompositionAnimation *animation)
{
    struct dcomp_visual *visual = impl_from_IDCompositionVisual2(iface);
    struct dcomp_device *device = visual->device;
    HRESULT hr;

    TRACE("iface %p, animation %p.\n", iface, animation);

    EnterCriticalSection(&device->cs);
    if (FAILED(hr = dcomp_animation_check_for_property(animation, device)))
    {
        LeaveCriticalSection(&device->cs);
        return hr;
    }
    if (visual->pending.offset_x_animation)
        IDCompositionAnimation_Release(visual->pending.offset_x_animation);
    visual->pending.offset_x_animation = animation;
    IDCompositionAnimation_AddRef(animation);
    LeaveCriticalSection(&device->cs);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE dcomp_visual_SetOffsetX_locked(IDCompositionVisual2 *iface, float offset_x)
{
    struct dcomp_visual *visual = impl_from_IDCompositionVisual2(iface);
    TRACE("iface %p, offset_x %f.\n", iface, offset_x);
    visual->pending.offset_x = offset_x;
    /* A plain value replaces any attached animation. */
    if (visual->pending.offset_x_animation)
    {
        IDCompositionAnimation_Release(visual->pending.offset_x_animation);
        visual->pending.offset_x_animation = NULL;
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE dcomp_visual_SetOffsetX(IDCompositionVisual2 *iface, float offset_x)
{
    struct dcomp_device *device = impl_from_IDCompositionVisual2(iface)->device;
    HRESULT hr;

    EnterCriticalSection(&device->cs);
    hr = dcomp_visual_SetOffsetX_locked(iface, offset_x);
    LeaveCriticalSection(&device->cs);
    return hr;
}

static HRESULT STDMETHODCALLTYPE dcomp_visual_SetOffsetYAnimation(IDCompositionVisual2 *iface,
        IDCompositionAnimation *animation)
{
    struct dcomp_visual *visual = impl_from_IDCompositionVisual2(iface);
    struct dcomp_device *device = visual->device;
    HRESULT hr;

    TRACE("iface %p, animation %p.\n", iface, animation);

    EnterCriticalSection(&device->cs);
    if (FAILED(hr = dcomp_animation_check_for_property(animation, device)))
    {
        LeaveCriticalSection(&device->cs);
        return hr;
    }
    if (visual->pending.offset_y_animation)
        IDCompositionAnimation_Release(visual->pending.offset_y_animation);
    visual->pending.offset_y_animation = animation;
    IDCompositionAnimation_AddRef(animation);
    LeaveCriticalSection(&device->cs);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE dcomp_visual_SetOffsetY_locked(IDCompositionVisual2 *iface, float offset_y)
{
    struct dcomp_visual *visual = impl_from_IDCompositionVisual2(iface);
    TRACE("iface %p, offset_y %f.\n", iface, offset_y);
    visual->pending.offset_y = offset_y;
    /* A plain value replaces any attached animation. */
    if (visual->pending.offset_y_animation)
    {
        IDCompositionAnimation_Release(visual->pending.offset_y_animation);
        visual->pending.offset_y_animation = NULL;
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE dcomp_visual_SetOffsetY(IDCompositionVisual2 *iface, float offset_y)
{
    struct dcomp_device *device = impl_from_IDCompositionVisual2(iface)->device;
    HRESULT hr;

    EnterCriticalSection(&device->cs);
    hr = dcomp_visual_SetOffsetY_locked(iface, offset_y);
    LeaveCriticalSection(&device->cs);
    return hr;
}

static HRESULT STDMETHODCALLTYPE dcomp_visual_SetTransformObject(IDCompositionVisual2 *iface,
        IDCompositionTransform *transform)
{
    struct dcomp_visual *visual = impl_from_IDCompositionVisual2(iface);
    struct dcomp_device *device = visual->device;

    TRACE("iface %p, transform %p.\n", iface, transform);

    EnterCriticalSection(&device->cs);
    if (transform)
    {
        struct dcomp_transform *t;
        if (!dcomp_transform_is_ours(transform))
        {
            LeaveCriticalSection(&device->cs);
            return E_NOTIMPL;
        }
        t = impl_from_IDCompositionTransform(transform);
        if (t->device != device)
        {
            LeaveCriticalSection(&device->cs);
            return E_INVALIDARG;
        }
        /* Held, not referenced (native parity). A transform object replaces a plain matrix transform. */
        dcomp_visual_set_pending_transform_obj(visual, transform);
        visual->pending.has_transform = FALSE;
    }
    else
    {
        dcomp_visual_set_pending_transform_obj(visual, NULL);
        visual->pending.has_transform = FALSE;
    }
    LeaveCriticalSection(&device->cs);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE dcomp_visual_SetTransform_locked(IDCompositionVisual2 *iface,
        const D2D_MATRIX_3X2_F *matrix)
{
    struct dcomp_visual *visual = impl_from_IDCompositionVisual2(iface);
    TRACE("iface %p, matrix %p.\n", iface, matrix);
    if (matrix)
    {
        if (!isfinite(matrix->_11) || !isfinite(matrix->_12) || !isfinite(matrix->_21)
                || !isfinite(matrix->_22) || !isfinite(matrix->_31) || !isfinite(matrix->_32))
            return E_INVALIDARG;
        visual->pending.has_transform = TRUE;
        visual->pending.transform = *matrix;
        /* A plain matrix replaces an attached transform object. */
        dcomp_visual_set_pending_transform_obj(visual, NULL);
    }
    else
    {
        visual->pending.has_transform = FALSE;
        dcomp_visual_set_pending_transform_obj(visual, NULL);
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE dcomp_visual_SetTransform(IDCompositionVisual2 *iface,
        const D2D_MATRIX_3X2_F *matrix)
{
    struct dcomp_device *device = impl_from_IDCompositionVisual2(iface)->device;
    HRESULT hr;

    EnterCriticalSection(&device->cs);
    hr = dcomp_visual_SetTransform_locked(iface, matrix);
    LeaveCriticalSection(&device->cs);
    return hr;
}

static HRESULT STDMETHODCALLTYPE dcomp_visual_SetTransformParent(IDCompositionVisual2 *iface,
        IDCompositionVisual *visual)
{
    TRACE("iface %p, visual %p.\n", iface, visual);
    return visual ? E_NOTIMPL : S_OK;
}

static HRESULT STDMETHODCALLTYPE dcomp_visual_SetEffect_locked(IDCompositionVisual2 *iface,
        IDCompositionEffect *effect)
{
    struct dcomp_visual *visual = impl_from_IDCompositionVisual2(iface);

    TRACE("iface %p, effect %p.\n", iface, effect);

    if (effect)
    {
        IDCompositionEffectGroup *group = NULL;
        if (FAILED(IDCompositionEffect_QueryInterface(effect, &IID_IDCompositionEffectGroup, (void **)&group)))
            return E_NOTIMPL;
        if (group->lpVtbl != &dcomp_effect_group_vtbl)
        {
            IDCompositionEffectGroup_Release(group);
            return E_NOTIMPL;
        }
        if (impl_from_IDCompositionEffectGroup(group)->device != visual->device)
        {
            IDCompositionEffectGroup_Release(group);
            return E_INVALIDARG;
        }
        IDCompositionEffectGroup_Release(group);
        IDCompositionEffect_AddRef(effect);
        if (SUCCEEDED(IDCompositionEffect_QueryInterface(effect, &IID_IDCompositionEffectGroup, (void **)&group)))
        {
            struct dcomp_effect_group *grp = impl_from_IDCompositionEffectGroup(group);
            visual->pending.opacity = grp->opacity;
            IDCompositionEffectGroup_Release(group);
        }
    }
    else
    {
        visual->pending.opacity = 1.0f;
    }

    if (visual->pending.effect)
        IDCompositionEffect_Release(visual->pending.effect);
    visual->pending.effect = effect;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE dcomp_visual_SetEffect(IDCompositionVisual2 *iface,
        IDCompositionEffect *effect)
{
    struct dcomp_device *device = impl_from_IDCompositionVisual2(iface)->device;
    HRESULT hr;

    EnterCriticalSection(&device->cs);
    hr = dcomp_visual_SetEffect_locked(iface, effect);
    LeaveCriticalSection(&device->cs);
    return hr;
}

static HRESULT STDMETHODCALLTYPE dcomp_visual_SetBitmapInterpolationMode(IDCompositionVisual2 *iface,
        enum DCOMPOSITION_BITMAP_INTERPOLATION_MODE interpolation_mode)
{
    struct dcomp_visual *visual = impl_from_IDCompositionVisual2(iface);

    TRACE("iface %p, interpolation_mode %d.\n", iface, interpolation_mode);
    if (interpolation_mode != DCOMPOSITION_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR
            && interpolation_mode != DCOMPOSITION_BITMAP_INTERPOLATION_MODE_LINEAR
            && interpolation_mode != DCOMPOSITION_BITMAP_INTERPOLATION_MODE_INHERIT)
        return E_INVALIDARG;
    EnterCriticalSection(&visual->device->cs);
    visual->pending.interpolation_mode = interpolation_mode;
    LeaveCriticalSection(&visual->device->cs);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE dcomp_visual_SetBorderMode(IDCompositionVisual2 *iface,
        enum DCOMPOSITION_BORDER_MODE border_mode)
{
    struct dcomp_visual *visual = impl_from_IDCompositionVisual2(iface);
    TRACE("iface %p, border_mode %d.\n", iface, border_mode);
    if (border_mode != DCOMPOSITION_BORDER_MODE_SOFT && border_mode != DCOMPOSITION_BORDER_MODE_HARD
            && border_mode != DCOMPOSITION_BORDER_MODE_INHERIT) return E_INVALIDARG;
    EnterCriticalSection(&visual->device->cs);
    visual->pending.border_mode = border_mode;
    LeaveCriticalSection(&visual->device->cs);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE dcomp_visual_SetClipObject_locked(IDCompositionVisual2 *iface,
        IDCompositionClip *clip)
{
    struct dcomp_visual *visual = impl_from_IDCompositionVisual2(iface);
    TRACE("iface %p, clip %p.\n", iface, clip);

    if (clip)
    {
        IDCompositionRectangleClip *rclip = NULL;
        if (FAILED(IDCompositionClip_QueryInterface(clip, &IID_IDCompositionRectangleClip, (void **)&rclip)))
            return E_NOTIMPL;
        if (rclip->lpVtbl != &dcomp_rectangle_clip_vtbl)
        {
            IDCompositionRectangleClip_Release(rclip);
            return E_NOTIMPL;
        }
        if (impl_from_IDCompositionRectangleClip(rclip)->device != visual->device)
        {
            IDCompositionRectangleClip_Release(rclip);
            return E_INVALIDARG;
        }
        IDCompositionRectangleClip_Release(rclip);
        IDCompositionClip_AddRef(clip);
        if (SUCCEEDED(IDCompositionClip_QueryInterface(clip, &IID_IDCompositionRectangleClip, (void **)&rclip)))
        {
            struct dcomp_rectangle_clip *rc = impl_from_IDCompositionRectangleClip(rclip);
            visual->pending.has_clip = TRUE;
            visual->pending.clip.left = rc->left;
            visual->pending.clip.top = rc->top;
            visual->pending.clip.right = rc->right;
            visual->pending.clip.bottom = rc->bottom;
            visual->pending.radius_tl_x = rc->top_left_radius_x;
            visual->pending.radius_tl_y = rc->top_left_radius_y;
            visual->pending.radius_tr_x = rc->top_right_radius_x;
            visual->pending.radius_tr_y = rc->top_right_radius_y;
            visual->pending.radius_bl_x = rc->bottom_left_radius_x;
            visual->pending.radius_bl_y = rc->bottom_left_radius_y;
            visual->pending.radius_br_x = rc->bottom_right_radius_x;
            visual->pending.radius_br_y = rc->bottom_right_radius_y;
            IDCompositionRectangleClip_Release(rclip);
        }
    }
    else
    {
        visual->pending.has_clip = FALSE;
        visual->pending.radius_tl_x = visual->pending.radius_tl_y = 0.0f;
        visual->pending.radius_tr_x = visual->pending.radius_tr_y = 0.0f;
        visual->pending.radius_bl_x = visual->pending.radius_bl_y = 0.0f;
        visual->pending.radius_br_x = visual->pending.radius_br_y = 0.0f;
    }

    if (visual->pending.clip_obj)
        IDCompositionClip_Release(visual->pending.clip_obj);
    visual->pending.clip_obj = clip;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE dcomp_visual_SetClipObject(IDCompositionVisual2 *iface,
        IDCompositionClip *clip)
{
    struct dcomp_device *device = impl_from_IDCompositionVisual2(iface)->device;
    HRESULT hr;

    EnterCriticalSection(&device->cs);
    hr = dcomp_visual_SetClipObject_locked(iface, clip);
    LeaveCriticalSection(&device->cs);
    return hr;
}

static HRESULT STDMETHODCALLTYPE dcomp_visual_SetClip_locked(IDCompositionVisual2 *iface,
        const D2D_RECT_F *rect)
{
    struct dcomp_visual *visual = impl_from_IDCompositionVisual2(iface);

    TRACE("iface %p, rect %p.\n", iface, rect);

    if (rect && (!isfinite(rect->left) || !isfinite(rect->top) || !isfinite(rect->right)
            || !isfinite(rect->bottom) || fabsf(rect->left) > 1048576
            || fabsf(rect->top) > 1048576 || fabsf(rect->right) > 1048576
            || fabsf(rect->bottom) > 1048576)) return E_INVALIDARG;
    if (visual->pending.clip_obj)
    {
        IDCompositionClip_Release(visual->pending.clip_obj);
        visual->pending.clip_obj = NULL;
    }

    visual->pending.radius_tl_x = visual->pending.radius_tl_y = 0.0f;
    visual->pending.radius_tr_x = visual->pending.radius_tr_y = 0.0f;
    visual->pending.radius_bl_x = visual->pending.radius_bl_y = 0.0f;
    visual->pending.radius_br_x = visual->pending.radius_br_y = 0.0f;

    if (rect)
    {
        visual->pending.has_clip = TRUE;
        visual->pending.clip = *rect;
    }
    else
    {
        visual->pending.has_clip = FALSE;
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE dcomp_visual_SetClip(IDCompositionVisual2 *iface,
        const D2D_RECT_F *rect)
{
    struct dcomp_device *device = impl_from_IDCompositionVisual2(iface)->device;
    HRESULT hr;

    EnterCriticalSection(&device->cs);
    hr = dcomp_visual_SetClip_locked(iface, rect);
    LeaveCriticalSection(&device->cs);
    return hr;
}

static HRESULT STDMETHODCALLTYPE dcomp_visual_SetContent_locked(IDCompositionVisual2 *iface,
        IUnknown *content)
{
    struct dcomp_visual *visual = impl_from_IDCompositionVisual2(iface);

    TRACE("iface %p, content %p.\n", iface, content);

    if (content)
    {
        void *dummy;
        if (FAILED(IUnknown_QueryInterface(content, &IID_IDXGISwapChain1, &dummy))
                && FAILED(IUnknown_QueryInterface(content, &IID_IDCompositionSurface, &dummy))
                && FAILED(IUnknown_QueryInterface(content, &IID_IWineDCompSwapChain, &dummy)))
        {
            return E_INVALIDARG;
        }
        IUnknown_Release((IUnknown *)dummy);
    }

    if (content)
        IUnknown_AddRef(content);
    if (visual->pending.content)
        IUnknown_Release(visual->pending.content);

    visual->pending.content = content;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE dcomp_visual_SetContent(IDCompositionVisual2 *iface,
        IUnknown *content)
{
    struct dcomp_device *device = impl_from_IDCompositionVisual2(iface)->device;
    HRESULT hr;

    EnterCriticalSection(&device->cs);
    hr = dcomp_visual_SetContent_locked(iface, content);
    LeaveCriticalSection(&device->cs);
    return hr;
}

static HRESULT STDMETHODCALLTYPE dcomp_visual_AddVisual_locked(IDCompositionVisual2 *iface,
        IDCompositionVisual *visual, BOOL insert_above, IDCompositionVisual *reference_visual)
{
    struct dcomp_visual *parent = impl_from_IDCompositionVisual2(iface);
    struct dcomp_visual *child, *ref = NULL, *cur, **p;

    TRACE("iface %p, visual %p, insert_above %d, reference_visual %p.\n",
            iface, visual, insert_above, reference_visual);

    if (!visual || visual == (IDCompositionVisual *)iface)
        return E_INVALIDARG;

    if ((const void *)visual->lpVtbl != &dcomp_visual_vtbl.base) return E_NOTIMPL;

    child = impl_from_IDCompositionVisual(visual);
    if (child->device != parent->device) return E_INVALIDARG;

    if (child->is_root || child->pending_parent)
        return E_INVALIDARG;

    /* Cycle detection: parent cannot be child or any descendant of child */
    for (cur = parent; cur; cur = cur->pending_parent)
    {
        if (cur == child)
            return E_INVALIDARG;
    }

    if (reference_visual)
    {
        if ((const void *)reference_visual->lpVtbl != &dcomp_visual_vtbl.base) return E_NOTIMPL;
        if (reference_visual == visual)
            return E_INVALIDARG;
        ref = impl_from_IDCompositionVisual(reference_visual);
        p = &parent->pending_children;
        while (*p && *p != ref)
            p = &(*p)->pending_next_sibling;
        if (!*p)
            return E_INVALIDARG;
    }

    child->pending_parent = parent;

    if (!ref)
    {
        if (insert_above)
        {
            child->pending_next_sibling = parent->pending_children;
            parent->pending_children = child;
        }
        else
        {
            p = &parent->pending_children;
            while (*p)
                p = &(*p)->pending_next_sibling;
            *p = child;
            child->pending_next_sibling = NULL;
        }
    }
    else
    {
        p = &parent->pending_children;
        while (*p && *p != ref)
            p = &(*p)->pending_next_sibling;

        if (insert_above)
        {
            child->pending_next_sibling = *p;
            *p = child;
        }
        else
        {
            child->pending_next_sibling = (*p)->pending_next_sibling;
            (*p)->pending_next_sibling = child;
        }
    }

    return S_OK;
}

static HRESULT STDMETHODCALLTYPE dcomp_visual_AddVisual(IDCompositionVisual2 *iface,
        IDCompositionVisual *visual, BOOL insert_above, IDCompositionVisual *reference_visual)
{
    struct dcomp_device *device = impl_from_IDCompositionVisual2(iface)->device;
    HRESULT hr;

    EnterCriticalSection(&device->cs);
    hr = dcomp_visual_AddVisual_locked(iface, visual, insert_above, reference_visual);
    LeaveCriticalSection(&device->cs);
    return hr;
}

static HRESULT STDMETHODCALLTYPE dcomp_visual_RemoveVisual_locked(IDCompositionVisual2 *iface,
        IDCompositionVisual *visual)
{
    struct dcomp_visual *parent = impl_from_IDCompositionVisual2(iface);
    struct dcomp_visual *child, **p;

    TRACE("iface %p, visual %p.\n", iface, visual);

    if (!visual)
        return E_INVALIDARG;

    child = impl_from_IDCompositionVisual(visual);
    p = &parent->pending_children;
    while (*p && *p != child)
        p = &(*p)->pending_next_sibling;

    if (*p)
    {
        *p = child->pending_next_sibling;
        child->pending_parent = NULL;
        child->pending_next_sibling = NULL;
        dcomp_visual_unparented_locked(child);
        return S_OK;
    }

    return E_INVALIDARG;
}

static HRESULT STDMETHODCALLTYPE dcomp_visual_RemoveVisual(IDCompositionVisual2 *iface,
        IDCompositionVisual *visual)
{
    struct dcomp_device *device = impl_from_IDCompositionVisual2(iface)->device;
    HRESULT hr;

    EnterCriticalSection(&device->cs);
    hr = dcomp_visual_RemoveVisual_locked(iface, visual);
    LeaveCriticalSection(&device->cs);
    return hr;
}

static HRESULT STDMETHODCALLTYPE dcomp_visual_RemoveAllVisuals_locked(IDCompositionVisual2 *iface)
{
    struct dcomp_visual *parent = impl_from_IDCompositionVisual2(iface);

    TRACE("iface %p.\n", iface);

    while (parent->pending_children)
    {
        struct dcomp_visual *child = parent->pending_children;
        parent->pending_children = child->pending_next_sibling;
        child->pending_parent = NULL;
        child->pending_next_sibling = NULL;
        dcomp_visual_unparented_locked(child);
    }

    return S_OK;
}

static HRESULT STDMETHODCALLTYPE dcomp_visual_RemoveAllVisuals(IDCompositionVisual2 *iface)
{
    struct dcomp_device *device = impl_from_IDCompositionVisual2(iface)->device;
    HRESULT hr;

    EnterCriticalSection(&device->cs);
    hr = dcomp_visual_RemoveAllVisuals_locked(iface);
    LeaveCriticalSection(&device->cs);
    return hr;
}

static HRESULT STDMETHODCALLTYPE dcomp_visual_SetCompositeMode(IDCompositionVisual2 *iface,
        enum DCOMPOSITION_COMPOSITE_MODE composite_mode)
{
    TRACE("iface %p, composite_mode %d.\n", iface, composite_mode);
    if (composite_mode != DCOMPOSITION_COMPOSITE_MODE_SOURCE_OVER) return E_NOTIMPL;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE dcomp_visual_SetOpacityMode_locked(IDCompositionVisual2 *iface,
        enum DCOMPOSITION_OPACITY_MODE opacity_mode)
{
    struct dcomp_visual *visual = impl_from_IDCompositionVisual2(iface);

    TRACE("iface %p, opacity_mode %d.\n", iface, opacity_mode);

    if (opacity_mode != DCOMPOSITION_OPACITY_MODE_LAYER &&
        opacity_mode != DCOMPOSITION_OPACITY_MODE_MULTIPLY &&
        opacity_mode != DCOMPOSITION_OPACITY_MODE_INHERIT)
    {
        WARN("Invalid opacity mode %d.\n", opacity_mode);
        return E_INVALIDARG;
    }

    visual->pending.opacity_mode = opacity_mode;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE dcomp_visual_SetOpacityMode(IDCompositionVisual2 *iface,
        enum DCOMPOSITION_OPACITY_MODE opacity_mode)
{
    struct dcomp_device *device = impl_from_IDCompositionVisual2(iface)->device;
    HRESULT hr;

    EnterCriticalSection(&device->cs);
    hr = dcomp_visual_SetOpacityMode_locked(iface, opacity_mode);
    LeaveCriticalSection(&device->cs);
    return hr;
}

static HRESULT STDMETHODCALLTYPE dcomp_visual_SetBackFaceVisibility(IDCompositionVisual2 *iface,
        enum DCOMPOSITION_BACKFACE_VISIBILITY visibility)
{
    TRACE("iface %p, visibility %d.\n", iface, visibility);

    if (visibility != DCOMPOSITION_BACKFACE_VISIBILITY_VISIBLE
            && visibility != DCOMPOSITION_BACKFACE_VISIBILITY_HIDDEN
            && visibility != DCOMPOSITION_BACKFACE_VISIBILITY_INHERIT)
        return E_INVALIDARG;

    return S_OK;
}

/*
 * IDCompositionVisualDebug and IDCompositionVisual3: slots 22 to 33 of the visual's vtable. Measured on Windows 11
 * (tests/uwp/alpc/dcomp-sharedqi-probe.cpp in WineExplorer): a visual of the desktop device and a visual opened from a
 * shared visual handle both answer QueryInterface for IDCompositionVisual3 with the visual itself and the same vtable;
 * a target, the device and a surface do not. The overloads take the slots in the order MSVC gives them, the second
 * declaration first, as in IDCompositionVisual. The Windows App Runtime uses SetTransform (object), SetOpacity (value)
 * and QueryInterface for IDCompositionVisual3 on the visual that shows a window's backdrop (WineExplorer BNPAD-5).
 */
static inline IDCompositionVisual2 *dcomp_visual2_from_visual3(IDCompositionVisual3 *iface)
{
    return (IDCompositionVisual2 *)iface;
}

static HRESULT STDMETHODCALLTYPE dcomp_visual_EnableHeatMap(IDCompositionVisual3 *iface, const D2D1_COLOR_F *color)
{
    FIXME("iface %p, color %p stub!\n", iface, color);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE dcomp_visual_DisableHeatMap(IDCompositionVisual3 *iface)
{
    FIXME("iface %p stub!\n", iface);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE dcomp_visual_EnableRedrawRegions(IDCompositionVisual3 *iface)
{
    FIXME("iface %p stub!\n", iface);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE dcomp_visual_DisableRedrawRegions(IDCompositionVisual3 *iface)
{
    FIXME("iface %p stub!\n", iface);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE dcomp_visual_SetDepthMode(IDCompositionVisual3 *iface, enum DCOMPOSITION_DEPTH_MODE mode)
{
    struct dcomp_visual *visual = impl_from_IDCompositionVisual2(dcomp_visual2_from_visual3(iface));

    TRACE("iface %p, mode %d.\n", iface, mode);

    if (mode != DCOMPOSITION_DEPTH_MODE_TREE && mode != DCOMPOSITION_DEPTH_MODE_SPATIAL
            && mode != DCOMPOSITION_DEPTH_MODE_SORTED && mode != DCOMPOSITION_DEPTH_MODE_INHERIT)
        return E_INVALIDARG;

    EnterCriticalSection(&visual->device->cs);
    visual->pending.depth_mode = mode;
    LeaveCriticalSection(&visual->device->cs);
    return S_OK;
}

/* Stores an animation for a float property of the visual; a NULL animation is refused, as for the offsets */
static HRESULT dcomp_visual_set_float_animation(struct dcomp_visual *visual, IDCompositionAnimation **slot,
        IDCompositionAnimation *animation)
{
    struct dcomp_device *device = visual->device;
    HRESULT hr;

    EnterCriticalSection(&device->cs);
    if (SUCCEEDED(hr = dcomp_animation_check_for_property(animation, device)))
    {
        IDCompositionAnimation_AddRef(animation);
        if (*slot) IDCompositionAnimation_Release(*slot);
        *slot = animation;
    }
    LeaveCriticalSection(&device->cs);
    return hr;
}

/* Sets a float property of the visual; the plain value replaces an attached animation */
static void dcomp_visual_set_float(struct dcomp_visual *visual, float *value, IDCompositionAnimation **slot, float v)
{
    EnterCriticalSection(&visual->device->cs);
    *value = v;
    if (*slot)
    {
        IDCompositionAnimation_Release(*slot);
        *slot = NULL;
    }
    LeaveCriticalSection(&visual->device->cs);
}

static HRESULT STDMETHODCALLTYPE dcomp_visual_SetOffsetZAnimation(IDCompositionVisual3 *iface, IDCompositionAnimation *animation)
{
    struct dcomp_visual *visual = impl_from_IDCompositionVisual2(dcomp_visual2_from_visual3(iface));

    TRACE("iface %p, animation %p.\n", iface, animation);
    return dcomp_visual_set_float_animation(visual, &visual->pending.offset_z_animation, animation);
}

static HRESULT STDMETHODCALLTYPE dcomp_visual_SetOffsetZ(IDCompositionVisual3 *iface, float offset_z)
{
    struct dcomp_visual *visual = impl_from_IDCompositionVisual2(dcomp_visual2_from_visual3(iface));

    TRACE("iface %p, offset_z %f.\n", iface, offset_z);
    dcomp_visual_set_float(visual, &visual->pending.offset_z, &visual->pending.offset_z_animation, offset_z);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE dcomp_visual_SetOpacityAnimation(IDCompositionVisual3 *iface, IDCompositionAnimation *animation)
{
    struct dcomp_visual *visual = impl_from_IDCompositionVisual2(dcomp_visual2_from_visual3(iface));

    TRACE("iface %p, animation %p.\n", iface, animation);
    return dcomp_visual_set_float_animation(visual, &visual->pending.visual_opacity_animation, animation);
}

static HRESULT STDMETHODCALLTYPE dcomp_visual_SetOpacity(IDCompositionVisual3 *iface, float opacity)
{
    struct dcomp_visual *visual = impl_from_IDCompositionVisual2(dcomp_visual2_from_visual3(iface));

    TRACE("iface %p, opacity %f.\n", iface, opacity);
    dcomp_visual_set_float(visual, &visual->pending.visual_opacity, &visual->pending.visual_opacity_animation, opacity);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE dcomp_visual_SetTransform3DObject(IDCompositionVisual3 *iface, IDCompositionTransform3D *transform)
{
    struct dcomp_visual *visual = impl_from_IDCompositionVisual2(dcomp_visual2_from_visual3(iface));
    IDCompositionTransform3D *old;

    TRACE("iface %p, transform %p.\n", iface, transform);

    if (transform) IDCompositionTransform3D_AddRef(transform);
    EnterCriticalSection(&visual->device->cs);
    old = visual->pending.transform_3d;
    visual->pending.transform_3d = transform;
    visual->pending.has_transform_3d = FALSE;
    LeaveCriticalSection(&visual->device->cs);
    if (old) IDCompositionTransform3D_Release(old);
    if (transform)
    {
        static LONG once;
        if (!InterlockedExchange(&once, 1)) FIXME("3D transforms are not drawn.\n");
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE dcomp_visual_SetTransform3D(IDCompositionVisual3 *iface, const D2D_MATRIX_4X4_F *matrix)
{
    struct dcomp_visual *visual = impl_from_IDCompositionVisual2(dcomp_visual2_from_visual3(iface));
    IDCompositionTransform3D *old;

    TRACE("iface %p, matrix %p.\n", iface, matrix);

    if (!matrix) return E_INVALIDARG;
    EnterCriticalSection(&visual->device->cs);
    old = visual->pending.transform_3d;
    visual->pending.transform_3d = NULL;
    visual->pending.transform_3d_matrix = *matrix;
    visual->pending.has_transform_3d = TRUE;
    LeaveCriticalSection(&visual->device->cs);
    if (old) IDCompositionTransform3D_Release(old);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE dcomp_visual_SetVisible(IDCompositionVisual3 *iface, BOOL visible)
{
    struct dcomp_visual *visual = impl_from_IDCompositionVisual2(dcomp_visual2_from_visual3(iface));

    TRACE("iface %p, visible %d.\n", iface, visible);

    EnterCriticalSection(&visual->device->cs);
    visual->pending.hidden = !visible;
    LeaveCriticalSection(&visual->device->cs);
    return S_OK;
}

#ifdef __x86_64__
/* Slot 36, measured on 64-bit Windows 11 (wintrace dcomp.dll!visual[36] in Notepad, menus opened): the framework of the
 * Windows App SDK calls it on the visual that shows a popup's backdrop, after SetTransform and SetOpacity, and it returns 0.
 * On Windows its first two arguments are a pointer into the caller's image and a pointer to the stack, which holds the visual
 * after the call; on Wine the caller passes NULL for both. Failing it makes the framework drop the popup, so this semi-stub
 * succeeds and writes nothing. */
static HRESULT STDMETHODCALLTYPE dcomp_visual_private_method36(IDCompositionVisual2 *iface, void *arg1, void *arg2, void *arg3)
{
    FIXME("iface %p, visual private method 36: %p, %p, %p semi-stub\n", iface, arg1, arg2, arg3);
    return S_OK;
}

/* Slot 37, measured the same way: the framework calls it right after slot 36, about ten times for each popup it opens, with
 * a pointer to memory that holds zero; it returns 0 and changes nothing the trace can see. */
static HRESULT STDMETHODCALLTYPE dcomp_visual_private_method37(IDCompositionVisual2 *iface, void *arg1, void *arg2, void *arg3)
{
    TRACE("iface %p, visual private method 37: %p, %p, %p semi-stub\n", iface, arg1, arg2, arg3);
    return S_OK;
}
#endif

static const struct dcomp_visual_ext_vtbl dcomp_visual_vtbl =
{
{
    dcomp_visual_QueryInterface,
    dcomp_visual_AddRef,
    dcomp_visual_Release,
    dcomp_visual_SetOffsetXAnimation,
    dcomp_visual_SetOffsetX,
    dcomp_visual_SetOffsetYAnimation,
    dcomp_visual_SetOffsetY,
    dcomp_visual_SetTransformObject,
    dcomp_visual_SetTransform,
    dcomp_visual_SetTransformParent,
    dcomp_visual_SetEffect,
    dcomp_visual_SetBitmapInterpolationMode,
    dcomp_visual_SetBorderMode,
    dcomp_visual_SetClipObject,
    dcomp_visual_SetClip,
    dcomp_visual_SetContent,
    dcomp_visual_AddVisual,
    dcomp_visual_RemoveVisual,
    dcomp_visual_RemoveAllVisuals,
    dcomp_visual_SetCompositeMode,
    dcomp_visual_SetOpacityMode,
    dcomp_visual_SetBackFaceVisibility,
},
{
    /* IDCompositionVisualDebug */
    dcomp_visual_EnableHeatMap,
    dcomp_visual_DisableHeatMap,
    dcomp_visual_EnableRedrawRegions,
    dcomp_visual_DisableRedrawRegions,
    /* IDCompositionVisual3 */
    dcomp_visual_SetDepthMode,
    dcomp_visual_SetOffsetZAnimation,
    dcomp_visual_SetOffsetZ,
    dcomp_visual_SetOpacityAnimation,
    dcomp_visual_SetOpacity,
    dcomp_visual_SetTransform3DObject,
    dcomp_visual_SetTransform3D,
    dcomp_visual_SetVisible,
    /* private */
    dcomp_visual_private_unimplemented34,
#ifdef __x86_64__
    dcomp_visual_private_method35,
    dcomp_visual_private_method36,
    dcomp_visual_private_method37,
#else
    dcomp_visual_private_unimplemented35,
    dcomp_visual_private_unimplemented36,
    dcomp_visual_private_unimplemented37,
#endif
    dcomp_visual_private_unimplemented38,
    dcomp_visual_private_unimplemented39,
    dcomp_visual_private_method40,
    dcomp_visual_private_method41,
    dcomp_visual_private_unimplemented42,
    dcomp_visual_private_unimplemented43,
    dcomp_visual_private_unimplemented44,
    dcomp_visual_private_unimplemented45,
    dcomp_visual_private_unimplemented46,
    dcomp_visual_private_unimplemented47,
    dcomp_visual_private_unimplemented48,
    dcomp_visual_private_unimplemented49,
    dcomp_visual_private_unimplemented50,
    dcomp_visual_private_unimplemented51,
    dcomp_visual_private_unimplemented52,
    dcomp_visual_private_unimplemented53,
    dcomp_visual_private_unimplemented54,
    dcomp_visual_private_unimplemented55,
    dcomp_visual_private_unimplemented56,
    dcomp_visual_private_unimplemented57,
    dcomp_visual_private_unimplemented58,
    dcomp_visual_private_unimplemented59,
    dcomp_visual_private_unimplemented60,
    dcomp_visual_private_unimplemented61,
    dcomp_visual_private_unimplemented62,
    dcomp_visual_private_unimplemented63,
},
};

static HRESULT dcomp_visual_create(struct dcomp_device *device, struct dcomp_visual **out)
{
    struct dcomp_visual *visual;

    if (!out)
        return E_INVALIDARG;

    if (!(visual = calloc(1, sizeof(*visual))))
        return E_OUTOFMEMORY;

    visual->IDCompositionVisual2_iface.lpVtbl = &dcomp_visual_vtbl.base;
    visual->refcount = 1;
    visual->device = device;
    IDCompositionDevice_AddRef(&device->IDCompositionDevice_iface);
    visual->pending.opacity = 1.0f;
    visual->active.opacity = 1.0f;
    visual->pending.opacity_mode = DCOMPOSITION_OPACITY_MODE_INHERIT;
    visual->active.opacity_mode = DCOMPOSITION_OPACITY_MODE_INHERIT;
    visual->pending.interpolation_mode = DCOMPOSITION_BITMAP_INTERPOLATION_MODE_INHERIT;
    visual->active.interpolation_mode = DCOMPOSITION_BITMAP_INTERPOLATION_MODE_INHERIT;
    visual->pending.border_mode = visual->active.border_mode = DCOMPOSITION_BORDER_MODE_INHERIT;
    visual->pending.visual_opacity = visual->active.visual_opacity = 1.0f;
    visual->pending.depth_mode = visual->active.depth_mode = DCOMPOSITION_DEPTH_MODE_INHERIT;

    *out = visual;
    return S_OK;
}

/* =====================================================================
 * IDCompositionTarget
 * ===================================================================== */

static HRESULT STDMETHODCALLTYPE dcomp_target_QueryInterface(IDCompositionTarget *iface,
        REFIID iid, void **out)
{
    struct dcomp_target *target = impl_from_IDCompositionTarget(iface);

    TRACE("iface %p, iid %s, out %p.\n", iface, debugstr_guid(iid), out);

    if (!out)
        return E_POINTER;

    if (IsEqualGUID(iid, &IID_IUnknown) ||
        IsEqualGUID(iid, &IID_IDCompositionTarget))
    {
        *out = &target->IDCompositionTarget_iface;
        IDCompositionTarget_AddRef(iface);
        return S_OK;
    }

    WARN("Unsupported interface %s.\n", debugstr_guid(iid));
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE dcomp_target_AddRef(IDCompositionTarget *iface)
{
    struct dcomp_target *target = impl_from_IDCompositionTarget(iface);
    ULONG refcount = InterlockedIncrement(&target->refcount);

    TRACE("iface %p, refcount %lu.\n", iface, refcount);
    return refcount;
}

static void dcomp_portal_target_unlink(struct dcomp_target *target);
static void dcomp_target_release_shown(struct dcomp_target *target);

static ULONG STDMETHODCALLTYPE dcomp_target_Release(IDCompositionTarget *iface)
{
    struct dcomp_target *target = impl_from_IDCompositionTarget(iface);
    ULONG refcount = InterlockedDecrement(&target->refcount);

    TRACE("iface %p, refcount %lu.\n", iface, refcount);

    if (!refcount)
    {
        struct dcomp_device *device = target->device;
        EnterCriticalSection(&device->cs);
        if (target->active_root) dcomp_visual_unbind_tree(target->active_root);
        dcomp_target_release_aux_producer(target);
        if (target->pending_root)
        {
            target->pending_root->is_root = FALSE;
            IDCompositionVisual2_Release(&target->pending_root->IDCompositionVisual2_iface);
        }
        if (target->active_root)
            IDCompositionVisual2_Release(&target->active_root->IDCompositionVisual2_iface);

        list_remove(&target->entry);
        LeaveCriticalSection(&device->cs);

        if (target->share) dcomp_portal_target_unlink(target);
        dcomp_target_release_shown(target);
        /* the window no longer shows the sink (only if it is still the one this target published) */
        if (target->shown_sink && GetPropW(target->hwnd, WINE_DCOMP_INPUT_SINK_PROP) == target->shown_sink)
            dcomp_publish_input_sink(target->hwnd, NULL);

        AcquireSRWLockExclusive(&target_registration_lock);
        if (GetPropW(target->hwnd, target->topmost ? WINE_DCOMP_UNDERLAY_TOP_PROP
                : WINE_DCOMP_UNDERLAY_BOTTOM_PROP) == (HANDLE)1)
            RemovePropW(target->hwnd, target->topmost ? WINE_DCOMP_UNDERLAY_TOP_PROP
                    : WINE_DCOMP_UNDERLAY_BOTTOM_PROP);
        if (!GetPropW(target->hwnd, WINE_DCOMP_UNDERLAY_TOP_PROP)
                && !GetPropW(target->hwnd, WINE_DCOMP_UNDERLAY_BOTTOM_PROP))
            RemovePropW(target->hwnd, WINE_DCOMP_UNDERLAY_PROP);
        ReleaseSRWLockExclusive(&target_registration_lock);
        free(target);
        IDCompositionDevice_Release(&device->IDCompositionDevice_iface);
    }

    return refcount;
}

static HRESULT STDMETHODCALLTYPE dcomp_target_SetRoot_locked(IDCompositionTarget *iface,
        IDCompositionVisual *visual)
{
    struct dcomp_target *target = impl_from_IDCompositionTarget(iface);
    struct dcomp_visual *new_root = NULL;

    TRACE("iface %p, visual %p.\n", iface, visual);

    if (visual)
    {
        if ((const void *)visual->lpVtbl != &dcomp_visual_vtbl.base) return E_NOTIMPL;
        new_root = impl_from_IDCompositionVisual(visual);
        if (new_root->device != target->device) return E_INVALIDARG;
        if (new_root->is_root) return E_INVALIDARG;
        new_root->is_root = TRUE;
        IDCompositionVisual2_AddRef(&new_root->IDCompositionVisual2_iface);
    }

    if (target->pending_root)
    {
        target->pending_root->is_root = FALSE;
        IDCompositionVisual2_Release(&target->pending_root->IDCompositionVisual2_iface);
    }

    target->pending_root = new_root;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE dcomp_target_SetRoot(IDCompositionTarget *iface,
        IDCompositionVisual *visual)
{
    struct dcomp_device *device = impl_from_IDCompositionTarget(iface)->device;
    HRESULT hr;

    EnterCriticalSection(&device->cs);
    hr = dcomp_target_SetRoot_locked(iface, visual);
    LeaveCriticalSection(&device->cs);
    return hr;
}

static const struct IDCompositionTargetVtbl dcomp_target_vtbl =
{
    dcomp_target_QueryInterface,
    dcomp_target_AddRef,
    dcomp_target_Release,
    dcomp_target_SetRoot,
};

static BOOL CALLBACK foreign_child_proc(HWND child, LPARAM param)
{
    DWORD pid = 0;

    GetWindowThreadProcessId(child, &pid);
    if (pid == GetCurrentProcessId()) return TRUE;
    *(BOOL *)param = TRUE;
    return FALSE;
}

/* whether a window has a descendant window of another process */
static BOOL has_foreign_child(HWND hwnd)
{
    BOOL found = FALSE;

    EnumChildWindows(hwnd, foreign_child_proc, (LPARAM)&found);
    return found;
}

static HRESULT dcomp_target_create(struct dcomp_device *device, HWND hwnd, BOOL topmost,
        struct dcomp_target **out)
{
    struct dcomp_target *target;
    const WCHAR *property = topmost ? WINE_DCOMP_UNDERLAY_TOP_PROP : WINE_DCOMP_UNDERLAY_BOTTOM_PROP;
    DWORD process;

    if (!hwnd || hwnd == GetDesktopWindow() || !out) return E_INVALIDARG;
    if (!GetWindowThreadProcessId(hwnd, &process)) return E_INVALIDARG;
    if (process != GetCurrentProcessId()) return E_ACCESSDENIED;

    if (!(target = calloc(1, sizeof(*target))))
        return E_OUTOFMEMORY;

    AcquireSRWLockExclusive(&target_registration_lock);
    if (GetPropW(hwnd, property))
    {
        ReleaseSRWLockExclusive(&target_registration_lock);
        free(target);
        return DCOMPOSITION_ERROR_WINDOW_ALREADY_COMPOSED;
    }
    if (!SetPropW(hwnd, property, (HANDLE)1))
    {
        HRESULT hr = HRESULT_FROM_WIN32(GetLastError());
        ReleaseSRWLockExclusive(&target_registration_lock);
        free(target);
        return FAILED(hr) ? hr : E_FAIL;
    }
    if (!GetPropW(hwnd, WINE_DCOMP_UNDERLAY_PROP)
            && !SetPropW(hwnd, WINE_DCOMP_UNDERLAY_PROP, (HANDLE)1))
    {
        RemovePropW(hwnd, property);
        ReleaseSRWLockExclusive(&target_registration_lock);
        free(target);
        return E_OUTOFMEMORY;
    }
    ReleaseSRWLockExclusive(&target_registration_lock);

    /* A top-level window without a redirection bitmap shows only its composition content, transparent where the
     * content is: make it a sheet of glass, as WineExplorer's DwmAlpha gate in dwmapi allows (P7b). */
    if ((GetWindowLongW(hwnd, GWL_EXSTYLE) & WS_EX_NOREDIRECTIONBITMAP) && !(GetWindowLongW(hwnd, GWL_STYLE) & WS_CHILD))
    {
        static const MARGINS sheet = { -1, -1, -1, -1 };
        HRESULT (WINAPI *extend_frame)(HWND, const MARGINS *);
        HMODULE dwmapi;

        if ((dwmapi = LoadLibraryW(L"dwmapi.dll")))
        {
            if ((extend_frame = (void *)GetProcAddress(dwmapi, "DwmExtendFrameIntoClientArea")))
                extend_frame(hwnd, &sheet);
            FreeLibrary(dwmapi);
        }
        /* Where nothing blends its alpha, wined3d gives the sheet a region from its first frame; until then its window
         * surface (white) would show where Windows shows nothing: an empty region hides it (BNPAD-4). A region the
         * application set stays. Only on a window that is its own root with no child of another process: an empty
         * region would leave such a child an empty visible region after later regions (see wined3d's shape). */
        if (GetPropW(hwnd, L"__wine_dwm_sheet") && !GetPropW(hwnd, L"__wine_dwm_alpha")
                && !GetPropW(hwnd, WINE_DCOMP_UNSHAPED_PROP) && GetAncestor(hwnd, GA_ROOT) == hwnd
                && !has_foreign_child(hwnd))
        {
            HRGN current = CreateRectRgn(0, 0, 0, 0), empty;

            if (current && GetWindowRgn(hwnd, current) == ERROR && SetPropW(hwnd, WINE_DCOMP_UNSHAPED_PROP, (HANDLE)1))
            {
                if (!(empty = CreateRectRgn(0, 0, 0, 0)) || !SetWindowRgn(hwnd, empty, FALSE))
                {
                    if (empty) DeleteObject(empty);
                    RemovePropW(hwnd, WINE_DCOMP_UNSHAPED_PROP);
                }
            }
            if (current) DeleteObject(current);
        }
    }

    target->IDCompositionTarget_iface.lpVtbl = &dcomp_target_vtbl;
    target->refcount = 1;
    target->device = device;
    IDCompositionDevice_AddRef(&device->IDCompositionDevice_iface);
    target->hwnd = hwnd;
    target->topmost = topmost;

    EnterCriticalSection(&device->cs);
    list_add_tail(&device->targets, &target->entry);
    LeaveCriticalSection(&device->cs);

    *out = target;
    return S_OK;
}

/* =====================================================================
 * IDCompositionDevice Traversal and Commit
 * ===================================================================== */

/* the content no longer shows in a target: revoke its swapchain's scene */
static void dcomp_unbind_content(IUnknown *content)
{
    IWineDCompSwapChain *binding;

    if (!content || FAILED(IUnknown_QueryInterface(content, &IID_IWineDCompSwapChain, (void **)&binding)))
        return;
    IWineDCompSwapChain_set_target_scene(binding, NULL, NULL);
    IWineDCompSwapChain_Release(binding);
}

static void dcomp_visual_unbind_tree(struct dcomp_visual *visual)
{
    struct dcomp_visual *child;

    if (!visual) return;
    dcomp_unbind_content(visual->active.content);
    for (child = visual->active_children; child; child = child->active_next_sibling)
        dcomp_visual_unbind_tree(child);
}

static void dcomp_visual_apply_commit(struct dcomp_visual *visual, LONGLONG now_100ns)
{
    struct dcomp_visual *child, **p;

    if (!visual) return;

    /* Detach while the old active content still owns its COM reference. */
    if (visual->active.content != visual->pending.content)
        dcomp_unbind_content(visual->active.content);
    /* Apply visual state: pending -> active */
    dcomp_visual_state_copy(&visual->active, &visual->pending);

    /* Sample attached offset animations once at the commit reference time so
     * the retained-scene renderer uses the plain floats unchanged. */
    if (visual->active.offset_x_animation)
    {
        struct dcomp_animation *anim = impl_from_IDCompositionAnimation(visual->active.offset_x_animation);
        double elapsed = (now_100ns - anim->begin_time.QuadPart) / 10000000.0;
        visual->active.offset_x = dcomp_animation_value_at(anim, elapsed);
    }
    if (visual->active.offset_y_animation)
    {
        struct dcomp_animation *anim = impl_from_IDCompositionAnimation(visual->active.offset_y_animation);
        double elapsed = (now_100ns - anim->begin_time.QuadPart) / 10000000.0;
        visual->active.offset_y = dcomp_animation_value_at(anim, elapsed);
    }

    /* Dynamically evaluate attached clip_obj and effect */
    if (visual->active.clip_obj)
    {
        IDCompositionRectangleClip *rclip = NULL;
        if (SUCCEEDED(IDCompositionClip_QueryInterface(visual->active.clip_obj,
                &IID_IDCompositionRectangleClip, (void **)&rclip)))
        {
            struct dcomp_rectangle_clip *rc = impl_from_IDCompositionRectangleClip(rclip);
            dcomp_rectangle_clip_sample(rc, now_100ns, &visual->active);
            IDCompositionRectangleClip_Release(rclip);
        }
    }
    if (visual->active.effect)
    {
        IDCompositionEffectGroup *egroup = NULL;
        if (SUCCEEDED(IDCompositionEffect_QueryInterface(visual->active.effect,
                &IID_IDCompositionEffectGroup, (void **)&egroup)))
        {
            struct dcomp_effect_group *eg = impl_from_IDCompositionEffectGroup(egroup);
            visual->active.opacity = dcomp_effect_group_sample_opacity(eg, now_100ns);
            IDCompositionEffectGroup_Release(egroup);
        }
    }

    /* Release old active children list */
    while (visual->active_children)
    {
        struct dcomp_visual *old_child = visual->active_children;
        visual->active_children = old_child->active_next_sibling;
        old_child->active_parent = NULL;
        old_child->active_next_sibling = NULL;
        if (!old_child->pending_parent)
            dcomp_visual_unbind_tree(old_child);
        IDCompositionVisual2_Release(&old_child->IDCompositionVisual2_iface);
    }

    /* Build new active children list matching pending_children */
    p = &visual->active_children;
    for (child = visual->pending_children; child; child = child->pending_next_sibling)
    {
        IDCompositionVisual2_AddRef(&child->IDCompositionVisual2_iface);
        child->active_parent = visual;
        child->active_next_sibling = NULL;
        *p = child;
        p = &child->active_next_sibling;

        dcomp_visual_apply_commit(child, now_100ns);
    }
}

/* active: the committed state and children of the visual (a redraw of committed scenes), else the pending ones */
static HRESULT dcomp_validate_pending(struct dcomp_visual *visual, unsigned int *contents,
        unsigned int *visuals, struct dcomp_visual **seen, IUnknown **content_device, enum DCOMPOSITION_OPACITY_MODE parent_mode,
        const D2D_MATRIX_3X2_F *parent_mat, unsigned int depth, LONGLONG now_100ns, BOOL active)
{
    const struct dcomp_visual_state *state;
    struct dcomp_visual *child;
    IWineDCompSwapChain *binding;
    D2D_MATRIX_3X2_F loc_mat, cur_mat;
    HRESULT hr;
    enum DCOMPOSITION_OPACITY_MODE mode;
    unsigned int i;

    if (!visual) return S_OK;
    if (depth > WINE_DCOMP_MAX_LAYERS || *visuals == WINE_DCOMP_MAX_LAYERS) return E_INVALIDARG;
    for (i = 0; i < *visuals; ++i) if (seen[i] == visual) return E_NOTIMPL;
    seen[(*visuals)++] = visual;
    state = active ? &visual->active : &visual->pending;
    mode = state->opacity_mode == DCOMPOSITION_OPACITY_MODE_INHERIT
            ? parent_mode : state->opacity_mode;

    if (state->transform_obj)
        dcomp_transform_matrix(impl_from_IDCompositionTransform(state->transform_obj), now_100ns, &loc_mat);
    else if (state->has_transform)
        loc_mat = state->transform;
    else
        loc_mat = (D2D_MATRIX_3X2_F){1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f};

    loc_mat._31 += state->offset_x;
    loc_mat._32 += state->offset_y;

    cur_mat._11 = loc_mat._11 * parent_mat->_11 + loc_mat._12 * parent_mat->_21;
    cur_mat._12 = loc_mat._11 * parent_mat->_12 + loc_mat._12 * parent_mat->_22;
    cur_mat._21 = loc_mat._21 * parent_mat->_11 + loc_mat._22 * parent_mat->_21;
    cur_mat._22 = loc_mat._21 * parent_mat->_12 + loc_mat._22 * parent_mat->_22;
    cur_mat._31 = loc_mat._31 * parent_mat->_11 + loc_mat._32 * parent_mat->_21 + parent_mat->_31;
    cur_mat._32 = loc_mat._31 * parent_mat->_12 + loc_mat._32 * parent_mat->_22 + parent_mat->_32;

    if (!isfinite(cur_mat._11) || !isfinite(cur_mat._12) ||
        !isfinite(cur_mat._21) || !isfinite(cur_mat._22) ||
        !isfinite(cur_mat._31) || !isfinite(cur_mat._32))
        return E_INVALIDARG;


    if (state->content)
    {
        IDCompositionSurface *surface;
        if (++*contents > WINE_DCOMP_MAX_CONTENTS) return E_NOTIMPL;
        if (SUCCEEDED(IUnknown_QueryInterface(state->content,
                &IID_IDCompositionSurface, (void **)&surface)))
        {
            struct dcomp_surface *impl = impl_from_IDCompositionSurface(surface);
            IDCompositionSurface_Release(surface);
            /* Only B8G8R8A8 and R8G8B8A8 are composed; R16G16B16A16_FLOAT
             * stays rejected with E_NOTIMPL. */
            if (impl->pixel_format != DXGI_FORMAT_B8G8R8A8_UNORM
                    && impl->pixel_format != DXGI_FORMAT_R8G8B8A8_UNORM)
                return E_NOTIMPL;
        }
        else
        {
            IDXGISwapChain1 *swapchain;
            IUnknown *device;
            DXGI_SWAP_CHAIN_DESC1 desc;
            if (FAILED(hr = IUnknown_QueryInterface(state->content,
                    &IID_IWineDCompSwapChain, (void **)&binding))) return E_NOTIMPL;
            IWineDCompSwapChain_Release(binding);
            if (FAILED(IUnknown_QueryInterface(state->content, &IID_IDXGISwapChain1,
                    (void **)&swapchain))) return E_NOTIMPL;
            hr = IDXGISwapChain1_GetDesc1(swapchain, &desc);
            if (SUCCEEDED(hr))
            {
                hr = IDXGISwapChain1_GetDevice(swapchain, &IID_IUnknown, (void **)&device);
                if (SUCCEEDED(hr))
                {
                    if (!*content_device) *content_device = device;
                    else
                    {
                        if (*content_device != device) hr = E_NOTIMPL;
                        IUnknown_Release(device);
                    }
                }
            }
            IDXGISwapChain1_Release(swapchain);
            if (FAILED(hr)) return hr;
            if (desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM && desc.Format != DXGI_FORMAT_R8G8B8A8_UNORM)
                return E_NOTIMPL;
            if (desc.AlphaMode != DXGI_ALPHA_MODE_PREMULTIPLIED && desc.AlphaMode != DXGI_ALPHA_MODE_IGNORE)
                return E_NOTIMPL;
        }
    }

    /* A portal shown in a shared visual is a published snapshot: it is not validated here (it fits the scene or is left out
     * when the scene is collected, dcomp_collect_share). */
    for (child = active ? visual->active_children : visual->pending_children; child;
            child = active ? child->active_next_sibling : child->pending_next_sibling)
        if (FAILED(hr = dcomp_validate_pending(child, contents, visuals, seen, content_device, mode, &cur_mat, depth + 1,
                now_100ns, active)))
            return hr;

    return S_OK;
}

struct dcomp_collect_context
{
    struct dcomp_target *target;
    struct wine_dcomp_target_scene scene;
    BOOL active;     /* collect the committed state and children (a redraw, a portal snapshot) */
    BOOL overflow;   /* more layers than a scene holds */
    BOOL building;   /* a portal snapshot: a nested snapshot is cut at the layer limit instead of left out */
    BOOL from_portal[WINE_DCOMP_MAX_LAYERS];   /* the layer was copied from a portal snapshot */
    /* the portal snapshots the scene shows (references) */
    struct dcomp_portal_snapshot *snapshots[WINE_DCOMP_MAX_LAYERS];
    unsigned int snapshot_count;
    /* the input sinks of the visuals collected, directly or through a portal snapshot */
    HANDLE sinks[DCOMP_MAX_INPUT_SINKS];
    unsigned int sink_count;
};

static void dcomp_collect_add_sink(struct dcomp_collect_context *ctx, HANDLE sink)
{
    unsigned int i;

    for (i = 0; i < ctx->sink_count; ++i) if (ctx->sinks[i] == sink) return;
    if (ctx->sink_count < DCOMP_MAX_INPUT_SINKS) ctx->sinks[ctx->sink_count++] = sink;
}

static void dcomp_collect_share(struct dcomp_visual *visual, const D2D_MATRIX_3X2_F *matrix,
        struct dcomp_collect_context *ctx);

static void dcomp_collect_children(struct dcomp_visual *child,
        const D2D_MATRIX_3X2_F *parent, float opacity, enum DCOMPOSITION_OPACITY_MODE mode,
        enum DCOMPOSITION_BITMAP_INTERPOLATION_MODE interpolation,
        enum DCOMPOSITION_BORDER_MODE border,
        LONGLONG now_100ns,
        struct dcomp_collect_context *ctx);

static void dcomp_collect_pending(struct dcomp_visual *visual,
        const D2D_MATRIX_3X2_F *parent, float opacity, enum DCOMPOSITION_OPACITY_MODE mode,
        enum DCOMPOSITION_BITMAP_INTERPOLATION_MODE interpolation,
        enum DCOMPOSITION_BORDER_MODE border,
        LONGLONG now_100ns,
        struct dcomp_collect_context *ctx)
{
    struct dcomp_visual_state state = ctx->active ? visual->active : visual->pending;
    D2D_MATRIX_3X2_F local = {1,0,0,1,0,0}, matrix;
    struct wine_dcomp_layer_desc *layer;
    IDXGISwapChain1 *sc;
    DXGI_SWAP_CHAIN_DESC1 desc;

    if (ctx->scene.layer_count >= WINE_DCOMP_MAX_LAYERS)
    {
        ctx->overflow = TRUE;
        return;
    }
    /* IDCompositionVisual3::SetVisible(FALSE) hides the visual with its content, its children and what it shares */
    if (state.hidden) return;
    if (visual->input_sink) dcomp_collect_add_sink(ctx, visual->input_sink);

    if (state.clip_obj)
    {
        struct dcomp_rectangle_clip *clip = impl_from_IDCompositionRectangleClip(
                (IDCompositionRectangleClip *)state.clip_obj);
        dcomp_rectangle_clip_sample(clip, now_100ns, &state);
    }
    /* Sample attached offset animations once at the commit reference time. */
    if (state.offset_x_animation)
    {
        struct dcomp_animation *anim = impl_from_IDCompositionAnimation(state.offset_x_animation);
        double elapsed = (now_100ns - anim->begin_time.QuadPart) / 10000000.0;
        state.offset_x = dcomp_animation_value_at(anim, elapsed);
    }
    if (state.offset_y_animation)
    {
        struct dcomp_animation *anim = impl_from_IDCompositionAnimation(state.offset_y_animation);
        double elapsed = (now_100ns - anim->begin_time.QuadPart) / 10000000.0;
        state.offset_y = dcomp_animation_value_at(anim, elapsed);
    }
    if (state.effect)
        state.opacity = dcomp_effect_group_sample_opacity(
                impl_from_IDCompositionEffectGroup((IDCompositionEffectGroup *)state.effect), now_100ns);
    state.opacity *= dcomp_sample_animation(state.visual_opacity_animation, state.visual_opacity, now_100ns);
    if (state.transform_obj)
        dcomp_transform_matrix(impl_from_IDCompositionTransform(state.transform_obj), now_100ns, &local);
    else if (state.has_transform)
        local = state.transform;
    local._31 += state.offset_x;
    local._32 += state.offset_y;
    matrix._11 = local._11 * parent->_11 + local._12 * parent->_21;
    matrix._12 = local._11 * parent->_12 + local._12 * parent->_22;
    matrix._21 = local._21 * parent->_11 + local._22 * parent->_21;
    matrix._22 = local._21 * parent->_12 + local._22 * parent->_22;
    matrix._31 = local._31 * parent->_11 + local._32 * parent->_21 + parent->_31;
    matrix._32 = local._31 * parent->_12 + local._32 * parent->_22 + parent->_32;
    if (state.opacity_mode != DCOMPOSITION_OPACITY_MODE_INHERIT) mode = state.opacity_mode;
    if (state.interpolation_mode != DCOMPOSITION_BITMAP_INTERPOLATION_MODE_INHERIT)
        interpolation = state.interpolation_mode;
    if (state.border_mode != DCOMPOSITION_BORDER_MODE_INHERIT) border = state.border_mode;

    /* Children are listed front to back; content is behind all children. */
    {
        layer = &ctx->scene.layers[ctx->scene.layer_count++];
        layer->content = state.content;
        layer->has_transform = TRUE;
        layer->m11 = matrix._11; layer->m12 = matrix._12;
        layer->m21 = matrix._21; layer->m22 = matrix._22;
        layer->m31 = matrix._31; layer->m32 = matrix._32;
        if (state.content)
        {
            IDCompositionSurface *surface;
            if (SUCCEEDED(IUnknown_QueryInterface(state.content, &IID_IDCompositionSurface, (void **)&surface)))
            {
                struct dcomp_surface *impl = impl_from_IDCompositionSurface(surface);
                layer->width = impl->width;
                layer->height = impl->height;
                layer->ignore_alpha = impl->alpha_mode == DXGI_ALPHA_MODE_IGNORE;
                IDCompositionSurface_Release(surface);
            }
            else if (SUCCEEDED(IUnknown_QueryInterface(state.content, &IID_IDXGISwapChain1, (void **)&sc)))
            {
                if (SUCCEEDED(IDXGISwapChain1_GetDesc1(sc, &desc)))
                {
                    layer->width = desc.Width;
                    layer->height = desc.Height;
                    layer->ignore_alpha = desc.AlphaMode == DXGI_ALPHA_MODE_IGNORE;
                }
                IDXGISwapChain1_Release(sc);
            }
        }
        layer->has_clip = state.has_clip;
        layer->clip_rect = (struct wine_dcomp_clip_rect){state.clip.left, state.clip.top,
                state.clip.right, state.clip.bottom};
        layer->radius_tl_x = state.radius_tl_x; layer->radius_tl_y = state.radius_tl_y;
        layer->radius_tr_x = state.radius_tr_x; layer->radius_tr_y = state.radius_tr_y;
        layer->radius_bl_x = state.radius_bl_x; layer->radius_bl_y = state.radius_bl_y;
        layer->radius_br_x = state.radius_br_x; layer->radius_br_y = state.radius_br_y;
        layer->opacity = state.opacity;
        layer->opacity_mode = mode;
        layer->interpolation_mode = interpolation;
        layer->soft_border = border == DCOMPOSITION_BORDER_MODE_SOFT;
    }
    /* A shared visual shows the snapshot its portal published, in front of its own content and behind its children. */
    if (visual->share) dcomp_collect_share(visual, &matrix, ctx);
    dcomp_collect_children(ctx->active ? visual->active_children : visual->pending_children, &matrix, opacity, mode,
            interpolation, border, now_100ns, ctx);
    layer->subtree_end = ctx->scene.layer_count;
}

static void dcomp_collect_children(struct dcomp_visual *child,
        const D2D_MATRIX_3X2_F *parent, float opacity, enum DCOMPOSITION_OPACITY_MODE mode,
        enum DCOMPOSITION_BITMAP_INTERPOLATION_MODE interpolation,
        enum DCOMPOSITION_BORDER_MODE border,
        LONGLONG now_100ns,
        struct dcomp_collect_context *ctx)
{
    if (!child) return;
    dcomp_collect_children(ctx->active ? child->active_next_sibling : child->pending_next_sibling, parent, opacity, mode,
            interpolation, border, now_100ns, ctx);
    dcomp_collect_pending(child, parent, opacity, mode, interpolation, border, now_100ns, ctx);
}

static HRESULT dcomp_retain_active_tree(struct dcomp_visual *visual, struct dcomp_visual **nodes, unsigned int *count)
{
    struct dcomp_visual *child;
    unsigned int i;
    HRESULT hr;

    if (!visual) return S_OK;
    for (i = 0; i < *count; ++i) if (nodes[i] == visual) return S_OK;
    if (*count == WINE_DCOMP_MAX_LAYERS) return E_UNEXPECTED;
    IDCompositionVisual2_AddRef(&visual->IDCompositionVisual2_iface);
    nodes[(*count)++] = visual;
    for (child = visual->active_children; child; child = child->active_next_sibling)
        if (FAILED(hr = dcomp_retain_active_tree(child, nodes, count))) return hr;
    return S_OK;
}

#define DCOMP_MAX_VIEWERS WINE_DCOMP_MAX_CONTENTS

static void dcomp_portal_publish(struct dcomp_target *target, LONGLONG now_100ns,
        struct dcomp_device **viewers, unsigned int *viewer_count);
static void dcomp_snapshot_release(struct dcomp_portal_snapshot *snapshot);

/* Commits the pending changes of the device and presents the scenes of its window targets. With redraw, nothing is committed:
 * the scenes are made again from the committed trees, because a portal shown in them has published a new snapshot. Both publish
 * the snapshots of the device's portal targets (a redraw from the committed trees, before its scenes) and return the devices that
 * show them in viewers (with a reference each), to be redrawn once no lock is held. */
/* Publishes the input sink a window's target shows as WINE_DCOMP_INPUT_SINK_PROP (NULL removes it), on windows of this process only;
 * win32u diverts the window's mouse input to the sink's delegate. Called without any lock held. */
static void dcomp_publish_input_sink(HWND hwnd, HANDLE sink)
{
    DWORD pid = 0;

    if (!GetWindowThreadProcessId(hwnd, &pid) || pid != GetCurrentProcessId()) return;
    TRACE("window %p shows input sink %p.\n", hwnd, sink);
    if (sink) SetPropW(hwnd, WINE_DCOMP_INPUT_SINK_PROP, sink);
    else RemovePropW(hwnd, WINE_DCOMP_INPUT_SINK_PROP);
}

static HRESULT dcomp_device_internal_commit(struct dcomp_device *dev, BOOL redraw, struct dcomp_device **viewers,
        unsigned int *viewer_count)
{
    struct dcomp_target *target;
    D2D_MATRIX_3X2_F ident = {1,0,0,1,0,0};
    struct dcomp_collect_context *contexts = NULL;
    IWineDCompSwapChain *bindings[WINE_DCOMP_MAX_CONTENTS];
    unsigned int binding_context[WINE_DCOMP_MAX_CONTENTS];
    /* Content IUnknown each binding was prepared from (no ref held); used to
     * dedupe duplicate producers by the underlying object, not the interface. */
    IUnknown *binding_content[WINE_DCOMP_MAX_CONTENTS];
    struct dcomp_visual *pending_nodes[WINE_DCOMP_MAX_LAYERS], *old_nodes[WINE_DCOMP_MAX_LAYERS];
    struct dcomp_visual *portal_nodes[WINE_DCOMP_MAX_LAYERS];
    unsigned int old_count = 0, portal_visuals = 0, portal_contents = 0;
    unsigned int contents = 0, visuals = 0, targets = 0, count = 0, i, j, c = 0;
    IUnknown *content_device = NULL;
    /* Commit reference time (100 ns units); attached animations are sampled
     * once at this instant, not per frame. */
    FILETIME commit_time;
    LONGLONG now_100ns;
    HRESULT hr = S_OK;
    struct { HWND hwnd; HANDLE sink; } sink_updates[WINE_DCOMP_MAX_CONTENTS];
    unsigned int sink_update_count = 0;

    GetSystemTimeAsFileTime(&commit_time);
    now_100ns = ((LONGLONG)commit_time.dwHighDateTime << 32) | commit_time.dwLowDateTime;

    if (viewer_count) *viewer_count = 0;
    EnterCriticalSection(&dev->cs);
    /* A redraw publishes the snapshots of the device's portals again first: a portal tree may show a portal that changed, and
     * the device's own window may show one of these portals. */
    if (redraw && viewers)
        LIST_FOR_EACH_ENTRY(target, &dev->portal_targets, struct dcomp_target, entry)
            dcomp_portal_publish(target, now_100ns, viewers, viewer_count);
    LIST_FOR_EACH_ENTRY(target, &dev->targets, struct dcomp_target, entry)
    {
        if ((redraw ? target->active_root : target->pending_root) && ++targets > WINE_DCOMP_MAX_CONTENTS)
        {
            hr = E_NOTIMPL;
            goto done;
        }
    }
    if (targets && !(contexts = calloc(targets, sizeof(*contexts))))
    {
        hr = E_OUTOFMEMORY;
        goto done;
    }
    LIST_FOR_EACH_ENTRY(target, &dev->targets, struct dcomp_target, entry)
    {
        struct dcomp_visual *root = redraw ? target->active_root : target->pending_root;

        if (!root) continue;
        if (!IsWindow(target->hwnd)) { hr = E_INVALIDARG; goto done; }
        for (j = 0; j < c; ++j)
            if (contexts[j].scene.target_hwnd == target->hwnd) { hr = E_NOTIMPL; goto done; }
        /* Distinct targets may use different D3D devices. A scene still cannot
         * mix devices until the backend provides a cross-device image route. */
        if (FAILED(hr = dcomp_validate_pending(root, &contents, &visuals, pending_nodes,
                &content_device, DCOMPOSITION_OPACITY_MODE_LAYER, &ident, 0, now_100ns, redraw))) goto done;
        if (content_device) IUnknown_Release(content_device);
        content_device = NULL;
        contexts[c].target = target;
        contexts[c].scene.target_hwnd = target->hwnd;
        contexts[c].active = redraw;
        dcomp_collect_pending(root, &ident, 1, DCOMPOSITION_OPACITY_MODE_LAYER,
                DCOMPOSITION_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR, DCOMPOSITION_BORDER_MODE_HARD,
                now_100ns, &contexts[c]);
        if (contexts[c].overflow) { hr = E_NOTIMPL; goto done; }
        TRACE("device %p%s: target %p (hwnd %p), %u layers.\n", dev, redraw ? " (redraw)" : "", target, target->hwnd,
                contexts[c].scene.layer_count);
        ++c;
    }
    /* The pending trees of the portal targets are committed with the device; they are shown where their shared visuals are. */
    if (!redraw)
    {
        LIST_FOR_EACH_ENTRY(target, &dev->portal_targets, struct dcomp_target, entry)
        {
            if (FAILED(hr = dcomp_validate_pending(target->pending_root, &portal_contents, &portal_visuals, portal_nodes,
                    &content_device, DCOMPOSITION_OPACITY_MODE_LAYER, &ident, 0, now_100ns, FALSE))) goto done;
            if (content_device) IUnknown_Release(content_device);
            content_device = NULL;
        }
    }
    /* Prepare ALL targets before changing active state. Keep one prepared scene
     * per producer, and reject ambiguous cross-target producer routing before
     * any active edits are applied (the current backend has one output HWND).
     * Surface layers carry no IWineDCompSwapChain of their own; a scene made up
     * only of them is presented through the target's auxiliary producer. */
    for (c = 0; c < targets; ++c)
    {
        struct wine_dcomp_target_scene *scene = &contexts[c].scene;
        struct dcomp_target *target = contexts[c].target;
        struct dcomp_surface *first_surface = NULL, *first_portal_surface = NULL;
        BOOL has_surface = FALSE, has_swapchain = FALSE;

        for (i = 0; i < scene->layer_count; ++i)
        {
            IWineDCompSwapChain *binding;
            IDCompositionSurface *surface;
            if (!scene->layers[i].content) continue;
            if (SUCCEEDED(IUnknown_QueryInterface(scene->layers[i].content,
                    &IID_IDCompositionSurface, (void **)&surface)))
            {
                struct dcomp_surface *impl = impl_from_IDCompositionSurface(surface);
                IDCompositionSurface_Release(surface);
                has_surface = TRUE;
                /* the producer is made for the device's own surfaces first, portal surfaces have to match it */
                if (contexts[c].from_portal[i])
                {
                    if (!first_portal_surface) first_portal_surface = impl;
                }
                else if (!first_surface)
                    first_surface = impl;
                continue;
            }
            if (FAILED(hr = IUnknown_QueryInterface(scene->layers[i].content,
                    &IID_IWineDCompSwapChain, (void **)&binding))) goto done;
            has_swapchain = TRUE;
            for (j = 0; j < count && binding_content[j] != scene->layers[i].content; ++j) {}
            if (j < count)
            {
                IWineDCompSwapChain_Release(binding);
                if (binding_context[j] != c) { hr = E_NOTIMPL; goto done; }
                continue;
            }
            binding_context[count] = c;
            binding_content[count] = scene->layers[i].content;
            bindings[count++] = binding;
            if (FAILED(hr = IWineDCompSwapChain_prepare_target_scene(binding, scene->target_hwnd, scene)))
                goto done;
        }

        if (has_surface && !has_swapchain)
        {
            if (!first_surface) first_surface = first_portal_surface;
            if (FAILED(hr = dcomp_target_ensure_aux_producer(target,
                    first_surface->rendering_device, &first_surface->rendering_device_iid)))
                goto done;
            /* Surface layers may come from any D3D device: dxgi reads each one back through its own device when the
             * scene is prepared. (A popup of the Windows App Runtime shows its content, drawn on the runtime's device,
             * over a backdrop drawn on another component's device.) */
            /* Present the scene through the auxiliary producer exactly like an
             * ordinary binding. */
            binding_context[count] = c;
            binding_content[count] = NULL; /* The aux producer has no content IUnknown. */
            bindings[count] = target->aux_binding;
            IWineDCompSwapChain_AddRef(target->aux_binding);
            ++count;
            if (FAILED(hr = IWineDCompSwapChain_prepare_target_scene(target->aux_binding,
                    scene->target_hwnd, scene)))
                goto done;
        }
    }
    /* Retain the old active tree before any activation so its nodes stay alive
     * while the new graph is built; a failed commit releases these extra refs
     * and leaves the old tree untouched. A redraw changes no tree. */
    if (!redraw)
    {
        LIST_FOR_EACH_ENTRY(target, &dev->targets, struct dcomp_target, entry)
            if (FAILED(hr = dcomp_retain_active_tree(target->active_root, old_nodes, &old_count))) goto done;
        LIST_FOR_EACH_ENTRY(target, &dev->portal_targets, struct dcomp_target, entry)
            if (FAILED(hr = dcomp_retain_active_tree(target->active_root, old_nodes, &old_count))) goto done;
    }
    /* Activate every producer before switching the visual tree, so a failure
     * leaves the previous scene and tree intact. */
    for (i = 0; i < count; ++i)
    {
        const struct wine_dcomp_target_scene *scene = &contexts[binding_context[i]].scene;
        if (FAILED(hr = IWineDCompSwapChain_set_target_scene(bindings[i], scene->target_hwnd, scene)))
        {
            /* Keep the commit all-or-nothing: revoke the bindings already
             * activated so none of the new scenes are published. */
            for (j = 0; j < i; ++j)
                IWineDCompSwapChain_set_target_scene(bindings[j], NULL, NULL);
            break;
        }
    }
    if (SUCCEEDED(hr) && !redraw)
    {
        /* Reparenting must not reuse active sibling links while a different old
         * parent still traverses them. Remove ALL old edges, then build the new
         * graph. Pending ownership alone cannot retain detached old-only nodes
         * until their bindings have been revoked. */
        for (i = 0; i < old_count; ++i)
        {
            struct dcomp_visual *visual = old_nodes[i];
            for (j = 0; j < visuals && pending_nodes[j] != visual; ++j) {}
            if (j == visuals)
            {
                for (j = 0; j < portal_visuals && portal_nodes[j] != visual; ++j) {}
                if (j == portal_visuals) dcomp_unbind_content(visual->active.content);
            }
            while (visual->active_children)
            {
                struct dcomp_visual *child = visual->active_children;
                visual->active_children = child->active_next_sibling;
                child->active_parent = NULL;
                child->active_next_sibling = NULL;
                IDCompositionVisual2_Release(&child->IDCompositionVisual2_iface);
            }
        }
        LIST_FOR_EACH_ENTRY(target, &dev->targets, struct dcomp_target, entry)
        {
            if (target->active_root != target->pending_root)
            {
                if (target->pending_root) IDCompositionVisual2_AddRef(&target->pending_root->IDCompositionVisual2_iface);
                if (target->active_root)
                {
                    dcomp_visual_unbind_tree(target->active_root);
                    IDCompositionVisual2_Release(&target->active_root->IDCompositionVisual2_iface);
                }
                target->active_root = target->pending_root;
            }
            if (target->active_root) dcomp_visual_apply_commit(target->active_root, now_100ns);
        }
        LIST_FOR_EACH_ENTRY(target, &dev->portal_targets, struct dcomp_target, entry)
        {
            if (target->active_root != target->pending_root)
            {
                if (target->pending_root) IDCompositionVisual2_AddRef(&target->pending_root->IDCompositionVisual2_iface);
                if (target->active_root)
                {
                    dcomp_visual_unbind_tree(target->active_root);
                    IDCompositionVisual2_Release(&target->active_root->IDCompositionVisual2_iface);
                }
                target->active_root = target->pending_root;
            }
            if (target->active_root) dcomp_visual_apply_commit(target->active_root, now_100ns);
        }
        /* after the switch, the portal targets publish snapshots of their committed trees */
        LIST_FOR_EACH_ENTRY(target, &dev->portal_targets, struct dcomp_target, entry)
            dcomp_portal_publish(target, now_100ns, viewers, viewer_count);
    }
    if (SUCCEEDED(hr))
    {
        /* The commit (or redraw) succeeded: now revoke the auxiliary producers it
         * does not present through (a real producer, no content, or no scene;
         * after a redraw, a portal that is gone). A failed commit keeps them,
         * with the previous scene. */
        LIST_FOR_EACH_ENTRY(target, &dev->targets, struct dcomp_target, entry)
        {
            if (!target->aux_binding) continue;
            if (redraw && !target->active_root) continue;
            for (j = 0; j < count && bindings[j] != target->aux_binding; ++j) {}
            if (j == count) dcomp_target_release_aux_producer(target);
        }
        /* the window targets keep the snapshots of the scenes they show now; a target without a scene shows none */
        LIST_FOR_EACH_ENTRY(target, &dev->targets, struct dcomp_target, entry)
        {
            struct dcomp_collect_context *ctx = NULL;

            for (c = 0; c < targets; ++c) if (contexts[c].target == target) ctx = &contexts[c];
            if (!ctx && redraw) continue;
            /* the input sink the window now shows, published after the lock is left */
            {
                HANDLE sink = ctx && ctx->sink_count ? ctx->sinks[0] : NULL;

                /* one sink per window: Windows hit-tests the visuals, which this does not (an island is a whole window) */
                if (ctx && ctx->sink_count > 1)
                {
                    static LONG warned;

                    if (!InterlockedExchange(&warned, 1))
                        FIXME("window %p shows %u input sinks, only the first gets the input.\n", target->hwnd,
                              ctx->sink_count);
                }
                if (sink != target->shown_sink && sink_update_count < ARRAY_SIZE(sink_updates))
                {
                    target->shown_sink = sink;
                    sink_updates[sink_update_count].hwnd = target->hwnd;
                    sink_updates[sink_update_count].sink = sink;
                    ++sink_update_count;
                }
            }
            for (i = 0; i < target->shown_count; ++i) dcomp_snapshot_release(target->shown[i]);
            free(target->shown);
            target->shown = NULL;
            target->shown_count = 0;
            if (!ctx || !ctx->snapshot_count) continue;
            if ((target->shown = malloc(ctx->snapshot_count * sizeof(*target->shown))))
            {
                memcpy(target->shown, ctx->snapshots, ctx->snapshot_count * sizeof(*target->shown));
                target->shown_count = ctx->snapshot_count;
            }
            else for (i = 0; i < ctx->snapshot_count; ++i) dcomp_snapshot_release(ctx->snapshots[i]);
            ctx->snapshot_count = 0;
        }
    }
done:
    /* the snapshots of scenes that were not presented; a snapshot may be released under a device's lock, never under the shared
     * lock: a surface's last Release takes no lock (see dcomp_surface_Release) */
    for (c = 0; contexts && c < targets; ++c)
        for (i = 0; i < contexts[c].snapshot_count; ++i) dcomp_snapshot_release(contexts[c].snapshots[i]);
    for (i = 0; i < old_count; ++i) IDCompositionVisual2_Release(&old_nodes[i]->IDCompositionVisual2_iface);
    for (i = 0; i < count; ++i)
    {
        IWineDCompSwapChain_prepare_target_scene(bindings[i], NULL, NULL);
        IWineDCompSwapChain_Release(bindings[i]);
    }
    if (content_device) IUnknown_Release(content_device);
    free(contexts);
    LeaveCriticalSection(&dev->cs);
    /* outside the device lock (and every win32u lock): the windows learn which input sink they show. Without the compare
     * that Release makes, two targets on one window (topmost and not) or two devices committing at once could publish out
     * of order; each Notepad island window has one target. */
    for (i = 0; i < sink_update_count; ++i) dcomp_publish_input_sink(sink_updates[i].hwnd, sink_updates[i].sink);
    return hr;
}

/* =====================================================================
 * IDCompositionDevice (1) Implementation
 * ===================================================================== */

/* Methods with the same body in the four device interfaces, written once. */
#define DCOMP_DEVICE_QUERY_INTERFACE(prefix, type, impl) \
static HRESULT STDMETHODCALLTYPE dcomp_##prefix##_QueryInterface(type *iface, \
        REFIID iid, void **out) \
{ \
    struct dcomp_device *dev = impl(iface); \
    return IDCompositionDevice_QueryInterface(&dev->IDCompositionDevice_iface, iid, out); \
}

#define DCOMP_DEVICE_ADDREF(prefix, type, impl) \
static ULONG STDMETHODCALLTYPE dcomp_##prefix##_AddRef(type *iface) \
{ \
    struct dcomp_device *dev = impl(iface); \
    return IDCompositionDevice_AddRef(&dev->IDCompositionDevice_iface); \
}

#define DCOMP_DEVICE_RELEASE(prefix, type, impl) \
static ULONG STDMETHODCALLTYPE dcomp_##prefix##_Release(type *iface) \
{ \
    struct dcomp_device *dev = impl(iface); \
    return IDCompositionDevice_Release(&dev->IDCompositionDevice_iface); \
}

/* The devices that show a portal which has published a new snapshot present their committed scenes again. A redraw also
 * publishes the snapshots of the device's own portals again (from its committed trees), because a portal tree may hold the
 * visual of the portal that changed (Notepad's does: the window shows the UI thread's portal, whose tree holds the shared visual
 * of the compositor's portal); their viewers are redrawn in turn. Each device is redrawn once per call, so a cycle of portals
 * ends. Called with no lock held: a redraw takes only the device's own lock (and the shared lock, as a leaf). Releases the
 * references of devices. */
static void dcomp_redraw_viewers(struct dcomp_device **viewers, unsigned int count)
{
    struct dcomp_device *queue[DCOMP_MAX_VIEWERS], *more[DCOMP_MAX_VIEWERS];
    unsigned int head, total = 0, more_count, i, j;
    HRESULT hr;

    for (i = 0; i < count; ++i) queue[total++] = viewers[i];
    for (head = 0; head < total; ++head)
    {
        TRACE("Redrawing device %p.\n", queue[head]);
        more_count = 0;
        if (FAILED(hr = dcomp_device_internal_commit(queue[head], TRUE, more, &more_count)))
            WARN("Redrawing device %p failed, hr %#lx.\n", queue[head], hr);
        for (i = 0; i < more_count; ++i)
        {
            for (j = 0; j < total && queue[j] != more[i]; ++j) {}
            if (j < total || total == ARRAY_SIZE(queue))
                IDCompositionDevice_Release(&more[i]->IDCompositionDevice_iface);
            else
                queue[total++] = more[i];
        }
    }
    for (i = 0; i < total; ++i) IDCompositionDevice_Release(&queue[i]->IDCompositionDevice_iface);
}

/* A commit has completed when dcomp_device_internal_commit returns, with success or not: the event of SetCommitCompletionEvent is signaled then.
 * Only a commit that succeeded submitted a batch (methods 45 and 46 count those). The viewers of the device's portals are redrawn
 * before that, so a completed commit is shown wherever it is shown. */
static HRESULT dcomp_device_commit(struct dcomp_device *dev)
{
    struct dcomp_device *viewers[DCOMP_MAX_VIEWERS];
    unsigned int viewer_count = 0;
    HRESULT hr = dcomp_device_internal_commit(dev, FALSE, viewers, &viewer_count);

    dcomp_redraw_viewers(viewers, viewer_count);
    EnterCriticalSection(&dev->cs);
    if (SUCCEEDED(hr)) ++dev->batch;
    if (dev->commit_event) SetEvent(dev->commit_event);
    LeaveCriticalSection(&dev->cs);
    return hr;
}

#define DCOMP_DEVICE_COMMIT(prefix, type, impl) \
static HRESULT STDMETHODCALLTYPE dcomp_##prefix##_Commit(type *iface) \
{ \
    struct dcomp_device *dev = impl(iface); \
    HRESULT hr; \
    TRACE("iface %p.\n", iface); \
    hr = dcomp_device_commit(dev); \
    TRACE("iface %p, hr %#lx, batch %ld.\n", iface, hr, dev->batch); \
    return hr; \
}

#define DCOMP_DEVICE_WAIT_FOR_COMMIT_COMPLETION(prefix, type, impl) \
static HRESULT STDMETHODCALLTYPE dcomp_##prefix##_WaitForCommitCompletion(type *iface) \
{ \
    struct dcomp_device *dev = impl(iface); \
    /* Direct binding has completed before Commit releases this lock. */ \
    EnterCriticalSection(&dev->cs); \
    LeaveCriticalSection(&dev->cs); \
    return S_OK; \
}

#define DCOMP_DEVICE_GET_FRAME_STATISTICS(prefix, type, impl) \
static HRESULT STDMETHODCALLTYPE dcomp_##prefix##_GetFrameStatistics(type *iface, \
        DCOMPOSITION_FRAME_STATISTICS *statistics) \
{ \
    FIXME("iface %p, statistics %p stub!\n", iface, statistics); \
    if (!statistics) \
        return E_POINTER; \
    memset(statistics, 0, sizeof(*statistics)); \
    return S_OK; \
}

#define DCOMP_DEVICE_CREATE_VIRTUAL_SURFACE(prefix, type, impl) \
static HRESULT STDMETHODCALLTYPE dcomp_##prefix##_CreateVirtualSurface(type *iface, \
        UINT width, UINT height, DXGI_FORMAT pixel_format, DXGI_ALPHA_MODE alpha_mode, \
        IDCompositionVirtualSurface **surface) \
{ \
    struct dcomp_device *dev = impl(iface); \
    TRACE("iface %p, width %u, height %u, pixel_format %#x, alpha_mode %#x, surface %p.\n", \
            iface, width, height, pixel_format, alpha_mode, surface); \
    return dcomp_device_create_virtual_surface(dev, width, height, pixel_format, alpha_mode, surface); \
}

#define DCOMP_DEVICE_CREATE_TRANSLATE_TRANSFORM(prefix, type, impl) \
static HRESULT STDMETHODCALLTYPE dcomp_##prefix##_CreateTranslateTransform(type *iface, \
        IDCompositionTranslateTransform **transform) \
{ \
    TRACE("iface %p, transform %p.\n", iface, transform); \
    return dcomp_transform_create(impl(iface), DCOMP_TRANSFORM_TRANSLATE, \
            (IDCompositionTransform **)transform); \
}

#define DCOMP_DEVICE_CREATE_SCALE_TRANSFORM(prefix, type, impl) \
static HRESULT STDMETHODCALLTYPE dcomp_##prefix##_CreateScaleTransform(type *iface, \
        IDCompositionScaleTransform **transform) \
{ \
    TRACE("iface %p, transform %p.\n", iface, transform); \
    return dcomp_transform_create(impl(iface), DCOMP_TRANSFORM_SCALE, \
            (IDCompositionTransform **)transform); \
}

#define DCOMP_DEVICE_CREATE_ROTATE_TRANSFORM(prefix, type, impl) \
static HRESULT STDMETHODCALLTYPE dcomp_##prefix##_CreateRotateTransform(type *iface, \
        IDCompositionRotateTransform **transform) \
{ \
    TRACE("iface %p, transform %p.\n", iface, transform); \
    return dcomp_transform_create(impl(iface), DCOMP_TRANSFORM_ROTATE, \
            (IDCompositionTransform **)transform); \
}

#define DCOMP_DEVICE_CREATE_SKEW_TRANSFORM(prefix, type, impl) \
static HRESULT STDMETHODCALLTYPE dcomp_##prefix##_CreateSkewTransform(type *iface, \
        IDCompositionSkewTransform **transform) \
{ \
    TRACE("iface %p, transform %p.\n", iface, transform); \
    return dcomp_transform_create(impl(iface), DCOMP_TRANSFORM_SKEW, \
            (IDCompositionTransform **)transform); \
}

#define DCOMP_DEVICE_CREATE_MATRIX_TRANSFORM(prefix, type, impl) \
static HRESULT STDMETHODCALLTYPE dcomp_##prefix##_CreateMatrixTransform(type *iface, \
        IDCompositionMatrixTransform **transform) \
{ \
    TRACE("iface %p, transform %p.\n", iface, transform); \
    return dcomp_transform_create(impl(iface), DCOMP_TRANSFORM_MATRIX, \
            (IDCompositionTransform **)transform); \
}

#define DCOMP_DEVICE_CREATE_TRANSFORM_GROUP(prefix, type, impl) \
static HRESULT STDMETHODCALLTYPE dcomp_##prefix##_CreateTransformGroup(type *iface, \
        IDCompositionTransform **transforms, UINT elements, IDCompositionTransform **transform_group) \
{ \
    FIXME("iface %p, transforms %p, elements %u, transform_group %p stub!\n", \
            iface, transforms, elements, transform_group); \
    return E_NOTIMPL; \
}

#define DCOMP_DEVICE_CREATE_TRANSLATE_TRANSFORM_3D(prefix, type, impl) \
static HRESULT STDMETHODCALLTYPE dcomp_##prefix##_CreateTranslateTransform3D(type *iface, \
        IDCompositionTranslateTransform3D **transform_3d) \
{ \
    FIXME("iface %p, transform_3d %p stub!\n", iface, transform_3d); \
    return E_NOTIMPL; \
}

#define DCOMP_DEVICE_CREATE_SCALE_TRANSFORM_3D(prefix, type, impl) \
static HRESULT STDMETHODCALLTYPE dcomp_##prefix##_CreateScaleTransform3D(type *iface, \
        IDCompositionScaleTransform3D **transform_3d) \
{ \
    FIXME("iface %p, transform_3d %p stub!\n", iface, transform_3d); \
    return E_NOTIMPL; \
}

#define DCOMP_DEVICE_CREATE_ROTATE_TRANSFORM_3D(prefix, type, impl) \
static HRESULT STDMETHODCALLTYPE dcomp_##prefix##_CreateRotateTransform3D(type *iface, \
        IDCompositionRotateTransform3D **transform_3d) \
{ \
    FIXME("iface %p, transform_3d %p stub!\n", iface, transform_3d); \
    return E_NOTIMPL; \
}

#define DCOMP_DEVICE_CREATE_MATRIX_TRANSFORM_3D(prefix, type, impl) \
static HRESULT STDMETHODCALLTYPE dcomp_##prefix##_CreateMatrixTransform3D(type *iface, \
        IDCompositionMatrixTransform3D **transform_3d) \
{ \
    FIXME("iface %p, transform_3d %p stub!\n", iface, transform_3d); \
    return E_NOTIMPL; \
}

#define DCOMP_DEVICE_CREATE_TRANSFORM_3D_GROUP(prefix, type, impl) \
static HRESULT STDMETHODCALLTYPE dcomp_##prefix##_CreateTransform3DGroup(type *iface, \
        IDCompositionTransform3D **transforms_3d, UINT elements, IDCompositionTransform3D **transform_3d_group) \
{ \
    FIXME("iface %p, transforms_3d %p, elements %u, transform_3d_group %p stub!\n", \
            iface, transforms_3d, elements, transform_3d_group); \
    return E_NOTIMPL; \
}

#define DCOMP_DEVICE_CREATE_EFFECT_GROUP(prefix, type, impl) \
static HRESULT STDMETHODCALLTYPE dcomp_##prefix##_CreateEffectGroup(type *iface, \
        IDCompositionEffectGroup **effect_group) \
{ \
    TRACE("iface %p, effect_group %p.\n", iface, effect_group); \
    return dcomp_effect_group_create(impl(iface), effect_group); \
}

#define DCOMP_DEVICE_CREATE_RECTANGLE_CLIP(prefix, type, impl) \
static HRESULT STDMETHODCALLTYPE dcomp_##prefix##_CreateRectangleClip(type *iface, \
        IDCompositionRectangleClip **clip) \
{ \
    TRACE("iface %p, clip %p.\n", iface, clip); \
    return dcomp_rectangle_clip_create(impl(iface), clip); \
}

#define DCOMP_DEVICE_CREATE_ANIMATION(prefix, type, impl) \
static HRESULT STDMETHODCALLTYPE dcomp_##prefix##_CreateAnimation(type *iface, \
        IDCompositionAnimation **animation) \
{ \
    TRACE("iface %p, animation %p.\n", iface, animation); \
    return dcomp_animation_create(impl(iface), animation); \
}

#define DCOMP_DEVICE_CREATE_SURFACE_FACTORY(prefix, type, impl) \
static HRESULT STDMETHODCALLTYPE dcomp_##prefix##_CreateSurfaceFactory(type *iface, \
        IUnknown *rendering_device, IDCompositionSurfaceFactory **surface_factory) \
{ \
    struct dcomp_device *dev = impl(iface); \
    TRACE("iface %p, rendering_device %p, surface_factory %p.\n", iface, rendering_device, \
            surface_factory); \
    return dcomp_surface_factory_create(&dev->IDCompositionDevice_iface, rendering_device, \
            surface_factory); \
}

#define DCOMP_DEVICE_CREATE_SURFACE(prefix, type, impl) \
static HRESULT STDMETHODCALLTYPE dcomp_##prefix##_CreateSurface(type *iface, \
        UINT width, UINT height, DXGI_FORMAT pixel_format, DXGI_ALPHA_MODE alpha_mode, \
        IDCompositionSurface **surface) \
{ \
    struct dcomp_device *dev = impl(iface); \
    TRACE("iface %p, width %u, height %u, pixel_format %#x, alpha_mode %#x, surface %p.\n", \
            iface, width, height, pixel_format, alpha_mode, surface); \
    return dcomp_surface_create(&dev->IDCompositionDevice_iface, dev->rendering_device, \
            &dev->rendering_device_iid, width, height, pixel_format, alpha_mode, surface); \
}

static const GUID IID_dcomp_alias_a = {0xd14b6158, 0xc3fa, 0x4bce, {0x9c, 0x1f, 0xb6, 0x1d, 0x86, 0x65, 0xea, 0xb0}};
static const GUID IID_dcomp_alias_b = {0x28d6ad3d, 0xee2a, 0x4bcd, {0x94, 0x19, 0x7d, 0x54, 0x80, 0x04, 0x35, 0xb1}};

/* The interface {6b556968-2d25-11e2-99f6-8bc36088709b} of the device. The Windows App Runtime (FrameworkUdk) asks the device for it after
 * a call of its export DCompPrivates_SetCommitCompletionEvent (QueryInterface in the Wine log) and then calls slot 8 with the event handle
 * (traced on Wine with a logging object). Windows 11 build 26300 answers the same slot differently (it removes 12 bytes on 32-bit Windows,
 * two arguments, and returns E_INVALIDARG for an event handle: tests/uwp/alpc/dcomp-dslot32b.cpp); a trace there shows the runtime reaching
 * the device through a system-side module. Slot 8 is implemented for the caller on Wine, not measured on Windows 11: the call shape
 * observed at the caller is (event handle, 0, 0, a pointer) in the registers of a 64-bit run. The shape on i386 is not measured: the registers
 * would make four arguments, but Windows 11 removes 12 bytes on 32-bit Windows, so what this function takes there is not known.
 * The event is duplicated and signaled when a Commit has completed, which here is when Commit returns, successful or not, so a waiter
 * cannot hang on a failed commit. A NULL handle clears the event. The other slots raise the stub exception: their argument counts are not known. */
static const GUID IID_dcomp_commit = {0x6b556968, 0x2d25, 0x11e2, {0x99, 0xf6, 0x8b, 0xc3, 0x60, 0x88, 0x70, 0x9b}};

static struct dcomp_device *impl_from_commit_iface(const void *const **iface)
{
    return CONTAINING_RECORD(iface, struct dcomp_device, commit_iface);
}

static HRESULT STDMETHODCALLTYPE dcomp_commit_QueryInterface(const void *const **iface, REFIID iid, void **out)
{
    struct dcomp_device *dev = impl_from_commit_iface(iface);

    return IDCompositionDevice_QueryInterface(&dev->IDCompositionDevice_iface, iid, out);
}

static ULONG STDMETHODCALLTYPE dcomp_commit_AddRef(const void *const **iface)
{
    struct dcomp_device *dev = impl_from_commit_iface(iface);

    return IDCompositionDevice_AddRef(&dev->IDCompositionDevice_iface);
}

static ULONG STDMETHODCALLTYPE dcomp_commit_Release(const void *const **iface)
{
    struct dcomp_device *dev = impl_from_commit_iface(iface);

    return IDCompositionDevice_Release(&dev->IDCompositionDevice_iface);
}

static HRESULT STDMETHODCALLTYPE dcomp_commit_SetCommitCompletionEvent(const void *const **iface, HANDLE event, void *arg)
{
    struct dcomp_device *dev = impl_from_commit_iface(iface);
    HANDLE copy = NULL, old;

    TRACE("iface %p, event %p, arg %p.\n", iface, event, arg);

    if (event && !DuplicateHandle(GetCurrentProcess(), event, GetCurrentProcess(), &copy, 0, FALSE, DUPLICATE_SAME_ACCESS))
        return HRESULT_FROM_WIN32(GetLastError());

    EnterCriticalSection(&dev->cs);
    old = dev->commit_event;
    dev->commit_event = copy;
    LeaveCriticalSection(&dev->cs);
    if (old) CloseHandle(old);
    return S_OK;
}

#define DCOMP_COMMIT_STUB(n) \
static void STDMETHODCALLTYPE dcomp_commit_method##n(void) \
{ \
    ULONG_PTR args[2] = {(ULONG_PTR)L"dcomp.dll", (ULONG_PTR)"commit interface method " #n}; \
    ERR("commit interface method " #n " is not implemented\n"); \
    RaiseException(0x80000100 /* EXCEPTION_WINE_STUB */, EXCEPTION_NONCONTINUABLE, 2, args); \
}
DCOMP_COMMIT_STUB(3) DCOMP_COMMIT_STUB(4) DCOMP_COMMIT_STUB(5) DCOMP_COMMIT_STUB(6) DCOMP_COMMIT_STUB(7)
DCOMP_COMMIT_STUB(9) DCOMP_COMMIT_STUB(10) DCOMP_COMMIT_STUB(11) DCOMP_COMMIT_STUB(12) DCOMP_COMMIT_STUB(13)
DCOMP_COMMIT_STUB(14) DCOMP_COMMIT_STUB(15)

static const void *const dcomp_commit_vtbl[] =
{
    dcomp_commit_QueryInterface, dcomp_commit_AddRef, dcomp_commit_Release,
    dcomp_commit_method3, dcomp_commit_method4, dcomp_commit_method5, dcomp_commit_method6, dcomp_commit_method7,
    dcomp_commit_SetCommitCompletionEvent,
    dcomp_commit_method9, dcomp_commit_method10, dcomp_commit_method11, dcomp_commit_method12, dcomp_commit_method13,
    dcomp_commit_method14, dcomp_commit_method15,
};

static HRESULT STDMETHODCALLTYPE dcomp_device_QueryInterface(IDCompositionDevice *iface,
        REFIID iid, void **out)
{
    struct dcomp_device *dev = impl_from_IDCompositionDevice(iface);

    TRACE("iface %p, iid %s, out %p.\n", iface, debugstr_guid(iid), out);

    if (!out)
        return E_POINTER;

    if (IsEqualGUID(iid, &IID_IUnknown) ||
        IsEqualGUID(iid, &IID_IDCompositionDevice))
    {
        *out = &dev->IDCompositionDevice_iface;
        IDCompositionDevice_AddRef(iface);
        return S_OK;
    }
    else if (dev->version >= 2 && IsEqualGUID(iid, &IID_IDCompositionDevice2))
    {
        *out = &dev->IDCompositionDevice2_iface;
        IDCompositionDevice_AddRef(iface);
        return S_OK;
    }
    else if (dev->version >= 2 && (IsEqualGUID(iid, &IID_IDCompositionDesktopDevice) ||
             IsEqualGUID(iid, &IID_dcomp_alias_a) || IsEqualGUID(iid, &IID_dcomp_alias_b)))
    {
        /* Windows 11 answers {d14b6158-...} and {28d6ad3d-...}, which the Windows App Runtime asks the device for (QueryInterface calls
         * in the Wine log), with the very interface of IDCompositionDesktopDevice (tests/uwp/alpc/dcomp-privqi-probe.c) */
        *out = &dev->IDCompositionDesktopDevice_iface;
        IDCompositionDevice_AddRef(iface);
        return S_OK;
    }
    else if (dev->version >= 3 && IsEqualGUID(iid, &IID_IDCompositionDevice3))
    {
        *out = &dev->IDCompositionDevice3_iface;
        IDCompositionDevice_AddRef(iface);
        return S_OK;
    }
    else if (dev->version >= 2 && IsEqualGUID(iid, &IID_dcomp_commit))
    {
        *out = &dev->commit_iface;
        IDCompositionDevice_AddRef(iface);
        return S_OK;
    }

    WARN("Unsupported interface %s.\n", debugstr_guid(iid));
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE dcomp_device_AddRef(IDCompositionDevice *iface)
{
    struct dcomp_device *dev = impl_from_IDCompositionDevice(iface);
    ULONG refcount = InterlockedIncrement(&dev->refcount);

    TRACE("iface %p, refcount %lu.\n", iface, refcount);
    return refcount;
}

static ULONG STDMETHODCALLTYPE dcomp_device_Release(IDCompositionDevice *iface)
{
    struct dcomp_device *dev = impl_from_IDCompositionDevice(iface);
    ULONG refcount = InterlockedDecrement(&dev->refcount);

    TRACE("iface %p, refcount %lu.\n", iface, refcount);

    if (!refcount)
    {
        if (dev->rendering_device)
            IUnknown_Release(dev->rendering_device);
        if (dev->commit_event)
            CloseHandle(dev->commit_event);
        DeleteCriticalSection(&dev->cs);
        free(dev);
    }

    return refcount;
}

DCOMP_DEVICE_COMMIT(device, IDCompositionDevice, impl_from_IDCompositionDevice)

DCOMP_DEVICE_WAIT_FOR_COMMIT_COMPLETION(device, IDCompositionDevice, impl_from_IDCompositionDevice)

DCOMP_DEVICE_GET_FRAME_STATISTICS(device, IDCompositionDevice, impl_from_IDCompositionDevice)

static HRESULT STDMETHODCALLTYPE dcomp_device_CreateTargetForHwnd(IDCompositionDevice *iface,
        HWND hwnd, BOOL topmost, IDCompositionTarget **target)
{
    struct dcomp_device *dev = impl_from_IDCompositionDevice(iface);
    struct dcomp_target *obj;
    HRESULT hr;

    TRACE("iface %p, hwnd %p, topmost %d, target %p.\n", iface, hwnd, topmost, target);

    if (!target || !hwnd || hwnd == GetDesktopWindow())
        return E_INVALIDARG;

    if (SUCCEEDED(hr = dcomp_target_create(dev, hwnd, topmost, &obj)))
        *target = &obj->IDCompositionTarget_iface;

    return hr;
}

static HRESULT STDMETHODCALLTYPE dcomp_device_CreateVisual(IDCompositionDevice *iface,
        IDCompositionVisual **visual)
{
    struct dcomp_device *dev = impl_from_IDCompositionDevice(iface);
    struct dcomp_visual *obj;
    HRESULT hr;

    TRACE("iface %p, visual %p.\n", iface, visual);

    if (!visual)
        return E_INVALIDARG;

    if (SUCCEEDED(hr = dcomp_visual_create(dev, &obj)))
        *visual = (IDCompositionVisual *)&obj->IDCompositionVisual2_iface;

    return hr;
}

DCOMP_DEVICE_CREATE_SURFACE(device, IDCompositionDevice, impl_from_IDCompositionDevice)
DCOMP_DEVICE_CREATE_VIRTUAL_SURFACE(device, IDCompositionDevice, impl_from_IDCompositionDevice)

static HRESULT STDMETHODCALLTYPE dcomp_device_CreateSurfaceFromHandle(IDCompositionDevice *iface,
        HANDLE handle, IUnknown **surface)
{
    FIXME("iface %p, handle %p, surface %p stub!\n", iface, handle, surface);
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE dcomp_device_CreateSurfaceFromHwnd(IDCompositionDevice *iface,
        HWND hwnd, IUnknown **surface)
{
    FIXME("iface %p, hwnd %p, surface %p stub!\n", iface, hwnd, surface);
    return E_NOTIMPL;
}

DCOMP_DEVICE_CREATE_TRANSLATE_TRANSFORM(device, IDCompositionDevice, impl_from_IDCompositionDevice)

DCOMP_DEVICE_CREATE_SCALE_TRANSFORM(device, IDCompositionDevice, impl_from_IDCompositionDevice)

DCOMP_DEVICE_CREATE_ROTATE_TRANSFORM(device, IDCompositionDevice, impl_from_IDCompositionDevice)

DCOMP_DEVICE_CREATE_SKEW_TRANSFORM(device, IDCompositionDevice, impl_from_IDCompositionDevice)

DCOMP_DEVICE_CREATE_MATRIX_TRANSFORM(device, IDCompositionDevice, impl_from_IDCompositionDevice)

DCOMP_DEVICE_CREATE_TRANSFORM_GROUP(device, IDCompositionDevice, impl_from_IDCompositionDevice)

DCOMP_DEVICE_CREATE_TRANSLATE_TRANSFORM_3D(device, IDCompositionDevice, impl_from_IDCompositionDevice)

DCOMP_DEVICE_CREATE_SCALE_TRANSFORM_3D(device, IDCompositionDevice, impl_from_IDCompositionDevice)

DCOMP_DEVICE_CREATE_ROTATE_TRANSFORM_3D(device, IDCompositionDevice, impl_from_IDCompositionDevice)

DCOMP_DEVICE_CREATE_MATRIX_TRANSFORM_3D(device, IDCompositionDevice, impl_from_IDCompositionDevice)

DCOMP_DEVICE_CREATE_TRANSFORM_3D_GROUP(device, IDCompositionDevice, impl_from_IDCompositionDevice)

DCOMP_DEVICE_CREATE_EFFECT_GROUP(device, IDCompositionDevice, impl_from_IDCompositionDevice)

DCOMP_DEVICE_CREATE_RECTANGLE_CLIP(device, IDCompositionDevice, impl_from_IDCompositionDevice)

DCOMP_DEVICE_CREATE_ANIMATION(device, IDCompositionDevice, impl_from_IDCompositionDevice)

static HRESULT STDMETHODCALLTYPE dcomp_device_CheckDeviceState(IDCompositionDevice *iface,
        BOOL *valid)
{
    TRACE("iface %p, valid %p.\n", iface, valid);
    if (!valid)
        return E_POINTER;
    *valid = TRUE;
    return S_OK;
}

static const struct IDCompositionDeviceVtbl dcomp_device_vtbl =
{
    dcomp_device_QueryInterface,
    dcomp_device_AddRef,
    dcomp_device_Release,
    dcomp_device_Commit,
    dcomp_device_WaitForCommitCompletion,
    dcomp_device_GetFrameStatistics,
    dcomp_device_CreateTargetForHwnd,
    dcomp_device_CreateVisual,
    dcomp_device_CreateSurface,
    dcomp_device_CreateVirtualSurface,
    dcomp_device_CreateSurfaceFromHandle,
    dcomp_device_CreateSurfaceFromHwnd,
    dcomp_device_CreateTranslateTransform,
    dcomp_device_CreateScaleTransform,
    dcomp_device_CreateRotateTransform,
    dcomp_device_CreateSkewTransform,
    dcomp_device_CreateMatrixTransform,
    dcomp_device_CreateTransformGroup,
    dcomp_device_CreateTranslateTransform3D,
    dcomp_device_CreateScaleTransform3D,
    dcomp_device_CreateRotateTransform3D,
    dcomp_device_CreateMatrixTransform3D,
    dcomp_device_CreateTransform3DGroup,
    dcomp_device_CreateEffectGroup,
    dcomp_device_CreateRectangleClip,
    dcomp_device_CreateAnimation,
    dcomp_device_CheckDeviceState,
};

/* =====================================================================
 * IDCompositionDevice2 Implementation
 * ===================================================================== */

DCOMP_DEVICE_QUERY_INTERFACE(device2, IDCompositionDevice2, impl_from_IDCompositionDevice2)

DCOMP_DEVICE_ADDREF(device2, IDCompositionDevice2, impl_from_IDCompositionDevice2)

DCOMP_DEVICE_RELEASE(device2, IDCompositionDevice2, impl_from_IDCompositionDevice2)

DCOMP_DEVICE_COMMIT(device2, IDCompositionDevice2, impl_from_IDCompositionDevice2)

DCOMP_DEVICE_WAIT_FOR_COMMIT_COMPLETION(device2, IDCompositionDevice2, impl_from_IDCompositionDevice2)

DCOMP_DEVICE_GET_FRAME_STATISTICS(device2, IDCompositionDevice2, impl_from_IDCompositionDevice2)

static HRESULT STDMETHODCALLTYPE dcomp_device2_CreateVisual(IDCompositionDevice2 *iface,
        IDCompositionVisual2 **visual)
{
    struct dcomp_device *dev = impl_from_IDCompositionDevice2(iface);
    struct dcomp_visual *obj;
    HRESULT hr;

    TRACE("iface %p, visual %p.\n", iface, visual);

    if (!visual)
        return E_INVALIDARG;

    if (SUCCEEDED(hr = dcomp_visual_create(dev, &obj)))
        *visual = &obj->IDCompositionVisual2_iface;

    return hr;
}

DCOMP_DEVICE_CREATE_SURFACE_FACTORY(device2, IDCompositionDevice2, impl_from_IDCompositionDevice2)

DCOMP_DEVICE_CREATE_SURFACE(device2, IDCompositionDevice2, impl_from_IDCompositionDevice2)

DCOMP_DEVICE_CREATE_VIRTUAL_SURFACE(device2, IDCompositionDevice2, impl_from_IDCompositionDevice2)

DCOMP_DEVICE_CREATE_TRANSLATE_TRANSFORM(device2, IDCompositionDevice2, impl_from_IDCompositionDevice2)

DCOMP_DEVICE_CREATE_SCALE_TRANSFORM(device2, IDCompositionDevice2, impl_from_IDCompositionDevice2)

DCOMP_DEVICE_CREATE_ROTATE_TRANSFORM(device2, IDCompositionDevice2, impl_from_IDCompositionDevice2)

DCOMP_DEVICE_CREATE_SKEW_TRANSFORM(device2, IDCompositionDevice2, impl_from_IDCompositionDevice2)

DCOMP_DEVICE_CREATE_MATRIX_TRANSFORM(device2, IDCompositionDevice2, impl_from_IDCompositionDevice2)

DCOMP_DEVICE_CREATE_TRANSFORM_GROUP(device2, IDCompositionDevice2, impl_from_IDCompositionDevice2)

DCOMP_DEVICE_CREATE_TRANSLATE_TRANSFORM_3D(device2, IDCompositionDevice2, impl_from_IDCompositionDevice2)

DCOMP_DEVICE_CREATE_SCALE_TRANSFORM_3D(device2, IDCompositionDevice2, impl_from_IDCompositionDevice2)

DCOMP_DEVICE_CREATE_ROTATE_TRANSFORM_3D(device2, IDCompositionDevice2, impl_from_IDCompositionDevice2)

DCOMP_DEVICE_CREATE_MATRIX_TRANSFORM_3D(device2, IDCompositionDevice2, impl_from_IDCompositionDevice2)

DCOMP_DEVICE_CREATE_TRANSFORM_3D_GROUP(device2, IDCompositionDevice2, impl_from_IDCompositionDevice2)

DCOMP_DEVICE_CREATE_EFFECT_GROUP(device2, IDCompositionDevice2, impl_from_IDCompositionDevice2)

DCOMP_DEVICE_CREATE_RECTANGLE_CLIP(device2, IDCompositionDevice2, impl_from_IDCompositionDevice2)

DCOMP_DEVICE_CREATE_ANIMATION(device2, IDCompositionDevice2, impl_from_IDCompositionDevice2)

static const struct IDCompositionDevice2Vtbl dcomp_device2_vtbl =
{
    dcomp_device2_QueryInterface,
    dcomp_device2_AddRef,
    dcomp_device2_Release,
    dcomp_device2_Commit,
    dcomp_device2_WaitForCommitCompletion,
    dcomp_device2_GetFrameStatistics,
    dcomp_device2_CreateVisual,
    dcomp_device2_CreateSurfaceFactory,
    dcomp_device2_CreateSurface,
    dcomp_device2_CreateVirtualSurface,
    dcomp_device2_CreateTranslateTransform,
    dcomp_device2_CreateScaleTransform,
    dcomp_device2_CreateRotateTransform,
    dcomp_device2_CreateSkewTransform,
    dcomp_device2_CreateMatrixTransform,
    dcomp_device2_CreateTransformGroup,
    dcomp_device2_CreateTranslateTransform3D,
    dcomp_device2_CreateScaleTransform3D,
    dcomp_device2_CreateRotateTransform3D,
    dcomp_device2_CreateMatrixTransform3D,
    dcomp_device2_CreateTransform3DGroup,
    dcomp_device2_CreateEffectGroup,
    dcomp_device2_CreateRectangleClip,
    dcomp_device2_CreateAnimation,
};

/* =====================================================================
 * IDCompositionDevice3 Implementation
 * ===================================================================== */

DCOMP_DEVICE_QUERY_INTERFACE(device3, IDCompositionDevice3, impl_from_IDCompositionDevice3)

DCOMP_DEVICE_ADDREF(device3, IDCompositionDevice3, impl_from_IDCompositionDevice3)

DCOMP_DEVICE_RELEASE(device3, IDCompositionDevice3, impl_from_IDCompositionDevice3)

DCOMP_DEVICE_COMMIT(device3, IDCompositionDevice3, impl_from_IDCompositionDevice3)

DCOMP_DEVICE_WAIT_FOR_COMMIT_COMPLETION(device3, IDCompositionDevice3, impl_from_IDCompositionDevice3)

DCOMP_DEVICE_GET_FRAME_STATISTICS(device3, IDCompositionDevice3, impl_from_IDCompositionDevice3)

static HRESULT STDMETHODCALLTYPE dcomp_device3_CreateVisual(IDCompositionDevice3 *iface,
        IDCompositionVisual2 **visual)
{
    struct dcomp_device *dev = impl_from_IDCompositionDevice3(iface);
    return IDCompositionDevice2_CreateVisual(&dev->IDCompositionDevice2_iface, visual);
}

DCOMP_DEVICE_CREATE_SURFACE_FACTORY(device3, IDCompositionDevice3, impl_from_IDCompositionDevice3)

DCOMP_DEVICE_CREATE_SURFACE(device3, IDCompositionDevice3, impl_from_IDCompositionDevice3)

DCOMP_DEVICE_CREATE_VIRTUAL_SURFACE(device3, IDCompositionDevice3, impl_from_IDCompositionDevice3)

DCOMP_DEVICE_CREATE_TRANSLATE_TRANSFORM(device3, IDCompositionDevice3, impl_from_IDCompositionDevice3)

DCOMP_DEVICE_CREATE_SCALE_TRANSFORM(device3, IDCompositionDevice3, impl_from_IDCompositionDevice3)

DCOMP_DEVICE_CREATE_ROTATE_TRANSFORM(device3, IDCompositionDevice3, impl_from_IDCompositionDevice3)

DCOMP_DEVICE_CREATE_SKEW_TRANSFORM(device3, IDCompositionDevice3, impl_from_IDCompositionDevice3)

DCOMP_DEVICE_CREATE_MATRIX_TRANSFORM(device3, IDCompositionDevice3, impl_from_IDCompositionDevice3)

static HRESULT STDMETHODCALLTYPE dcomp_device3_CreateTransformGroup(IDCompositionDevice3 *iface,
        IDCompositionTransform **transforms, UINT elements, IDCompositionTransform **transform_group)
{
    FIXME("iface %p, transform_group %p stub!\n", iface, transform_group);
    return E_NOTIMPL;
}

DCOMP_DEVICE_CREATE_TRANSLATE_TRANSFORM_3D(device3, IDCompositionDevice3, impl_from_IDCompositionDevice3)

DCOMP_DEVICE_CREATE_SCALE_TRANSFORM_3D(device3, IDCompositionDevice3, impl_from_IDCompositionDevice3)

DCOMP_DEVICE_CREATE_ROTATE_TRANSFORM_3D(device3, IDCompositionDevice3, impl_from_IDCompositionDevice3)

DCOMP_DEVICE_CREATE_MATRIX_TRANSFORM_3D(device3, IDCompositionDevice3, impl_from_IDCompositionDevice3)

static HRESULT STDMETHODCALLTYPE dcomp_device3_CreateTransform3DGroup(IDCompositionDevice3 *iface,
        IDCompositionTransform3D **transforms_3d, UINT elements, IDCompositionTransform3D **transform_3d_group)
{
    FIXME("iface %p, transform_3d_group %p stub!\n", iface, transform_3d_group);
    return E_NOTIMPL;
}

DCOMP_DEVICE_CREATE_EFFECT_GROUP(device3, IDCompositionDevice3, impl_from_IDCompositionDevice3)

DCOMP_DEVICE_CREATE_RECTANGLE_CLIP(device3, IDCompositionDevice3, impl_from_IDCompositionDevice3)

DCOMP_DEVICE_CREATE_ANIMATION(device3, IDCompositionDevice3, impl_from_IDCompositionDevice3)

static HRESULT STDMETHODCALLTYPE dcomp_device3_CreateGaussianBlurEffect(IDCompositionDevice3 *iface,
        IDCompositionGaussianBlurEffect **effect)
{
    FIXME("iface %p, effect %p stub!\n", iface, effect);
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE dcomp_device3_CreateBrightnessEffect(IDCompositionDevice3 *iface,
        IDCompositionBrightnessEffect **effect)
{
    FIXME("iface %p, effect %p stub!\n", iface, effect);
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE dcomp_device3_CreateColorMatrixEffect(IDCompositionDevice3 *iface,
        IDCompositionColorMatrixEffect **effect)
{
    FIXME("iface %p, effect %p stub!\n", iface, effect);
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE dcomp_device3_CreateShadowEffect(IDCompositionDevice3 *iface,
        IDCompositionShadowEffect **effect)
{
    FIXME("iface %p, effect %p stub!\n", iface, effect);
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE dcomp_device3_CreateHueRotationEffect(IDCompositionDevice3 *iface,
        IDCompositionHueRotationEffect **effect)
{
    FIXME("iface %p, effect %p stub!\n", iface, effect);
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE dcomp_device3_CreateSaturationEffect(IDCompositionDevice3 *iface,
        IDCompositionSaturationEffect **effect)
{
    FIXME("iface %p, effect %p stub!\n", iface, effect);
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE dcomp_device3_CreateTurbulenceEffect(IDCompositionDevice3 *iface,
        IDCompositionTurbulenceEffect **effect)
{
    FIXME("iface %p, effect %p stub!\n", iface, effect);
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE dcomp_device3_CreateLinearTransferEffect(IDCompositionDevice3 *iface,
        IDCompositionLinearTransferEffect **effect)
{
    FIXME("iface %p, effect %p stub!\n", iface, effect);
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE dcomp_device3_CreateTableTransferEffect(IDCompositionDevice3 *iface,
        IDCompositionTableTransferEffect **effect)
{
    FIXME("iface %p, effect %p stub!\n", iface, effect);
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE dcomp_device3_CreateCompositeEffect(IDCompositionDevice3 *iface,
        IDCompositionCompositeEffect **effect)
{
    FIXME("iface %p, effect %p stub!\n", iface, effect);
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE dcomp_device3_CreateBlendEffect(IDCompositionDevice3 *iface,
        IDCompositionBlendEffect **effect)
{
    FIXME("iface %p, effect %p stub!\n", iface, effect);
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE dcomp_device3_CreateArithmeticCompositeEffect(IDCompositionDevice3 *iface,
        IDCompositionArithmeticCompositeEffect **effect)
{
    FIXME("iface %p, effect %p stub!\n", iface, effect);
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE dcomp_device3_CreateAffineTransform2DEffect(IDCompositionDevice3 *iface,
        IDCompositionAffineTransform2DEffect **effect)
{
    FIXME("iface %p, effect %p stub!\n", iface, effect);
    return E_NOTIMPL;
}

static const struct IDCompositionDevice3Vtbl dcomp_device3_vtbl =
{
    dcomp_device3_QueryInterface,
    dcomp_device3_AddRef,
    dcomp_device3_Release,
    dcomp_device3_Commit,
    dcomp_device3_WaitForCommitCompletion,
    dcomp_device3_GetFrameStatistics,
    dcomp_device3_CreateVisual,
    dcomp_device3_CreateSurfaceFactory,
    dcomp_device3_CreateSurface,
    dcomp_device3_CreateVirtualSurface,
    dcomp_device3_CreateTranslateTransform,
    dcomp_device3_CreateScaleTransform,
    dcomp_device3_CreateRotateTransform,
    dcomp_device3_CreateSkewTransform,
    dcomp_device3_CreateMatrixTransform,
    dcomp_device3_CreateTransformGroup,
    dcomp_device3_CreateTranslateTransform3D,
    dcomp_device3_CreateScaleTransform3D,
    dcomp_device3_CreateRotateTransform3D,
    dcomp_device3_CreateMatrixTransform3D,
    dcomp_device3_CreateTransform3DGroup,
    dcomp_device3_CreateEffectGroup,
    dcomp_device3_CreateRectangleClip,
    dcomp_device3_CreateAnimation,
    dcomp_device3_CreateGaussianBlurEffect,
    dcomp_device3_CreateBrightnessEffect,
    dcomp_device3_CreateColorMatrixEffect,
    dcomp_device3_CreateShadowEffect,
    dcomp_device3_CreateHueRotationEffect,
    dcomp_device3_CreateSaturationEffect,
    dcomp_device3_CreateTurbulenceEffect,
    dcomp_device3_CreateLinearTransferEffect,
    dcomp_device3_CreateTableTransferEffect,
    dcomp_device3_CreateCompositeEffect,
    dcomp_device3_CreateBlendEffect,
    dcomp_device3_CreateArithmeticCompositeEffect,
    dcomp_device3_CreateAffineTransform2DEffect,
};

/* =====================================================================
 * IDCompositionDesktopDevice Implementation
 * ===================================================================== */

DCOMP_DEVICE_QUERY_INTERFACE(desktop_device, IDCompositionDesktopDevice, impl_from_IDCompositionDesktopDevice)

DCOMP_DEVICE_ADDREF(desktop_device, IDCompositionDesktopDevice, impl_from_IDCompositionDesktopDevice)

DCOMP_DEVICE_RELEASE(desktop_device, IDCompositionDesktopDevice, impl_from_IDCompositionDesktopDevice)

DCOMP_DEVICE_COMMIT(desktop_device, IDCompositionDesktopDevice, impl_from_IDCompositionDesktopDevice)

DCOMP_DEVICE_WAIT_FOR_COMMIT_COMPLETION(desktop_device, IDCompositionDesktopDevice, impl_from_IDCompositionDesktopDevice)

DCOMP_DEVICE_GET_FRAME_STATISTICS(desktop_device, IDCompositionDesktopDevice, impl_from_IDCompositionDesktopDevice)

static HRESULT STDMETHODCALLTYPE dcomp_desktop_device_CreateVisual(IDCompositionDesktopDevice *iface,
        IDCompositionVisual2 **visual)
{
    struct dcomp_device *dev = impl_from_IDCompositionDesktopDevice(iface);
    return IDCompositionDevice2_CreateVisual(&dev->IDCompositionDevice2_iface, visual);
}

DCOMP_DEVICE_CREATE_SURFACE_FACTORY(desktop_device, IDCompositionDesktopDevice, impl_from_IDCompositionDesktopDevice)

DCOMP_DEVICE_CREATE_SURFACE(desktop_device, IDCompositionDesktopDevice, impl_from_IDCompositionDesktopDevice)

DCOMP_DEVICE_CREATE_VIRTUAL_SURFACE(desktop_device, IDCompositionDesktopDevice, impl_from_IDCompositionDesktopDevice)

DCOMP_DEVICE_CREATE_TRANSLATE_TRANSFORM(desktop_device, IDCompositionDesktopDevice, impl_from_IDCompositionDesktopDevice)

DCOMP_DEVICE_CREATE_SCALE_TRANSFORM(desktop_device, IDCompositionDesktopDevice, impl_from_IDCompositionDesktopDevice)

DCOMP_DEVICE_CREATE_ROTATE_TRANSFORM(desktop_device, IDCompositionDesktopDevice, impl_from_IDCompositionDesktopDevice)

DCOMP_DEVICE_CREATE_SKEW_TRANSFORM(desktop_device, IDCompositionDesktopDevice, impl_from_IDCompositionDesktopDevice)

DCOMP_DEVICE_CREATE_MATRIX_TRANSFORM(desktop_device, IDCompositionDesktopDevice, impl_from_IDCompositionDesktopDevice)

static HRESULT STDMETHODCALLTYPE dcomp_desktop_device_CreateTransformGroup(IDCompositionDesktopDevice *iface,
        IDCompositionTransform **transforms, UINT elements, IDCompositionTransform **transform_group)
{
    FIXME("iface %p, transform_group %p stub!\n", iface, transform_group);
    return E_NOTIMPL;
}

DCOMP_DEVICE_CREATE_TRANSLATE_TRANSFORM_3D(desktop_device, IDCompositionDesktopDevice, impl_from_IDCompositionDesktopDevice)

DCOMP_DEVICE_CREATE_SCALE_TRANSFORM_3D(desktop_device, IDCompositionDesktopDevice, impl_from_IDCompositionDesktopDevice)

DCOMP_DEVICE_CREATE_ROTATE_TRANSFORM_3D(desktop_device, IDCompositionDesktopDevice, impl_from_IDCompositionDesktopDevice)

DCOMP_DEVICE_CREATE_MATRIX_TRANSFORM_3D(desktop_device, IDCompositionDesktopDevice, impl_from_IDCompositionDesktopDevice)

static HRESULT STDMETHODCALLTYPE dcomp_desktop_device_CreateTransform3DGroup(IDCompositionDesktopDevice *iface,
        IDCompositionTransform3D **transforms_3d, UINT elements, IDCompositionTransform3D **transform_3d_group)
{
    FIXME("iface %p, transform_3d_group %p stub!\n", iface, transform_3d_group);
    return E_NOTIMPL;
}

DCOMP_DEVICE_CREATE_EFFECT_GROUP(desktop_device, IDCompositionDesktopDevice, impl_from_IDCompositionDesktopDevice)

DCOMP_DEVICE_CREATE_RECTANGLE_CLIP(desktop_device, IDCompositionDesktopDevice, impl_from_IDCompositionDesktopDevice)

DCOMP_DEVICE_CREATE_ANIMATION(desktop_device, IDCompositionDesktopDevice, impl_from_IDCompositionDesktopDevice)

static HRESULT STDMETHODCALLTYPE dcomp_desktop_device_CreateTargetForHwnd(IDCompositionDesktopDevice *iface,
        HWND hwnd, BOOL topmost, IDCompositionTarget **target)
{
    struct dcomp_device *dev = impl_from_IDCompositionDesktopDevice(iface);
    struct dcomp_target *obj;
    HRESULT hr;

    TRACE("iface %p, hwnd %p, topmost %d, target %p.\n", iface, hwnd, topmost, target);

    if (!target || !hwnd || hwnd == GetDesktopWindow())
        return E_INVALIDARG;

    if (SUCCEEDED(hr = dcomp_target_create(dev, hwnd, topmost, &obj)))
        *target = &obj->IDCompositionTarget_iface;

    return hr;
}

static HRESULT STDMETHODCALLTYPE dcomp_desktop_device_CreateSurfaceFromHandle(IDCompositionDesktopDevice *iface,
        HANDLE handle, IUnknown **surface)
{
    FIXME("iface %p, handle %p, surface %p stub!\n", iface, handle, surface);
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE dcomp_desktop_device_CreateSurfaceFromHwnd(IDCompositionDesktopDevice *iface,
        HWND hwnd, IUnknown **surface)
{
    FIXME("iface %p, hwnd %p, surface %p stub!\n", iface, hwnd, surface);
    return E_NOTIMPL;
}

/* =====================================================================
 * Shared visuals, as the Windows App Runtime uses them
 *
 * The Windows App Runtime makes a visual that several parties see in two steps (observed in a trace of Notepad on Windows 11):
 * DCompositionCreateSharedVisualHandle (export 1040) gives a handle, and a private method of the device, slot 29 of the interface of
 * IDCompositionDesktopDevice (after the three methods the public interface ends with), opens that handle as an IDCompositionVisual or
 * as an IDCompositionTarget. Observed on Windows 11 (tests/uwp/alpc/wintrace.c): the handle is a kernel object, the device is the one
 * DCompositionCreateDevice3 returns, the same handle opened twice gives a visual and then a target. There is no system compositor to
 * share with here: a handle stands for one visual of this process and device (made on the first open), and a target opened from a
 * handle is a portal into that visual: what is committed as the target's root is shown inside the visual. In Notepad the UI thread
 * makes the handle, opens it as a visual and puts the visual into the tree of its window's target; the compositor of the Windows
 * App SDK opens a duplicate of the handle as a target on its own device and sets the root of its scene (title, tabs, status bar)
 * there. A handle is found by its kernel object (a duplicate is the same visual), not by its value.
 * ===================================================================== */

/* A published snapshot of the committed tree of a portal target: the layers that tree is collected to, relative to its root,
 * with a reference to each surface and to nothing else (docs/uwp/PORTAL_SNAPSHOT_DESIGN.md in WineExplorer). It never changes
 * once published. It is freed where its last reference goes, never under the shared lock; the last Release of a surface takes
 * no lock, so that may be under any device's lock. */
struct dcomp_portal_snapshot
{
    LONG refcount;
    /* the input sinks of the visuals of the portal tree (handle values, no references) */
    HANDLE sinks[DCOMP_MAX_INPUT_SINKS];
    unsigned int sink_count;
    unsigned int layer_count;
    struct wine_dcomp_layer_desc layers[];
};

/* A kernel object made by DCompositionCreateSharedVisualHandle. It is in the registry of the process while a handle of the
 * caller's to it is open (the registry holds a reference then); its visuals and its portal target hold references too. */
struct dcomp_share
{
    LONG refcount;
    struct list entry;      /* in dcomp_share_registry while listed */
    HANDLE object;          /* a private duplicate of the handle: its kernel object names the share */
    struct list visuals;    /* struct dcomp_visual share_entry (one at a time); no references */
    LONG visual_device;     /* the serial of the device that opened it as a visual first: the only one that may, 0 before */
    BOOL target_opened;     /* an object opens as a target once (Windows 11: E_ACCESSDENIED after that, also after release) */
    BOOL target_alive;      /* the portal target has references */
    /* published by the portal target's device, or NULL; it stays after the target is released (Windows 11 shows it still), and
     * goes when neither a visual nor the target is left */
    struct dcomp_portal_snapshot *snapshot;
};

static LONG dcomp_device_serial;
static struct list dcomp_share_registry = LIST_INIT(dcomp_share_registry);
/* A leaf lock, taken after a device's lock and never before one. Under it pointers are followed, references counted (a last
 * reference is never released under it) and lists changed; only opening a handle and making one also query the server under it
 * (the registry's lookup and sweep). */
static SRWLOCK dcomp_shared_lock = SRWLOCK_INIT;

static void dcomp_shared_lock_acquire(void)
{
    AcquireSRWLockExclusive(&dcomp_shared_lock);
}

static void dcomp_shared_lock_release(void)
{
    ReleaseSRWLockExclusive(&dcomp_shared_lock);
}

static BOOL dcomp_same_object(HANDLE a, HANDLE b)
{
    return a == b || !NtCompareObjects(a, b);
}

/* not under the shared lock */
static void dcomp_snapshot_release(struct dcomp_portal_snapshot *snapshot)
{
    unsigned int i;

    if (!snapshot || InterlockedDecrement(&snapshot->refcount)) return;
    for (i = 0; i < snapshot->layer_count; ++i)
        if (snapshot->layers[i].content) IUnknown_Release(snapshot->layers[i].content);
    free(snapshot);
}

/* With the shared lock held, when a visual of the share or its target is gone: with neither left, nothing shows the snapshot any
 * more; it is returned, to be released after the lock is left. */
static struct dcomp_portal_snapshot *dcomp_share_unused_snapshot_locked(struct dcomp_share *share)
{
    struct dcomp_portal_snapshot *snapshot = NULL;

    if (list_empty(&share->visuals) && !share->target_alive)
    {
        snapshot = share->snapshot;
        share->snapshot = NULL;
    }
    return snapshot;
}

/* the last reference of a visual opened from a share is gone: with the shared lock held */
static struct dcomp_portal_snapshot *dcomp_share_remove_visual_locked(struct dcomp_visual *visual)
{
    list_remove(&visual->share_entry);
    return dcomp_share_unused_snapshot_locked(visual->share);
}

/* with no shared lock held */
static void dcomp_share_release(struct dcomp_share *share)
{
    if (InterlockedDecrement(&share->refcount)) return;
    dcomp_snapshot_release(share->snapshot);
    CloseHandle(share->object);
    free(share);
}

/* With the shared lock held: the shares whose handles the caller has all closed (the share's duplicate is the only handle left)
 * leave the registry; their registry references are moved to dropped, to be released after the lock is left. A share still
 * linked to visuals or a target lives on, but nothing can open it any more. */
static void dcomp_share_sweep_locked(struct list *dropped)
{
    struct dcomp_share *share, *next;
    OBJECT_BASIC_INFORMATION info;

    LIST_FOR_EACH_ENTRY_SAFE(share, next, &dcomp_share_registry, struct dcomp_share, entry)
    {
        if (NtQueryObject(share->object, ObjectBasicInformation, &info, sizeof(info), NULL) || info.HandleCount > 1) continue;
        TRACE("share %p: no handle of the caller's is left.\n", share);
        list_remove(&share->entry);
        list_add_tail(dropped, &share->entry);
    }
}

static void dcomp_share_release_dropped(struct list *dropped)
{
    struct dcomp_share *share, *next;

    LIST_FOR_EACH_ENTRY_SAFE(share, next, dropped, struct dcomp_share, entry)
    {
        list_remove(&share->entry);
        dcomp_share_release(share);
    }
}

/* With the shared lock held: the share of a handle of DCompositionCreateSharedVisualHandle, found by its kernel object (a
 * duplicate is the same share), or NULL for any other handle (Windows 11 refuses those with E_HANDLE). The only place that
 * compares objects: opening a handle links visuals and targets to their share, later lookups follow the pointers. */
static struct dcomp_share *dcomp_share_find_locked(HANDLE handle)
{
    struct dcomp_share *share;

    if (!handle || handle == INVALID_HANDLE_VALUE) return NULL;
    LIST_FOR_EACH_ENTRY(share, &dcomp_share_registry, struct dcomp_share, entry)
        if (dcomp_same_object(share->object, handle)) return share;
    return NULL;
}

static BOOL dcomp_share_known(HANDLE handle)
{
    BOOL known;

    AcquireSRWLockExclusive(&dcomp_shared_lock);
    known = !!dcomp_share_find_locked(handle);
    ReleaseSRWLockExclusive(&dcomp_shared_lock);
    return known;
}

/* With the shared lock held: the devices of the share's visuals, with a reference each, added to viewers once. A visual in the
 * list has references (its last Release unlinks it under this lock), and a visual holds its device. */
static void dcomp_share_get_viewers_locked(struct dcomp_share *share, struct dcomp_device **viewers, unsigned int *count)
{
    struct dcomp_visual *visual;
    unsigned int i;

    LIST_FOR_EACH_ENTRY(visual, &share->visuals, struct dcomp_visual, share_entry)
    {
        for (i = 0; i < *count && viewers[i] != visual->device; ++i) {}
        if (i < *count) continue;
        if (*count == DCOMP_MAX_VIEWERS)
        {
            WARN("More than %u devices show portals of one commit; some are not redrawn.\n", DCOMP_MAX_VIEWERS);
            break;
        }
        IDCompositionDevice_AddRef(&visual->device->IDCompositionDevice_iface);
        viewers[(*count)++] = visual->device;
    }
}

/* A viewer's collection: the snapshot published for the shared visual is appended after the visual's content layer and before its
 * children (inside the visual's subtree), under the visual's world matrix. A clip is tested per pixel in its layer's own space,
 * so clips stay exact under any transform. The scene keeps a reference to the snapshot. A snapshot that does not fit is left out;
 * while a snapshot is built, a nested one is cut at the layer limit instead. Another device's lock is never taken. */
static void dcomp_collect_share(struct dcomp_visual *visual, const D2D_MATRIX_3X2_F *matrix,
        struct dcomp_collect_context *ctx)
{
    unsigned int base = ctx->scene.layer_count, count, i;
    struct dcomp_portal_snapshot *snapshot;

    AcquireSRWLockExclusive(&dcomp_shared_lock);
    if ((snapshot = visual->share->snapshot)) InterlockedIncrement(&snapshot->refcount);
    ReleaseSRWLockExclusive(&dcomp_shared_lock);
    if (!snapshot) return;
    /* the window that shows this portal shows its islands' input sinks too (a snapshot is immutable) */
    for (i = 0; i < snapshot->sink_count; ++i) dcomp_collect_add_sink(ctx, snapshot->sinks[i]);

    count = snapshot->layer_count;
    if (count > WINE_DCOMP_MAX_LAYERS - base)
    {
        static LONG once;

        if (!ctx->building)
        {
            if (!InterlockedExchange(&once, 1))
                WARN("Leaving out the portal of visual %p: its %u layers do not fit the scene.\n", visual, count);
            dcomp_snapshot_release(snapshot);
            return;
        }
        if (!InterlockedExchange(&once, 1))
            WARN("Cutting the nested portal of visual %p to %u of %u layers.\n", visual, WINE_DCOMP_MAX_LAYERS - base, count);
        count = WINE_DCOMP_MAX_LAYERS - base;
    }
    for (i = 0; i < count; ++i)
    {
        const struct wine_dcomp_layer_desc *src = &snapshot->layers[i];
        struct wine_dcomp_layer_desc *dst = &ctx->scene.layers[base + i];

        *dst = *src;
        dst->m11 = src->m11 * matrix->_11 + src->m12 * matrix->_21;
        dst->m12 = src->m11 * matrix->_12 + src->m12 * matrix->_22;
        dst->m21 = src->m21 * matrix->_11 + src->m22 * matrix->_21;
        dst->m22 = src->m21 * matrix->_12 + src->m22 * matrix->_22;
        dst->m31 = src->m31 * matrix->_11 + src->m32 * matrix->_21 + matrix->_31;
        dst->m32 = src->m31 * matrix->_12 + src->m32 * matrix->_22 + matrix->_32;
        dst->subtree_end = base + min(src->subtree_end, count);
        ctx->from_portal[base + i] = TRUE;
    }
    ctx->scene.layer_count = base + count;
    /* every snapshot kept adds a layer at least, so there is room */
    if (count) ctx->snapshots[ctx->snapshot_count++] = snapshot;
    else dcomp_snapshot_release(snapshot);
}

/* In the Commit of the portal target's device, under its lock, after the tree switch succeeded: the target's committed tree is
 * collected to a snapshot and published in its share (a root of NULL publishes NULL), and the devices of the share's visuals are
 * added to viewers. A nested shared visual's snapshot is copied in (flattened), so a snapshot refers to surfaces only. Every
 * Commit publishes: a surface drawn since the last one is only shown after a Commit of its device. */
static void dcomp_portal_publish(struct dcomp_target *target, LONGLONG now_100ns,
        struct dcomp_device **viewers, unsigned int *viewer_count)
{
    D2D_MATRIX_3X2_F ident = {1,0,0,1,0,0};
    struct dcomp_portal_snapshot *snapshot = NULL, *old;
    struct dcomp_share *share = target->share;
    struct dcomp_collect_context *ctx;
    unsigned int i;

    if (target->active_root)
    {
        if (!(ctx = calloc(1, sizeof(*ctx))))
        {
            ERR("Out of memory, portal %p keeps its previous snapshot.\n", target);
            return;
        }
        ctx->active = TRUE;
        ctx->building = TRUE;
        dcomp_collect_pending(target->active_root, &ident, 1, DCOMPOSITION_OPACITY_MODE_LAYER,
                DCOMPOSITION_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR, DCOMPOSITION_BORDER_MODE_HARD, now_100ns, ctx);
        if ((snapshot = malloc(offsetof(struct dcomp_portal_snapshot, layers[ctx->scene.layer_count]))))
        {
            snapshot->refcount = 1;
            snapshot->sink_count = ctx->sink_count;
            memcpy(snapshot->sinks, ctx->sinks, ctx->sink_count * sizeof(*snapshot->sinks));
            snapshot->layer_count = ctx->scene.layer_count;
            memcpy(snapshot->layers, ctx->scene.layers, snapshot->layer_count * sizeof(*snapshot->layers));
            for (i = 0; i < snapshot->layer_count; ++i)
            {
                IUnknown *content = snapshot->layers[i].content;
                IDCompositionSurface *surface;

                if (!content) continue;
                if (SUCCEEDED(IUnknown_QueryInterface(content, &IID_IDCompositionSurface, (void **)&surface)))
                {
                    IDCompositionSurface_Release(surface);
                    IUnknown_AddRef(content);
                }
                else
                {
                    /* a viewer would bind the portal device's producer to its window, where that device could revoke it;
                     * logged once per device */
                    if (!target->device->portal_swapchain_logged)
                    {
                        target->device->portal_swapchain_logged = TRUE;
                        FIXME("device %p: a swap chain in a portal is not shown.\n", target->device);
                    }
                    snapshot->layers[i].content = NULL;
                }
            }
        }
        for (i = 0; i < ctx->snapshot_count; ++i) dcomp_snapshot_release(ctx->snapshots[i]);
        free(ctx);
        if (!snapshot)
        {
            ERR("Out of memory, portal %p keeps its previous snapshot.\n", target);
            return;
        }
    }
    else if (!share->snapshot) return;   /* nothing was shown, nothing is: no redraw (only this device writes the snapshot) */

    TRACE("portal %p publishes snapshot %p, %u layers.\n", target, snapshot, snapshot ? snapshot->layer_count : 0);
    AcquireSRWLockExclusive(&dcomp_shared_lock);
    old = share->snapshot;
    share->snapshot = snapshot;
    if (viewers) dcomp_share_get_viewers_locked(share, viewers, viewer_count);
    ReleaseSRWLockExclusive(&dcomp_shared_lock);
    dcomp_snapshot_release(old);
}

/* A released portal target: its last published snapshot stays in the share and is still shown (measured on Windows 11: what a
 * released portal target committed last stays visible in the shared visual, also after the viewer commits, takes the visual out
 * and puts it back; only a root of NULL committed before takes it away). With no lock held. */
static void dcomp_portal_target_unlink(struct dcomp_target *target)
{
    struct dcomp_share *share = target->share;
    struct dcomp_portal_snapshot *unused;

    AcquireSRWLockExclusive(&dcomp_shared_lock);
    share->target_alive = FALSE;
    unused = dcomp_share_unused_snapshot_locked(share);
    ReleaseSRWLockExclusive(&dcomp_shared_lock);
    dcomp_snapshot_release(unused);
    target->share = NULL;
    dcomp_share_release(share);
}

/* the snapshots a window target's scene showed, released with the target (with no lock held) */
static void dcomp_target_release_shown(struct dcomp_target *target)
{
    unsigned int i;

    for (i = 0; i < target->shown_count; ++i) dcomp_snapshot_release(target->shown[i]);
    free(target->shown);
    target->shown = NULL;
    target->shown_count = 0;
}

/* One visual per object at a time, on the device that opened it first: while a visual opened from the object lives, another open is
 * refused, and another device is refused also after that (Windows 11: E_ACCESSDENIED, tests/uwp/alpc/dcomp-sharedopen-probe.c).
 * Once the visual is released, the first device opens the object as a visual again. */
static HRESULT dcomp_shared_open_visual(struct dcomp_device *dev, HANDLE handle, REFIID iid, void **out)
{
    struct dcomp_visual *visual = NULL;
    struct dcomp_share *share;
    struct list dropped;
    BOOL created = FALSE;
    HRESULT hr;

    list_init(&dropped);
    /* the check and the insert are one step under the lock, so of two opens at the same time one is refused */
    AcquireSRWLockExclusive(&dcomp_shared_lock);
    dcomp_share_sweep_locked(&dropped);
    if (!(share = dcomp_share_find_locked(handle))) hr = E_HANDLE;
    else if (!list_empty(&share->visuals) || (share->visual_device && share->visual_device != dev->serial)) hr = E_ACCESSDENIED;
    else
    {
        if (SUCCEEDED(hr = dcomp_visual_create(dev, &visual)))
        {
            share->visual_device = dev->serial;
            created = TRUE;
            InterlockedIncrement(&share->refcount);
            visual->share = share;
            list_add_tail(&share->visuals, &visual->share_entry);
            hr = IDCompositionVisual2_QueryInterface(&visual->IDCompositionVisual2_iface, iid, out);
        }
    }
    ReleaseSRWLockExclusive(&dcomp_shared_lock);

    /* the reference of dcomp_visual_create belongs to the caller now; releasing it takes the lock, so it is done outside (the
     * caller's reference from the query is still held, or this release ends the visual when the query failed) */
    if (created) IDCompositionVisual2_Release(&visual->IDCompositionVisual2_iface);
    dcomp_share_release_dropped(&dropped);
    return hr;
}

/* A target that no window backs, a portal: its device publishes snapshots of what it commits as its root, and the visuals opened
 * from the same object show them (dcomp_portal_publish, dcomp_collect_share). */
static HRESULT dcomp_shared_open_target(struct dcomp_device *dev, HANDLE handle, REFIID iid, void **out)
{
    struct dcomp_target *target;
    struct dcomp_share *share;
    struct list dropped;
    HRESULT hr = S_OK;

    if (!(target = calloc(1, sizeof(*target)))) return E_OUTOFMEMORY;
    target->IDCompositionTarget_iface.lpVtbl = &dcomp_target_vtbl;
    target->refcount = 1;
    target->device = dev;

    list_init(&dropped);
    AcquireSRWLockExclusive(&dcomp_shared_lock);
    dcomp_share_sweep_locked(&dropped);
    if (!(share = dcomp_share_find_locked(handle))) hr = E_HANDLE;
    else if (share->target_opened) hr = E_ACCESSDENIED;
    else
    {
        share->target_opened = TRUE;
        share->target_alive = TRUE;
        InterlockedIncrement(&share->refcount);
        target->share = share;
    }
    ReleaseSRWLockExclusive(&dcomp_shared_lock);
    dcomp_share_release_dropped(&dropped);
    if (FAILED(hr))
    {
        free(target);
        return hr;
    }

    IDCompositionDevice_AddRef(&dev->IDCompositionDevice_iface);
    EnterCriticalSection(&dev->cs);
    list_add_tail(&dev->portal_targets, &target->entry);
    LeaveCriticalSection(&dev->cs);
    hr = IDCompositionTarget_QueryInterface(&target->IDCompositionTarget_iface, iid, out);
    IDCompositionTarget_Release(&target->IDCompositionTarget_iface);
    return hr;
}

/* Methods 29 (opens a shared object) and 46 are known. The argument counts of the others are not: guessed, a stdcall stub corrupts the
 * stack on i386, so calling one raises the stub exception instead of returning. */
#define DCOMP_PRIVATE_STUB(n) \
static void STDMETHODCALLTYPE dcomp_desktop_device_private##n(void) \
{ \
    ULONG_PTR args[2] = {(ULONG_PTR)L"dcomp.dll", (ULONG_PTR)"desktop device private method " #n}; \
    ERR("desktop device private method " #n " is not implemented\n"); \
    RaiseException(0x80000100 /* EXCEPTION_WINE_STUB */, EXCEPTION_NONCONTINUABLE, 2, args); \
}
DCOMP_PRIVATE_STUB(27) DCOMP_PRIVATE_STUB(28) DCOMP_PRIVATE_STUB(30) DCOMP_PRIVATE_STUB(31) DCOMP_PRIVATE_STUB(32)
DCOMP_PRIVATE_STUB(33) DCOMP_PRIVATE_STUB(34) DCOMP_PRIVATE_STUB(35) DCOMP_PRIVATE_STUB(36) DCOMP_PRIVATE_STUB(37)
DCOMP_PRIVATE_STUB(38) DCOMP_PRIVATE_STUB(39) DCOMP_PRIVATE_STUB(40) DCOMP_PRIVATE_STUB(41) DCOMP_PRIVATE_STUB(42)
DCOMP_PRIVATE_STUB(43) DCOMP_PRIVATE_STUB(44) DCOMP_PRIVATE_STUB(47)
#ifndef __x86_64__
DCOMP_PRIVATE_STUB(45)
#endif

/* Method 46 of the batch-query interface ({28d6ad3d-...}, the very interface of the desktop device) takes one pointer (on 32-bit Windows 11 it
 * removes 8 bytes: the interface and one argument) and stores a dword in it: the id of the newest batch of changes that the composition has
 * completed. Measured on Windows 11 (tests/uwp/alpc/dcomp-dslot32.cpp; a trace of the composition engine of the Windows App Runtime shows the
 * value rise 1, 1, 2, 3, 3, 4, 4 as it submits batches): 0 on a device nothing was submitted to; the second dword of an eight-byte block is
 * not touched. Here each Commit submits a batch and completes it before it returns, so the answer counts the Commits of the device
 * (from 0) and equals that of method 45. (Windows reads 1 in Notepad before its first Commit and lags one batch behind; neither is
 * needed by the compositor, which commits either way. The other registers of the call that a trace shows belong to the caller.) */
#ifdef __x86_64__
/* Method 45 stores the id of the newest batch submitted to the composition. Measured on 64-bit Windows 11 (wintrace dcomp.dll!desktop[45]
 * and [46] in Notepad): the dword rises 3, 4, 5, ... with each submitted batch (one per Commit), and method 46 (completed) follows it one
 * step behind. Here it counts the Commits of the device, which complete before Commit returns: nothing is outstanding. Its size on the
 * stack of i386 is not measured, so 32-bit callers still get the stub exception. */
static HRESULT STDMETHODCALLTYPE dcomp_desktop_device_private45(IDCompositionDesktopDevice *iface, DWORD *submitted)
{
    HRESULT hr = S_OK;

    TRACE("iface %p, submitted %p.\n", iface, submitted);

    if (!submitted) return E_POINTER;

    __TRY
    {
        *submitted = ReadNoFence(&impl_from_IDCompositionDesktopDevice(iface)->batch);
    }
    __EXCEPT_PAGE_FAULT
    {
        hr = E_POINTER;
    }
    __ENDTRY

    return hr;
}
#endif

static HRESULT STDMETHODCALLTYPE dcomp_desktop_device_private46(IDCompositionDesktopDevice *iface, DWORD *completed)
{
    HRESULT hr = S_OK;

    TRACE("iface %p, completed %p.\n", iface, completed);

    if (!completed) return E_POINTER;

    __TRY
    {
        *completed = ReadNoFence(&impl_from_IDCompositionDesktopDevice(iface)->batch);
    }
    __EXCEPT_PAGE_FAULT
    {
        hr = E_POINTER;
    }
    __ENDTRY

    return hr;
}

static HRESULT STDMETHODCALLTYPE dcomp_desktop_device_OpenSharedObject(IDCompositionDesktopDevice *iface, HANDLE handle,
        REFIID iid, void **out)
{
    struct dcomp_device *dev = impl_from_IDCompositionDesktopDevice(iface);

    TRACE("iface %p, handle %p, iid %s, out %p.\n", iface, handle, debugstr_guid(iid), out);

    if (!out) return E_POINTER;
    *out = NULL;
    if (!iid) return E_INVALIDARG;

    /* only a handle of DCompositionCreateSharedVisualHandle opens (Windows 11: anything else, a closed handle too, is E_HANDLE) */
    if (IsEqualGUID(iid, &IID_IDCompositionTarget)) return dcomp_shared_open_target(dev, handle, iid, out);
    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IDCompositionVisual)
            || IsEqualGUID(iid, &IID_IDCompositionVisual2))
        return dcomp_shared_open_visual(dev, handle, iid, out);
    if (!dcomp_share_known(handle)) return E_HANDLE;

    /* Windows 11 answers E_INVALIDARG for another interface (IDispatch) */
    WARN("Unsupported interface %s.\n", debugstr_guid(iid));
    return E_INVALIDARG;
}

/* the interface of IDCompositionDesktopDevice and its private methods, in the order of the vtable */
struct dcomp_desktop_device_ext_vtbl
{
    struct IDCompositionDesktopDeviceVtbl base;
    void *private_methods[21];   /* slots 27 to 47 */
};

/* OpenSharedObject is private_methods[2]; other modules call it by its slot (include/wine/dcomp_shared.h) */
C_ASSERT( offsetof(struct dcomp_desktop_device_ext_vtbl, private_methods[2])
          == WINE_DCOMP_OPEN_SHARED_OBJECT_SLOT * sizeof(void *) );

static const struct dcomp_desktop_device_ext_vtbl dcomp_desktop_device_ext_vtbl =
{
{
    dcomp_desktop_device_QueryInterface,
    dcomp_desktop_device_AddRef,
    dcomp_desktop_device_Release,
    dcomp_desktop_device_Commit,
    dcomp_desktop_device_WaitForCommitCompletion,
    dcomp_desktop_device_GetFrameStatistics,
    dcomp_desktop_device_CreateVisual,
    dcomp_desktop_device_CreateSurfaceFactory,
    dcomp_desktop_device_CreateSurface,
    dcomp_desktop_device_CreateVirtualSurface,
    dcomp_desktop_device_CreateTranslateTransform,
    dcomp_desktop_device_CreateScaleTransform,
    dcomp_desktop_device_CreateRotateTransform,
    dcomp_desktop_device_CreateSkewTransform,
    dcomp_desktop_device_CreateMatrixTransform,
    dcomp_desktop_device_CreateTransformGroup,
    dcomp_desktop_device_CreateTranslateTransform3D,
    dcomp_desktop_device_CreateScaleTransform3D,
    dcomp_desktop_device_CreateRotateTransform3D,
    dcomp_desktop_device_CreateMatrixTransform3D,
    dcomp_desktop_device_CreateTransform3DGroup,
    dcomp_desktop_device_CreateEffectGroup,
    dcomp_desktop_device_CreateRectangleClip,
    dcomp_desktop_device_CreateAnimation,
    dcomp_desktop_device_CreateTargetForHwnd,
    dcomp_desktop_device_CreateSurfaceFromHandle,
    dcomp_desktop_device_CreateSurfaceFromHwnd,
},
{
    /* OpenSharedObject is slot WINE_DCOMP_OPEN_SHARED_OBJECT_SLOT (29) for its callers in other modules: keep its place */
    dcomp_desktop_device_private27, dcomp_desktop_device_private28, dcomp_desktop_device_OpenSharedObject,
    dcomp_desktop_device_private30, dcomp_desktop_device_private31, dcomp_desktop_device_private32,
    dcomp_desktop_device_private33, dcomp_desktop_device_private34, dcomp_desktop_device_private35,
    dcomp_desktop_device_private36, dcomp_desktop_device_private37, dcomp_desktop_device_private38,
    dcomp_desktop_device_private39, dcomp_desktop_device_private40, dcomp_desktop_device_private41,
    dcomp_desktop_device_private42, dcomp_desktop_device_private43, dcomp_desktop_device_private44,
    dcomp_desktop_device_private45, dcomp_desktop_device_private46, dcomp_desktop_device_private47,
},
};

static HRESULT dcomp_device_create(int version, IUnknown *rendering_device, REFIID iid, void **device)
{
    struct dcomp_device *dev;
    HRESULT hr;

    if (!device)
        return E_INVALIDARG;

    if (!(dev = calloc(1, sizeof(*dev))))
        return E_OUTOFMEMORY;

    dev->IDCompositionDevice_iface.lpVtbl = &dcomp_device_vtbl;
    dev->IDCompositionDevice2_iface.lpVtbl = &dcomp_device2_vtbl;
    dev->IDCompositionDevice3_iface.lpVtbl = &dcomp_device3_vtbl;
    dev->IDCompositionDesktopDevice_iface.lpVtbl = &dcomp_desktop_device_ext_vtbl.base;
    dev->commit_iface = dcomp_commit_vtbl;
    dev->version = version;
    dev->refcount = 1;
    dev->serial = InterlockedIncrement(&dcomp_device_serial);
    list_init(&dev->targets);
    list_init(&dev->portal_targets);
    InitializeCriticalSection(&dev->cs);

    if (rendering_device)
        dcomp_hold_rendering_device(rendering_device, &dev->rendering_device, &dev->rendering_device_iid);

    hr = IDCompositionDevice_QueryInterface(&dev->IDCompositionDevice_iface, iid, device);
    IDCompositionDevice_Release(&dev->IDCompositionDevice_iface);
    return hr;
}

/* =====================================================================
 * Exported API Entry Points
 * ===================================================================== */

HRESULT WINAPI DCompositionCreateDevice(IDXGIDevice *dxgi_device, REFIID iid, void **device)
{
    TRACE("dxgi_device %p, iid %s, device %p.\n", dxgi_device, debugstr_guid(iid), device);

    if (!device)
        return E_INVALIDARG;

    if (!IsEqualIID(iid, &IID_IDCompositionDevice))
        return E_NOINTERFACE;

    return dcomp_device_create(1, (IUnknown *)dxgi_device, iid, device);
}

HRESULT WINAPI DCompositionCreateDevice2(IUnknown *rendering_device, REFIID iid, void **device)
{
    TRACE("rendering_device %p, iid %s, device %p.\n", rendering_device, debugstr_guid(iid), device);

    if (!device)
        return E_INVALIDARG;

    if (!IsEqualIID(iid, &IID_IDCompositionDevice)
            && !IsEqualIID(iid, &IID_IDCompositionDesktopDevice))
        return E_NOINTERFACE;

    return dcomp_device_create(2, rendering_device, iid, device);
}

HRESULT WINAPI DCompositionCreateDevice3(IUnknown *rendering_device, REFIID iid, void **device)
{
    TRACE("rendering_device %p, iid %s, device %p.\n", rendering_device, debugstr_guid(iid), device);

    if (!device)
        return E_INVALIDARG;

    if (!IsEqualIID(iid, &IID_IDCompositionDevice)
            && !IsEqualIID(iid, &IID_IDCompositionDesktopDevice))
        return E_NOINTERFACE;

    return dcomp_device_create(3, rendering_device, iid, device);
}

/*
 * Export 1040 of the real dcomp.dll (tests/uwp/alpc/dcomp-exports-probe.c: a GetProcAddress sweep finds the ordinal, and the name
 * DCompositionCreateSharedVisualHandle resolves to the same address); dcompi.dll of the Windows App Runtime asks for it (the Wine
 * loader's message for the missing import names ordinal 1040). The signature is HRESULT (HANDLE *out), measured on Windows 11 with
 * tests/uwp/alpc/dcomp-visualhandle-probe.c: a NULL out is E_INVALIDARG, otherwise the handle is an object of type "Composition".
 * The compositor passes the handle on in a property of a visual; here the handle is an unnamed event, which is what a caller can
 * do with it (duplicate it, close it) until there is a system compositor to share the visual with. (Windows returns an object of
 * the type "Composition", here it is an event: NtQueryObject tells them apart.) The device opens only these handles: on Windows 11
 * a handle of another object (an event, a handle of DCompositionCreateSurfaceHandle, the process) or a closed handle is E_HANDLE
 * (tests/uwp/alpc/dcomp-sharedopen-probe.c). So each event made here has a share in the process's registry, which keeps a duplicate
 * of it; opening a handle finds the share by its kernel object. No name is put into \BaseNamedObjects.
 */
HRESULT WINAPI DCompositionCreateSharedVisualHandle(HANDLE *out)
{
    struct dcomp_share *share;
    struct list dropped;
    HANDLE handle;
    HRESULT hr;

    TRACE("(%p)\n", out);

    if (!out) return E_INVALIDARG;
    *out = NULL;
    if (!(share = calloc(1, sizeof(*share)))) return E_OUTOFMEMORY;
    if (!(handle = CreateEventW(NULL, TRUE, FALSE, NULL)))
    {
        hr = HRESULT_FROM_WIN32(GetLastError());
        free(share);
        return hr;
    }
    if (!DuplicateHandle(GetCurrentProcess(), handle, GetCurrentProcess(), &share->object, 0, FALSE, DUPLICATE_SAME_ACCESS))
    {
        hr = HRESULT_FROM_WIN32(GetLastError());
        CloseHandle(handle);
        free(share);
        return hr;
    }
    share->refcount = 1;   /* the registry's */
    list_init(&share->visuals);

    /* the shares whose handles were all closed leave the registry first */
    list_init(&dropped);
    AcquireSRWLockExclusive(&dcomp_shared_lock);
    dcomp_share_sweep_locked(&dropped);
    list_add_tail(&dcomp_share_registry, &share->entry);
    ReleaseSRWLockExclusive(&dcomp_shared_lock);
    dcomp_share_release_dropped(&dropped);

    TRACE("share %p, handle %p.\n", share, handle);
    *out = handle;
    return S_OK;
}

/* The compositor clock (documented in the Windows SDK, dcomp.h). Wine has no system compositor, so the clock is a fixed 60 Hz clock
 * of the performance counter: frame N starts at N / 60 seconds. The compositor of the Windows App SDK paces its frames with
 * DCompositionWaitForCompositorClock (on Windows 11 it calls it with no handles and a timeout of 80 ms, and gets 0, the number of
 * handles, at each tick). */
#define DCOMP_CLOCK_HZ 60
#define DCOMP_MAX_WAIT_HANDLES 32   /* DCOMPOSITION_MAX_WAITFORCOMPOSITORCLOCK_OBJECTS */

static UINT64 dcomp_clock_frame(LARGE_INTEGER *freq_out)
{
    LARGE_INTEGER now, freq;

    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&now);
    if (freq_out) *freq_out = freq;
    return (UINT64)now.QuadPart * DCOMP_CLOCK_HZ / (UINT64)freq.QuadPart;
}

DWORD WINAPI DCompositionWaitForCompositorClock(UINT count, const HANDLE *handles, DWORD timeout)
{
    LARGE_INTEGER freq, now;
    UINT64 frame, next_tick;
    DWORD to_tick, ret;

    TRACE("count %u, handles %p, timeout %lu.\n", count, handles, timeout);

    if (count > DCOMP_MAX_WAIT_HANDLES || (count && !handles))
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return WAIT_FAILED;
    }

    frame = dcomp_clock_frame(&freq);
    QueryPerformanceCounter(&now);
    next_tick = (frame + 1) * (UINT64)freq.QuadPart / DCOMP_CLOCK_HZ;
    to_tick = (DWORD)(((next_tick > (UINT64)now.QuadPart ? next_tick - now.QuadPart : 0) * 1000 + freq.QuadPart - 1)
            / freq.QuadPart);

    if (count)
    {
        ret = WaitForMultipleObjects(count, handles, FALSE, min(timeout, to_tick));
        if (ret != WAIT_TIMEOUT) return ret;   /* a handle (or an abandoned mutex), or a failure */
    }
    else Sleep(min(timeout, to_tick));

    return timeout < to_tick ? WAIT_TIMEOUT : count;
}

typedef enum
{
    COMPOSITION_FRAME_ID_CREATED,
    COMPOSITION_FRAME_ID_CONFIRMED,
    COMPOSITION_FRAME_ID_COMPLETED,
} COMPOSITION_FRAME_ID_TYPE;

/* every frame of the clock is created, confirmed and completed at its start here */
HRESULT WINAPI DCompositionGetFrameId(COMPOSITION_FRAME_ID_TYPE type, UINT64 *id)
{
    TRACE("type %d, id %p.\n", type, id);

    if (!id || (unsigned int)type > COMPOSITION_FRAME_ID_COMPLETED) return E_INVALIDARG;
    *id = dcomp_clock_frame(NULL);
    return S_OK;
}

HRESULT WINAPI DCompositionBoostCompositorClock(BOOL enable)
{
    TRACE("enable %d.\n", enable);
    return S_OK;
}

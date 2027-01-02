/* Windows.UI.Composition: the system compositor and its targets
 *
 * Copyright 2026-2027 WineExplorer contributors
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

#define DEFINE_DCOMP_GUIDS
#include "composition_private.h"
#include "wine/dcomp_shared.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(ui);

/*
 * A tree of visuals (compositionvisual.c) is the root of a target. What a program changes is shown together, when its thread
 * gets back to its message loop: the objects here keep the state, and then give DirectComposition (dcomp) what it has become.
 *
 * A target is a window (ICompositorDesktopInterop), or a DirectComposition shared visual handle, which the Windows App SDK uses
 * for the backdrop of a popup (Notepad's menu flyouts, measured at the interface boundary on Windows 10 19045 and Windows 11
 * 26300, tests/uwp/alpc/compositor-target-probe.cpp): through the private interface in composition_private.h, slot 8, as on
 * Windows 10, and slot 4 of the target's. What such a target shows appears inside the visual that the lifted compositor opened
 * from the same handle, which clips it. Its size is not known on this side, so it is taken to be this large: */
#define SHARED_TARGET_SIZE 4096.0f

#define WM_COMPOSITOR_CHANGED WM_APP

struct target
{
    struct comp_object obj;
    ICompositionTarget ICompositionTarget_iface;
    IDesktopWindowTarget IDesktopWindowTarget_iface;
    IDesktopWindowTargetInterop IDesktopWindowTargetInterop_iface;
    IWineCompositorSharedTarget IWineCompositorSharedTarget_iface;
    struct list entry;                  /* in the compositor's targets, no reference */
    IDCompositionTarget *dcomp_target;
    struct visual *root;                /* a reference, or NULL */
    BOOL root_changed, topmost;
    HWND hwnd;                          /* or a shared handle */
};

static CRITICAL_SECTION window_cs;      /* for the way from a message to its compositor */
static CRITICAL_SECTION_DEBUG window_cs_debug =
{
    0, 0, &window_cs, { &window_cs_debug.ProcessLocksList, &window_cs_debug.ProcessLocksList },
    0, 0, { (DWORD_PTR)(__FILE__ ": window_cs") }
};
static CRITICAL_SECTION window_cs = { &window_cs_debug, -1, 0, 0, 0, 0 };

/*
 * what all objects have
 */

static inline struct comp_object *impl_from_ICompositionObject( ICompositionObject *iface )
{
    return CONTAINING_RECORD( iface, struct comp_object, ICompositionObject_iface );
}

static HRESULT WINAPI object_QueryInterface( ICompositionObject *iface, REFIID iid, void **out )
{
    struct comp_object *impl = impl_from_ICompositionObject( iface );

    TRACE( "iface %p, iid %s, out %p\n", iface, debugstr_guid( iid ), out );

    if (!out) return E_POINTER;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_ICompositionObject ))
        *out = &impl->ICompositionObject_iface;
    else if (IsEqualGUID( iid, &IID_IClosable ))
        *out = &impl->IClosable_iface;
    else if (!(*out = impl->class->query( impl, iid )))
    {
        FIXME( "%s: %s not implemented, returning E_NOINTERFACE.\n", debugstr_w( impl->class->name ), debugstr_guid( iid ) );
        return E_NOINTERFACE;
    }
    IUnknown_AddRef( (IUnknown *)*out );
    return S_OK;
}

static ULONG WINAPI object_AddRef( ICompositionObject *iface )
{
    struct comp_object *impl = impl_from_ICompositionObject( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p, ref %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI object_Release( ICompositionObject *iface )
{
    struct comp_object *impl = impl_from_ICompositionObject( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p, ref %lu.\n", iface, ref );
    if (!ref)
    {
        struct compositor *compositor = impl->compositor;

        if (impl->class->destroy) impl->class->destroy( impl );
        free( impl );
        ICompositor_Release( &compositor->ICompositor_iface );
    }
    return ref;
}

static HRESULT WINAPI object_GetIids( ICompositionObject *iface, ULONG *count, IID **iids )
{
    *count = 0;
    *iids = NULL;
    return S_OK;
}

static HRESULT WINAPI object_GetRuntimeClassName( ICompositionObject *iface, HSTRING *name )
{
    const WCHAR *class_name = impl_from_ICompositionObject( iface )->class->name;

    if (!name) return E_POINTER;
    return WindowsCreateString( class_name, wcslen( class_name ), name );
}

static HRESULT WINAPI object_GetTrustLevel( ICompositionObject *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI object_get_Compositor( ICompositionObject *iface, ICompositor **value )
{
    if (!value) return E_POINTER;
    *value = &impl_from_ICompositionObject( iface )->compositor->ICompositor_iface;
    ICompositor_AddRef( *value );
    return S_OK;
}

static HRESULT WINAPI object_get_Dispatcher( ICompositionObject *iface, ICoreDispatcher **value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    if (!value) return E_POINTER;
    *value = NULL;
    return S_OK;
}

static HRESULT WINAPI object_get_Properties( ICompositionObject *iface, ICompositionPropertySet **value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    return E_NOTIMPL;
}

static HRESULT WINAPI object_StartAnimation( ICompositionObject *iface, HSTRING name, ICompositionAnimation *animation )
{
    FIXME( "iface %p, name %s, animation %p stub!\n", iface, debugstr_hstring( name ), animation );
    return E_NOTIMPL;
}

static HRESULT WINAPI object_StopAnimation( ICompositionObject *iface, HSTRING name )
{
    FIXME( "iface %p, name %s stub!\n", iface, debugstr_hstring( name ) );
    return E_NOTIMPL;
}

static const ICompositionObjectVtbl object_vtbl =
{
    COMP_INTERFACE_METHODS( object ),
    object_get_Compositor, object_get_Dispatcher, object_get_Properties, object_StartAnimation, object_StopAnimation,
};

DEFINE_IINSPECTABLE( object_closable, IClosable, struct comp_object, ICompositionObject_iface )

static HRESULT WINAPI object_closable_Close( IClosable *iface )
{
    struct comp_object *impl = impl_from_IClosable( iface );

    TRACE( "iface %p\n", iface );
    if (impl->class->close) impl->class->close( impl );
    return S_OK;
}

static const IClosableVtbl object_closable_vtbl =
{
    COMP_INTERFACE_METHODS( object_closable ),
    object_closable_Close,
};

HRESULT comp_object_create( size_t size, struct compositor *compositor, const struct comp_class *class, void **out )
{
    struct comp_object *object;

    if (!(object = calloc( 1, size ))) return E_OUTOFMEMORY;
    object->ICompositionObject_iface.lpVtbl = &object_vtbl;
    object->IClosable_iface.lpVtbl = &object_closable_vtbl;
    object->ref = 1;
    object->compositor = compositor;
    object->class = class;
    ICompositor_AddRef( &compositor->ICompositor_iface );
    *out = object;
    TRACE( "%p: %s\n", object, debugstr_w( class->name ) );
    return S_OK;
}

/*
 * the compositor's devices
 */

/* Makes the compositor's devices on first use. They are created without the compositor's lock (device creation and the
 * dcomp load take the loader lock); a racing caller's pair is dropped if another one was installed first. */
HRESULT compositor_ensure_devices( struct compositor *compositor )
{
    static const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0 };
    HRESULT (WINAPI *create_device)( IUnknown *rendering_device, REFIID iid, void **device );
    IDCompositionDesktopDevice *dcomp_device = NULL;
    ID3D11Device *d3d_device = NULL;
    BOOL ready, closed;
    HRESULT hr;

    EnterCriticalSection( &compositor->cs );
    ready = !!compositor->dcomp_device;
    closed = compositor->closed;
    LeaveCriticalSection( &compositor->cs );
    if (closed) return RO_E_CLOSED;
    if (ready) return S_OK;

    if (FAILED(hr = D3D11CreateDevice( NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels,
                                       ARRAY_SIZE(levels), D3D11_SDK_VERSION, &d3d_device, NULL, NULL ))
            && FAILED(hr = D3D11CreateDevice( NULL, D3D_DRIVER_TYPE_WARP, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels,
                                              ARRAY_SIZE(levels), D3D11_SDK_VERSION, &d3d_device, NULL, NULL )))
    {
        ERR( "no Direct3D 11 device, hr %#lx\n", hr );
        return hr;
    }
    /* dcomp has no import library */
    if (!(create_device = (void *)GetProcAddress( LoadLibraryW( L"dcomp.dll" ), "DCompositionCreateDevice3" )))
    {
        ERR( "no DCompositionCreateDevice3\n" );
        ID3D11Device_Release( d3d_device );
        return E_NOTIMPL;
    }
    if (FAILED(hr = create_device( (IUnknown *)d3d_device, &IID_IDCompositionDesktopDevice, (void **)&dcomp_device )))
    {
        ERR( "no DirectComposition device, hr %#lx\n", hr );
        ID3D11Device_Release( d3d_device );
        return hr;
    }

    EnterCriticalSection( &compositor->cs );
    if (!compositor->dcomp_device)
    {
        compositor->d3d_device = d3d_device;
        compositor->dcomp_device = dcomp_device;
        d3d_device = NULL;
        dcomp_device = NULL;
    }
    LeaveCriticalSection( &compositor->cs );
    if (dcomp_device) IDCompositionDesktopDevice_Release( dcomp_device );
    if (d3d_device) ID3D11Device_Release( d3d_device );
    return S_OK;
}

/*
 * what was changed is shown
 */

void compositor_changed( struct compositor *compositor )
{
    if (compositor->changed || compositor->closed) return;
    compositor->changed = PostMessageW( compositor->hwnd, WM_COMPOSITOR_CHANGED, 0, 0 );
}

/* ponytail: a target with a relative root follows its window's size at the next change only; watch the window when a program
 * is seen that relies on it */
static HRESULT target_sync( struct target *target )
{
    Vector2 size = { SHARED_TARGET_SIZE, SHARED_TARGET_SIZE };
    IDCompositionVisual *dcomp_visual = NULL;
    HRESULT hr;
    RECT rect;

    if (!target->dcomp_target) return S_OK;
    if (target->hwnd)
    {
        if (!GetClientRect( target->hwnd, &rect )) return S_OK;
        size.X = rect.right;
        size.Y = rect.bottom;
    }
    if (target->root && FAILED(hr = visual_sync( target->root, size, &dcomp_visual ))) return hr;
    if (target->root_changed && FAILED(hr = IDCompositionTarget_SetRoot( target->dcomp_target, dcomp_visual ))) return hr;
    target->root_changed = FALSE;
    return S_OK;
}

static void compositor_show_changes( struct compositor *compositor )
{
    struct target *target;
    HRESULT hr;

    EnterCriticalSection( &compositor->cs );
    compositor->changed = FALSE;
    if (compositor->dcomp_device && !compositor->closed)
    {
        LIST_FOR_EACH_ENTRY( target, &compositor->targets, struct target, entry )
            if (FAILED(hr = target_sync( target ))) ERR( "target %p: hr %#lx\n", target, hr );
        if (FAILED(hr = IDCompositionDesktopDevice_Commit( compositor->dcomp_device ))) ERR( "no commit, hr %#lx\n", hr );
    }
    LeaveCriticalSection( &compositor->cs );
}

static LRESULT WINAPI compositor_wndproc( HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam )
{
    struct compositor *compositor;
    LONG ref = 0;

    if (msg != WM_COMPOSITOR_CHANGED) return DefWindowProcW( hwnd, msg, wparam, lparam );

    EnterCriticalSection( &window_cs );
    /* one that has no reference any more is about to take its address away from here */
    if ((compositor = (struct compositor *)GetWindowLongPtrW( hwnd, GWLP_USERDATA )))
        while ((ref = compositor->ref) && InterlockedCompareExchange( &compositor->ref, ref + 1, ref ) != ref) ;
    LeaveCriticalSection( &window_cs );
    if (!compositor || !ref) return 0;
    compositor_show_changes( compositor );
    ICompositor_Release( &compositor->ICompositor_iface );
    return 0;
}

static BOOL WINAPI register_compositor_class( INIT_ONCE *once, void *param, void **context )
{
    WNDCLASSW class = { .lpfnWndProc = compositor_wndproc, .lpszClassName = L"Wine_UICompositor" };
    HMODULE module;

    /* the class lasts as long as the process, and the library with it */
    GetModuleHandleExW( GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, (const WCHAR *)compositor_wndproc, &module );
    class.hInstance = module;
    return !!RegisterClassW( &class );
}

/*
 * targets
 */

static void target_replace_root( struct target *target, struct visual *root )
{
    struct compositor *compositor = target->obj.compositor;
    struct visual *old;

    EnterCriticalSection( &compositor->cs );
    /* at once: a visual that is a root cannot have a parent, which the old one may get before the next turn */
    if ((old = target->root))
    {
        visual_set_root( old, FALSE );
        if (target->dcomp_target) IDCompositionTarget_SetRoot( target->dcomp_target, NULL );
    }
    target->root = root;
    target->root_changed = TRUE;
    compositor_changed( compositor );
    LeaveCriticalSection( &compositor->cs );
    visual_release( old );
}

/* A visual of another compositor is refused with E_ACCESSDENIED, as on Windows 10. */
static HRESULT target_set_root( struct target *target, IUnknown *root )
{
    struct compositor *compositor = target->obj.compositor;
    struct visual *visual;
    BOOL same, free;
    HRESULT hr;

    if (FAILED(hr = visual_from_unknown( root, compositor, &visual )))
    {
        WARN( "root %p: hr %#lx\n", root, hr );
        return hr;
    }
    EnterCriticalSection( &compositor->cs );
    same = visual == target->root;
    free = same || !visual || visual_set_root( visual, TRUE );
    LeaveCriticalSection( &compositor->cs );
    if (same || !free)
    {
        visual_release( visual );
        return free ? S_OK : E_INVALIDARG;
    }
    target_replace_root( target, visual );
    return S_OK;
}

static void target_close( struct comp_object *object )
{
    struct target *impl = CONTAINING_RECORD( object, struct target, obj );
    struct compositor *compositor = object->compositor;
    IDCompositionTarget *dcomp_target;

    target_replace_root( impl, NULL );
    EnterCriticalSection( &compositor->cs );
    if ((dcomp_target = impl->dcomp_target))
    {
        impl->dcomp_target = NULL;
        IDCompositionDesktopDevice_Commit( compositor->dcomp_device );
    }
    LeaveCriticalSection( &compositor->cs );
    if (dcomp_target) IDCompositionTarget_Release( dcomp_target );
}

static void target_destroy( struct comp_object *object )
{
    struct target *impl = CONTAINING_RECORD( object, struct target, obj );

    target_close( object );
    EnterCriticalSection( &object->compositor->cs );
    list_remove( &impl->entry );
    LeaveCriticalSection( &object->compositor->cs );
}

DEFINE_COMP_INTERFACE( target, ICompositionTarget, struct target )

static HRESULT WINAPI target_get_Root( ICompositionTarget *iface, IVisual **value )
{
    struct target *impl = impl_from_ICompositionTarget( iface );

    if (!value) return E_POINTER;
    EnterCriticalSection( &impl->obj.compositor->cs );
    if ((*value = visual_get_IVisual( impl->root ))) IVisual_AddRef( *value );
    LeaveCriticalSection( &impl->obj.compositor->cs );
    return S_OK;
}

static HRESULT WINAPI target_put_Root( ICompositionTarget *iface, IVisual *value )
{
    TRACE( "iface %p, value %p\n", iface, value );
    return target_set_root( impl_from_ICompositionTarget( iface ), (IUnknown *)value );
}

static const ICompositionTargetVtbl target_vtbl =
{
    COMP_INTERFACE_METHODS( target ),
    target_get_Root, target_put_Root,
};

DEFINE_COMP_INTERFACE( window_target, IDesktopWindowTarget, struct target )

static HRESULT WINAPI window_target_get_IsTopmost( IDesktopWindowTarget *iface, boolean *value )
{
    if (!value) return E_POINTER;
    *value = impl_from_IDesktopWindowTarget( iface )->topmost;
    return S_OK;
}

static const IDesktopWindowTargetVtbl window_target_vtbl =
{
    COMP_INTERFACE_METHODS( window_target ),
    window_target_get_IsTopmost,
};

DEFINE_COMP_UNKNOWN( window_target_interop, IDesktopWindowTargetInterop, struct target, obj.ICompositionObject_iface )

static HRESULT WINAPI window_target_interop_get_Hwnd( IDesktopWindowTargetInterop *iface, HWND *value )
{
    if (!value) return E_POINTER;
    *value = impl_from_IDesktopWindowTargetInterop( iface )->hwnd;
    return S_OK;
}

static const IDesktopWindowTargetInteropVtbl window_target_interop_vtbl =
{
    window_target_interop_QueryInterface, window_target_interop_AddRef, window_target_interop_Release,
    window_target_interop_get_Hwnd,
};

DEFINE_COMP_UNKNOWN( shared_target, IWineCompositorSharedTarget, struct target, obj.ICompositionObject_iface )

static HRESULT WINAPI shared_target_Unknown3( IWineCompositorSharedTarget *iface )
{
    FIXME( "iface %p: slot 3 is not known\n", iface );
    return E_NOTIMPL;
}

static HRESULT WINAPI shared_target_SetRoot( IWineCompositorSharedTarget *iface, IUnknown *visual )
{
    TRACE( "iface %p, visual %p\n", iface, visual );
    return target_set_root( impl_from_IWineCompositorSharedTarget( iface ), visual );
}

static const IWineCompositorSharedTargetVtbl shared_target_vtbl =
{
    shared_target_QueryInterface, shared_target_AddRef, shared_target_Release,
    shared_target_Unknown3, shared_target_SetRoot,
};

static void *target_query( struct comp_object *object, REFIID iid )
{
    struct target *impl = CONTAINING_RECORD( object, struct target, obj );

    if (IsEqualGUID( iid, &IID_ICompositionTarget )) return &impl->ICompositionTarget_iface;
    if (!impl->hwnd) return IsEqualGUID( iid, &IID_IWineCompositorSharedTarget ) ? &impl->IWineCompositorSharedTarget_iface : NULL;
    if (IsEqualGUID( iid, &IID_IDesktopWindowTarget )) return &impl->IDesktopWindowTarget_iface;
    if (IsEqualGUID( iid, &IID_IDesktopWindowTargetInterop )) return &impl->IDesktopWindowTargetInterop_iface;
    return NULL;
}

static const struct comp_class shared_target_class =
{
    L"Windows.UI.Composition.CompositionTarget", target_query, target_destroy, target_close,
};

static const struct comp_class window_target_class =
{
    L"Windows.UI.Composition.Desktop.DesktopWindowTarget", target_query, target_destroy, target_close,
};

/* hwnd or handle */
static HRESULT target_create( struct compositor *compositor, HWND hwnd, BOOL topmost, HANDLE handle, struct target **out )
{
    IDCompositionTarget *dcomp_target = NULL;
    struct target *impl;
    HRESULT hr;

    if (FAILED(hr = compositor_ensure_devices( compositor ))) return hr;
    EnterCriticalSection( &compositor->cs );
    if (hwnd) hr = IDCompositionDesktopDevice_CreateTargetForHwnd( compositor->dcomp_device, hwnd, topmost, &dcomp_target );
    else hr = wine_dcomp_open_shared_object( compositor->dcomp_device )( compositor->dcomp_device, handle, &IID_IDCompositionTarget,
                                                                         (void **)&dcomp_target );
    LeaveCriticalSection( &compositor->cs );
    if (FAILED(hr))
    {
        /* Windows 10 fail-fasts for a handle that is not a shared visual handle (a window, a composition surface handle) */
        WARN( "no target for window %p or handle %p, hr %#lx\n", hwnd, handle, hr );
        return hr;
    }
    if (FAILED(hr = comp_object_create( sizeof(*impl), compositor, hwnd ? &window_target_class : &shared_target_class, (void **)&impl )))
    {
        IDCompositionTarget_Release( dcomp_target );
        return hr;
    }
    impl->ICompositionTarget_iface.lpVtbl = &target_vtbl;
    impl->IDesktopWindowTarget_iface.lpVtbl = &window_target_vtbl;
    impl->IDesktopWindowTargetInterop_iface.lpVtbl = &window_target_interop_vtbl;
    impl->IWineCompositorSharedTarget_iface.lpVtbl = &shared_target_vtbl;
    impl->dcomp_target = dcomp_target;
    impl->hwnd = hwnd;
    impl->topmost = topmost;
    EnterCriticalSection( &compositor->cs );
    list_add_tail( &compositor->targets, &impl->entry );
    LeaveCriticalSection( &compositor->cs );
    TRACE( "target %p for window %p or handle %p\n", impl, hwnd, handle );
    *out = impl;
    return S_OK;
}

/*
 * Compositor
 */

static inline struct compositor *impl_from_ICompositor( ICompositor *iface )
{
    return CONTAINING_RECORD( iface, struct compositor, ICompositor_iface );
}

static HRESULT WINAPI compositor_QueryInterface( ICompositor *iface, REFIID iid, void **out )
{
    struct compositor *impl = impl_from_ICompositor( iface );

    TRACE( "iface %p, iid %s, out %p\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_ICompositor ))
        *out = &impl->ICompositor_iface;
    else if (IsEqualGUID( iid, &IID_ICompositor2 ))
        *out = &impl->ICompositor2_iface;
    else if (IsEqualGUID( iid, &IID_ICompositor3 ))
        *out = &impl->ICompositor3_iface;
    else if (IsEqualGUID( iid, &IID_IClosable ))
        *out = &impl->IClosable_iface;
    else if (IsEqualGUID( iid, &IID_ICompositorInterop ))
        *out = &impl->ICompositorInterop_iface;
    else if (IsEqualGUID( iid, &IID_ICompositorDesktopInterop ))
        *out = &impl->ICompositorDesktopInterop_iface;
    else if (IsEqualGUID( iid, &IID_IWineCompositorSharedTargetFactory ))
        *out = &impl->IWineCompositorSharedTargetFactory_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IUnknown_AddRef( (IUnknown *)*out );
    return S_OK;
}

static ULONG WINAPI compositor_AddRef( ICompositor *iface )
{
    struct compositor *impl = impl_from_ICompositor( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p, ref %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI compositor_Release( ICompositor *iface )
{
    struct compositor *impl = impl_from_ICompositor( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p, ref %lu.\n", iface, ref );
    if (!ref)
    {
        EnterCriticalSection( &window_cs );
        SetWindowLongPtrW( impl->hwnd, GWLP_USERDATA, 0 );
        LeaveCriticalSection( &window_cs );
        PostMessageW( impl->hwnd, WM_CLOSE, 0, 0 );     /* it may belong to another thread */
        if (impl->dcomp_device) IDCompositionDesktopDevice_Release( impl->dcomp_device );
        if (impl->d3d_device) ID3D11Device_Release( impl->d3d_device );
        impl->cs.DebugInfo->Spare[0] = 0;
        DeleteCriticalSection( &impl->cs );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI compositor_GetIids( ICompositor *iface, ULONG *count, IID **iids )
{
    *count = 0;
    *iids = NULL;
    return S_OK;
}

static HRESULT WINAPI compositor_GetRuntimeClassName( ICompositor *iface, HSTRING *name )
{
    static const WCHAR class_name[] = L"Windows.UI.Composition.Compositor";

    if (!name) return E_POINTER;
    return WindowsCreateString( class_name, ARRAY_SIZE(class_name) - 1, name );
}

static HRESULT WINAPI compositor_GetTrustLevel( ICompositor *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

#define COMPOSITOR_STUB( name, ... )                                                     \
    static HRESULT WINAPI compositor_##name( ICompositor *iface, __VA_ARGS__ )           \
    {                                                                                    \
        FIXME( "iface %p stub!\n", iface );                                             \
        if (result) *result = NULL;                                                      \
        return E_NOTIMPL;                                                                \
    }

COMPOSITOR_STUB( CreateColorKeyFrameAnimation, IColorKeyFrameAnimation **result )
COMPOSITOR_STUB( CreateCubicBezierEasingFunction, Vector2 point1, Vector2 point2, ICubicBezierEasingFunction **result )
COMPOSITOR_STUB( CreateEffectFactory, IGraphicsEffect *effect, ICompositionEffectFactory **result )
COMPOSITOR_STUB( CreateEffectFactoryWithProperties, IGraphicsEffect *effect, IIterable_HSTRING *animatable,
                 ICompositionEffectFactory **result )
COMPOSITOR_STUB( CreateExpressionAnimation, IExpressionAnimation **result )
COMPOSITOR_STUB( CreateExpressionAnimationWithExpression, HSTRING expression, IExpressionAnimation **result )
COMPOSITOR_STUB( CreateLinearEasingFunction, ILinearEasingFunction **result )
COMPOSITOR_STUB( CreatePropertySet, ICompositionPropertySet **result )
COMPOSITOR_STUB( CreateQuaternionKeyFrameAnimation, IQuaternionKeyFrameAnimation **result )
COMPOSITOR_STUB( CreateScalarKeyFrameAnimation, IScalarKeyFrameAnimation **result )
COMPOSITOR_STUB( CreateScopedBatch, CompositionBatchTypes type, ICompositionScopedBatch **result )
COMPOSITOR_STUB( CreateTargetForCurrentView, ICompositionTarget **result )
COMPOSITOR_STUB( CreateVector2KeyFrameAnimation, IVector2KeyFrameAnimation **result )
COMPOSITOR_STUB( CreateVector3KeyFrameAnimation, IVector3KeyFrameAnimation **result )
COMPOSITOR_STUB( CreateVector4KeyFrameAnimation, IVector4KeyFrameAnimation **result )
COMPOSITOR_STUB( GetCommitBatch, CompositionBatchTypes type, ICompositionCommitBatch **result )

static HRESULT WINAPI compositor_CreateColorBrush( ICompositor *iface, ICompositionColorBrush **result )
{
    static const Color transparent = { 0 };
    return color_brush_create( impl_from_ICompositor( iface ), transparent, result );
}

static HRESULT WINAPI compositor_CreateColorBrushWithColor( ICompositor *iface, Color color, ICompositionColorBrush **result )
{
    return color_brush_create( impl_from_ICompositor( iface ), color, result );
}

static HRESULT WINAPI compositor_CreateContainerVisual( ICompositor *iface, IContainerVisual **result )
{
    return visual_create( impl_from_ICompositor( iface ), VISUAL_CONTAINER, &IID_IContainerVisual, (void **)result );
}

static HRESULT WINAPI compositor_CreateInsetClip( ICompositor *iface, IInsetClip **result )
{
    return inset_clip_create( impl_from_ICompositor( iface ), 0.0f, 0.0f, 0.0f, 0.0f, result );
}

static HRESULT WINAPI compositor_CreateInsetClipWithInsets( ICompositor *iface, FLOAT left, FLOAT top, FLOAT right, FLOAT bottom,
                                                            IInsetClip **result )
{
    return inset_clip_create( impl_from_ICompositor( iface ), left, top, right, bottom, result );
}

static HRESULT WINAPI compositor_CreateSpriteVisual( ICompositor *iface, ISpriteVisual **result )
{
    return visual_create( impl_from_ICompositor( iface ), VISUAL_SPRITE, &IID_ISpriteVisual, (void **)result );
}

static HRESULT WINAPI compositor_CreateSurfaceBrush( ICompositor *iface, ICompositionSurfaceBrush **result )
{
    return surface_brush_create( impl_from_ICompositor( iface ), NULL, result );
}

static HRESULT WINAPI compositor_CreateSurfaceBrushWithSurface( ICompositor *iface, ICompositionSurface *surface,
                                                                ICompositionSurfaceBrush **result )
{
    return surface_brush_create( impl_from_ICompositor( iface ), surface, result );
}

static const ICompositorVtbl compositor_vtbl =
{
    COMP_INTERFACE_METHODS( compositor ),
    compositor_CreateColorKeyFrameAnimation,
    compositor_CreateColorBrush,
    compositor_CreateColorBrushWithColor,
    compositor_CreateContainerVisual,
    compositor_CreateCubicBezierEasingFunction,
    compositor_CreateEffectFactory,
    compositor_CreateEffectFactoryWithProperties,
    compositor_CreateExpressionAnimation,
    compositor_CreateExpressionAnimationWithExpression,
    compositor_CreateInsetClip,
    compositor_CreateInsetClipWithInsets,
    compositor_CreateLinearEasingFunction,
    compositor_CreatePropertySet,
    compositor_CreateQuaternionKeyFrameAnimation,
    compositor_CreateScalarKeyFrameAnimation,
    compositor_CreateScopedBatch,
    compositor_CreateSpriteVisual,
    compositor_CreateSurfaceBrush,
    compositor_CreateSurfaceBrushWithSurface,
    compositor_CreateTargetForCurrentView,
    compositor_CreateVector2KeyFrameAnimation,
    compositor_CreateVector3KeyFrameAnimation,
    compositor_CreateVector4KeyFrameAnimation,
    compositor_GetCommitBatch,
};

DEFINE_IINSPECTABLE( compositor2, ICompositor2, struct compositor, ICompositor_iface )

#define COMPOSITOR2_STUB( name, type )                                                   \
    static HRESULT WINAPI compositor2_##name( ICompositor2 *iface, type **result )       \
    {                                                                                    \
        FIXME( "iface %p, result %p stub!\n", iface, result );                         \
        if (result) *result = NULL;                                                      \
        return E_NOTIMPL;                                                                \
    }

COMPOSITOR2_STUB( CreateAmbientLight, IAmbientLight )
COMPOSITOR2_STUB( CreateAnimationGroup, ICompositionAnimationGroup )
COMPOSITOR2_STUB( CreateBackdropBrush, ICompositionBackdropBrush )
COMPOSITOR2_STUB( CreateDistantLight, IDistantLight )
COMPOSITOR2_STUB( CreateDropShadow, IDropShadow )
COMPOSITOR2_STUB( CreateImplicitAnimationCollection, IImplicitAnimationCollection )
COMPOSITOR2_STUB( CreateLayerVisual, ILayerVisual )
COMPOSITOR2_STUB( CreateNineGridBrush, ICompositionNineGridBrush )
COMPOSITOR2_STUB( CreatePointLight, IPointLight )
COMPOSITOR2_STUB( CreateSpotLight, ISpotLight )
COMPOSITOR2_STUB( CreateStepEasingFunction, IStepEasingFunction )

static HRESULT WINAPI compositor2_CreateStepEasingFunctionWithStepCount( ICompositor2 *iface, INT32 count, IStepEasingFunction **result )
{
    FIXME( "iface %p, count %d, result %p stub!\n", iface, count, result );
    if (result) *result = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI compositor2_CreateMaskBrush( ICompositor2 *iface, ICompositionMaskBrush **result )
{
    return mask_brush_create( impl_from_ICompositor2( iface ), result );
}

static const ICompositor2Vtbl compositor2_vtbl =
{
    COMP_INTERFACE_METHODS( compositor2 ),
    compositor2_CreateAmbientLight,
    compositor2_CreateAnimationGroup,
    compositor2_CreateBackdropBrush,
    compositor2_CreateDistantLight,
    compositor2_CreateDropShadow,
    compositor2_CreateImplicitAnimationCollection,
    compositor2_CreateLayerVisual,
    compositor2_CreateMaskBrush,
    compositor2_CreateNineGridBrush,
    compositor2_CreatePointLight,
    compositor2_CreateSpotLight,
    compositor2_CreateStepEasingFunction,
    compositor2_CreateStepEasingFunctionWithStepCount,
};

DEFINE_IINSPECTABLE( compositor3, ICompositor3, struct compositor, ICompositor_iface )

static HRESULT WINAPI compositor3_CreateHostBackdropBrush( ICompositor3 *iface, ICompositionBackdropBrush **result )
{
    /* CompositionCapabilities reports no effects, so callers take the colour fallback instead */
    FIXME( "iface %p, result %p stub!\n", iface, result );
    return E_NOTIMPL;
}

static const ICompositor3Vtbl compositor3_vtbl =
{
    COMP_INTERFACE_METHODS( compositor3 ),
    compositor3_CreateHostBackdropBrush,
};

DEFINE_IINSPECTABLE_( compositor_closable, IClosable, struct compositor, compositor_from_IClosable, IClosable_iface, &impl->ICompositor_iface )

static HRESULT WINAPI compositor_closable_Close( IClosable *iface )
{
    struct compositor *compositor = compositor_from_IClosable( iface );

    TRACE( "compositor %p\n", compositor );
    EnterCriticalSection( &compositor->cs );
    compositor->closed = TRUE;
    LeaveCriticalSection( &compositor->cs );
    return S_OK;
}

static const IClosableVtbl compositor_closable_vtbl =
{
    COMP_INTERFACE_METHODS( compositor_closable ),
    compositor_closable_Close,
};

DEFINE_COMP_UNKNOWN( compositor_interop, ICompositorInterop, struct compositor, ICompositor_iface )

static HRESULT WINAPI compositor_interop_CreateCompositionSurfaceForHandle( ICompositorInterop *iface, HANDLE swapchain,
                                                                            ICompositionSurface **result )
{
    FIXME( "iface %p, swapchain %p, result %p stub!\n", iface, swapchain, result );
    if (!result) return E_POINTER;
    *result = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI compositor_interop_CreateCompositionSurfaceForSwapChain( ICompositorInterop *iface, IUnknown *swapchain,
                                                                               ICompositionSurface **result )
{
    TRACE( "iface %p, swapchain %p, result %p\n", iface, swapchain, result );
    if (!result) return E_POINTER;
    *result = NULL;
    return swapchain_surface_create( impl_from_ICompositorInterop( iface ), swapchain, result );
}

static HRESULT WINAPI compositor_interop_CreateGraphicsDevice( ICompositorInterop *iface, IUnknown *device,
                                                               ICompositionGraphicsDevice **result )
{
    TRACE( "iface %p, device %p, result %p\n", iface, device, result );
    if (!result) return E_POINTER;
    *result = NULL;
    return graphics_device_create( impl_from_ICompositorInterop( iface ), device, result );
}

static const ICompositorInteropVtbl compositor_interop_vtbl =
{
    compositor_interop_QueryInterface, compositor_interop_AddRef, compositor_interop_Release,
    compositor_interop_CreateCompositionSurfaceForHandle,
    compositor_interop_CreateCompositionSurfaceForSwapChain,
    compositor_interop_CreateGraphicsDevice,
};

DEFINE_COMP_UNKNOWN( desktop_interop, ICompositorDesktopInterop, struct compositor, ICompositor_iface )

static HRESULT WINAPI desktop_interop_CreateDesktopWindowTarget( ICompositorDesktopInterop *iface, HWND hwnd, BOOL topmost,
                                                                 IDesktopWindowTarget **result )
{
    struct target *target;
    HRESULT hr;

    TRACE( "iface %p, hwnd %p, topmost %d, result %p\n", iface, hwnd, topmost, result );

    if (!result) return E_POINTER;
    *result = NULL;
    if (!hwnd) return E_INVALIDARG;
    if (SUCCEEDED(hr = target_create( impl_from_ICompositorDesktopInterop( iface ), hwnd, topmost, NULL, &target )))
        *result = &target->IDesktopWindowTarget_iface;
    return hr;
}

static HRESULT WINAPI desktop_interop_EnsureOnThread( ICompositorDesktopInterop *iface, DWORD thread )
{
    FIXME( "iface %p, thread %#lx stub!\n", iface, thread );
    return S_OK;
}

static const ICompositorDesktopInteropVtbl desktop_interop_vtbl =
{
    desktop_interop_QueryInterface, desktop_interop_AddRef, desktop_interop_Release,
    desktop_interop_CreateDesktopWindowTarget,
    desktop_interop_EnsureOnThread,
};

DEFINE_IINSPECTABLE( target_factory, IWineCompositorSharedTargetFactory, struct compositor, ICompositor_iface )

static HRESULT WINAPI target_factory_Unknown6( IWineCompositorSharedTargetFactory *iface )
{
    FIXME( "iface %p: slot 6 is not known\n", iface );
    return E_NOTIMPL;
}

static HRESULT WINAPI target_factory_Unknown7( IWineCompositorSharedTargetFactory *iface )
{
    FIXME( "iface %p: slot 7 is not known\n", iface );
    return E_NOTIMPL;
}

static HRESULT WINAPI target_factory_CreateTargetForSharedVisual( IWineCompositorSharedTargetFactory *iface, HANDLE handle,
                                                                  IWineCompositorSharedTarget **result )
{
    struct target *target;
    HRESULT hr;

    TRACE( "iface %p, handle %p, result %p\n", iface, handle, result );

    if (!result) return E_POINTER;
    *result = NULL;
    if (SUCCEEDED(hr = target_create( impl_from_IWineCompositorSharedTargetFactory( iface ), NULL, FALSE, handle, &target )))
        *result = &target->IWineCompositorSharedTarget_iface;
    return hr;
}

static const IWineCompositorSharedTargetFactoryVtbl target_factory_vtbl =
{
    COMP_INTERFACE_METHODS( target_factory ),
    target_factory_Unknown6,
    target_factory_Unknown7,
    target_factory_CreateTargetForSharedVisual,
};

HRESULT composition_compositor_create( IInspectable **out )
{
    static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
    struct compositor *impl;

    InitOnceExecuteOnce( &once, register_compositor_class, NULL, NULL );
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->ICompositor_iface.lpVtbl = &compositor_vtbl;
    impl->ICompositor2_iface.lpVtbl = &compositor2_vtbl;
    impl->ICompositor3_iface.lpVtbl = &compositor3_vtbl;
    impl->IClosable_iface.lpVtbl = &compositor_closable_vtbl;
    impl->ICompositorInterop_iface.lpVtbl = &compositor_interop_vtbl;
    impl->ICompositorDesktopInterop_iface.lpVtbl = &desktop_interop_vtbl;
    impl->IWineCompositorSharedTargetFactory_iface.lpVtbl = &target_factory_vtbl;
    impl->ref = 1;
    list_init( &impl->targets );
    InitializeCriticalSectionEx( &impl->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    impl->cs.DebugInfo->Spare[0] = (DWORD_PTR)(__FILE__ ": compositor.cs");
    if (!(impl->hwnd = CreateWindowExW( 0, L"Wine_UICompositor", NULL, 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, NULL, NULL )))
        ERR( "no window, nothing will be shown, error %lu\n", GetLastError() );
    SetWindowLongPtrW( impl->hwnd, GWLP_USERDATA, (LONG_PTR)impl );
    *out = (IInspectable *)&impl->ICompositor_iface;
    TRACE( "compositor %p\n", impl );
    return S_OK;
}

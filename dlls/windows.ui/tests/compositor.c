/*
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
#include <stdarg.h>
#include <string.h>

#include "windef.h"
#include "winbase.h"
#include "winstring.h"

#include "roapi.h"

#define WIDL_using_Windows_Foundation
#include "windows.foundation.h"
#define WIDL_using_Windows_Foundation_Numerics
#define WIDL_using_Windows_System
#include "windows.system.h"
#include "dispatcherqueue.h"
#define WIDL_using_Windows_UI
#define WIDL_using_Windows_UI_Composition
#include "windows.ui.composition.h"

#include "wine/test.h"

/* Private interfaces of the system compositor, with this test's own names; what is known of them was measured at the interface
 * boundary on Windows 10 19045 and Windows 11 26300. The compositor of Windows 10 serves the factory (slot 8: a DirectComposition
 * shared visual handle and an out pointer, a target), that of Windows 11 refuses it. The target's pointer is the second
 * interface, an IUnknown whose slot 4 sets the root visual. */
static const GUID IID_shared_target_factory = { 0x4ba72ec1, 0x8968, 0x4103, { 0x91, 0x11, 0x0d, 0x70, 0x57, 0x5a, 0xdd, 0x0f } };
static const GUID IID_shared_target = { 0xdba1813c, 0x60c5, 0x4a42, { 0xa4, 0xd2, 0x33, 0x80, 0xcd, 0xdc, 0xe8, 0xa1 } };

typedef HRESULT (WINAPI *create_target_fn)( IInspectable *factory, HANDLE handle, IUnknown **target );   /* slot 8 */
typedef HRESULT (WINAPI *set_root_fn)( IUnknown *target, IUnknown *visual );                             /* slot 4 */
typedef HRESULT (WINAPI *create_shared_visual_handle_fn)( HANDLE *handle );                             /* dcomp ordinal 1040 */

static void test_shared_target( IInspectable *compositor, IInspectable *compositor_other )
{
    create_shared_visual_handle_fn create_shared_visual_handle;
    ICompositionTarget *composition_target;
    IInspectable *factory, *inspectable;
    ISpriteVisual *sprite;
    ICompositor *icompositor;
    IUnknown *target, *unk;
    HANDLE handle, event;
    HMODULE dcomp;
    HSTRING name;
    HRESULT hr;

    hr = IInspectable_QueryInterface( compositor, &IID_shared_target_factory, (void **)&factory );
    ok( hr == S_OK || broken( hr == E_NOINTERFACE ) /* Windows 11 */, "got hr %#lx.\n", hr );
    if (FAILED(hr))
    {
        win_skip( "the compositor has no shared target factory.\n" );
        return;
    }

    dcomp = LoadLibraryW( L"dcomp.dll" );
    create_shared_visual_handle = (void *)GetProcAddress( dcomp, (const char *)1040 );
    ok( !!create_shared_visual_handle, "no DCompositionCreateSharedVisualHandle.\n" );
    if (!create_shared_visual_handle)
    {
        IInspectable_Release( factory );
        return;
    }

    /* Windows 10 fail-fasts for a handle that is not a shared visual handle; Wine fails the call */
    if (!strcmp( winetest_platform, "wine" ))
    {
        event = CreateEventW( NULL, FALSE, FALSE, NULL );
        target = (IUnknown *)0xdeadbeef;
        hr = ((create_target_fn)((void **)factory->lpVtbl)[8])( factory, event, &target );
        ok( hr == E_HANDLE, "got hr %#lx.\n", hr );
        ok( !target, "got target %p.\n", target );
        CloseHandle( event );
        target = (IUnknown *)0xdeadbeef;
        hr = ((create_target_fn)((void **)factory->lpVtbl)[8])( factory, (HANDLE)GetDesktopWindow(), &target );
        ok( hr == E_HANDLE, "got hr %#lx.\n", hr );
        ok( !target, "got target %p.\n", target );
    }

    handle = NULL;
    hr = create_shared_visual_handle( &handle );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !!handle, "got no handle.\n" );

    target = NULL;
    hr = ((create_target_fn)((void **)factory->lpVtbl)[8])( factory, handle, &target );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !!target, "got no target.\n" );
    if (!target) goto done;

    /* the pointer handed out is the private interface, not the object's IInspectable */
    hr = IUnknown_QueryInterface( target, &IID_shared_target, (void **)&unk );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( unk == target, "got %p, expected %p.\n", unk, target );
    IUnknown_Release( unk );
    hr = IUnknown_QueryInterface( target, &IID_IInspectable, (void **)&inspectable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( (IUnknown *)inspectable != target, "got the same pointer.\n" );
    hr = IInspectable_GetRuntimeClassName( inspectable, &name );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !wcscmp( WindowsGetStringRawBuffer( name, NULL ), L"Windows.UI.Composition.CompositionTarget" ) ||
        broken( !wcscmp( WindowsGetStringRawBuffer( name, NULL ), L"Windows.UI.Composition.VisualTarget (internal)" ) ),
        "got %s.\n", wine_dbgstr_w( WindowsGetStringRawBuffer( name, NULL ) ) );
    WindowsDeleteString( name );
    IInspectable_Release( inspectable );
    hr = IUnknown_QueryInterface( target, &IID_ICompositionTarget, (void **)&composition_target );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IUnknown_QueryInterface( target, &IID_ICompositionObject, (void **)&unk );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IUnknown_Release( unk );
    hr = IUnknown_QueryInterface( target, &IID_IClosable, (void **)&unk );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IUnknown_Release( unk );

    /* slot 4 sets the root: a sprite visual with a colour brush, then NULL */
    hr = IInspectable_QueryInterface( compositor, &IID_ICompositor, (void **)&icompositor );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = ICompositor_CreateSpriteVisual( icompositor, &sprite );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        Color color = { 0xff, 0xf9, 0xf9, 0xf9 };
        ICompositionColorBrush *color_brush;
        ICompositionBrush *brush;
        IVisual *visual = NULL;
        IVisual2 *visual2;
        Vector2 one = { 1.0f, 1.0f };

        hr = ISpriteVisual_QueryInterface( sprite, &IID_IVisual2, (void **)&visual2 );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = IVisual2_put_RelativeSizeAdjustment( visual2, one );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        IVisual2_Release( visual2 );

        hr = ((set_root_fn)((void **)target->lpVtbl)[4])( target, (IUnknown *)sprite );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = ICompositionTarget_get_Root( composition_target, &visual );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ok( !!visual, "got no root.\n" );
        if (visual) IVisual_Release( visual );

        /* the brush after the root, as the Windows App SDK sets it */
        hr = ICompositor_CreateColorBrushWithColor( icompositor, color, &color_brush );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = ICompositionColorBrush_QueryInterface( color_brush, &IID_ICompositionBrush, (void **)&brush );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = ISpriteVisual_put_Brush( sprite, brush );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ICompositionBrush_Release( brush );
        ICompositionColorBrush_Release( color_brush );

        hr = ((set_root_fn)((void **)target->lpVtbl)[4])( target, NULL );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        visual = (IVisual *)0xdeadbeef;
        hr = ICompositionTarget_get_Root( composition_target, &visual );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ok( !visual, "got root %p.\n", visual );
        ISpriteVisual_Release( sprite );
    }

    /* a sprite visual of another compositor as the root is refused (Windows 10: E_ACCESSDENIED); then a change of the sprite */
    if (compositor_other)
    {
        ICompositor *other_compositor;
        ISpriteVisual *other_sprite;
        IVisual *other_visual, *visual;
        Vector2 size = { 10.0f, 10.0f };

        hr = IInspectable_QueryInterface( compositor_other, &IID_ICompositor, (void **)&other_compositor );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = ICompositor_CreateSpriteVisual( other_compositor, &other_sprite );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = ((set_root_fn)((void **)target->lpVtbl)[4])( target, (IUnknown *)other_sprite );
        ok( hr == E_ACCESSDENIED, "got hr %#lx.\n", hr );
        visual = (IVisual *)0xdeadbeef;
        hr = ICompositionTarget_get_Root( composition_target, &visual );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ok( !visual, "got root %p.\n", visual );
        hr = ICompositionTarget_put_Root( composition_target, NULL );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = ISpriteVisual_QueryInterface( other_sprite, &IID_IVisual, (void **)&other_visual );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = IVisual_put_Size( other_visual, size );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        IVisual_Release( other_visual );
        hr = ((set_root_fn)((void **)target->lpVtbl)[4])( target, NULL );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ISpriteVisual_Release( other_sprite );
        ICompositor_Release( other_compositor );
    }
    ICompositor_Release( icompositor );
    ICompositionTarget_Release( composition_target );
    IUnknown_Release( target );

done:
    CloseHandle( handle );
    IInspectable_Release( factory );
}

static void test_Compositor(void)
{
    static const WCHAR *name = L"Windows.UI.Composition.Compositor";
    /* Windows 10 refuses the activation (E_ACCESSDENIED) on a thread of the multithreaded apartment */
    struct DispatcherQueueOptions options = { sizeof(options), DQTYPE_THREAD_CURRENT, DQTAT_COM_STA };
    HRESULT (WINAPI *pCreateDispatcherQueueController)( DispatcherQueueOptions, PDISPATCHERQUEUECONTROLLER * );
    IDispatcherQueueController *controller = NULL;
    IInspectable *compositor = NULL, *compositor2 = NULL;
    IUnknown *unk;
    HSTRING str;
    HRESULT hr;

    pCreateDispatcherQueueController = (void *)GetProcAddress( LoadLibraryW( L"coremessaging.dll" ),
                                                               "CreateDispatcherQueueController" );
    if (!pCreateDispatcherQueueController)
    {
        win_skip( "CreateDispatcherQueueController is not available.\n" );
        return;
    }
    /* the compositor of Windows wants a dispatcher queue on the thread */
    hr = pCreateDispatcherQueueController( options, (PDISPATCHERQUEUECONTROLLER *)&controller );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (FAILED(hr)) return;

    hr = WindowsCreateString( name, wcslen( name ), &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = RoActivateInstance( str, &compositor );
    ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ), "got hr %#lx.\n", hr );
    if (hr != S_OK)
    {
        WindowsDeleteString( str );
        win_skip( "%s runtimeclass not registered, skipping tests.\n", wine_dbgstr_w( name ) );
        IDispatcherQueueController_Release( controller );
        return;
    }
    /* the factory answers the interfaces it has and refuses others */
    hr = RoGetActivationFactory( str, &IID_IActivationFactory, (void **)&unk );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (hr == S_OK)
    {
        IUnknown *unk2 = (IUnknown *)0xdeadbeef;

        hr = IUnknown_QueryInterface( unk, &IID_ICompositionTarget, (void **)&unk2 );
        ok( hr == E_NOINTERFACE, "got hr %#lx.\n", hr );
        ok( !unk2, "got %p.\n", unk2 );
        hr = IUnknown_QueryInterface( unk, &IID_ICompositor, (void **)&unk2 );
        ok( hr == E_NOINTERFACE, "got hr %#lx.\n", hr );
        IUnknown_Release( unk );
    }

    /* an activation makes a compositor of its own */
    hr = RoActivateInstance( str, &compositor2 );
    WindowsDeleteString( str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( compositor2 != compositor, "got the same compositor.\n" );

    hr = IInspectable_QueryInterface( compositor, &IID_ICompositor, (void **)&unk );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IUnknown_Release( unk );
    hr = IInspectable_QueryInterface( compositor, &IID_ICompositor3, (void **)&unk );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IUnknown_Release( unk );
    hr = IInspectable_QueryInterface( compositor, &IID_IClosable, (void **)&unk );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IUnknown_Release( unk );
    hr = IInspectable_QueryInterface( compositor, &IID_ICompositionTarget, (void **)&unk );
    ok( hr == E_NOINTERFACE, "got hr %#lx.\n", hr );

    test_shared_target( compositor, compositor2 );

    if (compositor2) IInspectable_Release( compositor2 );
    IInspectable_Release( compositor );
    IDispatcherQueueController_Release( controller );
}

START_TEST(compositor)
{
    HRESULT hr;

    hr = RoInitialize( RO_INIT_SINGLETHREADED );
    ok( hr == S_OK, "RoInitialize failed, hr %#lx\n", hr );

    test_Compositor();

    RoUninitialize();
}

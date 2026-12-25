/* WinRT Windows.UI Implementation
 *
 * Copyright (C) 2023 Mohamad Al-Jaf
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

#ifndef __WINE_WINDOWS_UI_PRIVATE_H
#define __WINE_WINDOWS_UI_PRIVATE_H

#include <stdarg.h>

#define COBJMACROS
#include "windef.h"
#include "winbase.h"
#include "winstring.h"

#include "activation.h"
#include "wine/list.h"

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#include "windows.foundation.h"
/* before the headers that import windows.devices.haptics.h */
#define WIDL_using_Windows_Devices_Haptics
#define WIDL_using_Windows_System
#include "windows.system.h"
#define WIDL_using_Windows_UI
#include "windows.ui.h"
#define WIDL_using_Windows_Devices_Input
#define WIDL_using_Windows_UI_Input
#define WIDL_using_Windows_UI_Core
#include "windows.ui.core.h"
#define WIDL_using_Windows_UI_Core_Preview
#include "windows.ui.core.preview.h"
#include "windows.devices.input.h"
#include "windows.ui.input.h"
#define WIDL_using_Windows_UI_ViewManagement
#include "windows.ui.viewmanagement.h"
#include "windows.ui.core.corewindow.interop.h"
#define WIDL_using_Windows_UI_Text
#include "windows.ui.text.h"
#define WIDL_using_Windows_UI_Text
#include "windows.ui.text.h"

#define WIDL_using_Windows_Security_Credentials
#include "windows.security.credentials.h"
#define WIDL_using_Windows_UI_Popups
#include "windows.ui.popups.h"
#define WIDL_using_Windows_UI_ApplicationSettings
#include "windows.ui.applicationsettings.h"
#include "accountssettingspaneinterop.h"
#include "windows.devices.haptics.h"
#include "windows.applicationmodel.h"   /* AppInfo for the caption of a CoreWindow; used with the ABI names */

extern IActivationFactory *compositor_stub_factory;
extern HRESULT composition_compositor_create( IInspectable **out );
extern IActivationFactory *composition_capabilities_factory;
extern IActivationFactory *composition_effect_source_factory;
extern IActivationFactory *apiinfo_stub_factory;

struct vector_iids
{
    const GUID *iterable;
    const GUID *iterator;
    const GUID *vector;
    const GUID *view;
};
HRESULT vector_inspectable_create( const struct vector_iids *iids, IVector_IInspectable **out );

extern IActivationFactory *accountssettingspane_factory;
extern IActivationFactory *credentialcommand_factory;
extern IActivationFactory *settingscommand_factory;
extern IActivationFactory *webaccountcommand_factory;
extern IActivationFactory *webaccountprovidercommand_factory;
extern IActivationFactory *accessibilitysettings_factory;
extern IActivationFactory *uisettings_factory;
extern IActivationFactory *uiviewsettings_factory;
extern IActivationFactory *inputpane_factory;
extern IActivationFactory *corewindow_factory;
extern IActivationFactory *corecursor_factory;
extern IActivationFactory *gesture_recognizer_factory;
extern IActivationFactory *pointer_point_factory;
extern IActivationFactory *systemnavigation_factory;
extern IActivationFactory *fontweights_factory;
extern IActivationFactory *systemnavigation_factory;
extern IActivationFactory *fontweights_factory;
extern IActivationFactory *input_haptics_manager_factory;
extern void input_haptics_thread_detach( void );

/* event handler lists (dispatcher.c); the caller's critical section protects the list */
extern HRESULT ui_handler_add( struct list *list, CRITICAL_SECTION *cs, IUnknown *handler, EventRegistrationToken *token );
extern HRESULT ui_handler_remove( struct list *list, CRITICAL_SECTION *cs, EventRegistrationToken token );
extern IUnknown **ui_handler_snapshot( struct list *list, CRITICAL_SECTION *cs, unsigned int *count );
extern void ui_handler_snapshot_free( IUnknown **handlers, unsigned int count );
extern void ui_handler_clear( struct list *list );

/* the arguments of a pointer event (pointer.c) */
struct ui_pointer_state
{
    float x, y;                 /* client coordinates, DIPs */
    UINT32 pointer_id, frame_id;
    UINT64 timestamp;
    BOOL left, right, middle, x1, x2;
    INT32 wheel_delta;
    BOOL horizontal_wheel;
    PointerUpdateKind update_kind;
    VirtualKeyModifiers modifiers;
    BOOL pen, touch;            /* the device; a mouse when neither */
};
extern IPointerEventArgs *ui_pointer_args_create( const struct ui_pointer_state *state );
extern BOOL ui_pointer_args_handled( IPointerEventArgs *args );

/* the dispatcher of a window (dispatcher.c) */
extern HRESULT ui_dispatcher_create( ICoreDispatcher **out );
extern IUnknown **ui_dispatcher_accelerator_handlers( ICoreDispatcher *dispatcher, unsigned int *count );
extern HRESULT ui_dispatcher_post( ICoreDispatcher *dispatcher, CoreDispatcherPriority priority,
                                   void (*callback)( void *context ), void *context );
extern void ui_dispatcher_quit( ICoreDispatcher *dispatcher );

/* CloseRequested of the view (closerequested.c) */
extern IActivationFactory *closerequested_factory;
extern UINT ui_close_message(void);
extern BOOL ui_close_requested( HWND hwnd );

/* the windows of the process (window.c) */
extern ICoreWindow *ui_window_get_for_current_thread(void);

#define DEFINE_IINSPECTABLE_( pfx, iface_type, impl_type, impl_from, iface_mem, expr )             \
    static inline impl_type *impl_from( iface_type *iface )                                        \
    {                                                                                              \
        return CONTAINING_RECORD( iface, impl_type, iface_mem );                                   \
    }                                                                                              \
    static HRESULT WINAPI pfx##_QueryInterface( iface_type *iface, REFIID iid, void **out )        \
    {                                                                                              \
        impl_type *impl = impl_from( iface );                                                      \
        return IInspectable_QueryInterface( (IInspectable *)(expr), iid, out );                    \
    }                                                                                              \
    static ULONG WINAPI pfx##_AddRef( iface_type *iface )                                          \
    {                                                                                              \
        impl_type *impl = impl_from( iface );                                                      \
        return IInspectable_AddRef( (IInspectable *)(expr) );                                      \
    }                                                                                              \
    static ULONG WINAPI pfx##_Release( iface_type *iface )                                         \
    {                                                                                              \
        impl_type *impl = impl_from( iface );                                                      \
        return IInspectable_Release( (IInspectable *)(expr) );                                     \
    }                                                                                              \
    static HRESULT WINAPI pfx##_GetIids( iface_type *iface, ULONG *iid_count, IID **iids )         \
    {                                                                                              \
        impl_type *impl = impl_from( iface );                                                      \
        return IInspectable_GetIids( (IInspectable *)(expr), iid_count, iids );                    \
    }                                                                                              \
    static HRESULT WINAPI pfx##_GetRuntimeClassName( iface_type *iface, HSTRING *class_name )      \
    {                                                                                              \
        impl_type *impl = impl_from( iface );                                                      \
        return IInspectable_GetRuntimeClassName( (IInspectable *)(expr), class_name );             \
    }                                                                                              \
    static HRESULT WINAPI pfx##_GetTrustLevel( iface_type *iface, TrustLevel *trust_level )        \
    {                                                                                              \
        impl_type *impl = impl_from( iface );                                                      \
        return IInspectable_GetTrustLevel( (IInspectable *)(expr), trust_level );                  \
    }
#define DEFINE_IINSPECTABLE( pfx, iface_type, impl_type, base_iface )                              \
    DEFINE_IINSPECTABLE_( pfx, iface_type, impl_type, impl_from_##iface_type, iface_type##_iface, &impl->base_iface )

#endif

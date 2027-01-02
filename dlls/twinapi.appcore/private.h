/*
 * Copyright 2023 Rémi Bernon for CodeWeavers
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
#include <stddef.h>

/* IAppCapability2 is of contract version 15 (the default of the headers is 14) */
#define WINDOWS_FOUNDATION_UNIVERSALAPICONTRACT_VERSION 0xf0000

#include "windef.h"
#include "winbase.h"

#define COBJMACROS
#include "winstring.h"
#include "appnotify.h"
#include "activation.h"
#include "shlobj.h"
#include "objidl.h"
#include "wine/list.h"
#include "wine/weakref.h"

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_UI
#define WIDL_using_Windows_Security_EnterpriseData
#define WIDL_using_Windows_UI_Core
#define WIDL_using_Windows_ApplicationModel_Activation
#define WIDL_using_Windows_ApplicationModel_Background
#define WIDL_using_Windows_ApplicationModel_AppService
#define WIDL_using_Windows_System
#define WIDL_using_Windows_Storage_Streams
#define WIDL_using_Windows_Foundation_Collections
#define WIDL_using_Windows_System_Power
#define WIDL_using_Windows_Management_Core
#define WIDL_using_Windows_Storage
#define WIDL_using_Windows_Security_Authorization_AppCapabilityAccess
#define WIDL_using_Windows_System_Display
#define WIDL_using_Windows_Devices_Input
#include "windows.foundation.h"
#define WIDL_using_Windows_Security_ExchangeActiveSyncProvisioning
#include "windows.security.exchangeactivesyncprovisioning.h"
#define WIDL_using_Windows_System_Profile
#include "windows.system.profile.h"
#define WIDL_using_Windows_System_UserProfile
#include "windows.system.userprofile.h"
#define WIDL_using_Windows_UI_ViewManagement
#include "windows.ui.viewmanagement.h"
#define WIDL_using_Windows_ApplicationModel
#define WIDL_using_Windows_ApplicationModel_Core
#include "windows.applicationmodel.core.h"
#include "windows.applicationmodel.h"
#include "windows.applicationmodel.background.h"
#include "windows.applicationmodel.appservice.h"
#define WIDL_using_Windows_ApplicationModel_DataTransfer
#include "windows.applicationmodel.datatransfer.h"
#include "windows.ui.notifications.h"   /* TileActivatedInfo, ILaunchActivatedEventArgs2 */
#define WIDL_using_Windows_UI_Shell
#define WIDL_using_Windows_Security_Credentials
#define WIDL_using_Windows_ApplicationModel_UserActivities
#include "windows.applicationmodel.useractivities.h"
#define WIDL_using_Windows_UI_StartScreen
#include "windows.system.display.h"
#include "windows.system.power.h"
#include "windows.management.core.h"
#include "windows.security.authorization.appcapabilityaccess.h"
#include "windows.devices.input.h"
#include "windows.ui.startscreen.h"
#define WIDL_using_Windows_Management_Policies
#include "windows.management.policies.h"

#include "wine/debug.h"

extern HRESULT activation_manager_get_class_object( REFCLSID clsid, REFIID iid, void **out );
extern HRESULT app_visibility_get_class_object( REFCLSID clsid, REFIID iid, void **out );

/* event handler lists and views (core_view.c) */
extern HRESULT handler_list_add( struct list *list, CRITICAL_SECTION *cs, IUnknown *handler, EventRegistrationToken *token );
extern HRESULT handler_list_remove( struct list *list, CRITICAL_SECTION *cs, EventRegistrationToken token );
extern IUnknown **handler_list_snapshot( struct list *list, CRITICAL_SECTION *cs, unsigned int *count );
extern void handler_list_snapshot_free( IUnknown **handlers, unsigned int count );
extern void handler_list_clear( struct list *list );
/* string properties of agile objects: a get never sees a string that a concurrent put has deleted */
extern HRESULT agile_string_get( HSTRING *field, HSTRING *value );
extern HRESULT agile_string_set( HSTRING *field, HSTRING value );
extern HRESULT dispatch_callback( ICoreDispatcher *dispatcher, void (*callback)( void *context ), void *context );
extern HRESULT core_view_create( ICoreWindow *window, boolean is_main, ICoreApplicationView **out );

/* lifecycle.c: suspend, resume and the background state */
enum lifecycle_event { LIFECYCLE_SUSPENDING, LIFECYCLE_RESUMING, LIFECYCLE_ENTERED_BACKGROUND, LIFECYCLE_LEAVING_BACKGROUND,
                       LIFECYCLE_BACKGROUND_ACTIVATED, LIFECYCLE_EVENT_COUNT };
extern HRESULT lifecycle_add( enum lifecycle_event event, IUnknown *handler, EventRegistrationToken *token );
extern HRESULT lifecycle_remove( enum lifecycle_event event, EventRegistrationToken token );
extern void lifecycle_watch_window( ICoreWindow *window );
extern void lifecycle_stop(void);
extern BOOL lifecycle_background_start( ICoreDispatcher *dispatcher );
extern void lifecycle_background_suspend(void);
extern void lifecycle_background_resume(void);
extern void lifecycle_raise_background_activated( IBackgroundActivatedEventArgs *args );
extern BOOL lifecycle_has_background_handlers(void);

/* appservice_task.c: BackgroundActivated for app services (WineExplorer APP_SERVICES.md §4) */
extern void appservice_read_marker(void);
extern BOOL appservice_started_for_background( ICoreDispatcher *dispatcher );
extern void appservice_host_if_declared(void);
extern ICoreApplicationView *core_view_for_current_thread(void);
extern ICoreApplicationView *core_view_main(void);
extern void core_view_detach( ICoreApplicationView *view );
extern void core_view_raise_activated( ICoreApplicationView *view, IActivatedEventArgs *args );
extern HRESULT launch_args_create( const WCHAR *arguments, const WCHAR *tile_id, IActivatedEventArgs **out );
/* activation.c: a link in the place of a launch, or while the application runs */
extern void activation_read_marker(void);
extern HRESULT activation_get_first( const WCHAR *arguments, const WCHAR *id, IActivatedEventArgs **args );
extern void activation_begin( ICoreApplicationView *view, ICoreDispatcher *dispatcher );
extern BOOL activation_get_start( IActivatedEventArgs **args );
extern HRESULT protocol_args_create( const WCHAR *uri, UINT32 uri_len, const WCHAR *caller, UINT32 caller_len,
                                     ApplicationExecutionState previous, IActivatedEventArgs **out );
extern const WCHAR *launch_arguments(void);
extern BOOL get_application_id( WCHAR *id, UINT32 size );
extern void core_view_for_each( void (*callback)( void *context ), void *context );

extern IActivationFactory *application_view_factory;
extern IActivationFactory *client_device_information_factory;
extern IActivationFactory *analytics_info_factory;
extern IActivationFactory *advertising_manager_factory;
extern IActivationFactory *core_application_factory;
extern IActivationFactory *data_transfer_manager_statics_factory;
extern IActivationFactory *user_activity_request_manager_factory;
extern IActivationFactory *user_activity_factory;
extern IActivationFactory *user_activity_attribution_factory;
extern IActivationFactory *user_activity_channel_factory;
extern IActivationFactory *user_activity_content_info_factory;
extern IActivationFactory *jump_list_factory;
extern IActivationFactory *jump_list_item_factory;
extern IActivationFactory *secondary_tile_factory;
extern IActivationFactory *display_request_factory;
extern IActivationFactory *power_manager_factory;
extern IActivationFactory *app_capability_factory;
extern IActivationFactory *application_data_manager_factory;
extern IActivationFactory *education_settings_factory;
extern IActivationFactory *platform_diagnostics_factory;
extern IActivationFactory *assigned_access_settings_factory;
extern IActivationFactory *diagnostics_settings_factory;
extern IActivationFactory *pen_device_factory;
extern IActivationFactory *keyboard_capabilities_factory;
extern IActivationFactory *mouse_capabilities_factory;
extern IActivationFactory *touch_capabilities_factory;
/* jumplist_vector.c: an IVector<JumpListItem> (or its view) of the given items, which are referenced */
HRESULT jump_list_item_vector_create( BOOL mutable, IJumpListItem *const *items, UINT32 count, void **out );

HRESULT user_create( IUser **out );
HSTRING user_get_id( IUser *user );
extern IActivationFactory *user_factory;
extern IActivationFactory *user_picker_factory;
extern IActivationFactory *named_policy_factory;
extern IActivationFactory *memory_manager_factory;
extern IActivationFactory *launcher_factory;
extern IActivationFactory *view_mode_preferences_factory;
extern IActivationFactory *app_instance_factory;
HRESULT async_bool_completed( boolean result, IAsyncOperation_boolean **out );

/* static_factory.c: a factory and its statics interfaces. A statics vtable starts with the static_factory_ methods. */
struct static_factory;
struct static_iface { const void *lpVtbl; struct static_factory *factory; };
struct static_factory
{
    IActivationFactory IActivationFactory_iface;
    LONG ref;
    const WCHAR *class_name;
    HRESULT (*activate)( IInspectable **instance );   /* NULL: not activatable */
    UINT32 count;
    struct { const GUID *iid; struct static_iface iface; } statics[4];
};
extern const struct IActivationFactoryVtbl static_factory_vtbl;
extern HRESULT WINAPI static_factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out );
extern ULONG WINAPI static_factory_AddRef( IActivationFactory *iface );
extern ULONG WINAPI static_factory_Release( IActivationFactory *iface );
extern HRESULT WINAPI static_factory_GetIids( IActivationFactory *iface, ULONG *count, IID **iids );
extern HRESULT WINAPI static_factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *name );
extern HRESULT WINAPI static_factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *level );
/* the IUnknown and IInspectable methods of a statics interface TYPE, named PFX_...; a vtable starts with them */
#define DEFINE_STATICS_IINSPECTABLE( pfx, type )                                                               \
    static HRESULT WINAPI pfx##_QueryInterface( type *iface, REFIID iid, void **out )                          \
    {                                                                                                          \
        return static_factory_QueryInterface( (IActivationFactory *)iface, iid, out );                         \
    }                                                                                                          \
    static ULONG WINAPI pfx##_AddRef( type *iface )                                                            \
    {                                                                                                          \
        return static_factory_AddRef( (IActivationFactory *)iface );                                           \
    }                                                                                                          \
    static ULONG WINAPI pfx##_Release( type *iface )                                                           \
    {                                                                                                          \
        return static_factory_Release( (IActivationFactory *)iface );                                          \
    }                                                                                                          \
    static HRESULT WINAPI pfx##_GetIids( type *iface, ULONG *count, IID **iids )                               \
    {                                                                                                          \
        return static_factory_GetIids( (IActivationFactory *)iface, count, iids );                             \
    }                                                                                                          \
    static HRESULT WINAPI pfx##_GetRuntimeClassName( type *iface, HSTRING *name )                              \
    {                                                                                                          \
        return static_factory_GetRuntimeClassName( (IActivationFactory *)iface, name );                        \
    }                                                                                                          \
    static HRESULT WINAPI pfx##_GetTrustLevel( type *iface, TrustLevel *level )                                \
    {                                                                                                          \
        return static_factory_GetTrustLevel( (IActivationFactory *)iface, level );                             \
    }

/* static_factory.c: an object with one interface; the object is a struct that starts with a simple_object, and the
 * interface pointer is the object pointer */
struct simple_object
{
    const void *lpVtbl;
    struct weak_reference_source weak_reference_source;
    const GUID *iid;
    const WCHAR *class_name;
    void (*destroy)( struct simple_object *object );
};
extern HRESULT simple_object_create( SIZE_T size, const void *vtbl, const GUID *iid, const WCHAR *class_name,
                                     void (*destroy)( struct simple_object * ), struct simple_object **out );
extern HRESULT WINAPI simple_object_QueryInterface( IInspectable *iface, REFIID iid, void **out );
extern ULONG WINAPI simple_object_AddRef( IInspectable *iface );
extern ULONG WINAPI simple_object_Release( IInspectable *iface );
extern HRESULT WINAPI simple_object_GetIids( IInspectable *iface, ULONG *count, IID **iids );
extern HRESULT WINAPI simple_object_GetRuntimeClassName( IInspectable *iface, HSTRING *name );
extern HRESULT WINAPI simple_object_GetTrustLevel( IInspectable *iface, TrustLevel *level );
/* the IUnknown and IInspectable methods of a one-interface object of interface TYPE, named PFX_... */
#define DEFINE_SIMPLE_IINSPECTABLE( pfx, type )                                                                \
    static HRESULT WINAPI pfx##_QueryInterface( type *iface, REFIID iid, void **out )                          \
    {                                                                                                          \
        return simple_object_QueryInterface( (IInspectable *)iface, iid, out );                                \
    }                                                                                                          \
    static ULONG WINAPI pfx##_AddRef( type *iface )                                                            \
    {                                                                                                          \
        return simple_object_AddRef( (IInspectable *)iface );                                                  \
    }                                                                                                          \
    static ULONG WINAPI pfx##_Release( type *iface )                                                           \
    {                                                                                                          \
        return simple_object_Release( (IInspectable *)iface );                                                 \
    }                                                                                                          \
    static HRESULT WINAPI pfx##_GetIids( type *iface, ULONG *count, IID **iids )                               \
    {                                                                                                          \
        return simple_object_GetIids( (IInspectable *)iface, count, iids );                                    \
    }                                                                                                          \
    static HRESULT WINAPI pfx##_GetRuntimeClassName( type *iface, HSTRING *name )                              \
    {                                                                                                          \
        return simple_object_GetRuntimeClassName( (IInspectable *)iface, name );                               \
    }                                                                                                          \
    static HRESULT WINAPI pfx##_GetTrustLevel( type *iface, TrustLevel *level )                                \
    {                                                                                                          \
        return simple_object_GetTrustLevel( (IInspectable *)iface, level );                                    \
    }

/* async_status.c: an IAsyncOperation<AppCapabilityAccessStatus> that is done when made */
HRESULT async_access_status_completed( AppCapabilityAccessStatus value, IAsyncOperation_AppCapabilityAccessStatus **out );

/* async_action.c: an IAsyncAction that is done when made */
HRESULT async_action_completed( HRESULT hr, IAsyncAction **out );

#define create_name( str, name ) WindowsCreateString( str, ARRAY_SIZE(str) - 1, name )

/* Windows.ApplicationModel.DataTransfer */
extern IActivationFactory *clipboard_factory;
extern IActivationFactory *clipboard_content_options_factory;
extern IActivationFactory *data_package_factory;
extern IActivationFactory *html_format_helper_factory;
extern IActivationFactory *standard_data_formats_factory;

/* async_value.c: operations that are done when made. The value is copied; with a failed hr the operation is in
 * the Error state and GetResults returns hr. */
HRESULT async_hstring_completed( HSTRING value, HRESULT hr, IAsyncOperation_HSTRING **out );
HRESULT async_inspectable_completed( IInspectable *value, HRESULT hr, IAsyncOperation_IInspectable **out );
HRESULT async_uri_completed( IUriRuntimeClass *value, HRESULT hr, IAsyncOperation_Uri **out );
HRESULT async_user_activity_completed( IUserActivity *value, HRESULT hr, IAsyncOperation_UserActivity **out );
HRESULT async_jump_list_completed( IJumpList *value, HRESULT hr, IAsyncOperation_JumpList **out );
HRESULT async_user_vector_view_completed( IVectorView_User *value, HRESULT hr, IAsyncOperation_IVectorView_User **out );
HRESULT async_secondary_tiles_completed( IVectorView_SecondaryTile *value, HRESULT hr, IAsyncOperation_IVectorView_SecondaryTile **out );

/* hstring_vector.c: a vector of strings (IVector<HSTRING>) or a read-only view of one (IVectorView<HSTRING>) */
HRESULT hstring_vector_create( BOOL mutable, const HSTRING *items, UINT32 count, void **out );

/* boxed_string.c: an IReference<HSTRING> that is also an IPropertyValue */
HRESULT boxed_string_create( HSTRING value, IInspectable **out );
HRESULT inspectable_get_string( IInspectable *object, HSTRING *value );

/* datapackage.c: the formats of a data package, shared by the package, its views and the clipboard */
struct data_store;
HRESULT data_store_create( struct data_store **out );
void data_store_addref( struct data_store *store );
void data_store_release( struct data_store *store );
HRESULT data_store_set_string( struct data_store *store, const WCHAR *format, const WCHAR *value );
HRESULT data_package_view_create( struct data_store *store, IDataPackageView **out );
struct data_store *data_package_view_store( IDataPackageView *view );
HRESULT data_store_lookup( struct data_store *store, const WCHAR *format_id, HSTRING *string, IUnknown **object,
                           BOOL *provider );

/* clipboard_render.c: the clipboard's data object over a store (OLE delayed rendering), and Clipboard.Flush */
HRESULT clipboard_data_object_create( struct data_store *store, IDataObject **out );
void clipboard_render_flush( BOOL start );

/* core_application.c */
HRESULT property_bag_get( IPropertySet **bag, IPropertySet **value );

/* datapackage_props.c: DataPackagePropertySet and its view */
HRESULT data_props_create( IDataPackagePropertySet **out );
HRESULT data_props_view_create( IDataPackagePropertySet *props, IDataPackagePropertySetView **out );

/* the well-known format names */
#define DATA_FORMAT_TEXT      L"Text"
#define DATA_FORMAT_HTML      L"HTML Format"
#define DATA_FORMAT_RTF       L"Rich Text Format"
#define DATA_FORMAT_URI       L"UniformResourceLocatorW"
#define DATA_FORMAT_BITMAP    L"Bitmap"
#define DATA_FORMAT_STORAGE   L"Shell IDList Array"
HRESULT core_title_bar_create( ICoreApplicationViewTitleBar **out );
HRESULT view_title_bar_create( IApplicationViewTitleBar **out );
void view_title_bar_send( IApplicationViewTitleBar *iface, HWND hwnd );
void view_title_bar_send_colors( HWND hwnd );
BOOL core_title_bar_is_extended( HWND hwnd );
void core_title_bar_show( HWND hwnd, BOOL show );
void remove_frame_region( HWND hwnd );
BOOL application_view_is_full_screen( HWND hwnd );
HWND current_core_hwnd(void);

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
extern const GUID IID_IStaticLifetime_twinapi;
extern void *get_static_lifetime(void);

#define DEFINE_IINSPECTABLE( pfx, iface_type, impl_type, base_iface )                              \
    DEFINE_IINSPECTABLE_( pfx, iface_type, impl_type, impl_from_##iface_type, iface_type##_iface, &impl->base_iface )

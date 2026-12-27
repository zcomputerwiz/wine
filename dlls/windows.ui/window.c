/*
 * CoreWindow of a view (WineExplorer UWP compatibility, U1.1)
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

#include "private.h"
#include "roapi.h"
#include "appmodel.h"
#include "dispatcherqueue.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(ui);

/*
 * The window of a view that CoreApplication.Run creates on the calling thread. It has no native window yet:
 * it keeps its state, queues its events to the dispatcher of its thread (so they are raised while that thread
 * processes events) and answers the CoreWindow interface. Presentation and input are not implemented.
 */

enum window_event
{
    EVENT_ACTIVATED,
    EVENT_AUTOMATION_PROVIDER_REQUESTED,
    EVENT_CHARACTER_RECEIVED,
    EVENT_CLOSED,
    EVENT_INPUT_ENABLED,
    EVENT_KEY_DOWN,
    EVENT_KEY_UP,
    EVENT_POINTER_CAPTURE_LOST,
    EVENT_POINTER_ENTERED,
    EVENT_POINTER_EXITED,
    EVENT_POINTER_MOVED,
    EVENT_POINTER_PRESSED,
    EVENT_POINTER_RELEASED,
    EVENT_TOUCH_HIT_TESTING,
    EVENT_POINTER_WHEEL_CHANGED,
    EVENT_SIZE_CHANGED,
    EVENT_VISIBILITY_CHANGED,
    EVENT_COUNT
};

struct window_place
{
    DWORD version;
    RECT rect;                  /* not maximized, in screen coordinates */
    DWORD maximized;
};

struct core_window
{
    ICoreWindow ICoreWindow_iface;
    ICoreWindowInterop ICoreWindowInterop_iface;
    LONG ref;

    HWND hwnd;                  /* the native window, created on first need, on the thread of the window */
    SIZE size;                  /* its client size, for SizeChanged */
    BOOL pointer_inside;        /* the mouse is over the window (PointerEntered raised) */
    BYTE system_keys[32];       /* bit per virtual key: pressed as a system key (WM_SYSKEYDOWN), until released */
    struct ui_pointer_state last_pointer;
    UINT32 frame_id;

    struct list entry;          /* the windows of the process */
    DWORD thread_id;
    ICoreDispatcher *dispatcher;
    IUnknown *queue_controller; /* the DispatcherQueue of the view's thread, if this window gave the thread one */

    CRITICAL_SECTION cs;
    BOOL attached;              /* GetForCurrentThread finds it */
    BOOL island;                /* the hidden window of a XAML Islands thread */
    BOOL main;                  /* the first window of an application of a package: its place is kept */
    struct window_place place;  /* before it went to full screen or on top of the others; version 0: none */
    BOOL visible, active, closed, input_enabled, shown;
    CoreWindowFlowDirection flow_direction;
    ICoreCursor *cursor;        /* PointerCursor: an arrow until set; NULL once set to none */
    BOOL cursor_set;
    struct list handlers[EVENT_COUNT];
};

static CRITICAL_SECTION windows_cs;
static CRITICAL_SECTION_DEBUG windows_cs_debug =
{
    0, 0, &windows_cs,
    { &windows_cs_debug.ProcessLocksList, &windows_cs_debug.ProcessLocksList },
    0, 0, { (DWORD_PTR)(__FILE__ ": windows_cs") }
};
static CRITICAL_SECTION windows_cs = { &windows_cs_debug, -1, 0, 0, 0, 0 };
static struct list windows = LIST_INIT( windows );

static inline struct core_window *impl_from_ICoreWindow( ICoreWindow *iface )
{
    return CONTAINING_RECORD( iface, struct core_window, ICoreWindow_iface );
}

/* ---- the event arguments ------------------------------------------------------------------------ */

enum args_kind { ARGS_CLOSED, ARGS_ACTIVATED, ARGS_VISIBILITY, ARGS_INPUT_ENABLED, ARGS_KEY, ARGS_CHARACTER, ARGS_SIZE,
                 ARGS_ACCELERATOR };

struct event_args
{
    ICoreWindowEventArgs ICoreWindowEventArgs_iface;
    IWindowActivatedEventArgs IWindowActivatedEventArgs_iface;
    IVisibilityChangedEventArgs IVisibilityChangedEventArgs_iface;
    IInputEnabledEventArgs IInputEnabledEventArgs_iface;
    IKeyEventArgs IKeyEventArgs_iface;
    ICharacterReceivedEventArgs ICharacterReceivedEventArgs_iface;
    IWindowSizeChangedEventArgs IWindowSizeChangedEventArgs_iface;
    IAcceleratorKeyEventArgs IAcceleratorKeyEventArgs_iface;
    LONG ref;
    enum args_kind kind;
    boolean handled;
    CoreWindowActivationState state;
    boolean visible;        /* VisibilityChanged: visible; InputEnabled: enabled */
    VirtualKey virtual_key;
    UINT32 key_code;
    CorePhysicalKeyStatus key_status;
    CoreAcceleratorKeyEventType accelerator_type;
    Size size;
};

static inline struct event_args *args_from_base( ICoreWindowEventArgs *iface )
{
    return CONTAINING_RECORD( iface, struct event_args, ICoreWindowEventArgs_iface );
}

static inline struct event_args *args_from_activated( IWindowActivatedEventArgs *iface )
{
    return CONTAINING_RECORD( iface, struct event_args, IWindowActivatedEventArgs_iface );
}

static inline struct event_args *args_from_visibility( IVisibilityChangedEventArgs *iface )
{
    return CONTAINING_RECORD( iface, struct event_args, IVisibilityChangedEventArgs_iface );
}

static HRESULT args_query( struct event_args *args, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_ICoreWindowEventArgs ))
        *out = &args->ICoreWindowEventArgs_iface;
    else if (args->kind == ARGS_ACTIVATED && IsEqualGUID( iid, &IID_IWindowActivatedEventArgs ))
        *out = &args->IWindowActivatedEventArgs_iface;
    else if (args->kind == ARGS_VISIBILITY && IsEqualGUID( iid, &IID_IVisibilityChangedEventArgs ))
        *out = &args->IVisibilityChangedEventArgs_iface;
    else if (args->kind == ARGS_INPUT_ENABLED && IsEqualGUID( iid, &IID_IInputEnabledEventArgs ))
        *out = &args->IInputEnabledEventArgs_iface;
    else if (args->kind == ARGS_KEY && IsEqualGUID( iid, &IID_IKeyEventArgs ))
        *out = &args->IKeyEventArgs_iface;
    else if (args->kind == ARGS_CHARACTER && IsEqualGUID( iid, &IID_ICharacterReceivedEventArgs ))
        *out = &args->ICharacterReceivedEventArgs_iface;
    else if (args->kind == ARGS_SIZE && IsEqualGUID( iid, &IID_IWindowSizeChangedEventArgs ))
        *out = &args->IWindowSizeChangedEventArgs_iface;
    else if (args->kind == ARGS_ACCELERATOR && IsEqualGUID( iid, &IID_IAcceleratorKeyEventArgs ))
        *out = &args->IAcceleratorKeyEventArgs_iface;
    else
    {
        *out = NULL;
        return E_NOINTERFACE;
    }
    IUnknown_AddRef( (IUnknown *)*out );
    return S_OK;
}

static ULONG args_addref( struct event_args *args )
{
    return InterlockedIncrement( &args->ref );
}

static ULONG args_release( struct event_args *args )
{
    ULONG ref = InterlockedDecrement( &args->ref );

    if (!ref) free( args );
    return ref;
}

static HRESULT args_class_name( struct event_args *args, HSTRING *name )
{
    const WCHAR *class_name;

    switch (args->kind)
    {
    case ARGS_ACTIVATED: class_name = L"Windows.UI.Core.WindowActivatedEventArgs"; break;
    case ARGS_VISIBILITY: class_name = L"Windows.UI.Core.VisibilityChangedEventArgs"; break;
    case ARGS_INPUT_ENABLED: class_name = L"Windows.UI.Core.InputEnabledEventArgs"; break;
    case ARGS_KEY: class_name = L"Windows.UI.Core.KeyEventArgs"; break;
    case ARGS_CHARACTER: class_name = L"Windows.UI.Core.CharacterReceivedEventArgs"; break;
    case ARGS_SIZE: class_name = L"Windows.UI.Core.WindowSizeChangedEventArgs"; break;
    case ARGS_ACCELERATOR: class_name = L"Windows.UI.Core.AcceleratorKeyEventArgs"; break;
    default: class_name = L"Windows.UI.Core.CoreWindowEventArgs"; break;
    }
    return WindowsCreateString( class_name, wcslen( class_name ), name );
}

static HRESULT WINAPI base_args_QueryInterface( ICoreWindowEventArgs *iface, REFIID iid, void **out )
{
    return args_query( args_from_base( iface ), iid, out );
}

static ULONG WINAPI base_args_AddRef( ICoreWindowEventArgs *iface )
{
    return args_addref( args_from_base( iface ) );
}

static ULONG WINAPI base_args_Release( ICoreWindowEventArgs *iface )
{
    return args_release( args_from_base( iface ) );
}

static HRESULT WINAPI base_args_GetIids( ICoreWindowEventArgs *iface, ULONG *count, IID **iids )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI base_args_GetRuntimeClassName( ICoreWindowEventArgs *iface, HSTRING *name )
{
    return args_class_name( args_from_base( iface ), name );
}

static HRESULT WINAPI base_args_GetTrustLevel( ICoreWindowEventArgs *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI base_args_get_Handled( ICoreWindowEventArgs *iface, boolean *value )
{
    *value = args_from_base( iface )->handled;
    return S_OK;
}

static HRESULT WINAPI base_args_put_Handled( ICoreWindowEventArgs *iface, boolean value )
{
    args_from_base( iface )->handled = value;
    return S_OK;
}

static const ICoreWindowEventArgsVtbl base_args_vtbl =
{
    base_args_QueryInterface,
    base_args_AddRef,
    base_args_Release,
    base_args_GetIids,
    base_args_GetRuntimeClassName,
    base_args_GetTrustLevel,
    base_args_get_Handled,
    base_args_put_Handled,
};

static HRESULT WINAPI activated_args_QueryInterface( IWindowActivatedEventArgs *iface, REFIID iid, void **out )
{
    return args_query( args_from_activated( iface ), iid, out );
}

static ULONG WINAPI activated_args_AddRef( IWindowActivatedEventArgs *iface )
{
    return args_addref( args_from_activated( iface ) );
}

static ULONG WINAPI activated_args_Release( IWindowActivatedEventArgs *iface )
{
    return args_release( args_from_activated( iface ) );
}

static HRESULT WINAPI activated_args_GetIids( IWindowActivatedEventArgs *iface, ULONG *count, IID **iids )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI activated_args_GetRuntimeClassName( IWindowActivatedEventArgs *iface, HSTRING *name )
{
    return args_class_name( args_from_activated( iface ), name );
}

static HRESULT WINAPI activated_args_GetTrustLevel( IWindowActivatedEventArgs *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI activated_args_get_WindowActivationState( IWindowActivatedEventArgs *iface,
                                                                CoreWindowActivationState *value )
{
    *value = args_from_activated( iface )->state;
    return S_OK;
}

static const IWindowActivatedEventArgsVtbl activated_args_vtbl =
{
    activated_args_QueryInterface,
    activated_args_AddRef,
    activated_args_Release,
    activated_args_GetIids,
    activated_args_GetRuntimeClassName,
    activated_args_GetTrustLevel,
    activated_args_get_WindowActivationState,
};

static HRESULT WINAPI visibility_args_QueryInterface( IVisibilityChangedEventArgs *iface, REFIID iid, void **out )
{
    return args_query( args_from_visibility( iface ), iid, out );
}

static ULONG WINAPI visibility_args_AddRef( IVisibilityChangedEventArgs *iface )
{
    return args_addref( args_from_visibility( iface ) );
}

static ULONG WINAPI visibility_args_Release( IVisibilityChangedEventArgs *iface )
{
    return args_release( args_from_visibility( iface ) );
}

static HRESULT WINAPI visibility_args_GetIids( IVisibilityChangedEventArgs *iface, ULONG *count, IID **iids )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI visibility_args_GetRuntimeClassName( IVisibilityChangedEventArgs *iface, HSTRING *name )
{
    return args_class_name( args_from_visibility( iface ), name );
}

static HRESULT WINAPI visibility_args_GetTrustLevel( IVisibilityChangedEventArgs *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI visibility_args_get_Visible( IVisibilityChangedEventArgs *iface, boolean *value )
{
    *value = args_from_visibility( iface )->visible;
    return S_OK;
}

static const IVisibilityChangedEventArgsVtbl visibility_args_vtbl =
{
    visibility_args_QueryInterface,
    visibility_args_AddRef,
    visibility_args_Release,
    visibility_args_GetIids,
    visibility_args_GetRuntimeClassName,
    visibility_args_GetTrustLevel,
    visibility_args_get_Visible,
};

#define ARGS_COMMON( name, type, member )                                                              \
    static inline struct event_args *args_from_##name( type *iface )                                  \
    {                                                                                                 \
        return CONTAINING_RECORD( iface, struct event_args, member );                                 \
    }                                                                                                 \
    static HRESULT WINAPI name##_args_QueryInterface( type *iface, REFIID iid, void **out )            \
    {                                                                                                 \
        return args_query( args_from_##name( iface ), iid, out );                                     \
    }                                                                                                 \
    static ULONG WINAPI name##_args_AddRef( type *iface )                                              \
    {                                                                                                 \
        return args_addref( args_from_##name( iface ) );                                              \
    }                                                                                                 \
    static ULONG WINAPI name##_args_Release( type *iface )                                             \
    {                                                                                                 \
        return args_release( args_from_##name( iface ) );                                             \
    }                                                                                                 \
    static HRESULT WINAPI name##_args_GetIids( type *iface, ULONG *count, IID **iids )                 \
    {                                                                                                 \
        return E_NOTIMPL;                                                                             \
    }                                                                                                 \
    static HRESULT WINAPI name##_args_GetRuntimeClassName( type *iface, HSTRING *class_name )          \
    {                                                                                                 \
        return args_class_name( args_from_##name( iface ), class_name );                              \
    }                                                                                                 \
    static HRESULT WINAPI name##_args_GetTrustLevel( type *iface, TrustLevel *level )                  \
    {                                                                                                 \
        *level = BaseTrust;                                                                           \
        return S_OK;                                                                                  \
    }

ARGS_COMMON( input_enabled, IInputEnabledEventArgs, IInputEnabledEventArgs_iface )
ARGS_COMMON( key, IKeyEventArgs, IKeyEventArgs_iface )
ARGS_COMMON( character, ICharacterReceivedEventArgs, ICharacterReceivedEventArgs_iface )
ARGS_COMMON( size, IWindowSizeChangedEventArgs, IWindowSizeChangedEventArgs_iface )
ARGS_COMMON( accelerator, IAcceleratorKeyEventArgs, IAcceleratorKeyEventArgs_iface )

static HRESULT WINAPI input_enabled_args_get_InputEnabled( IInputEnabledEventArgs *iface, boolean *value )
{
    *value = args_from_input_enabled( iface )->visible;
    return S_OK;
}

static const IInputEnabledEventArgsVtbl input_enabled_args_vtbl =
{
    input_enabled_args_QueryInterface,
    input_enabled_args_AddRef,
    input_enabled_args_Release,
    input_enabled_args_GetIids,
    input_enabled_args_GetRuntimeClassName,
    input_enabled_args_GetTrustLevel,
    input_enabled_args_get_InputEnabled,
};

static HRESULT WINAPI key_args_get_VirtualKey( IKeyEventArgs *iface, VirtualKey *value )
{
    *value = args_from_key( iface )->virtual_key;
    return S_OK;
}

static HRESULT WINAPI key_args_get_KeyStatus( IKeyEventArgs *iface, CorePhysicalKeyStatus *value )
{
    *value = args_from_key( iface )->key_status;
    return S_OK;
}

static const IKeyEventArgsVtbl key_args_vtbl =
{
    key_args_QueryInterface,
    key_args_AddRef,
    key_args_Release,
    key_args_GetIids,
    key_args_GetRuntimeClassName,
    key_args_GetTrustLevel,
    key_args_get_VirtualKey,
    key_args_get_KeyStatus,
};

static HRESULT WINAPI character_args_get_KeyCode( ICharacterReceivedEventArgs *iface, UINT32 *value )
{
    *value = args_from_character( iface )->key_code;
    return S_OK;
}

static HRESULT WINAPI character_args_get_KeyStatus( ICharacterReceivedEventArgs *iface, CorePhysicalKeyStatus *value )
{
    *value = args_from_character( iface )->key_status;
    return S_OK;
}

static const ICharacterReceivedEventArgsVtbl character_args_vtbl =
{
    character_args_QueryInterface,
    character_args_AddRef,
    character_args_Release,
    character_args_GetIids,
    character_args_GetRuntimeClassName,
    character_args_GetTrustLevel,
    character_args_get_KeyCode,
    character_args_get_KeyStatus,
};

static HRESULT WINAPI size_args_get_Size( IWindowSizeChangedEventArgs *iface, Size *value )
{
    *value = args_from_size( iface )->size;
    return S_OK;
}

static const IWindowSizeChangedEventArgsVtbl size_args_vtbl =
{
    size_args_QueryInterface,
    size_args_AddRef,
    size_args_Release,
    size_args_GetIids,
    size_args_GetRuntimeClassName,
    size_args_GetTrustLevel,
    size_args_get_Size,
};

static HRESULT WINAPI accelerator_args_get_EventType( IAcceleratorKeyEventArgs *iface, CoreAcceleratorKeyEventType *value )
{
    *value = args_from_accelerator( iface )->accelerator_type;
    return S_OK;
}

static HRESULT WINAPI accelerator_args_get_VirtualKey( IAcceleratorKeyEventArgs *iface, VirtualKey *value )
{
    *value = args_from_accelerator( iface )->virtual_key;
    return S_OK;
}

static HRESULT WINAPI accelerator_args_get_KeyStatus( IAcceleratorKeyEventArgs *iface, CorePhysicalKeyStatus *value )
{
    *value = args_from_accelerator( iface )->key_status;
    return S_OK;
}

static const IAcceleratorKeyEventArgsVtbl accelerator_args_vtbl =
{
    accelerator_args_QueryInterface,
    accelerator_args_AddRef,
    accelerator_args_Release,
    accelerator_args_GetIids,
    accelerator_args_GetRuntimeClassName,
    accelerator_args_GetTrustLevel,
    accelerator_args_get_EventType,
    accelerator_args_get_VirtualKey,
    accelerator_args_get_KeyStatus,
};

static struct event_args *args_create( enum args_kind kind )
{
    struct event_args *args;

    if (!(args = calloc( 1, sizeof(*args) ))) return NULL;
    args->IAcceleratorKeyEventArgs_iface.lpVtbl = &accelerator_args_vtbl;
    args->IInputEnabledEventArgs_iface.lpVtbl = &input_enabled_args_vtbl;
    args->IKeyEventArgs_iface.lpVtbl = &key_args_vtbl;
    args->ICharacterReceivedEventArgs_iface.lpVtbl = &character_args_vtbl;
    args->IWindowSizeChangedEventArgs_iface.lpVtbl = &size_args_vtbl;
    args->ICoreWindowEventArgs_iface.lpVtbl = &base_args_vtbl;
    args->IWindowActivatedEventArgs_iface.lpVtbl = &activated_args_vtbl;
    args->IVisibilityChangedEventArgs_iface.lpVtbl = &visibility_args_vtbl;
    args->ref = 1;
    args->kind = kind;
    return args;
}

/* ---- raising the events, on the thread of the window --------------------------------------------- */

static void window_raise( struct core_window *window, enum window_event event, struct event_args *args )
{
    unsigned int i, count;
    IUnknown **handlers = ui_handler_snapshot( &window->handlers[event], &window->cs, &count );

    for (i = 0; i < count; i++)
    {
        switch (event)
        {
        case EVENT_ACTIVATED:
            ITypedEventHandler_CoreWindow_WindowActivatedEventArgs_Invoke(
                (ITypedEventHandler_CoreWindow_WindowActivatedEventArgs *)handlers[i], &window->ICoreWindow_iface,
                &args->IWindowActivatedEventArgs_iface );
            break;
        case EVENT_CLOSED:
            ITypedEventHandler_CoreWindow_CoreWindowEventArgs_Invoke(
                (ITypedEventHandler_CoreWindow_CoreWindowEventArgs *)handlers[i], &window->ICoreWindow_iface,
                &args->ICoreWindowEventArgs_iface );
            break;
        case EVENT_VISIBILITY_CHANGED:
            ITypedEventHandler_CoreWindow_VisibilityChangedEventArgs_Invoke(
                (ITypedEventHandler_CoreWindow_VisibilityChangedEventArgs *)handlers[i], &window->ICoreWindow_iface,
                &args->IVisibilityChangedEventArgs_iface );
            break;
        case EVENT_INPUT_ENABLED:
            ITypedEventHandler_CoreWindow_InputEnabledEventArgs_Invoke(
                (ITypedEventHandler_CoreWindow_InputEnabledEventArgs *)handlers[i], &window->ICoreWindow_iface,
                &args->IInputEnabledEventArgs_iface );
            break;
        case EVENT_KEY_DOWN:
        case EVENT_KEY_UP:
            ITypedEventHandler_CoreWindow_KeyEventArgs_Invoke(
                (ITypedEventHandler_CoreWindow_KeyEventArgs *)handlers[i], &window->ICoreWindow_iface,
                &args->IKeyEventArgs_iface );
            break;
        case EVENT_CHARACTER_RECEIVED:
            ITypedEventHandler_CoreWindow_CharacterReceivedEventArgs_Invoke(
                (ITypedEventHandler_CoreWindow_CharacterReceivedEventArgs *)handlers[i], &window->ICoreWindow_iface,
                &args->ICharacterReceivedEventArgs_iface );
            break;
        case EVENT_SIZE_CHANGED:
            ITypedEventHandler_CoreWindow_WindowSizeChangedEventArgs_Invoke(
                (ITypedEventHandler_CoreWindow_WindowSizeChangedEventArgs *)handlers[i], &window->ICoreWindow_iface,
                &args->IWindowSizeChangedEventArgs_iface );
            break;
        default:
            break;
        }
    }
    ui_handler_snapshot_free( handlers, count );
}

enum window_op { OP_VISIBILITY, OP_ACTIVATED, OP_CLOSED, OP_INPUT_ENABLED };

struct window_event_item
{
    struct core_window *window;
    enum window_op op;
    boolean visible;
    CoreWindowActivationState state;
};

static void window_event_run( void *context )
{
    struct window_event_item *item = context;
    struct core_window *window = item->window;
    struct event_args *args = NULL;

    switch (item->op)
    {
    case OP_VISIBILITY:
        if ((args = args_create( ARGS_VISIBILITY )))
        {
            args->visible = item->visible;
            window_raise( window, EVENT_VISIBILITY_CHANGED, args );
        }
        break;
    case OP_ACTIVATED:
        if ((args = args_create( ARGS_ACTIVATED )))
        {
            args->state = item->state;
            window_raise( window, EVENT_ACTIVATED, args );
        }
        break;
    case OP_INPUT_ENABLED:
        if ((args = args_create( ARGS_INPUT_ENABLED )))
        {
            args->visible = item->visible;
            window_raise( window, EVENT_INPUT_ENABLED, args );
        }
        break;
    case OP_CLOSED:
        if ((args = args_create( ARGS_CLOSED ))) window_raise( window, EVENT_CLOSED, args );
        /* the dispatcher stops once what was queued has run */
        ui_dispatcher_quit( window->dispatcher );
        break;
    }
    if (args) args_release( args );
    ICoreWindow_Release( &window->ICoreWindow_iface );
    free( item );
}

static void window_post_state( struct core_window *window, enum window_op op, boolean visible,
                               CoreWindowActivationState state )
{
    struct window_event_item *item;

    if (!(item = calloc( 1, sizeof(*item) ))) return;
    item->window = window;
    item->op = op;
    item->visible = visible;
    item->state = state;
    ICoreWindow_AddRef( &window->ICoreWindow_iface );
    if (FAILED(ui_dispatcher_post( window->dispatcher, CoreDispatcherPriority_Normal, window_event_run, item )))
    {
        ICoreWindow_Release( &window->ICoreWindow_iface );
        free( item );
    }
}

static void window_post( struct core_window *window, enum window_op op, boolean visible )
{
    window_post_state( window, op, visible, CoreWindowActivationState_CodeActivated );
}

/* ---- the native window ---------------------------------------------------------------------------- */

#define CORE_WINDOW_CLASS L"Windows.UI.Core.CoreWindow"
#define DEFAULT_CLIENT_WIDTH 1200
#define DEFAULT_CLIENT_HEIGHT 900

static HRESULT window_close_internal( struct core_window *impl );
static BOOL CALLBACK register_window_class( INIT_ONCE *once, void *param, void **context );
static LRESULT CALLBACK core_window_proc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp );

static struct core_window *window_from_hwnd( HWND hwnd )
{
    return (struct core_window *)GetWindowLongPtrW( hwnd, GWLP_USERDATA );
}

/* Where the window of an application was when it was closed, in the user's registry. Measured on Windows 10 19045 with
 * two applications: place, size and "maximized" come back at the next start; a window that was closed while minimized
 * comes back as it would have been restored; nothing is kept of a program that was killed; a window that would be partly
 * off the work area is moved onto it with its size, and one that is wider or higher than it comes back maximized, to be
 * restored to the size of a first start. */
static const WCHAR positions_key[] = L"Software\\WineExplorer\\ApplicationFrame\\Positions";

#define WINDOW_PLACE_VERSION 1

static BOOL window_place_name( WCHAR *aumid )
{
    UINT32 len = APPLICATION_USER_MODEL_ID_MAX_LENGTH;

    return !GetCurrentApplicationUserModelId( &len, aumid );
}

static BOOL window_place_load( struct core_window *window, struct window_place *place )
{
    WCHAR aumid[APPLICATION_USER_MODEL_ID_MAX_LENGTH];
    DWORD size = sizeof(*place);

    if (!window->main || !window_place_name( aumid )) return FALSE;
    if (RegGetValueW( HKEY_CURRENT_USER, positions_key, aumid, RRF_RT_REG_BINARY, NULL, place, &size )) return FALSE;
    if (size != sizeof(*place) || place->version != WINDOW_PLACE_VERSION) return FALSE;
    /* the user can write anything there */
    return place->rect.left >= -0x8000 && place->rect.top >= -0x8000 && place->rect.right <= 0x7fff && place->rect.bottom <= 0x7fff &&
           place->rect.left < place->rect.right && place->rect.top < place->rect.bottom;
}

/* full screen, or kept on top of the others: that is not the place of the application's window */
static BOOL window_is_special( HWND hwnd )
{
    return (GetWindowLongW( hwnd, GWL_STYLE ) & WS_CAPTION) != WS_CAPTION || (GetWindowLongW( hwnd, GWL_EXSTYLE ) & WS_EX_TOPMOST);
}

static void window_place_get( HWND hwnd, struct window_place *place )
{
    WINDOWPLACEMENT placement = { sizeof(placement) };
    DWORD style = GetWindowLongW( hwnd, GWL_STYLE );
    MONITORINFO info = { sizeof(info) };

    place->version = WINDOW_PLACE_VERSION;
    place->maximized = FALSE;
    if (!(style & (WS_MINIMIZE | WS_MAXIMIZE)))
    {
        GetWindowRect( hwnd, &place->rect );
        return;
    }
    GetWindowPlacement( hwnd, &placement );
    /* counted from the work area of the monitor that this rectangle is on, which need not be the one where the window is
     * maximized; found as SetWindowPlacement finds it (docs/WINDOWS_MONITOR_DPI.md of WineExplorer) */
    place->rect = placement.rcNormalPosition;
    if (GetMonitorInfoW( MonitorFromRect( &place->rect, MONITOR_DEFAULTTONEAREST ), &info ))
        OffsetRect( &place->rect, info.rcWork.left - info.rcMonitor.left, info.rcWork.top - info.rcMonitor.top );
    place->maximized = (style & WS_MINIMIZE) ? !!(placement.flags & WPF_RESTORETOMAXIMIZED) : TRUE;
}

static void window_place_save( struct core_window *window )
{
    WCHAR aumid[APPLICATION_USER_MODEL_ID_MAX_LENGTH];
    struct window_place place = window->place;
    LSTATUS status;

    if (!window->main || !window->shown || !window_place_name( aumid )) return;
    if (!window_is_special( window->hwnd )) window_place_get( window->hwnd, &place );
    else if (!place.version) return;
    TRACE( "%s: %s, maximized %lu.\n", debugstr_w( aumid ), wine_dbgstr_rect( &place.rect ), place.maximized );
    if ((status = RegSetKeyValueW( HKEY_CURRENT_USER, positions_key, aumid, REG_BINARY, &place, sizeof(place) )))
        WARN( "the place of the window is not kept, error %lu.\n", status );
}

/* the rectangle of the window when it is created, and whether its position is known too */
static BOOL window_get_start_rect( struct core_window *window, RECT *rect, BOOL *maximized )
{
    MONITORINFO info = { sizeof(info) };
    struct window_place place;
    BOOL saved;

    *maximized = FALSE;
    if ((saved = window_place_load( window, &place )))
    {
        *rect = place.rect;
        *maximized = !!place.maximized;
        if (GetMonitorInfoW( MonitorFromRect( rect, MONITOR_DEFAULTTONEAREST ), &info ) &&
            (rect->right - rect->left > info.rcWork.right - info.rcWork.left || rect->bottom - rect->top > info.rcWork.bottom - info.rcWork.top))
        {
            *maximized = TRUE;
            saved = FALSE;
        }
    }
    if (!saved)
    {
        SetRect( rect, 0, 0, DEFAULT_CLIENT_WIDTH, DEFAULT_CLIENT_HEIGHT );
        AdjustWindowRectEx( rect, WS_OVERLAPPEDWINDOW, FALSE, 0 );
        OffsetRect( rect, -rect->left, -rect->top );
    }
    if (GetMonitorInfoW( MonitorFromRect( rect, MONITOR_DEFAULTTONEAREST ), &info ))
    {
        int width = min( rect->right - rect->left, info.rcWork.right - info.rcWork.left );
        int height = min( rect->bottom - rect->top, info.rcWork.bottom - info.rcWork.top );

        rect->left = max( info.rcWork.left, min( rect->left, info.rcWork.right - width ) );
        rect->top = max( info.rcWork.top, min( rect->top, info.rcWork.bottom - height ) );
        rect->right = rect->left + width;
        rect->bottom = rect->top + height;
    }
    return saved;
}

/* the client rectangle in screen coordinates; with no native window yet, the size the window will have */
static void window_get_client_rect( struct core_window *window, RECT *rect )
{
    RECT frame = { 0 };
    BOOL maximized;

    if (window->hwnd)
    {
        POINT origin = { 0, 0 };

        GetClientRect( window->hwnd, rect );
        ClientToScreen( window->hwnd, &origin );
        OffsetRect( rect, origin.x, origin.y );
        return;
    }
    rect->left = rect->top = 0;
    if (window->island)
    {
        rect->right = rect->bottom = 1;
        return;
    }
    window_get_start_rect( window, rect, &maximized );
    AdjustWindowRectEx( &frame, WS_OVERLAPPEDWINDOW, FALSE, 0 );
    OffsetRect( rect, -rect->left, -rect->top );
    rect->right = max( 0, rect->right - (frame.right - frame.left) );
    rect->bottom = max( 0, rect->bottom - (frame.bottom - frame.top) );
}

/* The display name of the application of the process (AppInfo.Current: its VisualElements DisplayName, which Windows shows
 * in the title bar of the frame and as the caption of the CoreWindow, measured with the Store Calculator: "Calculator"), or
 * an empty string without a package */
static void window_app_display_name( WCHAR *buffer, UINT32 size )
{
    __x_ABI_CWindows_CApplicationModel_CIAppInfoStatics *statics;
    __x_ABI_CWindows_CApplicationModel_CIAppDisplayInfo *display;
    __x_ABI_CWindows_CApplicationModel_CIAppInfo *info;
    HSTRING class_name, str = NULL;
    HRESULT hr;

    buffer[0] = 0;
    if (FAILED(WindowsCreateString( RuntimeClass_Windows_ApplicationModel_AppInfo,
                                    wcslen( RuntimeClass_Windows_ApplicationModel_AppInfo ), &class_name ))) return;
    hr = RoGetActivationFactory( class_name, &IID___x_ABI_CWindows_CApplicationModel_CIAppInfoStatics, (void **)&statics );
    WindowsDeleteString( class_name );
    if (FAILED(hr)) return;
    if (SUCCEEDED(__x_ABI_CWindows_CApplicationModel_CIAppInfoStatics_get_Current( statics, &info )))
    {
        if (SUCCEEDED(__x_ABI_CWindows_CApplicationModel_CIAppInfo_get_DisplayInfo( info, &display )))
        {
            __x_ABI_CWindows_CApplicationModel_CIAppDisplayInfo_get_DisplayName( display, &str );
            __x_ABI_CWindows_CApplicationModel_CIAppDisplayInfo_Release( display );
        }
        __x_ABI_CWindows_CApplicationModel_CIAppInfo_Release( info );
    }
    __x_ABI_CWindows_CApplicationModel_CIAppInfoStatics_Release( statics );
    lstrcpynW( buffer, WindowsGetStringRawBuffer( str, NULL ), size );
    WindowsDeleteString( str );
}

/* The native window is created on the thread of the window, when the application first needs it (Activate or
 * ICoreWindowInterop::WindowHandle), hidden. */
static BOOL window_ensure_native( struct core_window *window )
{
    static INIT_ONCE class_once = INIT_ONCE_STATIC_INIT;
    WCHAR title[MAX_PATH], *name;
    RECT rect;
    BOOL saved, maximized;
    DWORD style = WS_OVERLAPPEDWINDOW;

    if (window->hwnd) return TRUE;
    if (window->thread_id != GetCurrentThreadId()) return FALSE;
    InitOnceExecuteOnce( &class_once, register_window_class, NULL, NULL );

    /* Observed on Windows 11: the window of an islands thread is a hidden 1x1 child of the message-only window,
     * named after the XAML source, with no redirection bitmap */
    if (window->island)
    {
        window->hwnd = CreateWindowExW( WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP, CORE_WINDOW_CLASS,
                                        L"DesktopWindowXamlSource", WS_CHILD | WS_CLIPSIBLINGS, 0, 0, 1, 1,
                                        HWND_MESSAGE, NULL, NULL, window );
        if (!window->hwnd)
        {
            WARN( "failed to create the native window, error %lu\n", GetLastError() );
            return FALSE;
        }
        window->size.cx = window->size.cy = 1;
        return TRUE;
    }

    /* the application's display name; the name of the executable for a process without a package */
    window_app_display_name( title, ARRAY_SIZE(title) );
    if (title[0]) name = title;
    else
    {
        GetModuleFileNameW( NULL, title, ARRAY_SIZE(title) );
        name = wcsrchr( title, '\\' );
        name = name ? name + 1 : title;
    }

    /* The thread of a view is per-monitor DPI aware, as a packaged application's is on Windows, and its window has
     * the thread's context. Another window of the same process can then be made its child (SetParent needs windows
     * of the same awareness), as a XAML host inside the CoreWindow does. */
    SetThreadDpiAwarenessContext( DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE );

    saved = window_get_start_rect( window, &rect, &maximized );
    if (maximized) style |= WS_MAXIMIZE;
    window->hwnd = CreateWindowExW( 0, CORE_WINDOW_CLASS, name, style, saved ? rect.left : CW_USEDEFAULT, saved ? rect.top : CW_USEDEFAULT,
                                    rect.right - rect.left, rect.bottom - rect.top, NULL, NULL, NULL, window );
    if (!window->hwnd)
    {
        WARN( "failed to create the native window, error %lu\n", GetLastError() );
        return FALSE;
    }
    window_get_client_rect( window, &rect );
    window->size.cx = rect.right - rect.left;
    window->size.cy = rect.bottom - rect.top;
    return TRUE;
}

static BOOL CALLBACK register_window_class( INIT_ONCE *once, void *param, void **context )
{
    WNDCLASSEXW cls = { sizeof(cls) };

    cls.style = CS_DBLCLKS;
    cls.lpfnWndProc = core_window_proc;
    cls.hCursor = LoadCursorW( NULL, (const WCHAR *)IDC_ARROW );
    cls.lpszClassName = CORE_WINDOW_CLASS;
    RegisterClassExW( &cls );
    return TRUE;
}

static void window_raise_key( struct core_window *window, enum window_event event, enum args_kind kind, WPARAM wp,
                              LPARAM lp, BOOL released, BOOL *handled )
{
    struct event_args *args;

    if (!(args = args_create( kind ))) return;
    if (kind == ARGS_KEY) args->virtual_key = wp;
    else args->key_code = wp;
    args->key_status.RepeatCount = LOWORD( lp );
    args->key_status.ScanCode = (lp >> 16) & 0xff;
    args->key_status.IsExtendedKey = !!(lp & (1 << 24));
    args->key_status.IsMenuKeyDown = !!(lp & (1 << 29));
    args->key_status.WasKeyDown = !!(lp & (1 << 30));
    args->key_status.IsKeyReleased = released;
    window_raise( window, event, args );
    *handled = args->handled;
    args_release( args );
}

/* AcceleratorKeyActivated of the window's dispatcher, raised for each key and character message before the window's
 * own key events (KeyDown, KeyUp, CharacterReceived); returns whether a handler marked it handled, in which case the
 * window's events are not raised for the message */
static BOOL window_raise_accelerator( struct core_window *window, UINT msg, WPARAM wp, LPARAM lp )
{
    CoreAcceleratorKeyEventType type;
    struct event_args *args;
    unsigned int i, count;
    IUnknown **handlers;
    BOOL handled;

    switch (msg)
    {
    case WM_KEYDOWN:     type = CoreAcceleratorKeyEventType_KeyDown; break;
    case WM_KEYUP:       type = CoreAcceleratorKeyEventType_KeyUp; break;
    case WM_CHAR:        type = CoreAcceleratorKeyEventType_Character; break;
    case WM_DEADCHAR:    type = CoreAcceleratorKeyEventType_DeadCharacter; break;
    case WM_SYSKEYDOWN:  type = CoreAcceleratorKeyEventType_SystemKeyDown; break;
    case WM_SYSKEYUP:    type = CoreAcceleratorKeyEventType_SystemKeyUp; break;
    case WM_SYSCHAR:     type = CoreAcceleratorKeyEventType_SystemCharacter; break;
    case WM_SYSDEADCHAR: type = CoreAcceleratorKeyEventType_SystemDeadCharacter; break;
    default: return FALSE;
    }

    handlers = ui_dispatcher_accelerator_handlers( window->dispatcher, &count );
    if (!count || !(args = args_create( ARGS_ACCELERATOR )))
    {
        ui_handler_snapshot_free( handlers, count );
        return FALSE;
    }
    args->accelerator_type = type;
    args->virtual_key = wp;
    args->key_status.RepeatCount = LOWORD( lp );
    args->key_status.ScanCode = (lp >> 16) & 0xff;
    args->key_status.IsExtendedKey = !!(lp & (1 << 24));
    args->key_status.IsMenuKeyDown = !!(lp & (1 << 29));
    args->key_status.WasKeyDown = !!(lp & (1 << 30));
    args->key_status.IsKeyReleased = !!(lp & (1u << 31));
    for (i = 0; i < count; i++)
        ITypedEventHandler_CoreDispatcher_AcceleratorKeyEventArgs_Invoke(
            (ITypedEventHandler_CoreDispatcher_AcceleratorKeyEventArgs *)handlers[i], window->dispatcher,
            &args->IAcceleratorKeyEventArgs_iface );
    ui_handler_snapshot_free( handlers, count );
    handled = args->handled;
    args_release( args );
    return handled;
}

static VirtualKeyModifiers current_modifiers(void)
{
    VirtualKeyModifiers modifiers = VirtualKeyModifiers_None;

    if (GetKeyState( VK_CONTROL ) & 0x8000) modifiers |= VirtualKeyModifiers_Control;
    if (GetKeyState( VK_MENU ) & 0x8000) modifiers |= VirtualKeyModifiers_Menu;
    if (GetKeyState( VK_SHIFT ) & 0x8000) modifiers |= VirtualKeyModifiers_Shift;
    if ((GetKeyState( VK_LWIN ) | GetKeyState( VK_RWIN )) & 0x8000) modifiers |= VirtualKeyModifiers_Windows;
    return modifiers;
}

/* a pointer event of the mouse; x and y are client coordinates; the buttons are the MK_ flags of the message */
static BOOL window_raise_pointer( struct core_window *window, enum window_event event, int x, int y, WPARAM keys,
                                  PointerUpdateKind kind, int wheel_delta, BOOL horizontal )
{
    IPointerEventArgs *args;
    struct ui_pointer_state state = {0};
    unsigned int i, count;
    IUnknown **handlers;
    BOOL handled;

    state.x = x;
    state.y = y;
    state.pointer_id = 1;
    state.frame_id = ++window->frame_id;
    state.timestamp = GetTickCount64() * 1000;
    state.left = !!(keys & MK_LBUTTON);
    state.right = !!(keys & MK_RBUTTON);
    state.middle = !!(keys & MK_MBUTTON);
    state.x1 = !!(keys & MK_XBUTTON1);
    state.x2 = !!(keys & MK_XBUTTON2);
    state.wheel_delta = wheel_delta;
    state.horizontal_wheel = horizontal;
    state.update_kind = kind;
    state.modifiers = current_modifiers();
    window->last_pointer = state;

    if (!(args = ui_pointer_args_create( &state ))) return FALSE;
    handlers = ui_handler_snapshot( &window->handlers[event], &window->cs, &count );
    for (i = 0; i < count; i++)
        ITypedEventHandler_CoreWindow_PointerEventArgs_Invoke( (ITypedEventHandler_CoreWindow_PointerEventArgs *)handlers[i],
                                                                &window->ICoreWindow_iface, args );
    ui_handler_snapshot_free( handlers, count );
    handled = ui_pointer_args_handled( args );
    IPointerEventArgs_Release( args );
    return handled;
}

static void window_set_active( struct core_window *window, BOOL active, CoreWindowActivationState state )
{
    BOOL changed;

    EnterCriticalSection( &window->cs );
    changed = window->active != active;
    window->active = active;
    LeaveCriticalSection( &window->cs );
    if (changed) window_post_state( window, OP_ACTIVATED, 0, state );
}

static void window_set_visible( struct core_window *window, BOOL visible )
{
    BOOL changed;

    EnterCriticalSection( &window->cs );
    changed = window->visible != visible;
    window->visible = visible;
    LeaveCriticalSection( &window->cs );
    if (changed) window_post( window, OP_VISIBILITY, visible );
}

static LRESULT CALLBACK core_window_proc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    struct core_window *window = msg == WM_NCCREATE ? NULL : window_from_hwnd( hwnd );
    BOOL handled = FALSE;

    if (msg == WM_NCCREATE)
    {
        SetWindowLongPtrW( hwnd, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTW *)lp)->lpCreateParams );
        return DefWindowProcW( hwnd, msg, wp, lp );
    }
    if (!window || window->closed) return DefWindowProcW( hwnd, msg, wp, lp );

    switch (msg)
    {
    case WM_ACTIVATE:
        if (LOWORD( wp ) == WA_INACTIVE) window_set_active( window, FALSE, CoreWindowActivationState_Deactivated );
        else window_set_active( window, TRUE, LOWORD( wp ) == WA_CLICKACTIVE ?
                                CoreWindowActivationState_PointerActivated : CoreWindowActivationState_CodeActivated );
        break;

    case WM_SIZE:
        if (wp == SIZE_MINIMIZED) window_set_visible( window, FALSE );
        else
        {
            if (wp == SIZE_RESTORED || wp == SIZE_MAXIMIZED) window_set_visible( window, IsWindowVisible( hwnd ) );
            if ((int)LOWORD( lp ) != window->size.cx || (int)HIWORD( lp ) != window->size.cy)
            {
                struct event_args *args;

                window->size.cx = LOWORD( lp );
                window->size.cy = HIWORD( lp );
                if ((args = args_create( ARGS_SIZE )))
                {
                    args->size.Width = window->size.cx;
                    args->size.Height = window->size.cy;
                    window_raise( window, EVENT_SIZE_CHANGED, args );
                    args_release( args );
                }
            }
        }
        break;

    /* Observed on Windows 10 19045 (tests/uwp/u1_1, present mode): every key and character message raises the
     * dispatcher's AcceleratorKeyActivated first; KeyDown, KeyUp and CharacterReceived follow only for plain keys. A
     * system key (Alt held: SystemKeyDown, SystemCharacter, SystemKeyUp) raises no window event, and neither does the
     * plain key-up that ends a key pressed as a system key (the Alt key itself after Alt+1). */
    case WM_KEYDOWN:
        window->system_keys[(wp & 0xff) / 8] &= ~(1 << (wp & 7));
        if (window_raise_accelerator( window, msg, wp, lp ))
        {
            /* a handled key has no character either (Windows 10 19045). TranslateMessage has posted it already, with the
             * key's own lparam; any other character in the queue is not this key's and stays */
            MSG character;
            while (PeekMessageW( &character, hwnd, WM_CHAR, WM_DEADCHAR, PM_NOREMOVE | PM_NOYIELD ) &&
                   character.lParam == lp)
                PeekMessageW( &character, hwnd, character.message, character.message, PM_REMOVE | PM_NOYIELD );
            return 0;
        }
        window_raise_key( window, EVENT_KEY_DOWN, ARGS_KEY, wp, lp, FALSE, &handled );
        if (handled) return 0;
        break;
    case WM_SYSKEYDOWN:
        window->system_keys[(wp & 0xff) / 8] |= 1 << (wp & 7);
        if (window_raise_accelerator( window, msg, wp, lp )) return 0;
        break;
    case WM_KEYUP:
        if (window->system_keys[(wp & 0xff) / 8] & (1 << (wp & 7)))
        {
            window->system_keys[(wp & 0xff) / 8] &= ~(1 << (wp & 7));
            if (window_raise_accelerator( window, msg, wp, lp )) return 0;
            break;
        }
        if (window_raise_accelerator( window, msg, wp, lp )) return 0;
        window_raise_key( window, EVENT_KEY_UP, ARGS_KEY, wp, lp, TRUE, &handled );
        if (handled) return 0;
        break;
    case WM_SYSKEYUP:
        window->system_keys[(wp & 0xff) / 8] &= ~(1 << (wp & 7));
        if (window_raise_accelerator( window, msg, wp, lp )) return 0;
        break;
    case WM_CHAR:
        if (window_raise_accelerator( window, msg, wp, lp )) return 0;
        window_raise_key( window, EVENT_CHARACTER_RECEIVED, ARGS_CHARACTER, wp, lp, FALSE, &handled );
        return 0;
    case WM_DEADCHAR:
    case WM_SYSDEADCHAR:
        if (window_raise_accelerator( window, msg, wp, lp )) return 0;
        break;
    case WM_SYSCHAR:
        if (window_raise_accelerator( window, msg, wp, lp )) return 0;
        /* our choice, not measured: the window has no menu bar, so only Alt+Space (the system menu) goes on.
         * DefWindowProc would track the menu for any other character, and that makes winex11 synchronize, and release,
         * the keys in the middle of Alt+1 */
        if (wp != ' ') return 0;
        break;

    case WM_MOUSEMOVE:
        if (!window->pointer_inside)
        {
            TRACKMOUSEEVENT track = { sizeof(track), TME_LEAVE, hwnd, 0 };

            window->pointer_inside = TRUE;
            TrackMouseEvent( &track );
            window_raise_pointer( window, EVENT_POINTER_ENTERED, (short)LOWORD( lp ), (short)HIWORD( lp ), wp,
                                  PointerUpdateKind_Other, 0, FALSE );
        }
        window_raise_pointer( window, EVENT_POINTER_MOVED, (short)LOWORD( lp ), (short)HIWORD( lp ), wp,
                              PointerUpdateKind_Other, 0, FALSE );
        return 0;
    case WM_MOUSELEAVE:
        window->pointer_inside = FALSE;
        window_raise_pointer( window, EVENT_POINTER_EXITED, window->last_pointer.x, window->last_pointer.y,
                              0, PointerUpdateKind_Other, 0, FALSE );
        return 0;

#define POINTER_BUTTON( down_msg, dblclk_msg, up_msg, down_kind, up_kind )                                  \
    case down_msg:                                                                                           \
    case dblclk_msg:                                                                                         \
        window_raise_pointer( window, EVENT_POINTER_PRESSED, (short)LOWORD( lp ), (short)HIWORD( lp ), wp,   \
                              down_kind, 0, FALSE );                                                         \
        return 0;                                                                                            \
    case up_msg:                                                                                             \
        window_raise_pointer( window, EVENT_POINTER_RELEASED, (short)LOWORD( lp ), (short)HIWORD( lp ), wp,  \
                              up_kind, 0, FALSE );                                                           \
        return 0;
    POINTER_BUTTON( WM_LBUTTONDOWN, WM_LBUTTONDBLCLK, WM_LBUTTONUP, PointerUpdateKind_LeftButtonPressed,
                    PointerUpdateKind_LeftButtonReleased )
    POINTER_BUTTON( WM_RBUTTONDOWN, WM_RBUTTONDBLCLK, WM_RBUTTONUP, PointerUpdateKind_RightButtonPressed,
                    PointerUpdateKind_RightButtonReleased )
    POINTER_BUTTON( WM_MBUTTONDOWN, WM_MBUTTONDBLCLK, WM_MBUTTONUP, PointerUpdateKind_MiddleButtonPressed,
                    PointerUpdateKind_MiddleButtonReleased )
#undef POINTER_BUTTON

    case WM_MOUSEWHEEL:
    case WM_MOUSEHWHEEL:
    {
        POINT pt = { (short)LOWORD( lp ), (short)HIWORD( lp ) };   /* screen coordinates */

        ScreenToClient( hwnd, &pt );
        window_raise_pointer( window, EVENT_POINTER_WHEEL_CHANGED, pt.x, pt.y, LOWORD( wp ), PointerUpdateKind_Other,
                              GET_WHEEL_DELTA_WPARAM( wp ), msg == WM_MOUSEHWHEEL );
        return 0;
    }

    case WM_WINDOWPOSCHANGING:
    {
        const WINDOWPOS *pos = (const WINDOWPOS *)lp;

        if (!(pos->flags & SWP_NOZORDER) && pos->hwndInsertAfter == HWND_TOPMOST && !window_is_special( hwnd ))
            window_place_get( hwnd, &window->place );
        break;
    }
    case WM_STYLECHANGING:
        if (wp == GWL_STYLE && (((const STYLESTRUCT *)lp)->styleNew & WS_CAPTION) != WS_CAPTION && !window_is_special( hwnd ))
            window_place_get( hwnd, &window->place );
        break;

    case WM_CLOSE:
        /* the application may refuse (CloseRequested); a handler may also close the window itself */
        ICoreWindow_AddRef( &window->ICoreWindow_iface );
        /* the system closes the window of the view and the application ends: Closed, then the dispatcher quits */
        if (ui_close_requested( hwnd ) && !window->closed) window_close_internal( window );
        ICoreWindow_Release( &window->ICoreWindow_iface );
        return 0;
    }
    if (msg == ui_close_message())
    {
        if (!window->closed) window_close_internal( window );
        return 0;
    }
    return DefWindowProcW( hwnd, msg, wp, lp );
}

/* ---- ICoreWindowInterop --------------------------------------------------------------------------- */

static inline struct core_window *impl_from_ICoreWindowInterop( ICoreWindowInterop *iface )
{
    return CONTAINING_RECORD( iface, struct core_window, ICoreWindowInterop_iface );
}

static HRESULT WINAPI interop_QueryInterface( ICoreWindowInterop *iface, REFIID iid, void **out )
{
    return ICoreWindow_QueryInterface( &impl_from_ICoreWindowInterop( iface )->ICoreWindow_iface, iid, out );
}

static ULONG WINAPI interop_AddRef( ICoreWindowInterop *iface )
{
    return ICoreWindow_AddRef( &impl_from_ICoreWindowInterop( iface )->ICoreWindow_iface );
}

static ULONG WINAPI interop_Release( ICoreWindowInterop *iface )
{
    return ICoreWindow_Release( &impl_from_ICoreWindowInterop( iface )->ICoreWindow_iface );
}

static HRESULT WINAPI interop_get_WindowHandle( ICoreWindowInterop *iface, HWND *hwnd )
{
    struct core_window *impl = impl_from_ICoreWindowInterop( iface );

    TRACE( "iface %p, hwnd %p.\n", iface, hwnd );
    if (!hwnd) return E_POINTER;
    *hwnd = NULL;
    if (impl->closed) return E_ILLEGAL_METHOD_CALL;
    if (!window_ensure_native( impl )) return RPC_E_WRONG_THREAD;
    *hwnd = impl->hwnd;
    return S_OK;
}

static HRESULT WINAPI interop_put_MessageHandled( ICoreWindowInterop *iface, boolean value )
{
    TRACE( "iface %p, value %d.\n", iface, value );
    return S_OK;
}

static const ICoreWindowInteropVtbl interop_vtbl =
{
    interop_QueryInterface,
    interop_AddRef,
    interop_Release,
    interop_get_WindowHandle,
    interop_put_MessageHandled,
};

/* ---- ICoreWindow --------------------------------------------------------------------------------- */

static HRESULT WINAPI window_QueryInterface( ICoreWindow *iface, REFIID iid, void **out )
{
    struct core_window *impl = impl_from_ICoreWindow( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_ICoreWindowInterop ))
    {
        *out = &impl->ICoreWindowInterop_iface;
        ICoreWindow_AddRef( iface );
        return S_OK;
    }
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_ICoreWindow ))
    {
        *out = iface;
        ICoreWindow_AddRef( iface );
        return S_OK;
    }
    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI window_AddRef( ICoreWindow *iface )
{
    return InterlockedIncrement( &impl_from_ICoreWindow( iface )->ref );
}

static ULONG WINAPI window_Release( ICoreWindow *iface )
{
    struct core_window *impl = impl_from_ICoreWindow( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        unsigned int i;

        EnterCriticalSection( &windows_cs );
        if (impl->entry.next) list_remove( &impl->entry );
        LeaveCriticalSection( &windows_cs );
        if (impl->hwnd)
        {
            /* released without being closed: the native window must not reach the freed object (B197) */
            SetWindowLongPtrW( impl->hwnd, GWLP_USERDATA, 0 );
            if (GetWindowThreadProcessId( impl->hwnd, NULL ) == GetCurrentThreadId()) DestroyWindow( impl->hwnd );
            else PostMessageW( impl->hwnd, WM_CLOSE, 0, 0 );
        }
        for (i = 0; i < EVENT_COUNT; i++) ui_handler_clear( &impl->handlers[i] );
        if (impl->cursor) ICoreCursor_Release( impl->cursor );
        if (impl->queue_controller) IUnknown_Release( impl->queue_controller );
        ICoreDispatcher_Release( impl->dispatcher );
        DeleteCriticalSection( &impl->cs );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI window_GetIids( ICoreWindow *iface, ULONG *count, IID **iids )
{
    FIXME( "iface %p, count %p, iids %p stub!\n", iface, count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI window_GetRuntimeClassName( ICoreWindow *iface, HSTRING *name )
{
    return WindowsCreateString( L"Windows.UI.Core.CoreWindow", 26, name );
}

static HRESULT WINAPI window_GetTrustLevel( ICoreWindow *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI window_get_AutomationHostProvider( ICoreWindow *iface, IInspectable **value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    *value = NULL;
    return S_OK;
}

static HRESULT WINAPI window_get_Bounds( ICoreWindow *iface, Rect *value )
{
    RECT rect;

    TRACE( "iface %p, value %p.\n", iface, value );
    /* Observed on Windows 11: the client area of the window, 1200x900 for a window of the default size (before
     * the native window exists, the size it will have) */
    window_get_client_rect( impl_from_ICoreWindow( iface ), &rect );
    value->X = rect.left;
    value->Y = rect.top;
    value->Width = rect.right - rect.left;
    value->Height = rect.bottom - rect.top;
    return S_OK;
}

static HRESULT WINAPI window_get_CustomProperties( ICoreWindow *iface, IPropertySet **value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    *value = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI window_get_Dispatcher( ICoreWindow *iface, ICoreDispatcher **value )
{
    struct core_window *impl = impl_from_ICoreWindow( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    ICoreDispatcher_AddRef( *value = impl->dispatcher );
    return S_OK;
}

static HRESULT WINAPI window_get_FlowDirection( ICoreWindow *iface, CoreWindowFlowDirection *value )
{
    *value = impl_from_ICoreWindow( iface )->flow_direction;
    return S_OK;
}

static HRESULT WINAPI window_put_FlowDirection( ICoreWindow *iface, CoreWindowFlowDirection value )
{
    if (value < CoreWindowFlowDirection_LeftToRight || value > CoreWindowFlowDirection_RightToLeft) return E_INVALIDARG;
    impl_from_ICoreWindow( iface )->flow_direction = value;
    return S_OK;
}

static HRESULT WINAPI window_get_IsInputEnabled( ICoreWindow *iface, boolean *value )
{
    *value = impl_from_ICoreWindow( iface )->input_enabled;
    return S_OK;
}

static HRESULT WINAPI window_put_IsInputEnabled( ICoreWindow *iface, boolean value )
{
    impl_from_ICoreWindow( iface )->input_enabled = value;
    return S_OK;
}

/* PointerCursor: an arrow cursor until the program sets one, as on Windows (programs read it back to restore it).
 * The cursor is kept; FIXME: the pointer's shape over the window does not follow it. */
static HRESULT WINAPI window_get_PointerCursor( ICoreWindow *iface, ICoreCursor **value )
{
    struct core_window *impl = impl_from_ICoreWindow( iface );
    ICoreCursorFactory *factory;
    ICoreCursor *arrow;
    HRESULT hr = S_OK;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    EnterCriticalSection( &impl->cs );
    if (!impl->cursor && !impl->cursor_set)
    {
        LeaveCriticalSection( &impl->cs );
        if (FAILED(hr = IActivationFactory_QueryInterface( corecursor_factory, &IID_ICoreCursorFactory, (void **)&factory )))
            return hr;
        hr = ICoreCursorFactory_CreateCursor( factory, CoreCursorType_Arrow, 0, &arrow );
        ICoreCursorFactory_Release( factory );
        if (FAILED(hr)) return hr;
        EnterCriticalSection( &impl->cs );
        if (!impl->cursor && !impl->cursor_set) impl->cursor = arrow;
        else ICoreCursor_Release( arrow );
    }
    if ((*value = impl->cursor)) ICoreCursor_AddRef( *value );
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static HRESULT WINAPI window_put_PointerCursor( ICoreWindow *iface, ICoreCursor *value )
{
    struct core_window *impl = impl_from_ICoreWindow( iface );
    ICoreCursor *old;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (value) ICoreCursor_AddRef( value );
    EnterCriticalSection( &impl->cs );
    old = impl->cursor;
    impl->cursor = value;
    impl->cursor_set = TRUE;
    LeaveCriticalSection( &impl->cs );
    if (old) ICoreCursor_Release( old );
    return S_OK;
}

static HRESULT WINAPI window_get_PointerPosition( ICoreWindow *iface, Point *value )
{
    POINT pt;

    GetCursorPos( &pt );
    value->X = pt.x;
    value->Y = pt.y;
    return S_OK;
}

static HRESULT WINAPI window_get_Visible( ICoreWindow *iface, boolean *value )
{
    struct core_window *impl = impl_from_ICoreWindow( iface );

    EnterCriticalSection( &impl->cs );
    *value = impl->visible;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI window_Activate( ICoreWindow *iface )
{
    struct core_window *impl = impl_from_ICoreWindow( iface );
    BOOL first;

    TRACE( "iface %p.\n", iface );

    if (impl->thread_id != GetCurrentThreadId()) return RPC_E_WRONG_THREAD;
    if (impl->closed) return S_OK;
    /* without a display (no graphics driver) the window stays invisible, as on Windows with the desktop locked:
     * nothing is raised and the application carries on */
    if (!window_ensure_native( impl )) return S_OK;

    /* Observed on Windows 11: an islands thread's window only shows its hidden native window; Visible stays
     * FALSE */
    if (impl->island)
    {
        ShowWindow( impl->hwnd, SW_SHOWNA );
        return S_OK;
    }

    /* Observed on Windows 11 with an unlocked desktop: Activate shows the window; VisibilityChanged(true),
     * Activated (CodeActivated) and InputEnabled(true) follow, in that order, once events are processed; no
     * SizeChanged. */
    EnterCriticalSection( &impl->cs );
    first = !impl->shown;
    impl->shown = TRUE;
    LeaveCriticalSection( &impl->cs );

    window_set_visible( impl, TRUE );
    ShowWindow( impl->hwnd, IsIconic( impl->hwnd ) ? SW_RESTORE : SW_SHOW );
    SetForegroundWindow( impl->hwnd );
    window_set_active( impl, TRUE, CoreWindowActivationState_CodeActivated );
    if (first) window_post( impl, OP_INPUT_ENABLED, impl->input_enabled );
    return S_OK;
}

/* the window of the view is closed by the system when the application exits */
static HRESULT window_close_internal( struct core_window *impl )
{
    BOOL was_visible = FALSE, already = FALSE;

    if (impl->thread_id != GetCurrentThreadId()) return RPC_E_WRONG_THREAD;

    EnterCriticalSection( &impl->cs );
    if (!(already = impl->closed))
    {
        impl->closed = TRUE;
        was_visible = impl->visible;
        impl->visible = impl->active = FALSE;
    }
    LeaveCriticalSection( &impl->cs );

    if (already) return S_OK;
    if (impl->hwnd)
    {
        HWND hwnd = impl->hwnd;

        window_place_save( impl );
        impl->hwnd = NULL;
        SetWindowLongPtrW( hwnd, GWLP_USERDATA, 0 );
        DestroyWindow( hwnd );
    }
    if (was_visible) window_post( impl, OP_VISIBILITY, FALSE );
    window_post( impl, OP_CLOSED, 0 );
    return S_OK;
}

/* Observed on Windows 11: an application cannot close the window of its view; Close throws
 * E_ILLEGAL_METHOD_CALL. CoreApplication.Exit ends the application and closes the window. */
static HRESULT WINAPI window_Close( ICoreWindow *iface )
{
    TRACE( "iface %p.\n", iface );
    return E_ILLEGAL_METHOD_CALL;
}

static HRESULT WINAPI window_GetAsyncKeyState( ICoreWindow *iface, VirtualKey key, CoreVirtualKeyStates *state )
{
    SHORT s = GetAsyncKeyState( key );

    *state = (s & 0x8000) ? CoreVirtualKeyStates_Down : CoreVirtualKeyStates_None;
    return S_OK;
}

static HRESULT WINAPI window_GetKeyState( ICoreWindow *iface, VirtualKey key, CoreVirtualKeyStates *state )
{
    SHORT s = GetKeyState( key );

    *state = (s & 0x8000) ? CoreVirtualKeyStates_Down : CoreVirtualKeyStates_None;
    if (s & 1) *state |= CoreVirtualKeyStates_Locked;
    return S_OK;
}

static HRESULT WINAPI window_ReleasePointerCapture( ICoreWindow *iface )
{
    FIXME( "iface %p stub!\n", iface );
    return S_OK;
}

static HRESULT WINAPI window_SetPointerCapture( ICoreWindow *iface )
{
    FIXME( "iface %p stub!\n", iface );
    return S_OK;
}

/* Every event can be subscribed to; only Activated, Closed and VisibilityChanged are raised so far. */
#define WINDOW_EVENT( name, index, handler_type )                                                        \
    static HRESULT WINAPI window_add_##name( ICoreWindow *iface, handler_type *handler,                  \
                                             EventRegistrationToken *cookie )                            \
    {                                                                                                    \
        struct core_window *impl = impl_from_ICoreWindow( iface );                                       \
        TRACE( "iface %p, handler %p, cookie %p.\n", iface, handler, cookie );                           \
        return ui_handler_add( &impl->handlers[index], &impl->cs, (IUnknown *)handler, cookie );         \
    }                                                                                                    \
    static HRESULT WINAPI window_remove_##name( ICoreWindow *iface, EventRegistrationToken cookie )      \
    {                                                                                                    \
        struct core_window *impl = impl_from_ICoreWindow( iface );                                       \
        return ui_handler_remove( &impl->handlers[index], &impl->cs, cookie );                           \
    }

WINDOW_EVENT( Activated, EVENT_ACTIVATED, ITypedEventHandler_CoreWindow_WindowActivatedEventArgs )
WINDOW_EVENT( AutomationProviderRequested, EVENT_AUTOMATION_PROVIDER_REQUESTED,
              ITypedEventHandler_CoreWindow_AutomationProviderRequestedEventArgs )
WINDOW_EVENT( CharacterReceived, EVENT_CHARACTER_RECEIVED, ITypedEventHandler_CoreWindow_CharacterReceivedEventArgs )
WINDOW_EVENT( Closed, EVENT_CLOSED, ITypedEventHandler_CoreWindow_CoreWindowEventArgs )
WINDOW_EVENT( InputEnabled, EVENT_INPUT_ENABLED, ITypedEventHandler_CoreWindow_InputEnabledEventArgs )
WINDOW_EVENT( KeyDown, EVENT_KEY_DOWN, ITypedEventHandler_CoreWindow_KeyEventArgs )
WINDOW_EVENT( KeyUp, EVENT_KEY_UP, ITypedEventHandler_CoreWindow_KeyEventArgs )
WINDOW_EVENT( PointerCaptureLost, EVENT_POINTER_CAPTURE_LOST, ITypedEventHandler_CoreWindow_PointerEventArgs )
WINDOW_EVENT( PointerEntered, EVENT_POINTER_ENTERED, ITypedEventHandler_CoreWindow_PointerEventArgs )
WINDOW_EVENT( PointerExited, EVENT_POINTER_EXITED, ITypedEventHandler_CoreWindow_PointerEventArgs )
WINDOW_EVENT( PointerMoved, EVENT_POINTER_MOVED, ITypedEventHandler_CoreWindow_PointerEventArgs )
WINDOW_EVENT( PointerPressed, EVENT_POINTER_PRESSED, ITypedEventHandler_CoreWindow_PointerEventArgs )
WINDOW_EVENT( PointerReleased, EVENT_POINTER_RELEASED, ITypedEventHandler_CoreWindow_PointerEventArgs )
WINDOW_EVENT( TouchHitTesting, EVENT_TOUCH_HIT_TESTING, ITypedEventHandler_CoreWindow_TouchHitTestingEventArgs )
WINDOW_EVENT( PointerWheelChanged, EVENT_POINTER_WHEEL_CHANGED, ITypedEventHandler_CoreWindow_PointerEventArgs )
WINDOW_EVENT( SizeChanged, EVENT_SIZE_CHANGED, ITypedEventHandler_CoreWindow_WindowSizeChangedEventArgs )
WINDOW_EVENT( VisibilityChanged, EVENT_VISIBILITY_CHANGED, ITypedEventHandler_CoreWindow_VisibilityChangedEventArgs )

static const ICoreWindowVtbl window_vtbl =
{
    window_QueryInterface,
    window_AddRef,
    window_Release,
    window_GetIids,
    window_GetRuntimeClassName,
    window_GetTrustLevel,
    window_get_AutomationHostProvider,
    window_get_Bounds,
    window_get_CustomProperties,
    window_get_Dispatcher,
    window_get_FlowDirection,
    window_put_FlowDirection,
    window_get_IsInputEnabled,
    window_put_IsInputEnabled,
    window_get_PointerCursor,
    window_put_PointerCursor,
    window_get_PointerPosition,
    window_get_Visible,
    window_Activate,
    window_Close,
    window_GetAsyncKeyState,
    window_GetKeyState,
    window_ReleasePointerCapture,
    window_SetPointerCapture,
    window_add_Activated,
    window_remove_Activated,
    window_add_AutomationProviderRequested,
    window_remove_AutomationProviderRequested,
    window_add_CharacterReceived,
    window_remove_CharacterReceived,
    window_add_Closed,
    window_remove_Closed,
    window_add_InputEnabled,
    window_remove_InputEnabled,
    window_add_KeyDown,
    window_remove_KeyDown,
    window_add_KeyUp,
    window_remove_KeyUp,
    window_add_PointerCaptureLost,
    window_remove_PointerCaptureLost,
    window_add_PointerEntered,
    window_remove_PointerEntered,
    window_add_PointerExited,
    window_remove_PointerExited,
    window_add_PointerMoved,
    window_remove_PointerMoved,
    window_add_PointerPressed,
    window_remove_PointerPressed,
    window_add_PointerReleased,
    window_remove_PointerReleased,
    window_add_TouchHitTesting,
    window_remove_TouchHitTesting,
    window_add_PointerWheelChanged,
    window_remove_PointerWheelChanged,
    window_add_SizeChanged,
    window_remove_SizeChanged,
    window_add_VisibilityChanged,
    window_remove_VisibilityChanged,
};

/* ---- the windows of the process ------------------------------------------------------------------ */

/* The window of the calling thread, with a reference; NULL for a thread without one. */
ICoreWindow *ui_window_get_for_current_thread(void)
{
    struct core_window *window;
    ICoreWindow *ret = NULL;

    EnterCriticalSection( &windows_cs );
    LIST_FOR_EACH_ENTRY( window, &windows, struct core_window, entry )
    {
        if (!window->attached || window->thread_id != GetCurrentThreadId()) continue;
        ICoreWindow_AddRef( ret = &window->ICoreWindow_iface );
        break;
    }
    LeaveCriticalSection( &windows_cs );
    return ret;
}

/*
 * The thread of a view's window has a DispatcherQueue on Windows (DispatcherQueue.GetForCurrentThread is not null on
 * a CoreWindow thread): the Store takes the view's thread queue in OnLaunched and ends itself without one. The view's
 * window gives its thread a queue unless the thread has one already; the queue runs from the thread's messages, which
 * the window's dispatcher pumps. Returns the controller, kept with the window, or NULL.
 */
static IUnknown *create_thread_queue(void)
{
    HRESULT (WINAPI *pGetDispatcherQueueForCurrentThread)( IUnknown ** );
    HRESULT (WINAPI *pCreateDispatcherQueueController)( DispatcherQueueOptions, IUnknown ** );
    DispatcherQueueOptions options = { sizeof(options), DQTYPE_THREAD_CURRENT, DQTAT_COM_NONE };
    IUnknown *queue = NULL, *controller = NULL;
    HMODULE module;
    HRESULT hr;

    if (!(module = LoadLibraryW( L"coremessaging.dll" ))) return NULL;
    pGetDispatcherQueueForCurrentThread = (void *)GetProcAddress( module, "GetDispatcherQueueForCurrentThread" );
    pCreateDispatcherQueueController = (void *)GetProcAddress( module, "CreateDispatcherQueueController" );
    if (pGetDispatcherQueueForCurrentThread && SUCCEEDED(pGetDispatcherQueueForCurrentThread( &queue )) && queue)
    {
        IUnknown_Release( queue );
        TRACE( "thread %04lx has a queue already\n", GetCurrentThreadId() );
    }
    else if (pCreateDispatcherQueueController)
    {
        hr = pCreateDispatcherQueueController( options, &controller );
        TRACE( "thread %04lx: queue controller %p, hr %#lx\n", GetCurrentThreadId(), controller, hr );
        if (FAILED(hr)) controller = NULL;
    }
    /* coremessaging stays loaded: the queue belongs to it */
    return controller;
}

/* a new window of the calling thread, which becomes the thread of the window and of its dispatcher; a thread has
 * one window */
static HRESULT window_create( BOOL island, ICoreWindow **out )
{
    static LONG main_created;
    struct core_window *window;
    ICoreWindow *existing;
    unsigned int i;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if ((existing = ui_window_get_for_current_thread()))
    {
        ICoreWindow_Release( existing );
        return E_ILLEGAL_METHOD_CALL;
    }

    if (!(window = calloc( 1, sizeof(*window) ))) return E_OUTOFMEMORY;
    window->ICoreWindow_iface.lpVtbl = &window_vtbl;
    window->ICoreWindowInterop_iface.lpVtbl = &interop_vtbl;
    window->ref = 1;
    window->thread_id = GetCurrentThreadId();
    window->island = island;
    window->input_enabled = TRUE;
    for (i = 0; i < EVENT_COUNT; i++) list_init( &window->handlers[i] );
    InitializeCriticalSectionEx( &window->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    window->cs.DebugInfo->Spare[0] = (DWORD_PTR)(__FILE__ ": core_window.cs");
    if (FAILED(hr = ui_dispatcher_create( &window->dispatcher )))
    {
        DeleteCriticalSection( &window->cs );
        free( window );
        return hr;
    }
    if (!island) window->queue_controller = create_thread_queue();
    window->attached = TRUE;
    window->main = !island && !InterlockedExchange( &main_created, TRUE );
    EnterCriticalSection( &windows_cs );
    list_add_tail( &windows, &window->entry );
    LeaveCriticalSection( &windows_cs );
    *out = &window->ICoreWindow_iface;
    return S_OK;
}

/* Private to twinapi.appcore: CoreApplication.Run creates the window of its view on the calling thread. */
HRESULT WINAPI WineUICreateCoreWindow( ICoreWindow **out )
{
    return window_create( FALSE, out );
}

/*
 * Private to the XAML host (XamlShim): WindowsXamlManager.InitializeForCurrentThread gives the calling thread a
 * hidden window, as Windows 11 does (null from GetForCurrentThread before, a window after; Window.Current's
 * CoreWindow is that window). Its native window is a 1x1 child of the message-only window, and Activate only
 * shows that.
 */
HRESULT WINAPI WineUICreateIslandCoreWindow( ICoreWindow **out )
{
    return window_create( TRUE, out );
}

/* Private to twinapi.appcore: the system closes the window of the view of the calling thread (CoreApplication.Exit). */
HRESULT WINAPI WineUIExitCoreWindow( ICoreWindow *iface )
{
    return window_close_internal( impl_from_ICoreWindow( iface ) );
}

/* The thread no longer has this window: GetForCurrentThread does not find it any more. */
void WINAPI WineUIDetachCoreWindow( ICoreWindow *iface )
{
    struct core_window *window = impl_from_ICoreWindow( iface );

    EnterCriticalSection( &windows_cs );
    window->attached = FALSE;
    LeaveCriticalSection( &windows_cs );
}

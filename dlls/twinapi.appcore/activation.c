/*
 * Activations of a view application other than a launch: a link (WineExplorer UWP compatibility)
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
 *
 * The application gets a link from the app-service broker (wine/wex_activation.h), never from its command line:
 *  - started for it: the broker's start carries APPSERVICE_ACTIVATION_VARIABLE, which only makes the process ask; the first
 *    activation takes the place of the launch, after Load and before Run;
 *  - while it runs: Activated is raised on the view's thread, in order with what that thread has to do.
 * What a link says is never traced.
 */

#include "private.h"
#include "windows.ui.core.corewindow.interop.h"

#include "wine/appservice_broker.h"
#include "wine/wex_activation.h"

WINE_DEFAULT_DEBUG_CHANNEL(twinapi);

#define FIRST_WAIT_MS   30000

struct activation
{
    struct list entry;
    UINT32 id;
    UINT32 caller_len;
    UINT32 text_len;
    WCHAR data[1];          /* the caller's package family, then the link; neither is terminated */
};

static CRITICAL_SECTION activation_cs;
static CRITICAL_SECTION_DEBUG activation_cs_debug =
{
    0, 0, &activation_cs,
    { &activation_cs_debug.ProcessLocksList, &activation_cs_debug.ProcessLocksList },
      0, 0, { (DWORD_PTR)(__FILE__ ": activation_cs") }
};
static CRITICAL_SECTION activation_cs = { &activation_cs_debug, -1, 0, 0, 0, 0 };

static BOOL marker;                                         /* the start carried APPSERVICE_ACTIVATION_VARIABLE */
static HANDLE first_event;                                  /* with the marker: an activation has come */
static struct list activations = LIST_INIT( activations );  /* activation_cs */
static ICoreApplicationView *activation_view;               /* activation_cs: set once the view takes activations */
static ICoreDispatcher *activation_dispatcher;
static IActivatedEventArgs *start_args;                     /* activation_cs: what the process was started with, a launch when NULL */

static void *get_model_proc( const char *name )
{
    HMODULE module = LoadLibraryW( L"windows.applicationmodel.dll" );
    return module ? GetProcAddress( module, name ) : NULL;
}

static void done( UINT32 id, HRESULT hr )
{
    PFN_WexActivationDone func = get_model_proc( "WexActivationDone" );
    if (func) func( id, hr );
}

/* when this module is loaded: read and removed, so that no child of the process inherits it */
void activation_read_marker(void)
{
    WCHAR value[8];

    if (!GetEnvironmentVariableW( APPSERVICE_ACTIVATION_VARIABLE, value, ARRAY_SIZE(value) ) &&
        GetLastError() == ERROR_ENVVAR_NOT_FOUND)
        return;
    SetEnvironmentVariableW( APPSERVICE_ACTIVATION_VARIABLE, NULL );
    marker = (first_event = CreateEventW( NULL, TRUE, FALSE, NULL )) != NULL;
}

static struct activation *next_activation(void)
{
    struct activation *activation = NULL;
    struct list *head;

    EnterCriticalSection( &activation_cs );
    if ((head = list_head( &activations )))
    {
        list_remove( head );
        activation = LIST_ENTRY( head, struct activation, entry );
    }
    LeaveCriticalSection( &activation_cs );
    return activation;
}

static HRESULT create_args( const struct activation *activation, ApplicationExecutionState previous, IActivatedEventArgs **args )
{
    return protocol_args_create( activation->data + activation->caller_len, activation->text_len, activation->data,
                                 activation->caller_len, previous, args );
}

/* a window that was shown before comes back to the front, as on Windows; the application shows its first one itself */
static void show_window( ICoreApplicationView *view )
{
    ICoreWindowInterop *interop;
    ICoreWindow *window;
    HWND hwnd = NULL;

    if (FAILED(ICoreApplicationView_get_CoreWindow( view, &window ))) return;
    if (SUCCEEDED(ICoreWindow_QueryInterface( window, &IID_ICoreWindowInterop, (void **)&interop )))
    {
        ICoreWindowInterop_get_WindowHandle( interop, &hwnd );
        ICoreWindowInterop_Release( interop );
    }
    ICoreWindow_Release( window );
    if (!hwnd || !IsWindowVisible( hwnd )) return;
    if (IsIconic( hwnd )) ShowWindow( hwnd, SW_RESTORE );
    SetForegroundWindow( hwnd );
}

/* the view's thread: the activations that came while the application runs */
static void raise_callback( void *context )
{
    struct activation *activation;
    IActivatedEventArgs *args;
    HRESULT hr;

    while ((activation = next_activation()))
    {
        /* first: a suspended application is resumed before it is activated */
        show_window( activation_view );
        if (SUCCEEDED(hr = create_args( activation, ApplicationExecutionState_Running, &args )))
        {
            TRACE( "activation %u\n", activation->id );
            done( activation->id, S_OK );   /* as Windows: the caller does not wait for the handlers */
            core_view_raise_activated( activation_view, args );
            IActivatedEventArgs_Release( args );
        }
        else done( activation->id, hr );
        free( activation );
    }
}

/* the thread that reads from the broker: it must not wait */
static void CALLBACK activation_callback( UINT32 id, UINT32 kind, const WCHAR *caller, UINT32 caller_len, const WCHAR *text,
                                          UINT32 text_len )
{
    ICoreDispatcher *dispatcher;
    struct activation *activation;

    if (kind != APPSERVICE_ACTIVATION_PROTOCOL)
    {
        done( id, E_NOTIMPL );
        return;
    }
    if (!(activation = malloc( offsetof( struct activation, data[caller_len + text_len] ) )))
    {
        done( id, E_OUTOFMEMORY );
        return;
    }
    activation->id = id;
    activation->caller_len = caller_len;
    activation->text_len = text_len;
    memcpy( activation->data, caller, caller_len * sizeof(WCHAR) );
    memcpy( activation->data + caller_len, text, text_len * sizeof(WCHAR) );
    EnterCriticalSection( &activation_cs );
    list_add_tail( &activations, &activation->entry );
    dispatcher = activation_dispatcher;     /* it stays: the view's process ends with its view */
    LeaveCriticalSection( &activation_cs );
    if (!dispatcher)
    {
        if (first_event) SetEvent( first_event );
        return;
    }
    if (FAILED(dispatch_callback( dispatcher, raise_callback, NULL )))
    {
        struct activation *queued, *found = NULL;

        /* the view is closing: the caller hears it now, unless the view's thread has taken this one already */
        EnterCriticalSection( &activation_cs );
        LIST_FOR_EACH_ENTRY( queued, &activations, struct activation, entry ) if (queued->id == id) found = queued;
        if (found) list_remove( &found->entry );
        LeaveCriticalSection( &activation_cs );
        if (!found) return;
        done( id, E_APPLICATION_ACTIVATION_EXEC_FAILURE );
        free( found );
    }
}

/* On the view's thread, after Load: the arguments of the activation this process was started for, or a launch. */
HRESULT activation_get_first( const WCHAR *arguments, const WCHAR *id, IActivatedEventArgs **args )
{
    PFN_WexActivationListen listen;
    struct activation *activation;
    BOOL started = FALSE;
    HRESULT hr;

    if (!marker) return launch_args_create( arguments, id, args );
    if (!(listen = get_model_proc( "WexActivationListen" ))) hr = E_NOTIMPL;
    else hr = listen( activation_callback, 0, &started );
    if (started && WaitForSingleObject( first_event, FIRST_WAIT_MS ) == WAIT_OBJECT_0 && (activation = next_activation()))
    {
        hr = create_args( activation, ApplicationExecutionState_NotRunning, args );
        done( activation->id, hr );
        free( activation );
        if (SUCCEEDED(hr))
        {
            EnterCriticalSection( &activation_cs );
            IActivatedEventArgs_AddRef( start_args = *args );
            LeaveCriticalSection( &activation_cs );
            return hr;
        }
    }
    WARN( "started for an activation, but there is none (%#lx): a launch\n", hr );
    return launch_args_create( arguments, id, args );
}

/* On the view's thread, after the first activation: those that come from now on. */
void activation_begin( ICoreApplicationView *view, ICoreDispatcher *dispatcher )
{
    PFN_WexActivationListen listen;

    EnterCriticalSection( &activation_cs );
    ICoreApplicationView_AddRef( activation_view = view );
    ICoreDispatcher_AddRef( activation_dispatcher = dispatcher );
    LeaveCriticalSection( &activation_cs );
    /* one that has come between the first and here */
    dispatch_callback( dispatcher, raise_callback, NULL );
    if (!marker && (listen = get_model_proc( "WexActivationListen" ))) listen( activation_callback, WEX_ACTIVATION_IF_DECLARED, NULL );
}

/* AppInstance.GetActivatedEventArgs: what the process was started with; FALSE for a launch */
BOOL activation_get_start( IActivatedEventArgs **args )
{
    EnterCriticalSection( &activation_cs );
    if ((*args = start_args)) IActivatedEventArgs_AddRef( start_args );
    LeaveCriticalSection( &activation_cs );
    return *args != NULL;
}

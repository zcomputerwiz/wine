/* Windows.ApplicationModel.DataTransfer.Clipboard, on the OLE clipboard (clipboard_render.c), or on the Win32 clipboard
 * (text and HTML) on threads without OLE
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
#include "winuser.h"
#include "ole2.h"

WINE_DEFAULT_DEBUG_CHANNEL(twinapi);

enum clipboard_event { EVENT_CONTENT_CHANGED, EVENT_HISTORY_CHANGED, EVENT_ROAMING_CHANGED, EVENT_HISTORY_ENABLED_CHANGED,
                       EVENT_COUNT };

static CRITICAL_SECTION clipboard_cs;
static CRITICAL_SECTION_DEBUG clipboard_cs_debug =
{
    0, 0, &clipboard_cs,
    { &clipboard_cs_debug.ProcessLocksList, &clipboard_cs_debug.ProcessLocksList },
      0, 0, { (DWORD_PTR)(__FILE__ ": clipboard_cs") }
};
static CRITICAL_SECTION clipboard_cs = { &clipboard_cs_debug, -1, 0, 0, 0, 0 };

/* the handlers are kept; the clipboard is not watched, so they are never called */
static struct list event_lists[EVENT_COUNT] =
{
    LIST_INIT( event_lists[0] ), LIST_INIT( event_lists[1] ), LIST_INIT( event_lists[2] ), LIST_INIT( event_lists[3] ),
};

/* The clipboard may be held by another program or thread for a moment; opening it is what lets one thread at a time in.
 * No lock of ours is held while it is open: GetClipboardData and EmptyClipboard send messages to the clipboard owner,
 * which may be a window of a thread here waiting for such a lock (B196). */
static BOOL open_clipboard(void)
{
    int i;

    for (i = 0; i < 50; i++)
    {
        if (OpenClipboard( NULL )) return TRUE;
        Sleep( 10 );
    }
    return FALSE;
}

static UINT html_format(void)
{
    static UINT format;

    if (!format) format = RegisterClipboardFormatW( DATA_FORMAT_HTML );
    return format;
}

static HRESULT view_get_string( IDataPackageView *view, const WCHAR *format, HSTRING *value )
{
    IAsyncOperation_HSTRING *operation;
    HSTRING id;
    boolean found;
    HRESULT hr;

    *value = NULL;
    if (FAILED( hr = WindowsCreateString( format, wcslen( format ), &id ) )) return hr;
    if (SUCCEEDED( hr = IDataPackageView_Contains( view, id, &found ) ) && !found) hr = S_FALSE;
    if (hr == S_OK && SUCCEEDED( hr = IDataPackageView_GetCustomTextAsync( view, id, &operation ) ))
    {
        hr = IAsyncOperation_HSTRING_GetResults( operation, value );
        IAsyncOperation_HSTRING_Release( operation );
    }
    WindowsDeleteString( id );
    return hr;
}

static DWORD ole_tls = TLS_OUT_OF_INDEXES;

static BOOL WINAPI init_ole_tls( INIT_ONCE *once, void *param, void **context )
{
    ole_tls = TlsAlloc();
    return TRUE;
}

/* OLE on this thread, for the clipboard's data object. Only a single-threaded apartment can own an OLE clipboard;
 * Windows refuses the Clipboard elsewhere, and other threads keep the immediate text and HTML below. */
static BOOL thread_has_ole(void)
{
    static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
    APTTYPEQUALIFIER qualifier;
    APTTYPE type;

    if (FAILED( CoGetApartmentType( &type, &qualifier ) ) || (type != APTTYPE_STA && type != APTTYPE_MAINSTA))
        return FALSE;
    InitOnceExecuteOnce( &once, init_ole_tls, NULL, NULL );
    if (ole_tls == TLS_OUT_OF_INDEXES) return FALSE;
    if (TlsGetValue( ole_tls )) return TRUE;
    if (FAILED( OleInitialize( NULL ) )) return FALSE;
    TlsSetValue( ole_tls, (void *)1 );   /* kept for the life of the thread */
    return TRUE;
}

/* the clipboard becomes the package, rendered when a program asks for a format */
static HRESULT clipboard_set_ole( struct data_store *store )
{
    IDataObject *object;
    HRESULT hr;
    int i;

    if (FAILED( hr = clipboard_data_object_create( store, &object ) )) return hr;
    for (i = 0; i < 50; i++)
    {
        if ((hr = OleSetClipboard( object )) != CLIPBRD_E_CANT_OPEN) break;
        Sleep( 10 );
    }
    IDataObject_Release( object );
    return hr;
}

/* the clipboard becomes the package; on a thread without OLE, its text and its HTML */
static HRESULT clipboard_set( IDataPackageView *view )
{
    HSTRING text = NULL, html = NULL;
    HGLOBAL text_mem = NULL, html_mem = NULL;
    struct data_store *store;
    HRESULT hr = S_OK;

    if ((store = data_package_view_store( view )))
    {
        if (thread_has_ole()) hr = clipboard_set_ole( store );
        else hr = S_FALSE;
        data_store_release( store );
        if (hr != S_FALSE) return hr;
        hr = S_OK;
    }

    if (view)
    {
        if (FAILED( hr = view_get_string( view, DATA_FORMAT_TEXT, &text ) )) goto done;
        if (FAILED( hr = view_get_string( view, DATA_FORMAT_HTML, &html ) )) goto done;
        hr = S_OK;
    }

    if (text)
    {
        UINT32 len;
        const WCHAR *str = WindowsGetStringRawBuffer( text, &len );
        WCHAR *ptr;

        if (!(text_mem = GlobalAlloc( GMEM_MOVEABLE, (len + 1) * sizeof(WCHAR) )) || !(ptr = GlobalLock( text_mem )))
        {
            hr = E_OUTOFMEMORY;
            goto done;
        }
        memcpy( ptr, str, len * sizeof(WCHAR) );
        ptr[len] = 0;
        GlobalUnlock( text_mem );
    }
    if (html)
    {
        UINT32 len;
        const WCHAR *str = WindowsGetStringRawBuffer( html, &len );
        int size = WideCharToMultiByte( CP_UTF8, 0, str, len, NULL, 0, NULL, NULL );
        char *ptr;

        if (!(html_mem = GlobalAlloc( GMEM_MOVEABLE, size + 1 )) || !(ptr = GlobalLock( html_mem )))
        {
            hr = E_OUTOFMEMORY;
            goto done;
        }
        WideCharToMultiByte( CP_UTF8, 0, str, len, ptr, size, NULL, NULL );
        ptr[size] = 0;
        GlobalUnlock( html_mem );
    }

    if (!open_clipboard()) hr = HRESULT_FROM_WIN32( GetLastError() );
    else
    {
        EmptyClipboard();
        if (text_mem && SetClipboardData( CF_UNICODETEXT, text_mem )) text_mem = NULL;
        if (html_mem && SetClipboardData( html_format(), html_mem )) html_mem = NULL;
        CloseClipboard();
    }

done:
    if (text_mem) GlobalFree( text_mem );
    if (html_mem) GlobalFree( html_mem );
    WindowsDeleteString( text );
    WindowsDeleteString( html );
    return hr;
}

/* a snapshot of the clipboard, as a view */
static HRESULT clipboard_get( IDataPackageView **view )
{
    struct data_store *store;
    HRESULT hr;
    HANDLE data;

    if (FAILED( hr = data_store_create( &store ) )) return hr;

    if (open_clipboard())
    {
        if ((data = GetClipboardData( CF_UNICODETEXT )))
        {
            const WCHAR *ptr = GlobalLock( data );
            SIZE_T max_len = GlobalSize( data ) / sizeof(WCHAR), len = 0;

            if (ptr)
            {
                while (len < max_len && ptr[len]) len++;
                if (len == max_len) FIXME( "unterminated clipboard text.\n" );
                else data_store_set_string( store, DATA_FORMAT_TEXT, ptr );
                GlobalUnlock( data );
            }
        }
        if ((data = GetClipboardData( html_format() )))
        {
            const char *ptr = GlobalLock( data );
            SIZE_T size = GlobalSize( data ), len = 0;

            if (ptr)
            {
                WCHAR *wide;
                int wlen;

                while (len < size && ptr[len]) len++;
                wlen = MultiByteToWideChar( CP_UTF8, 0, ptr, len, NULL, 0 );
                if ((wide = malloc( (wlen + 1) * sizeof(WCHAR) )))
                {
                    MultiByteToWideChar( CP_UTF8, 0, ptr, len, wide, wlen );
                    wide[wlen] = 0;
                    data_store_set_string( store, DATA_FORMAT_HTML, wide );
                    free( wide );
                }
                GlobalUnlock( data );
            }
        }
        CloseClipboard();
    }
    else WARN( "the clipboard is not available, error %lu.\n", GetLastError() );

    hr = data_package_view_create( store, view );
    data_store_release( store );
    return hr;
}

static HRESULT clipboard_clear(void)
{
    HRESULT hr = S_OK;

    if (!open_clipboard()) hr = HRESULT_FROM_WIN32( GetLastError() );
    else
    {
        EmptyClipboard();
        CloseClipboard();
    }
    return hr;
}

struct clipboard_statics
{
    IActivationFactory IActivationFactory_iface;
    IClipboardStatics IClipboardStatics_iface;
    IClipboardStatics2 IClipboardStatics2_iface;
    LONG ref;
};

static inline struct clipboard_statics *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct clipboard_statics, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct clipboard_statics *impl = impl_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IActivationFactory ))
        *out = &impl->IActivationFactory_iface;
    else if (IsEqualGUID( iid, &IID_IClipboardStatics ))
        *out = &impl->IClipboardStatics_iface;
    else if (IsEqualGUID( iid, &IID_IClipboardStatics2 ))
        *out = &impl->IClipboardStatics2_iface;
    else
    {
        *out = NULL;
        return E_NOINTERFACE;
    }
    IUnknown_AddRef( (IUnknown *)*out );
    return S_OK;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    return InterlockedIncrement( &impl_from_IActivationFactory( iface )->ref );
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    return InterlockedDecrement( &impl_from_IActivationFactory( iface )->ref );
}

static HRESULT WINAPI factory_GetIids( IActivationFactory *iface, ULONG *count, IID **iids )
{
    IID *list;

    if (!(list = CoTaskMemAlloc( 2 * sizeof(*list) ))) return E_OUTOFMEMORY;
    list[0] = IID_IClipboardStatics;
    list[1] = IID_IClipboardStatics2;
    *count = 2;
    *iids = list;
    return S_OK;
}

static HRESULT WINAPI factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *name )
{
    return create_name( L"Windows.ApplicationModel.DataTransfer.Clipboard", name );
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    return E_NOTIMPL;
}

static const IActivationFactoryVtbl factory_vtbl =
{
    factory_QueryInterface,
    factory_AddRef,
    factory_Release,
    /* IInspectable methods */
    factory_GetIids,
    factory_GetRuntimeClassName,
    factory_GetTrustLevel,
    /* IActivationFactory methods */
    factory_ActivateInstance,
};

DEFINE_IINSPECTABLE( statics, IClipboardStatics, struct clipboard_statics, IActivationFactory_iface )

static HRESULT WINAPI statics_GetContent( IClipboardStatics *iface, IDataPackageView **result )
{
    TRACE( "iface %p, result %p.\n", iface, result );
    return clipboard_get( result );
}

static HRESULT WINAPI statics_SetContent( IClipboardStatics *iface, IDataPackage *content )
{
    IDataPackageView *view = NULL;
    HRESULT hr;

    TRACE( "iface %p, content %p.\n", iface, content );

    if (content && FAILED( hr = IDataPackage_GetView( content, &view ) )) return hr;
    hr = clipboard_set( view );
    if (view) IDataPackageView_Release( view );
    return hr;
}

/* the formats not rendered yet are rendered now, providers included, so they stay when the program exits */
static HRESULT WINAPI statics_Flush( IClipboardStatics *iface )
{
    HRESULT hr;

    TRACE( "iface %p.\n", iface );

    if (!thread_has_ole()) return S_OK;
    clipboard_render_flush( TRUE );
    hr = OleFlushClipboard();
    clipboard_render_flush( FALSE );
    return hr;
}

static HRESULT WINAPI statics_Clear( IClipboardStatics *iface )
{
    TRACE( "iface %p.\n", iface );
    return clipboard_clear();
}

static HRESULT WINAPI statics_add_ContentChanged( IClipboardStatics *iface, IEventHandler_IInspectable *handler,
                                                  EventRegistrationToken *token )
{
    return handler_list_add( &event_lists[EVENT_CONTENT_CHANGED], &clipboard_cs, (IUnknown *)handler, token );
}

static HRESULT WINAPI statics_remove_ContentChanged( IClipboardStatics *iface, EventRegistrationToken token )
{
    return handler_list_remove( &event_lists[EVENT_CONTENT_CHANGED], &clipboard_cs, token );
}

static const IClipboardStaticsVtbl statics_vtbl =
{
    statics_QueryInterface,
    statics_AddRef,
    statics_Release,
    /* IInspectable methods */
    statics_GetIids,
    statics_GetRuntimeClassName,
    statics_GetTrustLevel,
    /* IClipboardStatics methods */
    statics_GetContent,
    statics_SetContent,
    statics_Flush,
    statics_Clear,
    statics_add_ContentChanged,
    statics_remove_ContentChanged,
};

DEFINE_IINSPECTABLE( statics2, IClipboardStatics2, struct clipboard_statics, IActivationFactory_iface )

static HRESULT WINAPI statics2_GetHistoryItemsAsync( IClipboardStatics2 *iface,
                                                     IAsyncOperation_ClipboardHistoryItemsResult **operation )
{
    FIXME( "iface %p, operation %p: the history is not available.\n", iface, operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI statics2_ClearHistory( IClipboardStatics2 *iface, boolean *result )
{
    TRACE( "iface %p, result %p.\n", iface, result );
    *result = FALSE;
    return S_OK;
}

static HRESULT WINAPI statics2_DeleteItemFromHistory( IClipboardStatics2 *iface, IClipboardHistoryItem *item,
                                                      boolean *result )
{
    TRACE( "iface %p, item %p, result %p.\n", iface, item, result );
    *result = FALSE;
    return S_OK;
}

static HRESULT WINAPI statics2_SetHistoryItemAsContent( IClipboardStatics2 *iface, IClipboardHistoryItem *item,
                                                        SetHistoryItemAsContentStatus *result )
{
    TRACE( "iface %p, item %p, result %p.\n", iface, item, result );
    *result = SetHistoryItemAsContentStatus_AccessDenied;
    return S_OK;
}

static HRESULT WINAPI statics2_IsHistoryEnabled( IClipboardStatics2 *iface, boolean *result )
{
    *result = FALSE;
    return S_OK;
}

static HRESULT WINAPI statics2_IsRoamingEnabled( IClipboardStatics2 *iface, boolean *result )
{
    *result = FALSE;
    return S_OK;
}

static HRESULT WINAPI statics2_SetContentWithOptions( IClipboardStatics2 *iface, IDataPackage *content,
                                                      IClipboardContentOptions *options, boolean *result )
{
    HRESULT hr;

    TRACE( "iface %p, content %p, options %p, result %p.\n", iface, content, options, result );
    hr = IClipboardStatics_SetContent( &impl_from_IClipboardStatics2( iface )->IClipboardStatics_iface, content );
    *result = SUCCEEDED( hr );
    return hr;
}

static HRESULT WINAPI statics2_add_HistoryChanged( IClipboardStatics2 *iface,
                                                   IEventHandler_ClipboardHistoryChangedEventArgs *handler,
                                                   EventRegistrationToken *token )
{
    return handler_list_add( &event_lists[EVENT_HISTORY_CHANGED], &clipboard_cs, (IUnknown *)handler, token );
}

static HRESULT WINAPI statics2_remove_HistoryChanged( IClipboardStatics2 *iface, EventRegistrationToken token )
{
    return handler_list_remove( &event_lists[EVENT_HISTORY_CHANGED], &clipboard_cs, token );
}

static HRESULT WINAPI statics2_add_RoamingEnabledChanged( IClipboardStatics2 *iface, IEventHandler_IInspectable *handler,
                                                          EventRegistrationToken *token )
{
    return handler_list_add( &event_lists[EVENT_ROAMING_CHANGED], &clipboard_cs, (IUnknown *)handler, token );
}

static HRESULT WINAPI statics2_remove_RoamingEnabledChanged( IClipboardStatics2 *iface, EventRegistrationToken token )
{
    return handler_list_remove( &event_lists[EVENT_ROAMING_CHANGED], &clipboard_cs, token );
}

static HRESULT WINAPI statics2_add_HistoryEnabledChanged( IClipboardStatics2 *iface, IEventHandler_IInspectable *handler,
                                                          EventRegistrationToken *token )
{
    return handler_list_add( &event_lists[EVENT_HISTORY_ENABLED_CHANGED], &clipboard_cs, (IUnknown *)handler, token );
}

static HRESULT WINAPI statics2_remove_HistoryEnabledChanged( IClipboardStatics2 *iface, EventRegistrationToken token )
{
    return handler_list_remove( &event_lists[EVENT_HISTORY_ENABLED_CHANGED], &clipboard_cs, token );
}

static const IClipboardStatics2Vtbl statics2_vtbl =
{
    statics2_QueryInterface,
    statics2_AddRef,
    statics2_Release,
    /* IInspectable methods */
    statics2_GetIids,
    statics2_GetRuntimeClassName,
    statics2_GetTrustLevel,
    /* IClipboardStatics2 methods */
    statics2_GetHistoryItemsAsync,
    statics2_ClearHistory,
    statics2_DeleteItemFromHistory,
    statics2_SetHistoryItemAsContent,
    statics2_IsHistoryEnabled,
    statics2_IsRoamingEnabled,
    statics2_SetContentWithOptions,
    statics2_add_HistoryChanged,
    statics2_remove_HistoryChanged,
    statics2_add_RoamingEnabledChanged,
    statics2_remove_RoamingEnabledChanged,
    statics2_add_HistoryEnabledChanged,
    statics2_remove_HistoryEnabledChanged,
};

static struct clipboard_statics clipboard_statics = { {&factory_vtbl}, {&statics_vtbl}, {&statics2_vtbl}, 1 };
IActivationFactory *clipboard_factory = &clipboard_statics.IActivationFactory_iface;

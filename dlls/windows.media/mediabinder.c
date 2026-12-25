/* Windows.Media.Core.MediaBinder: a source whose content the program gives when it is opened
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
#include "wine/weakref.h"

#include "mferror.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(media);

enum binding_event
{
    EVENT_BINDING,
    EVENT_CANCELED,
};

struct media_binder
{
    IMediaBinder IMediaBinder_iface;
    IAgileObject IAgileObject_iface;
    struct weak_reference_source weak_reference_source;

    struct handler_list handlers;
    CRITICAL_SECTION cs;
    HSTRING token;
    IWeakReference *source; /* the source has the binder */
};

/* One request for the content, and the arguments of its event. */
struct media_binding
{
    IMediaBindingEventArgs IMediaBindingEventArgs_iface;
    IMediaBindingEventArgs2 IMediaBindingEventArgs2_iface;
    IMediaBindingEventArgs3 IMediaBindingEventArgs3_iface;
    LONG ref;

    IMediaBinder *binder;
    struct handler_list handlers;
    CRITICAL_SECTION cs;
    CONDITION_VARIABLE changed;
    struct media_content content;
    UINT32 deferrals;       /* that are not complete */
    BOOL canceled;
};

struct binding_deferral
{
    IDeferral IDeferral_iface;
    IClosable IClosable_iface;
    LONG ref;
    LONG complete;
    struct media_binding *binding;
};

void media_content_clear( struct media_content *content )
{
    if (content->uri) IUriRuntimeClass_Release( content->uri );
    if (content->stream) IRandomAccessStream_Release( content->stream );
    if (content->reference) IRandomAccessStreamReference_Release( content->reference );
    if (content->file) IStorageItem_Release( content->file );
    WindowsDeleteString( content->type );
    memset( content, 0, sizeof(*content) );
}

void media_content_copy( struct media_content *to, const struct media_content *from )
{
    *to = *from;
    if (to->uri) IUriRuntimeClass_AddRef( to->uri );
    if (to->stream) IRandomAccessStream_AddRef( to->stream );
    if (to->reference) IRandomAccessStreamReference_AddRef( to->reference );
    if (to->file) IStorageItem_AddRef( to->file );
    if (FAILED(WindowsDuplicateString( from->type, &to->type ))) to->type = NULL;
}

/* the path of a file is enough; the reference is for one that has none */
HRESULT media_content_set_file( struct media_content *content, IStorageFile *file )
{
    if (FAILED(IStorageFile_QueryInterface( file, &IID_IRandomAccessStreamReference, (void **)&content->reference ))) content->reference = NULL;
    return IStorageFile_QueryInterface( file, &IID_IStorageItem, (void **)&content->file );
}

static inline struct media_binding *impl_from_IMediaBindingEventArgs( IMediaBindingEventArgs *iface )
{
    return CONTAINING_RECORD( iface, struct media_binding, IMediaBindingEventArgs_iface );
}

static inline struct binding_deferral *impl_from_IDeferral( IDeferral *iface )
{
    return CONTAINING_RECORD( iface, struct binding_deferral, IDeferral_iface );
}

static HRESULT WINAPI deferral_QueryInterface( IDeferral *iface, REFIID iid, void **out )
{
    struct binding_deferral *impl = impl_from_IDeferral( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IDeferral ))
        *out = &impl->IDeferral_iface;
    else if (IsEqualGUID( iid, &IID_IClosable ))
        *out = &impl->IClosable_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IDeferral_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI deferral_AddRef( IDeferral *iface )
{
    return InterlockedIncrement( &impl_from_IDeferral( iface )->ref );
}

static HRESULT WINAPI deferral_Complete( IDeferral *iface )
{
    struct binding_deferral *impl = impl_from_IDeferral( iface );

    TRACE( "iface %p.\n", iface );

    if (InterlockedExchange( &impl->complete, TRUE )) return S_OK;
    EnterCriticalSection( &impl->binding->cs );
    impl->binding->deferrals--;
    LeaveCriticalSection( &impl->binding->cs );
    WakeAllConditionVariable( &impl->binding->changed );
    return S_OK;
}

static ULONG WINAPI deferral_Release( IDeferral *iface )
{
    struct binding_deferral *impl = impl_from_IDeferral( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        deferral_Complete( iface ); /* nobody else could do it any more */
        IMediaBindingEventArgs_Release( &impl->binding->IMediaBindingEventArgs_iface );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI deferral_GetIids( IDeferral *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI deferral_GetRuntimeClassName( IDeferral *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.Foundation.Deferral";
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, class_name );
}

static HRESULT WINAPI deferral_GetTrustLevel( IDeferral *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static const struct IDeferralVtbl deferral_vtbl =
{
    deferral_QueryInterface,
    deferral_AddRef,
    deferral_Release,
    /* IInspectable methods */
    deferral_GetIids,
    deferral_GetRuntimeClassName,
    deferral_GetTrustLevel,
    /* IDeferral methods */
    deferral_Complete,
};

DEFINE_IINSPECTABLE( deferral_closable, IClosable, struct binding_deferral, IDeferral_iface )

static HRESULT WINAPI deferral_closable_Close( IClosable *iface )
{
    return deferral_Complete( &impl_from_IClosable( iface )->IDeferral_iface );
}

static const struct IClosableVtbl deferral_closable_vtbl =
{
    deferral_closable_QueryInterface,
    deferral_closable_AddRef,
    deferral_closable_Release,
    /* IInspectable methods */
    deferral_closable_GetIids,
    deferral_closable_GetRuntimeClassName,
    deferral_closable_GetTrustLevel,
    /* IClosable methods */
    deferral_closable_Close,
};

static HRESULT WINAPI args_QueryInterface( IMediaBindingEventArgs *iface, REFIID iid, void **out )
{
    struct media_binding *impl = impl_from_IMediaBindingEventArgs( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IMediaBindingEventArgs ))
        *out = &impl->IMediaBindingEventArgs_iface;
    else if (IsEqualGUID( iid, &IID_IMediaBindingEventArgs2 ))
        *out = &impl->IMediaBindingEventArgs2_iface;
    else if (IsEqualGUID( iid, &IID_IMediaBindingEventArgs3 ))
        *out = &impl->IMediaBindingEventArgs3_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IMediaBindingEventArgs_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI args_AddRef( IMediaBindingEventArgs *iface )
{
    struct media_binding *impl = impl_from_IMediaBindingEventArgs( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI args_Release( IMediaBindingEventArgs *iface )
{
    struct media_binding *impl = impl_from_IMediaBindingEventArgs( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        media_content_clear( &impl->content );
        handler_list_clear( &impl->handlers );
        IMediaBinder_Release( impl->binder );
        impl->cs.DebugInfo->Spare[0] = 0;
        DeleteCriticalSection( &impl->cs );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI args_GetIids( IMediaBindingEventArgs *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI args_GetRuntimeClassName( IMediaBindingEventArgs *iface, HSTRING *class_name )
{
    const WCHAR *name = RuntimeClass_Windows_Media_Core_MediaBindingEventArgs;
    return WindowsCreateString( name, wcslen( name ), class_name );
}

static HRESULT WINAPI args_GetTrustLevel( IMediaBindingEventArgs *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI args_add_Canceled( IMediaBindingEventArgs *iface, ITypedEventHandler_MediaBindingEventArgs_IInspectable *handler,
                                         EventRegistrationToken *token )
{
    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );
    return handler_list_add( &impl_from_IMediaBindingEventArgs( iface )->handlers, EVENT_CANCELED, handler, token );
}

static HRESULT WINAPI args_remove_Canceled( IMediaBindingEventArgs *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return handler_list_remove( &impl_from_IMediaBindingEventArgs( iface )->handlers, EVENT_CANCELED, token );
}

static HRESULT WINAPI args_get_MediaBinder( IMediaBindingEventArgs *iface, IMediaBinder **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl_from_IMediaBindingEventArgs( iface )->binder;
    IMediaBinder_AddRef( *value );
    return S_OK;
}

static HRESULT WINAPI args_GetDeferral( IMediaBindingEventArgs *iface, IDeferral **value )
{
    struct media_binding *impl = impl_from_IMediaBindingEventArgs( iface );
    struct binding_deferral *deferral;

    TRACE( "iface %p, value %p.\n", iface, value );

    *value = NULL;
    if (!(deferral = calloc( 1, sizeof(*deferral) ))) return E_OUTOFMEMORY;
    deferral->IDeferral_iface.lpVtbl = &deferral_vtbl;
    deferral->IClosable_iface.lpVtbl = &deferral_closable_vtbl;
    deferral->ref = 1;
    deferral->binding = impl;
    IMediaBindingEventArgs_AddRef( iface );
    EnterCriticalSection( &impl->cs );
    impl->deferrals++;
    LeaveCriticalSection( &impl->cs );
    *value = &deferral->IDeferral_iface;
    return S_OK;
}

/* takes what is in content; the last one counts */
static void binding_set_content( struct media_binding *impl, struct media_content *content )
{
    struct media_content old;

    EnterCriticalSection( &impl->cs );
    old = impl->content;
    impl->content = *content;
    LeaveCriticalSection( &impl->cs );
    media_content_clear( &old );
}

static HRESULT WINAPI args_SetUri( IMediaBindingEventArgs *iface, IUriRuntimeClass *uri )
{
    struct media_content content = {.uri = uri};

    TRACE( "iface %p, uri %p.\n", iface, uri );

    if (uri) IUriRuntimeClass_AddRef( uri );
    binding_set_content( impl_from_IMediaBindingEventArgs( iface ), &content );
    return S_OK;
}

static HRESULT WINAPI args_SetStream( IMediaBindingEventArgs *iface, IRandomAccessStream *stream, HSTRING content_type )
{
    struct media_content content = {.stream = stream};
    HRESULT hr;

    TRACE( "iface %p, stream %p, content_type %s.\n", iface, stream, debugstr_hstring( content_type ) );

    if (FAILED(hr = WindowsDuplicateString( content_type, &content.type ))) return hr;
    if (stream) IRandomAccessStream_AddRef( stream );
    binding_set_content( impl_from_IMediaBindingEventArgs( iface ), &content );
    return S_OK;
}

static HRESULT WINAPI args_SetStreamReference( IMediaBindingEventArgs *iface, IRandomAccessStreamReference *stream, HSTRING content_type )
{
    struct media_content content = {.reference = stream};
    HRESULT hr;

    TRACE( "iface %p, stream %p, content_type %s.\n", iface, stream, debugstr_hstring( content_type ) );

    if (FAILED(hr = WindowsDuplicateString( content_type, &content.type ))) return hr;
    if (stream) IRandomAccessStreamReference_AddRef( stream );
    binding_set_content( impl_from_IMediaBindingEventArgs( iface ), &content );
    return S_OK;
}

static const struct IMediaBindingEventArgsVtbl args_vtbl =
{
    args_QueryInterface,
    args_AddRef,
    args_Release,
    /* IInspectable methods */
    args_GetIids,
    args_GetRuntimeClassName,
    args_GetTrustLevel,
    /* IMediaBindingEventArgs methods */
    args_add_Canceled,
    args_remove_Canceled,
    args_get_MediaBinder,
    args_GetDeferral,
    args_SetUri,
    args_SetStream,
    args_SetStreamReference,
};

DEFINE_IINSPECTABLE( args2, IMediaBindingEventArgs2, struct media_binding, IMediaBindingEventArgs_iface )

static HRESULT WINAPI args2_SetAdaptiveMediaSource( IMediaBindingEventArgs2 *iface, IInspectable *source )
{
    FIXME( "iface %p, source %p stub!\n", iface, source );
    return E_NOTIMPL;
}

static HRESULT WINAPI args2_SetStorageFile( IMediaBindingEventArgs2 *iface, IStorageFile *file )
{
    struct media_content content = {0};
    HRESULT hr;

    TRACE( "iface %p, file %p.\n", iface, file );

    if (file && FAILED(hr = media_content_set_file( &content, file )))
    {
        media_content_clear( &content );
        return hr;
    }
    binding_set_content( impl_from_IMediaBindingEventArgs2( iface ), &content );
    return S_OK;
}

static const struct IMediaBindingEventArgs2Vtbl args2_vtbl =
{
    args2_QueryInterface,
    args2_AddRef,
    args2_Release,
    /* IInspectable methods */
    args2_GetIids,
    args2_GetRuntimeClassName,
    args2_GetTrustLevel,
    /* IMediaBindingEventArgs2 methods */
    args2_SetAdaptiveMediaSource,
    args2_SetStorageFile,
};

DEFINE_IINSPECTABLE( args3, IMediaBindingEventArgs3, struct media_binding, IMediaBindingEventArgs_iface )

static HRESULT WINAPI args3_SetDownloadOperation( IMediaBindingEventArgs3 *iface, IInspectable *operation )
{
    FIXME( "iface %p, operation %p stub!\n", iface, operation );
    return E_NOTIMPL;
}

static const struct IMediaBindingEventArgs3Vtbl args3_vtbl =
{
    args3_QueryInterface,
    args3_AddRef,
    args3_Release,
    /* IInspectable methods */
    args3_GetIids,
    args3_GetRuntimeClassName,
    args3_GetTrustLevel,
    /* IMediaBindingEventArgs3 methods */
    args3_SetDownloadOperation,
};

HRESULT media_binding_create( IMediaBinder *binder, struct media_binding **out )
{
    struct media_binding *impl;

    *out = NULL;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IMediaBindingEventArgs_iface.lpVtbl = &args_vtbl;
    impl->IMediaBindingEventArgs2_iface.lpVtbl = &args2_vtbl;
    impl->IMediaBindingEventArgs3_iface.lpVtbl = &args3_vtbl;
    impl->ref = 1;
    impl->binder = binder;
    IMediaBinder_AddRef( binder );
    InitializeConditionVariable( &impl->changed );
    InitializeCriticalSectionEx( &impl->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    impl->cs.DebugInfo->Spare[0] = (DWORD_PTR)( __FILE__ ": media_binding.cs" );
    *out = impl;
    return S_OK;
}

void media_binding_addref( struct media_binding *impl )
{
    IMediaBindingEventArgs_AddRef( &impl->IMediaBindingEventArgs_iface );
}

void media_binding_release( struct media_binding *impl )
{
    IMediaBindingEventArgs_Release( &impl->IMediaBindingEventArgs_iface );
}

/* does not call anybody, so it can be used in a critical section */
void media_binding_cancel( struct media_binding *impl )
{
    EnterCriticalSection( &impl->cs );
    impl->canceled = TRUE;
    LeaveCriticalSection( &impl->cs );
    WakeAllConditionVariable( &impl->changed );
}

/* Asks the program, and waits until it has answered or the opening is cancelled. */
HRESULT media_binding_run( struct media_binding *impl, struct media_content *content )
{
    struct media_binder *binder = CONTAINING_RECORD( impl->binder, struct media_binder, IMediaBinder_iface );
    BOOL canceled;

    handler_list_raise( &binder->handlers, EVENT_BINDING, impl->binder, &impl->IMediaBindingEventArgs_iface );

    memset( content, 0, sizeof(*content) );
    EnterCriticalSection( &impl->cs );
    while (impl->deferrals && !impl->canceled) SleepConditionVariableCS( &impl->changed, &impl->cs, INFINITE );
    if (!(canceled = impl->canceled)) media_content_copy( content, &impl->content );
    LeaveCriticalSection( &impl->cs );

    if (canceled)
    {
        handler_list_raise( &impl->handlers, EVENT_CANCELED, &impl->IMediaBindingEventArgs_iface, NULL );
        return E_ABORT;
    }
    if (content->uri || content->stream || content->reference || content->file) return S_OK;
    media_content_clear( content ); /* perhaps a type of nothing */
    return MF_E_UNSUPPORTED_SCHEME;
}

static inline struct media_binder *impl_from_IMediaBinder( IMediaBinder *iface )
{
    return CONTAINING_RECORD( iface, struct media_binder, IMediaBinder_iface );
}

static HRESULT WINAPI binder_QueryInterface( IMediaBinder *iface, REFIID iid, void **out )
{
    struct media_binder *impl = impl_from_IMediaBinder( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IMediaBinder ))
        *out = &impl->IMediaBinder_iface;
    else if (IsEqualGUID( iid, &IID_IAgileObject ))
        *out = &impl->IAgileObject_iface;
    else if (IsEqualGUID( iid, &IID_IWeakReferenceSource ))
        *out = &impl->weak_reference_source.IWeakReferenceSource_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IMediaBinder_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI binder_AddRef( IMediaBinder *iface )
{
    struct media_binder *impl = impl_from_IMediaBinder( iface );
    ULONG ref = weak_reference_strong_add_ref( &impl->weak_reference_source );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI binder_Release( IMediaBinder *iface )
{
    struct media_binder *impl = impl_from_IMediaBinder( iface );
    ULONG ref = weak_reference_strong_release( &impl->weak_reference_source );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        if (impl->source) IWeakReference_Release( impl->source );
        WindowsDeleteString( impl->token );
        handler_list_clear( &impl->handlers );
        impl->cs.DebugInfo->Spare[0] = 0;
        DeleteCriticalSection( &impl->cs );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI binder_GetIids( IMediaBinder *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI binder_GetRuntimeClassName( IMediaBinder *iface, HSTRING *class_name )
{
    const WCHAR *name = RuntimeClass_Windows_Media_Core_MediaBinder;
    return WindowsCreateString( name, wcslen( name ), class_name );
}

static HRESULT WINAPI binder_GetTrustLevel( IMediaBinder *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI binder_add_Binding( IMediaBinder *iface, ITypedEventHandler_MediaBinder_MediaBindingEventArgs *handler,
                                          EventRegistrationToken *token )
{
    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );
    return handler_list_add( &impl_from_IMediaBinder( iface )->handlers, EVENT_BINDING, handler, token );
}

static HRESULT WINAPI binder_remove_Binding( IMediaBinder *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return handler_list_remove( &impl_from_IMediaBinder( iface )->handlers, EVENT_BINDING, token );
}

static HRESULT WINAPI binder_get_Token( IMediaBinder *iface, HSTRING *value )
{
    struct media_binder *impl = impl_from_IMediaBinder( iface );
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    EnterCriticalSection( &impl->cs );
    hr = WindowsDuplicateString( impl->token, value );
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static HRESULT WINAPI binder_put_Token( IMediaBinder *iface, HSTRING value )
{
    struct media_binder *impl = impl_from_IMediaBinder( iface );
    HSTRING copy, old;
    HRESULT hr;

    TRACE( "iface %p, value %s.\n", iface, debugstr_hstring( value ) );

    if (FAILED(hr = WindowsDuplicateString( value, &copy ))) return hr;
    EnterCriticalSection( &impl->cs );
    old = impl->token;
    impl->token = copy;
    LeaveCriticalSection( &impl->cs );
    WindowsDeleteString( old );
    return S_OK;
}

static HRESULT WINAPI binder_get_Source( IMediaBinder *iface, IMediaSource2 **value )
{
    struct media_binder *impl = impl_from_IMediaBinder( iface );
    IWeakReference *reference;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    *value = NULL;
    EnterCriticalSection( &impl->cs );
    if ((reference = impl->source)) IWeakReference_AddRef( reference );
    LeaveCriticalSection( &impl->cs );
    if (!reference) return S_OK;
    hr = IWeakReference_Resolve( reference, &IID_IMediaSource2, (IInspectable **)value );
    IWeakReference_Release( reference );
    return hr;
}

static const struct IMediaBinderVtbl binder_vtbl =
{
    binder_QueryInterface,
    binder_AddRef,
    binder_Release,
    /* IInspectable methods */
    binder_GetIids,
    binder_GetRuntimeClassName,
    binder_GetTrustLevel,
    /* IMediaBinder methods */
    binder_add_Binding,
    binder_remove_Binding,
    binder_get_Token,
    binder_put_Token,
    binder_get_Source,
};

static inline struct media_binder *impl_from_IAgileObject( IAgileObject *iface )
{
    return CONTAINING_RECORD( iface, struct media_binder, IAgileObject_iface );
}

static HRESULT WINAPI agile_QueryInterface( IAgileObject *iface, REFIID iid, void **out )
{
    return IMediaBinder_QueryInterface( &impl_from_IAgileObject( iface )->IMediaBinder_iface, iid, out );
}

static ULONG WINAPI agile_AddRef( IAgileObject *iface )
{
    return IMediaBinder_AddRef( &impl_from_IAgileObject( iface )->IMediaBinder_iface );
}

static ULONG WINAPI agile_Release( IAgileObject *iface )
{
    return IMediaBinder_Release( &impl_from_IAgileObject( iface )->IMediaBinder_iface );
}

static const struct IAgileObjectVtbl agile_vtbl =
{
    agile_QueryInterface,
    agile_AddRef,
    agile_Release,
};

HRESULT media_binder_set_source( IMediaBinder *iface, IWeakReference *source )
{
    struct media_binder *impl = impl_from_IMediaBinder( iface );
    IInspectable *object = NULL;
    IWeakReference *old = NULL;
    HRESULT hr = S_OK;

    if (iface->lpVtbl != &binder_vtbl) return E_INVALIDARG;

    EnterCriticalSection( &impl->cs );
    if (impl->source && SUCCEEDED(IWeakReference_Resolve( impl->source, &IID_IInspectable, &object )) && object) hr = MF_E_INVALIDREQUEST;
    else
    {
        old = impl->source;
        impl->source = source;
        IWeakReference_AddRef( source );
    }
    LeaveCriticalSection( &impl->cs );
    if (object) IInspectable_Release( object );
    if (old) IWeakReference_Release( old );
    return hr;
}

struct binder_statics
{
    IActivationFactory IActivationFactory_iface;
    LONG ref;
};

static inline struct binder_statics *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct binder_statics, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IActivationFactory ))
    {
        *out = iface;
        IActivationFactory_AddRef( iface );
        return S_OK;
    }
    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    return InterlockedIncrement( &impl_from_IActivationFactory( iface )->ref );
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    return InterlockedDecrement( &impl_from_IActivationFactory( iface )->ref );
}

static HRESULT WINAPI factory_GetIids( IActivationFactory *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    struct media_binder *impl;
    HRESULT hr;

    TRACE( "iface %p, instance %p.\n", iface, instance );

    *instance = NULL;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    if (FAILED(hr = weak_reference_source_init( &impl->weak_reference_source, (IUnknown *)&impl->IMediaBinder_iface )))
    {
        free( impl );
        return hr;
    }
    impl->IMediaBinder_iface.lpVtbl = &binder_vtbl;
    impl->IAgileObject_iface.lpVtbl = &agile_vtbl;
    InitializeCriticalSectionEx( &impl->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    impl->cs.DebugInfo->Spare[0] = (DWORD_PTR)( __FILE__ ": media_binder.cs" );
    *instance = (IInspectable *)&impl->IMediaBinder_iface;
    return S_OK;
}

static const struct IActivationFactoryVtbl factory_vtbl =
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

static struct binder_statics binder_statics = {{&factory_vtbl}, 1};
IActivationFactory *media_binder_factory = &binder_statics.IActivationFactory_iface;

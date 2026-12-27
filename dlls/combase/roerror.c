/*
 * Error information of Windows Runtime calls
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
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

#define COBJMACROS
#define _OLEAUT32_  /* GetErrorInfo() and SetErrorInfo() are in this module */
#include "windef.h"
#include "winbase.h"
#include "ole2.h"
#include "oleauto.h"
#include "roapi.h"
#include "roerrorapi.h"
#include "restrictederrorinfo.h"
#include "winstring.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(combase);

/* The texts are at most this long, without the terminator, as on Windows. */
#define MAX_TEXT 512

static LONG reporting_flags = RO_ERROR_REPORTING_USESETERRORINFO;

/* The error of a thread: the object that IErrorInfo has too, so that SetErrorInfo() and GetErrorInfo() keep it. */
struct restricted_error
{
    IRestrictedErrorInfo IRestrictedErrorInfo_iface;
    IErrorInfo IErrorInfo_iface;
    ILanguageExceptionErrorInfo2 ILanguageExceptionErrorInfo2_iface;
    IUnknown *marshaler;
    LONG refcount;

    HRESULT error;
    BSTR description;            /* the system's text for the error */
    BSTR restricted_description; /* the text of the one who raised it */
    IUnknown *language_exception;

    /* where the exception was caught and passed on, the last place first */
    CRITICAL_SECTION cs;
    struct restricted_error *head;
    struct restricted_error *previous;
};

static HRESULT restricted_error_create( HRESULT error, UINT len, const WCHAR *message, IUnknown *exception,
                                        struct restricted_error **out );

static struct restricted_error *impl_from_IRestrictedErrorInfo( IRestrictedErrorInfo *iface )
{
    return CONTAINING_RECORD( iface, struct restricted_error, IRestrictedErrorInfo_iface );
}

static HRESULT WINAPI restricted_error_QueryInterface( IRestrictedErrorInfo *iface, REFIID iid, void **out )
{
    struct restricted_error *impl = impl_from_IRestrictedErrorInfo( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IRestrictedErrorInfo ))
        *out = &impl->IRestrictedErrorInfo_iface;
    else if (IsEqualGUID( iid, &IID_IErrorInfo ))
        *out = &impl->IErrorInfo_iface;
    else if (IsEqualGUID( iid, &IID_ILanguageExceptionErrorInfo ) || IsEqualGUID( iid, &IID_ILanguageExceptionErrorInfo2 ))
        *out = &impl->ILanguageExceptionErrorInfo2_iface;
    else if (IsEqualGUID( iid, &IID_IMarshal ) && impl->marshaler)
        return IUnknown_QueryInterface( impl->marshaler, iid, out );
    else
    {
        *out = NULL;
        return E_NOINTERFACE;
    }
    IRestrictedErrorInfo_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI restricted_error_AddRef( IRestrictedErrorInfo *iface )
{
    struct restricted_error *impl = impl_from_IRestrictedErrorInfo( iface );
    ULONG ref = InterlockedIncrement( &impl->refcount );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI restricted_error_Release( IRestrictedErrorInfo *iface )
{
    struct restricted_error *impl = impl_from_IRestrictedErrorInfo( iface );
    ULONG ref = InterlockedDecrement( &impl->refcount );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        struct restricted_error *previous = impl->previous;

        if (impl->head) IRestrictedErrorInfo_Release( &impl->head->IRestrictedErrorInfo_iface );
        if (impl->language_exception) IUnknown_Release( impl->language_exception );
        if (impl->marshaler) IUnknown_Release( impl->marshaler );
        SysFreeString( impl->description );
        SysFreeString( impl->restricted_description );
        DeleteCriticalSection( &impl->cs );
        free( impl );
        if (previous) IRestrictedErrorInfo_Release( &previous->IRestrictedErrorInfo_iface );
    }
    return ref;
}

static HRESULT copy_text( BSTR text, BSTR *out )
{
    if (!text) *out = NULL;
    else if (!(*out = SysAllocStringLen( text, SysStringLen( text ) ))) return E_OUTOFMEMORY;
    return S_OK;
}

static HRESULT WINAPI restricted_error_GetErrorDetails( IRestrictedErrorInfo *iface, BSTR *description, HRESULT *error,
                                                        BSTR *restricted_description, BSTR *capability_sid )
{
    struct restricted_error *impl = impl_from_IRestrictedErrorInfo( iface );
    HRESULT hr;

    TRACE( "iface %p, description %p, error %p, restricted_description %p, capability_sid %p.\n",
           iface, description, error, restricted_description, capability_sid );

    *description = *restricted_description = *capability_sid = NULL;
    *error = impl->error;
    if (SUCCEEDED(hr = copy_text( impl->description, description )) &&
        FAILED(hr = copy_text( impl->restricted_description, restricted_description )))
    {
        SysFreeString( *description );
        *description = NULL;
    }
    return hr;
}

static HRESULT WINAPI restricted_error_GetReference( IRestrictedErrorInfo *iface, BSTR *reference )
{
    TRACE( "iface %p, reference %p.\n", iface, reference );
    *reference = NULL;
    return S_OK;
}

static const IRestrictedErrorInfoVtbl restricted_error_vtbl =
{
    restricted_error_QueryInterface,
    restricted_error_AddRef,
    restricted_error_Release,
    restricted_error_GetErrorDetails,
    restricted_error_GetReference,
};

/* ---- IErrorInfo ---- */

static struct restricted_error *impl_from_IErrorInfo( IErrorInfo *iface )
{
    return CONTAINING_RECORD( iface, struct restricted_error, IErrorInfo_iface );
}

static HRESULT WINAPI error_info_QueryInterface( IErrorInfo *iface, REFIID iid, void **out )
{
    return IRestrictedErrorInfo_QueryInterface( &impl_from_IErrorInfo( iface )->IRestrictedErrorInfo_iface, iid, out );
}

static ULONG WINAPI error_info_AddRef( IErrorInfo *iface )
{
    return IRestrictedErrorInfo_AddRef( &impl_from_IErrorInfo( iface )->IRestrictedErrorInfo_iface );
}

static ULONG WINAPI error_info_Release( IErrorInfo *iface )
{
    return IRestrictedErrorInfo_Release( &impl_from_IErrorInfo( iface )->IRestrictedErrorInfo_iface );
}

static HRESULT WINAPI error_info_GetGUID( IErrorInfo *iface, GUID *guid )
{
    TRACE( "iface %p, guid %p.\n", iface, guid );
    *guid = GUID_NULL;
    return S_OK;
}

static HRESULT WINAPI error_info_GetSource( IErrorInfo *iface, BSTR *source )
{
    TRACE( "iface %p, source %p.\n", iface, source );
    *source = NULL;
    return S_OK;
}

static HRESULT WINAPI error_info_GetDescription( IErrorInfo *iface, BSTR *description )
{
    TRACE( "iface %p, description %p.\n", iface, description );
    return copy_text( impl_from_IErrorInfo( iface )->description, description );
}

static HRESULT WINAPI error_info_GetHelpFile( IErrorInfo *iface, BSTR *help_file )
{
    TRACE( "iface %p, help_file %p.\n", iface, help_file );
    *help_file = NULL;
    return S_OK;
}

static HRESULT WINAPI error_info_GetHelpContext( IErrorInfo *iface, DWORD *help_context )
{
    TRACE( "iface %p, help_context %p.\n", iface, help_context );
    *help_context = 0;
    return S_OK;
}

static const IErrorInfoVtbl error_info_vtbl =
{
    error_info_QueryInterface,
    error_info_AddRef,
    error_info_Release,
    error_info_GetGUID,
    error_info_GetSource,
    error_info_GetDescription,
    error_info_GetHelpFile,
    error_info_GetHelpContext,
};

/* ---- ILanguageExceptionErrorInfo2 ---- */

static struct restricted_error *impl_from_ILanguageExceptionErrorInfo2( ILanguageExceptionErrorInfo2 *iface )
{
    return CONTAINING_RECORD( iface, struct restricted_error, ILanguageExceptionErrorInfo2_iface );
}

static HRESULT WINAPI language_error_QueryInterface( ILanguageExceptionErrorInfo2 *iface, REFIID iid, void **out )
{
    return IRestrictedErrorInfo_QueryInterface( &impl_from_ILanguageExceptionErrorInfo2( iface )->IRestrictedErrorInfo_iface,
                                                iid, out );
}

static ULONG WINAPI language_error_AddRef( ILanguageExceptionErrorInfo2 *iface )
{
    return IRestrictedErrorInfo_AddRef( &impl_from_ILanguageExceptionErrorInfo2( iface )->IRestrictedErrorInfo_iface );
}

static ULONG WINAPI language_error_Release( ILanguageExceptionErrorInfo2 *iface )
{
    return IRestrictedErrorInfo_Release( &impl_from_ILanguageExceptionErrorInfo2( iface )->IRestrictedErrorInfo_iface );
}

static HRESULT WINAPI language_error_GetLanguageException( ILanguageExceptionErrorInfo2 *iface, IUnknown **exception )
{
    struct restricted_error *impl = impl_from_ILanguageExceptionErrorInfo2( iface );

    TRACE( "iface %p, exception %p.\n", iface, exception );

    if ((*exception = impl->language_exception)) IUnknown_AddRef( *exception );
    return S_OK;
}

static HRESULT return_place( struct restricted_error *place, ILanguageExceptionErrorInfo2 **out )
{
    *out = NULL;
    if (place)
    {
        *out = &place->ILanguageExceptionErrorInfo2_iface;
        ILanguageExceptionErrorInfo2_AddRef( *out );
    }
    return S_OK;
}

static HRESULT WINAPI language_error_GetPreviousLanguageExceptionErrorInfo( ILanguageExceptionErrorInfo2 *iface,
                                                                            ILanguageExceptionErrorInfo2 **previous )
{
    TRACE( "iface %p, previous %p.\n", iface, previous );
    return return_place( impl_from_ILanguageExceptionErrorInfo2( iface )->previous, previous );
}

static HRESULT WINAPI language_error_CapturePropagationContext( ILanguageExceptionErrorInfo2 *iface, IUnknown *exception )
{
    struct restricted_error *impl = impl_from_ILanguageExceptionErrorInfo2( iface ), *place;
    HRESULT hr;

    TRACE( "iface %p, exception %p.\n", iface, exception );

    if (FAILED(hr = restricted_error_create( impl->error, SysStringLen( impl->restricted_description ),
                                             impl->restricted_description, exception, &place )))
        return hr;
    EnterCriticalSection( &impl->cs );
    place->previous = impl->head;
    impl->head = place;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI language_error_GetPropagationContextHead( ILanguageExceptionErrorInfo2 *iface,
                                                                ILanguageExceptionErrorInfo2 **head )
{
    struct restricted_error *impl = impl_from_ILanguageExceptionErrorInfo2( iface );
    HRESULT hr;

    TRACE( "iface %p, head %p.\n", iface, head );

    EnterCriticalSection( &impl->cs );
    hr = return_place( impl->head, head );
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static const ILanguageExceptionErrorInfo2Vtbl language_error_vtbl =
{
    language_error_QueryInterface,
    language_error_AddRef,
    language_error_Release,
    language_error_GetLanguageException,
    language_error_GetPreviousLanguageExceptionErrorInfo,
    language_error_CapturePropagationContext,
    language_error_GetPropagationContextHead,
};

static BSTR system_text( HRESULT error )
{
    WCHAR *text = NULL;
    BSTR ret;
    DWORD len = FormatMessageW( FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                                NULL, error, 0, (WCHAR *)&text, 0, NULL );

    if (!len) return SysAllocString( L"The text associated with this error code could not be found.\r\n" );
    ret = SysAllocStringLen( text, min( len, MAX_TEXT ) );
    LocalFree( text );
    return ret;
}

/* without a message the system's text is both */
static HRESULT restricted_error_create( HRESULT error, UINT len, const WCHAR *message, IUnknown *exception,
                                        struct restricted_error **out )
{
    struct restricted_error *impl;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IRestrictedErrorInfo_iface.lpVtbl = &restricted_error_vtbl;
    impl->IErrorInfo_iface.lpVtbl = &error_info_vtbl;
    impl->ILanguageExceptionErrorInfo2_iface.lpVtbl = &language_error_vtbl;
    impl->refcount = 1;
    impl->error = error;
    InitializeCriticalSection( &impl->cs );
    impl->description = system_text( error );
    if (message && len) impl->restricted_description = SysAllocStringLen( message, min( len, MAX_TEXT ) );
    else copy_text( impl->description, &impl->restricted_description );
    if ((impl->language_exception = exception)) IUnknown_AddRef( exception );
    if (!impl->description || !impl->restricted_description)
    {
        IRestrictedErrorInfo_Release( &impl->IRestrictedErrorInfo_iface );
        return E_OUTOFMEMORY;
    }
    CoCreateFreeThreadedMarshaler( (IUnknown *)&impl->IRestrictedErrorInfo_iface, &impl->marshaler );
    *out = impl;
    return S_OK;
}

static BOOL originate_error( HRESULT error, UINT len, const WCHAR *message, IUnknown *exception )
{
    UINT32 flags = InterlockedCompareExchange( &reporting_flags, 0, 0 );
    struct restricted_error *impl;

    if (SUCCEEDED(error)) return FALSE;
    if (!(flags & RO_ERROR_REPORTING_USESETERRORINFO) || (flags & RO_ERROR_REPORTING_SUPPRESSSETERRORINFO)) return TRUE;
    if (FAILED(restricted_error_create( error, len, message, exception, &impl ))) return FALSE;
    SetErrorInfo( 0, &impl->IErrorInfo_iface );
    IRestrictedErrorInfo_Release( &impl->IRestrictedErrorInfo_iface );
    return TRUE;
}

static BOOL originate_error_hstring( HRESULT error, HSTRING message, IUnknown *exception )
{
    UINT32 len;
    const WCHAR *text = WindowsGetStringRawBuffer( message, &len );
    return originate_error( error, len, text, exception );
}

static BOOL originate_error_text( HRESULT error, UINT max_len, const WCHAR *message )
{
    /* 0: to its end */
    return originate_error( error, message ? wcsnlen( message, max_len ? min( max_len, MAX_TEXT ) : MAX_TEXT ) : 0, message, NULL );
}

/***********************************************************************
 *      GetRestrictedErrorInfo (combase.@)
 *
 * Takes the error of the thread, also one of another kind, for which it gives none.
 */
HRESULT WINAPI GetRestrictedErrorInfo( IRestrictedErrorInfo **info )
{
    IErrorInfo *error_info;
    HRESULT hr;

    TRACE( "info %p.\n", info );

    if (!info) return E_POINTER;
    *info = NULL;
    if ((hr = GetErrorInfo( 0, &error_info )) != S_OK) return hr;
    if (FAILED(IErrorInfo_QueryInterface( error_info, &IID_IRestrictedErrorInfo, (void **)info ))) *info = NULL;
    IErrorInfo_Release( error_info );
    return *info ? S_OK : S_FALSE;
}

/***********************************************************************
 *      SetRestrictedErrorInfo (combase.@)
 */
HRESULT WINAPI SetRestrictedErrorInfo( IRestrictedErrorInfo *info )
{
    IErrorInfo *error_info;
    HRESULT hr;

    TRACE( "info %p.\n", info );

    if (!info) return SetErrorInfo( 0, NULL );
    if (FAILED(hr = IRestrictedErrorInfo_QueryInterface( info, &IID_IErrorInfo, (void **)&error_info ))) return hr;
    hr = SetErrorInfo( 0, error_info );
    IErrorInfo_Release( error_info );
    return hr;
}

/***********************************************************************
 *      RoOriginateLanguageException (combase.@)
 */
BOOL WINAPI RoOriginateLanguageException( HRESULT error, HSTRING message, IUnknown *language_exception )
{
    TRACE( "error %#lx, message %s, language_exception %p.\n", error, debugstr_hstring( message ), language_exception );
    return originate_error_hstring( error, message, language_exception );
}

/***********************************************************************
 *      RoOriginateError (combase.@)
 */
BOOL WINAPI RoOriginateError( HRESULT error, HSTRING message )
{
    TRACE( "error %#lx, message %s.\n", error, debugstr_hstring( message ) );
    return originate_error_hstring( error, message, NULL );
}

/***********************************************************************
 *      RoOriginateErrorW (combase.@)
 */
BOOL WINAPI RoOriginateErrorW( HRESULT error, UINT max_len, const WCHAR *message )
{
    TRACE( "error %#lx, max_len %u, message %p.\n", error, max_len, message );
    return originate_error_text( error, max_len, message );
}

/***********************************************************************
 *      RoTransformError (combase.@)
 *
 * TRUE when the error changes, FALSE when it does not, as on Windows.
 */
BOOL WINAPI RoTransformError( HRESULT old_error, HRESULT new_error, HSTRING message )
{
    TRACE( "old_error %#lx, new_error %#lx, message %s.\n", old_error, new_error, debugstr_hstring( message ) );
    if (old_error == new_error) return FALSE;
    originate_error_hstring( new_error, message, NULL );
    return TRUE;
}

/***********************************************************************
 *      RoTransformErrorW (combase.@)
 */
BOOL WINAPI RoTransformErrorW( HRESULT old_error, HRESULT new_error, UINT max_len, const WCHAR *message )
{
    TRACE( "old_error %#lx, new_error %#lx, max_len %u, message %p.\n", old_error, new_error, max_len, message );
    if (old_error == new_error) return FALSE;
    originate_error_text( new_error, max_len, message );
    return TRUE;
}

/***********************************************************************
 *      RoClearError (combase.@)
 */
void WINAPI RoClearError(void)
{
    TRACE( "\n" );
    SetErrorInfo( 0, NULL );
}

/***********************************************************************
 *      RoGetMatchingRestrictedErrorInfo (combase.@)
 *
 * The thread's error information if it is that of the error, new one otherwise.
 */
HRESULT WINAPI RoGetMatchingRestrictedErrorInfo( HRESULT error, IRestrictedErrorInfo **info )
{
    BSTR description, restricted_description, sid;
    HRESULT hr, found;

    TRACE( "error %#lx, info %p.\n", error, info );

    if (!info) return E_POINTER;
    if ((hr = GetRestrictedErrorInfo( info )) == S_OK)
    {
        if (SUCCEEDED(hr = IRestrictedErrorInfo_GetErrorDetails( *info, &description, &found, &restricted_description, &sid )))
        {
            SysFreeString( description );
            SysFreeString( restricted_description );
            SysFreeString( sid );
            if (found == error) return S_OK;
        }
        IRestrictedErrorInfo_Release( *info );
        *info = NULL;
    }
    if (!originate_error( error, 0, NULL, NULL )) return E_FAIL;
    return GetRestrictedErrorInfo( info );
}

/***********************************************************************
 *      RoCaptureErrorContext (combase.@)
 */
HRESULT WINAPI RoCaptureErrorContext( HRESULT error )
{
    IRestrictedErrorInfo *info;
    HRESULT hr;

    TRACE( "error %#lx.\n", error );

    if ((hr = RoGetMatchingRestrictedErrorInfo( error, &info )) != S_OK) return FAILED(hr) ? hr : S_OK;
    hr = SetRestrictedErrorInfo( info );
    IRestrictedErrorInfo_Release( info );
    return hr;
}

/***********************************************************************
 *      RoReportUnhandledError (combase.@)
 */
HRESULT WINAPI RoReportUnhandledError( IRestrictedErrorInfo *info )
{
    BSTR description, restricted_description, sid;
    HRESULT error;

    if (info && SUCCEEDED(IRestrictedErrorInfo_GetErrorDetails( info, &description, &error, &restricted_description, &sid )))
    {
        /* FIXME: CoreApplication.UnhandledErrorDetected, from which Application.UnhandledException comes; when nobody
         * handles the error, Windows ends the program. */
        FIXME( "nobody is told of the error %#lx, %s.\n", error, debugstr_w( restricted_description ) );
        SysFreeString( description );
        SysFreeString( restricted_description );
        SysFreeString( sid );
    }
    return S_OK;
}

/***********************************************************************
 *      IsErrorPropagationEnabled (combase.@)
 */
BOOL WINAPI IsErrorPropagationEnabled(void)
{
    TRACE( "\n" );
    return FALSE;
}

/***********************************************************************
 *      RoSetErrorReportingFlags (combase.@)
 */
HRESULT WINAPI RoSetErrorReportingFlags( UINT32 flags )
{
    TRACE( "flags %#x.\n", flags );
    InterlockedExchange( &reporting_flags, flags );
    return S_OK;
}

/***********************************************************************
 *      RoGetErrorReportingFlags (combase.@)
 */
HRESULT WINAPI RoGetErrorReportingFlags( UINT32 *flags )
{
    TRACE( "flags %p.\n", flags );

    if (!flags) return E_POINTER;
    *flags = InterlockedCompareExchange( &reporting_flags, 0, 0 );
    return S_OK;
}

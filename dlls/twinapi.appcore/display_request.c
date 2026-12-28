/* WinRT Windows.System.Display.DisplayRequest Implementation
 *
 * Copyright (C) 2026 WineExplorer contributors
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

/*
 * An application that shows something the user watches (a video, a presentation) asks that the display stays on. Each
 * request counts; the display may sleep again when every request is released. Releasing a request that was not made is
 * an error, as on Windows (E_ILLEGAL_METHOD_CALL). A request that is still active when the object goes away is
 * released with it.
 */

#include "private.h"

WINE_DEFAULT_DEBUG_CHANNEL(twinapi);

struct display_request
{
    struct simple_object base;
    LONG active;
};

/* one power request for the whole process, which keeps the display on even if the requesting thread exits; the server counts */
HANDLE WINAPI PowerCreateRequest( REASON_CONTEXT * );
BOOL WINAPI PowerSetRequest( HANDLE, POWER_REQUEST_TYPE );
BOOL WINAPI PowerClearRequest( HANDLE, POWER_REQUEST_TYPE );

static HANDLE display_power_req;

static HANDLE get_display_power_request(void)
{
    HANDLE req = InterlockedCompareExchangePointer( &display_power_req, NULL, NULL );
    HANDLE created;
    REASON_CONTEXT ctx;

    if (req) return req;
    memset( &ctx, 0, sizeof(ctx) );
    ctx.Version = POWER_REQUEST_CONTEXT_VERSION;
    ctx.Flags = POWER_REQUEST_CONTEXT_SIMPLE_STRING;
    ctx.Reason.SimpleReasonString = (WCHAR *)L"Windows.System.Display.DisplayRequest";
    created = PowerCreateRequest( &ctx );
    if (!created || created == INVALID_HANDLE_VALUE) return NULL;
    req = InterlockedCompareExchangePointer( &display_power_req, created, NULL );
    if (req)
    {
        CloseHandle( created );
        return req;
    }
    return created;
}

DEFINE_SIMPLE_IINSPECTABLE( request, IDisplayRequest )

static HRESULT WINAPI request_RequestActive( IDisplayRequest *iface )
{
    struct display_request *impl = (struct display_request *)iface;
    HANDLE req = get_display_power_request();

    TRACE( "iface %p.\n", iface );
    if (!req || !PowerSetRequest( req, PowerRequestDisplayRequired )) return HRESULT_FROM_WIN32( GetLastError() );
    InterlockedIncrement( &impl->active );   /* after the server's count, so that a release elsewhere finds it there */
    return S_OK;
}

static HRESULT WINAPI request_RequestRelease( IDisplayRequest *iface )
{
    struct display_request *impl = (struct display_request *)iface;
    LONG active;

    TRACE( "iface %p.\n", iface );
    do
    {
        if ((active = impl->active) <= 0) return E_ILLEGAL_METHOD_CALL;
    } while (InterlockedCompareExchange( &impl->active, active - 1, active ) != active);
    PowerClearRequest( get_display_power_request(), PowerRequestDisplayRequired );
    return S_OK;
}

static const IDisplayRequestVtbl request_vtbl =
{
    request_QueryInterface,
    request_AddRef,
    request_Release,
    /* IInspectable methods */
    request_GetIids,
    request_GetRuntimeClassName,
    request_GetTrustLevel,
    /* IDisplayRequest methods */
    request_RequestActive,
    request_RequestRelease,
};

static void request_destroy( struct simple_object *object )
{
    LONG active = ((struct display_request *)object)->active;

    while (active-- > 0) PowerClearRequest( get_display_power_request(), PowerRequestDisplayRequired );
}

static HRESULT request_activate( IInspectable **instance )
{
    return simple_object_create( sizeof(struct display_request), &request_vtbl, &IID_IDisplayRequest,
                                 L"Windows.System.Display.DisplayRequest", request_destroy,
                                 (struct simple_object **)instance );
}

static struct static_factory request_factory =
{
    {&static_factory_vtbl}, 1, L"Windows.System.Display.DisplayRequest", request_activate, 0,
};

IActivationFactory *display_request_factory = &request_factory.IActivationFactory_iface;

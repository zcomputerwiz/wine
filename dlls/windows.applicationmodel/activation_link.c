/*
 * Activations of packaged applications: the client ends toward the app-service broker (wine/wex_activation.h)
 *
 * Copyright 2026 WineExplorer contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 *
 * Over the link of appservice_link.c. What an activation carries is never traced: links carry sign-in codes.
 */

#include "appservice_private.h"

#include "wine/debug.h"
#include "wine/wex_activation.h"
#include "wine/wex_link.h"

WINE_DEFAULT_DEBUG_CHANNEL(model);

#define LISTEN_RETRY_FIRST_MS   1000    /* 1, 2, 4 ... s after the broker's pipe broke */
#define LISTEN_RETRY_MAX_MS     60000
#define LISTEN_RETRIES          20

static WEX_ACTIVATION_CALLBACK listen_callback;      /* as_cs */
static PTP_TIMER listen_timer;                       /* as_cs */
static DWORD listen_delay;
static unsigned int listen_tries;

/* the activation that is being received: the reader thread only */
static BYTE *in_data;
static UINT32 in_total, in_got, in_id;

struct delivery
{
    WEX_ACTIVATION_CALLBACK callback;
    UINT32 id;
    BYTE *data;
};

static void CALLBACK delivery_proc( TP_CALLBACK_INSTANCE *instance, void *arg )
{
    struct delivery *delivery = arg;
    const struct appservice_activation *activation = (const struct appservice_activation *)delivery->data;
    const WCHAR *caller = (const WCHAR *)(activation + 1);

    delivery->callback( delivery->id, activation->kind, caller, activation->id_len, caller + activation->id_len,
                        activation->text_len );
    free( delivery->data );
    free( delivery );
}

/* the reader thread, as_cs not held: a chunk of an ACTIVATION */
void as_activation_chunk( const struct appservice_header *hdr, const BYTE *payload, UINT32 len )
{
    const struct appservice_activation *activation;
    struct delivery *delivery;

    if (hdr->flags & APPSERVICE_FLAG_FIRST)
    {
        free( in_data );
        in_data = NULL;
        if (hdr->total < sizeof(*activation) || hdr->total > APPSERVICE_ACTIVATION_MAX) goto failed;
        if (!(in_data = malloc( hdr->total ))) goto failed;
        in_total = hdr->total;
        in_got = 0;
        in_id = hdr->request_id;
    }
    else if (!in_data || in_id != hdr->request_id) return;
    if (len > in_total - in_got) goto failed;
    memcpy( in_data + in_got, payload, len );
    in_got += len;
    if (!(hdr->flags & APPSERVICE_FLAG_LAST)) return;

    activation = (const struct appservice_activation *)in_data;
    if (in_got != in_total || activation->id_len > APPSERVICE_FAMILY_MAX || activation->text_len > WEX_LINK_MAX ||
        in_total != sizeof(*activation) + (activation->id_len + activation->text_len) * sizeof(WCHAR))
        goto failed;
    if (!(delivery = malloc( sizeof(*delivery) ))) goto failed;
    EnterCriticalSection( &as_cs );
    delivery->callback = listen_callback;
    LeaveCriticalSection( &as_cs );
    delivery->id = in_id;
    delivery->data = in_data;
    in_data = NULL;
    if (delivery->callback && TrySubmitThreadpoolCallback( delivery_proc, delivery, NULL )) return;
    free( delivery->data );
    free( delivery );
failed:
    WARN( "activation %u cannot be taken\n", hdr->request_id );
    free( in_data );
    in_data = NULL;
    as_link_activation_done( hdr->request_id, E_FAIL );
}

static HRESULT listen_register( BOOL *started )
{
    UINT32 flags = 0;
    HRESULT hr;

    hr = as_link_control( APPSERVICE_LISTEN, APPSERVICE_LISTENING, NULL, 0, &flags, NULL );
    if (started) *started = SUCCEEDED(hr) && (flags & APPSERVICE_LISTENING_STARTED);
    TRACE( "listening for activations: %#lx, flags %#x\n", hr, flags );
    return hr;
}

static void listen_arm( DWORD delay )       /* as_cs held */
{
    LARGE_INTEGER when;
    FILETIME due;

    when.QuadPart = -(LONGLONG)delay * 10000;
    due.dwLowDateTime = when.LowPart;
    due.dwHighDateTime = when.HighPart;
    SetThreadpoolTimer( listen_timer, &due, 0, 0 );
}

static void CALLBACK listen_proc( TP_CALLBACK_INSTANCE *instance, void *context, TP_TIMER *timer )
{
    HRESULT hr;

    hr = listen_register( NULL );
    EnterCriticalSection( &as_cs );
    if (SUCCEEDED(hr)) listen_tries = 0;
    else if (hr == E_ACCESSDENIED || ++listen_tries >= LISTEN_RETRIES)
        WARN( "this application takes no activations while it runs any more: %#lx\n", hr );
    else
    {
        listen_delay = min( listen_delay * 2, LISTEN_RETRY_MAX_MS );
        listen_arm( listen_delay );
    }
    LeaveCriticalSection( &as_cs );
}

/* the reader thread, as_cs not held: the broker's pipe broke. An activation under way is lost, and its caller has been told. */
void as_activation_broken(void)
{
    free( in_data );
    in_data = NULL;
    EnterCriticalSection( &as_cs );
    if (listen_callback && (listen_timer || (listen_timer = CreateThreadpoolTimer( listen_proc, NULL, NULL ))))
    {
        listen_delay = LISTEN_RETRY_FIRST_MS;
        listen_arm( listen_delay );
    }
    LeaveCriticalSection( &as_cs );
}

static void CALLBACK listen_async_proc( TP_CALLBACK_INSTANCE *instance, void *arg )
{
    HRESULT hr = listen_register( NULL );

    if (FAILED(hr)) WARN( "links open another process of this application: %#lx\n", hr );
}

HRESULT WINAPI WexActivationListen( WEX_ACTIVATION_CALLBACK callback, UINT32 flags, BOOL *started )
{
    HRESULT hr;

    TRACE( "callback %p, flags %#x, started %p.\n", callback, flags, started );
    if (started) *started = FALSE;
    if (!callback) return E_POINTER;
    if ((flags & ~WEX_ACTIVATION_IF_DECLARED) || (flags && started)) return E_INVALIDARG;
    if (flags && !as_own_record_names( "x-protocol" )) return S_FALSE;

    /* set first: an activation may come right after LISTENING */
    EnterCriticalSection( &as_cs );
    listen_callback = callback;
    LeaveCriticalSection( &as_cs );
    if (flags) return TrySubmitThreadpoolCallback( listen_async_proc, NULL, NULL ) ? S_OK : E_OUTOFMEMORY;
    if (FAILED(hr = listen_register( started )))
    {
        EnterCriticalSection( &as_cs );
        listen_callback = NULL;
        LeaveCriticalSection( &as_cs );
    }
    return hr;
}

void WINAPI WexActivationDone( UINT32 id, HRESULT hr )
{
    TRACE( "id %u, hr %#lx.\n", id, hr );
    as_link_activation_done( id, hr );
}

HRESULT WINAPI WexActivationRequest( const WCHAR *aumid, UINT32 kind, const WCHAR *text, UINT32 text_len, DWORD *pid )
{
    struct appservice_activation *activation;
    size_t id_len = aumid ? wcslen( aumid ) : 0;
    UINT64 total = 0;
    UINT32 size;
    HRESULT hr;

    TRACE( "aumid %s, kind %u, %u characters, pid %p.\n", debugstr_w( aumid ), kind, text_len, pid );
    if (pid) *pid = 0;
    if (kind != APPSERVICE_ACTIVATION_PROTOCOL || !id_len || id_len > APPSERVICE_ACTIVATION_ID_MAX ||
        !wex_link_scheme( text, text_len ))
        return E_INVALIDARG;
    size = sizeof(*activation) + (id_len + text_len) * sizeof(WCHAR);
    if (!(activation = calloc( 1, size ))) return E_OUTOFMEMORY;
    activation->kind = kind;
    activation->id_len = id_len;
    activation->text_len = text_len;
    memcpy( activation + 1, aumid, id_len * sizeof(WCHAR) );
    memcpy( (WCHAR *)(activation + 1) + id_len, text, text_len * sizeof(WCHAR) );
    hr = as_link_control( APPSERVICE_ACTIVATE, APPSERVICE_ACTIVATED, activation, size, NULL, &total );
    free( activation );
    if (SUCCEEDED(hr) && pid) *pid = total;
    TRACE( "activation of %s: %#lx, pid %I64u\n", debugstr_w( aumid ), hr, total );
    return hr;
}

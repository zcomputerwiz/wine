/* The handlers that a program has added to the events of an object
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

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(mediaplayer);

static SRWLOCK handlers_lock = SRWLOCK_INIT;
static INT64 last_token;

HRESULT handler_list_add( struct handler_list *list, enum media_event event, void *handler, EventRegistrationToken *token )
{
    struct event_handler *handlers;
    HRESULT hr = E_OUTOFMEMORY;

    token->value = 0;
    if (!handler) return E_INVALIDARG;
    AcquireSRWLockExclusive( &handlers_lock );
    if ((handlers = realloc( list->handlers, (list->count + 1) * sizeof(*handlers) )))
    {
        list->handlers = handlers;
        handlers += list->count++;
        handlers->event = event;
        handlers->token = token->value = ++last_token;
        ITypedEventHandler_MediaPlayer_IInspectable_AddRef( (handlers->handler = handler) );
        hr = S_OK;
    }
    ReleaseSRWLockExclusive( &handlers_lock );
    return hr;
}

HRESULT handler_list_remove( struct handler_list *list, enum media_event event, EventRegistrationToken token )
{
    ITypedEventHandler_MediaPlayer_IInspectable *handler = NULL;
    UINT32 i;

    AcquireSRWLockExclusive( &handlers_lock );
    for (i = 0; i < list->count; i++)
    {
        if (list->handlers[i].event != event || list->handlers[i].token != token.value) continue;
        handler = list->handlers[i].handler;
        memmove( &list->handlers[i], &list->handlers[i + 1], (--list->count - i) * sizeof(*list->handlers) );
        break;
    }
    ReleaseSRWLockExclusive( &handlers_lock );
    if (handler) ITypedEventHandler_MediaPlayer_IInspectable_Release( handler );
    return S_OK;
}

void handler_list_raise( struct handler_list *list, enum media_event event, void *sender, IInspectable *args )
{
    ITypedEventHandler_MediaPlayer_IInspectable **handlers = NULL;
    UINT32 i, count = 0;

    AcquireSRWLockExclusive( &handlers_lock );
    if (list->count && (handlers = malloc( list->count * sizeof(*handlers) )))
    {
        for (i = 0; i < list->count; i++)
        {
            if (list->handlers[i].event != event) continue;
            ITypedEventHandler_MediaPlayer_IInspectable_AddRef( (handlers[count++] = list->handlers[i].handler) );
        }
    }
    ReleaseSRWLockExclusive( &handlers_lock );

    for (i = 0; i < count; i++)
    {
        ITypedEventHandler_MediaPlayer_IInspectable_Invoke( handlers[i], sender, args );
        ITypedEventHandler_MediaPlayer_IInspectable_Release( handlers[i] );
    }
    free( handlers );
}

/* when the object goes away */
void handler_list_clear( struct handler_list *list )
{
    while (list->count) ITypedEventHandler_MediaPlayer_IInspectable_Release( list->handlers[--list->count].handler );
    free( list->handlers );
    list->handlers = NULL;
}

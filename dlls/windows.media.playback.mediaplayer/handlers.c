/* The handlers that a program has added to the events of an object (backed by wine/winrt_events.h)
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
#include "wine/winrt_events.h"

WINE_DEFAULT_DEBUG_CHANNEL(mediaplayer);

static SRWLOCK handlers_lock = SRWLOCK_INIT;

HRESULT handler_list_add( struct handler_list *list, enum media_event event, void *handler, EventRegistrationToken *token )
{
    return winrt_event_add_srw( &list->list, &handlers_lock, event, handler, token );
}

HRESULT handler_list_remove( struct handler_list *list, enum media_event event, EventRegistrationToken token )
{
    return winrt_event_remove_srw( &list->list, &handlers_lock, event, token );
}

void handler_list_raise( struct handler_list *list, enum media_event event, void *sender, IInspectable *args )
{
    unsigned int count = 0;
    IUnknown **handlers;

    handlers = winrt_event_snapshot_srw( &list->list, &handlers_lock, event, TRUE, &count );
    winrt_event_invoke_snapshot( handlers, count, sender, args );
}

/* when the object goes away */
void handler_list_clear( struct handler_list *list )
{
    winrt_event_clear( &list->list );
}

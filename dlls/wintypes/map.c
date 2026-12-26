/* WinRT HSTRING->IInspectable map for wintypes (backed by wine/winrt_map.h)
 *
 * Copyright 2025 Rémi Bernon for CodeWeavers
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

#define COBJMACROS
#include <winstring.h>
#include <wine/debug.h>

#include "private.h"

WINE_DEFAULT_DEBUG_CHANNEL(combase);

#define WINRT_MAP_MULTI_THREADED
#include "wine/winrt_map.h"

HRESULT single_threaded_map_create( const struct map_iids *iids, IInspectable *outer, IInspectable **out )
{
    struct winrt_map_iids wiids = { iids->map, iids->view, iids->iterable, iids->iterator, iids->pair };
    return winrt_single_threaded_map_create( &wiids, outer, out );
}

HRESULT multi_threaded_map_add_handler( IInspectable *map, IMapChangedEventHandler_HSTRING_IInspectable *handler,
                                        EventRegistrationToken *token )
{
    return winrt_multi_threaded_map_add_handler( map, handler, token );
}

void multi_threaded_map_remove_handler( IInspectable *map, EventRegistrationToken token )
{
    winrt_multi_threaded_map_remove_handler( map, token );
}

HRESULT multi_threaded_map_create( const struct map_iids *iids, IInspectable *outer,
                                   IObservableMap_HSTRING_IInspectable *sender, IInspectable **out )
{
    struct winrt_map_iids wiids = { iids->map, iids->view, iids->iterable, iids->iterator, iids->pair };
    return winrt_multi_threaded_map_create( &wiids, outer, sender, out );
}

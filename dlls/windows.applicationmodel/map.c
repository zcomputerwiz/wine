/* WinRT HSTRING->IInspectable map for Windows.ApplicationModel (backed by wine/winrt_map.h)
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

#include "wine/winrt_map.h"

HRESULT single_threaded_map_create( const struct map_iids *iids, IInspectable *outer, IInspectable **out )
{
    struct winrt_map_iids wiids = { iids->map, iids->view, iids->iterable, iids->iterator, iids->pair };
    return winrt_single_threaded_map_create( &wiids, outer, out );
}

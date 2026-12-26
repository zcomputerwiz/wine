/* WinRT vectors for Windows.Storage (backed by wine/winrt_vector.h)
 *
 * Copyright 2022 Bernhard Kölbl for CodeWeavers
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
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(storage);

#define WINRT_VECTOR_HSTRING
#define WINRT_VECTOR_INSPECTABLE
#include "wine/winrt_vector.h"

HRESULT vector_hstring_create( IVector_HSTRING **out )
{
    return winrt_vector_hstring_create( out );
}

HRESULT vector_hstring_create_copy( IIterable_HSTRING *iterable, IVector_HSTRING **out )
{
    return winrt_vector_hstring_create_copy( iterable, out );
}

HRESULT vector_inspectable_create( const struct vector_iids *iids, IVector_IInspectable **out )
{
    struct winrt_vector_iids wiids = { iids->iterable, iids->iterator, iids->vector, iids->view };
    return winrt_vector_inspectable_create( &wiids, out );
}

/* IVector<T *> for WinRT classes (backed by wine/winrt_vector.h)
 *
 * Copyright 2021 Rémi Bernon for CodeWeavers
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

WINE_DEFAULT_DEBUG_CHANNEL(webcore);

#define WINRT_VECTOR_INSPECTABLE
#include "wine/winrt_vector.h"

HRESULT vector_create( const struct vector_iids *iids, void **out )
{
    struct winrt_vector_iids wiids = { iids->iterable, iids->iterator, iids->vector, iids->view };
    return winrt_vector_inspectable_create( &wiids, (IVector_IInspectable **)out );
}

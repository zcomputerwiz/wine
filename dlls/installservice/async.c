/*
 * Completed asynchronous operations for installservice.dll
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

#include "private.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(installservice);

#define WINRT_ASYNC_VALUE
#include "wine/winrt_async.h"

#define ITEM L"Windows.ApplicationModel.Store.Preview.InstallControl.AppInstallItem"

HRESULT async_bool_completed( boolean value, HRESULT hr, IAsyncOperation_boolean **out )
{
    return winrt_completed_op_boolean_create( value, hr, out );
}

HRESULT async_app_install_item_completed( IAppInstallItem *value, HRESULT hr,
                                          IAsyncOperation_AppInstallItem **out )
{
    return winrt_completed_op_value_create( &IID_IAsyncOperation_AppInstallItem, L"Windows.Foundation.IAsyncOperation`1<" ITEM L">",
                                            FALSE, NULL, (IUnknown *)value, hr, (void **)out );
}

HRESULT async_app_install_item_view_completed( IVectorView_AppInstallItem *value, HRESULT hr,
                                               IAsyncOperation_IVectorView_AppInstallItem **out )
{
    return winrt_completed_op_value_create( &IID_IAsyncOperation_IVectorView_AppInstallItem,
                                            L"Windows.Foundation.IAsyncOperation`1<Windows.Foundation.Collections.IVectorView`1<" ITEM L">>",
                                            FALSE, NULL, (IUnknown *)value, hr, (void **)out );
}

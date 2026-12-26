/* Completed asynchronous operations with a result (backed by wine/winrt_async.h)
 *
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

WINE_DEFAULT_DEBUG_CHANNEL(twinapi);

#define WINRT_ASYNC_VALUE
#include "wine/winrt_async.h"

HRESULT async_hstring_completed( HSTRING value, HRESULT hr, IAsyncOperation_HSTRING **out )
{
    return winrt_completed_op_value_create( &IID_IAsyncOperation_HSTRING,
                                            L"Windows.Foundation.IAsyncOperation`1<String>",
                                            TRUE, value, NULL, hr, (void **)out );
}

HRESULT async_inspectable_completed( IInspectable *value, HRESULT hr, IAsyncOperation_IInspectable **out )
{
    return winrt_completed_op_value_create( &IID_IAsyncOperation_IInspectable,
                                            L"Windows.Foundation.IAsyncOperation`1<Object>",
                                            FALSE, NULL, (IUnknown *)value, hr, (void **)out );
}

HRESULT async_uri_completed( IUriRuntimeClass *value, HRESULT hr, IAsyncOperation_Uri **out )
{
    return winrt_completed_op_value_create( &IID_IAsyncOperation_Uri,
                                            L"Windows.Foundation.IAsyncOperation`1<Windows.Foundation.Uri>",
                                            FALSE, NULL, (IUnknown *)value, hr, (void **)out );
}

HRESULT async_user_activity_completed( IUserActivity *value, HRESULT hr, IAsyncOperation_UserActivity **out )
{
    return winrt_completed_op_value_create(
            &IID_IAsyncOperation_UserActivity,
            L"Windows.Foundation.IAsyncOperation`1<Windows.ApplicationModel.UserActivities.UserActivity>",
            FALSE, NULL, (IUnknown *)value, hr, (void **)out );
}

HRESULT async_jump_list_completed( IJumpList *value, HRESULT hr, IAsyncOperation_JumpList **out )
{
    return winrt_completed_op_value_create(
            &IID_IAsyncOperation_JumpList,
            L"Windows.Foundation.IAsyncOperation`1<Windows.UI.StartScreen.JumpList>",
            FALSE, NULL, (IUnknown *)value, hr, (void **)out );
}

HRESULT async_user_vector_view_completed( IVectorView_User *value, HRESULT hr, IAsyncOperation_IVectorView_User **out )
{
    return winrt_completed_op_value_create(
            &IID_IAsyncOperation_IVectorView_User,
            L"Windows.Foundation.IAsyncOperation`1<Windows.Foundation.Collections.IVectorView`1<Windows.System.User>>",
            FALSE, NULL, (IUnknown *)value, hr, (void **)out );
}

HRESULT async_secondary_tiles_completed( IVectorView_SecondaryTile *value, HRESULT hr,
                                         IAsyncOperation_IVectorView_SecondaryTile **out )
{
    return winrt_completed_op_value_create(
            &IID_IAsyncOperation_IVectorView_SecondaryTile,
            L"Windows.Foundation.IAsyncOperation`1<Windows.Foundation.Collections.IVectorView`1<Windows.UI.StartScreen.SecondaryTile>>",
            FALSE, NULL, (IUnknown *)value, hr, (void **)out );
}

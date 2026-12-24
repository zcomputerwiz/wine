/*
 * Waiting for the operations of other objects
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

#ifndef __WINE_WINDOWS_WEB_HTTP_ASYNC_H
#define __WINE_WINDOWS_WEB_HTTP_ASYNC_H

/* Waits for an IAsyncOperationWithProgress of any type. handler_iid is the interface of its Completed handler.
 * Returns S_OK when the operation completed, so that its GetResults can be called, or its error. When outer
 * (which may be NULL) is canceled the wait ends at once and the operation is canceled as well. */
HRESULT http_async_await( void *operation, const IID *handler_iid, struct http_async_op *outer );

#endif /* __WINE_WINDOWS_WEB_HTTP_ASYNC_H */

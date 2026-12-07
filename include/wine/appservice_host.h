/*
 * The provider side of Windows.ApplicationModel.AppService before background activation (WineExplorer
 * docs/uwp/APP_SERVICES.md, phase 3): a private export of windows.applicationmodel.dll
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
 */

#ifndef __WINE_WINE_APPSERVICE_HOST_H
#define __WINE_WINE_APPSERVICE_HOST_H

/*
 * WexAppServiceHost registers the calling process with the app-service broker as the provider of its package's
 * in-process services (HOST). The broker decides, from the caller's own token, whether this application hosts them;
 * the export grants nothing: another package's process, or a desktop program, is refused (E_ACCESSDENIED). Then every
 * connection opened toward a service of the package comes to callback, on a threadpool thread, as the provider's
 * AppServiceConnection (AppServiceName: the name as the caller wrote it; caller_family: the caller's package family,
 * empty for a desktop program). The callback takes its own reference if it keeps the connection.
 *
 * A call replaces any earlier registration and stops automatic re-registration (after the broker's pipe broke, the
 * process registers its last callback again by itself). If it fails, the process is not hosted until the caller calls
 * again: the caller handles the failure itself (retry, or fail its activation).
 *
 * Users: windows.applicationmodel itself, phase 4's twinapi.appcore (BackgroundActivated) and the phase 3 test
 * fixture only. Get it with GetProcAddress( module, "WexAppServiceHost" ).
 */

typedef void (CALLBACK *WEX_APPSERVICE_INCOMING)( void *context, IInspectable *connection, HSTRING caller_family );
typedef HRESULT (WINAPI *PFN_WexAppServiceHost)( WEX_APPSERVICE_INCOMING callback, void *context );

#endif /* __WINE_WINE_APPSERVICE_HOST_H */

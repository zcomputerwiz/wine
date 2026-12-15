/*
 * The provider side of Windows.ApplicationModel.AppService (WineExplorer docs/uwp/APP_SERVICES.md, phases 3 and 4):
 * private exports of windows.applicationmodel.dll, and twinapi.appcore's start of a provider for an open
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
 * Users: windows.applicationmodel itself, twinapi.appcore (BackgroundActivated, through WexAppServiceHostEx) and the
 * phase 3 test fixture only. Get it with GetProcAddress( module, "WexAppServiceHost" ).
 */

typedef void (CALLBACK *WEX_APPSERVICE_INCOMING)( void *context, IInspectable *connection, HSTRING caller_family );
typedef HRESULT (WINAPI *PFN_WexAppServiceHost)( WEX_APPSERVICE_INCOMING callback, void *context );

/*
 * WexAppServiceHostEx (phase 4, twinapi.appcore's background activation): WexAppServiceHost, and
 *
 *   closed   when the broker closes a connection that came to callback (the caller closed it, or the caller's process
 *            ended), closed is called for it on a threadpool thread, after callback has returned and after the
 *            connection's earlier requests were queued, INSTEAD of the connection's ServiceClosed: on Windows the
 *            provider's background task is canceled and ServiceClosed is not raised (measured, APP_SERVICES.md).
 *            NULL: ServiceClosed as before. Not called when the provider closes the connection itself.
 *   flags    WEX_APPSERVICE_HOST_IF_DECLARED: register only when this process's own catalog record makes its
 *            application the host of the package's in-process services; otherwise S_FALSE, and no broker is started
 *            or asked (a packaged application that only adds a BackgroundActivated handler costs nothing).
 *   hosted   if not NULL, the HOSTED flags on success (APPSERVICE_HOSTED_BACKGROUND: the broker started this
 *            process for an open), 0 otherwise.
 *
 * While a registration from WexAppServiceHostEx is under way, an OpenAsync of the same process waits for it (at most
 * the control wait), so that an application's open of its own service finds it hosted.
 * Get it with GetProcAddress( module, "WexAppServiceHostEx" ).
 */
#define WEX_APPSERVICE_HOST_IF_DECLARED     0x0001
/* register on a threadpool thread and return at once (S_OK when it was queued); hosted must be NULL. An open of
 * this process waits for it (see above). */
#define WEX_APPSERVICE_HOST_ASYNC           0x0002

typedef void (CALLBACK *WEX_APPSERVICE_CLOSED)( void *context, IInspectable *connection, UINT32 status );
typedef HRESULT (WINAPI *PFN_WexAppServiceHostEx)( WEX_APPSERVICE_INCOMING callback, WEX_APPSERVICE_CLOSED closed,
                                                   void *context, UINT32 flags, UINT32 *hosted );

/*
 * WexAppServiceAccept (windows.applicationmodel): connection, one that came to a host's callback, has reached the
 * application: the broker may answer the caller's open (ACCEPT; Success). Once per connection, later calls do
 * nothing; S_FALSE for a connection already accepted or closed, E_INVALIDARG for one that is not a provider's.
 * Windows answers an open once the activation reaches the application, before its handler runs (measured: tens of
 * milliseconds while BackgroundActivated blocks for minutes), and never when the application's App cannot be made.
 * twinapi.appcore accepts right before it raises BackgroundActivated (or when a XAML component tells it, see
 * WexBackgroundActivationDeferAccept); a connection whose callback returned without an accept is accepted then.
 * Get it with GetProcAddress( module, "WexAppServiceAccept" ).
 */
typedef HRESULT (WINAPI *PFN_WexAppServiceAccept)( IInspectable *connection );

/*
 * WexBackgroundActivationDeferAccept and WexBackgroundActivationAccept (twinapi.appcore, for the XAML component): a
 * XAML application gets OnBackgroundActivated only once its App exists, which in a process started for an app service
 * is made from the first activation. After WexBackgroundActivationDeferAccept, twinapi.appcore no longer accepts a
 * connection before it raises BackgroundActivated; the component calls WexBackgroundActivationAccept with the event's
 * arguments once App exists (right before OnBackgroundActivated). An activation the component never accepts is
 * accepted when the BackgroundActivated handlers have returned, unless the process ended first (then the caller's open
 * fails with AppUnavailable, as on Windows when App cannot be made). E_INVALIDARG for arguments that are not
 * twinapi.appcore's. Get them with GetProcAddress.
 */
typedef void (WINAPI *PFN_WexBackgroundActivationDeferAccept)(void);
typedef HRESULT (WINAPI *PFN_WexBackgroundActivationAccept)( IInspectable *args );

/*
 * WexActivateForAppService (twinapi.appcore, for the app-service broker only): start the application aumid
 * (PackageFamilyName!AppId) for an open of one of its package's in-process services, as
 * IApplicationActivationManager::ActivateApplication starts an application (the caller's own token duplicated, the
 * package context from the server's catalog, the dependency PATH), with arguments as its command line and
 * APPSERVICE_BACKGROUND_VARIABLE in its environment. On success *process is a handle to the new process
 * (SYNCHRONIZE | PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION). Inherits no handle of the caller.
 * Get it with GetProcAddress( module, "WexActivateForAppService" ).
 */
typedef HRESULT (WINAPI *PFN_WexActivateForAppService)( const WCHAR *aumid, const WCHAR *arguments, HANDLE *process );

/*
 * WexActivateFullTrust (twinapi.appcore, for the app-service broker only): start the full-trust process of the
 * application aumid for FullTrustProcessLauncher: the executable its catalog record names for the parameter group
 * (group "" for the default; group ids are compared exactly), with the application's package identity and the
 * caller's own token otherwise (no AppContainer), and arguments as its command line after the quoted executable
 * (the broker's "/InvokerPRAID: AppId" and the group's parameters). E_INVALIDARG for an unknown group. On success
 * *process (if not NULL) is a handle to wait on (SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION), or NULL.
 * Get it with GetProcAddress( module, "WexActivateFullTrust" ).
 */
typedef HRESULT (WINAPI *PFN_WexActivateFullTrust)( const WCHAR *aumid, const WCHAR *group, const WCHAR *arguments,
                                                   HANDLE *process );

#endif /* __WINE_WINE_APPSERVICE_HOST_H */

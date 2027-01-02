/*
 * Activations of packaged applications through the app-service broker: the private exports of windows.applicationmodel and
 * twinapi.appcore (WineExplorer docs/uwp/DESIGN_PROTOCOL_ACTIVATION.md; the messages: wine/appservice_broker.h)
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

#ifndef __WINE_WINE_WEX_ACTIVATION_H
#define __WINE_WINE_WEX_ACTIVATION_H

/*
 * windows.applicationmodel, used by twinapi.appcore (GetProcAddress):
 *
 * WexActivationRequest asks the broker to activate the application aumid with text (kind: APPSERVICE_ACTIVATION_PROTOCOL, a link).
 * It returns when the application has taken it, or could not. *pid is the application's process.
 *
 * WexActivationListen: this process, a view application, takes activations from now on; each comes to callback, in their order, on the
 * thread that reads from the broker, so callback must not wait, and is answered with WexActivationDone( id, hr ). With WEX_ACTIVATION_IF_DECLARED only when the application's own catalog
 * record names a protocol (S_FALSE otherwise, and no broker is asked or started), and on a threadpool thread; started must be NULL
 * then. *started: the broker started this process for an activation, which comes to callback at once. After the broker's pipe broke the
 * process listens again by itself.
 */
typedef void (CALLBACK *WEX_ACTIVATION_CALLBACK)( UINT32 id, UINT32 kind, const WCHAR *caller, UINT32 caller_len,
                                                  const WCHAR *text, UINT32 text_len );
#define WEX_ACTIVATION_IF_DECLARED  0x0001

typedef HRESULT (WINAPI *PFN_WexActivationRequest)( const WCHAR *aumid, UINT32 kind, const WCHAR *text, UINT32 text_len,
                                                    DWORD *pid );
typedef HRESULT (WINAPI *PFN_WexActivationListen)( WEX_ACTIVATION_CALLBACK callback, UINT32 flags, BOOL *started );
typedef void (WINAPI *PFN_WexActivationDone)( UINT32 id, HRESULT hr );

/*
 * twinapi.appcore:
 *
 * WexActivateLink opens link with the application aumid, for every caller in the system (ActivateForProtocol; the shell and
 * Windows.System.Launcher later): UWP compatibility on, the link's form (wine/wex_link.h), a caller that is not elevated.
 *
 * WexActivateForActivation (for the app-service broker only): starts the view application aumid as WexActivateForAppService does,
 * with APPSERVICE_ACTIVATION_VARIABLE in its environment and no arguments. E_APPLICATION_NOT_REGISTERED for a full-trust
 * program, as ActivateForFile answers on Windows (measured).
 */
typedef HRESULT (WINAPI *PFN_WexActivateLink)( const WCHAR *aumid, const WCHAR *link, UINT32 len, DWORD *pid );
typedef HRESULT (WINAPI *PFN_WexActivateForActivation)( const WCHAR *aumid, HANDLE *process );

#endif /* __WINE_WINE_WEX_ACTIVATION_H */

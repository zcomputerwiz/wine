/*
 *   Start a control panel applet or open the control panel window
 *
 *   Copyright (C) 1998 by Marcel Baur <mbaur@g26.ethz.ch>
 *   Copyright 2010 Detlef Riekenberg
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

#define WIN32_LEAN_AND_MEAN

#include <stdio.h>
#include <string.h>
#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>


extern void WINAPI Control_RunDLLW(HWND hWnd, HINSTANCE hInst, LPCWSTR cmd, DWORD nCmdShow);

static void launch(LPCWSTR what)
{
  Control_RunDLLW(GetDesktopWindow(), 0, what, SW_SHOW);
  ExitProcess(0);
}

/* The pages of Windows' Settings that programs open ("ms-settings:printers"), and what has them here. */
static const struct { const WCHAR *page, *command; } settings_pages[] =
{
    { L"about", L"sysdm.cpl" },
    { L"appsfeatures", L"appwiz.cpl" },
    { L"bluetooth", L"main.cpl" },
    { L"colors", L"desk.cpl desk,@Appearance" },
    { L"connecteddevices", L"sysdm.cpl,,2" },
    { L"dateandtime", L"timedate.cpl" },
    { L"defaultapps", L"appwiz.cpl,,3" },
    { L"display", L"desk.cpl desk,@Settings" },
    { L"easeofaccess-highcontrast", L"access.cpl,,3" },
    { L"easeofaccess-keyboard", L"access.cpl,,1" },
    { L"easeofaccess-mouse", L"access.cpl,,4" },
    { L"keyboard", L"main.cpl @1" },
    { L"mousetouchpad", L"main.cpl" },
    { L"network", L"ncpa.cpl" },
    { L"network-ethernet", L"ncpa.cpl" },
    { L"network-proxy", L"inetcpl.cpl,,4" },
    { L"network-status", L"ncpa.cpl" },
    { L"network-wifi", L"ncpa.cpl" },
    { L"optionalfeatures", L"appwiz.cpl" },
    { L"personalization", L"desk.cpl" },
    { L"personalization-background", L"desk.cpl desk,@Desktop" },
    { L"personalization-colors", L"desk.cpl desk,@Appearance" },
    { L"powersleep", L"powercfg.cpl" },
    { L"printers", L"printers" },
    { L"regionformatting", L"intl.cpl" },
    { L"regionlanguage", L"intl.cpl" },
    { L"sound", L"mmsys.cpl" },
    { L"themes", L"desk.cpl desk,@Themes" },
    { L"windowsupdate", L"wuaucpl.cpl" },
    { L"yourinfo", L"nusrmgr.cpl" },
};

/* What a ms-settings: address opens: only what the table has, since the address may come from anywhere. Another page gives
 * the Control Panel, as Windows shows the first page of Settings then. NULL: no such address. */
static const WCHAR *settings_command(const WCHAR *address)
{
    size_t i, len;

    if (*address == '"') address++;
    if (wcsnicmp(address, L"ms-settings:", 12)) return NULL;
    address += 12;
    len = wcscspn(address, L"?&/ \"");
    for (i = 0; i < ARRAY_SIZE(settings_pages); i++)
        if (wcslen(settings_pages[i].page) == len && !wcsnicmp(settings_pages[i].page, address, len)) return settings_pages[i].command;
    return L"";
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE hPrev, LPWSTR lpszCmdLine, INT nCmdShow)
{
    const WCHAR *command;

    InitCommonControls();
    if ((command = settings_command(lpszCmdLine))) lpszCmdLine = (WCHAR *)command;

    /* no parameters: the Control Panel folder in Explorer, like Windows */
    if (!*lpszCmdLine) {
        if ((INT_PTR)ShellExecuteW(NULL, L"open", L"explorer.exe",
                                   L"::{20D04FE0-3AEA-1069-A2D8-08002B30309D}\\::{21EC2020-3AEA-1069-A2DD-08002B30309D}",
                                   NULL, SW_SHOWNORMAL) > 32)
            ExitProcess(0);
        launch(lpszCmdLine);   /* without Explorer: Wine's own Control Panel window */
    }

    /* check for optional parameter */
    if (!lstrcmpiW(lpszCmdLine, L"COLOR"))
        launch(L"desk.cpl,,2");
    if (!lstrcmpiW(lpszCmdLine, L"DATE/TIME"))
        launch(L"timedate.cpl");
    if (!lstrcmpiW(lpszCmdLine, L"DESKTOP"))
        launch(L"desk.cpl");
    if (!lstrcmpiW(lpszCmdLine, L"INTERNATIONAL"))
        launch(L"intl.cpl");
    if (!lstrcmpiW(lpszCmdLine, L"KEYBOARD"))
        launch(L"main.cpl @1");
    if (!lstrcmpiW(lpszCmdLine, L"MOUSE"))
        launch(L"main.cpl");
    if (!lstrcmpiW(lpszCmdLine, L"PORTS"))
        launch(L"sysdm.cpl,,1");
    if (!lstrcmpiW(lpszCmdLine, L"PRINTERS") || !lstrcmpiW(lpszCmdLine, L"\"PRINTERS\"") ||
        !lstrcmpiW(lpszCmdLine, L"printers and faxes") || !lstrcmpiW(lpszCmdLine, L"\"printers and faxes\""))
    {
        ShellExecuteW(NULL, L"open", L"explorer.exe", L"::{2227A280-3AEA-1069-A2DE-08002B30309D}", NULL, SW_SHOWNORMAL);
        ExitProcess(0);
    }

    /* try to launch if a .cpl file is given directly */
    launch(lpszCmdLine);
    return 0;
}

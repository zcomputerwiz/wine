/*
 * IDesktopWallpaper: the picture of the desktop (Windows 8 and later)
 *
 * The desktop has one picture for all monitors, which is what "Control Panel\Desktop" and SPI_SETDESKWALLPAPER know, and no slide
 * show. The answers about monitors that do not exist and about the slide show are measured on Windows 11.
 *
 * Copyright 2027 WineExplorer Desktop Environment Project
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

#include <stdarg.h>
#include <stdio.h>

#include "windef.h"
#include "winbase.h"
#include "wingdi.h"
#include "winreg.h"
#include "winuser.h"
#include "shlobj.h"
#include "shobjidl.h"
#include "shlwapi.h"

#include "shell32_main.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(shell);

static const WCHAR desktop_key[] = L"Control Panel\\Desktop";

/* "WallpaperStyle" of each DESKTOP_WALLPAPER_POSITION; "TileWallpaper" is 1 for DWPOS_TILE only */
static const int styles[] = {0, 0, 2, 6, 10, 22};

/* the monitor of this index among those that show a part of the desktop: its name for the programs, and its adapter */
static BOOL find_monitor(UINT index, WCHAR id[128], WCHAR adapter[32])
{
    DISPLAY_DEVICEW device = {sizeof(device)}, monitor = {sizeof(monitor)};
    DWORD i;

    for (i = 0; EnumDisplayDevicesW(NULL, i, &device, 0); i++)
    {
        if (!(device.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP) || (device.StateFlags & DISPLAY_DEVICE_MIRRORING_DRIVER)) continue;
        if (index--) continue;
        if (!EnumDisplayDevicesW(device.DeviceName, 0, &monitor, EDD_GET_DEVICE_INTERFACE_NAME) || !monitor.DeviceID[0])
            lstrcpynW(monitor.DeviceID, device.DeviceName, ARRAY_SIZE(monitor.DeviceID));
        lstrcpynW(id, monitor.DeviceID, 128);
        lstrcpynW(adapter, device.DeviceName, 32);
        return TRUE;
    }
    return FALSE;
}

static HRESULT WINAPI wallpaper_QueryInterface(IDesktopWallpaper *iface, REFIID riid, void **obj)
{
    TRACE("%p, %s, %p.\n", iface, debugstr_guid(riid), obj);

    if (IsEqualIID(riid, &IID_IDesktopWallpaper) || IsEqualIID(riid, &IID_IUnknown))
    {
        *obj = iface;
        return S_OK;
    }
    *obj = NULL;
    WARN("Unsupported interface %s.\n", debugstr_guid(riid));
    return E_NOINTERFACE;
}

static ULONG WINAPI wallpaper_AddRef(IDesktopWallpaper *iface)
{
    return 2;
}

static ULONG WINAPI wallpaper_Release(IDesktopWallpaper *iface)
{
    return 1;
}

static HRESULT apply(const WCHAR *path)
{
    if (SystemParametersInfoW(SPI_SETDESKWALLPAPER, 0, (void *)path, SPIF_UPDATEINIFILE | SPIF_SENDCHANGE)) return S_OK;
    return HRESULT_FROM_WIN32(GetLastError());
}

/* ponytail: one picture for all monitors; a name for each needs the desktop to draw them one by one */
static HRESULT WINAPI wallpaper_SetWallpaper(IDesktopWallpaper *iface, const WCHAR *monitor, const WCHAR *path)
{
    WCHAR full[MAX_PATH];
    DWORD len;

    TRACE("%p, %s, %s.\n", iface, debugstr_w(monitor), debugstr_w(path));

    if (!path) return E_INVALIDARG;
    if (!*path) return apply(L"");
    len = GetFullPathNameW(path, ARRAY_SIZE(full), full, NULL);
    if (!len || len >= ARRAY_SIZE(full)) return HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE);
    if (GetFileAttributesW(full) == INVALID_FILE_ATTRIBUTES) return HRESULT_FROM_WIN32(GetLastError());
    return apply(full);
}

static HRESULT get_path(WCHAR path[MAX_PATH])
{
    /* the registry, not SPI_GETDESKWALLPAPER: that keeps this process's value when another process sets it */
    DWORD size = MAX_PATH * sizeof(WCHAR);

    if (RegGetValueW(HKEY_CURRENT_USER, desktop_key, L"Wallpaper", RRF_RT_REG_SZ, NULL, path, &size)) path[0] = 0;
    return S_OK;
}

static HRESULT WINAPI wallpaper_GetWallpaper(IDesktopWallpaper *iface, const WCHAR *monitor, WCHAR **path)
{
    WCHAR buffer[MAX_PATH];

    TRACE("%p, %s, %p.\n", iface, debugstr_w(monitor), path);

    if (!path) return E_POINTER;
    get_path(buffer);
    return SHStrDupW(buffer, path);
}

static HRESULT WINAPI wallpaper_GetMonitorDevicePathAt(IDesktopWallpaper *iface, UINT index, WCHAR **path)
{
    WCHAR id[128], adapter[32];

    TRACE("%p, %u, %p.\n", iface, index, path);

    if (!path) return E_POINTER;
    *path = NULL;
    return find_monitor(index, id, adapter) ? SHStrDupW(id, path) : E_FAIL;
}

static HRESULT WINAPI wallpaper_GetMonitorDevicePathCount(IDesktopWallpaper *iface, UINT *count)
{
    WCHAR id[128], adapter[32];

    TRACE("%p, %p.\n", iface, count);

    if (!count) return E_POINTER;
    for (*count = 0; find_monitor(*count, id, adapter); (*count)++) ;
    return S_OK;
}

static HRESULT WINAPI wallpaper_GetMonitorRECT(IDesktopWallpaper *iface, const WCHAR *monitor, RECT *rect)
{
    DEVMODEW mode = {.dmSize = sizeof(mode)};
    WCHAR id[128], adapter[32];
    UINT i;

    TRACE("%p, %s, %p.\n", iface, debugstr_w(monitor), rect);

    if (!monitor || !rect) return HRESULT_FROM_WIN32(RPC_X_NULL_REF_POINTER);
    for (i = 0; find_monitor(i, id, adapter); i++)
    {
        if (wcsicmp(id, monitor)) continue;
        if (!EnumDisplaySettingsExW(adapter, ENUM_CURRENT_SETTINGS, &mode, 0)) return E_FAIL;
        SetRect(rect, mode.dmPosition.x, mode.dmPosition.y, mode.dmPosition.x + mode.dmPelsWidth, mode.dmPosition.y + mode.dmPelsHeight);
        return S_OK;
    }
    return E_INVALIDARG;
}

static HRESULT WINAPI wallpaper_SetBackgroundColor(IDesktopWallpaper *iface, COLORREF color)
{
    int element = COLOR_BACKGROUND;
    WCHAR text[16];

    TRACE("%p, %#lx.\n", iface, color);

    if (!SetSysColors(1, &element, &color)) return HRESULT_FROM_WIN32(GetLastError());
    swprintf(text, ARRAY_SIZE(text), L"%u %u %u", GetRValue(color), GetGValue(color), GetBValue(color));
    return HRESULT_FROM_WIN32(RegSetKeyValueW(HKEY_CURRENT_USER, L"Control Panel\\Colors", L"Background", REG_SZ, text,
                                              (wcslen(text) + 1) * sizeof(WCHAR)));
}

static HRESULT WINAPI wallpaper_GetBackgroundColor(IDesktopWallpaper *iface, COLORREF *color)
{
    TRACE("%p, %p.\n", iface, color);

    if (!color) return E_POINTER;
    *color = GetSysColor(COLOR_BACKGROUND);
    return S_OK;
}

static HRESULT WINAPI wallpaper_SetPosition(IDesktopWallpaper *iface, DESKTOP_WALLPAPER_POSITION position)
{
    WCHAR text[16], path[MAX_PATH];
    LSTATUS ret;

    TRACE("%p, %d.\n", iface, position);

    if ((UINT)position >= ARRAY_SIZE(styles)) return E_INVALIDARG;
    swprintf(text, ARRAY_SIZE(text), L"%d", styles[position]);
    if ((ret = RegSetKeyValueW(HKEY_CURRENT_USER, desktop_key, L"WallpaperStyle", REG_SZ, text, (wcslen(text) + 1) * sizeof(WCHAR))) ||
        (ret = RegSetKeyValueW(HKEY_CURRENT_USER, desktop_key, L"TileWallpaper", REG_SZ, position == DWPOS_TILE ? L"1" : L"0", 2 * sizeof(WCHAR))))
        return HRESULT_FROM_WIN32(ret);
    get_path(path);
    return apply(path);
}

static HRESULT WINAPI wallpaper_GetPosition(IDesktopWallpaper *iface, DESKTOP_WALLPAPER_POSITION *position)
{
    WCHAR text[16];
    DWORD size;
    int i, style = 0;

    TRACE("%p, %p.\n", iface, position);

    if (!position) return E_POINTER;
    *position = DWPOS_TILE;
    size = sizeof(text);
    if (!RegGetValueW(HKEY_CURRENT_USER, desktop_key, L"TileWallpaper", RRF_RT_REG_SZ, NULL, text, &size) && wcstol(text, NULL, 10)) return S_OK;
    size = sizeof(text);
    if (!RegGetValueW(HKEY_CURRENT_USER, desktop_key, L"WallpaperStyle", RRF_RT_REG_SZ, NULL, text, &size)) style = wcstol(text, NULL, 10);
    *position = DWPOS_CENTER;
    for (i = DWPOS_STRETCH; i < ARRAY_SIZE(styles); i++) if (styles[i] == style) *position = i;
    return S_OK;
}

static HRESULT WINAPI wallpaper_SetSlideshow(IDesktopWallpaper *iface, IShellItemArray *items)
{
    FIXME("%p, %p: no slide show.\n", iface, items);
    return E_NOTIMPL;
}

static HRESULT WINAPI wallpaper_GetSlideshow(IDesktopWallpaper *iface, IShellItemArray **items)
{
    TRACE("%p, %p.\n", iface, items);

    if (!items) return E_POINTER;
    *items = NULL;
    return S_FALSE;
}

static HRESULT WINAPI wallpaper_SetSlideshowOptions(IDesktopWallpaper *iface, DESKTOP_SLIDESHOW_OPTIONS options, UINT tick)
{
    FIXME("%p, %#x, %u: no slide show.\n", iface, options, tick);
    return S_OK;
}

static HRESULT WINAPI wallpaper_GetSlideshowOptions(IDesktopWallpaper *iface, DESKTOP_SLIDESHOW_OPTIONS *options, UINT *tick)
{
    TRACE("%p, %p, %p.\n", iface, options, tick);

    if (!options || !tick) return E_POINTER;
    *options = 0;
    *tick = 30 * 60 * 1000;
    return S_OK;
}

static HRESULT WINAPI wallpaper_AdvanceSlideshow(IDesktopWallpaper *iface, const WCHAR *monitor, DESKTOP_SLIDESHOW_DIRECTION direction)
{
    TRACE("%p, %s, %d.\n", iface, debugstr_w(monitor), direction);
    return S_FALSE;
}

static HRESULT WINAPI wallpaper_GetStatus(IDesktopWallpaper *iface, DESKTOP_SLIDESHOW_STATE *state)
{
    TRACE("%p, %p.\n", iface, state);

    if (!state) return E_POINTER;
    *state = DSS_ENABLED;
    return S_OK;
}

static HRESULT WINAPI wallpaper_Enable(IDesktopWallpaper *iface, BOOL enable)
{
    FIXME("%p, %d.\n", iface, enable);
    return enable ? S_OK : E_NOTIMPL;
}

static const IDesktopWallpaperVtbl wallpaper_vtbl =
{
    wallpaper_QueryInterface,
    wallpaper_AddRef,
    wallpaper_Release,
    wallpaper_SetWallpaper,
    wallpaper_GetWallpaper,
    wallpaper_GetMonitorDevicePathAt,
    wallpaper_GetMonitorDevicePathCount,
    wallpaper_GetMonitorRECT,
    wallpaper_SetBackgroundColor,
    wallpaper_GetBackgroundColor,
    wallpaper_SetPosition,
    wallpaper_GetPosition,
    wallpaper_SetSlideshow,
    wallpaper_GetSlideshow,
    wallpaper_SetSlideshowOptions,
    wallpaper_GetSlideshowOptions,
    wallpaper_AdvanceSlideshow,
    wallpaper_GetStatus,
    wallpaper_Enable,
};

HRESULT WINAPI DesktopWallpaper_Constructor(IUnknown *outer, REFIID riid, void **obj)
{
    static IDesktopWallpaper object = { &wallpaper_vtbl };

    TRACE("%p, %s, %p.\n", outer, debugstr_guid(riid), obj);

    if (outer) return CLASS_E_NOAGGREGATION;
    return IDesktopWallpaper_QueryInterface(&object, riid, obj);
}

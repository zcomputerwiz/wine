/*
 * OpenWith: the system's "Open With" window, for a file ("openwith.exe FILE") and for programs that ask by COM
 *
 * A program of Windows 8 and later may not make itself the default for a type of file. It asks for the system's window, where the
 * user chooses: with the class named in HKLM\Software\Microsoft\Windows\CurrentVersion\OpenWith and the interface IOpenWithLauncher,
 * which Microsoft has not described (Chromium's base/win/default_apps_util.cc and Firefox do).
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

#define COBJMACROS

#include <stdlib.h>
#include <windows.h>
#include <shellapi.h>
#include "initguid.h"
#include <shlobj.h>
#include <shobjidl.h>

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(openwith);

DEFINE_GUID(CLSID_ExecuteUnknown, 0xe44e9428, 0xbdbc, 0x4987, 0xa0, 0x99, 0x40, 0xdc, 0x8f, 0xd2, 0x55, 0xe7);

static DWORD main_thread;
static LONG uses;   /* objects, locks and windows */

static ULONG release_use(void)
{
    ULONG left = InterlockedDecrement(&uses);

    if (!left) PostThreadMessageW(main_thread, WM_QUIT, 0, 0);
    return left;
}

/* a file is opened with the program that is chosen; for a type alone (".pdf") the program becomes its default */
static void show_dialog(const WCHAR *path)
{
    OPENASINFO info = {path, NULL, OAIF_ALLOW_REGISTRATION | OAIF_REGISTER_EXT | OAIF_EXEC};

    if (path[0] == '.' && !wcspbrk(path, L"\\/:")) info.oaifInFlags = OAIF_ALLOW_REGISTRATION | OAIF_REGISTER_EXT | OAIF_FORCE_REGISTRATION;
    SHOpenWithDialog(NULL, &info);
}

static DWORD WINAPI dialog_thread(void *arg)
{
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    show_dialog(arg);
    CoUninitialize();
    free(arg);
    release_use();
    return 0;
}

static HRESULT WINAPI launcher_QueryInterface(IOpenWithLauncher *iface, REFIID riid, void **out)
{
    *out = IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IOpenWithLauncher) ? iface : NULL;
    if (!*out) return E_NOINTERFACE;
    IOpenWithLauncher_AddRef(iface);
    return S_OK;
}

/* there is one launcher, without data */
static ULONG WINAPI launcher_AddRef(IOpenWithLauncher *iface)
{
    return InterlockedIncrement(&uses);
}

static ULONG WINAPI launcher_Release(IOpenWithLauncher *iface)
{
    return release_use();
}

/* returns when the window has been asked for, not when the user has chosen; the flags are not known */
static HRESULT WINAPI launcher_Launch(IOpenWithLauncher *iface, HWND parent, const WCHAR *path, int flags)
{
    HANDLE thread;
    WCHAR *copy;

    TRACE("%p, %s, %#x\n", parent, debugstr_w(path), flags);
    if (!path || !*path) return E_INVALIDARG;
    if (!wcschr(path, '.'))
    {
        FIXME("no window for the protocol %s\n", debugstr_w(path));
        return E_NOTIMPL;
    }
    if (!(copy = wcsdup(path))) return E_OUTOFMEMORY;
    InterlockedIncrement(&uses);
    if (!(thread = CreateThread(NULL, 0, dialog_thread, copy, 0, NULL)))
    {
        free(copy);
        release_use();
        return E_FAIL;
    }
    CloseHandle(thread);
    return S_OK;
}

static const IOpenWithLauncherVtbl launcher_vtbl = {launcher_QueryInterface, launcher_AddRef, launcher_Release, launcher_Launch};
static IOpenWithLauncher launcher = {&launcher_vtbl};

static HRESULT WINAPI factory_QueryInterface(IClassFactory *iface, REFIID riid, void **out)
{
    *out = IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IClassFactory) ? iface : NULL;
    return *out ? S_OK : E_NOINTERFACE;
}

static ULONG WINAPI factory_AddRef(IClassFactory *iface)
{
    return 2;
}

static ULONG WINAPI factory_Release(IClassFactory *iface)
{
    return 1;
}

static HRESULT WINAPI factory_CreateInstance(IClassFactory *iface, IUnknown *outer, REFIID riid, void **out)
{
    *out = NULL;
    if (outer) return CLASS_E_NOAGGREGATION;
    return launcher_QueryInterface(&launcher, riid, out);
}

static HRESULT WINAPI factory_LockServer(IClassFactory *iface, BOOL lock)
{
    if (lock) InterlockedIncrement(&uses);
    else release_use();
    return S_OK;
}

static const IClassFactoryVtbl factory_vtbl =
{
    factory_QueryInterface, factory_AddRef, factory_Release, factory_CreateInstance, factory_LockServer
};
static IClassFactory factory = {&factory_vtbl};

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE previous, WCHAR *cmdline, int show)
{
    WCHAR **argv, path[MAX_PATH];
    DWORD cookie;
    HRESULT hr;
    int argc;
    MSG msg;

    if (!(argv = CommandLineToArgvW(GetCommandLineW(), &argc)) || argc < 2) return 1;
    if (FAILED(hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED))) return 1;
    if (wcsicmp(argv[1], L"-Embedding") && wcsicmp(argv[1], L"/Embedding"))
    {
        if (GetFullPathNameW(argv[1], ARRAY_SIZE(path), path, NULL) < ARRAY_SIZE(path)) show_dialog(path);
    }
    else
    {
        main_thread = GetCurrentThreadId();
        PeekMessageW(&msg, NULL, WM_USER, WM_USER, PM_NOREMOVE);   /* there is a message queue now */
        if (SUCCEEDED(hr = CoRegisterClassObject(&CLSID_ExecuteUnknown, (IUnknown *)&factory, CLSCTX_LOCAL_SERVER, REGCLS_MULTIPLEUSE, &cookie)))
        {
            while (GetMessageW(&msg, NULL, 0, 0) > 0)
            {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            CoRevokeClassObject(cookie);
        }
    }
    CoUninitialize();
    return FAILED(hr);
}

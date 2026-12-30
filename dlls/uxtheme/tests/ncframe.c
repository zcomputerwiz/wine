/*
 * WineExplorer Desktop Environment - ncframe.c
 *
 * Conformance tests for DWM non-client modern frame effects (Phase P10a).
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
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

#include <stdarg.h>

#include "windef.h"
#include "winbase.h"
#include "winternl.h"
#include "wingdi.h"
#include "winuser.h"
#include "winreg.h"
#include "dwmapi.h"
#include "wine/test.h"

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#ifndef DWMWA_BORDER_COLOR
#define DWMWA_BORDER_COLOR 34
#endif
#ifndef DWMWA_CAPTION_COLOR
#define DWMWA_CAPTION_COLOR 35
#endif
#ifndef DWMWA_TEXT_COLOR
#define DWMWA_TEXT_COLOR 36
#endif
#ifndef DWMWA_COLOR_DEFAULT
#define DWMWA_COLOR_DEFAULT 0xFFFFFFFF
#endif
#ifndef DWMWA_COLOR_NONE
#define DWMWA_COLOR_NONE 0xFFFFFFFE
#endif

static HRESULT (WINAPI *pDwmGetWindowAttribute)(HWND, DWORD, PVOID, DWORD);
static HRESULT (WINAPI *pDwmSetWindowAttribute)(HWND, DWORD, LPCVOID, DWORD);

static BOOL init_dwmapi(void)
{
    HMODULE hmod = LoadLibraryA("dwmapi.dll");
    if (!hmod) return FALSE;
    pDwmGetWindowAttribute = (void *)GetProcAddress(hmod, "DwmGetWindowAttribute");
    pDwmSetWindowAttribute = (void *)GetProcAddress(hmod, "DwmSetWindowAttribute");
    return pDwmGetWindowAttribute && pDwmSetWindowAttribute;
}

static BOOL get_gate_status(void)
{
    HKEY hkey;
    DWORD val = 0, size = sizeof(val), type;
    BOOL enabled = FALSE;
    if (RegOpenKeyExA(HKEY_CURRENT_USER, "Software\\WineExplorer\\Shell", 0, KEY_READ, &hkey) == ERROR_SUCCESS)
    {
        if (RegQueryValueExA(hkey, "DwmFrameEffects", NULL, &type, (BYTE *)&val, &size) == ERROR_SUCCESS && type == REG_DWORD)
            enabled = (val != 0);
        RegCloseKey(hkey);
    }
    return enabled;
}

static LRESULT WINAPI test_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    return DefWindowProcA(hwnd, msg, wp, lp);
}

static void register_test_class(void)
{
    WNDCLASSA cls = {0};
    cls.lpfnWndProc = test_wndproc;
    cls.hInstance = GetModuleHandleA(NULL);
    cls.lpszClassName = "NCFrameTestClass";
    cls.hCursor = LoadCursorA(NULL, (LPCSTR)IDC_ARROW);
    RegisterClassA(&cls);
}

static void flush_events(void)
{
    MSG msg;
    int diff = 200;
    DWORD time = GetTickCount() + diff;

    while (diff > 0)
    {
        if (MsgWaitForMultipleObjects(0, NULL, FALSE, 50, QS_ALLINPUT) == WAIT_TIMEOUT) break;
        while (PeekMessageA(&msg, 0, 0, 0, PM_REMOVE)) DispatchMessageA(&msg);
        diff = time - GetTickCount();
    }
}

static void test_gate_off(void)
{
    HWND hwnd;
    RECT rc = {0, 0, 300, 200};
    int cy_frame = GetSystemMetrics(SM_CYFRAME);
    int cx_frame = GetSystemMetrics(SM_CXFRAME);
    int cy_caption = GetSystemMetrics(SM_CYCAPTION);
    LRESULT hit;

    ok(cy_frame > 0, "Expected SM_CYFRAME > 0\n");
    ok(cx_frame > 0, "Expected SM_CXFRAME > 0\n");
    ok(cy_caption > 0, "Expected SM_CYCAPTION > 0\n");

    AdjustWindowRectEx(&rc, WS_OVERLAPPEDWINDOW, FALSE, 0);
    ok(rc.top == -cy_frame - cy_caption, "Expected top = %d, got %ld\n", -cy_frame - cy_caption, rc.top);
    ok(rc.left == -cx_frame, "Expected left = %d, got %ld\n", -cx_frame, rc.left);
    ok(rc.right == 300 + cx_frame, "Expected right = %d, got %ld\n", 300 + cx_frame, rc.right);
    ok(rc.bottom == 200 + cy_frame, "Expected bottom = %d, got %ld\n", 200 + cy_frame, rc.bottom);

    hwnd = CreateWindowExA(0, "NCFrameTestClass", "GateOffTest", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                           100, 100, 400, 300, NULL, NULL, NULL, NULL);
    ok(hwnd != NULL, "Failed to create window\n");
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);
    flush_events();

    hit = SendMessageA(hwnd, WM_NCHITTEST, 0, MAKELPARAM(100 + 50, 100 + cy_frame + cy_caption / 2));
    ok(hit == HTCAPTION, "Expected HTCAPTION with gate off, got %ld\n", (long)hit);

    hit = SendMessageA(hwnd, WM_NCHITTEST, 0, MAKELPARAM(100 + 1, 100 + 1));
    ok(hit == HTTOPLEFT, "Expected HTTOPLEFT with gate off, got %ld\n", (long)hit);

    hit = SendMessageA(hwnd, WM_NCHITTEST, 0, MAKELPARAM(100 + 200, 100 + cy_frame + cy_caption + 50));
    ok(hit == HTCLIENT, "Expected HTCLIENT with gate off, got %ld\n", (long)hit);

    DestroyWindow(hwnd);
}

/* the numbers of Windows 11 at 96 dpi: sizable windows have an invisible band of 7 pixels, buttons 46 wide */
static void test_gate_on_geometry(void)
{
    HWND hwnd;
    RECT btn_bounds = {0}, ext_bounds = {0}, client;
    BOOL old_program = NtCurrentTeb()->Peb->ImageSubSystemMajorVersion < 6;
    int extra = GetSystemMetrics(SM_CYCAPTION) - 23;  /* a user's caption may be higher than Windows 11's */
    HRESULT hr;

    ok(extra >= 0, "Expected a caption of at least 23, got %d\n", 23 + extra);
    hwnd = CreateWindowExA(0, "NCFrameTestClass", "GateOnGeomTest", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                           100, 100, 400, 300, NULL, NULL, NULL, NULL);
    ok(hwnd != NULL, "Failed to create window\n");
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);
    flush_events();

    hr = pDwmGetWindowAttribute(hwnd, DWMWA_CAPTION_BUTTON_BOUNDS, &btn_bounds, sizeof(btn_bounds));
    ok(hr == S_OK, "DwmGetWindowAttribute DWMWA_CAPTION_BUTTON_BOUNDS failed: %08lx\n", hr);
    ok(btn_bounds.top == 0, "Expected btn top == 0, got %ld\n", btn_bounds.top);
    ok(btn_bounds.bottom == 30 + extra, "Expected btn bottom == %d, got %ld\n", 30 + extra, btn_bounds.bottom);
    ok(btn_bounds.right == 393, "Expected btn right == 393, got %ld\n", btn_bounds.right);
    ok(btn_bounds.left == 247, "Expected btn left == 247, got %ld\n", btn_bounds.left);

    hr = pDwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &ext_bounds, sizeof(ext_bounds));
    ok(hr == S_OK, "DwmGetWindowAttribute DWMWA_EXTENDED_FRAME_BOUNDS failed: %08lx\n", hr);
    ok(ext_bounds.left == 107, "Expected ext left == 107, got %ld\n", ext_bounds.left);
    ok(ext_bounds.top == 100, "Expected ext top == 100, got %ld\n", ext_bounds.top);
    ok(ext_bounds.right == 493, "Expected ext right == 493, got %ld\n", ext_bounds.right);
    ok(ext_bounds.bottom == 393, "Expected ext bottom == 393, got %ld\n", ext_bounds.bottom);
    DestroyWindow(hwnd);

    /* without a sizing frame it depends on the subsystem version of the program */
    hwnd = CreateWindowExA(0, "NCFrameTestClass", "Fixed", WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
                           180, 130, 400, 240, NULL, NULL, NULL, NULL);
    ok(hwnd != NULL, "Failed to create window\n");
    flush_events();
    GetClientRect(hwnd, &client);
    MapWindowPoints(hwnd, NULL, (POINT *)&client, 2);
    SetRect(&ext_bounds, old_program ? 183 : 188, (old_program ? 156 : 161) + extra, old_program ? 577 : 572, old_program ? 367 : 362);
    ok(EqualRect(&client, &ext_bounds), "Expected client %s, got %s\n", wine_dbgstr_rect(&ext_bounds), wine_dbgstr_rect(&client));
    hr = pDwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &ext_bounds, sizeof(ext_bounds));
    ok(hr == S_OK, "DwmGetWindowAttribute DWMWA_EXTENDED_FRAME_BOUNDS failed: %08lx\n", hr);
    SetRect(&client, old_program ? 182 : 187, 130, old_program ? 578 : 573, old_program ? 368 : 363);
    ok(EqualRect(&client, &ext_bounds), "Expected bounds %s, got %s\n", wine_dbgstr_rect(&client), wine_dbgstr_rect(&ext_bounds));
    hr = pDwmGetWindowAttribute(hwnd, DWMWA_CAPTION_BUTTON_BOUNDS, &btn_bounds, sizeof(btn_bounds));
    ok(hr == S_OK, "DwmGetWindowAttribute DWMWA_CAPTION_BUTTON_BOUNDS failed: %08lx\n", hr);
    SetRect(&client, old_program ? 349 : 344, 0, old_program ? 398 : 393, (old_program ? 25 : 30) + extra);
    ok(EqualRect(&client, &btn_bounds), "Expected buttons %s, got %s\n", wine_dbgstr_rect(&client), wine_dbgstr_rect(&btn_bounds));

    DestroyWindow(hwnd);
}

static void test_gate_on_hit_test(void)
{
    HWND hwnd;
    LRESULT hit;
    int btn_w = 46, right = 393;
    int top_h = GetSystemMetrics(SM_CYFRAME) + GetSystemMetrics(SM_CYCAPTION);

    hwnd = CreateWindowExA(0, "NCFrameTestClass", "GateOnHitTest", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                           100, 100, 400, 300, NULL, NULL, NULL, NULL);
    ok(hwnd != NULL, "Failed to create window\n");
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);
    flush_events();

    /* Close button: rightmost [393 - 46, 393] */
    hit = SendMessageA(hwnd, WM_NCHITTEST, 0, MAKELPARAM(100 + right - btn_w / 2, 100 + top_h / 2));
    ok(hit == HTCLOSE, "Expected HTCLOSE, got %ld\n", (long)hit);

    /* Max button: [393 - 92, 393 - 46] */
    hit = SendMessageA(hwnd, WM_NCHITTEST, 0, MAKELPARAM(100 + right - btn_w - btn_w / 2, 100 + top_h / 2));
    ok(hit == HTMAXBUTTON, "Expected HTMAXBUTTON, got %ld\n", (long)hit);

    /* Min button: [393 - 138, 393 - 92] */
    hit = SendMessageA(hwnd, WM_NCHITTEST, 0, MAKELPARAM(100 + right - 2 * btn_w - btn_w / 2, 100 + top_h / 2));
    ok(hit == HTMINBUTTON, "Expected HTMINBUTTON, got %ld\n", (long)hit);

    /* Caption */
    hit = SendMessageA(hwnd, WM_NCHITTEST, 0, MAKELPARAM(100 + 50, 100 + top_h / 2));
    ok(hit == HTCAPTION, "Expected HTCAPTION, got %ld\n", (long)hit);

    /* Sizing borders */
    hit = SendMessageA(hwnd, WM_NCHITTEST, 0, MAKELPARAM(100 + 1, 100 + 1));
    ok(hit == HTTOPLEFT, "Expected HTTOPLEFT, got %ld\n", (long)hit);

    hit = SendMessageA(hwnd, WM_NCHITTEST, 0, MAKELPARAM(100 + 200, 100 + 1));
    ok(hit == HTTOP, "Expected HTTOP, got %ld\n", (long)hit);

    hit = SendMessageA(hwnd, WM_NCHITTEST, 0, MAKELPARAM(100 + 200, 100 + 300 - 1));
    ok(hit == HTBOTTOM, "Expected HTBOTTOM, got %ld\n", (long)hit);

    DestroyWindow(hwnd);

    /* Tool window */
    hwnd = CreateWindowExA(WS_EX_TOOLWINDOW, "NCFrameTestClass", "ToolWinTest", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                           100, 100, 400, 300, NULL, NULL, NULL, NULL);
    ok(hwnd != NULL, "Failed to create tool window\n");
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);
    flush_events();

    top_h = GetSystemMetrics(SM_CYFRAME) + GetSystemMetrics(SM_CYSMCAPTION);

    /* Tool window close button */
    hit = SendMessageA(hwnd, WM_NCHITTEST, 0, MAKELPARAM(100 + right - btn_w / 2, 100 + top_h / 2));
    ok(hit == HTCLOSE, "Expected HTCLOSE for tool window, got %ld\n", (long)hit);

    /* Position where max button would be is caption in tool window */
    hit = SendMessageA(hwnd, WM_NCHITTEST, 0, MAKELPARAM(100 + right - 2 * btn_w, 100 + top_h / 2));
    ok(hit == HTCAPTION, "Expected HTCAPTION for tool window max slot, got %ld\n", (long)hit);

    DestroyWindow(hwnd);
}

static void test_dark_mode_and_caption_color(void)
{
    HWND hwnd;
    HDC hdc;
    RECT rect;
    HRESULT hr;
    COLORREF col, pixel;
    BOOL dark;

    hwnd = CreateWindowExA(0, "NCFrameTestClass", "", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                           100, 100, 400, 300, NULL, NULL, NULL, NULL);
    ok(hwnd != NULL, "Failed to create visible window\n");

    SetForegroundWindow(hwnd);
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);
    flush_events();

    /* 1. Set explicit red caption color */
    col = RGB(255, 0, 0);
    hr = pDwmSetWindowAttribute(hwnd, DWMWA_CAPTION_COLOR, &col, sizeof(col));
    ok(hr == S_OK, "DwmSetWindowAttribute DWMWA_CAPTION_COLOR failed: %08lx\n", hr);

    SendMessageA(hwnd, WM_NCPAINT, 1, 0);
    RedrawWindow(hwnd, NULL, NULL, RDW_FRAME | RDW_INVALIDATE | RDW_UPDATENOW);
    UpdateWindow(hwnd);
    flush_events();

    /* A window DC can contain caption pixels outside the presented surface. */
    ok(GetWindowRect(hwnd, &rect), "GetWindowRect failed\n");
    hdc = GetDC(NULL);
    ok(hdc != NULL, "GetDC(NULL) failed\n");
    pixel = GetPixel(hdc, rect.left + 150, rect.top + 10);
    ReleaseDC(NULL, hdc);
    trace("Red caption test: screen pixel at caption (150,10) = %08lx (R=%d G=%d B=%d)\n",
          pixel, GetRValue(pixel), GetGValue(pixel), GetBValue(pixel));
    ok(pixel == RGB(255, 0, 0), "Expected red caption RGB(255,0,0), got %08lx\n", pixel);

    /* 2. Reset caption color to default and enable dark mode */
    col = DWMWA_COLOR_DEFAULT;
    pDwmSetWindowAttribute(hwnd, DWMWA_CAPTION_COLOR, &col, sizeof(col));

    dark = TRUE;
    hr = pDwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    ok(hr == S_OK, "DwmSetWindowAttribute DWMWA_USE_IMMERSIVE_DARK_MODE failed: %08lx\n", hr);

    SendMessageA(hwnd, WM_NCPAINT, 1, 0);
    RedrawWindow(hwnd, NULL, NULL, RDW_FRAME | RDW_INVALIDATE | RDW_UPDATENOW);
    UpdateWindow(hwnd);
    flush_events();

    ok(GetWindowRect(hwnd, &rect), "GetWindowRect failed\n");
    hdc = GetDC(NULL);
    ok(hdc != NULL, "GetDC(NULL) failed\n");
    pixel = GetPixel(hdc, rect.left + 150, rect.top + 10);
    ReleaseDC(NULL, hdc);
    trace("Dark mode test: screen pixel at caption (150,10) = %08lx (R=%d G=%d B=%d)\n",
          pixel, GetRValue(pixel), GetGValue(pixel), GetBValue(pixel));
    ok(pixel != CLR_INVALID && GetRValue(pixel) < 100 && GetGValue(pixel) < 100 && GetBValue(pixel) < 100,
       "Expected dark caption pixel (RGB < 100), got %08lx (R=%d G=%d B=%d)\n",
       pixel, GetRValue(pixel), GetGValue(pixel), GetBValue(pixel));

    DestroyWindow(hwnd);
}

/* BNPAD-33: a window that loses its caption must lose the frame region the theme gave it; an application's own
 * region stays. Windows shapes no frame with a window region, so there the test has nothing to check and skips. */
static void test_caption_removed_drops_theme_region(void)
{
    HRGN region = CreateRectRgn(0, 0, 0, 0), app;
    HWND hwnd;
    int type;

    hwnd = CreateWindowExA(0, "NCFrameTestClass", "region", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                           50, 50, 400, 300, NULL, NULL, NULL, NULL);
    ok(hwnd != NULL, "CreateWindowEx failed: %lu\n", GetLastError());
    RedrawWindow(hwnd, NULL, NULL, RDW_FRAME | RDW_INVALIDATE | RDW_UPDATENOW);
    flush_events();
    if (GetWindowRgn(hwnd, region) == ERROR)
    {
        skip("the theme gives this frame no window region\n");
        DestroyWindow(hwnd);
        DeleteObject(region);
        return;
    }

    SetWindowLongA(hwnd, GWL_STYLE, (GetWindowLongA(hwnd, GWL_STYLE) & ~WS_OVERLAPPEDWINDOW) | WS_POPUP);
    SetWindowPos(hwnd, NULL, 0, 0, 640, 480, SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    flush_events();
    type = GetWindowRgn(hwnd, region);
    ok(type == ERROR, "the theme's frame region stayed after the caption went (type %d)\n", type);

    /* back to a caption: the theme shapes the frame again */
    SetWindowLongA(hwnd, GWL_STYLE, (GetWindowLongA(hwnd, GWL_STYLE) & ~WS_POPUP) | WS_OVERLAPPEDWINDOW);
    SetWindowPos(hwnd, NULL, 0, 0, 0, 0, SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE | SWP_FRAMECHANGED);
    RedrawWindow(hwnd, NULL, NULL, RDW_FRAME | RDW_INVALIDATE | RDW_UPDATENOW);
    flush_events();
    type = GetWindowRgn(hwnd, region);
    ok(type != ERROR, "no frame region after the caption came back\n");

    /* an application's region survives losing the caption */
    app = CreateRectRgn(0, 0, 100, 100);
    ok(SetWindowRgn(hwnd, app, TRUE), "SetWindowRgn failed\n");
    SetWindowLongA(hwnd, GWL_STYLE, (GetWindowLongA(hwnd, GWL_STYLE) & ~WS_OVERLAPPEDWINDOW) | WS_POPUP);
    SetWindowPos(hwnd, NULL, 0, 0, 0, 0, SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE | SWP_FRAMECHANGED);
    flush_events();
    type = GetWindowRgn(hwnd, region);
    ok(type == SIMPLEREGION, "the application's region went with the caption (type %d)\n", type);

    DestroyWindow(hwnd);
    DeleteObject(region);
}

static LRESULT WINAPI own_caption_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_NCCALCSIZE && wp)
    {
        /* the caption goes, the other three edges stay */
        RECT *rect = &((NCCALCSIZE_PARAMS *)lp)->rgrc[0];
        int frame = GetSystemMetrics(SM_CXFRAME);

        rect->left += frame;
        rect->right -= frame;
        rect->bottom -= frame;
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

/* BGFX-19: a theme with frames of its own does not draw them round a window whose program has taken the caption */
static void test_own_caption(void)
{
    WNDCLASSA cls = {.lpfnWndProc = own_caption_wndproc, .hInstance = GetModuleHandleA(NULL), .lpszClassName = "NCFrameOwnCaption",
                     .hbrBackground = GetStockObject(WHITE_BRUSH)};
    HRGN region = CreateRectRgn(0, 0, 0, 0);
    COLORREF left, right, bottom;
    HWND hwnd;
    HDC hdc;

    if (strcmp(winetest_platform, "wine") || !IsThemeActive() || get_gate_status())
    {
        skip("no theme that draws frames\n");
        DeleteObject(region);
        return;
    }
    RegisterClassA(&cls);
    hwnd = CreateWindowExA(WS_EX_TOPMOST, "NCFrameOwnCaption", "own", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 50, 50, 400, 300,
                           NULL, NULL, NULL, NULL);
    ok(hwnd != NULL, "CreateWindowEx failed: %lu\n", GetLastError());
    flush_events();
    /* the caption goes only now, as WM_NCCALCSIZE has no parameters while a window is made */
    SetWindowPos(hwnd, NULL, 0, 0, 0, 0, SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE | SWP_FRAMECHANGED);
    RedrawWindow(hwnd, NULL, NULL, RDW_FRAME | RDW_INVALIDATE | RDW_UPDATENOW);
    flush_events();
    ok(GetWindowRgn(hwnd, region) == ERROR, "the theme shaped the window\n");
    hdc = GetWindowDC(hwnd);
    left = GetPixel(hdc, 2, 150);
    right = GetPixel(hdc, 397, 150);
    bottom = GetPixel(hdc, 200, 297);
    ReleaseDC(hwnd, hdc);
    ok(left == RGB(243, 243, 243) && right == left && bottom == left, "got %06lx, %06lx, %06lx\n", left, right, bottom);
    DestroyWindow(hwnd);
    UnregisterClassA("NCFrameOwnCaption", GetModuleHandleA(NULL));
    DeleteObject(region);
}

/* BGFX-18: a frame (shadow, border) only for a caption, a sizing border, or a window that asks */
static void test_popup_frame(void)
{
    static const struct { DWORD style; BOOL policy, frame; } tests[] =
    {
        {WS_POPUP, FALSE, FALSE},
        {WS_POPUP, TRUE, TRUE},
        {WS_POPUP | WS_THICKFRAME, FALSE, TRUE},
        {WS_POPUP | WS_CAPTION, FALSE, TRUE},
    };
    HRESULT (WINAPI *pDwmExtendFrameIntoClientArea)(HWND, const MARGINS *);
    MARGINS sheet = {-1, -1, -1, -1};
    unsigned int i;

    pDwmExtendFrameIntoClientArea = (void *)GetProcAddress(GetModuleHandleA("dwmapi.dll"), "DwmExtendFrameIntoClientArea");
    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        HWND hwnd = CreateWindowExA(0, "NCFrameTestClass", "popup", tests[i].style, 50, 50, 200, 100, NULL, NULL, NULL, NULL);
        DWORD policy = DWMNCRP_ENABLED;

        pDwmExtendFrameIntoClientArea(hwnd, &sheet);
        if (!GetPropA(hwnd, "__wine_dwm_alpha"))
        {
            skip("no glass\n");
            DestroyWindow(hwnd);
            return;
        }
        if (tests[i].policy) pDwmSetWindowAttribute(hwnd, DWMWA_NCRENDERING_POLICY, &policy, sizeof(policy));
        ok(!GetPropA(hwnd, "__wine_dwm_frame") == !tests[i].frame, "%u: frame %p\n", i, GetPropA(hwnd, "__wine_dwm_frame"));
        DestroyWindow(hwnd);
    }
}

START_TEST(ncframe)
{
    if (!init_dwmapi())
    {
        skip("dwmapi.dll functions not available\n");
        return;
    }

    register_test_class();
    test_caption_removed_drops_theme_region();
    test_own_caption();

    if (!get_gate_status())
    {
        test_gate_off();
        skip("DwmFrameEffects is disabled: skipping modern NC tests\n");
        return;
    }

    test_gate_on_geometry();
    test_gate_on_hit_test();
    test_dark_mode_and_caption_color();
    test_popup_frame();
}

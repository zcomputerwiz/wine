/* Private Wine composition / GDI coordination. Not a security boundary.
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
#ifndef __WINE_DCOMP_UNDERLAY_H
#define __WINE_DCOMP_UNDERLAY_H

static const WCHAR wine_dcomp_underlay_topW[] =
        {'_','_','w','i','n','e','_','d','c','o','m','p','_','u','n','d','e','r','l','a','y','_','t','o','p',0};
static const WCHAR wine_dcomp_underlay_bottomW[] =
        {'_','_','w','i','n','e','_','d','c','o','m','p','_','u','n','d','e','r','l','a','y','_','b','o','t','t','o','m',0};
/* Window-owned surface policy survives target recreation and dies with HWND. */
static const WCHAR wine_dcomp_underlayW[] =
        {'_','_','w','i','n','e','_','d','c','o','m','p','_','u','n','d','e','r','l','a','y',0};
#define WINE_DCOMP_UNDERLAY_TOP_PROP wine_dcomp_underlay_topW
#define WINE_DCOMP_UNDERLAY_BOTTOM_PROP wine_dcomp_underlay_bottomW
#define WINE_DCOMP_UNDERLAY_PROP wine_dcomp_underlayW
static const WCHAR wine_dcomp_repaint_sinkW[] =
        {'_','_','w','i','n','e','_','d','c','o','m','p','_','r','e','p','a','i','n','t','_','s','i','n','k',0};
#define WINE_DCOMP_REPAINT_SINK_PROP wine_dcomp_repaint_sinkW
#define WM_WINE_DCOMP_REPAINT (WM_USER + 0x103)
/* The repaint sink above is a target's: WM_WINE_DCOMP_REPAINT asks it for that target's picture. A top-level window with
 * targets in it, or a target itself, names a receiver besides, a window of dxgi that lives as long as its process: each
 * flush of the window's surface sends it WM_WINE_DCOMP_REPAINT with the top-level window in wparam (or with a target whose
 * composition is all that was flushed, and lparam 1: only the targets in that one), and it looks up the targets that are there then, those of other processes too. So nothing has to be handed on when a target is made or
 * goes; SetParent gives it to a new top-level window. The property stays until the window goes. When the receiver's
 * process has ended, the flush names a sink that is left: every sink can be the receiver. */
static const WCHAR wine_dcomp_repaint_receiverW[] =
        {'_','_','w','i','n','e','_','d','c','o','m','p','_','r','e','p','a','i','n','t','_','r','e','c','e','i','v','e','r',0};
#define WINE_DCOMP_REPAINT_RECEIVER_PROP wine_dcomp_repaint_receiverW
/* Set by dcomp, with an empty window region, on a top-level glass sheet that wined3d shapes from its target's alpha
 * (no DwmAlpha): on Windows such a window shows nothing before its first composed frame. wined3d replaces the region
 * with the first shape (or removes it if the window is not shaped after all) and removes the prop. */
static const WCHAR wine_dcomp_unshapedW[] =
        {'_','_','w','i','n','e','_','d','c','o','m','p','_','u','n','s','h','a','p','e','d',0};
#define WINE_DCOMP_UNSHAPED_PROP wine_dcomp_unshapedW
/* Set by wined3d on a window whose composition is presented through GDI (a top-level target with per-pixel alpha,
 * DwmAlpha), removed when it is presented another way. Its offscreen client surface, if it has one, was never rendered
 * to: copying it to the window (win32u PresentClientSurfaces) would erase the GDI content, so the repaint draws the
 * retained frames again instead (BNPAD-31). */
static const WCHAR wine_dcomp_gdi_presentW[] =
        {'_','_','w','i','n','e','_','d','c','o','m','p','_','g','d','i','_','p','r','e','s','e','n','t',0};
#define WINE_DCOMP_GDI_PRESENT_PROP wine_dcomp_gdi_presentW

/* The composition input sink (NtCreateCompositionInputSink) whose visual a window's target shows: dcomp sets it at Commit on the
 * window of its own process and removes it when no such visual is shown; win32u diverts that window's mouse input to the sink's
 * delegate (DelegateInput). The value is the sink handle; it dies with the window. */
static const WCHAR wine_dcomp_input_sinkW[] =
        {'_','_','w','i','n','e','_','d','c','o','m','p','_','i','n','p','u','t','_','s','i','n','k',0};
#define WINE_DCOMP_INPUT_SINK_PROP wine_dcomp_input_sinkW

/* A system backdrop (DWMWA_SYSTEMBACKDROP_TYPE, DWMWA_MICA_EFFECT) in a window's extended frame where nothing composes
 * alpha: dwmapi publishes the backdrop colour (0x01000000 | COLORREF) and the app's margins (each + 0x10000, -1 for a
 * sheet), and win32u's window surface flush shows the colour where GDI left black inside them, which is what DWM shows
 * through GDI's zero alpha. With DwmAlpha and no materials (nothing draws a material behind the transparent frame)
 * the colour is published as 0x03000000 | COLORREF and the fill is opaque (BINT-19). A COLORREF is 0x00BBGGRR: its
 * bits 24 to 31 are zero, so the flags in them (0x01000000 set, 0x02000000 opaque) cannot collide with a colour. */
static const WCHAR wine_dwm_backdropW[] =
        {'_','_','w','i','n','e','_','d','w','m','_','b','a','c','k','d','r','o','p',0};
static const WCHAR wine_dwm_backdrop_leftW[] =
        {'_','_','w','i','n','e','_','d','w','m','_','b','a','c','k','d','r','o','p','_','l','e','f','t',0};
static const WCHAR wine_dwm_backdrop_rightW[] =
        {'_','_','w','i','n','e','_','d','w','m','_','b','a','c','k','d','r','o','p','_','r','i','g','h','t',0};
static const WCHAR wine_dwm_backdrop_topW[] =
        {'_','_','w','i','n','e','_','d','w','m','_','b','a','c','k','d','r','o','p','_','t','o','p',0};
static const WCHAR wine_dwm_backdrop_bottomW[] =
        {'_','_','w','i','n','e','_','d','w','m','_','b','a','c','k','d','r','o','p','_','b','o','t','t','o','m',0};
static const WCHAR wine_dwm_alphaW[] =
        {'_','_','w','i','n','e','_','d','w','m','_','a','l','p','h','a',0};
#define WINE_DWM_ALPHA_PROP wine_dwm_alphaW     /* the window's own pixels have alpha (dwmapi) */
static const WCHAR wine_dwm_sheetW[] =
        {'_','_','w','i','n','e','_','d','w','m','_','s','h','e','e','t',0};
#define WINE_DWM_SHEET_PROP wine_dwm_sheetW     /* the whole client area is glass (dwmapi, a negative margin) */
#define WINE_DWM_BACKDROP_PROP wine_dwm_backdropW
#define WINE_DWM_BACKDROP_LEFT_PROP wine_dwm_backdrop_leftW
#define WINE_DWM_BACKDROP_RIGHT_PROP wine_dwm_backdrop_rightW
#define WINE_DWM_BACKDROP_TOP_PROP wine_dwm_backdrop_topW
#define WINE_DWM_BACKDROP_BOTTOM_PROP wine_dwm_backdrop_bottomW

/* Set by the display driver on a DirectComposition target whose client surface keeps its alpha on the way to the
 * compositor: wined3d hands the premultiplied frame on instead of shaping the window from it. The value: 1 as long as
 * the top-level window has DwmAlpha (X11, where that window has to have alpha too), 2 whatever the top-level window is
 * (Wayland: the surface itself is blended). */
static const WCHAR wine_dcomp_argbW[] =
        {'_','_','w','i','n','e','_','d','c','o','m','p','_','a','r','g','b',0};
#define WINE_DCOMP_ARGB_PROP wine_dcomp_argbW

#ifdef WINE_UNIX_LIB
/* For the display drivers: a DirectComposition target (it has dxgi's repaint sink) that is a child of a glass window
 * (DwmAlpha). Its frame has alpha that only the compositor can blend. composited: there always is one (Wayland), so
 * the child of a sheet of glass keeps its alpha without DwmAlpha as well. A top-level target is a glass window itself: it has to be
 * a sheet of glass without a redirection bitmap, because only then its own surface below the frame is clear
 * (window_surface_create). */
static inline BOOL dcomp_target_wants_argb( HWND hwnd, BOOL composited )
{
    const DWORD layered = WS_EX_LAYERED | WS_EX_NOREDIRECTIONBITMAP;
    HWND root = NtUserGetAncestor( hwnd, GA_ROOT );
    BOOL alpha, sheet;

    if (!root || !NtUserGetProp( hwnd, WINE_DCOMP_REPAINT_SINK_PROP )) return FALSE;
    alpha = !!NtUserGetProp( root, WINE_DWM_ALPHA_PROP );
    if (root != hwnd && alpha) return TRUE;
    sheet = !!NtUserGetProp( root, WINE_DWM_SHEET_PROP );
    /* another process's window may be below a layered child without a redirection bitmap (Microsoft Teams' title bar over its page) */
    if (root != hwnd) return composited && (sheet || (NtUserGetWindowLongW( hwnd, GWL_EXSTYLE ) & layered) == layered);
    return alpha && sheet && (NtUserGetWindowLongW( hwnd, GWL_EXSTYLE ) & WS_EX_NOREDIRECTIONBITMAP);
}
#endif

/* A device context flag (GetDCEx) private to the composition's own users (wined3d's GDI presentation of a swap chain
 * or a DirectComposition target). The application device contexts of a window whose top-level has no redirection
 * bitmap (WS_EX_NOREDIRECTIONBITMAP) have no surface, as on Windows: what is drawn into them is dropped (WineExplorer
 * BINT-14). A device context with this flag keeps the window's surface, where the composition draws. Not defined by
 * Windows' headers or by winuser.h; a caller outside the composition that passes it gets only what it got before. */
#define DCX_WINE_COMPOSITION 0x08000000

#endif

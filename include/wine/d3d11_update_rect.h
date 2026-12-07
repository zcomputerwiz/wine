/* Private data of a Direct3D 11 texture shared by d3d11, d2d1 and dcomp. Not a security boundary.
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
#ifndef __WINE_D3D11_UPDATE_RECT_H
#define __WINE_D3D11_UPDATE_RECT_H

/* A RECT that Direct2D drawing on the texture is confined to (d2d1 adds it to its scissor rectangle). On Windows such an
 * update is confined by the texture's owner: slot 6 of d3d11's private compositor interface (until slot 7), and a
 * DirectComposition surface between BeginDraw and EndDraw (measured: tests/uwp/alpc/d3d11-m6-probe.cpp and
 * tests/uwp/alpc/dcomp-clear-probe.cpp of WineExplorer). Setters: dlls/d3d11/device.c, dlls/dcomp/device.c; reader:
 * dlls/d2d1/device.c. One owner per texture: a texture's rectangle is set by one of them only (XAML's atlas textures through
 * slot 6, a surface's own texture through dcomp); if both set it, the last writer wins. */
static const GUID wine_d3d11_update_rect = {0x7a0c5d3e, 0x51b2, 0x4f0a, {0x9c, 0x6e, 0x2b, 0x1d, 0x8f, 0x43, 0xa7, 0x65}};

#endif

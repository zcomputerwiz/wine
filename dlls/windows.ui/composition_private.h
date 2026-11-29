/* Private interfaces of the system compositor that the Windows App SDK uses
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

#ifndef __WINE_WINDOWS_UI_COMPOSITION_PRIVATE_H
#define __WINE_WINDOWS_UI_COMPOSITION_PRIVATE_H

/*
 * Names are Wine's own. What is known of these interfaces was measured at the interface boundary only
 * (tests/uwp/alpc/compositor-target-probe.cpp of WineExplorer, Windows 10 19045 and Windows 11 26300):
 *
 * IWineCompositorSharedTargetFactory {4ba72ec1-8968-4103-9111-0d70575add0f}: served by the compositor of Windows 10 (listed
 * by its GetIids), refused by that of Windows 11. The Windows App SDK's own FrameworkUdk asks for it when the system has no
 * FrameworkUdk (Windows 10, and Wine). Slot 8 takes a DirectComposition shared visual handle and an out pointer and hands out
 * a target; for a window or a composition surface handle Windows 10 fail-fasts. Slots 6 and 7 are not known.
 *
 * IWineCompositorSharedTarget {dba1813c-60c5-4a42-a4d2-3380cddce8a1}: the interface of the pointer that slot 8 hands out (the
 * same on Windows 11, from slot 9 of another interface), an IUnknown; slot 4 takes the root visual (a sprite visual or NULL,
 * S_OK). The object also answers ICompositionTarget, ICompositionObject and IClosable. Slot 3 is not known.
 */

static const GUID IID_IWineCompositorSharedTargetFactory =
    { 0x4ba72ec1, 0x8968, 0x4103, { 0x91, 0x11, 0x0d, 0x70, 0x57, 0x5a, 0xdd, 0x0f } };
static const GUID IID_IWineCompositorSharedTarget =
    { 0xdba1813c, 0x60c5, 0x4a42, { 0xa4, 0xd2, 0x33, 0x80, 0xcd, 0xdc, 0xe8, 0xa1 } };

typedef struct IWineCompositorSharedTarget IWineCompositorSharedTarget;
typedef struct IWineCompositorSharedTargetFactory IWineCompositorSharedTargetFactory;

typedef struct IWineCompositorSharedTargetVtbl
{
    HRESULT (WINAPI *QueryInterface)( IWineCompositorSharedTarget *iface, REFIID iid, void **out );
    ULONG (WINAPI *AddRef)( IWineCompositorSharedTarget *iface );
    ULONG (WINAPI *Release)( IWineCompositorSharedTarget *iface );
    HRESULT (WINAPI *Unknown3)( IWineCompositorSharedTarget *iface );
    HRESULT (WINAPI *SetRoot)( IWineCompositorSharedTarget *iface, IUnknown *visual );
} IWineCompositorSharedTargetVtbl;

struct IWineCompositorSharedTarget
{
    const IWineCompositorSharedTargetVtbl *lpVtbl;
};

typedef struct IWineCompositorSharedTargetFactoryVtbl
{
    HRESULT (WINAPI *QueryInterface)( IWineCompositorSharedTargetFactory *iface, REFIID iid, void **out );
    ULONG (WINAPI *AddRef)( IWineCompositorSharedTargetFactory *iface );
    ULONG (WINAPI *Release)( IWineCompositorSharedTargetFactory *iface );
    HRESULT (WINAPI *GetIids)( IWineCompositorSharedTargetFactory *iface, ULONG *count, IID **iids );
    HRESULT (WINAPI *GetRuntimeClassName)( IWineCompositorSharedTargetFactory *iface, HSTRING *name );
    HRESULT (WINAPI *GetTrustLevel)( IWineCompositorSharedTargetFactory *iface, TrustLevel *level );
    HRESULT (WINAPI *Unknown6)( IWineCompositorSharedTargetFactory *iface );
    HRESULT (WINAPI *Unknown7)( IWineCompositorSharedTargetFactory *iface );
    HRESULT (WINAPI *CreateTargetForSharedVisual)( IWineCompositorSharedTargetFactory *iface, HANDLE handle,
                                                   IWineCompositorSharedTarget **target );
} IWineCompositorSharedTargetFactoryVtbl;

struct IWineCompositorSharedTargetFactory
{
    const IWineCompositorSharedTargetFactoryVtbl *lpVtbl;
};

#endif

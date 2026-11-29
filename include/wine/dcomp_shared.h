/* Private Wine dcomp interface shared by dcomp, its tests and other Wine modules. Not a security boundary.
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
#ifndef __WINE_DCOMP_SHARED_H
#define __WINE_DCOMP_SHARED_H

/* Slot 29 of IDCompositionDesktopDevice, a private method of dcomp.dll: it opens a handle of
 * DCompositionCreateSharedVisualHandle (dcomp export 1040) as a visual (IDCompositionVisual, IDCompositionVisual2, IUnknown)
 * or as a target (IDCompositionTarget, a portal). Another handle is E_HANDLE, as on Windows 11. Measured at the interface
 * boundary (WineExplorer tests/uwp/alpc/dcomp-sharedopen-probe.c). dlls/dcomp/device.c implements it as
 * dcomp_desktop_device_OpenSharedObject; the slot is fixed by its place in the extended vtable there. */
#define WINE_DCOMP_OPEN_SHARED_OBJECT_SLOT 29

typedef HRESULT (STDMETHODCALLTYPE *wine_dcomp_open_shared_object_fn)( void *desktop_device, HANDLE handle, REFIID iid,
                                                                       void **out );

static inline wine_dcomp_open_shared_object_fn wine_dcomp_open_shared_object( void *desktop_device )
{
    return (wine_dcomp_open_shared_object_fn)(*(void ***)desktop_device)[WINE_DCOMP_OPEN_SHARED_OBJECT_SLOT];
}

#endif

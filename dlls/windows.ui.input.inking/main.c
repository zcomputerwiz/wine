/* WinRT Windows.UI.Input.Inking Implementation
 *
 * Copyright (C) 2026 WineExplorer contributors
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

#include "initguid.h"
#include "private.h"
#include "wine/weakref.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(inking);

HRESULT WINAPI DllCanUnloadNow(void)
{
    return S_FALSE;
}

HRESULT WINAPI DllGetClassObject( REFCLSID clsid, REFIID riid, void **out )
{
    TRACE( "clsid %s, riid %s, out %p.\n", debugstr_guid( clsid ), debugstr_guid( riid ), out );

    *out = NULL;
    if (IsEqualGUID( clsid, &CLSID_InkD2DRenderer )) return renderer_get_class_object( riid, out );
    FIXME( "clsid %s not available.\n", debugstr_guid( clsid ) );
    return CLASS_E_CLASSNOTAVAILABLE;
}

HRESULT WINAPI DllGetActivationFactory( HSTRING classid, IActivationFactory **factory )
{
    const WCHAR *name = WindowsGetStringRawBuffer( classid, NULL );

    TRACE( "classid %s, factory %p.\n", debugstr_hstring( classid ), factory );

    *factory = NULL;

    if (!wcscmp( name, RuntimeClass_Windows_UI_Input_Inking_InkDrawingAttributes ))
        IActivationFactory_QueryInterface( drawing_attributes_factory, &IID_IActivationFactory, (void **)factory );
    if (!wcscmp( name, RuntimeClass_Windows_UI_Input_Inking_InkStrokeContainer ))
        IActivationFactory_QueryInterface( stroke_container_factory, &IID_IActivationFactory, (void **)factory );
    if (!wcscmp( name, RuntimeClass_Windows_UI_Input_Inking_InkStrokeBuilder ))
        IActivationFactory_QueryInterface( stroke_builder_factory, &IID_IActivationFactory, (void **)factory );
    if (!wcscmp( name, RuntimeClass_Windows_UI_Input_Inking_InkPoint ))
        IActivationFactory_QueryInterface( ink_point_factory, &IID_IActivationFactory, (void **)factory );
    if (!wcscmp( name, RuntimeClass_Windows_UI_Input_Inking_InkPresenterRuler ))
        IActivationFactory_QueryInterface( ruler_factory, &IID_IActivationFactory, (void **)factory );
    if (!wcscmp( name, RuntimeClass_Windows_UI_Input_Inking_Core_CoreWetStrokeUpdateSource ))
        IActivationFactory_QueryInterface( wet_stroke_source_factory, &IID_IActivationFactory, (void **)factory );
    if (!wcscmp( name, RuntimeClass_Windows_UI_Input_Inking_Core_CoreInkIndependentInputSource ))
        IActivationFactory_QueryInterface( independent_input_source_factory, &IID_IActivationFactory, (void **)factory );

    if (*factory) return S_OK;
    return CLASS_E_CLASSNOTAVAILABLE;
}

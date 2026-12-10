/* WinRT Windows.UI.Input.Inking.InkDrawingAttributes Implementation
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

#include "private.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(inking);

/* Drawing attributes are values a program keeps for its pens; nothing draws ink yet. The values are kept as given and
 * returned as Windows 11 does (black-box): a size, tip or opacity out of any useful range is kept, a pen tip transform
 * with a translation is refused, and a pencil refuses a tip shape, a highlighter or a transform. */

/* InkModelerAttributes */

#define MAX_PREDICTION_TIME 200000 /* 20 ms */

struct modeler
{
    IInkModelerAttributes IInkModelerAttributes_iface;
    IInkModelerAttributes2 IInkModelerAttributes2_iface;
    LONG ref;

    TimeSpan prediction_time;
    FLOAT scaling_factor;
    boolean velocity_based_pressure;
};

static inline struct modeler *impl_from_IInkModelerAttributes( IInkModelerAttributes *iface )
{
    return CONTAINING_RECORD( iface, struct modeler, IInkModelerAttributes_iface );
}

static HRESULT WINAPI modeler_QueryInterface( IInkModelerAttributes *iface, REFIID iid, void **out )
{
    struct modeler *impl = impl_from_IInkModelerAttributes( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IInkModelerAttributes ))
    {
        IInspectable_AddRef( (*out = &impl->IInkModelerAttributes_iface) );
        return S_OK;
    }
    if (IsEqualGUID( iid, &IID_IInkModelerAttributes2 ))
    {
        IInspectable_AddRef( (*out = &impl->IInkModelerAttributes2_iface) );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI modeler_AddRef( IInkModelerAttributes *iface )
{
    struct modeler *impl = impl_from_IInkModelerAttributes( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI modeler_Release( IInkModelerAttributes *iface )
{
    struct modeler *impl = impl_from_IInkModelerAttributes( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    if (!ref) free( impl );
    return ref;
}

static HRESULT WINAPI modeler_GetIids( IInkModelerAttributes *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI modeler_GetRuntimeClassName( IInkModelerAttributes *iface, HSTRING *class_name )
{
    TRACE( "iface %p, class_name %p.\n", iface, class_name );
    return WindowsCreateString( RuntimeClass_Windows_UI_Input_Inking_InkModelerAttributes,
                                wcslen( RuntimeClass_Windows_UI_Input_Inking_InkModelerAttributes ), class_name );
}

static HRESULT WINAPI modeler_GetTrustLevel( IInkModelerAttributes *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI modeler_get_PredictionTime( IInkModelerAttributes *iface, TimeSpan *value )
{
    struct modeler *impl = impl_from_IInkModelerAttributes( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->prediction_time;
    return S_OK;
}

static HRESULT WINAPI modeler_put_PredictionTime( IInkModelerAttributes *iface, TimeSpan value )
{
    struct modeler *impl = impl_from_IInkModelerAttributes( iface );
    INT64 duration = value.Duration / 10 * 10; /* kept in microseconds */

    TRACE( "iface %p, value %I64d.\n", iface, value.Duration );

    if (duration < 0) duration = 0;
    if (duration > MAX_PREDICTION_TIME) duration = MAX_PREDICTION_TIME;
    impl->prediction_time.Duration = duration;
    return S_OK;
}

static HRESULT WINAPI modeler_get_ScalingFactor( IInkModelerAttributes *iface, FLOAT *value )
{
    struct modeler *impl = impl_from_IInkModelerAttributes( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->scaling_factor;
    return S_OK;
}

static HRESULT WINAPI modeler_put_ScalingFactor( IInkModelerAttributes *iface, FLOAT value )
{
    struct modeler *impl = impl_from_IInkModelerAttributes( iface );
    TRACE( "iface %p, value %f.\n", iface, value );
    if (!(value > 0)) return E_INVALIDARG;
    impl->scaling_factor = value;
    return S_OK;
}

static const struct IInkModelerAttributesVtbl modeler_vtbl =
{
    modeler_QueryInterface,
    modeler_AddRef,
    modeler_Release,
    /* IInspectable methods */
    modeler_GetIids,
    modeler_GetRuntimeClassName,
    modeler_GetTrustLevel,
    /* IInkModelerAttributes methods */
    modeler_get_PredictionTime,
    modeler_put_PredictionTime,
    modeler_get_ScalingFactor,
    modeler_put_ScalingFactor,
};

DEFINE_IINSPECTABLE( modeler2, IInkModelerAttributes2, struct modeler, IInkModelerAttributes_iface )

static HRESULT WINAPI modeler2_get_UseVelocityBasedPressure( IInkModelerAttributes2 *iface, boolean *value )
{
    struct modeler *impl = impl_from_IInkModelerAttributes2( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->velocity_based_pressure;
    return S_OK;
}

static HRESULT WINAPI modeler2_put_UseVelocityBasedPressure( IInkModelerAttributes2 *iface, boolean value )
{
    struct modeler *impl = impl_from_IInkModelerAttributes2( iface );
    TRACE( "iface %p, value %d.\n", iface, value );
    impl->velocity_based_pressure = value;
    return S_OK;
}

static const struct IInkModelerAttributes2Vtbl modeler2_vtbl =
{
    modeler2_QueryInterface,
    modeler2_AddRef,
    modeler2_Release,
    /* IInspectable methods */
    modeler2_GetIids,
    modeler2_GetRuntimeClassName,
    modeler2_GetTrustLevel,
    /* IInkModelerAttributes2 methods */
    modeler2_get_UseVelocityBasedPressure,
    modeler2_put_UseVelocityBasedPressure,
};

static HRESULT modeler_create( IInkModelerAttributes **out )
{
    struct modeler *impl;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IInkModelerAttributes_iface.lpVtbl = &modeler_vtbl;
    impl->IInkModelerAttributes2_iface.lpVtbl = &modeler2_vtbl;
    impl->ref = 1;
    impl->prediction_time.Duration = 150000; /* 15 ms */
    impl->scaling_factor = 2540.0f / 96.0f;  /* HIMETRIC units per pixel */
    *out = &impl->IInkModelerAttributes_iface;
    return S_OK;
}

/* InkDrawingAttributesPencilProperties */

struct pencil
{
    IInkDrawingAttributesPencilProperties IInkDrawingAttributesPencilProperties_iface;
    LONG ref;

    DOUBLE opacity;
};

static inline struct pencil *impl_from_IInkDrawingAttributesPencilProperties( IInkDrawingAttributesPencilProperties *iface )
{
    return CONTAINING_RECORD( iface, struct pencil, IInkDrawingAttributesPencilProperties_iface );
}

static HRESULT WINAPI pencil_QueryInterface( IInkDrawingAttributesPencilProperties *iface, REFIID iid, void **out )
{
    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IInkDrawingAttributesPencilProperties ))
    {
        IInspectable_AddRef( (*out = iface) );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI pencil_AddRef( IInkDrawingAttributesPencilProperties *iface )
{
    struct pencil *impl = impl_from_IInkDrawingAttributesPencilProperties( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI pencil_Release( IInkDrawingAttributesPencilProperties *iface )
{
    struct pencil *impl = impl_from_IInkDrawingAttributesPencilProperties( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    if (!ref) free( impl );
    return ref;
}

static HRESULT WINAPI pencil_GetIids( IInkDrawingAttributesPencilProperties *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI pencil_GetRuntimeClassName( IInkDrawingAttributesPencilProperties *iface, HSTRING *class_name )
{
    TRACE( "iface %p, class_name %p.\n", iface, class_name );
    return WindowsCreateString( RuntimeClass_Windows_UI_Input_Inking_InkDrawingAttributesPencilProperties,
                                wcslen( RuntimeClass_Windows_UI_Input_Inking_InkDrawingAttributesPencilProperties ), class_name );
}

static HRESULT WINAPI pencil_GetTrustLevel( IInkDrawingAttributesPencilProperties *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI pencil_get_Opacity( IInkDrawingAttributesPencilProperties *iface, DOUBLE *value )
{
    struct pencil *impl = impl_from_IInkDrawingAttributesPencilProperties( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->opacity;
    return S_OK;
}

static HRESULT WINAPI pencil_put_Opacity( IInkDrawingAttributesPencilProperties *iface, DOUBLE value )
{
    struct pencil *impl = impl_from_IInkDrawingAttributesPencilProperties( iface );
    TRACE( "iface %p, value %f.\n", iface, value );
    if (!(value >= 0)) return E_INVALIDARG;
    impl->opacity = value;
    return S_OK;
}

static const struct IInkDrawingAttributesPencilPropertiesVtbl pencil_vtbl =
{
    pencil_QueryInterface,
    pencil_AddRef,
    pencil_Release,
    /* IInspectable methods */
    pencil_GetIids,
    pencil_GetRuntimeClassName,
    pencil_GetTrustLevel,
    /* IInkDrawingAttributesPencilProperties methods */
    pencil_get_Opacity,
    pencil_put_Opacity,
};

static HRESULT pencil_create( IInkDrawingAttributesPencilProperties **out )
{
    struct pencil *impl;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IInkDrawingAttributesPencilProperties_iface.lpVtbl = &pencil_vtbl;
    impl->ref = 1;
    impl->opacity = 1.0;
    *out = &impl->IInkDrawingAttributesPencilProperties_iface;
    return S_OK;
}

/* InkDrawingAttributes */

struct attributes
{
    IInkDrawingAttributes IInkDrawingAttributes_iface;
    IInkDrawingAttributes2 IInkDrawingAttributes2_iface;
    IInkDrawingAttributes3 IInkDrawingAttributes3_iface;
    IInkDrawingAttributes4 IInkDrawingAttributes4_iface;
    IInkDrawingAttributes5 IInkDrawingAttributes5_iface;
    LONG ref;

    Color color;
    PenTipShape pen_tip;
    Size size;
    boolean ignore_pressure;
    boolean fit_to_curve;
    Matrix3x2 pen_tip_transform;
    boolean draw_as_highlighter;
    InkDrawingAttributesKind kind;
    IInkDrawingAttributesPencilProperties *pencil;
    boolean ignore_tilt;
    IInkModelerAttributes *modeler;
};

static inline struct attributes *impl_from_IInkDrawingAttributes( IInkDrawingAttributes *iface )
{
    return CONTAINING_RECORD( iface, struct attributes, IInkDrawingAttributes_iface );
}

static HRESULT WINAPI attributes_QueryInterface( IInkDrawingAttributes *iface, REFIID iid, void **out )
{
    struct attributes *impl = impl_from_IInkDrawingAttributes( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IInkDrawingAttributes ))
        *out = &impl->IInkDrawingAttributes_iface;
    else if (IsEqualGUID( iid, &IID_IInkDrawingAttributes2 ))
        *out = &impl->IInkDrawingAttributes2_iface;
    else if (IsEqualGUID( iid, &IID_IInkDrawingAttributes3 ))
        *out = &impl->IInkDrawingAttributes3_iface;
    else if (IsEqualGUID( iid, &IID_IInkDrawingAttributes4 ))
        *out = &impl->IInkDrawingAttributes4_iface;
    else if (IsEqualGUID( iid, &IID_IInkDrawingAttributes5 ))
        *out = &impl->IInkDrawingAttributes5_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }

    IInspectable_AddRef( (IInspectable *)*out );
    return S_OK;
}

static ULONG WINAPI attributes_AddRef( IInkDrawingAttributes *iface )
{
    struct attributes *impl = impl_from_IInkDrawingAttributes( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI attributes_Release( IInkDrawingAttributes *iface )
{
    struct attributes *impl = impl_from_IInkDrawingAttributes( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        if (impl->pencil) IInkDrawingAttributesPencilProperties_Release( impl->pencil );
        if (impl->modeler) IInkModelerAttributes_Release( impl->modeler );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI attributes_GetIids( IInkDrawingAttributes *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI attributes_GetRuntimeClassName( IInkDrawingAttributes *iface, HSTRING *class_name )
{
    TRACE( "iface %p, class_name %p.\n", iface, class_name );
    return WindowsCreateString( RuntimeClass_Windows_UI_Input_Inking_InkDrawingAttributes,
                                wcslen( RuntimeClass_Windows_UI_Input_Inking_InkDrawingAttributes ), class_name );
}

static HRESULT WINAPI attributes_GetTrustLevel( IInkDrawingAttributes *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI attributes_get_Color( IInkDrawingAttributes *iface, Color *value )
{
    struct attributes *impl = impl_from_IInkDrawingAttributes( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->color;
    return S_OK;
}

static HRESULT WINAPI attributes_put_Color( IInkDrawingAttributes *iface, Color value )
{
    struct attributes *impl = impl_from_IInkDrawingAttributes( iface );
    TRACE( "iface %p, value %02x%02x%02x%02x.\n", iface, value.A, value.R, value.G, value.B );
    impl->color = value;
    return S_OK;
}

static HRESULT WINAPI attributes_get_PenTip( IInkDrawingAttributes *iface, PenTipShape *value )
{
    struct attributes *impl = impl_from_IInkDrawingAttributes( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->pen_tip;
    return S_OK;
}

static HRESULT WINAPI attributes_put_PenTip( IInkDrawingAttributes *iface, PenTipShape value )
{
    struct attributes *impl = impl_from_IInkDrawingAttributes( iface );
    TRACE( "iface %p, value %d.\n", iface, value );
    if (impl->kind == InkDrawingAttributesKind_Pencil) return E_INVALIDARG;
    impl->pen_tip = value;
    return S_OK;
}

static HRESULT WINAPI attributes_get_Size( IInkDrawingAttributes *iface, Size *value )
{
    struct attributes *impl = impl_from_IInkDrawingAttributes( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->size;
    return S_OK;
}

static HRESULT WINAPI attributes_put_Size( IInkDrawingAttributes *iface, Size value )
{
    struct attributes *impl = impl_from_IInkDrawingAttributes( iface );
    TRACE( "iface %p, value %f x %f.\n", iface, value.Width, value.Height );
    impl->size = value;
    return S_OK;
}

static HRESULT WINAPI attributes_get_IgnorePressure( IInkDrawingAttributes *iface, boolean *value )
{
    struct attributes *impl = impl_from_IInkDrawingAttributes( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->ignore_pressure;
    return S_OK;
}

static HRESULT WINAPI attributes_put_IgnorePressure( IInkDrawingAttributes *iface, boolean value )
{
    struct attributes *impl = impl_from_IInkDrawingAttributes( iface );
    TRACE( "iface %p, value %d.\n", iface, value );
    impl->ignore_pressure = value;
    return S_OK;
}

static HRESULT WINAPI attributes_get_FitToCurve( IInkDrawingAttributes *iface, boolean *value )
{
    struct attributes *impl = impl_from_IInkDrawingAttributes( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->fit_to_curve;
    return S_OK;
}

static HRESULT WINAPI attributes_put_FitToCurve( IInkDrawingAttributes *iface, boolean value )
{
    struct attributes *impl = impl_from_IInkDrawingAttributes( iface );
    TRACE( "iface %p, value %d.\n", iface, value );
    impl->fit_to_curve = value;
    return S_OK;
}

static const struct IInkDrawingAttributesVtbl attributes_vtbl =
{
    attributes_QueryInterface,
    attributes_AddRef,
    attributes_Release,
    /* IInspectable methods */
    attributes_GetIids,
    attributes_GetRuntimeClassName,
    attributes_GetTrustLevel,
    /* IInkDrawingAttributes methods */
    attributes_get_Color,
    attributes_put_Color,
    attributes_get_PenTip,
    attributes_put_PenTip,
    attributes_get_Size,
    attributes_put_Size,
    attributes_get_IgnorePressure,
    attributes_put_IgnorePressure,
    attributes_get_FitToCurve,
    attributes_put_FitToCurve,
};

DEFINE_IINSPECTABLE( attributes2, IInkDrawingAttributes2, struct attributes, IInkDrawingAttributes_iface )

static HRESULT WINAPI attributes2_get_PenTipTransform( IInkDrawingAttributes2 *iface, Matrix3x2 *value )
{
    struct attributes *impl = impl_from_IInkDrawingAttributes2( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->pen_tip_transform;
    return S_OK;
}

static HRESULT WINAPI attributes2_put_PenTipTransform( IInkDrawingAttributes2 *iface, Matrix3x2 value )
{
    struct attributes *impl = impl_from_IInkDrawingAttributes2( iface );

    TRACE( "iface %p, value {%f %f %f %f %f %f}.\n", iface, value.M11, value.M12, value.M21, value.M22, value.M31, value.M32 );

    /* a tip is shaped, not moved: no translation */
    if (impl->kind == InkDrawingAttributesKind_Pencil || value.M31 != 0 || value.M32 != 0) return E_INVALIDARG;
    impl->pen_tip_transform = value;
    return S_OK;
}

static HRESULT WINAPI attributes2_get_DrawAsHighlighter( IInkDrawingAttributes2 *iface, boolean *value )
{
    struct attributes *impl = impl_from_IInkDrawingAttributes2( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->draw_as_highlighter;
    return S_OK;
}

static HRESULT WINAPI attributes2_put_DrawAsHighlighter( IInkDrawingAttributes2 *iface, boolean value )
{
    struct attributes *impl = impl_from_IInkDrawingAttributes2( iface );
    TRACE( "iface %p, value %d.\n", iface, value );
    if (impl->kind == InkDrawingAttributesKind_Pencil) return E_INVALIDARG;
    impl->draw_as_highlighter = value;
    return S_OK;
}

static const struct IInkDrawingAttributes2Vtbl attributes2_vtbl =
{
    attributes2_QueryInterface,
    attributes2_AddRef,
    attributes2_Release,
    /* IInspectable methods */
    attributes2_GetIids,
    attributes2_GetRuntimeClassName,
    attributes2_GetTrustLevel,
    /* IInkDrawingAttributes2 methods */
    attributes2_get_PenTipTransform,
    attributes2_put_PenTipTransform,
    attributes2_get_DrawAsHighlighter,
    attributes2_put_DrawAsHighlighter,
};

DEFINE_IINSPECTABLE( attributes3, IInkDrawingAttributes3, struct attributes, IInkDrawingAttributes_iface )

static HRESULT WINAPI attributes3_get_Kind( IInkDrawingAttributes3 *iface, InkDrawingAttributesKind *value )
{
    struct attributes *impl = impl_from_IInkDrawingAttributes3( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->kind;
    return S_OK;
}

static HRESULT WINAPI attributes3_get_PencilProperties( IInkDrawingAttributes3 *iface, IInkDrawingAttributesPencilProperties **value )
{
    struct attributes *impl = impl_from_IInkDrawingAttributes3( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    /* the same object each time; none unless made for a pencil */
    if ((*value = impl->pencil)) IInkDrawingAttributesPencilProperties_AddRef( *value );
    return S_OK;
}

static const struct IInkDrawingAttributes3Vtbl attributes3_vtbl =
{
    attributes3_QueryInterface,
    attributes3_AddRef,
    attributes3_Release,
    /* IInspectable methods */
    attributes3_GetIids,
    attributes3_GetRuntimeClassName,
    attributes3_GetTrustLevel,
    /* IInkDrawingAttributes3 methods */
    attributes3_get_Kind,
    attributes3_get_PencilProperties,
};

DEFINE_IINSPECTABLE( attributes4, IInkDrawingAttributes4, struct attributes, IInkDrawingAttributes_iface )

static HRESULT WINAPI attributes4_get_IgnoreTilt( IInkDrawingAttributes4 *iface, boolean *value )
{
    struct attributes *impl = impl_from_IInkDrawingAttributes4( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->ignore_tilt;
    return S_OK;
}

static HRESULT WINAPI attributes4_put_IgnoreTilt( IInkDrawingAttributes4 *iface, boolean value )
{
    struct attributes *impl = impl_from_IInkDrawingAttributes4( iface );
    TRACE( "iface %p, value %d.\n", iface, value );
    impl->ignore_tilt = value;
    return S_OK;
}

static const struct IInkDrawingAttributes4Vtbl attributes4_vtbl =
{
    attributes4_QueryInterface,
    attributes4_AddRef,
    attributes4_Release,
    /* IInspectable methods */
    attributes4_GetIids,
    attributes4_GetRuntimeClassName,
    attributes4_GetTrustLevel,
    /* IInkDrawingAttributes4 methods */
    attributes4_get_IgnoreTilt,
    attributes4_put_IgnoreTilt,
};

DEFINE_IINSPECTABLE( attributes5, IInkDrawingAttributes5, struct attributes, IInkDrawingAttributes_iface )

static HRESULT WINAPI attributes5_get_ModelerAttributes( IInkDrawingAttributes5 *iface, IInkModelerAttributes **value )
{
    struct attributes *impl = impl_from_IInkDrawingAttributes5( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    /* the same object each time */
    IInkModelerAttributes_AddRef( (*value = impl->modeler) );
    return S_OK;
}

static const struct IInkDrawingAttributes5Vtbl attributes5_vtbl =
{
    attributes5_QueryInterface,
    attributes5_AddRef,
    attributes5_Release,
    /* IInspectable methods */
    attributes5_GetIids,
    attributes5_GetRuntimeClassName,
    attributes5_GetTrustLevel,
    /* IInkDrawingAttributes5 methods */
    attributes5_get_ModelerAttributes,
};

static HRESULT attributes_create( InkDrawingAttributesKind kind, IInkDrawingAttributes **out )
{
    static const Matrix3x2 identity = { 1, 0, 0, 1, 0, 0 };
    struct attributes *impl;
    HRESULT hr;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IInkDrawingAttributes_iface.lpVtbl = &attributes_vtbl;
    impl->IInkDrawingAttributes2_iface.lpVtbl = &attributes2_vtbl;
    impl->IInkDrawingAttributes3_iface.lpVtbl = &attributes3_vtbl;
    impl->IInkDrawingAttributes4_iface.lpVtbl = &attributes4_vtbl;
    impl->IInkDrawingAttributes5_iface.lpVtbl = &attributes5_vtbl;
    impl->ref = 1;

    impl->color.A = 0xff; /* opaque black */
    impl->pen_tip = PenTipShape_Circle;
    impl->size.Width = impl->size.Height = 2;
    impl->fit_to_curve = TRUE;
    impl->pen_tip_transform = identity;
    impl->kind = kind;
    impl->ignore_tilt = TRUE;

    if (FAILED(hr = modeler_create( &impl->modeler )) ||
        (kind == InkDrawingAttributesKind_Pencil && FAILED(hr = pencil_create( &impl->pencil ))))
    {
        IInkDrawingAttributes_Release( &impl->IInkDrawingAttributes_iface );
        return hr;
    }

    *out = &impl->IInkDrawingAttributes_iface;
    TRACE( "created %p, kind %d.\n", *out, kind );
    return S_OK;
}

/* a new InkDrawingAttributes with the values of src (the presenter's default attributes are kept as a copy) */
HRESULT drawing_attributes_copy( IInkDrawingAttributes *src, IInkDrawingAttributes **out )
{
    IInkDrawingAttributesPencilProperties *src_pencil = NULL;
    IInkModelerAttributes2 *src_modeler2, *modeler2;
    IInkModelerAttributes *src_modeler = NULL;
    InkDrawingAttributesKind kind = InkDrawingAttributesKind_Default;
    IInkDrawingAttributes2 *src2;
    IInkDrawingAttributes3 *src3;
    IInkDrawingAttributes4 *src4;
    IInkDrawingAttributes5 *src5;
    struct attributes *impl;
    boolean flag;
    HRESULT hr;

    if (SUCCEEDED(IInkDrawingAttributes_QueryInterface( src, &IID_IInkDrawingAttributes3, (void **)&src3 )))
    {
        IInkDrawingAttributes3_get_Kind( src3, &kind );
        IInkDrawingAttributes3_get_PencilProperties( src3, &src_pencil );
        IInkDrawingAttributes3_Release( src3 );
    }
    if (FAILED(hr = attributes_create( kind, out )))
    {
        if (src_pencil) IInkDrawingAttributesPencilProperties_Release( src_pencil );
        return hr;
    }
    impl = impl_from_IInkDrawingAttributes( *out );

    IInkDrawingAttributes_get_Color( src, &impl->color );
    IInkDrawingAttributes_get_PenTip( src, &impl->pen_tip );
    IInkDrawingAttributes_get_Size( src, &impl->size );
    IInkDrawingAttributes_get_IgnorePressure( src, &impl->ignore_pressure );
    IInkDrawingAttributes_get_FitToCurve( src, &impl->fit_to_curve );
    if (SUCCEEDED(IInkDrawingAttributes_QueryInterface( src, &IID_IInkDrawingAttributes2, (void **)&src2 )))
    {
        IInkDrawingAttributes2_get_PenTipTransform( src2, &impl->pen_tip_transform );
        IInkDrawingAttributes2_get_DrawAsHighlighter( src2, &impl->draw_as_highlighter );
        IInkDrawingAttributes2_Release( src2 );
    }
    if (src_pencil)
    {
        DOUBLE opacity;
        if (impl->pencil && SUCCEEDED(IInkDrawingAttributesPencilProperties_get_Opacity( src_pencil, &opacity )))
            IInkDrawingAttributesPencilProperties_put_Opacity( impl->pencil, opacity );
        IInkDrawingAttributesPencilProperties_Release( src_pencil );
    }
    if (SUCCEEDED(IInkDrawingAttributes_QueryInterface( src, &IID_IInkDrawingAttributes4, (void **)&src4 )))
    {
        if (SUCCEEDED(IInkDrawingAttributes4_get_IgnoreTilt( src4, &flag ))) impl->ignore_tilt = flag;
        IInkDrawingAttributes4_Release( src4 );
    }
    if (SUCCEEDED(IInkDrawingAttributes_QueryInterface( src, &IID_IInkDrawingAttributes5, (void **)&src5 )))
    {
        IInkDrawingAttributes5_get_ModelerAttributes( src5, &src_modeler );
        IInkDrawingAttributes5_Release( src5 );
    }
    if (src_modeler)
    {
        TimeSpan time;
        FLOAT factor;

        if (SUCCEEDED(IInkModelerAttributes_get_PredictionTime( src_modeler, &time )))
            IInkModelerAttributes_put_PredictionTime( impl->modeler, time );
        if (SUCCEEDED(IInkModelerAttributes_get_ScalingFactor( src_modeler, &factor )))
            IInkModelerAttributes_put_ScalingFactor( impl->modeler, factor );
        if (SUCCEEDED(IInkModelerAttributes_QueryInterface( src_modeler, &IID_IInkModelerAttributes2, (void **)&src_modeler2 )))
        {
            if (SUCCEEDED(IInkModelerAttributes2_get_UseVelocityBasedPressure( src_modeler2, &flag )) &&
                SUCCEEDED(IInkModelerAttributes_QueryInterface( impl->modeler, &IID_IInkModelerAttributes2, (void **)&modeler2 )))
            {
                IInkModelerAttributes2_put_UseVelocityBasedPressure( modeler2, flag );
                IInkModelerAttributes2_Release( modeler2 );
            }
            IInkModelerAttributes2_Release( src_modeler2 );
        }
        IInkModelerAttributes_Release( src_modeler );
    }
    return S_OK;
}

/* the class factory */

struct factory
{
    IActivationFactory IActivationFactory_iface;
    IInkDrawingAttributesStatics IInkDrawingAttributesStatics_iface;
    LONG ref;
};

static inline struct factory *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct factory, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct factory *impl = impl_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IActivationFactory ))
    {
        IInspectable_AddRef( (*out = &impl->IActivationFactory_iface) );
        return S_OK;
    }
    if (IsEqualGUID( iid, &IID_IInkDrawingAttributesStatics ))
    {
        IInspectable_AddRef( (*out = &impl->IInkDrawingAttributesStatics_iface) );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    struct factory *impl = impl_from_IActivationFactory( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    struct factory *impl = impl_from_IActivationFactory( iface );
    return InterlockedDecrement( &impl->ref );
}

static HRESULT WINAPI factory_GetIids( IActivationFactory *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    TRACE( "iface %p, instance %p.\n", iface, instance );
    return attributes_create( InkDrawingAttributesKind_Default, (IInkDrawingAttributes **)instance );
}

static const struct IActivationFactoryVtbl factory_vtbl =
{
    factory_QueryInterface,
    factory_AddRef,
    factory_Release,
    /* IInspectable methods */
    factory_GetIids,
    factory_GetRuntimeClassName,
    factory_GetTrustLevel,
    /* IActivationFactory methods */
    factory_ActivateInstance,
};

DEFINE_IINSPECTABLE( statics, IInkDrawingAttributesStatics, struct factory, IActivationFactory_iface )

static HRESULT WINAPI statics_CreateForPencil( IInkDrawingAttributesStatics *iface, IInkDrawingAttributes **result )
{
    TRACE( "iface %p, result %p.\n", iface, result );
    return attributes_create( InkDrawingAttributesKind_Pencil, result );
}

static const struct IInkDrawingAttributesStaticsVtbl statics_vtbl =
{
    statics_QueryInterface,
    statics_AddRef,
    statics_Release,
    /* IInspectable methods */
    statics_GetIids,
    statics_GetRuntimeClassName,
    statics_GetTrustLevel,
    /* IInkDrawingAttributesStatics methods */
    statics_CreateForPencil,
};

static struct factory factory =
{
    {&factory_vtbl},
    {&statics_vtbl},
    1,
};

IActivationFactory *drawing_attributes_factory = &factory.IActivationFactory_iface;

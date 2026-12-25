/* WinRT Windows.UI.Input.Inking.InkPresenter Implementation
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
#include "wine/weakref.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(inking);

/* The InkPresenter of an InkCanvas, made by the XAML framework (WineInkCreatePresenter), which gives it the canvas'
 * pointer input (WineInkPresenterInput): strokes are inked with the wet stroke update events and collected
 * (StrokesCollected), into the presenter's container or, under custom drying, for the synchronizer. The other events
 * (stroke input, unprocessed input, the independent input source's) are kept and not raised. Its parts (stroke input,
 * unprocessed input, the processing and input configurations, the synchronizer of custom drying) are the same object
 * each time and live as long as the presenter. Values and errors are those of Windows 11 (black-box): device types
 * other than touch, pen and mouse, an unknown processing mode or right-drag action are refused; a high contrast
 * adjustment is kept as given; SimpleMultiplePointer needs custom drying; BeginDry and EndDry alternate. */

struct presenter
{
    IInkPresenter IInkPresenter_iface;
    IInkPresenter2 IInkPresenter2_iface;
    IInkPresenter3 IInkPresenter3_iface;
    IInkStrokeInput IInkStrokeInput_iface;
    IInkUnprocessedInput IInkUnprocessedInput_iface;
    IInkInputProcessingConfiguration IInkInputProcessingConfiguration_iface;
    IInkInputConfiguration IInkInputConfiguration_iface;
    IInkInputConfiguration2 IInkInputConfiguration2_iface;
    IInkSynchronizer IInkSynchronizer_iface;
    ICoreWetStrokeUpdateSource ICoreWetStrokeUpdateSource_iface;
    ICoreInkIndependentInputSource ICoreInkIndependentInputSource_iface;
    ICoreInkIndependentInputSource2 ICoreInkIndependentInputSource2_iface;
    struct weak_reference_source weak_reference_source;

    CRITICAL_SECTION cs;
    boolean input_enabled;
    CoreInputDeviceTypes device_types;
    InkHighContrastAdjustment high_contrast;
    InkInputProcessingMode mode;
    InkInputRightDragAction right_drag;
    boolean barrel_input;
    boolean eraser_input;
    boolean haptic_feedback;
    IInkStrokeContainer *container;
    IInkDrawingAttributes *attributes;
    BOOL custom_drying;
    BOOL drying;
    BOOL has_ruler;

    struct event_handlers strokes_collected;
    struct event_handlers strokes_erased;
    struct event_handlers stroke_started;
    struct event_handlers stroke_continued;
    struct event_handlers stroke_ended;
    struct event_handlers stroke_canceled;
    struct event_handlers pointer_entered;
    struct event_handlers pointer_hovered;
    struct event_handlers pointer_exited;
    struct event_handlers pointer_pressed;
    struct event_handlers pointer_moved;
    struct event_handlers pointer_released;
    struct event_handlers pointer_lost;
    struct event_handlers wet_starting;
    struct event_handlers wet_continuing;
    struct event_handlers wet_stopping;
    struct event_handlers wet_completed;
    struct event_handlers wet_canceled;
    struct event_handlers independent_entering;
    struct event_handlers independent_hovering;
    struct event_handlers independent_exiting;
    struct event_handlers independent_pressing;
    struct event_handlers independent_moving;
    struct event_handlers independent_releasing;
    struct event_handlers independent_lost;
    ICoreCursor *independent_cursor;

    /* the stroke being inked (WineInkPresenterInput) */
    BOOL inking;
    UINT32 ink_pointer;
    struct ink_point_data *ink_points;
    UINT32 ink_count;
    UINT32 ink_capacity;
    /* strokes collected under custom drying, not yet given out by BeginDry; those given out, until EndDry */
    IInkStroke **wet_strokes;
    UINT32 wet_count;
    IInkStroke **drying_strokes;
    UINT32 drying_count;
};

static void release_strokes( IInkStroke **strokes, UINT32 count )
{
    while (count) IInkStroke_Release( strokes[--count] );
    free( strokes );
}

static void presenter_destroy( struct presenter *impl )
{
    event_handlers_clear( &impl->strokes_collected );
    event_handlers_clear( &impl->strokes_erased );
    event_handlers_clear( &impl->stroke_started );
    event_handlers_clear( &impl->stroke_continued );
    event_handlers_clear( &impl->stroke_ended );
    event_handlers_clear( &impl->stroke_canceled );
    event_handlers_clear( &impl->pointer_entered );
    event_handlers_clear( &impl->pointer_hovered );
    event_handlers_clear( &impl->pointer_exited );
    event_handlers_clear( &impl->pointer_pressed );
    event_handlers_clear( &impl->pointer_moved );
    event_handlers_clear( &impl->pointer_released );
    event_handlers_clear( &impl->pointer_lost );
    event_handlers_clear( &impl->wet_starting );
    event_handlers_clear( &impl->wet_continuing );
    event_handlers_clear( &impl->wet_stopping );
    event_handlers_clear( &impl->wet_completed );
    event_handlers_clear( &impl->wet_canceled );
    event_handlers_clear( &impl->independent_entering );
    event_handlers_clear( &impl->independent_hovering );
    event_handlers_clear( &impl->independent_exiting );
    event_handlers_clear( &impl->independent_pressing );
    event_handlers_clear( &impl->independent_moving );
    event_handlers_clear( &impl->independent_releasing );
    event_handlers_clear( &impl->independent_lost );
    if (impl->independent_cursor) ICoreCursor_Release( impl->independent_cursor );
    release_strokes( impl->wet_strokes, impl->wet_count );
    release_strokes( impl->drying_strokes, impl->drying_count );
    free( impl->ink_points );
    if (impl->container) IInkStrokeContainer_Release( impl->container );
    if (impl->attributes) IInkDrawingAttributes_Release( impl->attributes );
    impl->cs.DebugInfo->Spare[0] = 0;
    DeleteCriticalSection( &impl->cs );
    free( impl );
}

/* the IInspectable methods of a part: its own identity and class, the presenter's lifetime */
#define DEFINE_PART( pfx, iface_type, class_name, ... )                                       \
    static inline struct presenter *impl_from_##iface_type( iface_type *iface )               \
    {                                                                                         \
        return CONTAINING_RECORD( iface, struct presenter, iface_type##_iface );              \
    }                                                                                         \
    static HRESULT WINAPI pfx##_QueryInterface( iface_type *iface, REFIID iid, void **out )   \
    {                                                                                         \
        const GUID *iids[] = { __VA_ARGS__ };                                                 \
        unsigned int i;                                                                       \
        TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );             \
        if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||     \
            IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_##iface_type ))   \
        {                                                                                     \
            IInspectable_AddRef( (IInspectable *)(*out = iface) );                            \
            return S_OK;                                                                      \
        }                                                                                     \
        if (IsEqualGUID( iid, &IID_IWeakReferenceSource ))                                    \
        {                                                                                     \
            struct presenter *impl = impl_from_##iface_type( iface );                         \
            *out = &impl->weak_reference_source.IWeakReferenceSource_iface;                   \
            IWeakReferenceSource_AddRef( &impl->weak_reference_source.IWeakReferenceSource_iface ); \
            return S_OK;                                                                      \
        }                                                                                     \
        for (i = 0; i < ARRAY_SIZE(iids); i++)                                                \
            if (iids[i] && IsEqualGUID( iid, iids[i] )) return pfx##_other( iface, iid, out ); \
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );      \
        *out = NULL;                                                                          \
        return E_NOINTERFACE;                                                                 \
    }                                                                                         \
    static ULONG WINAPI pfx##_AddRef( iface_type *iface )                                     \
    {                                                                                         \
        struct presenter *impl = impl_from_##iface_type( iface );                             \
        return weak_reference_strong_add_ref( &impl->weak_reference_source );                 \
    }                                                                                         \
    static ULONG WINAPI pfx##_Release( iface_type *iface )                                    \
    {                                                                                         \
        struct presenter *impl = impl_from_##iface_type( iface );                             \
        ULONG ref = weak_reference_strong_release( &impl->weak_reference_source );            \
        if (!ref) presenter_destroy( impl );                                                  \
        return ref;                                                                           \
    }                                                                                         \
    static HRESULT WINAPI pfx##_GetIids( iface_type *iface, ULONG *iid_count, IID **iids )    \
    {                                                                                         \
        FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );           \
        return E_NOTIMPL;                                                                     \
    }                                                                                         \
    static HRESULT WINAPI pfx##_GetRuntimeClassName( iface_type *iface, HSTRING *name )       \
    {                                                                                         \
        TRACE( "iface %p, name %p.\n", iface, name );                                         \
        return WindowsCreateString( class_name, wcslen( class_name ), name );                 \
    }                                                                                         \
    static HRESULT WINAPI pfx##_GetTrustLevel( iface_type *iface, TrustLevel *trust_level )   \
    {                                                                                         \
        FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );                      \
        return E_NOTIMPL;                                                                     \
    }

/* an event of a part: its handlers are kept until removed */
#define DEFINE_EVENT( pfx, iface_type, name, handler_type, member )                                          \
    static HRESULT WINAPI pfx##_add_##name( iface_type *iface, handler_type *handler, EventRegistrationToken *cookie ) \
    {                                                                                                        \
        struct presenter *impl = impl_from_##iface_type( iface );                                            \
        HRESULT hr;                                                                                          \
        TRACE( "iface %p, handler %p, cookie %p.\n", iface, handler, cookie );                              \
        EnterCriticalSection( &impl->cs );                                                                   \
        hr = event_handlers_add( &impl->member, (IUnknown *)handler, cookie );                               \
        LeaveCriticalSection( &impl->cs );                                                                   \
        return hr;                                                                                           \
    }                                                                                                        \
    static HRESULT WINAPI pfx##_remove_##name( iface_type *iface, EventRegistrationToken cookie )            \
    {                                                                                                        \
        struct presenter *impl = impl_from_##iface_type( iface );                                            \
        HRESULT hr;                                                                                          \
        TRACE( "iface %p, cookie %#I64x.\n", iface, cookie.value );                                          \
        EnterCriticalSection( &impl->cs );                                                                   \
        hr = event_handlers_remove( &impl->member, cookie );                                                 \
        LeaveCriticalSection( &impl->cs );                                                                   \
        return hr;                                                                                           \
    }

/* InkPresenter */

static HRESULT presenter_other( IInkPresenter *iface, REFIID iid, void **out )
{
    struct presenter *impl = CONTAINING_RECORD( iface, struct presenter, IInkPresenter_iface );

    if (IsEqualGUID( iid, &IID_IInkPresenter2 )) *out = &impl->IInkPresenter2_iface;
    else *out = &impl->IInkPresenter3_iface;
    IInspectable_AddRef( (IInspectable *)*out );
    return S_OK;
}

DEFINE_PART( presenter, IInkPresenter, RuntimeClass_Windows_UI_Input_Inking_InkPresenter, &IID_IInkPresenter2, &IID_IInkPresenter3 )

static HRESULT WINAPI presenter_get_IsInputEnabled( IInkPresenter *iface, boolean *value )
{
    struct presenter *impl = impl_from_IInkPresenter( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->input_enabled;
    return S_OK;
}

static HRESULT WINAPI presenter_put_IsInputEnabled( IInkPresenter *iface, boolean value )
{
    struct presenter *impl = impl_from_IInkPresenter( iface );
    TRACE( "iface %p, value %d.\n", iface, value );
    impl->input_enabled = !!value;
    return S_OK;
}

static HRESULT WINAPI presenter_get_InputDeviceTypes( IInkPresenter *iface, CoreInputDeviceTypes *value )
{
    struct presenter *impl = impl_from_IInkPresenter( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->device_types;
    return S_OK;
}

static HRESULT WINAPI presenter_put_InputDeviceTypes( IInkPresenter *iface, CoreInputDeviceTypes value )
{
    static const CoreInputDeviceTypes all = CoreInputDeviceTypes_Touch | CoreInputDeviceTypes_Pen | CoreInputDeviceTypes_Mouse;
    struct presenter *impl = impl_from_IInkPresenter( iface );

    TRACE( "iface %p, value %#x.\n", iface, value );

    if (value & ~all) return E_INVALIDARG;
    impl->device_types = value;
    return S_OK;
}

static HRESULT WINAPI presenter_get_UnprocessedInput( IInkPresenter *iface, IInkUnprocessedInput **value )
{
    struct presenter *impl = impl_from_IInkPresenter( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    IInkUnprocessedInput_AddRef( (*value = &impl->IInkUnprocessedInput_iface) );
    return S_OK;
}

static HRESULT WINAPI presenter_get_StrokeInput( IInkPresenter *iface, IInkStrokeInput **value )
{
    struct presenter *impl = impl_from_IInkPresenter( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    IInkStrokeInput_AddRef( (*value = &impl->IInkStrokeInput_iface) );
    return S_OK;
}

static HRESULT WINAPI presenter_get_InputProcessingConfiguration( IInkPresenter *iface, IInkInputProcessingConfiguration **value )
{
    struct presenter *impl = impl_from_IInkPresenter( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    IInkInputProcessingConfiguration_AddRef( (*value = &impl->IInkInputProcessingConfiguration_iface) );
    return S_OK;
}

static HRESULT WINAPI presenter_get_StrokeContainer( IInkPresenter *iface, IInkStrokeContainer **value )
{
    struct presenter *impl = impl_from_IInkPresenter( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    EnterCriticalSection( &impl->cs );
    IInkStrokeContainer_AddRef( (*value = impl->container) );
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

/* a null container is accepted and leaves the current one */
static HRESULT WINAPI presenter_put_StrokeContainer( IInkPresenter *iface, IInkStrokeContainer *value )
{
    struct presenter *impl = impl_from_IInkPresenter( iface );
    IInkStrokeContainer *old;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return S_OK;
    IInkStrokeContainer_AddRef( value );
    EnterCriticalSection( &impl->cs );
    old = impl->container;
    impl->container = value;
    LeaveCriticalSection( &impl->cs );
    IInkStrokeContainer_Release( old );
    return S_OK;
}

static HRESULT WINAPI presenter_CopyDefaultDrawingAttributes( IInkPresenter *iface, IInkDrawingAttributes **value )
{
    struct presenter *impl = impl_from_IInkPresenter( iface );
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    EnterCriticalSection( &impl->cs );
    hr = drawing_attributes_copy( impl->attributes, value );
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static HRESULT WINAPI presenter_UpdateDefaultDrawingAttributes( IInkPresenter *iface, IInkDrawingAttributes *value )
{
    struct presenter *impl = impl_from_IInkPresenter( iface );
    IInkDrawingAttributes *copy, *old;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    if (FAILED(hr = drawing_attributes_copy( value, &copy ))) return hr;
    EnterCriticalSection( &impl->cs );
    old = impl->attributes;
    impl->attributes = copy;
    LeaveCriticalSection( &impl->cs );
    IInkDrawingAttributes_Release( old );
    return S_OK;
}

static HRESULT WINAPI presenter_ActivateCustomDrying( IInkPresenter *iface, IInkSynchronizer **ink_synchronizer )
{
    struct presenter *impl = impl_from_IInkPresenter( iface );

    TRACE( "iface %p, ink_synchronizer %p.\n", iface, ink_synchronizer );

    impl->custom_drying = TRUE;
    IInkSynchronizer_AddRef( (*ink_synchronizer = &impl->IInkSynchronizer_iface) );
    return S_OK;
}

static HRESULT WINAPI presenter_SetPredefinedConfiguration( IInkPresenter *iface, InkPresenterPredefinedConfiguration value )
{
    struct presenter *impl = impl_from_IInkPresenter( iface );

    TRACE( "iface %p, value %d.\n", iface, value );

    switch (value)
    {
    case InkPresenterPredefinedConfiguration_SimpleSinglePointer:
        return S_OK;
    case InkPresenterPredefinedConfiguration_SimpleMultiplePointer:
        return impl->custom_drying ? S_OK : E_ILLEGAL_METHOD_CALL;
    default:
        return E_INVALIDARG;
    }
}

DEFINE_EVENT( presenter, IInkPresenter, StrokesCollected, ITypedEventHandler_InkPresenter_InkStrokesCollectedEventArgs, strokes_collected )
DEFINE_EVENT( presenter, IInkPresenter, StrokesErased, ITypedEventHandler_InkPresenter_InkStrokesErasedEventArgs, strokes_erased )

static const struct IInkPresenterVtbl presenter_vtbl =
{
    presenter_QueryInterface,
    presenter_AddRef,
    presenter_Release,
    /* IInspectable methods */
    presenter_GetIids,
    presenter_GetRuntimeClassName,
    presenter_GetTrustLevel,
    /* IInkPresenter methods */
    presenter_get_IsInputEnabled,
    presenter_put_IsInputEnabled,
    presenter_get_InputDeviceTypes,
    presenter_put_InputDeviceTypes,
    presenter_get_UnprocessedInput,
    presenter_get_StrokeInput,
    presenter_get_InputProcessingConfiguration,
    presenter_get_StrokeContainer,
    presenter_put_StrokeContainer,
    presenter_CopyDefaultDrawingAttributes,
    presenter_UpdateDefaultDrawingAttributes,
    presenter_ActivateCustomDrying,
    presenter_SetPredefinedConfiguration,
    presenter_add_StrokesCollected,
    presenter_remove_StrokesCollected,
    presenter_add_StrokesErased,
    presenter_remove_StrokesErased,
};

DEFINE_IINSPECTABLE( presenter2, IInkPresenter2, struct presenter, IInkPresenter_iface )

static HRESULT WINAPI presenter2_get_HighContrastAdjustment( IInkPresenter2 *iface, InkHighContrastAdjustment *value )
{
    struct presenter *impl = impl_from_IInkPresenter2( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->high_contrast;
    return S_OK;
}

static HRESULT WINAPI presenter2_put_HighContrastAdjustment( IInkPresenter2 *iface, InkHighContrastAdjustment value )
{
    struct presenter *impl = impl_from_IInkPresenter2( iface );
    TRACE( "iface %p, value %d.\n", iface, value );
    impl->high_contrast = value;
    return S_OK;
}

static const struct IInkPresenter2Vtbl presenter2_vtbl =
{
    presenter2_QueryInterface,
    presenter2_AddRef,
    presenter2_Release,
    /* IInspectable methods */
    presenter2_GetIids,
    presenter2_GetRuntimeClassName,
    presenter2_GetTrustLevel,
    /* IInkPresenter2 methods */
    presenter2_get_HighContrastAdjustment,
    presenter2_put_HighContrastAdjustment,
};

DEFINE_IINSPECTABLE( presenter3, IInkPresenter3, struct presenter, IInkPresenter_iface )

static HRESULT WINAPI presenter3_get_InputConfiguration( IInkPresenter3 *iface, IInkInputConfiguration **value )
{
    struct presenter *impl = impl_from_IInkPresenter3( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    IInkInputConfiguration_AddRef( (*value = &impl->IInkInputConfiguration_iface) );
    return S_OK;
}

static const struct IInkPresenter3Vtbl presenter3_vtbl =
{
    presenter3_QueryInterface,
    presenter3_AddRef,
    presenter3_Release,
    /* IInspectable methods */
    presenter3_GetIids,
    presenter3_GetRuntimeClassName,
    presenter3_GetTrustLevel,
    /* IInkPresenter3 methods */
    presenter3_get_InputConfiguration,
};

/* InkStrokeInput */

static HRESULT stroke_input_other( IInkStrokeInput *iface, REFIID iid, void **out ) { return E_NOINTERFACE; }

DEFINE_PART( stroke_input, IInkStrokeInput, RuntimeClass_Windows_UI_Input_Inking_InkStrokeInput, NULL )
DEFINE_EVENT( stroke_input, IInkStrokeInput, StrokeStarted, ITypedEventHandler_InkStrokeInput_PointerEventArgs, stroke_started )
DEFINE_EVENT( stroke_input, IInkStrokeInput, StrokeContinued, ITypedEventHandler_InkStrokeInput_PointerEventArgs, stroke_continued )
DEFINE_EVENT( stroke_input, IInkStrokeInput, StrokeEnded, ITypedEventHandler_InkStrokeInput_PointerEventArgs, stroke_ended )
DEFINE_EVENT( stroke_input, IInkStrokeInput, StrokeCanceled, ITypedEventHandler_InkStrokeInput_PointerEventArgs, stroke_canceled )

static HRESULT WINAPI stroke_input_get_InkPresenter( IInkStrokeInput *iface, IInkPresenter **value )
{
    struct presenter *impl = impl_from_IInkStrokeInput( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    IInkPresenter_AddRef( (*value = &impl->IInkPresenter_iface) );
    return S_OK;
}

static const struct IInkStrokeInputVtbl stroke_input_vtbl =
{
    stroke_input_QueryInterface,
    stroke_input_AddRef,
    stroke_input_Release,
    /* IInspectable methods */
    stroke_input_GetIids,
    stroke_input_GetRuntimeClassName,
    stroke_input_GetTrustLevel,
    /* IInkStrokeInput methods */
    stroke_input_add_StrokeStarted,
    stroke_input_remove_StrokeStarted,
    stroke_input_add_StrokeContinued,
    stroke_input_remove_StrokeContinued,
    stroke_input_add_StrokeEnded,
    stroke_input_remove_StrokeEnded,
    stroke_input_add_StrokeCanceled,
    stroke_input_remove_StrokeCanceled,
    stroke_input_get_InkPresenter,
};

/* InkUnprocessedInput */

static HRESULT unprocessed_other( IInkUnprocessedInput *iface, REFIID iid, void **out ) { return E_NOINTERFACE; }

DEFINE_PART( unprocessed, IInkUnprocessedInput, RuntimeClass_Windows_UI_Input_Inking_InkUnprocessedInput, NULL )
DEFINE_EVENT( unprocessed, IInkUnprocessedInput, PointerEntered, ITypedEventHandler_InkUnprocessedInput_PointerEventArgs, pointer_entered )
DEFINE_EVENT( unprocessed, IInkUnprocessedInput, PointerHovered, ITypedEventHandler_InkUnprocessedInput_PointerEventArgs, pointer_hovered )
DEFINE_EVENT( unprocessed, IInkUnprocessedInput, PointerExited, ITypedEventHandler_InkUnprocessedInput_PointerEventArgs, pointer_exited )
DEFINE_EVENT( unprocessed, IInkUnprocessedInput, PointerPressed, ITypedEventHandler_InkUnprocessedInput_PointerEventArgs, pointer_pressed )
DEFINE_EVENT( unprocessed, IInkUnprocessedInput, PointerMoved, ITypedEventHandler_InkUnprocessedInput_PointerEventArgs, pointer_moved )
DEFINE_EVENT( unprocessed, IInkUnprocessedInput, PointerReleased, ITypedEventHandler_InkUnprocessedInput_PointerEventArgs, pointer_released )
DEFINE_EVENT( unprocessed, IInkUnprocessedInput, PointerLost, ITypedEventHandler_InkUnprocessedInput_PointerEventArgs, pointer_lost )

static HRESULT WINAPI unprocessed_get_InkPresenter( IInkUnprocessedInput *iface, IInkPresenter **value )
{
    struct presenter *impl = impl_from_IInkUnprocessedInput( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    IInkPresenter_AddRef( (*value = &impl->IInkPresenter_iface) );
    return S_OK;
}

static const struct IInkUnprocessedInputVtbl unprocessed_vtbl =
{
    unprocessed_QueryInterface,
    unprocessed_AddRef,
    unprocessed_Release,
    /* IInspectable methods */
    unprocessed_GetIids,
    unprocessed_GetRuntimeClassName,
    unprocessed_GetTrustLevel,
    /* IInkUnprocessedInput methods */
    unprocessed_add_PointerEntered,
    unprocessed_remove_PointerEntered,
    unprocessed_add_PointerHovered,
    unprocessed_remove_PointerHovered,
    unprocessed_add_PointerExited,
    unprocessed_remove_PointerExited,
    unprocessed_add_PointerPressed,
    unprocessed_remove_PointerPressed,
    unprocessed_add_PointerMoved,
    unprocessed_remove_PointerMoved,
    unprocessed_add_PointerReleased,
    unprocessed_remove_PointerReleased,
    unprocessed_add_PointerLost,
    unprocessed_remove_PointerLost,
    unprocessed_get_InkPresenter,
};

/* InkInputProcessingConfiguration */

static HRESULT processing_other( IInkInputProcessingConfiguration *iface, REFIID iid, void **out ) { return E_NOINTERFACE; }

DEFINE_PART( processing, IInkInputProcessingConfiguration, RuntimeClass_Windows_UI_Input_Inking_InkInputProcessingConfiguration, NULL )

static HRESULT WINAPI processing_get_Mode( IInkInputProcessingConfiguration *iface, InkInputProcessingMode *value )
{
    struct presenter *impl = impl_from_IInkInputProcessingConfiguration( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->mode;
    return S_OK;
}

static HRESULT WINAPI processing_put_Mode( IInkInputProcessingConfiguration *iface, InkInputProcessingMode value )
{
    struct presenter *impl = impl_from_IInkInputProcessingConfiguration( iface );
    TRACE( "iface %p, value %d.\n", iface, value );
    if ((UINT)value > InkInputProcessingMode_Erasing) return E_INVALIDARG;
    impl->mode = value;
    return S_OK;
}

static HRESULT WINAPI processing_get_RightDragAction( IInkInputProcessingConfiguration *iface, InkInputRightDragAction *value )
{
    struct presenter *impl = impl_from_IInkInputProcessingConfiguration( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->right_drag;
    return S_OK;
}

static HRESULT WINAPI processing_put_RightDragAction( IInkInputProcessingConfiguration *iface, InkInputRightDragAction value )
{
    struct presenter *impl = impl_from_IInkInputProcessingConfiguration( iface );
    TRACE( "iface %p, value %d.\n", iface, value );
    if ((UINT)value > InkInputRightDragAction_AllowProcessing) return E_INVALIDARG;
    impl->right_drag = value;
    return S_OK;
}

static const struct IInkInputProcessingConfigurationVtbl processing_vtbl =
{
    processing_QueryInterface,
    processing_AddRef,
    processing_Release,
    /* IInspectable methods */
    processing_GetIids,
    processing_GetRuntimeClassName,
    processing_GetTrustLevel,
    /* IInkInputProcessingConfiguration methods */
    processing_get_Mode,
    processing_put_Mode,
    processing_get_RightDragAction,
    processing_put_RightDragAction,
};

/* InkInputConfiguration */

static HRESULT input_config_other( IInkInputConfiguration *iface, REFIID iid, void **out )
{
    struct presenter *impl = CONTAINING_RECORD( iface, struct presenter, IInkInputConfiguration_iface );
    IInkInputConfiguration2_AddRef( (IInkInputConfiguration2 *)(*out = &impl->IInkInputConfiguration2_iface) );
    return S_OK;
}

DEFINE_PART( input_config, IInkInputConfiguration, RuntimeClass_Windows_UI_Input_Inking_InkInputConfiguration, &IID_IInkInputConfiguration2 )

static HRESULT WINAPI input_config_get_IsPrimaryBarrelButtonInputEnabled( IInkInputConfiguration *iface, boolean *value )
{
    struct presenter *impl = impl_from_IInkInputConfiguration( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->barrel_input;
    return S_OK;
}

static HRESULT WINAPI input_config_put_IsPrimaryBarrelButtonInputEnabled( IInkInputConfiguration *iface, boolean value )
{
    struct presenter *impl = impl_from_IInkInputConfiguration( iface );
    TRACE( "iface %p, value %d.\n", iface, value );
    impl->barrel_input = !!value;
    return S_OK;
}

static HRESULT WINAPI input_config_get_IsEraserInputEnabled( IInkInputConfiguration *iface, boolean *value )
{
    struct presenter *impl = impl_from_IInkInputConfiguration( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->eraser_input;
    return S_OK;
}

static HRESULT WINAPI input_config_put_IsEraserInputEnabled( IInkInputConfiguration *iface, boolean value )
{
    struct presenter *impl = impl_from_IInkInputConfiguration( iface );
    TRACE( "iface %p, value %d.\n", iface, value );
    impl->eraser_input = !!value;
    return S_OK;
}

static const struct IInkInputConfigurationVtbl input_config_vtbl =
{
    input_config_QueryInterface,
    input_config_AddRef,
    input_config_Release,
    /* IInspectable methods */
    input_config_GetIids,
    input_config_GetRuntimeClassName,
    input_config_GetTrustLevel,
    /* IInkInputConfiguration methods */
    input_config_get_IsPrimaryBarrelButtonInputEnabled,
    input_config_put_IsPrimaryBarrelButtonInputEnabled,
    input_config_get_IsEraserInputEnabled,
    input_config_put_IsEraserInputEnabled,
};

DEFINE_IINSPECTABLE( input_config2, IInkInputConfiguration2, struct presenter, IInkInputConfiguration_iface )

static HRESULT WINAPI input_config2_get_IsPenHapticFeedbackEnabled( IInkInputConfiguration2 *iface, boolean *value )
{
    struct presenter *impl = impl_from_IInkInputConfiguration2( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->haptic_feedback;
    return S_OK;
}

static HRESULT WINAPI input_config2_put_IsPenHapticFeedbackEnabled( IInkInputConfiguration2 *iface, boolean value )
{
    struct presenter *impl = impl_from_IInkInputConfiguration2( iface );
    TRACE( "iface %p, value %d.\n", iface, value );
    impl->haptic_feedback = !!value;
    return S_OK;
}

static const struct IInkInputConfiguration2Vtbl input_config2_vtbl =
{
    input_config2_QueryInterface,
    input_config2_AddRef,
    input_config2_Release,
    /* IInspectable methods */
    input_config2_GetIids,
    input_config2_GetRuntimeClassName,
    input_config2_GetTrustLevel,
    /* IInkInputConfiguration2 methods */
    input_config2_get_IsPenHapticFeedbackEnabled,
    input_config2_put_IsPenHapticFeedbackEnabled,
};

/* InkSynchronizer: BeginDry gives out the strokes collected since the last one, which the presenter keeps until
 * EndDry */

static HRESULT synchronizer_other( IInkSynchronizer *iface, REFIID iid, void **out ) { return E_NOINTERFACE; }

DEFINE_PART( synchronizer, IInkSynchronizer, RuntimeClass_Windows_UI_Input_Inking_InkSynchronizer, NULL )

static HRESULT WINAPI synchronizer_BeginDry( IInkSynchronizer *iface, IVectorView_InkStroke **ink_strokes )
{
    struct presenter *impl = impl_from_IInkSynchronizer( iface );
    HRESULT hr;

    TRACE( "iface %p, ink_strokes %p.\n", iface, ink_strokes );

    EnterCriticalSection( &impl->cs );
    if (impl->drying)
    {
        hr = E_ILLEGAL_METHOD_CALL;
        if (ink_strokes) *ink_strokes = NULL;
    }
    else if (SUCCEEDED(hr = vector_view_create( &stroke_vector_iids, (IInspectable **)impl->wet_strokes, impl->wet_count,
                                                (void **)ink_strokes )))
    {
        impl->drying = TRUE;
        impl->drying_strokes = impl->wet_strokes;
        impl->drying_count = impl->wet_count;
        impl->wet_strokes = NULL;
        impl->wet_count = 0;
    }
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static HRESULT WINAPI synchronizer_EndDry( IInkSynchronizer *iface )
{
    struct presenter *impl = impl_from_IInkSynchronizer( iface );
    IInkStroke **strokes;
    UINT32 count;
    HRESULT hr = S_OK;

    TRACE( "iface %p.\n", iface );

    EnterCriticalSection( &impl->cs );
    if (!impl->drying) hr = E_ILLEGAL_METHOD_CALL;
    impl->drying = FALSE;
    strokes = impl->drying_strokes;
    count = impl->drying_count;
    impl->drying_strokes = NULL;
    impl->drying_count = 0;
    LeaveCriticalSection( &impl->cs );
    release_strokes( strokes, count );
    return hr;
}

static const struct IInkSynchronizerVtbl synchronizer_vtbl =
{
    synchronizer_QueryInterface,
    synchronizer_AddRef,
    synchronizer_Release,
    /* IInspectable methods */
    synchronizer_GetIids,
    synchronizer_GetRuntimeClassName,
    synchronizer_GetTrustLevel,
    /* IInkSynchronizer methods */
    synchronizer_BeginDry,
    synchronizer_EndDry,
};

/* CoreWetStrokeUpdateSource: a presenter's wet strokes, the same object for the same presenter; there are none */

static HRESULT wet_other( ICoreWetStrokeUpdateSource *iface, REFIID iid, void **out ) { return E_NOINTERFACE; }

DEFINE_PART( wet, ICoreWetStrokeUpdateSource, RuntimeClass_Windows_UI_Input_Inking_Core_CoreWetStrokeUpdateSource, NULL )
DEFINE_EVENT( wet, ICoreWetStrokeUpdateSource, WetStrokeStarting, ITypedEventHandler_CoreWetStrokeUpdateSource_CoreWetStrokeUpdateEventArgs, wet_starting )
DEFINE_EVENT( wet, ICoreWetStrokeUpdateSource, WetStrokeContinuing, ITypedEventHandler_CoreWetStrokeUpdateSource_CoreWetStrokeUpdateEventArgs, wet_continuing )
DEFINE_EVENT( wet, ICoreWetStrokeUpdateSource, WetStrokeStopping, ITypedEventHandler_CoreWetStrokeUpdateSource_CoreWetStrokeUpdateEventArgs, wet_stopping )
DEFINE_EVENT( wet, ICoreWetStrokeUpdateSource, WetStrokeCompleted, ITypedEventHandler_CoreWetStrokeUpdateSource_CoreWetStrokeUpdateEventArgs, wet_completed )
DEFINE_EVENT( wet, ICoreWetStrokeUpdateSource, WetStrokeCanceled, ITypedEventHandler_CoreWetStrokeUpdateSource_CoreWetStrokeUpdateEventArgs, wet_canceled )

static HRESULT WINAPI wet_get_InkPresenter( ICoreWetStrokeUpdateSource *iface, IInkPresenter **value )
{
    struct presenter *impl = impl_from_ICoreWetStrokeUpdateSource( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    IInkPresenter_AddRef( (*value = &impl->IInkPresenter_iface) );
    return S_OK;
}

static const struct ICoreWetStrokeUpdateSourceVtbl wet_vtbl =
{
    wet_QueryInterface,
    wet_AddRef,
    wet_Release,
    /* IInspectable methods */
    wet_GetIids,
    wet_GetRuntimeClassName,
    wet_GetTrustLevel,
    /* ICoreWetStrokeUpdateSource methods */
    wet_add_WetStrokeStarting,
    wet_remove_WetStrokeStarting,
    wet_add_WetStrokeContinuing,
    wet_remove_WetStrokeContinuing,
    wet_add_WetStrokeStopping,
    wet_remove_WetStrokeStopping,
    wet_add_WetStrokeCompleted,
    wet_remove_WetStrokeCompleted,
    wet_add_WetStrokeCanceled,
    wet_remove_WetStrokeCanceled,
    wet_get_InkPresenter,
};

struct wet_statics
{
    IActivationFactory IActivationFactory_iface;
    ICoreWetStrokeUpdateSourceStatics ICoreWetStrokeUpdateSourceStatics_iface;
    LONG ref;
};

static inline struct wet_statics *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct wet_statics, IActivationFactory_iface );
}

static HRESULT WINAPI wet_factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct wet_statics *impl = impl_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IActivationFactory ))
    {
        IInspectable_AddRef( (*out = &impl->IActivationFactory_iface) );
        return S_OK;
    }
    if (IsEqualGUID( iid, &IID_ICoreWetStrokeUpdateSourceStatics ))
    {
        IInspectable_AddRef( (*out = &impl->ICoreWetStrokeUpdateSourceStatics_iface) );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI wet_factory_AddRef( IActivationFactory *iface )
{
    struct wet_statics *impl = impl_from_IActivationFactory( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI wet_factory_Release( IActivationFactory *iface )
{
    struct wet_statics *impl = impl_from_IActivationFactory( iface );
    return InterlockedDecrement( &impl->ref );
}

static HRESULT WINAPI wet_factory_GetIids( IActivationFactory *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI wet_factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI wet_factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI wet_factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    FIXME( "iface %p, instance %p: not activatable.\n", iface, instance );
    return E_NOTIMPL;
}

static const struct IActivationFactoryVtbl wet_factory_vtbl =
{
    wet_factory_QueryInterface,
    wet_factory_AddRef,
    wet_factory_Release,
    /* IInspectable methods */
    wet_factory_GetIids,
    wet_factory_GetRuntimeClassName,
    wet_factory_GetTrustLevel,
    /* IActivationFactory methods */
    wet_factory_ActivateInstance,
};

DEFINE_IINSPECTABLE( wet_statics, ICoreWetStrokeUpdateSourceStatics, struct wet_statics, IActivationFactory_iface )

/* only Wine's presenters have wet strokes (Windows 11 crashes on a null presenter) */
static HRESULT WINAPI wet_statics_Create( ICoreWetStrokeUpdateSourceStatics *iface, IInkPresenter *ink_presenter,
                                          ICoreWetStrokeUpdateSource **source )
{
    struct presenter *impl;

    TRACE( "iface %p, ink_presenter %p, source %p.\n", iface, ink_presenter, source );

    if (!ink_presenter || !source) return E_POINTER;
    if (ink_presenter->lpVtbl != &presenter_vtbl)
    {
        FIXME( "presenter %p is not Wine's.\n", ink_presenter );
        *source = NULL;
        return E_INVALIDARG;
    }
    impl = impl_from_IInkPresenter( ink_presenter );
    ICoreWetStrokeUpdateSource_AddRef( (*source = &impl->ICoreWetStrokeUpdateSource_iface) );
    return S_OK;
}

static const struct ICoreWetStrokeUpdateSourceStaticsVtbl wet_statics_vtbl =
{
    wet_statics_QueryInterface,
    wet_statics_AddRef,
    wet_statics_Release,
    /* IInspectable methods */
    wet_statics_GetIids,
    wet_statics_GetRuntimeClassName,
    wet_statics_GetTrustLevel,
    /* ICoreWetStrokeUpdateSourceStatics methods */
    wet_statics_Create,
};

static struct wet_statics wet_statics =
{
    {&wet_factory_vtbl},
    {&wet_statics_vtbl},
    1,
};

IActivationFactory *wet_stroke_source_factory = &wet_statics.IActivationFactory_iface;

/* CoreInkIndependentInputSource: a presenter's input on the input thread, the same object for the same presenter.
 * Wine's presenter gets no input, so the events are never raised; the cursor is kept as given. */

static HRESULT independent_other( ICoreInkIndependentInputSource *iface, REFIID iid, void **out )
{
    struct presenter *impl = CONTAINING_RECORD( iface, struct presenter, ICoreInkIndependentInputSource_iface );
    IInspectable_AddRef( (IInspectable *)(*out = &impl->ICoreInkIndependentInputSource2_iface) );
    return S_OK;
}

DEFINE_PART( independent, ICoreInkIndependentInputSource, RuntimeClass_Windows_UI_Input_Inking_Core_CoreInkIndependentInputSource,
             &IID_ICoreInkIndependentInputSource2 )
DEFINE_EVENT( independent, ICoreInkIndependentInputSource, PointerEntering, ITypedEventHandler_CoreInkIndependentInputSource_PointerEventArgs, independent_entering )
DEFINE_EVENT( independent, ICoreInkIndependentInputSource, PointerHovering, ITypedEventHandler_CoreInkIndependentInputSource_PointerEventArgs, independent_hovering )
DEFINE_EVENT( independent, ICoreInkIndependentInputSource, PointerExiting, ITypedEventHandler_CoreInkIndependentInputSource_PointerEventArgs, independent_exiting )
DEFINE_EVENT( independent, ICoreInkIndependentInputSource, PointerPressing, ITypedEventHandler_CoreInkIndependentInputSource_PointerEventArgs, independent_pressing )
DEFINE_EVENT( independent, ICoreInkIndependentInputSource, PointerMoving, ITypedEventHandler_CoreInkIndependentInputSource_PointerEventArgs, independent_moving )
DEFINE_EVENT( independent, ICoreInkIndependentInputSource, PointerReleasing, ITypedEventHandler_CoreInkIndependentInputSource_PointerEventArgs, independent_releasing )
DEFINE_EVENT( independent, ICoreInkIndependentInputSource, PointerLost, ITypedEventHandler_CoreInkIndependentInputSource_PointerEventArgs, independent_lost )

static HRESULT WINAPI independent_get_InkPresenter( ICoreInkIndependentInputSource *iface, IInkPresenter **value )
{
    struct presenter *impl = impl_from_ICoreInkIndependentInputSource( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    IInkPresenter_AddRef( (*value = &impl->IInkPresenter_iface) );
    return S_OK;
}

static const struct ICoreInkIndependentInputSourceVtbl independent_vtbl =
{
    independent_QueryInterface,
    independent_AddRef,
    independent_Release,
    /* IInspectable methods */
    independent_GetIids,
    independent_GetRuntimeClassName,
    independent_GetTrustLevel,
    /* ICoreInkIndependentInputSource methods */
    independent_add_PointerEntering,
    independent_remove_PointerEntering,
    independent_add_PointerHovering,
    independent_remove_PointerHovering,
    independent_add_PointerExiting,
    independent_remove_PointerExiting,
    independent_add_PointerPressing,
    independent_remove_PointerPressing,
    independent_add_PointerMoving,
    independent_remove_PointerMoving,
    independent_add_PointerReleasing,
    independent_remove_PointerReleasing,
    independent_add_PointerLost,
    independent_remove_PointerLost,
    independent_get_InkPresenter,
};

static HRESULT independent2_other( ICoreInkIndependentInputSource2 *iface, REFIID iid, void **out )
{
    struct presenter *impl = CONTAINING_RECORD( iface, struct presenter, ICoreInkIndependentInputSource2_iface );
    IInspectable_AddRef( (IInspectable *)(*out = &impl->ICoreInkIndependentInputSource_iface) );
    return S_OK;
}

DEFINE_PART( independent2, ICoreInkIndependentInputSource2, RuntimeClass_Windows_UI_Input_Inking_Core_CoreInkIndependentInputSource,
             &IID_ICoreInkIndependentInputSource )

static HRESULT WINAPI independent2_get_PointerCursor( ICoreInkIndependentInputSource2 *iface, ICoreCursor **value )
{
    struct presenter *impl = impl_from_ICoreInkIndependentInputSource2( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    EnterCriticalSection( &impl->cs );
    if ((*value = impl->independent_cursor)) ICoreCursor_AddRef( *value );
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI independent2_put_PointerCursor( ICoreInkIndependentInputSource2 *iface, ICoreCursor *value )
{
    struct presenter *impl = impl_from_ICoreInkIndependentInputSource2( iface );
    ICoreCursor *old;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (value) ICoreCursor_AddRef( value );
    EnterCriticalSection( &impl->cs );
    old = impl->independent_cursor;
    impl->independent_cursor = value;
    LeaveCriticalSection( &impl->cs );
    if (old) ICoreCursor_Release( old );
    return S_OK;
}

static const struct ICoreInkIndependentInputSource2Vtbl independent2_vtbl =
{
    independent2_QueryInterface,
    independent2_AddRef,
    independent2_Release,
    /* IInspectable methods */
    independent2_GetIids,
    independent2_GetRuntimeClassName,
    independent2_GetTrustLevel,
    /* ICoreInkIndependentInputSource2 methods */
    independent2_get_PointerCursor,
    independent2_put_PointerCursor,
};

struct independent_statics
{
    IActivationFactory IActivationFactory_iface;
    ICoreInkIndependentInputSourceStatics ICoreInkIndependentInputSourceStatics_iface;
};

static inline struct independent_statics *independent_statics_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct independent_statics, IActivationFactory_iface );
}

static HRESULT WINAPI independent_factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct independent_statics *impl = independent_statics_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IActivationFactory ))
    {
        *out = &impl->IActivationFactory_iface;
        return S_OK;
    }
    if (IsEqualGUID( iid, &IID_ICoreInkIndependentInputSourceStatics ))
    {
        *out = &impl->ICoreInkIndependentInputSourceStatics_iface;
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

/* a static object */
static ULONG WINAPI independent_factory_AddRef( IActivationFactory *iface ) { return 2; }
static ULONG WINAPI independent_factory_Release( IActivationFactory *iface ) { return 1; }

static HRESULT WINAPI independent_factory_GetIids( IActivationFactory *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI independent_factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI independent_factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI independent_factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    FIXME( "iface %p, instance %p: not activatable.\n", iface, instance );
    return E_NOTIMPL;
}

static const struct IActivationFactoryVtbl independent_factory_vtbl =
{
    independent_factory_QueryInterface,
    independent_factory_AddRef,
    independent_factory_Release,
    /* IInspectable methods */
    independent_factory_GetIids,
    independent_factory_GetRuntimeClassName,
    independent_factory_GetTrustLevel,
    /* IActivationFactory methods */
    independent_factory_ActivateInstance,
};

DEFINE_IINSPECTABLE( independent_statics, ICoreInkIndependentInputSourceStatics, struct independent_statics, IActivationFactory_iface )

/* only Wine's presenters have an independent input source */
static HRESULT WINAPI independent_statics_Create( ICoreInkIndependentInputSourceStatics *iface, IInkPresenter *ink_presenter,
                                                  ICoreInkIndependentInputSource **source )
{
    struct presenter *impl;

    TRACE( "iface %p, ink_presenter %p, source %p.\n", iface, ink_presenter, source );

    if (!ink_presenter || !source) return E_POINTER;
    if (ink_presenter->lpVtbl != &presenter_vtbl)
    {
        FIXME( "presenter %p is not Wine's.\n", ink_presenter );
        *source = NULL;
        return E_INVALIDARG;
    }
    impl = impl_from_IInkPresenter( ink_presenter );
    ICoreInkIndependentInputSource_AddRef( (*source = &impl->ICoreInkIndependentInputSource_iface) );
    return S_OK;
}

static const struct ICoreInkIndependentInputSourceStaticsVtbl independent_statics_vtbl =
{
    independent_statics_QueryInterface,
    independent_statics_AddRef,
    independent_statics_Release,
    /* IInspectable methods */
    independent_statics_GetIids,
    independent_statics_GetRuntimeClassName,
    independent_statics_GetTrustLevel,
    /* ICoreInkIndependentInputSourceStatics methods */
    independent_statics_Create,
};

static struct independent_statics independent_statics =
{
    {&independent_factory_vtbl},
    {&independent_statics_vtbl},
};

IActivationFactory *independent_input_source_factory = &independent_statics.IActivationFactory_iface;

/* a presenter has one ruler (Windows 11: a second one is an illegal call) */
HRESULT presenter_add_ruler( IInkPresenter *ink_presenter )
{
    struct presenter *impl;
    HRESULT hr = S_OK;

    if (ink_presenter->lpVtbl != &presenter_vtbl)
    {
        FIXME( "presenter %p is not Wine's.\n", ink_presenter );
        return E_INVALIDARG;
    }
    impl = impl_from_IInkPresenter( ink_presenter );
    EnterCriticalSection( &impl->cs );
    if (impl->has_ruler) hr = E_ILLEGAL_METHOD_CALL;
    impl->has_ruler = TRUE;
    LeaveCriticalSection( &impl->cs );
    return hr;
}

/* the presenter of a new InkCanvas: input enabled for pens, inking, the default drawing attributes, an empty container */
HRESULT WINAPI WineInkCreatePresenter( IInkPresenter **out )
{
    struct presenter *impl;
    HRESULT hr;

    TRACE( "out %p.\n", out );

    if (!out) return E_POINTER;
    *out = NULL;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IInkPresenter_iface.lpVtbl = &presenter_vtbl;
    impl->IInkPresenter2_iface.lpVtbl = &presenter2_vtbl;
    impl->IInkPresenter3_iface.lpVtbl = &presenter3_vtbl;
    impl->IInkStrokeInput_iface.lpVtbl = &stroke_input_vtbl;
    impl->IInkUnprocessedInput_iface.lpVtbl = &unprocessed_vtbl;
    impl->IInkInputProcessingConfiguration_iface.lpVtbl = &processing_vtbl;
    impl->IInkInputConfiguration_iface.lpVtbl = &input_config_vtbl;
    impl->IInkInputConfiguration2_iface.lpVtbl = &input_config2_vtbl;
    impl->IInkSynchronizer_iface.lpVtbl = &synchronizer_vtbl;
    impl->ICoreWetStrokeUpdateSource_iface.lpVtbl = &wet_vtbl;
    impl->ICoreInkIndependentInputSource_iface.lpVtbl = &independent_vtbl;
    impl->ICoreInkIndependentInputSource2_iface.lpVtbl = &independent2_vtbl;
    if (FAILED(hr = weak_reference_source_init( &impl->weak_reference_source, (IUnknown *)&impl->IInkPresenter_iface )))
    {
        free( impl );
        return hr;
    }
    InitializeCriticalSectionEx( &impl->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    impl->cs.DebugInfo->Spare[0] = (DWORD_PTR)(__FILE__ ": presenter.cs");

    impl->input_enabled = TRUE;
    impl->device_types = CoreInputDeviceTypes_Pen;
    impl->high_contrast = InkHighContrastAdjustment_UseSystemColorsWhenNecessary;
    impl->mode = InkInputProcessingMode_Inking;
    impl->right_drag = InkInputRightDragAction_AllowProcessing;
    impl->barrel_input = TRUE;
    impl->eraser_input = TRUE;
    impl->haptic_feedback = TRUE;
    event_handlers_init( &impl->strokes_collected );
    event_handlers_init( &impl->strokes_erased );
    event_handlers_init( &impl->stroke_started );
    event_handlers_init( &impl->stroke_continued );
    event_handlers_init( &impl->stroke_ended );
    event_handlers_init( &impl->stroke_canceled );
    event_handlers_init( &impl->pointer_entered );
    event_handlers_init( &impl->pointer_hovered );
    event_handlers_init( &impl->pointer_exited );
    event_handlers_init( &impl->pointer_pressed );
    event_handlers_init( &impl->pointer_moved );
    event_handlers_init( &impl->pointer_released );
    event_handlers_init( &impl->pointer_lost );
    event_handlers_init( &impl->wet_starting );
    event_handlers_init( &impl->wet_continuing );
    event_handlers_init( &impl->wet_stopping );
    event_handlers_init( &impl->wet_completed );
    event_handlers_init( &impl->wet_canceled );
    event_handlers_init( &impl->independent_entering );
    event_handlers_init( &impl->independent_hovering );
    event_handlers_init( &impl->independent_exiting );
    event_handlers_init( &impl->independent_pressing );
    event_handlers_init( &impl->independent_moving );
    event_handlers_init( &impl->independent_releasing );
    event_handlers_init( &impl->independent_lost );

    if (FAILED(hr = stroke_container_create( &impl->container )) ||
        FAILED(hr = IActivationFactory_ActivateInstance( drawing_attributes_factory, (IInspectable **)&impl->attributes )))
    {
        IInkPresenter_Release( &impl->IInkPresenter_iface );
        return hr;
    }

    *out = &impl->IInkPresenter_iface;
    TRACE( "created %p.\n", *out );
    return S_OK;
}

/* the arguments of StrokesCollected */

struct collected_args
{
    IInkStrokesCollectedEventArgs IInkStrokesCollectedEventArgs_iface;
    LONG ref;
    IVectorView_InkStroke *strokes;
};

static inline struct collected_args *impl_from_IInkStrokesCollectedEventArgs( IInkStrokesCollectedEventArgs *iface )
{
    return CONTAINING_RECORD( iface, struct collected_args, IInkStrokesCollectedEventArgs_iface );
}

static HRESULT WINAPI collected_args_QueryInterface( IInkStrokesCollectedEventArgs *iface, REFIID iid, void **out )
{
    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IInkStrokesCollectedEventArgs ))
    {
        IInspectable_AddRef( (*out = iface) );
        return S_OK;
    }
    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI collected_args_AddRef( IInkStrokesCollectedEventArgs *iface )
{
    struct collected_args *impl = impl_from_IInkStrokesCollectedEventArgs( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI collected_args_Release( IInkStrokesCollectedEventArgs *iface )
{
    struct collected_args *impl = impl_from_IInkStrokesCollectedEventArgs( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        IVectorView_InkStroke_Release( impl->strokes );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI collected_args_GetIids( IInkStrokesCollectedEventArgs *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI collected_args_GetRuntimeClassName( IInkStrokesCollectedEventArgs *iface, HSTRING *name )
{
    static const WCHAR *class_name = RuntimeClass_Windows_UI_Input_Inking_InkStrokesCollectedEventArgs;
    TRACE( "iface %p, name %p.\n", iface, name );
    return WindowsCreateString( class_name, wcslen( class_name ), name );
}

static HRESULT WINAPI collected_args_GetTrustLevel( IInkStrokesCollectedEventArgs *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI collected_args_get_Strokes( IInkStrokesCollectedEventArgs *iface, IVectorView_InkStroke **value )
{
    struct collected_args *impl = impl_from_IInkStrokesCollectedEventArgs( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    IVectorView_InkStroke_AddRef( (*value = impl->strokes) );
    return S_OK;
}

static const struct IInkStrokesCollectedEventArgsVtbl collected_args_vtbl =
{
    collected_args_QueryInterface,
    collected_args_AddRef,
    collected_args_Release,
    /* IInspectable methods */
    collected_args_GetIids,
    collected_args_GetRuntimeClassName,
    collected_args_GetTrustLevel,
    /* IInkStrokesCollectedEventArgs methods */
    collected_args_get_Strokes,
};

/* the arguments of a wet stroke update: its new points, which the handlers may change, and what becomes of it */

struct wet_args
{
    ICoreWetStrokeUpdateEventArgs ICoreWetStrokeUpdateEventArgs_iface;
    LONG ref;
    IVector_InkPoint *points;
    UINT32 pointer_id;
    CoreWetStrokeDisposition disposition;
};

static inline struct wet_args *impl_from_ICoreWetStrokeUpdateEventArgs( ICoreWetStrokeUpdateEventArgs *iface )
{
    return CONTAINING_RECORD( iface, struct wet_args, ICoreWetStrokeUpdateEventArgs_iface );
}

static HRESULT WINAPI wet_args_QueryInterface( ICoreWetStrokeUpdateEventArgs *iface, REFIID iid, void **out )
{
    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_ICoreWetStrokeUpdateEventArgs ))
    {
        IInspectable_AddRef( (*out = iface) );
        return S_OK;
    }
    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI wet_args_AddRef( ICoreWetStrokeUpdateEventArgs *iface )
{
    struct wet_args *impl = impl_from_ICoreWetStrokeUpdateEventArgs( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI wet_args_Release( ICoreWetStrokeUpdateEventArgs *iface )
{
    struct wet_args *impl = impl_from_ICoreWetStrokeUpdateEventArgs( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        IVector_InkPoint_Release( impl->points );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI wet_args_GetIids( ICoreWetStrokeUpdateEventArgs *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI wet_args_GetRuntimeClassName( ICoreWetStrokeUpdateEventArgs *iface, HSTRING *name )
{
    static const WCHAR *class_name = RuntimeClass_Windows_UI_Input_Inking_Core_CoreWetStrokeUpdateEventArgs;
    TRACE( "iface %p, name %p.\n", iface, name );
    return WindowsCreateString( class_name, wcslen( class_name ), name );
}

static HRESULT WINAPI wet_args_GetTrustLevel( ICoreWetStrokeUpdateEventArgs *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI wet_args_get_NewInkPoints( ICoreWetStrokeUpdateEventArgs *iface, IVector_InkPoint **value )
{
    struct wet_args *impl = impl_from_ICoreWetStrokeUpdateEventArgs( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    IVector_InkPoint_AddRef( (*value = impl->points) );
    return S_OK;
}

static HRESULT WINAPI wet_args_get_PointerId( ICoreWetStrokeUpdateEventArgs *iface, UINT32 *value )
{
    struct wet_args *impl = impl_from_ICoreWetStrokeUpdateEventArgs( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->pointer_id;
    return S_OK;
}

static HRESULT WINAPI wet_args_get_Disposition( ICoreWetStrokeUpdateEventArgs *iface, CoreWetStrokeDisposition *value )
{
    struct wet_args *impl = impl_from_ICoreWetStrokeUpdateEventArgs( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->disposition;
    return S_OK;
}

static HRESULT WINAPI wet_args_put_Disposition( ICoreWetStrokeUpdateEventArgs *iface, CoreWetStrokeDisposition value )
{
    struct wet_args *impl = impl_from_ICoreWetStrokeUpdateEventArgs( iface );
    TRACE( "iface %p, value %d.\n", iface, value );
    if (value > CoreWetStrokeDisposition_Canceled) return E_INVALIDARG;
    impl->disposition = value;
    return S_OK;
}

static const struct ICoreWetStrokeUpdateEventArgsVtbl wet_args_vtbl =
{
    wet_args_QueryInterface,
    wet_args_AddRef,
    wet_args_Release,
    /* IInspectable methods */
    wet_args_GetIids,
    wet_args_GetRuntimeClassName,
    wet_args_GetTrustLevel,
    /* ICoreWetStrokeUpdateEventArgs methods */
    wet_args_get_NewInkPoints,
    wet_args_get_PointerId,
    wet_args_get_Disposition,
    wet_args_put_Disposition,
};

/* raises a wet stroke update with the given points; returns the points the handlers left (to be freed) and the
 * disposition they chose */
static HRESULT raise_wet_update( struct presenter *impl, struct event_handlers *handlers, const struct ink_point_data *points,
                                 UINT32 count, UINT32 pointer_id, CoreWetStrokeDisposition *disposition,
                                 struct ink_point_data **out, UINT32 *out_count )
{
    IInspectable **elements = NULL;
    struct wet_args *args;
    IInkPoint *point;
    HRESULT hr = S_OK;
    UINT32 i, size;

    *out = NULL;
    *out_count = 0;
    if (!(args = calloc( 1, sizeof(*args) ))) return E_OUTOFMEMORY;
    args->ICoreWetStrokeUpdateEventArgs_iface.lpVtbl = &wet_args_vtbl;
    args->ref = 1;
    args->pointer_id = pointer_id;
    args->disposition = *disposition;
    if (FAILED(hr = vector_create( &IID_IVector_InkPoint, &point_vector_iids, NULL, 0, (void **)&args->points )))
    {
        free( args );
        return hr;
    }
    for (i = 0; SUCCEEDED(hr) && i < count; i++)
    {
        if (FAILED(hr = point_create( &points[i], &point ))) break;
        hr = IVector_InkPoint_Append( args->points, point );
        IInkPoint_Release( point );
    }

    if (SUCCEEDED(hr))
        event_handlers_invoke( handlers, &impl->cs, (IInspectable *)&impl->ICoreWetStrokeUpdateSource_iface,
                               (IInspectable *)&args->ICoreWetStrokeUpdateEventArgs_iface );

    if (SUCCEEDED(hr)) hr = vector_get_elements( args->points, &elements, &size );
    if (SUCCEEDED(hr) && size && !(*out = calloc( size, sizeof(**out) ))) hr = E_OUTOFMEMORY;
    for (i = 0; SUCCEEDED(hr) && i < size; i++)
        if (SUCCEEDED(point_get_data( (IInkPoint *)elements[i], &(*out)[*out_count] ))) (*out_count)++;
    if (elements)
    {
        for (i = 0; i < size; i++) IInspectable_Release( elements[i] );
        free( elements );
    }
    *disposition = args->disposition;
    ICoreWetStrokeUpdateEventArgs_Release( &args->ICoreWetStrokeUpdateEventArgs_iface );
    return hr;
}

static HRESULT append_ink_points( struct presenter *impl, const struct ink_point_data *points, UINT32 count )
{
    struct ink_point_data *grown;
    UINT32 capacity;

    if (impl->ink_count + count > impl->ink_capacity)
    {
        capacity = max( max( 64, impl->ink_capacity * 2 ), impl->ink_count + count );
        if (!(grown = realloc( impl->ink_points, capacity * sizeof(*grown) ))) return E_OUTOFMEMORY;
        impl->ink_points = grown;
        impl->ink_capacity = capacity;
    }
    memcpy( impl->ink_points + impl->ink_count, points, count * sizeof(*points) );
    impl->ink_count += count;
    return S_OK;
}

/* an inked stroke has the time it started and its duration (a built one has neither) */
static void set_stroke_times( IInkStroke *stroke, UINT64 first_us, UINT64 last_us )
{
    static const WCHAR *class_name = RuntimeClass_Windows_Foundation_PropertyValue;
    IPropertyValueStatics *statics;
    IReference_DateTime *started;
    IReference_TimeSpan *duration;
    IInspectable *boxed;
    IInkStroke3 *stroke3;
    FILETIME now;
    DateTime start;
    TimeSpan span;
    HSTRING str;
    HRESULT hr;

    if (FAILED(IInkStroke_QueryInterface( stroke, &IID_IInkStroke3, (void **)&stroke3 ))) return;
    if (FAILED(WindowsCreateString( class_name, wcslen( class_name ), &str )))
    {
        IInkStroke3_Release( stroke3 );
        return;
    }
    hr = RoGetActivationFactory( str, &IID_IPropertyValueStatics, (void **)&statics );
    WindowsDeleteString( str );
    if (FAILED(hr))
    {
        WARN( "no PropertyValue, hr %#lx.\n", hr );
        IInkStroke3_Release( stroke3 );
        return;
    }
    span.Duration = last_us > first_us ? (last_us - first_us) * 10 : 0;
    GetSystemTimeAsFileTime( &now );
    start.UniversalTime = (((UINT64)now.dwHighDateTime << 32) | now.dwLowDateTime) - span.Duration;
    if (SUCCEEDED(IPropertyValueStatics_CreateDateTime( statics, start, &boxed )))
    {
        if (SUCCEEDED(IInspectable_QueryInterface( boxed, &IID_IReference_DateTime, (void **)&started )))
        {
            IInkStroke3_put_StrokeStartedTime( stroke3, started );
            IReference_DateTime_Release( started );
        }
        IInspectable_Release( boxed );
    }
    if (SUCCEEDED(IPropertyValueStatics_CreateTimeSpan( statics, span, &boxed )))
    {
        if (SUCCEEDED(IInspectable_QueryInterface( boxed, &IID_IReference_TimeSpan, (void **)&duration )))
        {
            IInkStroke3_put_StrokeDuration( stroke3, duration );
            IReference_TimeSpan_Release( duration );
        }
        IInspectable_Release( boxed );
    }
    IPropertyValueStatics_Release( statics );
    IInkStroke3_Release( stroke3 );
}

/* the stroke ends: it is made of the points inked, with the presenter's drawing attributes, kept for custom drying or
 * added to the presenter's container, and StrokesCollected is raised */
static HRESULT collect_stroke( struct presenter *impl )
{
    IInkDrawingAttributes *attributes = NULL;
    struct collected_args *args;
    IInkStroke *stroke = NULL, **strokes;
    IInkStrokeContainer *container;
    UINT64 first_time, last_time;
    HRESULT hr;

    EnterCriticalSection( &impl->cs );
    impl->inking = FALSE;
    if (!impl->ink_count)
    {
        /* the handlers took all its points */
        LeaveCriticalSection( &impl->cs );
        return S_OK;
    }
    first_time = impl->ink_points[0].timestamp;
    last_time = impl->ink_points[impl->ink_count - 1].timestamp;
    hr = drawing_attributes_copy( impl->attributes, &attributes );
    if (SUCCEEDED(hr)) hr = ink_stroke_create( attributes, impl->ink_points, impl->ink_count, impl->ink_pointer, &stroke );
    impl->ink_count = 0;
    LeaveCriticalSection( &impl->cs );
    /* outside the lock: it activates PropertyValue, which may load a module */
    if (SUCCEEDED(hr)) set_stroke_times( stroke, first_time, last_time );

    EnterCriticalSection( &impl->cs );
    container = impl->container;
    if (container) IInkStrokeContainer_AddRef( container );
    if (SUCCEEDED(hr) && impl->custom_drying)
    {
        if (!(strokes = realloc( impl->wet_strokes, (impl->wet_count + 1) * sizeof(*strokes) ))) hr = E_OUTOFMEMORY;
        else
        {
            impl->wet_strokes = strokes;
            IInkStroke_AddRef( (strokes[impl->wet_count++] = stroke) );
        }
        if (container) IInkStrokeContainer_Release( container );
        container = NULL;
    }
    LeaveCriticalSection( &impl->cs );
    if (attributes) IInkDrawingAttributes_Release( attributes );

    if (SUCCEEDED(hr) && container) hr = IInkStrokeContainer_AddStroke( container, stroke );
    if (container) IInkStrokeContainer_Release( container );

    if (SUCCEEDED(hr) && !(args = calloc( 1, sizeof(*args) ))) hr = E_OUTOFMEMORY;
    if (SUCCEEDED(hr))
    {
        args->IInkStrokesCollectedEventArgs_iface.lpVtbl = &collected_args_vtbl;
        args->ref = 1;
        if (SUCCEEDED(hr = vector_view_create( &stroke_vector_iids, (IInspectable **)&stroke, 1, (void **)&args->strokes )))
        {
            event_handlers_invoke( &impl->strokes_collected, &impl->cs, (IInspectable *)&impl->IInkPresenter_iface,
                                   (IInspectable *)&args->IInkStrokesCollectedEventArgs_iface );
            IInkStrokesCollectedEventArgs_Release( &args->IInkStrokesCollectedEventArgs_iface );
        }
        else free( args );
    }
    if (stroke) IInkStroke_Release( stroke );
    return hr;
}

/* pointer input of an InkCanvas, from the XAML framework: kinds, as the framework raises them */
enum wine_ink_input_kind
{
    WINE_INK_INPUT_PRESSED = 0,
    WINE_INK_INPUT_MOVED = 1,
    WINE_INK_INPUT_RELEASED = 2,
    WINE_INK_INPUT_CANCELED = 3,
};

/* a point of it, in the canvas' coordinates (device-independent pixels); the presenter fills in the out members */
struct wine_ink_input
{
    FLOAT x;
    FLOAT y;
    FLOAT pressure;
    UINT64 timestamp;
    UINT32 color;          /* out: the colour of the stroke being inked, ARGB */
    FLOAT width;           /* out: its pen's width */
    UINT32 flags;          /* out: WINE_INK_INPUT_* */
};

#define WINE_INK_INPUT_INKED        0x1   /* the presenter took the input for a stroke */
#define WINE_INK_INPUT_CUSTOM_DRY   0x2   /* the application draws the collected strokes (custom drying) */
#define WINE_INK_INPUT_HIGHLIGHTER  0x4   /* the stroke is a highlighter's */

static void end_stroke( struct presenter *impl )
{
    EnterCriticalSection( &impl->cs );
    impl->inking = FALSE;
    impl->ink_count = 0;
    LeaveCriticalSection( &impl->cs );
}

static HRESULT raise_canceled( struct presenter *impl, UINT32 pointer_id )
{
    CoreWetStrokeDisposition disposition = CoreWetStrokeDisposition_Canceled;
    struct ink_point_data *points = NULL;
    UINT32 count;
    HRESULT hr;

    hr = raise_wet_update( impl, &impl->wet_canceled, NULL, 0, pointer_id, &disposition, &points, &count );
    free( points );
    return hr;
}

static HRESULT presenter_input( struct presenter *impl, UINT32 kind, UINT32 device, UINT32 pointer_id,
                                struct wine_ink_input *input )
{
    CoreWetStrokeDisposition disposition = CoreWetStrokeDisposition_Inking;
    struct ink_point_data point, *points;
    struct event_handlers *handlers;
    BOOL take, highlighter, restart = FALSE;
    Color color;
    Size size;
    UINT32 count;
    HRESULT hr;

    memset( &point, 0, sizeof(point) );
    point.position.X = input->x;
    point.position.Y = input->y;
    point.pressure = input->pressure;
    point.timestamp = input->timestamp;
    input->flags = 0;

    EnterCriticalSection( &impl->cs );
    take = impl->input_enabled && (impl->device_types & device) && impl->mode == InkInputProcessingMode_Inking;
    if (kind != WINE_INK_INPUT_PRESSED) take = impl->inking && impl->ink_pointer == pointer_id;
    /* another pointer (a palm under the pen) does not take over the stroke being inked */
    else if (impl->inking && impl->ink_pointer != pointer_id) take = FALSE;
    else if (take)
    {
        /* the same pointer again: its release was lost, the old stroke is canceled */
        if ((restart = impl->inking)) WARN( "a stroke of pointer %u was not ended.\n", pointer_id );
        impl->inking = TRUE;
        impl->ink_pointer = pointer_id;
        impl->ink_count = 0;
    }
    IInkDrawingAttributes_get_Color( impl->attributes, &color );
    IInkDrawingAttributes_get_Size( impl->attributes, &size );
    highlighter = FALSE;
    {
        IInkDrawingAttributes2 *attributes2;
        if (SUCCEEDED(IInkDrawingAttributes_QueryInterface( impl->attributes, &IID_IInkDrawingAttributes2, (void **)&attributes2 )))
        {
            boolean value = FALSE;
            IInkDrawingAttributes2_get_DrawAsHighlighter( attributes2, &value );
            highlighter = value;
            IInkDrawingAttributes2_Release( attributes2 );
        }
    }
    if (take)
    {
        input->flags = WINE_INK_INPUT_INKED | (impl->custom_drying ? WINE_INK_INPUT_CUSTOM_DRY : 0) |
                       (highlighter ? WINE_INK_INPUT_HIGHLIGHTER : 0);
        input->color = (color.A << 24) | (color.R << 16) | (color.G << 8) | color.B;
        input->width = size.Width;
    }
    LeaveCriticalSection( &impl->cs );
    if (!take) return S_FALSE;
    if (restart && FAILED(hr = raise_canceled( impl, pointer_id )))
    {
        end_stroke( impl );
        return hr;
    }

    switch (kind)
    {
    case WINE_INK_INPUT_PRESSED: handlers = &impl->wet_starting; break;
    case WINE_INK_INPUT_MOVED: handlers = &impl->wet_continuing; break;
    case WINE_INK_INPUT_RELEASED: handlers = &impl->wet_stopping; break;
    case WINE_INK_INPUT_CANCELED:
        end_stroke( impl );
        return raise_canceled( impl, pointer_id );
    default:
        return E_INVALIDARG;
    }

    if (FAILED(hr = raise_wet_update( impl, handlers, &point, 1, pointer_id, &disposition, &points, &count ))) return hr;
    EnterCriticalSection( &impl->cs );
    hr = append_ink_points( impl, points, count );
    LeaveCriticalSection( &impl->cs );
    free( points );
    if (FAILED(hr)) return hr;

    if (disposition == CoreWetStrokeDisposition_Canceled)
    {
        end_stroke( impl );
        return raise_canceled( impl, pointer_id );
    }
    if (kind == WINE_INK_INPUT_RELEASED || disposition == CoreWetStrokeDisposition_Completed)
    {
        disposition = CoreWetStrokeDisposition_Completed;
        if (SUCCEEDED(hr = raise_wet_update( impl, &impl->wet_completed, NULL, 0, pointer_id, &disposition, &points, &count )))
        {
            free( points );
            hr = collect_stroke( impl );
        }
        else end_stroke( impl ); /* the stroke is over either way */
    }
    return hr;
}

/* Wine's InkPresenter inks the pointer input that its canvas gives it: a stroke from press to release, of the
 * devices that the presenter takes, while its input is enabled and it is inking. The wet stroke update source's
 * events are raised as the stroke grows (their handlers may change its new points, complete or cancel it); the
 * stroke is collected at the end. A press of another pointer during a stroke is not taken; a press of the same
 * pointer cancels its stroke and starts a new one. Returns S_OK when the input was inked, S_FALSE when it was not the
 * presenter's. */
HRESULT WINAPI WineInkPresenterInput( IInkPresenter *presenter, UINT32 kind, UINT32 device, UINT32 pointer_id,
                                      struct wine_ink_input *input )
{
    HRESULT hr;

    TRACE( "presenter %p, kind %u, device %#x, pointer_id %u, input %p.\n", presenter, kind, device, pointer_id, input );

    if (!presenter || !input) return E_POINTER;
    if (presenter->lpVtbl != &presenter_vtbl) return E_INVALIDARG;
    /* the handlers may let the canvas and its presenter go */
    IInkPresenter_AddRef( presenter );
    hr = presenter_input( impl_from_IInkPresenter( presenter ), kind, device, pointer_id, input );
    IInkPresenter_Release( presenter );
    return hr;
}
